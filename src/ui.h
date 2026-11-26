/* ui.h - the tracker user interface: views and shared state. */
#ifndef UI_H
#define UI_H

#include "ct.h"
#include "scr.h"

enum {
    V_PATTERN = 0, V_STEP, V_PADS, V_INST, V_KIT, V_SONG, V_PERF, V_MIX, V_SAMPLER, V_HELP, V_COUNT
};

/* pattern cursor fields */
enum { F_NOTE = 0, F_INST, F_VEL, F_PROB, F_LEN, F_FX, F_FXV, F_NFIELDS };

typedef struct {
    int view, prev_view;
    int pat;                    /* pattern being edited */
    int row, trk, field;
    int top;                    /* first row shown */
    int wide;                   /* 0: 4 tracks (note inst vel), 1: 2 tracks, every column */
    int tleft;                  /* first track shown */
    int sel_on, sel_r0, sel_t0; /* selection anchor */
    int octave, step;
    int dirty;                  /* the song changed since it was saved */
    uint32_t last_save_ms;
    char msg[80];
    uint32_t msg_ms;
    int redraw;
    int quit;                   /* leave to the CLI */
    /* views */
    int inst;                   /* instrument being edited, 1..32 */
    int iparam, ipage;
    int pad;                    /* pad being edited, 0..15 */
    int kparam;
    int pad_flash[CT_PADS];
    uint32_t pad_flash_ms[CT_PADS];
    int song_col, order_row, chain_row, chain_sel;
    int perf_pat;
    int mix_param;
    int smp_row;
    int help_top;
    int step_col, step_trk;
    uint32_t last_play_ms;
} UiState;

extern UiState U;

/* ui.c */
int  tracker_run(void);                 /* returns when the user leaves for the CLI */
void ui_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int  ui_prompt(const char *label, char *buf, int cap);
int  ui_browse(const char *dir, const char *exts, char *out, int cap, const char *title);
int  ui_confirm(const char *q);
void ui_draw_status(void);
void ui_keys_line(const char *s);
Pattern *ui_pat(void);
int  ui_track_is_kit(int t);
int  ui_track_inst(int t);
int  ui_default_note(int t);
void ui_save_song(int quiet);
void ui_load_song(const char *path);
void ui_command(const char *cmd);
int  ui_tracker_key(int k);             /* global keys; 1 if used */
void ui_mark_dirty(void);
void ui_play_toggle(int mode);

/* ui_views.c */
void view_pads_draw(void);   int view_pads_key(int k);
void view_inst_draw(void);   int view_inst_key(int k);
void view_kit_draw(void);    int view_kit_key(int k);
void view_song_draw(void);   int view_song_key(int k);
void view_perf_draw(void);   int view_perf_key(int k);
void view_mix_draw(void);    int view_mix_key(int k);
void view_sampler_draw(void);int view_sampler_key(int k);
void view_help_draw(void);   int view_help_key(int k);
int  pad_from_key(int k);

/* names (songfile.c) */
const char *ct_groove_name(int g);
const char *ct_wave_name(int w);
const char *ct_ftype_name(int f);
const char *ct_chord_name(int c);
const char *ct_arp_name(int a);
const char *ct_lfo_name(int l);
const char *ct_type_name(int t);
int ct_groove_find(const char *s);

#endif
