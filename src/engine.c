/* engine.c - the Calc-Tracker audio engine: voices, drums, effects, mixer
 * and the step sequencer.
 *
 * Everything per sample is integer arithmetic, so the RP2040 (no FPU) runs
 * the same code as the RP2350. Floats are only used when tables are built
 * and when a note starts. Optionally the master bus (compressor + soft
 * clipper) runs in 32-bit float on chips with an FPU.
 *
 * Rendering is split into chunks of at most CB samples. Envelopes, LFOs,
 * glide and filter coefficients are updated once per chunk ("control
 * rate"); oscillators, filters and the mix run per sample. Chunks are also
 * cut at sequencer events, so steps start on the exact sample.
 *
 * The sequencer runs inside the render call: the audio clock is the only
 * clock, so timing is sample-accurate whichever core renders.
 */
#include "ct.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define CB 16                       /* control block, samples */
#define NV (CT_TRACKS + 2)          /* track voices + 2 live voices */
#define LIVE0 CT_TRACKS
#define NDV 10                      /* drum voices */
#define DELAY_MAX_RP2040 8192
#define DELAY_MAX 16384

#if !defined(PICO_ON_DEVICE) || !PICO_ON_DEVICE
#define HAS_FPU 1                   /* host build */
#define SMALL_RAM 0
#elif PICO_RP2350
#define HAS_FPU 1                   /* Cortex-M33 with single-precision FPU */
#define SMALL_RAM 0
#else
#define HAS_FPU 0                   /* RP2040: Cortex-M0+ */
#define SMALL_RAM 1
#endif

SeqState g_seq;
volatile int g_master_transpose;
volatile int g_count_in_bars = 1;
volatile int g_metronome;
volatile int g_bit_depth = 16;
volatile int g_rec;
volatile uint32_t g_stop_at_tick;   /* offline renders: stop after this many steps */
static volatile int float_master;

static int R = 16000;               /* sample rate */

/* ------------------------------------------------------------------ */
/* tables                                                              */
/* ------------------------------------------------------------------ */

static int16_t sine_t[1024];
static uint32_t note_inc[160];      /* MIDI note -> phase increment */
static uint16_t gtab[1024];         /* cutoff (0..1023) -> tan(pi fc / R), Q12 */
static uint16_t expm[128];          /* decay time -> per-sample multiplier, Q16 */
static uint32_t lin_rate[128];      /* attack time -> per-sample increment, Q24 */

static uint32_t rnd_state = 0x12345678u;
static inline uint32_t rnd(void)
{
    uint32_t x = rnd_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return rnd_state = x;
}

static float time_of(int p)         /* envelope times 0..127 -> seconds */
{
    float u = (float)p / 127.0f;
    return 0.0015f + 6.0f * u * u * u;
}

static void build_tables(void)
{
    int i;
    for (i = 0; i < 1024; i++) sine_t[i] = (int16_t)lrintf(32767.0f * sinf((float)i * 6.2831853f / 1024.0f));
    for (i = 0; i < 160; i++) {
        double f = 440.0 * pow(2.0, (i - 69) / 12.0);
        double inc = f * 4294967296.0 / R;
        if (inc > 2147483647.0) inc = 2147483647.0;
        note_inc[i] = (uint32_t)inc;
    }
    for (i = 0; i < 1024; i++) {
        double fc = 20.0 * pow(2.0, (i / 1023.0) * 10.0);   /* 20 Hz .. 20 kHz */
        double g;
        if (fc > 0.45 * R) fc = 0.45 * R;
        g = tan(3.14159265 * fc / R);
        if (g > 15.0) g = 15.0;
        gtab[i] = (uint16_t)(g * 4096.0);
    }
    for (i = 0; i < 128; i++) {
        double t = time_of(i);
        /* exponential: -60 dB (x 1/1000) over t */
        double m = exp(log(0.001) / (t * R));
        lin_rate[i] = (uint32_t)((double)(1 << 24) / (t * R)) + 1;
        if (m > 0.99999) m = 0.99999;
        expm[i] = (uint16_t)(m * 65536.0);
    }
}

static inline uint32_t pitch_inc(int32_t p)    /* p: MIDI note, Q8 */
{
    int n, f;
    if (p < 0) p = 0;
    if (p > (158 << 8)) p = 158 << 8;
    n = p >> 8; f = p & 255;
    return note_inc[n] + (uint32_t)(((uint64_t)(note_inc[n + 1] - note_inc[n]) * (uint32_t)f) >> 8);
}

/* m^n in Q16 for an exponential decay over n samples */
static inline uint32_t mpow(uint32_t m, int n)
{
    uint32_t r = 65536;
    while (n) {
        if (n & 1) r = (r * m) >> 16;
        m = (m * m) >> 16;
        n >>= 1;
    }
    return r;
}

/* ------------------------------------------------------------------ */
/* the state-variable filter (Simper / zero-delay), fixed point        */
/* ------------------------------------------------------------------ */

typedef struct { int32_t ic1, ic2, a1, a2, a3, k; uint8_t mode; } Svf;

static void svf_set(Svf *f, int cut1023, int res127)
{
    int32_t g, k, den;
    if (cut1023 < 0) cut1023 = 0;
    if (cut1023 > 1023) cut1023 = 1023;
    g = gtab[cut1023];
    k = 8192 - (res127 * 7782) / 127;           /* Q12: 2.0 .. 0.1 */
    den = 4096 + ((g * (g + k)) >> 12);
    f->a1 = (int32_t)((1 << 26) / den);         /* Q14 */
    f->a2 = (g * f->a1) >> 12;
    f->a3 = (g * f->a2) >> 12;
    f->k = k;
}

#define SVF_LIM 120000
static inline int32_t svf_run(Svf *f, int32_t v0)
{
    int32_t v3 = v0 - f->ic2;
    int32_t v1 = (f->a1 * f->ic1 + f->a2 * v3) >> 14;
    int32_t v2 = f->ic2 + ((f->a2 * f->ic1 + f->a3 * v3) >> 14);
    int32_t a = 2 * v1 - f->ic1, b = 2 * v2 - f->ic2;
    if (a > SVF_LIM) a = SVF_LIM; else if (a < -SVF_LIM) a = -SVF_LIM;
    if (b > SVF_LIM) b = SVF_LIM; else if (b < -SVF_LIM) b = -SVF_LIM;
    f->ic1 = a; f->ic2 = b;
    switch (f->mode) {
    case F_HP: return v0 - ((f->k * v1) >> 12) - v2;
    case F_BP: return v1;
    case F_OFF: return v0;
    default: return v2;
    }
}

/* ------------------------------------------------------------------ */
/* synth voices                                                        */
/* ------------------------------------------------------------------ */

enum { ENV_OFF = 0, ENV_A, ENV_D, ENV_S, ENV_R };

typedef struct {
    int      active, gate;
    const Inst *in;
    int      track;
    int32_t  pitch, target;         /* Q8 MIDI */
    int      nosc;
    int32_t  osc_off[CT_UNISON];    /* Q8 pitch offsets */
    uint32_t ph[CT_UNISON], inc[CT_UNISON];
    uint32_t mph[CT_UNISON], minc[CT_UNISON];
    uint32_t subph, subinc;
    int32_t  menv;                  /* FM modulator env, Q16 */
    int32_t  nval;                  /* noise sample and hold */
    uint32_t lfsr;
    int      env_stage;
    int32_t  env;                   /* Q24 */
    int32_t  fenv;                  /* Q16, attack/decay */
    int      fstage;
    uint32_t lfo_ph, pwm_ph;
    Svf      flt;
    int32_t  g_l, g_r;              /* current chunk gains, Q15 */
    int32_t  velvol;                /* Q15 */
    int32_t  gate_left;             /* samples to release, -1 none */
    int32_t  cut_left;              /* samples to a hard cut, -1 none */
    int32_t  retrig_period, retrig_left;
    int      note;                  /* MIDI, as triggered */
    int      cutoff_ovr, pw_ovr;    /* -1 none */
    /* arpeggiator */
    uint8_t  arp_set[8];
    int      arp_n, arp_i, arp_dir;
    int32_t  arp_left, arp_period;
    int32_t  arp_gate_left;
    /* sample playback */
    int      smp;
    uint32_t spos, sfrac, sstep;    /* sstep Q16 */
    /* lofi */
    int      ds_cnt; int32_t ds_hold;
    int      peak;
    int      glide_q;               /* Q16 per chunk factor */
} Voice;

static Voice V[NV];

/* drum voices */
typedef struct {
    int      active, pad, track;
    uint32_t tph, tinc0, tinc;
    int32_t  penv, pdec, pamt;      /* pitch env Q16, decay mult, amount Q8 (-255..2048) */
    uint32_t tamp, tdec; int32_t tlevel; int twave;
    uint32_t namp, ndec; int32_t nlevel; uint32_t lfsr; Svf nf;
    uint32_t mph[6], minc[6]; uint32_t mamp, mdec; int32_t mlevel; int nmetal; Svf mf;
    int32_t  click;
    int      clap_n; int32_t clap_t, clap_gap;
    int32_t  att, att_inc;          /* Q16 attack ramp (shaker) */
    int      slot; uint32_t spos, sfrac, sstep;
    int32_t  g_l, g_r;
    int      crush, ds; int ds_cnt; int32_t ds_hold;
    uint32_t age;
    int      choke;
    int      peak;
} DVoice;

static DVoice D[NDV];

/* click voice: metronome, key clicks, UI beeps */
static struct { uint32_t ph, inc, amp, dec; } Clk;

/* sample preview */
static struct { int slot; uint32_t pos, frac, step; int active; } Prev;

/* ------------------------------------------------------------------ */
/* note start                                                          */
/* ------------------------------------------------------------------ */

static const int8_t chord_iv[CH_COUNT][4] = {
    {0, -1, -1, -1}, {0, 4, 7, -1}, {0, 3, 7, -1}, {0, 7, 12, -1},
    {0, 5, 7, -1}, {0, 4, 7, 11}, {0, 3, 7, 10}, {0, 12, -1, -1}
};

static int chord_notes(int chord, int root, uint8_t *out)
{
    int i, n = 0;
    if (chord <= 0 || chord >= CH_COUNT) { out[0] = (uint8_t)root; return 1; }
    for (i = 0; i < 4; i++) if (chord_iv[chord][i] >= 0) out[n++] = (uint8_t)(root + chord_iv[chord][i]);
    return n;
}

static int32_t step_len;            /* samples per step (Q0) */
static uint32_t step_len_q16;
static void compute_step_len(void);

static void voice_setup_osc(Voice *v, int nnotes, const uint8_t *notes)
{
    const Inst *in = v->in;
    int uni = in->unison < 1 ? 1 : in->unison > CT_UNISON ? CT_UNISON : in->unison;
    int i, n = 0;
    int base = notes[0];
    /* oscillator offsets: chord tones x unison copies, at most CT_UNISON */
    for (i = 0; i < uni && n < CT_UNISON; i++) {
        int j;
        for (j = 0; j < nnotes && n < CT_UNISON; j++) {
            int32_t det = 0;
            if (uni > 1) det = ((2 * i - (uni - 1)) * (int32_t)in->detune * 256) / (100 * (uni - 1));
            v->osc_off[n] = ((notes[j] - base) << 8) + det;
            n++;
        }
    }
    v->nosc = n;
}

static void voice_note(Voice *v, const Inst *in, int track, int midi, int vel, int tvol, int tpan)
{
    uint8_t notes[4];
    int nn, legato = v->active && v->gate && in == v->in && in->glide > 0;
    int pan, i;
    int32_t pl, pr;
    v->in = in;
    v->track = track;
    v->note = midi;
    midi += in->transpose;
    if (midi < 0) midi = 0;
    if (midi > 127) midi = 127;
    v->target = (midi << 8) + (in->fine * 256) / 100;
    if (!legato || !v->active) v->pitch = v->target;
    v->glide_q = in->glide ? (int)(65536 - (65536 * CB) / (CB + (in->glide * in->glide * R) / (127 * 127 * 4) + 1)) : 0;
    nn = chord_notes(in->arp ? CH_OFF : in->chord, midi, notes);
    if (in->arp) {
        /* the arpeggiator walks the chord (or the latched notes) */
        uint8_t cn[4];
        int cnt = chord_notes(in->chord, midi, cn), o;
        if (in->chord == CH_OFF && in->arp == ARP_PLAYED && v->active && v->gate && v->arp_n > 0 && v->arp_n < 8) {
            v->arp_set[v->arp_n++] = (uint8_t)midi;      /* latch: as played */
        } else {
            int octs = in->arp_oct < 1 ? 1 : in->arp_oct > 3 ? 3 : in->arp_oct;
            v->arp_n = 0;
            for (o = 0; o < octs; o++)
                for (i = 0; i < cnt && v->arp_n < 8; i++) v->arp_set[v->arp_n++] = (uint8_t)(cn[i] + 12 * o);
            if (in->chord == CH_OFF && cnt == 1 && octs == 1) {
                /* single note, one octave: arp between root and octave */
                v->arp_set[v->arp_n++] = (uint8_t)(midi + 12);
            }
        }
        v->arp_i = 0; v->arp_dir = 1;
        {
            int rate = in->arp_rate < 1 ? 1 : in->arp_rate;
            v->arp_period = step_len / rate;
            if (v->arp_period < CB) v->arp_period = CB;
        }
        v->arp_left = v->arp_period;
        v->arp_gate_left = (v->arp_period * (in->arp_gate ? in->arp_gate : 50)) / 100;
        nn = 1;
        notes[0] = v->arp_set[0];
        v->target = v->pitch = (notes[0] << 8);
    } else v->arp_n = 0;
    voice_setup_osc(v, nn, notes);
    if (!legato) {
        for (i = 0; i < CT_UNISON; i++) { v->ph[i] = rnd(); v->mph[i] = 0; }
        if (in->unison <= 1) v->ph[0] = 0;
        v->env_stage = ENV_A;
        if (!v->active) v->env = 0;
        v->fstage = ENV_A; v->fenv = 0;
        v->menv = 65535;
        v->lfo_ph = 0;
        v->flt.ic1 = v->flt.ic2 = 0;
    }
    v->gate = 1;
    v->active = 1;
    v->gate_left = -1;
    v->cut_left = -1;
    v->retrig_period = 0;
    v->cutoff_ovr = v->pw_ovr = -1;
    v->flt.mode = in->ftype;
    v->lfsr = 0xACE1u + (uint32_t)track;
    /* sample instruments */
    v->smp = -1;
    if (in->type == IT_SAMPLE && in->sample < CT_MAX_SAMPLES && g_samples[in->sample].used) {
        const Sample *s = &g_samples[in->sample];
        uint32_t ri = pitch_inc((in->root ? in->root : 60) << 8);
        uint64_t base = ((uint64_t)(uint32_t)s->rate << 16) / (uint32_t)R;
        v->smp = in->sample;
        v->spos = 0; v->sfrac = 0;
        v->sstep = ri ? (uint32_t)(base * pitch_inc(midi << 8) / ri) : 65536;
    }
    /* level: velocity x instrument x track, Q15 */
    v->velvol = (int32_t)(((int32_t)vel * in->vol * tvol) / 62);
    pan = in->pan + tpan;
    if (pan < -64) pan = -64;
    if (pan > 63) pan = 63;
    /* balance law: both sides full at the centre */
    pl = pan <= 0 ? 32767 : (63 - pan) * 32767 / 63;
    pr = pan >= 0 ? 32767 : (64 + pan) * 32767 / 64;
    v->g_l = pl; v->g_r = pr;           /* stored as the pan law; gains made per chunk */
    v->ds_cnt = 0;
}

static void voice_release(Voice *v)
{
    if (!v->active) return;
    v->gate = 0;
    v->env_stage = ENV_R;
    v->fstage = ENV_R;
    v->arp_n = 0;
}

/* ------------------------------------------------------------------ */
/* drum voices                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    float f, pamt, pdec_ms, tdec_ms, tlvl;
    float nlvl, ndec_ms; int nmode; float nfreq; int nres;
    float mlvl, mdec_ms; int nmetal;
    float click; int clap; float att_ms;
} DrumModel;

static const DrumModel models[DM_COUNT] = {
    /* f     pamt  pdec  tdec  tlvl  nlvl  ndec mode  nfreq  res  mlvl  mdec nm  click clap att */
    {  52,   3.0f,  32,  320, 1.0f, 0.05f,   6, F_LP, 3000,  10,   0,    0, 0,  0.5f, 0,  0}, /* KICK */
    { 185,   0.6f,  18,   90, 0.55f, 0.8f, 160, F_HP, 1400,  20,   0,    0, 0,  0.2f, 0,  0}, /* SNARE */
    {   0,   0,      0,    0, 0,    0.9f, 180, F_BP, 1150,  60,   0,    0, 0,  0,    3,  0}, /* CLAP */
    {   0,   0,      0,    0, 0,    0.5f,  35, F_HP, 7000,  10, 1.3f,  42, 6,  0,    0,  0}, /* CHAT */
    {   0,   0,      0,    0, 0,    0.5f, 320, F_HP, 7000,  10, 1.3f, 380, 6,  0,    0,  0}, /* OHAT */
    { 115,   0.7f,  55,  280, 1.0f, 0.08f,  20, F_LP, 2500,   0,   0,    0, 0,  0.2f, 0,  0}, /* TOM */
    {1700,   0,      0,   22, 0.6f, 0.3f,   10, F_BP, 3200,  40,   0,    0, 0,  0.8f, 0,  0}, /* RIM */
    {   0,   0,      0,    0, 0,    0,       0, F_BP, 1000,  40, 2.6f, 260, 2,  0,    0,  0}, /* COWBELL */
    {   0,   0,      0,    0, 0,    0.55f,1100, F_HP, 4500,  10, 0.6f,1300, 6,  0,    0,  0}, /* CRASH */
    {   0,   0,      0,    0, 0,    0.2f,  600, F_HP, 8000,  10, 1.6f,1600, 6,  0,    0,  0}, /* RIDE */
    {   0,   0,      0,    0, 0,    2.2f,   70, F_HP, 5000,  10,   0,    0, 0,  0,    0, 25}, /* SHAKER */
    {1600, -0.94f,  70,  160, 0.9f, 0,       0, F_LP, 5000,   0,   0,    0, 0,  0,    0,  0}, /* ZAP */
    { 880,   0,      0,   80, 0.7f, 0,       0, F_LP, 5000,   0,   0,    0, 0,  0,    0,  0}, /* BLIP */
    {   0,   0,      0,    0, 0,    0.9f,  130, F_LP, 9000,   0,   0,    0, 0,  0,    0,  0}, /* NOISE */
    { 310,   0.35f, 14,  210, 0.9f, 0.05f,   8, F_BP, 2000,  20,   0,    0, 0,  0.3f, 0,  0}, /* CONGA */
    {2500,   0,      0,   30, 0.8f, 0,       0, F_LP, 5000,   0,   0,    0, 0,  0.2f, 0,  0}, /* CLAVE */
};

static const float metal_f[6] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};

static uint32_t dec_mult(float ms)
{
    float m;
    if (ms <= 0) return 0;
    m = expf(-6.9077553f / (ms * 0.001f * (float)R));
    if (m > 0.99999f) m = 0.99999f;
    return (uint32_t)(m * 65536.0f);
}

static void drum_setup(DVoice *d, const Pad *p, int vel, int track)
{
    const DrumModel *m = &models[p->model < DM_COUNT ? p->model : 0];
    float tune = powf(2.0f, p->tune / 12.0f);
    float dscale = powf(2.0f, (p->decay - 64) / 32.0f);
    float tscale = powf(2.0f, (p->tone - 64) / 32.0f);
    float lvl = (p->level / 127.0f) * (vel / 127.0f);
    int i, pan;
    memset(d, 0, sizeof *d);
    d->active = 1;
    d->track = track;
    d->slot = -1;
    if (p->path[0] && p->slot >= 0 && p->slot < CT_MAX_SAMPLES && g_samples[p->slot].used) {
        const Sample *s = &g_samples[p->slot];
        d->slot = p->slot;
        d->sstep = (uint32_t)((float)s->rate / (float)R * tune * 65536.0f);
        d->tlevel = (int32_t)(lvl * 32767);
        d->tamp = 65535;
        d->tdec = p->decay >= 120 ? 65536 : dec_mult(60.0f * dscale * 30.0f);
    } else {
        d->tinc0 = (uint32_t)(m->f * tune * (4294967296.0f / (float)R));
        d->tinc = d->tinc0;
        d->pamt = (int32_t)(m->pamt * 256);
        d->penv = 65535;
        d->pdec = (int32_t)dec_mult(m->pdec_ms * (p->model == DM_ZAP ? dscale : 1.0f));
        d->tamp = m->tlvl > 0 ? 65535 : 0;
        d->tdec = dec_mult(m->tdec_ms * dscale);
        d->tlevel = (int32_t)(m->tlvl * lvl * 24000);
        d->twave = p->wave;
        d->namp = m->nlvl > 0 ? 65535 : 0;
        d->ndec = dec_mult(m->ndec_ms * dscale);
        d->nlevel = (int32_t)(m->nlvl * lvl * 20000);
        d->nf.mode = (uint8_t)m->nmode;
        {
            float fc = m->nfreq * tscale;
            int c = (int)(1023.0f * log2f(fc / 20.0f) / 10.0f);
            svf_set(&d->nf, c, m->nres);
        }
        d->nmetal = m->nmetal;
        d->mamp = m->mlvl > 0 ? 65535 : 0;
        d->mdec = dec_mult(m->mdec_ms * dscale);
        d->mlevel = (int32_t)(m->mlvl * lvl * 5000);
        for (i = 0; i < 6; i++) {
            int idx = m->nmetal == 2 ? 4 + i : i;
            if (idx > 5) idx = 5;
            d->minc[i] = (uint32_t)(metal_f[idx] * tune * (m->nmetal == 6 ? 1.0f + p->tone / 254.0f : 1.0f) * (4294967296.0f / (float)R));
            d->mph[i] = rnd();
        }
        d->mf.mode = m->nmetal == 2 ? F_BP : F_HP;
        svf_set(&d->mf, m->nmetal == 2 ? 640 : 830, 30);
        d->click = (int32_t)(m->click * (p->tone / 127.0f + 0.3f) * lvl * 16000);
        d->clap_n = m->clap;
        d->clap_gap = R / 90;
        d->clap_t = d->clap_gap;
        if (m->att_ms > 0) { d->att = 0; d->att_inc = (int32_t)(65536.0f * CB / (m->att_ms * 0.001f * R)) + 1; }
        else d->att = 65536;
        d->lfsr = rnd() | 1;
    }
    pan = p->pan + g_song.track[track & 7].pan;
    if (pan < -64) pan = -64;
    if (pan > 63) pan = 63;
    {
        int32_t tv = g_song.track[track & 7].vol;
        int32_t pl = pan <= 0 ? 32767 : (63 - pan) * 32767 / 63;
        int32_t pr = pan >= 0 ? 32767 : (64 + pan) * 32767 / 64;
        d->g_l = pl * tv / 127 * 3 / 4;
        d->g_r = pr * tv / 127 * 3 / 4;
    }
    d->crush = p->crush;
    d->choke = p->choke;
    d->peak = 0;
}

int drum_voice_trigger(int pad, int vel, int track)
{
    const Pad *p;
    int i, best = 0;
    uint32_t oldest = 0;
    if (pad < 0 || pad >= CT_PADS) return -1;
    p = &g_song.kit.pad[pad];
    /* choke groups (closed hat cuts the open hat) */
    if (p->choke) for (i = 0; i < NDV; i++)
        if (D[i].active && D[i].choke == p->choke) D[i].active = 0;
    /* the same pad on the same track retriggers its own voice */
    for (i = 0; i < NDV; i++) if (D[i].active && D[i].pad == pad && D[i].track == track) { best = i; goto go; }
    for (i = 0; i < NDV; i++) {
        if (!D[i].active) { best = i; goto go; }
        if (D[i].age > oldest) { oldest = D[i].age; best = i; }
    }
go:
    drum_setup(&D[best], p, vel, track);
    D[best].pad = pad;
    return best;
}

static inline int32_t dsample(DVoice *d)
{
    int32_t s = 0;
    if (d->slot >= 0) {
        const Sample *sm = &g_samples[d->slot];
        int32_t a, b;
        if (!sm->used || d->spos + 1 >= (uint32_t)sm->len) { d->active = 0; return 0; }
        a = sm->data[d->spos]; b = sm->data[d->spos + 1];
        s = a + (((b - a) * (int32_t)(d->sfrac >> 1)) >> 15);
        d->sfrac += d->sstep;
        d->spos += d->sfrac >> 16;
        d->sfrac &= 0xFFFF;
        s = (s * d->tlevel) >> 15;
        s = (int32_t)(((int64_t)s * d->tamp) >> 16);
        d->tamp = (d->tamp * d->tdec) >> 16;
        return s;
    }
    if (d->tamp) {
        int32_t o;
        d->tph += d->tinc;
        switch (d->twave) {
        case 1: { int32_t t = (int32_t)(d->tph >> 16); o = (t < 32768 ? t * 2 - 32768 : (65535 - t) * 2 - 32768); break; }
        case 2: o = (d->tph & 0x80000000u) ? -26000 : 26000; break;
        default: o = sine_t[d->tph >> 22];
        }
        s += (int32_t)(((int64_t)o * d->tlevel >> 15) * d->tamp >> 16);
        d->tamp = (d->tamp * d->tdec) >> 16;
    }
    if (d->namp) {
        int32_t nz, y;
        d->lfsr ^= d->lfsr << 13; d->lfsr ^= d->lfsr >> 17; d->lfsr ^= d->lfsr << 5;
        nz = (int32_t)(d->lfsr >> 17) - 16384;
        y = svf_run(&d->nf, nz);
        s += (int32_t)(((int64_t)y * d->nlevel >> 14) * d->namp >> 16);
        if (d->clap_n > 0) {
            if (--d->clap_t <= 0) { d->clap_n--; d->clap_t = d->clap_gap; d->namp = 65535; }
            else d->namp = (d->namp * 65000u) >> 16;     /* fast burst decay */
        } else d->namp = (d->namp * d->ndec) >> 16;
    }
    if (d->mamp) {
        int i, n = d->nmetal == 2 ? 2 : 6;
        int32_t sum = 0, y;
        for (i = 0; i < n; i++) { d->mph[i] += d->minc[i]; sum += (d->mph[i] & 0x80000000u) ? -4096 : 4096; }
        y = svf_run(&d->mf, sum);
        s += (int32_t)(((int64_t)y * d->mlevel >> 12) * d->mamp >> 16);
        d->mamp = (d->mamp * d->mdec) >> 16;
    }
    if (d->click) { s += d->click; d->click = (d->click * 3) / 4; }
    if (d->att < 65536) s = (s * d->att) >> 16;
    if (!d->tamp && d->namp < 8 && d->mamp < 8 && d->clap_n <= 0 && !d->click) d->active = 0;
    if (d->namp < 8 && d->clap_n <= 0) d->namp = 0;
    if (d->mamp < 8) d->mamp = 0;
    if (d->tamp < 8) d->tamp = 0;
    return s;
}

static void drum_control(DVoice *d, int n)
{
    if (d->slot >= 0) return;
    if (d->pamt) {
        int32_t mul = (d->pamt * (d->penv >> 4)) >> 12;     /* Q8 */
        int64_t inc = (int64_t)d->tinc0 + (((int64_t)d->tinc0 * mul) >> 8);
        if (inc < 0) inc = 0;
        if (inc > 0x7FFFFFFF) inc = 0x7FFFFFFF;
        d->tinc = (uint32_t)inc;
        d->penv = (int32_t)((d->penv * mpow((uint32_t)d->pdec, n)) >> 16);
    }
    if (d->att < 65536) { d->att += d->att_inc * n / CB; if (d->att > 65536) d->att = 65536; }
    d->age += (uint32_t)n;
}

int drum_render(const Pad *p, int rate, int16_t *out, int max)
{
    DVoice d;
    int saved = R, i, n = 0, last = 0;
    int32_t (*room)[2048] = (int32_t (*)[2048])calloc(4, sizeof(int32_t) * 2048);
    int rp[4] = {0, 0, 0, 0};
    static const int rlen[4] = {1557, 1617, 1491, 1422};
    Pad q = *p;
    q.path[0] = 0;
    if (rate != R) { R = rate; build_tables(); }
    if (!room) q.room = 0;
    drum_setup(&d, &q, 127, 0);
    d.g_l = d.g_r = 32767;
    for (i = 0; i < max; i++) {
        int32_t s, w = 0;
        int j;
        if ((i % CB) == 0) drum_control(&d, CB);
        s = d.active ? dsample(&d) : 0;
        if (q.room) {
            for (j = 0; j < 4; j++) {
                int L = rlen[j] * rate / 22050;
                int32_t y = room[j][rp[j]];
                if (L > 2048) L = 2048;
                room[j][rp[j]] = s / 4 + (y * 5) / 8;
                w += y;
                if (++rp[j] >= L) rp[j] = 0;
            }
            s += (w * q.room) / 256;
        }
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        out[i] = (int16_t)s;
        if (s > 64 || s < -64) last = i;
        n = i + 1;
        if (!d.active && i - last > rate / 10) break;
    }
    if (saved != R) { R = saved; build_tables(); }
    free(room);
    return last + 1 < n ? last + 1 : n;
}

/* ------------------------------------------------------------------ */
/* voice control rate                                                  */
/* ------------------------------------------------------------------ */

static void voice_control(Voice *v, int n, int32_t *gl, int32_t *gr, int32_t *pwth)
{
    const Inst *in = v->in;
    int32_t env16, cut, amp, lfo = 0;
    int i;
    /* arpeggiator */
    if (v->arp_n > 0) {
        v->arp_left -= n;
        v->arp_gate_left -= n;
        if (v->arp_gate_left <= 0 && v->env_stage != ENV_R && v->gate) { v->env_stage = ENV_R; }
        if (v->arp_left <= 0) {
            int nn = v->arp_n, idx;
            v->arp_left += v->arp_period;
            v->arp_gate_left = (v->arp_period * (in->arp_gate ? in->arp_gate : 50)) / 100;
            switch (in->arp) {
            case ARP_DOWN: v->arp_i = (v->arp_i + nn - 1) % nn; idx = v->arp_i; break;
            case ARP_UPDOWN:
                if (nn > 1) {
                    v->arp_i += v->arp_dir;
                    if (v->arp_i >= nn) { v->arp_i = nn - 2; v->arp_dir = -1; }
                    if (v->arp_i < 0) { v->arp_i = 1; v->arp_dir = 1; }
                }
                idx = v->arp_i; break;
            case ARP_RANDOM: idx = (int)(rnd() % (uint32_t)nn); break;
            default: v->arp_i = (v->arp_i + 1) % nn; idx = v->arp_i; break;
            }
            {
                int up = 0;
                if (in->arp == ARP_UP || in->arp == ARP_DOWN || in->arp == ARP_UPDOWN) {
                    /* sort for up/down: the set is small */
                    uint8_t s[8]; int a, b;
                    memcpy(s, v->arp_set, (size_t)nn);
                    for (a = 1; a < nn; a++) for (b = a; b > 0 && s[b - 1] > s[b]; b--) { uint8_t t = s[b]; s[b] = s[b - 1]; s[b - 1] = t; }
                    up = s[idx];
                } else up = v->arp_set[idx];
                v->target = v->pitch = up << 8;
            }
            if (v->gate) { v->env_stage = ENV_A; v->fstage = ENV_A; v->fenv = 0; v->menv = 65535; }
        }
    }
    /* gate length, retrigger, cut */
    if (v->gate_left >= 0) { v->gate_left -= n; if (v->gate_left < 0) voice_release(v); }
    if (v->cut_left >= 0) { v->cut_left -= n; if (v->cut_left < 0) { v->env = 0; v->env_stage = ENV_OFF; v->active = 0; } }
    if (v->retrig_period > 0) {
        v->retrig_left -= n;
        if (v->retrig_left <= 0) { v->retrig_left += v->retrig_period; v->env_stage = ENV_A; v->env = 0; v->spos = 0; v->sfrac = 0; }
    }
    /* amplitude envelope */
    switch (v->env_stage) {
    case ENV_A:
        v->env += (int32_t)(lin_rate[in->atk] * (uint32_t)n);
        if (v->env >= (1 << 24)) { v->env = (1 << 24) - 1; v->env_stage = ENV_D; }
        break;
    case ENV_D: {
        int32_t sus = (int32_t)in->sus << 17;
        v->env = sus + (int32_t)(((int64_t)(v->env - sus) * mpow(expm[in->dec], n)) >> 16);
        if (v->env - sus < 4096) { v->env = sus; v->env_stage = ENV_S; }
        if (sus == 0 && v->env < 4096) { v->env = 0; v->env_stage = ENV_OFF; v->active = 0; }
        break;
    }
    case ENV_S: break;
    case ENV_R:
        v->env = (int32_t)(((int64_t)v->env * mpow(expm[in->rel], n)) >> 16);
        if (v->env < 4096) { v->env = 0; v->env_stage = ENV_OFF; v->active = v->arp_n > 0 && v->gate; }
        break;
    default: break;
    }
    /* filter envelope: attack then decay to zero */
    if (v->fstage == ENV_A) {
        v->fenv += (int32_t)((lin_rate[in->fatk] * (uint32_t)n) >> 8);
        if (v->fenv >= 65535) { v->fenv = 65535; v->fstage = ENV_D; }
    } else v->fenv = (int32_t)(((int64_t)v->fenv * mpow(expm[in->fdec], n)) >> 16);
    /* FM modulator envelope */
    if (in->fm_dec) v->menv = (int32_t)(((int64_t)v->menv * mpow(expm[in->fm_dec], n)) >> 16);
    /* LFO */
    if (in->lfo_depth) {
        uint32_t linc = (uint32_t)((in->lfo_rate + 1) * (in->lfo_rate + 1)) * (uint32_t)(4294967u / (uint32_t)R) / 16u;
        v->lfo_ph += linc * (uint32_t)n;
        lfo = (sine_t[v->lfo_ph >> 22] * in->lfo_depth) >> 7;    /* +-32767 * depth */
    }
    /* glide */
    if (v->pitch != v->target) {
        if (v->glide_q) {
            int32_t d = v->target - v->pitch;
            int32_t nd = (int32_t)(((int64_t)d * v->glide_q) >> 16);
            if (nd == d) nd = d > 0 ? d - 1 : d + 1;
            v->pitch = v->target - nd;
            if (abs(nd) < 2) v->pitch = v->target;
        } else v->pitch = v->target;
    }
    {
        int32_t p = v->pitch + g_master_transpose * 256;
        if (in->lfo_target == LT_PITCH && in->lfo_depth) p += lfo / 64;
        for (i = 0; i < v->nosc; i++) {
            v->inc[i] = pitch_inc(p + v->osc_off[i]);
            if (in->wave == W_FM) v->minc[i] = (uint32_t)(((uint64_t)v->inc[i] * (in->fm_ratio ? in->fm_ratio : 2)) >> 1);
        }
        v->subinc = pitch_inc(p - (12 << 8));
        if (v->smp >= 0 && v->nosc) {
            const Sample *s = &g_samples[v->smp];
            uint32_t ri = pitch_inc((in->root ? in->root : 60) << 8);
            uint64_t base = ((uint64_t)(uint32_t)s->rate << 16) / (uint32_t)R;
            if (ri) v->sstep = (uint32_t)(base * pitch_inc(p) / ri);
        }
    }
    /* pulse width (with PWM) */
    {
        int32_t pw = v->pw_ovr >= 0 ? v->pw_ovr : in->pw;
        if (in->pwm_depth) {
            uint32_t pinc = (uint32_t)((in->pwm_rate + 1) * (in->pwm_rate + 1)) * (uint32_t)(4294967u / (uint32_t)R) / 16u;
            v->pwm_ph += pinc * (uint32_t)n;
            pw += (sine_t[v->pwm_ph >> 22] * in->pwm_depth) >> 16;
        }
        if (in->lfo_target == LT_PW && in->lfo_depth) pw += lfo >> 10;
        if (pw < 2) pw = 2;
        if (pw > 126) pw = 126;
        *pwth = pw;
    }
    /* filter */
    cut = (v->cutoff_ovr >= 0 ? v->cutoff_ovr : in->cutoff) * 8;
    cut += (in->fenv * (v->fenv >> 4)) >> 9;         /* +-64 * 4096 / 512 = 512 */
    if (in->lfo_target == LT_CUTOFF && in->lfo_depth) cut += lfo >> 7;
    /* key tracking: half */
    cut += ((v->pitch >> 8) - 60) * 4;
    svf_set(&v->flt, cut, in->res);
    /* gains */
    env16 = v->env >> 8;
    amp = (int32_t)(((int64_t)env16 * v->velvol) >> 16);
    if (in->lfo_target == LT_AMP && in->lfo_depth) amp = (amp * (65536 - ((32767 - lfo / 2) >> 1))) >> 16;
    {
        static const int16_t ugain[5] = {32767, 32767, 23170, 18918, 16384};
        amp = (amp * ugain[v->nosc > 4 ? 4 : v->nosc]) >> 15;
    }
    *gl = (amp * v->g_l) >> 15;
    *gr = (amp * v->g_r) >> 15;
}

/* ------------------------------------------------------------------ */
/* the mix                                                             */
/* ------------------------------------------------------------------ */

static int32_t mixL[CB], mixR[CB], sendb[CB];
static int16_t *dly;                /* delay line (mono) */
static int dly_len, dly_pos;
static int32_t comp_env = 0, comp_gain = 65536;
static int master_ds_cnt; static int32_t master_ds_l, master_ds_r;
static int32_t prev_gl[NV], prev_gr[NV];

static inline int32_t crush(int32_t s, int bits)
{
    int sh;
    if (bits <= 0 || bits >= 16) return s;
    sh = 16 - bits;
    return (s >> sh) << sh;
}

static void render_voice(Voice *v, int vi, int n)
{
    const Inst *in = v->in;
    int32_t gl, gr, pwth, dgl, dgr, g0l, g0r;
    uint32_t pwt;
    int i, o;
    int crushb = in->crush, ds = in->downsample;
    int send = in->delay_send + g_song.track[v->track & 7].delay_send;
    int32_t peak = v->peak;
    const Track *tr = &g_song.track[v->track & 7];
    if (tr->crush) crushb = tr->crush;
    if (tr->downsample) ds = tr->downsample;
    voice_control(v, n, &gl, &gr, &pwth);
    pwt = (uint32_t)pwth << 25;
    g0l = prev_gl[vi]; g0r = prev_gr[vi];
    dgl = (gl - g0l) / n; dgr = (gr - g0r) / n;
    for (i = 0; i < n; i++) {
        int32_t s = 0, y;
        if (v->smp >= 0) {
            const Sample *sm = &g_samples[v->smp];
            int32_t a, b;
            if (!sm->used) { v->active = 0; break; }
            if (v->spos + 1 >= (uint32_t)sm->len) {
                if (in->loop && sm->loop_end > sm->loop_start + 1) v->spos = (uint32_t)sm->loop_start;
                else if (in->loop) v->spos = 0;
                else { v->active = 0; break; }
            }
            if (in->loop && sm->loop_end > sm->loop_start + 1 && v->spos >= (uint32_t)sm->loop_end) v->spos = (uint32_t)sm->loop_start;
            a = sm->data[v->spos]; b = sm->data[v->spos + 1];
            s = (a + (((b - a) * (int32_t)(v->sfrac >> 1)) >> 15)) >> 1;
            v->sfrac += v->sstep;
            v->spos += v->sfrac >> 16;
            v->sfrac &= 0xFFFF;
        } else {
            for (o = 0; o < v->nosc; o++) {
                uint32_t ph = (v->ph[o] += v->inc[o]);
                switch (in->wave) {
                case W_PULSE: s += ph < pwt ? 8192 : -8192; break;
                case W_SAW: s += ((int32_t)(ph >> 16) - 32768) >> 2; break;
                case W_TRI: { int32_t t = (int32_t)(ph >> 16); s += (t < 32768 ? t * 2 - 32768 : (65535 - t) * 2 - 32768) >> 2; break; }
                case W_SINE: s += sine_t[ph >> 22] >> 2; break;
                case W_NOISE:
                    if (ph < v->inc[o]) {
                        v->lfsr ^= v->lfsr << 13; v->lfsr ^= v->lfsr >> 17; v->lfsr ^= v->lfsr << 5;
                        v->nval = (int32_t)(v->lfsr >> 18) - 8192;
                    }
                    s += v->nval; break;
                case W_FM: {
                    uint32_t mp = (v->mph[o] += v->minc[o]);
                    int32_t mod = sine_t[mp >> 22];
                    int32_t idx = (in->fm_index * (v->menv >> 1)) >> 7;     /* 0..32767 */
                    s += sine_t[(ph + ((uint32_t)(mod * idx) << 2)) >> 22] >> 2;
                    break;
                }
                }
            }
            if (in->sub) {
                v->subph += v->subinc;
                s += (v->subph & 0x80000000u ? -64 : 64) * in->sub;
            }
        }
        if (in->drive) {
            int32_t dr = s + ((s * in->drive) >> 5);
            if (dr > 16000) dr = 16000 + ((dr - 16000) >> 3);
            if (dr < -16000) dr = -16000 + ((dr + 16000) >> 3);
            s = dr;
        }
        y = svf_run(&v->flt, s >> 1) << 1;
        if (ds > 1) {
            if (v->ds_cnt <= 0) { v->ds_hold = y; v->ds_cnt = ds; }
            v->ds_cnt--;
            y = v->ds_hold;
        }
        if (crushb) y = crush(y, crushb);
        {
            int32_t l = (y * (g0l >> 1)) >> 14, r = (y * (g0r >> 1)) >> 14;
            mixL[i] += l; mixR[i] += r;
            if (send) sendb[i] += ((l + r) >> 1) * send >> 7;
            if (l > peak) peak = l; else if (-l > peak) peak = -l;
        }
        g0l += dgl; g0r += dgr;
    }
    prev_gl[vi] = gl; prev_gr[vi] = gr;
    v->peak = peak;
    if (!v->active) { prev_gl[vi] = prev_gr[vi] = 0; v->env = 0; v->env_stage = ENV_OFF; }
}

static void render_drum(DVoice *d, int n)
{
    int i;
    int32_t peak = d->peak;
    const Track *tr = &g_song.track[d->track & 7];
    int ds = tr->downsample, cb = d->crush ? d->crush : tr->crush;
    int send = tr->delay_send;
    drum_control(d, n);
    for (i = 0; i < n && d->active; i++) {
        int32_t s = dsample(d), l, r;
        if (ds > 1) { if (d->ds_cnt <= 0) { d->ds_hold = s; d->ds_cnt = ds; } d->ds_cnt--; s = d->ds_hold; }
        if (cb) s = crush(s, cb);
        l = (s * d->g_l) >> 15; r = (s * d->g_r) >> 15;
        mixL[i] += l; mixR[i] += r;
        if (send) sendb[i] += ((l + r) >> 1) * send >> 7;
        if (l > peak) peak = l; else if (-l > peak) peak = -l;
    }
    d->peak = peak;
}

/* ------------------------------------------------------------------ */
/* looper                                                              */
/* ------------------------------------------------------------------ */

static struct {
    volatile int state;             /* 0 idle, 1 armed, 2 recording, 3 looping */
    int bars;
    int slot;
    int32_t len, pos, target;
    int level;
} Lp = {0, 0, -1, 0, 0, 0, 100};

int looper_state(void) { return Lp.state; }
void looper_set_level(int v) { Lp.level = v < 0 ? 0 : v > 127 ? 127 : v; }

int looper_arm(int bars)
{
    int32_t len;
    if (bars < 1) bars = 1;
    if (bars > 8) bars = 8;
    looper_clear();
    compute_step_len();
    len = step_len * g_song.steps_per_beat * 4 * bars;
    if (len <= 0) return 0;
    Lp.slot = smp_alloc("loop", len, R);
    if (Lp.slot < 0) {
        /* not enough memory: try fewer bars */
        while (bars > 1 && Lp.slot < 0) { bars--; len = step_len * g_song.steps_per_beat * 4 * bars; Lp.slot = smp_alloc("loop", len, R); }
        if (Lp.slot < 0) return 0;
    }
    Lp.bars = bars;
    Lp.target = len;
    Lp.pos = 0;
    Lp.state = 1;
    return bars;
}

void looper_stop(void) { if (Lp.state == 3 || Lp.state == 2) Lp.state = 0; }

void looper_clear(void)
{
    int s = Lp.slot;
    Lp.state = 0;
    Lp.slot = -1;
    if (s >= 0 && g_samples[s].used && strcmp(g_samples[s].name, "loop") == 0) smp_free(s);
}

int looper_to_sample(const char *name)
{
    int s = Lp.slot;
    if (s < 0 || Lp.state < 3) return -1;
    Lp.state = 0;
    Lp.slot = -1;
    strncpy(g_samples[s].name, name, sizeof g_samples[s].name - 1);
    g_samples[s].loop_start = 0;
    g_samples[s].loop_end = g_samples[s].len;
    return s;
}

/* ------------------------------------------------------------------ */
/* commands from the UI                                                */
/* ------------------------------------------------------------------ */

enum { C_PLAY = 1, C_STOP, C_NOTE, C_PAD, C_CLICK, C_FILL, C_PREVIEW, C_KILL, C_QUEUE };
typedef struct { uint8_t type; int16_t a, b, c, d; } Cmd;
static Cmd cq[32];
static volatile uint32_t cq_head, cq_tail;

static void push(int type, int a, int b, int c, int d)
{
    uint32_t t = cq_tail;
    if (t - cq_head >= 32) return;          /* full: drop */
    cq[t & 31].type = (uint8_t)type;
    cq[t & 31].a = (int16_t)a; cq[t & 31].b = (int16_t)b;
    cq[t & 31].c = (int16_t)c; cq[t & 31].d = (int16_t)d;
    __sync_synchronize();
    cq_tail = t + 1;
}

void eng_play(int mode, int pat, int row) { push(C_PLAY, mode, pat, row, 0); }
void eng_stop(void) { push(C_STOP, 0, 0, 0, 0); }
void eng_queue_pattern(int pat) { push(C_QUEUE, pat, 0, 0, 0); }
void eng_live_note(int track, int note, int vel, int inst) { push(C_NOTE, track, note, vel, inst); }
void eng_live_pad(int pad, int vel) { push(C_PAD, pad, vel, 0, 0); }
void eng_click(int strong) { push(C_CLICK, strong, 0, 0, 0); }
void eng_fill_next(void) { push(C_FILL, 0, 0, 0, 0); }
void eng_preview_sample(int slot, int note) { push(C_PREVIEW, slot, note, 0, 0); }
void eng_kill_all(void) { push(C_KILL, 0, 0, 0, 0); }

/* ------------------------------------------------------------------ */
/* the sequencer                                                       */
/* ------------------------------------------------------------------ */

static int32_t to_next_step;        /* samples until the next grid step */
static uint32_t step_frac;          /* Q16 remainder */
static int32_t pend[CT_TRACKS];     /* samples until a delayed trigger, -1 none */
static Cell pend_cell[CT_TRACKS];
static int pend_tr[CT_TRACKS];
static int cur_transpose;
static int fill_active;
static int live_rr;

static void compute_step_len(void)
{
    int bpm = g_song.bpm < 20 ? 20 : g_song.bpm > 400 ? 400 : g_song.bpm;
    int spb = g_song.steps_per_beat < 1 ? 4 : g_song.steps_per_beat;
    step_len_q16 = (uint32_t)(((uint64_t)R * 60u << 16) / (uint32_t)(bpm * spb));
    step_len = (int32_t)(step_len_q16 >> 16);
}

static int track_audible(int t)
{
    int i, any_solo = 0;
    for (i = 0; i < CT_TRACKS; i++) if (g_song.track[i].solo) any_solo = 1;
    if (any_solo) return g_song.track[t].solo;
    return !g_song.track[t].mute;
}

/* groove: per step timing offset in % of a step (0..66) */
static int groove_delay(int row)
{
    int odd = row & 1, pct = 0;
    switch (g_song.groove) {
    case GR_SWING: pct = odd ? (g_song.swing * 2) / 3 : 0; break;
    case GR_SHUFFLE: pct = odd ? 33 : 0; break;
    case GR_DOTTED: pct = odd ? 50 : 0; break;
    case GR_HUMAN: pct = (int)(rnd() % 9); break;
    case GR_PUSH: pct = odd ? 0 : 12; break;            /* off-beats early = on-beats late */
    case GR_LAZY: pct = (row % 4 == 2) ? 20 : (odd ? 10 : 0); break;
    default: pct = odd ? (g_song.swing * 2) / 3 : 0; break;   /* straight + swing */
    }
    return (int)(((int64_t)step_len * pct) / 100);
}

static int groove_vel(int row, int vel)
{
    if (g_song.groove == GR_HUMAN) vel += (int)(rnd() % 17) - 8;
    if (g_song.groove == GR_SHUFFLE || g_song.groove == GR_DOTTED) { if (row & 1) vel = vel * 85 / 100; }
    return vel < 1 ? 1 : vel > 127 ? 127 : vel;
}

static void trigger(int t, const Cell *c, int row)
{
    int ino = c->inst ? c->inst : g_song.track[t].inst;
    const Inst *in;
    Voice *v = &V[t];
    int vel, midi;
    if (ino < 1 || ino > CT_MAX_INST) ino = 1;
    in = &g_song.inst[ino - 1];
    /* effects that apply with or without a note */
    switch (c->fx) {
    case 'T': if (c->fxv >= 20) { g_song.bpm = c->fxv; compute_step_len(); } break;
    case 'V': g_song.track[t].vol = c->fxv > 127 ? 127 : c->fxv; break;
    case 'P': g_song.track[t].pan = (int8_t)((c->fxv > 127 ? 127 : c->fxv) - 64); break;
    case 'S': g_song.track[t].delay_send = c->fxv > 127 ? 127 : c->fxv; break;
    case 'B': g_song.track[t].crush = c->fxv & 15; break;
    case 'C': v->cutoff_ovr = c->fxv & 127; break;
    case 'W': v->pw_ovr = c->fxv & 127; break;
    }
    if (c->note == NOTE_EMPTY) return;
    if (c->note == NOTE_OFF) { voice_release(v); return; }
    if (!track_audible(t)) return;
    vel = c->vel == VEL_DEFAULT ? 100 : c->vel;
    vel = groove_vel(row, vel);
    midi = NOTE_MIDI(c->note);
    if (in->type == IT_KIT) {
        int pad = (midi - 36) & 15;
        drum_voice_trigger(pad, vel, t);
        if (c->fx == 'R' && c->fxv > 1) {
            /* drum retrigger: re-hit through the track voice timer */
            v->retrig_period = step_len / (c->fxv > 16 ? 16 : c->fxv);
        }
        return;
    }
    midi += cur_transpose + g_song.transpose;
    if (c->fx == 'G') {
        Inst tmp;   /* glide to this note: one-off portamento */
        (void)tmp;
        if (v->active && v->gate) {
            v->target = (midi + in->transpose) << 8;
            v->glide_q = (int)(65536 - (65536 * CB) / (CB + (c->fxv * c->fxv * R) / (127 * 127 * 4) + 1));
            return;
        }
    }
    voice_note(v, in, t, midi, vel, g_song.track[t].vol, g_song.track[t].pan);
    if (c->len) v->gate_left = step_len * c->len - step_len / 8;
    if (c->fx == 'K') v->cut_left = (step_len * (c->fxv ? c->fxv : 1)) / 16;
    if (c->fx == 'R' && c->fxv > 1) { v->retrig_period = step_len / (c->fxv > 16 ? 16 : c->fxv); v->retrig_left = v->retrig_period; }
    if (c->fx == 'C') v->cutoff_ovr = c->fxv & 127;
    if (c->fx == 'W') v->pw_ovr = c->fxv & 127;
}

/* a generated drum fill for the last bar (performance mode, 'F') */
static int fill_cell(int t, int row_in_bar, int bar_len, Cell *out)
{
    const Inst *in = &g_song.inst[(g_song.track[t].inst ? g_song.track[t].inst : 1) - 1];
    int first_kit = -1, i;
    if (in->type != IT_KIT) return 0;
    for (i = 0; i < CT_TRACKS; i++) {
        const Inst *x = &g_song.inst[(g_song.track[i].inst ? g_song.track[i].inst : 1) - 1];
        if (x->type == IT_KIT) { first_kit = i; break; }
    }
    memset(out, 0, sizeof *out);
    out->vel = VEL_DEFAULT; out->prob = 100;
    if (t != first_kit) return 1;           /* other drum tracks drop out */
    {
        int half = bar_len / 2, hit = 0, pad = 1;
        if (row_in_bar < half) hit = (row_in_bar % 2) == 0;
        else hit = 1;
        if (row_in_bar >= bar_len - 4) pad = 5 + ((bar_len - 1 - row_in_bar) & 1);   /* toms */
        if (row_in_bar == 0) pad = 0;
        if (hit) {
            out->note = (uint8_t)(36 + pad + 1);
            out->vel = (uint8_t)(70 + row_in_bar * 50 / bar_len);
            if (row_in_bar >= bar_len - 2) { out->fx = 'R'; out->fxv = 2; }
        }
    }
    return 1;
}

static Pattern *cur_pat(void)
{
    int p = g_seq.pat;
    if (p < 0 || p >= CT_MAX_PAT) return 0;
    return g_song.pat[p];
}

static void song_locate(void)
{
    /* find the pattern for the current order / chain position */
    int guard = 0;
    for (;;) {
        int ch;
        const ChainEntry *e;
        if (++guard > 2000) { g_seq.mode = PLAY_STOP; return; }
        if (g_seq.order_pos >= CT_ORDER_LEN || g_song.order[g_seq.order_pos] < 0) {
            if (g_seq.order_pos == 0) { g_seq.mode = PLAY_PATTERN; return; }
            g_seq.order_pos = 0; g_seq.chain_pos = 0; g_seq.chain_rep = 0;
            continue;
        }
        ch = g_song.order[g_seq.order_pos];
        if (ch < 0 || ch >= CT_MAX_CHAIN || g_seq.chain_pos >= CT_CHAIN_LEN) { g_seq.order_pos++; g_seq.chain_pos = 0; g_seq.chain_rep = 0; continue; }
        e = &g_song.chain[ch].e[g_seq.chain_pos];
        if (!e->used || e->pat >= CT_MAX_PAT || !g_song.pat[e->pat]) {
            if (g_seq.chain_pos == 0) { g_seq.order_pos++; g_seq.chain_rep = 0; continue; }
            g_seq.order_pos++; g_seq.chain_pos = 0; g_seq.chain_rep = 0; continue;
        }
        g_seq.pat = e->pat;
        cur_transpose = e->transpose;
        return;
    }
}

static void pattern_end(void)
{
    g_seq.row = 0;
    if (g_seq.mode == PLAY_SONG) {
        int ch = g_song.order[g_seq.order_pos];
        const ChainEntry *e = (ch >= 0 && ch < CT_MAX_CHAIN) ? &g_song.chain[ch].e[g_seq.chain_pos] : 0;
        g_seq.chain_rep++;
        if (!e || g_seq.chain_rep >= (e->repeat ? e->repeat : 1)) {
            g_seq.chain_rep = 0;
            g_seq.chain_pos++;
        }
        song_locate();
        return;
    }
    if (g_seq.qhead != g_seq.qtail) {
        int q = g_seq.queue[g_seq.qhead & 15];
        g_seq.qhead++;
        if ((q & 0xFF) < CT_MAX_PAT && g_song.pat[q & 0xFF]) g_seq.pat = q & 0xFF;
        if (q >> 8) {
            int sc = (q >> 8) - 1, i;
            if (sc >= 0 && sc < CT_SCENES && g_song.scene[sc].used)
                for (i = 0; i < CT_TRACKS; i++) g_song.track[i].mute = (g_song.scene[sc].mutes >> i) & 1;
        }
    }
}

static void seq_step(void)
{
    Pattern *p;
    int t, spbar = (g_song.steps_per_beat ? g_song.steps_per_beat : 4) * 4;
    if (g_seq.count_in > 0) {
        int beat = g_song.steps_per_beat ? g_song.steps_per_beat : 4;
        g_seq.count_in--;
        if ((g_seq.count_in + 1) % beat == 0) {
            int strong = ((g_seq.count_in + 1) / beat) % 4 == 0;
            Clk.ph = 0; Clk.inc = pitch_inc((strong ? 96 : 84) << 8); Clk.amp = 65535; Clk.dec = dec_mult(30);
        }
        return;
    }
    if (g_stop_at_tick && g_seq.ticks >= g_stop_at_tick) {
        int i;
        g_seq.mode = PLAY_STOP;
        for (i = 0; i < NV; i++) voice_release(&V[i]);
        return;
    }
    p = cur_pat();
    if (!p) { g_seq.mode = PLAY_STOP; return; }
    if (g_seq.row >= p->len) pattern_end();
    if (g_seq.mode == PLAY_STOP) return;
    p = cur_pat();
    if (!p) { g_seq.mode = PLAY_STOP; return; }
    if (g_seq.row % spbar == 0) {
        g_seq.bar++;
        if (g_seq.fill && g_seq.row == p->len - spbar) { fill_active = 1; g_seq.fill = 0; }
        else if (g_seq.row == 0 || g_seq.row % spbar == 0) { if (fill_active && g_seq.row == 0) fill_active = 0; }
        if (Lp.state == 1 && g_seq.row % spbar == 0) { Lp.state = 2; Lp.pos = 0; }
    }
    if (g_metronome && g_seq.row % (g_song.steps_per_beat ? g_song.steps_per_beat : 4) == 0) {
        int strong = g_seq.row % spbar == 0;
        Clk.ph = 0; Clk.inc = pitch_inc((strong ? 96 : 84) << 8); Clk.amp = 40000; Clk.dec = dec_mult(25);
    }
    for (t = 0; t < CT_TRACKS; t++) {
        const Cell *c = &p->c[g_seq.row][t];
        Cell fc;
        int d;
        if (fill_active) {
            int rib = g_seq.row - (p->len - spbar);
            if (rib >= 0 && fill_cell(t, rib, spbar, &fc)) c = &fc;
        }
        if (c->note == NOTE_EMPTY && !c->fx) continue;
        if (c->note != NOTE_EMPTY && c->note != NOTE_OFF && c->prob && c->prob < 100 && (int)(rnd() % 100) >= c->prob) continue;
        d = groove_delay(g_seq.row);
        if (c->fx == 'D') d += (step_len * (c->fxv & 15)) / 16;
        if (d > 0) { pend[t] = d; pend_cell[t] = *c; pend_tr[t] = g_seq.row; }
        else trigger(t, c, g_seq.row);
    }
    g_seq.row++;
    g_seq.ticks++;
}

static void process_cmds(void)
{
    compute_step_len();             /* tempo edits apply at once */
    while (cq_head != cq_tail) {
        Cmd c = cq[cq_head & 31];
        __sync_synchronize();
        cq_head++;
        switch (c.type) {
        case C_PLAY: {
            int i, spbar = (g_song.steps_per_beat ? g_song.steps_per_beat : 4) * 4;
            g_seq.mode = c.a;
            g_seq.pat = c.b;
            g_seq.row = c.c;
            g_seq.bar = 0;
            g_seq.ticks = 0;
            g_seq.qhead = g_seq.qtail = 0;
            fill_active = 0;
            cur_transpose = 0;
            for (i = 0; i < CT_TRACKS; i++) pend[i] = -1;
            compute_step_len();
            if (c.a == PLAY_SONG) { g_seq.order_pos = c.b > 0 ? c.b : 0; g_seq.chain_pos = 0; g_seq.chain_rep = 0; song_locate(); }
            g_seq.count_in = (g_rec && g_count_in_bars > 0) ? g_count_in_bars * spbar : 0;
            to_next_step = 0;
            step_frac = 0;
            break;
        }
        case C_STOP: {
            int i;
            g_seq.mode = PLAY_STOP;
            for (i = 0; i < NV; i++) voice_release(&V[i]);
            for (i = 0; i < CT_TRACKS; i++) pend[i] = -1;
            if (Lp.state == 1 || Lp.state == 2) { Lp.state = 0; }
            break;
        }
        case C_QUEUE:
            if (g_seq.qtail - g_seq.qhead < 16) { g_seq.queue[g_seq.qtail & 15] = c.a; g_seq.qtail++; }
            break;
        case C_NOTE: {
            Voice *v = &V[LIVE0 + (live_rr & 1)];
            int ino = c.d ? c.d : g_song.track[c.a & 7].inst;
            const Inst *in;
            if (ino < 1 || ino > CT_MAX_INST) ino = 1;
            in = &g_song.inst[ino - 1];
            if (c.b <= 0) { voice_release(&V[LIVE0]); voice_release(&V[LIVE0 + 1]); break; }
            if (in->type == IT_KIT) { drum_voice_trigger((c.b - 1 - 36) & 15, c.c, c.a & 7); break; }
            if (!(in->glide && V[LIVE0 + (live_rr & 1)].gate)) live_rr++;
            v = &V[LIVE0 + (live_rr & 1)];
            voice_note(v, in, c.a & 7, c.b - 1, c.c, g_song.track[c.a & 7].vol, g_song.track[c.a & 7].pan);
            v->gate_left = R / 3;
            break;
        }
        case C_PAD: {
            /* the drum track that uses this pad, else track 1 */
            drum_voice_trigger(c.a, c.b, 0);
            break;
        }
        case C_CLICK:
            Clk.ph = 0; Clk.inc = pitch_inc((c.a ? 100 : 88) << 8); Clk.amp = c.a ? 30000 : 12000; Clk.dec = dec_mult(c.a ? 40 : 8);
            break;
        case C_FILL: g_seq.fill = 1; break;
        case C_PREVIEW:
            if (c.a >= 0 && c.a < CT_MAX_SAMPLES && g_samples[c.a].used) {
                Prev.slot = c.a; Prev.pos = 0; Prev.frac = 0;
                Prev.step = (uint32_t)(((uint64_t)(uint32_t)g_samples[c.a].rate << 16) / (uint32_t)R * pitch_inc(c.b << 8) / pitch_inc(60 << 8));
                Prev.active = 1;
            } else Prev.active = 0;
            break;
        case C_KILL: {
            int i;
            for (i = 0; i < NV; i++) { V[i].active = 0; V[i].env = 0; V[i].env_stage = ENV_OFF; }
            for (i = 0; i < NDV; i++) D[i].active = 0;
            Prev.active = 0;
            break;
        }
        }
    }
}

/* ------------------------------------------------------------------ */
/* master                                                              */
/* ------------------------------------------------------------------ */

static inline int32_t soft_clip(int32_t x, int drive)
{
    /* drive 0..127 -> gain 1..5; then y = 1.5u - 0.5u^3 on |u| < 1 */
    int32_t u;
    if (drive) x = x + ((x * drive) >> 5);
    if (x > 32767) x = 32767;
    if (x < -32767) x = -32767;
    u = x;
    {
        int32_t u2 = (u * u) >> 15;
        int32_t u3 = (u2 * u) >> 15;
        return (((3 * u - u3) >> 1) * 31) >> 5;      /* ceiling -0.3 dB */
    }
}

#if HAS_FPU
static void master_float(int32_t *l, int32_t *r, int n)
{
    static float fenv = 0, fgain = 1;
    float thr = g_song.comp_thresh >= 127 ? 2.0f : (g_song.comp_thresh / 127.0f);
    float ratio = g_song.comp_ratio < 1 ? 1.0f : (float)g_song.comp_ratio;
    float drive = 1.0f + g_song.clip / 32.0f;
    float vol = g_song.master_vol / 127.0f;
    float att = 1.0f - expf(-1.0f / (0.002f * R)), rel = 1.0f - expf(-1.0f / (0.12f * R));
    int i;
    for (i = 0; i < n; i++) {
        float a = l[i] / 32768.0f, b = r[i] / 32768.0f;
        float pk = fabsf(a) > fabsf(b) ? fabsf(a) : fabsf(b);
        fenv += (pk > fenv ? att : rel) * (pk - fenv);
        if (thr < 1.5f && fenv > thr) {
            float target = (thr + (fenv - thr) / ratio) / fenv;
            fgain += 0.01f * (target - fgain);
        } else fgain += 0.001f * (1.0f - fgain);
        a *= fgain * vol * drive; b *= fgain * vol * drive;
        if (a > 1) a = 1;
        if (a < -1) a = -1;
        if (b > 1) b = 1;
        if (b < -1) b = -1;
        a = 1.5f * a - 0.5f * a * a * a;
        b = 1.5f * b - 0.5f * b * b * b;
        l[i] = (int32_t)(a * 31743.0f);
        r[i] = (int32_t)(b * 31743.0f);
    }
}
#endif

static void master_int(int32_t *l, int32_t *r, int n)
{
    int i;
    int32_t vol = g_song.master_vol * 258;          /* Q15 */
    int32_t thr = g_song.comp_thresh * 258;
    int ratio = g_song.comp_ratio < 1 ? 1 : g_song.comp_ratio;
    /* control-rate compressor on the block peak */
    int32_t pk = 0;
    for (i = 0; i < n; i++) {
        int32_t a = l[i] < 0 ? -l[i] : l[i], b = r[i] < 0 ? -r[i] : r[i];
        if (a > pk) pk = a;
        if (b > pk) pk = b;
    }
    if (pk > comp_env) comp_env += (pk - comp_env) / 2;
    else comp_env -= (comp_env - pk) / 64;
    if (g_song.comp_thresh < 127 && comp_env > thr && comp_env > 0) {
        int32_t over = comp_env - thr;
        int32_t target = (int32_t)(((int64_t)(thr + over / ratio) << 16) / comp_env);
        comp_gain += (target - comp_gain) / 4;
    } else comp_gain += (65536 - comp_gain) / 32;
    for (i = 0; i < n; i++) {
        int32_t a = (int32_t)(((int64_t)l[i] * comp_gain) >> 16), b = (int32_t)(((int64_t)r[i] * comp_gain) >> 16);
        a = (a * (vol >> 3)) >> 12; b = (b * (vol >> 3)) >> 12;
        l[i] = soft_clip(a, g_song.clip);
        r[i] = soft_clip(b, g_song.clip);
    }
}

/* ------------------------------------------------------------------ */
/* render                                                              */
/* ------------------------------------------------------------------ */

static volatile int paused, pause_ack;

void eng_lock_for_edit(void);
void eng_unlock(void);
extern int audio_running(void);

void eng_lock_for_edit(void)
{
    int guard = 0;
    paused = 1;
    __sync_synchronize();
    if (!audio_running()) return;
    while (!pause_ack && guard++ < 200000) { __sync_synchronize(); }
}

void eng_unlock(void) { paused = 0; pause_ack = 0; __sync_synchronize(); }

static void render_chunk(int32_t *outL, int32_t *outR, int n)
{
    int i, j;
    memset(mixL, 0, sizeof(int32_t) * (size_t)n);
    memset(mixR, 0, sizeof(int32_t) * (size_t)n);
    memset(sendb, 0, sizeof(int32_t) * (size_t)n);
    for (i = 0; i < NV; i++) if (V[i].active && V[i].in) render_voice(&V[i], i, n);
    for (i = 0; i < NDV; i++) if (D[i].active) render_drum(&D[i], n);
    /* retriggered drums ride on the track voice timer */
    for (i = 0; i < CT_TRACKS; i++) {
        Voice *v = &V[i];
        if (!v->active && v->retrig_period > 0) {
            v->retrig_left -= n;
            if (v->retrig_left <= 0) v->retrig_period = 0;
        }
    }
    /* sample preview */
    if (Prev.active) {
        const Sample *s = &g_samples[Prev.slot];
        for (i = 0; i < n; i++) {
            int32_t v;
            if (!s->used || Prev.pos + 1 >= (uint32_t)s->len) { Prev.active = 0; break; }
            v = s->data[Prev.pos] >> 1;
            Prev.frac += Prev.step; Prev.pos += Prev.frac >> 16; Prev.frac &= 0xFFFF;
            mixL[i] += v; mixR[i] += v;
        }
    }
    /* looper: record the bus, then play it back */
    if (Lp.state == 2 || Lp.state == 3) {
        Sample *s = &g_samples[Lp.slot];
        for (i = 0; i < n; i++) {
            if (Lp.state == 2) {
                int32_t m = (mixL[i] + mixR[i]) >> 1;
                if (m > 32767) m = 32767;
                if (m < -32768) m = -32768;
                s->data[Lp.pos] = (int16_t)m;
                if (++Lp.pos >= Lp.target) { Lp.state = 3; Lp.pos = 0; }
            } else {
                int32_t v = (s->data[Lp.pos] * Lp.level) >> 7;
                mixL[i] += v; mixR[i] += v;
                if (++Lp.pos >= Lp.target) Lp.pos = 0;
            }
        }
    }
    /* delay */
    if (dly && dly_len > 0) {
        int dt = step_len * (g_song.delay_time ? g_song.delay_time : 3);
        int fb = g_song.delay_fb, mix = g_song.delay_mix;
        if (dt >= dly_len) dt = dly_len - 1;
        if (dt < 1) dt = 1;
        for (i = 0; i < n; i++) {
            int rp = dly_pos - dt;
            int32_t y, w;
            if (rp < 0) rp += dly_len;
            y = dly[rp];
            w = sendb[i] + ((y * fb) >> 7);
            if (w > 32767) w = 32767;
            if (w < -32768) w = -32768;
            dly[dly_pos] = (int16_t)w;
            if (++dly_pos >= dly_len) dly_pos = 0;
            mixL[i] += (y * mix) >> 7;
            mixR[i] += (y * mix) >> 7;
        }
    }
    /* click voice */
    if (Clk.amp) {
        for (i = 0; i < n; i++) {
            int32_t v;
            Clk.ph += Clk.inc;
            v = (int32_t)(((Clk.ph & 0x80000000u) ? -6000 : 6000) * (int64_t)Clk.amp >> 16);
            mixL[i] += v; mixR[i] += v;
            Clk.amp = (Clk.amp * Clk.dec) >> 16;
        }
        if (Clk.amp < 16) Clk.amp = 0;
    }
    /* master: sample-rate reduction, bitcrush, compressor, soft clip */
    if (g_song.downsample > 1) {
        for (i = 0; i < n; i++) {
            if (master_ds_cnt <= 0) { master_ds_l = mixL[i]; master_ds_r = mixR[i]; master_ds_cnt = g_song.downsample; }
            master_ds_cnt--;
            mixL[i] = master_ds_l; mixR[i] = master_ds_r;
        }
    }
    if (g_song.crush) for (i = 0; i < n; i++) { mixL[i] = crush(mixL[i], g_song.crush); mixR[i] = crush(mixR[i], g_song.crush); }
#if HAS_FPU
    if (float_master) master_float(mixL, mixR, n); else
#endif
    master_int(mixL, mixR, n);
    if (g_bit_depth == 8) for (i = 0; i < n; i++) { mixL[i] = crush(mixL[i], 8); mixR[i] = crush(mixR[i], 8); }
    for (j = 0; j < n; j++) { outL[j] = mixL[j]; outR[j] = mixR[j]; }
}

static void meters(void)
{
    int i;
    for (i = 0; i < CT_TRACKS; i++) {
        int p = V[i].peak, k;
        for (k = 0; k < NDV; k++) if (D[k].track == i && D[k].peak > p) p = D[k].peak;
        g_seq.track_level[i] = p;
        V[i].peak = (V[i].peak * 7) / 8;
    }
    for (i = 0; i < NDV; i++) D[i].peak = (D[i].peak * 7) / 8;
}

static void render_core(int32_t *L, int32_t *Rr, int frames)
{
    int done = 0, i;
    process_cmds();
    while (done < frames) {
        int n = frames - done;
        if (n > CB) n = CB;
        if (g_seq.mode != PLAY_STOP) {
            if (to_next_step <= 0) {
                seq_step();
                step_frac += step_len_q16 & 0xFFFF;
                to_next_step += step_len + (int32_t)(step_frac >> 16);
                step_frac &= 0xFFFF;
            }
            if (n > to_next_step) n = to_next_step;
            for (i = 0; i < CT_TRACKS; i++) if (pend[i] >= 0 && pend[i] < n) n = pend[i] > 0 ? pend[i] : n;
        }
        if (n <= 0) n = 1;
        render_chunk(L + done, Rr + done, n);
        done += n;
        if (g_seq.mode != PLAY_STOP) {
            to_next_step -= n;
            for (i = 0; i < CT_TRACKS; i++) if (pend[i] >= 0) {
                pend[i] -= n;
                if (pend[i] <= 0) { pend[i] = -1; trigger(i, &pend_cell[i], pend_tr[i]); }
            }
        }
    }
    meters();
}

void eng_render(int16_t *lr, int frames)
{
    static int32_t L[256], Rr[256];
    int off = 0, i;
    if (paused) { pause_ack = 1; memset(lr, 0, sizeof(int16_t) * 2 * (size_t)frames); return; }
    while (off < frames) {
        int n = frames - off;
        int32_t pk = 0;
        if (n > 256) n = 256;
        render_core(L, Rr, n);
        for (i = 0; i < n; i++) {
            int32_t a = L[i], b = Rr[i];
            if (a > 32767) { a = 32767; g_seq.clipped = 1; } else if (a < -32768) { a = -32768; g_seq.clipped = 1; }
            if (b > 32767) { b = 32767; g_seq.clipped = 1; } else if (b < -32768) { b = -32768; g_seq.clipped = 1; }
            lr[2 * (off + i)] = (int16_t)a;
            lr[2 * (off + i) + 1] = (int16_t)b;
            if (a > pk) pk = a; else if (-a > pk) pk = -a;
        }
        g_seq.level_l = g_seq.level_r = pk;
        off += n;
    }
}

void eng_render32(int32_t *lr, int frames)
{
    static int32_t L[256], Rr[256];
    int off = 0, i;
    while (off < frames) {
        int n = frames - off;
        if (n > 256) n = 256;
        render_core(L, Rr, n);
        for (i = 0; i < n; i++) { lr[2 * (off + i)] = L[i] << 8; lr[2 * (off + i) + 1] = Rr[i] << 8; }
        off += n;
    }
}

void eng_set_float_master(int on) { float_master = on && HAS_FPU; }

void eng_reset_voices(void)
{
    int i;
    memset(V, 0, sizeof V);
    memset(D, 0, sizeof D);
    for (i = 0; i < NV; i++) V[i].smp = -1;
    for (i = 0; i < CT_TRACKS; i++) pend[i] = -1;
    memset(prev_gl, 0, sizeof prev_gl);
    memset(prev_gr, 0, sizeof prev_gr);
    Clk.amp = 0;
    Prev.active = 0;
    if (dly) memset(dly, 0, sizeof(int16_t) * (size_t)dly_len);
    comp_env = 0; comp_gain = 65536;
}

void eng_set_rate(int rate)
{
    if (rate < 4000) rate = 4000;
    if (rate > 48000) rate = 48000;
    R = rate;
    build_tables();
    compute_step_len();
    if (!dly) {
#if SMALL_RAM
        dly_len = DELAY_MAX_RP2040;
#else
        dly_len = DELAY_MAX;
#endif
        dly = (int16_t *)calloc((size_t)dly_len, sizeof(int16_t));
        if (!dly) dly_len = 0;
    }
    eng_reset_voices();
}

int eng_rate(void) { return R; }

void eng_init(int rate)
{
    memset(&g_seq, 0, sizeof g_seq);
    eng_set_rate(rate);
}

int eng_is_silent(void)
{
    int i;
    for (i = 0; i < NV; i++) if (V[i].active) return 0;
    for (i = 0; i < NDV; i++) if (D[i].active) return 0;
    return !Clk.amp && !Prev.active;
}
