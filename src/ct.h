/* ct.h - Calc-Tracker: the song data model and the audio engine API.
 *
 * Layout of a song in memory:
 *
 *   Song
 *    +- tracks[8]        per-track default instrument, mute/solo, mixer
 *    +- inst[32]         synth / kit / sample instruments
 *    +- kit              16 drum pads (synth models or samples)
 *    +- pat[64]          patterns, allocated on demand; each is
 *    |                   steps x 8 tracks of Cell
 *    +- chain[32]        phrases: lists of {pattern, transpose, repeat}
 *    +- order[64]        the song: a list of chains
 *
 * The audio engine (synth.c + seq.c) renders the song at the live sample
 * rate (8000/16000/22050/32000) or, offline, at up to 44100 Hz.
 */
#ifndef CT_H
#define CT_H

#include <stdint.h>

#define CT_VERSION   "Alpha 1"
#define CT_TRACKS    8
#define CT_MAX_STEPS 64
#define CT_MAX_PAT   64
#define CT_MAX_INST  32
#define CT_MAX_CHAIN 32
#define CT_CHAIN_LEN 16
#define CT_ORDER_LEN 64
#define CT_PADS      16
#define CT_MAX_SAMPLES 48
#define CT_SCENES    8
#define CT_UNISON    4          /* oscillators per voice (unison + chord) */

/* cell.note */
#define NOTE_EMPTY 0
#define NOTE_OFF   255          /* 1..128 = MIDI note + 1 */
#define VEL_DEFAULT 255
#define NOTE_MIDI(n) ((n) - 1)

typedef struct {
    uint8_t note;   /* 0 empty, 1..128 MIDI+1, 255 off */
    uint8_t inst;   /* 0 = track default, 1..32 */
    uint8_t vel;    /* 0..127, 255 = default (100) */
    uint8_t prob;   /* 1..100 (0 is read as 100) */
    uint8_t len;    /* 0 = hold until the next note, else steps */
    uint8_t fx;     /* effect letter 'A'..'Z' or 0 */
    uint8_t fxv;    /* effect parameter */
    uint8_t rsv;
} Cell;

typedef struct {
    int  len;                           /* 16, 32, 48 or 64 */
    Cell c[CT_MAX_STEPS][CT_TRACKS];
} Pattern;

/* instrument types */
enum { IT_SYNTH = 0, IT_KIT, IT_SAMPLE };
/* oscillator waves */
enum { W_PULSE = 0, W_SAW, W_TRI, W_SINE, W_NOISE, W_FM, W_COUNT };
/* filter types */
enum { F_LP = 0, F_HP, F_BP, F_OFF };
/* chord mode */
enum { CH_OFF = 0, CH_MAJ, CH_MIN, CH_POW, CH_SUS4, CH_MAJ7, CH_MIN7, CH_OCT, CH_COUNT };
/* arpeggiator */
enum { ARP_OFF = 0, ARP_UP, ARP_DOWN, ARP_UPDOWN, ARP_RANDOM, ARP_PLAYED, ARP_COUNT };
/* LFO target */
enum { LT_CUTOFF = 0, LT_PITCH, LT_PW, LT_AMP, LT_COUNT };

typedef struct {
    char    name[12];
    uint8_t type;           /* IT_* */
    uint8_t wave;           /* W_* */
    uint8_t pw;             /* pulse width 1..127, 64 = square */
    uint8_t pwm_rate, pwm_depth;   /* PWM: an LFO on the pulse width */
    uint8_t ftype;          /* F_* */
    uint8_t cutoff, res;    /* 0..127 */
    int8_t  fenv;           /* filter envelope amount -64..63 */
    uint8_t fatk, fdec;     /* filter envelope attack / decay 0..127 */
    uint8_t lfo_rate, lfo_depth, lfo_target;
    uint8_t atk, dec, sus, rel;    /* amplitude ADSR 0..127 */
    uint8_t fm_ratio;       /* modulator ratio in halves: 2 = 1:1, 4 = 2:1 */
    uint8_t fm_index;       /* modulation depth 0..127 */
    uint8_t fm_dec;         /* modulator envelope decay 0..127 (0 = none) */
    uint8_t sub;            /* sub-oscillator level 0..127 (one octave down) */
    uint8_t unison;         /* 1..4 */
    uint8_t detune;         /* 0..100 cents */
    uint8_t glide;          /* portamento 0..127 */
    uint8_t chord;          /* CH_* */
    uint8_t arp;            /* ARP_* */
    uint8_t arp_rate;       /* notes per step: 1, 2, 3, 4, 6, 8 */
    uint8_t arp_gate;       /* 5..100 % */
    uint8_t arp_oct;        /* 1..3 */
    uint8_t vol;            /* 0..127 */
    int8_t  pan;            /* -64..63 */
    int8_t  transpose;      /* semitones */
    int8_t  fine;           /* cents -50..50 */
    uint8_t sample;         /* IT_SAMPLE: sample slot */
    uint8_t loop;           /* IT_SAMPLE: loop the sample */
    uint8_t root;           /* IT_SAMPLE: MIDI note at original pitch */
    uint8_t crush;          /* bit depth 0 (off) or 1..15 */
    uint8_t downsample;     /* sample-rate reduction 0 (off) .. 32 */
    uint8_t drive;          /* pre-filter drive 0..127 */
    uint8_t delay_send;     /* 0..127 */
    char    sample_path[40];/* IT_SAMPLE: the .wav it was loaded from */
} Inst;

/* drum models (synthesised pads) */
enum {
    DM_KICK = 0, DM_SNARE, DM_CLAP, DM_CHAT, DM_OHAT, DM_TOM, DM_RIM, DM_COWBELL,
    DM_CRASH, DM_RIDE, DM_SHAKER, DM_ZAP, DM_BLIP, DM_NOISE, DM_CONGA, DM_CLAVE,
    DM_COUNT
};

typedef struct {
    char    name[4];        /* three-letter label: KCK SNR ... */
    uint8_t model;          /* DM_*: the synth model (used when there is no sample) */
    uint8_t wave;           /* tone oscillator: 0 sine, 1 triangle, 2 square */
    int8_t  tune;           /* semitones -24..24 */
    uint8_t decay;          /* 0..127 */
    uint8_t tone;           /* 0..127: brightness / snap */
    uint8_t level;          /* 0..127 */
    int8_t  pan;            /* -64..63 */
    uint8_t choke;          /* 0 = none, 1..4 choke group */
    uint8_t crush;          /* 0..15 */
    uint8_t room;           /* 0..127: a little room ambience (offline renders) */
    char    path[48];       /* optional .wav on the SD card; overrides the model */
    int8_t  slot;           /* sample slot once loaded, -1 none */
} Pad;

typedef struct {
    char name[16];
    Pad  pad[CT_PADS];
} Kit;

typedef struct { uint8_t pat, repeat; int8_t transpose; uint8_t used; } ChainEntry;
typedef struct { ChainEntry e[CT_CHAIN_LEN]; } Chain;

typedef struct {
    char    name[10];
    uint8_t inst;           /* default instrument 1..32 */
    uint8_t vol;            /* 0..127 */
    int8_t  pan;
    uint8_t mute, solo;
    uint8_t delay_send;     /* 0..127 */
    uint8_t crush, downsample;
    uint8_t euclid_hits, euclid_steps, euclid_rot;   /* last euclid settings */
} Track;

typedef struct { uint8_t pat; uint8_t mutes; uint8_t used; } Scene;

/* groove templates */
enum { GR_STRAIGHT = 0, GR_SWING, GR_SHUFFLE, GR_DOTTED, GR_TRIPLET, GR_HUMAN, GR_PUSH, GR_LAZY, GR_COUNT };

typedef struct {
    char    name[32];       /* file name, e.g. demo.song */
    char    title[32];
    int     bpm;            /* 40..300 */
    int     swing;          /* 0..100 (50 = triplet feel) */
    int     groove;         /* GR_* */
    int     steps_per_beat; /* 4 = 1/16; 3 = triplets; 2, 6, 8 */
    int     transpose;      /* song transpose */
    int     master_vol;     /* 0..127 */
    int     delay_time;     /* in 1/16 steps (1..16) */
    int     delay_fb;       /* 0..127 */
    int     delay_mix;      /* 0..127 */
    int     comp_thresh;    /* 0..127 (127 = off) */
    int     comp_ratio;     /* 1..20 */
    int     clip;           /* soft clipper drive 0..127 */
    int     crush;          /* master bitcrush 0..15 */
    int     downsample;     /* master sample-rate reduction 0..32 */
    Track   track[CT_TRACKS];
    Inst    inst[CT_MAX_INST];
    Kit     kit;
    Pattern *pat[CT_MAX_PAT];
    Chain   chain[CT_MAX_CHAIN];
    int8_t  order[CT_ORDER_LEN];        /* chain numbers, -1 = end */
    Scene   scene[CT_SCENES];
} Song;

extern Song g_song;

/* ------------------------------------------------------------------ */
/* song.c: the model and the editing operations                        */
/* ------------------------------------------------------------------ */
void     song_init(Song *s);                 /* an empty song, default insts and kit */
void     song_free(Song *s);
Pattern *song_pat(Song *s, int n);           /* allocate on demand, NULL if out of memory */
int      song_pat_count(const Song *s);      /* highest used pattern + 1 */
void     inst_default(Inst *in, int preset);
const char *inst_preset_name(int preset);
int      inst_preset_count(void);
void     song_demo(Song *s);                 /* a short built-in demo song */

typedef struct { int t0, t1, r0, r1; } Sel; /* inclusive tracks and rows */
void pat_copy(Pattern *p, Sel s);
void pat_paste(Pattern *p, int track, int row);
void pat_clear(Pattern *p, Sel s);
void pat_transpose(Pattern *p, Sel s, int semis);
void pat_reverse(Pattern *p, Sel s);
void pat_randomize(Pattern *p, Sel s, int density, int is_drum, int base_note, int inst);
void pat_duplicate(Pattern *p, Sel s);       /* copy the rows straight after themselves */
void pat_double(Pattern *p);                 /* 16 -> 32 -> 64, contents repeated */
void pat_euclid(Pattern *p, int track, int hits, int steps, int rot, int note, int inst, int vel);
void pat_fill(Pattern *p, int track, int from_row, int note, int inst, int style);
int  euclid_bits(int hits, int steps, int rot, uint8_t *out);
void pat_undo_save(const Pattern *p, int patno);
int  pat_undo(Song *s);                      /* returns the pattern restored, or -1 */
int  clip_rows(void);
int  clip_tracks(void);

/* ------------------------------------------------------------------ */
/* songfile.c: .song text files (a C-like description language)       */
/* ------------------------------------------------------------------ */
int  songfile_load(Song *s, const char *path, char *err, int errlen);
int  songfile_parse(Song *s, const char *text, char *err, int errlen);
int  songfile_save(const Song *s, const char *path);
char *songfile_write(const Song *s, int *len);   /* malloc'd text */
int  kitfile_load(Kit *k, const char *path, char *err, int errlen);
int  kitfile_save(const Kit *k, const char *path);
const char *note_name(int note, char out[4]);    /* "C-4", "OFF", "---" */
int  parse_note(const char *s);                  /* "C#4" -> cell note, -1 bad */

/* ------------------------------------------------------------------ */
/* kit.c: built-in drum kits                                           */
/* ------------------------------------------------------------------ */
int  kit_builtin_count(void);
const char *kit_builtin_name(int i);
int  kit_builtin(Kit *k, const char *name);      /* 1 if found */
void kit_load_samples(Kit *k);                   /* pads with a path -> sample slots */
const char *drum_model_name(int m);
int  drum_model_find(const char *s);
int  drum_render(const Pad *p, int rate, int16_t *out, int max);  /* offline pad -> PCM */
int  kit_install_samples(void (*progress)(const char *));        /* writes /CT/samples/kits */

/* ------------------------------------------------------------------ */
/* sample.c: the sample pool, WAV files, slicing, looping              */
/* ------------------------------------------------------------------ */
typedef struct {
    char     name[24];
    int16_t *data;
    int32_t  len;
    int32_t  rate;
    int32_t  loop_start, loop_end;
    uint8_t  used;
} Sample;

extern Sample g_samples[CT_MAX_SAMPLES];

void smp_init(int pool_kb);
int  smp_pool_free(void);                    /* bytes */
int  smp_pool_size(void);
int  smp_alloc(const char *name, int32_t len, int rate);   /* slot or -1 */
void smp_free(int slot);
void smp_free_all(void);
int  smp_find(const char *name);
int  smp_load_wav(const char *path, int max_rate);         /* slot or -1 */
int  smp_slice(int slot, int nslices, int first_pad, Kit *k);  /* equal or transient slices */
int  smp_slice_child(int parent, int k, int n);
int  smp_stretch(int slot, int percent);     /* new slot, time-stretched */
int  smp_reverse(int slot);
void smp_trim(int slot, int32_t max_len);
int  smp_normalize(int slot);
const char *smp_error(void);

typedef struct {
    int rate, channels, bits;   /* bits: 8, 16, 24, 32 (32 = float if fmt 3) */
    int fmt;                    /* 1 PCM, 3 float */
    uint32_t data_off, data_len;
} WavInfo;
int  wav_read_header(void *f, WavInfo *w);   /* f is a vfile */
void *wav_create(const char *path, int rate, int channels, int bits);  /* vfile* */
int  wav_write(void *f, const int32_t *lr, int frames, int channels, int bits); /* lr = 16.16 */
int  wav_finish(void *f);
int  smp_save_wav(int slot, const char *path, int bits);

/* the loop recorder */
int  looper_arm(int bars);                   /* record the next N bars of output */
void looper_stop(void);
int  looper_state(void);                     /* 0 idle, 1 armed, 2 recording, 3 looping */
int  looper_to_sample(const char *name);     /* resample: the loop becomes a sample slot */
void looper_clear(void);
void looper_set_level(int v);

/* ------------------------------------------------------------------ */
/* synth.c + seq.c: the engine                                         */
/* ------------------------------------------------------------------ */
enum { PLAY_STOP = 0, PLAY_PATTERN, PLAY_SONG };

typedef struct {
    volatile int mode;          /* PLAY_* */
    volatile int pat;           /* pattern playing */
    volatile int row;           /* current step */
    volatile int order_pos, chain_pos, chain_rep;
    volatile int bar;           /* bars since start */
    volatile int count_in;      /* steps of count-in left */
    volatile uint32_t ticks;    /* steps played */
    volatile int queue[16];     /* live chaining: patterns queued */
    volatile int qhead, qtail;
    volatile int fill;          /* a drum fill on the next bar */
    volatile int level_l, level_r;  /* peak meters 0..32767 */
    volatile int track_level[CT_TRACKS];
    volatile int cpu;           /* audio load % */
    volatile int clipped;
} SeqState;

extern SeqState g_seq;

void eng_init(int rate);
void eng_set_rate(int rate);
int  eng_rate(void);
void eng_render(int16_t *lr, int frames);   /* interleaved stereo */
void eng_render32(int32_t *lr, int frames); /* 16.16 fixed, for export */
void eng_reset_voices(void);
void eng_set_float_master(int on);          /* RP2350: 32-bit float master bus */

/* UI -> engine (lock free; safe from core 0) */
void eng_play(int mode, int pat, int row);
void eng_stop(void);
void eng_queue_pattern(int pat);            /* live chain */
void eng_live_note(int track, int note, int vel, int inst);  /* note 0 = release */
void eng_live_pad(int pad, int vel);
void eng_click(int strong);                 /* UI beep / metronome */
void eng_fill_next(void);
void eng_preview_sample(int slot, int note);
void eng_kill_all(void);

/* settings shared with the engine */
extern volatile int g_master_transpose;     /* from the config file */
extern volatile int g_count_in_bars;
extern volatile int g_metronome;
extern volatile int g_bit_depth;            /* 8, 16 or 32 */
extern volatile int g_rec;                  /* record (edit) mode: count-in applies */
extern volatile uint32_t g_stop_at_tick;

void eng_lock_for_edit(void);               /* pause the audio thread for a structural edit */
void eng_unlock(void);
int  eng_is_silent(void);

/* audio.c: the live output */
int  audio_start(void);                     /* from the config: rate, buffer, core split */
void audio_stop(void);
int  audio_running(void);
int  audio_load(void);                      /* % of the audio budget used */
int  audio_play_wav(const char *path, int (*poll)(int pos_ms, int len_ms));  /* 44.1 kHz ok */
const char *audio_error(void);
uint32_t song_steps(const Song *s);         /* one pass through the order */

int  drum_voice_trigger(int pad, int vel, int track);

/* render.c: offline rendering */
int  render_song_wav(const char *path, int rate, int bits, int mode, int pat,
                     void (*progress)(int pct));
int  bounce_pattern(int pat, const char *path, int rate, int bits, int *slot_out);

#endif
