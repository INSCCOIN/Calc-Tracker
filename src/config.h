/* config.h - every system setting, kept in /CT/calctracker.conf. */
#ifndef CONFIG_H
#define CONFIG_H

#define CONF_PATH "/CT/calctracker.conf"
#define CONF_MAX_ALIAS 24

#include "vfs.h"
#include <stdint.h>

enum { BREAK_BOTH = 0, BREAK_CTRLC, BREAK_BRK, BREAK_ESC };

typedef struct {
    int width;          /* 40 or 64 */
    int font;           /* 0 = 8x10, 1 = 5x10 (follows width) */
    int fg, bg;         /* shell colours */
    int ed_fg, ed_bg;   /* editor text */
    int ed_kw, ed_type, ed_str, ed_com, ed_num, ed_pre;  /* syntax colours */
    int ed_lnum;        /* line number gutter */
    int ed_status_fg, ed_status_bg;
    int ed_sel;         /* search match highlight bg */
    int syntax;         /* syntax colouring on/off */
    int line_numbers;
    int tabsize;
    int autoindent;
    int cursor;         /* show cursor */
    int cursor_style;   /* 0 underline, 1 block */
    int mute;
    int volume;         /* not all hardware honours it */
    int backlight;      /* 0..255 */
    int kbd_light;      /* 0..255 */
    int cpu_mhz;        /* 0 = leave at default */
    int history;        /* lines of shell history */
    int click;          /* key click */
    int lcd_bits;       /* 16 or 18 bits per pixel */
    int lcd_madctl;     /* panel orientation register */
    int lcd_invert;     /* colour inversion */
    int bl_swap;        /* swap the screen/keyboard backlight registers */
    int cpu_mhz_idle;   /* clock at the prompt and in the editor (0 = cpu_mhz) */
    int cpu_mhz_run;    /* clock while compiling and running (0 = cpu_mhz) */
    int splash;         /* boot screen on/off */
    int splash_ms;      /* how long the boot screen stays */
    int break_key;      /* BREAK_* */
    int auto_close;     /* editor: close brackets and quotes */
    int max_files;      /* editor: files open at once */
    int history_save;   /* keep command history on the SD card */
    char prompt[32];    /* prompt format, $p = path */
    char autoexec[96];  /* command run at boot */
    char home[64];      /* start directory */
    /* --- Calc-Tracker --- */
    int cpu_mhz_play;   /* clock while playing/rendering (0 = cpu_mhz) */
    int idle_clock;     /* drop back to cpu_mhz when idle */
    int sample_rate;    /* 8000 16000 22050 32000 */
    int bit_depth;      /* 8, 16, 32 (32 = float master on RP2350) */
    int channels;       /* 1 mono, 2 stereo */
    int buffer_size;    /* frames per audio buffer: 64..1024 */
    int core_split;     /* 1: core 0 UI + sequencer control, core 1 audio */
    int ui_beeps;
    int playhead;       /* 0 inverse, 1 bright colour */
    int count_in;       /* bars before recording */
    int follow;         /* the view follows the playhead */
    int follow_page;    /* 1: jump a page at a time, 0: keep the playhead centred */
    int transpose;      /* master transpose */
    int autosave;
    int autosave_min;
    int export_rate;
    int export_bits;    /* 8 16 24 32 */
    int export_channels;
    int grid;           /* 0 compact (8x8 font), 1 comfortable (8x10) */
    int pool_kb;        /* sample pool */
    int metronome;
    int octave;         /* default edit octave */
    int edit_step;
    int beat_every, bar_every;   /* grid highlight */
    int boot_tracker;   /* 1: boot into the tracker, 0: the CLI */
    unsigned col[16];   /* tracker colours, 0xRRGGBB (see COL_*) */
    char song_dir[48], wip_dir[48], kit_dir[48], sample_dir[48], loop_dir[48];
    char export_format[8];
    char last_song[64];
    char alias_name[CONF_MAX_ALIAS][16];
    char alias_cmd[CONF_MAX_ALIAS][80];
} Config;

extern Config g_conf;

/* tracker colour roles (palette slots) */
enum {
    COL_BG = 0, COL_FG, COL_DIM, COL_BEAT, COL_BAR, COL_PLAY, COL_PLAYBG, COL_CURSOR,
    COL_SEL, COL_SBG, COL_SFG, COL_NOTE, COL_INST, COL_FX, COL_REC, COL_ACCENT
};
extern uint16_t g_pal[16];      /* RGB565, built from g_conf.col */
void conf_build_palette(void);

void conf_defaults(void);
int  conf_load(void);           /* 1 if the file was read */
int  conf_save(void);
int  conf_set(const char *key, const char *val);   /* 0 if unknown key */
void conf_print(void);
const char *conf_help(const char *key);
int  conf_color(const char *name);                 /* name or number, -1 if bad */
const char *conf_color_name(int c);
const char *conf_break_name(int b);
int  conf_is_break(int key);                       /* per break_key */
const char *alias_find(const char *name);
int  alias_set(const char *name, const char *cmd); /* cmd NULL/"" removes */

#endif
