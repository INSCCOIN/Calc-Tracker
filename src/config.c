/* config.c - /CT/calctracker.conf: "key = value" lines, '#' or ';' comments.
 *
 * The file is read at boot and rewritten whenever a setting changes from
 * the shell (color, width, font, cursor, mute, alias, set ...). Unknown keys
 * are ignored so a newer file still boots an older firmware.
 */
#include "config.h"
#include "vfs.h"
#include "console.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <stdarg.h>
#include <strings.h>

Config g_conf;

static const char *cnames[16] = {
    "black", "red", "green", "brown", "blue", "magenta", "cyan", "lightgray",
    "darkgray", "lightred", "lightgreen", "yellow", "lightblue", "lightmagenta", "lightcyan", "white"
};

const char *conf_color_name(int c) { return (c >= 0 && c < 16) ? cnames[c] : "?"; }

int conf_is_break(int k)
{
    switch (g_conf.break_key) {
    case BREAK_CTRLC: return k == KEY_CTRL('c');
    case BREAK_BRK: return k == KEY_BREAK;
    case BREAK_ESC: return k == KEY_ESC;
    default: return k == KEY_CTRL('c') || k == KEY_BREAK;
    }
}

const char *conf_break_name(int b)
{
    static const char *bk[] = {"both", "ctrlc", "brk", "esc"};
    return (b >= 0 && b < 4) ? bk[b] : "both";
}

int conf_color(const char *s)
{
    int i;
    char *e;
    long v;
    if (!s || !*s) return -1;
    for (i = 0; i < 16; i++) if (strcasecmp(s, cnames[i]) == 0) return i;
    if (strcasecmp(s, "gray") == 0 || strcasecmp(s, "grey") == 0) return 7;
    if (strcasecmp(s, "yellowdark") == 0 || strcasecmp(s, "darkyellow") == 0) return 3;
    if (strcasecmp(s, "darkgrey") == 0) return 8;
    v = strtol(s, &e, 0);
    if (*e == 0 && v >= 0 && v < 16) return (int)v;
    return -1;
}

static const unsigned def_col[16] = {
    0x0A0A12, /* bg       */  0xC8C8C8, /* fg       */  0x5A5A6E, /* dim      */  0x9AA0FF, /* beat     */
    0xFFE14D, /* bar      */  0xFFFFFF, /* play     */  0x2E3A8C, /* play bg  */  0x00E0FF, /* cursor   */
    0x404870, /* select   */  0x1C2448, /* stat bg  */  0xE0E8FF, /* stat fg  */  0xF0F0F0, /* note     */
    0x6CD38A, /* inst     */  0xFF9A4D, /* fx       */  0xFF3040, /* rec      */  0xD070FF  /* accent   */
};
static const char *col_keys[16] = {
    "color_bg", "color_fg", "color_dim", "color_beat", "color_bar", "color_playhead", "color_playhead_bg", "color_cursor",
    "color_select", "color_status_bg", "color_status_fg", "color_note", "color_inst", "color_fx", "color_rec", "color_accent"
};

uint16_t g_pal[16];

void conf_build_palette(void)
{
    int i;
    for (i = 0; i < 16; i++) {
        unsigned c = g_conf.col[i];
        g_pal[i] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c & 0xFF) >> 3));
    }
}

void conf_defaults(void)
{
    memset(&g_conf, 0, sizeof g_conf);
    g_conf.width = 40;
    g_conf.font = 0;
    g_conf.fg = 7;  g_conf.bg = 0;           /* DOS: light gray on black */
    g_conf.ed_fg = 15; g_conf.ed_bg = 1;     /* white on navy */
    g_conf.ed_kw = 11;
    g_conf.ed_type = 14;
    g_conf.ed_str = 10;
    g_conf.ed_com = 7;
    g_conf.ed_num = 13;
    g_conf.ed_pre = 9;
    g_conf.ed_lnum = 6;
    g_conf.ed_status_fg = 0;
    g_conf.ed_status_bg = 6;
    g_conf.ed_sel = 3;
    g_conf.syntax = 1;
    g_conf.line_numbers = 1;
    g_conf.tabsize = 4;
    g_conf.autoindent = 1;
    g_conf.cursor = 1;
    g_conf.cursor_style = 2;                 /* blinking bar */
    g_conf.mute = 0;
    g_conf.volume = 80;
    g_conf.backlight = 200;
    g_conf.kbd_light = 64;
    g_conf.cpu_mhz = 100;
    g_conf.history = 32;
    g_conf.click = 0;
    g_conf.lcd_bits = 16;
    g_conf.lcd_madctl = 0x48;
    g_conf.lcd_invert = 1;
    g_conf.bl_swap = 0;
    g_conf.cpu_mhz_idle = 0;
    g_conf.cpu_mhz_run = 0;
    g_conf.splash = 1;
    g_conf.splash_ms = 1500;
    g_conf.break_key = BREAK_BOTH;
    g_conf.auto_close = 1;
    g_conf.max_files = 4;
    g_conf.history_save = 1;
    strcpy(g_conf.prompt, "$p> ");
    strcpy(g_conf.home, "/CT");
    /* tracker */
#if defined(PICO_RP2040) && PICO_RP2040
    g_conf.cpu_mhz_play = 133;
    g_conf.pool_kb = 64;
#else
    g_conf.cpu_mhz_play = 150;
    g_conf.pool_kb = 224;
#endif
    g_conf.idle_clock = 1;
    g_conf.sample_rate = 16000;
    g_conf.bit_depth = 16;
    g_conf.channels = 2;
    g_conf.buffer_size = 256;
    g_conf.core_split = 1;
    g_conf.ui_beeps = 1;
    g_conf.playhead = 0;
    g_conf.count_in = 1;
    g_conf.follow = 1;
    g_conf.follow_page = 1;
    g_conf.transpose = 0;
    g_conf.autosave = 1;
    g_conf.autosave_min = 10;
    g_conf.export_rate = 44100;
    g_conf.export_bits = 16;
    g_conf.export_channels = 2;
    g_conf.grid = 1;
    g_conf.metronome = 0;
    g_conf.octave = 4;
    g_conf.edit_step = 1;
    g_conf.beat_every = 4;
    g_conf.bar_every = 16;
    g_conf.boot_tracker = 1;
    memcpy(g_conf.col, def_col, sizeof def_col);
    strcpy(g_conf.song_dir, "/CT/songs");
    strcpy(g_conf.wip_dir, "/CT/WIP");
    strcpy(g_conf.kit_dir, "/CT/kits");
    strcpy(g_conf.sample_dir, "/CT/samples");
    strcpy(g_conf.loop_dir, "/CT/loops");
    strcpy(g_conf.export_format, "wav");
    conf_build_palette();
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

typedef struct { const char *key; int *ip; int lo, hi; int color; const char *help; } IntKey;

static IntKey ikeys[] = {
    /* --- audio --- */
    {"sample_rate", &g_conf.sample_rate, 8000, 32000, 0, "live synth rate: 8000 16000 22050 32000"},
    {"bit_depth", &g_conf.bit_depth, 8, 32, 0, "engine depth: 8 (lofi) 16, 32 (float master, RP2350)"},
    {"channels", &g_conf.channels, 1, 2, 0, "output: 1 mono, 2 stereo"},
    {"buffer_size", &g_conf.buffer_size, 64, 1024, 0, "audio buffer in frames (latency)"},
    {"core_split", &g_conf.core_split, 0, 1, 0, "1: core0 UI+sequencer, core1 audio mixer"},
    {"volume", &g_conf.volume, 0, 100, 0, "speaker volume %"},
    {"mute", &g_conf.mute, 0, 1, 0, "silence all sound"},
    {"key_click", &g_conf.click, 0, 1, 0, "click on every key"},
    {"ui_beeps", &g_conf.ui_beeps, 0, 1, 0, "beeps for errors and saves"},
    {"metronome", &g_conf.metronome, 0, 1, 0, "click on every beat while playing"},
    {"sample_pool_kb", &g_conf.pool_kb, 16, 400, 0, "RAM for samples, loops and kits"},
    /* --- clock --- */
    {"cpu_mhz", &g_conf.cpu_mhz, 48, 300, 0, "base clock (RP2040 max 200, RP2350 max 300)"},
    {"cpu_mhz_play", &g_conf.cpu_mhz_play, 0, 300, 0, "clock while playing/rendering (0 = base)"},
    {"idle_clock", &g_conf.idle_clock, 0, 1, 0, "drop to the base clock when idle"},
    /* --- tracker --- */
    {"grid", &g_conf.grid, 0, 1, 0, "0 compact (8x8), 1 comfortable (8x10)"},
    {"playhead", &g_conf.playhead, 0, 1, 0, "0 inverse, 1 bright colour"},
    {"follow", &g_conf.follow, 0, 1, 0, "the view follows the playhead"},
    {"follow_page", &g_conf.follow_page, 0, 1, 0, "1 page at a time, 0 centred"},
    {"count_in", &g_conf.count_in, 0, 4, 0, "bars of count-in when recording"},
    {"transpose", &g_conf.transpose, -24, 24, 0, "master transpose (semitones)"},
    {"octave", &g_conf.octave, 0, 8, 0, "starting edit octave"},
    {"edit_step", &g_conf.edit_step, 0, 16, 0, "rows to move after entering a note"},
    {"beat_every", &g_conf.beat_every, 1, 16, 0, "beat highlight every N rows"},
    {"bar_every", &g_conf.bar_every, 1, 64, 0, "bar line every N rows"},
    {"autosave", &g_conf.autosave, 0, 1, 0, "save the song to the WIP folder"},
    {"autosave_min", &g_conf.autosave_min, 1, 120, 0, "minutes between autosaves"},
    {"export_rate", &g_conf.export_rate, 8000, 48000, 0, "render/bounce rate (44100)"},
    {"export_bits", &g_conf.export_bits, 8, 32, 0, "WAV bits: 8 16 24 32 (float)"},
    {"export_channels", &g_conf.export_channels, 1, 2, 0, "WAV channels"},
    {"boot_tracker", &g_conf.boot_tracker, 0, 1, 0, "1 start in the tracker, 0 the CLI"},
    /* --- display & system --- */
    {"width", &g_conf.width, 40, 64, 0, "CLI columns: 40 or 64"},
    {"font", &g_conf.font, 0, 1, 0, "CLI font 0 8x10, 1 5x10"},
    {"fg", &g_conf.fg, 0, 15, 1, "CLI text colour"},
    {"bg", &g_conf.bg, 0, 15, 1, "CLI background"},
    {"editor_fg", &g_conf.ed_fg, 0, 15, 1, 0},
    {"editor_bg", &g_conf.ed_bg, 0, 15, 1, 0},
    {"keyword_color", &g_conf.ed_kw, 0, 15, 1, 0},
    {"type_color", &g_conf.ed_type, 0, 15, 1, 0},
    {"string_color", &g_conf.ed_str, 0, 15, 1, 0},
    {"comment_color", &g_conf.ed_com, 0, 15, 1, 0},
    {"number_color", &g_conf.ed_num, 0, 15, 1, 0},
    {"preproc_color", &g_conf.ed_pre, 0, 15, 1, 0},
    {"linenum_color", &g_conf.ed_lnum, 0, 15, 1, 0},
    {"status_fg", &g_conf.ed_status_fg, 0, 15, 1, 0},
    {"status_bg", &g_conf.ed_status_bg, 0, 15, 1, 0},
    {"match_color", &g_conf.ed_sel, 0, 15, 1, 0},
    {"syntax", &g_conf.syntax, 0, 1, 0, "editor syntax colours"},
    {"line_numbers", &g_conf.line_numbers, 0, 1, 0, 0},
    {"tabsize", &g_conf.tabsize, 1, 8, 0, 0},
    {"autoindent", &g_conf.autoindent, 0, 1, 0, 0},
    {"auto_close", &g_conf.auto_close, 0, 1, 0, 0},
    {"max_files", &g_conf.max_files, 1, 8, 0, 0},
    {"cursor", &g_conf.cursor, 0, 1, 0, "show the CLI cursor"},
    {"cursor_style", &g_conf.cursor_style, 0, 2, 0, "0 underline, 1 block, 2 blinking bar"},
    {"backlight", &g_conf.backlight, 0, 255, 0, 0},
    {"kbd_backlight", &g_conf.kbd_light, 0, 255, 0, 0},
    {"history", &g_conf.history, 4, 200, 0, 0},
    {"history_save", &g_conf.history_save, 0, 1, 0, 0},
    {"lcd_bits", &g_conf.lcd_bits, 16, 18, 0, 0},
    {"lcd_madctl", &g_conf.lcd_madctl, 0, 255, 0, 0},
    {"lcd_invert", &g_conf.lcd_invert, 0, 1, 0, 0},
    {"bl_swap", &g_conf.bl_swap, 0, 1, 0, 0},
    {"splash", &g_conf.splash, 0, 1, 0, 0},
    {"splash_ms", &g_conf.splash_ms, 0, 30000, 0, 0},
    {0, 0, 0, 0, 0, 0}
};

typedef struct { const char *key; char *sp; int size; } StrKey;
static StrKey skeys[] = {
    {"song_dir", g_conf.song_dir, sizeof g_conf.song_dir},
    {"wip_dir", g_conf.wip_dir, sizeof g_conf.wip_dir},
    {"kit_dir", g_conf.kit_dir, sizeof g_conf.kit_dir},
    {"sample_dir", g_conf.sample_dir, sizeof g_conf.sample_dir},
    {"loop_dir", g_conf.loop_dir, sizeof g_conf.loop_dir},
    {"export_format", g_conf.export_format, sizeof g_conf.export_format},
    {"last_song", g_conf.last_song, sizeof g_conf.last_song},
    {"prompt", g_conf.prompt, sizeof g_conf.prompt},
    {"home", g_conf.home, sizeof g_conf.home},
    {"autoexec", g_conf.autoexec, sizeof g_conf.autoexec},
    {0, 0, 0}
};

static int parse_bool(const char *v, int *out)
{
    if (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true")) { *out = 1; return 1; }
    if (!strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false")) { *out = 0; return 1; }
    return 0;
}

static int parse_hex_color(const char *v, unsigned *out)
{
    char *e;
    unsigned long x;
    if (*v == '#') v++;
    else if (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) v += 2;
    x = strtoul(v, &e, 16);
    if (e == v || *e || x > 0xFFFFFF) return 0;
    if (strlen(v) == 3) x = ((x & 0xF00) << 12) | ((x & 0xF00) << 8) | ((x & 0x0F0) << 8) | ((x & 0x0F0) << 4) | ((x & 0xF) << 4) | (x & 0xF);
    *out = (unsigned)x;
    return 1;
}

int conf_set(const char *key, const char *val)
{
    int i, v;
    char *e;
    if (strncasecmp(key, "alias.", 6) == 0) return alias_set(key + 6, val) >= 0;
    for (i = 0; i < 16; i++) if (!strcasecmp(key, col_keys[i])) {
        unsigned c;
        if (!parse_hex_color(val, &c)) return -1;
        g_conf.col[i] = c;
        conf_build_palette();
        return 1;
    }
    if (!strcasecmp(key, "playhead")) {
        if (!strcasecmp(val, "inverse")) { g_conf.playhead = 0; return 1; }
        if (!strcasecmp(val, "bright")) { g_conf.playhead = 1; return 1; }
    }
    if (!strcasecmp(key, "grid")) {
        if (!strcasecmp(val, "compact")) { g_conf.grid = 0; return 1; }
        if (!strcasecmp(val, "comfortable")) { g_conf.grid = 1; return 1; }
    }
    if (!strcasecmp(key, "cursor_style") && !strcasecmp(val, "bar")) { g_conf.cursor_style = 2; return 1; }
    for (i = 0; skeys[i].key; i++) if (!strcasecmp(key, skeys[i].key)) { snprintf(skeys[i].sp, (size_t)skeys[i].size, "%s", val); return 1; }
    if (!strcasecmp(key, "break_key")) {
        static const char *bk[] = {"both", "ctrlc", "brk", "esc"};
        for (i = 0; i < 4; i++) if (!strcasecmp(val, bk[i])) { g_conf.break_key = i; return 1; }
        return -1;
    }
    for (i = 0; ikeys[i].key; i++) {
        if (strcasecmp(key, ikeys[i].key) != 0) continue;
        if (ikeys[i].color && (v = conf_color(val)) >= 0) { *ikeys[i].ip = v; return 1; }
        if (parse_bool(val, &v)) { *ikeys[i].ip = clamp(v, ikeys[i].lo, ikeys[i].hi); return 1; }
        v = (int)strtol(val, &e, 0);
        if (e == val) return -1;
        if (ikeys[i].ip == &g_conf.width) v = (v >= 64) ? 64 : 40;
        if (ikeys[i].ip == &g_conf.sample_rate) v = v <= 8000 ? 8000 : v <= 16000 ? 16000 : v <= 22050 ? 22050 : 32000;
        if (ikeys[i].ip == &g_conf.bit_depth) v = v <= 8 ? 8 : v <= 16 ? 16 : 32;
        if (ikeys[i].ip == &g_conf.export_bits) v = v <= 8 ? 8 : v <= 16 ? 16 : v <= 24 ? 24 : 32;
#if defined(PICO_RP2040) && PICO_RP2040
        if (ikeys[i].ip == &g_conf.cpu_mhz || ikeys[i].ip == &g_conf.cpu_mhz_play) if (v > 200) v = 200;
#endif
        *ikeys[i].ip = clamp(v, ikeys[i].lo, ikeys[i].hi);
        return 1;
    }
    return 0;
}

static char *trim(char *s)
{
    char *e;
    while (isspace((unsigned char)*s)) s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

int conf_load(void)
{
    int len;
    char *txt = vfs_load(CONF_PATH, &len, 0);
    char *line, *next;
    if (!txt) return 0;
    for (line = txt; line && *line; line = next) {
        char *eq, *k, *v;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        line = trim(line);
        if (!*line || *line == '#' || *line == ';' || *line == '[') continue;
        eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        k = trim(line);
        v = trim(eq + 1);
        {
            /* trailing "# comment" after a value (not inside quotes, not a #hex colour) */
            char *h = v;
            while ((h = strchr(h, '#')) != 0) {
                if (h > v && isspace((unsigned char)h[-1])) { *h = 0; v = trim(v); break; }
                h++;
            }
        }
        if (*v == '"' && v[strlen(v) - 1] == '"' && strlen(v) >= 2) { v[strlen(v) - 1] = 0; v++; }
        conf_set(k, v);
    }
    free(txt);
    g_conf.font = g_conf.width == 64 ? 1 : 0;
    conf_build_palette();
    return 1;
}

static void emit(char **p, char *end, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(*p, (size_t)(end - *p), fmt, ap);
    va_end(ap);
    if (n > 0) *p += (n < end - *p) ? n : (end - *p - 1);
}

int conf_save(void)
{
    char *buf, *p, *end;
    int i, ok;
    const int cap = 12288;
    if (!vfs_mounted()) return 0;
    vfs_mkdir("/CT");
    buf = (char *)malloc((size_t)cap);
    if (!buf) return 0;
    p = buf;
    end = buf + cap;
    emit(&p, end, "# calctracker.conf - every Calc-Tracker system setting\n");
    emit(&p, end, "# Written by Calc-Tracker; edit freely ('edit /CT/calctracker.conf'),\n");
    emit(&p, end, "# or use 'set KEY VALUE' at the CLI. Unknown keys are ignored.\n\n");
    for (i = 0; ikeys[i].key; i++) {
        if (i == 0) emit(&p, end, "# --- audio ---\n");
        if (ikeys[i].ip == &g_conf.cpu_mhz) emit(&p, end, "\n# --- clock ---\n");
        if (ikeys[i].ip == &g_conf.grid) emit(&p, end, "\n# --- tracker ---\n");
        if (ikeys[i].ip == &g_conf.width) emit(&p, end, "\n# --- display, CLI and editor (colours 0-15 or names) ---\n");
        if (ikeys[i].color) emit(&p, end, "%-17s = %s\n", ikeys[i].key, conf_color_name(*ikeys[i].ip));
        else if (ikeys[i].ip == &g_conf.lcd_madctl) emit(&p, end, "%-17s = 0x%02X\n", ikeys[i].key, *ikeys[i].ip);
        else if (ikeys[i].help) emit(&p, end, "%-17s = %-6d # %s\n", ikeys[i].key, *ikeys[i].ip, ikeys[i].help);
        else emit(&p, end, "%-17s = %d\n", ikeys[i].key, *ikeys[i].ip);
    }
    emit(&p, end, "break_key         = %s\n", conf_break_name(g_conf.break_key));
    emit(&p, end, "\n# --- tracker colours (hex #RRGGBB) ---\n");
    for (i = 0; i < 16; i++) emit(&p, end, "%-17s = #%06X\n", col_keys[i], g_conf.col[i]);
    emit(&p, end, "\n# --- folders and files ---\n");
    for (i = 0; skeys[i].key; i++) {
        if (skeys[i].sp == g_conf.prompt) emit(&p, end, "%-17s = \"%s\"\n", skeys[i].key, skeys[i].sp);
        else emit(&p, end, "%-17s = %s\n", skeys[i].key, skeys[i].sp);
    }
    for (i = 0; i < CONF_MAX_ALIAS; i++)
        if (g_conf.alias_name[i][0]) emit(&p, end, "alias.%s = %s\n", g_conf.alias_name[i], g_conf.alias_cmd[i]);
    ok = vfs_save(CONF_PATH, buf, (int)(p - buf));
    free(buf);
    return ok;
}

void conf_print(void)
{
    int i;
    for (i = 0; ikeys[i].key; i++) {
        if (ikeys[i].color) con_printf("%-16s %s\n", ikeys[i].key, conf_color_name(*ikeys[i].ip));
        else con_printf("%-16s %d\n", ikeys[i].key, *ikeys[i].ip);
    }
    for (i = 0; i < 16; i++) con_printf("%-16s #%06X\n", col_keys[i] + 0, g_conf.col[i]);
    for (i = 0; skeys[i].key; i++) con_printf("%-16s %s\n", skeys[i].key, skeys[i].sp);
    con_printf("%-16s %s\n", "break_key", conf_break_name(g_conf.break_key));
}

const char *conf_help(const char *key)
{
    int i;
    for (i = 0; ikeys[i].key; i++) if (!strcasecmp(key, ikeys[i].key)) return ikeys[i].help ? ikeys[i].help : "";
    return 0;
}

const char *alias_find(const char *name)
{
    int i;
    for (i = 0; i < CONF_MAX_ALIAS; i++)
        if (g_conf.alias_name[i][0] && strcasecmp(g_conf.alias_name[i], name) == 0) return g_conf.alias_cmd[i];
    return 0;
}

int alias_set(const char *name, const char *cmd)
{
    int i, fr = -1;
    if (!name[0] || strlen(name) >= sizeof g_conf.alias_name[0]) return -1;
    for (i = 0; i < CONF_MAX_ALIAS; i++) {
        if (g_conf.alias_name[i][0] && strcasecmp(g_conf.alias_name[i], name) == 0) {
            if (!cmd || !cmd[0]) { g_conf.alias_name[i][0] = 0; return 0; }
            snprintf(g_conf.alias_cmd[i], sizeof g_conf.alias_cmd[i], "%s", cmd);
            return i;
        }
        if (!g_conf.alias_name[i][0] && fr < 0) fr = i;
    }
    if (!cmd || !cmd[0]) return 0;
    if (fr < 0) return -1;
    snprintf(g_conf.alias_name[fr], sizeof g_conf.alias_name[fr], "%s", name);
    snprintf(g_conf.alias_cmd[fr], sizeof g_conf.alias_cmd[fr], "%s", cmd);
    return fr;
}
