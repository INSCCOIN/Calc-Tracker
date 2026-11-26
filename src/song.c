/* song.c - the song model, instrument presets and pattern operations. */
#include "ct.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

Song g_song;

/* ------------------------------------------------------------------ */
/* instrument presets                                                  */
/* ------------------------------------------------------------------ */

enum {
    P_LEAD = 0, P_BASS, P_ACID, P_FMBASS, P_PAD, P_PLUCK, P_CHIPARP, P_SUB,
    P_NOISE, P_PWM, P_KIT, P_SAMPLE, P_FMBELL, P_POWER, P_COUNT
};

static const char *preset_names[P_COUNT] = {
    "lead", "bass", "acid", "fmbass", "pad", "pluck", "chiparp", "subbass",
    "noise", "pwm", "kit", "sample", "fmbell", "power"
};

int inst_preset_count(void) { return P_COUNT; }
const char *inst_preset_name(int p) { return (p >= 0 && p < P_COUNT) ? preset_names[p] : "?"; }

void inst_default(Inst *in, int preset)
{
    memset(in, 0, sizeof *in);
    snprintf(in->name, sizeof in->name, "%s", inst_preset_name(preset));
    in->type = IT_SYNTH;
    in->wave = W_PULSE;
    in->pw = 64;
    in->ftype = F_LP;
    in->cutoff = 100;
    in->res = 10;
    in->atk = 0; in->dec = 50; in->sus = 90; in->rel = 25;
    in->fatk = 0; in->fdec = 50;
    in->fm_ratio = 2;
    in->unison = 1;
    in->detune = 12;
    in->arp_rate = 2;
    in->arp_gate = 60;
    in->arp_oct = 1;
    in->vol = 100;
    in->root = 60;
    in->lfo_rate = 20;
    in->pwm_rate = 16;
    switch (preset) {
    case P_LEAD: in->wave = W_PULSE; in->pw = 40; in->cutoff = 95; in->dec = 55; in->sus = 70; in->rel = 30; in->vol = 80;
        in->lfo_target = LT_PITCH; in->lfo_depth = 6; in->lfo_rate = 40; in->delay_send = 30; break;
    case P_BASS: in->wave = W_SAW; in->cutoff = 38; in->res = 50; in->fenv = 40; in->fdec = 45; in->sub = 70;
        in->dec = 50; in->sus = 80; in->rel = 15; in->vol = 110; in->drive = 10; break;
    case P_ACID: in->wave = W_SAW; in->cutoff = 30; in->res = 105; in->fenv = 55; in->fdec = 40; in->glide = 30;
        in->dec = 45; in->sus = 70; in->rel = 10; in->drive = 30; in->vol = 95; break;
    case P_FMBASS: in->wave = W_FM; in->fm_ratio = 2; in->fm_index = 70; in->fm_dec = 50; in->cutoff = 90; in->sub = 40;
        in->dec = 50; in->sus = 60; in->rel = 15; in->vol = 110; break;
    case P_PAD: in->wave = W_SAW; in->unison = 2; in->detune = 18; in->chord = CH_MIN; in->cutoff = 60; in->res = 20;
        in->atk = 45; in->dec = 70; in->sus = 90; in->rel = 70; in->lfo_target = LT_CUTOFF; in->lfo_depth = 30;
        in->lfo_rate = 10; in->vol = 70; in->delay_send = 40; break;
    case P_PLUCK: in->wave = W_TRI; in->cutoff = 80; in->fenv = 30; in->fdec = 30; in->dec = 40; in->sus = 0; in->rel = 30;
        in->vol = 100; in->delay_send = 50; break;
    case P_CHIPARP: in->wave = W_PULSE; in->pw = 32; in->arp = ARP_UP; in->chord = CH_MAJ; in->arp_rate = 2; in->arp_gate = 70;
        in->cutoff = 127; in->dec = 40; in->sus = 80; in->rel = 10; in->vol = 70; break;
    case P_SUB: in->wave = W_SINE; in->sub = 50; in->cutoff = 70; in->dec = 60; in->sus = 100; in->rel = 20; in->vol = 120; break;
    case P_NOISE: in->wave = W_NOISE; in->ftype = F_HP; in->cutoff = 90; in->res = 30; in->dec = 25; in->sus = 0; in->rel = 15;
        in->vol = 90; break;
    case P_PWM: in->wave = W_PULSE; in->pw = 64; in->pwm_depth = 90; in->pwm_rate = 12; in->unison = 2; in->detune = 10;
        in->cutoff = 85; in->dec = 60; in->sus = 80; in->rel = 40; in->vol = 80; break;
    case P_KIT: in->type = IT_KIT; snprintf(in->name, sizeof in->name, "drums"); in->vol = 127; break;
    case P_SAMPLE: in->type = IT_SAMPLE; in->ftype = F_OFF; in->cutoff = 127; in->sus = 127; in->dec = 127; in->rel = 20; break;
    case P_FMBELL: in->wave = W_FM; in->fm_ratio = 7; in->fm_index = 50; in->fm_dec = 70; in->cutoff = 127; in->dec = 80;
        in->sus = 0; in->rel = 70; in->vol = 80; in->delay_send = 50; break;
    case P_POWER: in->wave = W_SAW; in->chord = CH_POW; in->unison = 2; in->detune = 15; in->cutoff = 70; in->drive = 60;
        in->dec = 60; in->sus = 90; in->rel = 30; in->vol = 75; break;
    }
}

/* ------------------------------------------------------------------ */
/* song                                                                */
/* ------------------------------------------------------------------ */

void song_free(Song *s)
{
    int i;
    for (i = 0; i < CT_MAX_PAT; i++) { free(s->pat[i]); s->pat[i] = 0; }
}

static void pat_blank(Pattern *p, int len)
{
    int r, t;
    memset(p, 0, sizeof *p);
    p->len = len;
    for (r = 0; r < CT_MAX_STEPS; r++) for (t = 0; t < CT_TRACKS; t++) { p->c[r][t].vel = VEL_DEFAULT; p->c[r][t].prob = 100; }
}

Pattern *song_pat(Song *s, int n)
{
    if (n < 0 || n >= CT_MAX_PAT) return 0;
    if (!s->pat[n]) {
        s->pat[n] = (Pattern *)malloc(sizeof(Pattern));
        if (s->pat[n]) pat_blank(s->pat[n], 16);
    }
    return s->pat[n];
}

int song_pat_count(const Song *s)
{
    int i, n = 0;
    for (i = 0; i < CT_MAX_PAT; i++) if (s->pat[i]) n = i + 1;
    return n;
}

void song_init(Song *s)
{
    static const int def_inst[CT_TRACKS] = {1, 1, 1, 2, 3, 4, 5, 6};
    static const char *tname[CT_TRACKS] = {"Kick", "Snare", "Hats", "Bass", "Lead", "Chords", "Acid", "FM"};
    static const int presets[CT_MAX_INST] = {
        P_KIT, P_BASS, P_LEAD, P_PAD, P_ACID, P_FMBASS, P_CHIPARP, P_PWM,
        P_NOISE, P_PLUCK, P_SUB, P_FMBELL, P_POWER, P_SAMPLE, P_SAMPLE, P_SAMPLE
    };
    int i;
    song_free(s);
    memset(s, 0, sizeof *s);
    snprintf(s->name, sizeof s->name, "untitled.song");
    snprintf(s->title, sizeof s->title, "Untitled");
    s->bpm = 120;
    s->swing = 0;
    s->groove = GR_STRAIGHT;
    s->steps_per_beat = 4;
    s->master_vol = 110;
    s->delay_time = 3;
    s->delay_fb = 50;
    s->delay_mix = 45;
    s->comp_thresh = 100;
    s->comp_ratio = 3;
    s->clip = 8;
    for (i = 0; i < CT_MAX_INST; i++) inst_default(&s->inst[i], i < 16 ? presets[i] : P_LEAD);
    for (i = 0; i < CT_TRACKS; i++) {
        snprintf(s->track[i].name, sizeof s->track[i].name, "%s", tname[i]);
        s->track[i].inst = (uint8_t)def_inst[i];
        s->track[i].vol = 110;
        s->track[i].euclid_hits = 4;
        s->track[i].euclid_steps = 16;
    }
    for (i = 0; i < CT_ORDER_LEN; i++) s->order[i] = -1;
    kit_builtin(&s->kit, "808");
    song_pat(s, 0);
    s->chain[0].e[0].used = 1;
    s->chain[0].e[0].pat = 0;
    s->chain[0].e[0].repeat = 1;
    s->order[0] = 0;
}

/* ------------------------------------------------------------------ */
/* clipboard and undo                                                  */
/* ------------------------------------------------------------------ */

static Cell clip[CT_MAX_STEPS][CT_TRACKS];
static int clip_r, clip_t;
static Pattern *undo_buf;
static int undo_pat = -1;

int clip_rows(void) { return clip_r; }
int clip_tracks(void) { return clip_t; }

static void sel_fix(Pattern *p, Sel *s)
{
    int t;
    if (s->t0 > s->t1) { t = s->t0; s->t0 = s->t1; s->t1 = t; }
    if (s->r0 > s->r1) { t = s->r0; s->r0 = s->r1; s->r1 = t; }
    if (s->t0 < 0) s->t0 = 0;
    if (s->t1 >= CT_TRACKS) s->t1 = CT_TRACKS - 1;
    if (s->r0 < 0) s->r0 = 0;
    if (s->r1 >= p->len) s->r1 = p->len - 1;
}

static void cell_clear(Cell *c) { memset(c, 0, sizeof *c); c->vel = VEL_DEFAULT; c->prob = 100; }

void pat_undo_save(const Pattern *p, int patno)
{
    if (!undo_buf) undo_buf = (Pattern *)malloc(sizeof(Pattern));
    if (!undo_buf) return;
    memcpy(undo_buf, p, sizeof *p);
    undo_pat = patno;
}

int pat_undo(Song *s)
{
    Pattern tmp;
    if (!undo_buf || undo_pat < 0 || !s->pat[undo_pat]) return -1;
    memcpy(&tmp, s->pat[undo_pat], sizeof tmp);
    memcpy(s->pat[undo_pat], undo_buf, sizeof tmp);
    memcpy(undo_buf, &tmp, sizeof tmp);          /* undo again = redo */
    return undo_pat;
}

void pat_copy(Pattern *p, Sel s)
{
    int r, t;
    sel_fix(p, &s);
    clip_r = s.r1 - s.r0 + 1;
    clip_t = s.t1 - s.t0 + 1;
    for (r = 0; r < clip_r; r++) for (t = 0; t < clip_t; t++) clip[r][t] = p->c[s.r0 + r][s.t0 + t];
}

void pat_paste(Pattern *p, int track, int row)
{
    int r, t;
    for (r = 0; r < clip_r && row + r < p->len; r++)
        for (t = 0; t < clip_t && track + t < CT_TRACKS; t++) p->c[row + r][track + t] = clip[r][t];
}

void pat_clear(Pattern *p, Sel s)
{
    int r, t;
    sel_fix(p, &s);
    for (r = s.r0; r <= s.r1; r++) for (t = s.t0; t <= s.t1; t++) cell_clear(&p->c[r][t]);
}

void pat_transpose(Pattern *p, Sel s, int semis)
{
    int r, t;
    sel_fix(p, &s);
    for (r = s.r0; r <= s.r1; r++) for (t = s.t0; t <= s.t1; t++) {
        Cell *c = &p->c[r][t];
        int n;
        if (c->note == NOTE_EMPTY || c->note == NOTE_OFF) continue;
        n = c->note + semis;
        if (n < 1) n = 1;
        if (n > 128) n = 128;
        c->note = (uint8_t)n;
    }
}

void pat_reverse(Pattern *p, Sel s)
{
    int a, b, t;
    sel_fix(p, &s);
    for (t = s.t0; t <= s.t1; t++)
        for (a = s.r0, b = s.r1; a < b; a++, b--) { Cell x = p->c[a][t]; p->c[a][t] = p->c[b][t]; p->c[b][t] = x; }
}

static uint32_t rs = 0xC0FFEEu;
static uint32_t rnd32(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }

void pat_randomize(Pattern *p, Sel s, int density, int is_drum, int base_note, int inst)
{
    static const int penta[5] = {0, 3, 5, 7, 10};
    int r, t;
    sel_fix(p, &s);
    rs ^= (uint32_t)(base_note * 2654435761u) + (uint32_t)density;
    for (t = s.t0; t <= s.t1; t++) {
        int drum_note = 0;
        for (r = 0; r < p->len; r++) if (p->c[r][t].note && p->c[r][t].note != NOTE_OFF) { drum_note = p->c[r][t].note; break; }
        if (!drum_note) drum_note = 36 + 1;
        for (r = s.r0; r <= s.r1; r++) {
            Cell *c = &p->c[r][t];
            cell_clear(c);
            if ((int)(rnd32() % 100) >= density) continue;
            if (is_drum) c->note = (uint8_t)drum_note;
            else c->note = (uint8_t)(base_note + 1 + penta[rnd32() % 5] + 12 * (int)(rnd32() % 2));
            c->inst = (uint8_t)inst;
            c->vel = (uint8_t)(60 + rnd32() % 68);
            if (!is_drum && (rnd32() % 4) == 0) c->len = (uint8_t)(1 + rnd32() % 3);
        }
    }
}

void pat_duplicate(Pattern *p, Sel s)
{
    int r, t, n;
    sel_fix(p, &s);
    n = s.r1 - s.r0 + 1;
    for (r = s.r0; r <= s.r1; r++)
        for (t = s.t0; t <= s.t1; t++)
            if (r + n < p->len) p->c[r + n][t] = p->c[r][t];
}

void pat_double(Pattern *p)
{
    int r, t, n = p->len;
    if (n * 2 > CT_MAX_STEPS) return;
    for (r = 0; r < n; r++) for (t = 0; t < CT_TRACKS; t++) p->c[r + n][t] = p->c[r][t];
    p->len = n * 2;
}

int euclid_bits(int hits, int steps, int rot, uint8_t *out)
{
    int i;
    if (steps < 1) steps = 1;
    if (steps > CT_MAX_STEPS) steps = CT_MAX_STEPS;
    if (hits < 0) hits = 0;
    if (hits > steps) hits = steps;
    for (i = 0; i < steps; i++) out[i] = 0;
    for (i = 0; i < steps; i++) {
        /* Bresenham form of Bjorklund's algorithm */
        int on = ((i * hits) % steps) < hits;
        int idx = ((i + rot) % steps + steps) % steps;
        out[idx] = (uint8_t)on;
    }
    return steps;
}

void pat_euclid(Pattern *p, int track, int hits, int steps, int rot, int note, int inst, int vel)
{
    uint8_t bits[CT_MAX_STEPS];
    int r, n = euclid_bits(hits, steps, rot, bits);
    for (r = 0; r < p->len; r++) {
        Cell *c = &p->c[r][track];
        cell_clear(c);
        if (bits[r % n]) {
            c->note = (uint8_t)note;
            c->inst = (uint8_t)inst;
            c->vel = (uint8_t)((r % n) == 0 ? (vel > 127 ? 127 : vel) : vel * 85 / 100);
        }
    }
}

void pat_fill(Pattern *p, int track, int from_row, int note, int inst, int style)
{
    int r, end = from_row + 16, n;
    if (end > p->len) end = p->len;
    n = end - from_row;
    if (n <= 0) return;
    for (r = from_row; r < end; r++) {
        Cell *c = &p->c[r][track];
        int k = r - from_row, hit;
        cell_clear(c);
        switch (style) {
        case 1: hit = k >= n / 2 || (k % 4) == 0; break;           /* build-up */
        case 2: hit = (rnd32() % 100) < (uint32_t)(30 + k * 70 / n); break;   /* random */
        default: hit = k >= n / 2 ? 1 : (k % 2) == 0; break;      /* roll */
        }
        if (!hit) continue;
        c->note = (uint8_t)note;
        c->inst = (uint8_t)inst;
        c->vel = (uint8_t)(60 + k * 67 / n);
        if (k >= n - 2) { c->fx = 'R'; c->fxv = (uint8_t)(k == n - 1 ? 4 : 2); }
    }
}

/* ------------------------------------------------------------------ */
/* the demo song (also /CT/WIP/demo.song after 'install')              */
/* ------------------------------------------------------------------ */

typedef struct { const char *path; const unsigned char *data; unsigned len; } EmbeddedFile;
extern const EmbeddedFile embedded_files[];
extern const int embedded_count;

void song_demo(Song *s)
{
    int i;
    char err[80];
    for (i = 0; i < embedded_count; i++) {
        if (strstr(embedded_files[i].path, "/demo.song")) {
            char *t = (char *)malloc(embedded_files[i].len + 1);
            if (!t) break;
            memcpy(t, embedded_files[i].data, embedded_files[i].len);
            t[embedded_files[i].len] = 0;
            if (songfile_parse(s, t, err, sizeof err)) snprintf(s->name, sizeof s->name, "demo.song");
            free(t);
            return;
        }
    }
    song_init(s);
}
