/* shell.c - the Calc-Tracker command line.
 *
 * DOS-flavoured, with Linux-style file commands. A command line is split
 * into words (double quotes group words), the first word is looked up in
 * the alias table and then the command table; failing that, NAME.cbc in the
 * current directory or in /bin is run as a program.
 */
#include "shell.h"
#include "console.h"
#include "config.h"
#include "vfs.h"
#include "hal.h"
#include "editor.h"
#include "lineedit.h"
#include "ct.h"
#include "ui.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <strings.h>

#define MAXARGS 16
#define HIST_FILE "/CT/history.txt"

static LeHistory hist;
static int last_rc;

typedef struct {
    const char *name;
    int (*fn)(int argc, char **argv);
    const char *usage;
    const char *help;
} Cmd;

static const Cmd cmds[];

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static void color_msg(int fg, const char *fmt, const char *arg)
{
    con_set_fg(fg);
    con_printf(fmt, arg);
    con_default_color();
}

static void err(const char *cmd, const char *what, const char *path)
{
    con_set_fg(9);
    if (path) con_printf("%s: %s: %s\n", cmd, path, what);
    else con_printf("%s: %s\n", cmd, what);
    con_default_color();
}

static int need_sd(const char *cmd)
{
    if (vfs_mounted()) return 1;
    err(cmd, "no SD card mounted (try 'mount')", 0);
    return 0;
}

static int resolve(const char *cmd, const char *in, char *out)
{
    if (!vfs_resolve(in, out)) { err(cmd, "path too long", in); return 0; }
    return 1;
}

static int is_yes(void)
{
    int k = con_getkey();
    con_printf("%c\n", isprint(k) ? k : ' ');
    return k == 'y' || k == 'Y';
}

/* wait for a key at a screenful; returns 0 if the user pressed q/Esc */
static int page_rows;
static int more_check(void)
{
    if (++page_rows < CON_ROWS - 1) return 1;
    page_rows = 0;
    con_set_fg(14);
    con_puts("-- more (q to stop) --");
    con_default_color();
    {
        int k = con_getkey();
        con_puts("\r                      \r");
        return !(k == 'q' || k == 'Q' || k == KEY_ESC || k == KEY_CTRL('c') || k == KEY_BREAK);
    }
}

static void fmt_size(uint32_t n, char *buf)
{
    if (n < 10000) sprintf(buf, "%u", (unsigned)n);
    else if (n < 10000u * 1024u) sprintf(buf, "%uK", (unsigned)((n + 1023) / 1024));
    else sprintf(buf, "%uM", (unsigned)((n + 1024 * 1024 - 1) / (1024 * 1024)));
}

static int countdown(const char *what, int secs)
{
    uint32_t end;
    if (secs <= 0) return 1;
    con_printf("%s in %d s (any key cancels)\n", what, secs);
    end = hal_millis() + (uint32_t)secs * 1000u;
    while ((int32_t)(end - hal_millis()) > 0) {
        if (con_inkey() >= 0) { con_puts("cancelled\n"); return 0; }
        con_flush();
        hal_sleep_ms(20);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* system commands                                                     */
/* ------------------------------------------------------------------ */

static int c_battery(int argc, char **argv)
{
    int ch = 0, pct = hal_battery(&ch), i, bar;
    if (pct < 0) { err("battery", "cannot read the battery (keyboard controller did not answer)", 0); return 1; }
    con_printf("Battery: %d%%  %s\n[", pct, ch ? "charging" : "on battery");
    bar = pct / 5;
    con_set_fg(pct > 50 ? 10 : pct > 20 ? 11 : 9);
    for (i = 0; i < 20; i++) con_putc(i < bar ? '#' : '.');
    con_default_color();
    con_puts("]\n");
    return 0;
}

static int c_shutdown(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 0;
    if (!countdown("Power off", n)) return 1;
    vfs_sync();
    con_puts("Powering off...\n");
    con_flush();
    hal_poweroff();
    return 0;
}

static int c_reset(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 0;
    if (!countdown("Restart", n)) return 1;
    vfs_sync();
    con_puts("Restarting...\n");
    con_flush();
    hal_reboot();
    return 0;
}

static int c_width(int argc, char **argv)
{
    if (argc < 2) { con_printf("width %d (40 = 8x10 font, 64 = 5x10 font)\n", con_cols()); return 0; }
    if (atoi(argv[1]) != 40 && atoi(argv[1]) != 64) { err("width", "use 40 or 64", 0); return 1; }
    g_conf.width = atoi(argv[1]);
    g_conf.font = g_conf.width == 64;
    con_set_width(g_conf.width);
    con_clear();
    conf_save();
    con_printf("%d x %d\n", con_cols(), con_rows());
    return 0;
}

static int c_font(int argc, char **argv)
{
    if (argc < 2) {
        con_printf("font %s  (fonts: 8x10 = 40 columns, 5x10 = 64 columns)\n", g_conf.font ? "5x10" : "8x10");
        return 0;
    }
    if (!strcmp(argv[1], "8x10") || !strcmp(argv[1], "0") || !strcasecmp(argv[1], "dos")) g_conf.font = 0;
    else if (!strcmp(argv[1], "5x10") || !strcmp(argv[1], "1") || !strcasecmp(argv[1], "small")) g_conf.font = 1;
    else { err("font", "use 8x10 or 5x10", 0); return 1; }
    g_conf.width = g_conf.font ? 64 : 40;
    con_set_width(g_conf.width);
    con_clear();
    conf_save();
    return 0;
}

static int c_cls(int argc, char **argv)
{
    con_default_color();
    con_clear();
    return 0;
}

typedef struct { const char *name; int fg, bg, efg, ebg; } Theme;
static const Theme themes[] = {
    {"dos", 7, 0, 15, 4},
    {"classic", 15, 4, 15, 4},
    {"turbo", 14, 1 + 3, 14, 4},
    {"green", 10, 0, 10, 0},
    {"amber", 11, 0, 11, 0},
    {"paper", 0, 15, 0, 15},
    {"matrix", 2, 0, 10, 0},
    {"night", 12, 0, 7, 0},
    {0, 0, 0, 0, 0}
};

static int c_color(int argc, char **argv)
{
    int fg, bg, i;
    if (argc < 2) {
        con_printf("color %s on %s   (editor %s on %s)\n", conf_color_name(g_conf.fg), conf_color_name(g_conf.bg),
                   conf_color_name(g_conf.ed_fg), conf_color_name(g_conf.ed_bg));
        con_puts("usage: color FG [BG] | color theme NAME | color list\n");
        con_puts("themes:");
        for (i = 0; themes[i].name; i++) con_printf(" %s", themes[i].name);
        con_puts("\n");
        return 0;
    }
    if (!strcmp(argv[1], "list")) {
        for (i = 0; i < 16; i++) {
            con_set_color(i == 0 ? 7 : i, i == 0 ? 8 : 0);
            con_printf("%2d %-13s", i, conf_color_name(i));
            con_default_color();
            if (i % 2 == 1 || con_cols() < 64) con_puts("\n");
        }
        con_default_color();
        return 0;
    }
    if (!strcmp(argv[1], "theme") || !strcmp(argv[0], "theme")) {
        const char *n = !strcmp(argv[0], "theme") ? argv[1] : (argc > 2 ? argv[2] : "");
        for (i = 0; themes[i].name; i++) if (!strcasecmp(themes[i].name, n)) break;
        if (!themes[i].name) { err("theme", "unknown theme", n); return 1; }
        g_conf.fg = themes[i].fg; g_conf.bg = themes[i].bg;
        g_conf.ed_fg = themes[i].efg; g_conf.ed_bg = themes[i].ebg;
        con_default_color();
        con_clear();
        conf_save();
        return 0;
    }
    fg = conf_color(argv[1]);
    bg = argc > 2 ? conf_color(argv[2]) : g_conf.bg;
    if (fg < 0 || bg < 0) { err("color", "colours are 0-15 or names (color list)", 0); return 1; }
    if (fg == bg) { err("color", "foreground and background are the same", 0); return 1; }
    g_conf.fg = fg;
    g_conf.bg = bg;
    con_default_color();
    con_clear();
    conf_save();
    return 0;
}

static int onoff(const char *s, int cur)
{
    if (!s) return !cur;
    if (!strcasecmp(s, "on") || !strcmp(s, "1") || !strcasecmp(s, "show")) return 1;
    if (!strcasecmp(s, "off") || !strcmp(s, "0") || !strcasecmp(s, "hide")) return 0;
    return -1;
}

static int c_cursor(int argc, char **argv)
{
    int v;
    if (argc > 1 && (!strcasecmp(argv[1], "block") || !strcasecmp(argv[1], "underline") || !strcasecmp(argv[1], "bar"))) {
        g_conf.cursor_style = !strcasecmp(argv[1], "bar") ? 2 : !strcasecmp(argv[1], "block");
        conf_save();
        return 0;
    }
    v = onoff(argc > 1 ? argv[1] : 0, g_conf.cursor);
    if (v < 0) { err("cursor", "use on, off, block or underline", 0); return 1; }
    g_conf.cursor = v;
    con_cursor(v);
    conf_save();
    con_printf("cursor %s\n", v ? "on" : "off");
    return 0;
}

static int c_beep(int argc, char **argv)
{
    int hz = argc > 1 ? atoi(argv[1]) : 880;
    int ms = argc > 2 ? atoi(argv[2]) : 200;
    if (hz < 20 || hz > 20000 || ms < 1 || ms > 10000) { err("beep", "frequency 20-20000 Hz, duration 1-10000 ms", 0); return 1; }
    if (g_conf.mute) { con_puts("(muted - 'mute off' to hear it)\n"); return 0; }
    if (audio_running()) { eng_click(1); return 0; }      /* the speakers belong to the engine */
    hal_tone(hz, ms);
    hal_tone_off();
    return 0;
}

static int c_mute(int argc, char **argv)
{
    int v = onoff(argc > 1 ? argv[1] : 0, g_conf.mute);
    if (v < 0) { err("mute", "use on or off", 0); return 1; }
    g_conf.mute = v;
    if (v && !audio_running()) hal_tone_off();
    hal_audio_volume(v ? 0 : g_conf.volume);
    conf_save();
    con_printf("sound %s\n", v ? "muted" : "on");
    return 0;
}

static int c_df(int argc, char **argv)
{
    uint32_t tot, fr;
    if (!need_sd("df")) return 1;
    if (!vfs_space(&tot, &fr)) { err("df", vfs_error(), 0); return 1; }
    con_printf("SD card (%s)\n", vfs_fstype());
    con_printf(" total %8u KB  (%u MB)\n", (unsigned)tot, (unsigned)(tot / 1024));
    con_printf(" used  %8u KB  %d%%\n", (unsigned)(tot - fr), tot ? (int)((uint64_t)(tot - fr) * 100 / tot) : 0);
    con_printf(" free  %8u KB  (%u MB)\n", (unsigned)fr, (unsigned)(fr / 1024));
    return 0;
}

static uint32_t tree_files, tree_dirs, tree_bytes;

static void tree_walk(const char *path, char *prefix, int depth)
{
    void *d;
    vdirent e, cur;
    int have, pl = (int)strlen(prefix);
    if (depth > 12) return;
    d = vfs_opendir(path);
    if (!d) return;
    have = vfs_readdir(d, &cur);
    while (have) {
        int last;
        char sz[16];
        have = vfs_readdir(d, &e);
        last = !have;
        if (!more_check()) { vfs_closedir(d); return; }
        con_printf("%s%s", prefix, last ? "`-- " : "|-- ");
        if (cur.isdir) {
            con_set_fg(12);
            con_printf("%s/\n", cur.name);
            con_default_color();
            tree_dirs++;
            if (pl + 5 < 60) {
                char sub[VFS_PATH];
                snprintf(sub, sizeof sub, "%s%s%s", path, strcmp(path, "/") ? "/" : "", cur.name);
                strcat(prefix, last ? "    " : "|   ");
                tree_walk(sub, prefix, depth + 1);
                prefix[pl] = 0;
            }
        } else {
            fmt_size(cur.size, sz);
            con_printf("%s ", cur.name);
            con_set_fg(8);
            con_printf("%s\n", sz);
            con_default_color();
            tree_files++;
            tree_bytes += cur.size;
        }
        cur = e;
    }
    vfs_closedir(d);
}

static int c_tree(int argc, char **argv)
{
    char path[VFS_PATH], prefix[80] = "";
    uint32_t tot, fr;
    if (!need_sd("tree")) return 1;
    if (!resolve("tree", argc > 1 ? argv[1] : ".", path)) return 1;
    tree_files = tree_dirs = tree_bytes = 0;
    page_rows = 0;
    con_set_fg(12);
    con_printf("%s\n", path);
    con_default_color();
    tree_walk(path, prefix, 0);
    con_printf("%u directories, %u files, %u KB\n", (unsigned)tree_dirs, (unsigned)tree_files, (unsigned)((tree_bytes + 1023) / 1024));
    if (vfs_space(&tot, &fr)) con_printf("SD: %u KB used, %u KB free\n", (unsigned)(tot - fr), (unsigned)fr);
    return 0;
}

static int c_sd(int argc, char **argv)
{
    uint32_t tot, fr;
    char label[40] = "";
    con_printf("SD card : %s\n", hal_sd_present() ? "present" : "not detected");
    con_printf("Type    : %s\n", hal_sd_present() ? (hal_sd_hc() ? "SDHC/SDXC (block addressed)" : "SDSC (byte addressed)") : "-");
    con_printf("Mounted : %s\n", vfs_mounted() ? "yes" : "no");
    if (vfs_mounted()) {
        vfs_label(label, sizeof label);
        con_printf("Format  : %s\n", vfs_fstype());
        if (label[0]) con_printf("Label   : %s\n", label);
        if (vfs_space(&tot, &fr)) {
            con_printf("Size    : %u MB\n", (unsigned)(tot / 1024));
            con_printf("Free    : %u MB\n", (unsigned)(fr / 1024));
        }
    }
    return 0;
}

static int c_mount(int argc, char **argv)
{
    if (vfs_mounted()) { con_puts("already mounted\n"); return 0; }
    if (!vfs_mount()) { err("mount", "no card, or not FAT/exFAT formatted", 0); return 1; }
    strcpy(vfs_cwd, "/");
    con_puts("SD card mounted\n");
    if (conf_load()) con_puts("settings loaded from " CONF_PATH "\n");
    return 0;
}

static int c_unmount(int argc, char **argv)
{
    if (!vfs_mounted()) { con_puts("not mounted\n"); return 0; }
    vfs_sync();
    vfs_unmount();
    strcpy(vfs_cwd, "/");
    con_puts("SD card unmounted - safe to remove\n");
    return 0;
}

static int c_sync(int argc, char **argv)
{
    if (!need_sd("sync")) return 1;
    vfs_sync();
    con_puts("buffers flushed\n");
    return 0;
}

static int c_mem(int argc, char **argv)
{
    size_t tot = hal_ram_total(), fr = hal_ram_free(), lg = hal_ram_largest();
    con_printf("SRAM total    %4u KB\n", (unsigned)(tot / 1024));
    con_printf("heap free     %4u KB\n", (unsigned)(fr / 1024));
    con_printf("largest block %4u KB\n", (unsigned)(lg / 1024));
    con_printf("sample pool   %4d KB free of %d KB\n", smp_pool_free() / 1024, smp_pool_size() / 1024);
    con_printf("patterns      %4d used (%u bytes each)\n", song_pat_count(&g_song), (unsigned)sizeof(Pattern));
    return 0;
}

static int c_uptime(int argc, char **argv)
{
    uint32_t s = hal_millis() / 1000;
    con_printf("up %ud %02u:%02u:%02u\n", (unsigned)(s / 86400), (unsigned)(s / 3600 % 24), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    return 0;
}

static int c_version(int argc, char **argv)
{
    con_printf("Calc-Tracker %s - a tracker / beat maker for the PicoCalc\n", CT_VERSION);
    con_printf("engine: %d Hz live, %d-bit, %d tracks + 10 drum voices\n", eng_rate(), g_conf.bit_depth, CT_TRACKS);
    con_printf("chip %s, built %s\n", hal_chip(), __DATE__);
    return 0;
}

static int c_temp(int argc, char **argv)
{
    float t = hal_temp_c();
    con_printf("%s die temperature: %.1f C (%.1f F)\n", hal_chip(), t, t * 9.0f / 5.0f + 32.0f);
    return 0;
}

static int c_clock(int argc, char **argv)
{
#if defined(PICO_RP2040) && PICO_RP2040
    const int maxm = 200;
#else
    const int maxm = 300;
#endif
    if (argc > 1) {
        int *slot = &g_conf.cpu_mhz;
        const char *v = argv[1];
        int m;
        if (!strcasecmp(argv[1], "play")) { slot = &g_conf.cpu_mhz_play; v = argc > 2 ? argv[2] : "0"; }
        else if (!strcasecmp(argv[1], "idle")) {
            g_conf.idle_clock = argc > 2 ? (strcasecmp(argv[2], "off") && strcmp(argv[2], "0")) : !g_conf.idle_clock;
            conf_save();
            con_printf("idle clock drop %s\n", g_conf.idle_clock ? "on" : "off");
            return 0;
        }
        m = atoi(v);
        if ((slot == &g_conf.cpu_mhz && m == 0) || (m != 0 && (m < 48 || m > maxm))) {
            con_printf("clock: MHz between 48 and %d (clock play 0 = same as base)\n", maxm);
            return 1;
        }
        *slot = m;
        conf_save();
        if (slot == &g_conf.cpu_mhz && hal_set_cpu_mhz(m)) hal_audio_retime();
    }
    con_printf("CPU clock: %d.%03d MHz (max %d)\n", hal_cpu_khz() / 1000, hal_cpu_khz() % 1000, maxm);
    con_printf("  base %d MHz, while playing %d MHz, idle drop %s\n", g_conf.cpu_mhz,
               g_conf.cpu_mhz_play ? g_conf.cpu_mhz_play : g_conf.cpu_mhz, g_conf.idle_clock ? "on" : "off");
    con_puts("  clock N | clock play N | clock idle on|off\n");
    return 0;
}

static int c_backlight(int argc, char **argv)
{
    if (argc < 2) { con_printf("backlight %d, keyboard %d (0-255)\n", g_conf.backlight, g_conf.kbd_light); return 0; }
    g_conf.backlight = atoi(argv[1]) < 0 ? 0 : atoi(argv[1]) > 255 ? 255 : atoi(argv[1]);
    if (argc > 2) g_conf.kbd_light = atoi(argv[2]) < 0 ? 0 : atoi(argv[2]) > 255 ? 255 : atoi(argv[2]);
    hal_backlight(g_conf.backlight);
    hal_kbdlight(g_conf.kbd_light);
    conf_save();
    return 0;
}

static int c_exit(int argc, char **argv)
{
    /* With the PicoCalc SD boot loader in flash, a restart lands back in
     * its menu; on a stand-alone install it simply restarts CalcIDE. */
    vfs_sync();
    con_puts("Returning to the PicoCalc launcher...\n");
    con_flush();
    hal_sleep_ms(200);
    hal_reboot();
    return 0;
}

static int c_bye(int argc, char **argv)
{
    con_puts("Bye!\n");
    con_flush();
    hal_sleep_ms(400);
    vfs_sync();
    hal_poweroff();
    return 0;
}

static int c_bootsel(int argc, char **argv)
{
    con_puts("Rebooting into the USB bootloader (drop a .uf2 on the RP2350/RPI-RP2 drive)...\n");
    vfs_sync();
    hal_reboot_to_bootloader();
    return 0;
}

static int wav_poll(int pos, int len)
{
    static int last = -1;
    int k;
    if (pos / 1000 != last) {
        last = pos / 1000;
        con_printf("\r  %d:%02d / %d:%02d ", pos / 60000, pos / 1000 % 60, len / 60000, len / 1000 % 60);
        con_flush();
    }
    k = con_inkey();
    return k >= 0;
}

static int c_play(int argc, char **argv)
{
    char full[VFS_PATH], err2[96];
    const char *dot;
    int isdir = 0;
    if (argc < 2) {
        if (g_seq.mode != PLAY_STOP) { eng_stop(); con_puts("stopped\n"); return 0; }
        con_puts("usage: play FILE.song | FILE.wav   (play with no file stops)\n");
        return 1;
    }
    if (!need_sd("play")) return 1;
    if (!vfs_resolve(argv[1], full) || !vfs_stat(full, &isdir, 0) || isdir) {
        /* try the song folders */
        snprintf(full, sizeof full, "%s/%s", g_conf.wip_dir, argv[1]);
        if (!vfs_stat(full, &isdir, 0)) snprintf(full, sizeof full, "%s/%s", g_conf.song_dir, argv[1]);
        if (!vfs_stat(full, &isdir, 0)) { err("play", "no such file", argv[1]); return 1; }
    }
    if (g_conf.mute) con_puts("(muted - 'mute off' to hear it)\n");
    dot = strrchr(full, '.');
    if (dot && !strcasecmp(dot, ".wav")) {
        int r;
        con_printf("playing %s (any key stops)\n", vfs_basename(full));
        r = audio_play_wav(full, wav_poll);
        con_puts("\n");
        if (r < 0) { err("play", audio_error(), 0); return 1; }
        return 0;
    }
    if (!songfile_load(&g_song, full, err2, sizeof err2)) { err("play", err2, 0); return 1; }
    if (!audio_running()) audio_start();
    eng_play(PLAY_SONG, 0, 0);
    con_printf("playing %s - 'play' or 'stop' stops, 'tracker' to see it\n", g_song.name);
    return 0;
}

static int c_stop(int argc, char **argv) { eng_stop(); return 0; }

static int c_tracker(int argc, char **argv)
{
    if (argc > 1) {
        char full[VFS_PATH], e2[96];
        if (vfs_resolve(argv[1], full) && songfile_load(&g_song, full, e2, sizeof e2)) { }
        else { err("tracker", e2, argv[1]); }
    }
    tracker_run();
    return 0;
}

static int c_render(int argc, char **argv)
{
    char out[VFS_PATH], base[48], e2[96];
    char *d;
    int ok;
    if (!need_sd("render")) return 1;
    if (argc > 1) {
        char full[VFS_PATH];
        if (!vfs_resolve(argv[1], full) || !songfile_load(&g_song, full, e2, sizeof e2)) { err("render", e2, argv[1]); return 1; }
    }
    snprintf(base, sizeof base, "%s", g_song.name);
    if ((d = strrchr(base, '.')) != 0) *d = 0;
    vfs_mkdir("/CT"); vfs_mkdir(g_conf.song_dir);
    if (argc > 2) snprintf(out, sizeof out, "%s", argv[2]);
    else snprintf(out, sizeof out, "%s/%s.wav", g_conf.song_dir, base);
    con_printf("rendering %s -> %s at %d Hz, %d-bit...\n", g_song.name, out, g_conf.export_rate, g_conf.export_bits);
    con_flush();
    ok = render_song_wav(out, g_conf.export_rate, g_conf.export_bits, PLAY_SONG, 0, 0);
    if (!ok) { err("render", vfs_error(), out); return 1; }
    con_printf("done: %s\n", out);
    return 0;
}

static int c_songs(int argc, char **argv)
{
    const char *dirs[2] = {g_conf.wip_dir, g_conf.song_dir};
    int d;
    for (d = 0; d < 2; d++) {
        void *h = vfs_opendir(dirs[d]);
        vdirent e;
        con_set_fg(14);
        con_printf("%s %s\n", dirs[d], d ? "(rendered)" : "(work in progress)");
        con_default_color();
        if (!h) { con_puts("  (none)\n"); continue; }
        while (vfs_readdir(h, &e)) if (!e.isdir) con_printf("  %-28s %6u\n", e.name, (unsigned)e.size);
        vfs_closedir(h);
    }
    return 0;
}

static int c_kit(int argc, char **argv)
{
    int i;
    char e2[96], path[VFS_PATH];
    if (argc < 2 || !strcmp(argv[1], "list")) {
        con_puts("built-in kits:");
        for (i = 0; i < kit_builtin_count(); i++) con_printf(" %s", kit_builtin_name(i));
        con_printf("\ncurrent: %s   (kit NAME | kit load FILE | kit save NAME)\n", g_song.kit.name);
        return 0;
    }
    if (!strcmp(argv[1], "save") && argc > 2) {
        if (!need_sd("kit")) return 1;
        vfs_mkdir(g_conf.kit_dir);
        snprintf(path, sizeof path, "%s/%s.kit", g_conf.kit_dir, argv[2]);
        snprintf(g_song.kit.name, sizeof g_song.kit.name, "%s", argv[2]);
        if (!kitfile_save(&g_song.kit, path)) { err("kit", vfs_error(), path); return 1; }
        con_printf("saved %s\n", path);
        return 0;
    }
    if (!strcmp(argv[1], "load") && argc > 2) {
        if (!vfs_resolve(argv[2], path) || !kitfile_load(&g_song.kit, path, e2, sizeof e2)) { err("kit", e2, argv[2]); return 1; }
        kit_load_samples(&g_song.kit);
        con_printf("kit %s\n", g_song.kit.name);
        return 0;
    }
    if (!kit_builtin(&g_song.kit, argv[1])) { err("kit", "no such kit", argv[1]); return 1; }
    kit_load_samples(&g_song.kit);
    con_printf("kit %s\n", g_song.kit.name);
    return 0;
}

static int c_bpm(int argc, char **argv)
{
    if (argc > 1) { int v = atoi(argv[1]); if (v >= 20 && v <= 400) g_song.bpm = v; }
    con_printf("BPM %d\n", g_song.bpm);
    return 0;
}

static int c_rate(int argc, char **argv)
{
    if (argc > 1) {
        char b[16];
        snprintf(b, sizeof b, "%s", argv[1]);
        conf_set("sample_rate", b);
        if (audio_running()) { audio_stop(); audio_start(); }
        conf_save();
    }
    con_printf("live rate %d Hz (8000 16000 22050 32000); WAV playback up to 48000\n", g_conf.sample_rate);
    return 0;
}

static int c_audio(int argc, char **argv)
{
    con_printf("rate %d Hz  bits %d  channels %d  buffer %d  core split %s\n", g_conf.sample_rate, g_conf.bit_depth,
               g_conf.channels, g_conf.buffer_size, g_conf.core_split ? "on (audio on core 1)" : "off (audio IRQ on core 0)");
    con_printf("load %d%%  pool %d/%d KB free  output %s\n", audio_load(), smp_pool_free() / 1024, smp_pool_size() / 1024,
               audio_running() ? "running" : "stopped");
    if (argc > 1 && !strcmp(argv[1], "restart")) { audio_stop(); audio_start(); con_puts("restarted\n"); }
    return 0;
}

static int c_samples(int argc, char **argv)
{
    int i, n = 0;
    for (i = 0; i < CT_MAX_SAMPLES; i++) if (g_samples[i].used) {
        con_printf("%2d %-20s %6ld frames %5ld Hz\n", i, g_samples[i].name, (long)g_samples[i].len, (long)g_samples[i].rate);
        n++;
    }
    if (argc > 1) {
        char full[VFS_PATH];
        int s;
        if (!vfs_resolve(argv[1], full)) return 1;
        s = smp_load_wav(full, eng_rate() > 22050 ? eng_rate() : 22050);
        if (s < 0) { err("samples", smp_error(), full); return 1; }
        con_printf("loaded into slot %d\n", s);
        return 0;
    }
    con_printf("%d sample(s), %d KB free  (samples FILE.wav loads one)\n", n, smp_pool_free() / 1024);
    return 0;
}

static int c_gpio(int argc, char **argv)
{
    int pin, v;
    if (argc < 2) {
        con_puts("usage: gpio PIN [in|out|up|down|0|1]\nfree pins:");
        for (pin = 0; pin < 30; pin++) if (hal_gpio_free(pin)) con_printf(" %d", pin);
        con_puts("\n");
        return 0;
    }
    pin = atoi(argv[1]);
    if (!hal_gpio_free(pin)) { err("gpio", "pin is used by the PicoCalc or does not exist", argv[1]); return 1; }
    if (argc > 2) {
        const char *m = argv[2];
        if (!strcasecmp(m, "in")) hal_gpio_mode(pin, HAL_GPIO_IN);
        else if (!strcasecmp(m, "out")) hal_gpio_mode(pin, HAL_GPIO_OUT);
        else if (!strcasecmp(m, "up")) hal_gpio_mode(pin, HAL_GPIO_PULLUP);
        else if (!strcasecmp(m, "down")) hal_gpio_mode(pin, HAL_GPIO_PULLDOWN);
        else if (!strcmp(m, "0") || !strcmp(m, "1")) { hal_gpio_mode(pin, HAL_GPIO_OUT); hal_gpio_write(pin, m[0] == '1'); }
        else { err("gpio", "use in, out, up, down, 0 or 1", 0); return 1; }
    }
    v = hal_gpio_read(pin);
    con_printf("GP%d = %d\n", pin, v);
    return 0;
}

static int c_history(int argc, char **argv)
{
    int i;
    if (argc > 1 && (!strcmp(argv[1], "-c") || !strcmp(argv[1], "clear"))) {
        le_history_clear(&hist);
        if (vfs_mounted()) vfs_remove(HIST_FILE);
        return 0;
    }
    page_rows = 0;
    for (i = 0; i < hist.count; i++) {
        if (!more_check()) break;
        con_printf("%3d  %s\n", i + 1, hist.lines[i]);
    }
    return 0;
}

static int c_alias(int argc, char **argv)
{
    int i;
    char cmd[80] = "";
    char name[20];
    if (argc < 2) {
        for (i = 0; i < CONF_MAX_ALIAS; i++)
            if (g_conf.alias_name[i][0]) con_printf("%-10s = %s\n", g_conf.alias_name[i], g_conf.alias_cmd[i]);
        return 0;
    }
    {
        char *eq = strchr(argv[1], '=');
        if (eq) {
            int nl = (int)(eq - argv[1]);
            if (nl >= (int)sizeof name) nl = sizeof name - 1;
            memcpy(name, argv[1], (size_t)nl);
            name[nl] = 0;
            snprintf(cmd, sizeof cmd, "%s", eq + 1);
            i = 2;
        } else {
            snprintf(name, sizeof name, "%s", argv[1]);
            i = 2;
            if (argc == 2) {
                const char *a = alias_find(name);
                if (a) con_printf("%s = %s\n", name, a);
                else err("alias", "no such alias", name);
                return a ? 0 : 1;
            }
        }
        for (; i < argc; i++) {
            if (cmd[0] && strlen(cmd) + 1 < sizeof cmd) strcat(cmd, " ");
            strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 1);
        }
    }
    if (alias_set(name, cmd) < 0) { err("alias", "alias table full or name too long", 0); return 1; }
    conf_save();
    return 0;
}

static int c_unalias(int argc, char **argv)
{
    if (argc < 2) { con_puts("usage: unalias NAME\n"); return 1; }
    alias_set(argv[1], "");
    conf_save();
    return 0;
}

static int c_help(int argc, char **argv);

static int c_set(int argc, char **argv)
{
    char val[100] = "";
    int i, r;
    if (argc < 2) { page_rows = 0; conf_print(); return 0; }
    if (!strcmp(argv[1], "save")) return conf_save() ? 0 : 1;
    if (!strcmp(argv[1], "reload")) { conf_load(); con_default_color(); con_set_width(g_conf.width); return 0; }
    if (!strcmp(argv[1], "defaults")) {
        conf_defaults();
        con_set_width(g_conf.width);
        con_default_color();
        con_clear();
        conf_save();
        return 0;
    }
    for (i = 2; i < argc; i++) {
        if (i > 2) strncat(val, " ", sizeof val - strlen(val) - 1);
        strncat(val, argv[i], sizeof val - strlen(val) - 1);
    }
    if (argc == 2) {
        char *eq = strchr(argv[1], '=');
        if (!eq) { err("set", "usage: set KEY VALUE", 0); return 1; }
        *eq = 0;
        snprintf(val, sizeof val, "%s", eq + 1);
    }
    r = conf_set(argv[1], val);
    if (r == 0) { err("set", "unknown setting", argv[1]); return 1; }
    if (r < 0) { err("set", "bad value", val); return 1; }
    con_set_width(g_conf.width);
    hal_backlight(g_conf.backlight);
    hal_kbdlight(g_conf.kbd_light);
    con_cursor(g_conf.cursor);
    hist.max = g_conf.history;
    if (!strcasecmp(argv[1], "fg") || !strcasecmp(argv[1], "bg")) con_default_color();
    /* audio and clock settings take effect now */
    if (!strcasecmp(argv[1], "sample_rate") || !strcasecmp(argv[1], "buffer_size") || !strcasecmp(argv[1], "core_split") ||
        !strcasecmp(argv[1], "bit_depth") || !strcasecmp(argv[1], "channels")) {
        if (audio_running()) { eng_stop(); audio_stop(); audio_start(); }
    }
    if (!strcasecmp(argv[1], "volume") || !strcasecmp(argv[1], "mute")) hal_audio_volume(g_conf.mute ? 0 : g_conf.volume);
    if (!strcasecmp(argv[1], "transpose")) g_master_transpose = g_conf.transpose;
    if (!strcasecmp(argv[1], "count_in")) g_count_in_bars = g_conf.count_in;
    if (!strcasecmp(argv[1], "metronome")) g_metronome = g_conf.metronome;
    if (!strcasecmp(argv[1], "cpu_mhz") && hal_set_cpu_mhz(g_conf.cpu_mhz)) hal_audio_retime();
    {
        const char *h = conf_help(argv[1]);
        if (h && *h) con_printf("%s = %s  (%s)\n", argv[1], val, h);
    }
    conf_save();
    return 0;
}

static int c_echo(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) con_printf("%s%s", argv[i], i + 1 < argc ? " " : "");
    con_puts("\n");
    return 0;
}

static int c_sleep(int argc, char **argv)
{
    uint32_t end = hal_millis() + (uint32_t)(argc > 1 ? atoi(argv[1]) : 1) * 1000u;
    while ((int32_t)(end - hal_millis()) > 0) {
        if (con_poll_break()) return 1;
        hal_sleep_ms(10);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

static int c_pwd(int argc, char **argv)
{
    con_printf("%s\n", vfs_cwd);
    return 0;
}

static int c_cd(int argc, char **argv)
{
    char p[VFS_PATH];
    int isdir = 0;
    if (!need_sd("cd")) return 1;
    if (!resolve("cd", argc > 1 ? argv[1] : (g_conf.home[0] ? g_conf.home : "/"), p)) return 1;
    if (!vfs_stat(p, &isdir, 0) || !isdir) { err("cd", "no such directory", p); return 1; }
    strcpy(vfs_cwd, p);
    return 0;
}

static int ent_cmp(const void *a, const void *b)
{
    const vdirent *x = (const vdirent *)a, *y = (const vdirent *)b;
    if (x->isdir != y->isdir) return y->isdir - x->isdir;   /* directories first */
    return strcasecmp(x->name, y->name);
}

/* read a whole directory, sorted; caller frees */
static vdirent *read_sorted(const char *dir, int *count)
{
    void *d = vfs_opendir(dir);
    vdirent *list = 0, *nl;
    int n = 0, cap = 0;
    if (!d) return 0;
    for (;;) {
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            nl = (vdirent *)realloc(list, (size_t)cap * sizeof *list);
            if (!nl) break;
            list = nl;
        }
        if (!vfs_readdir(d, &list[n])) break;
        n++;
    }
    vfs_closedir(d);
    if (list) qsort(list, (size_t)n, sizeof *list, ent_cmp);
    *count = n;
    return list ? list : (vdirent *)calloc(1, sizeof(vdirent));
}

static int ls_one(const char *dir, int lng)
{
    int cnt = 0, idx;
    vdirent *all = read_sorted(dir, &cnt), e;
    int n = 0, col = 0, cols = con_cols(), w;
    uint32_t bytes = 0;
    if (!all) return -1;
    page_rows = 0;
    w = cols >= 64 ? 16 : 13;
    for (idx = 0; idx < cnt; idx++) {
        e = all[idx];
        n++;
        if (lng) {
            char sz[16];
            if (!more_check()) break;
            fmt_size(e.size, sz);
            if (e.isdir) { con_set_fg(12); con_printf("  <DIR>  %s/\n", e.name); }
            else {
                const char *ext = strrchr(e.name, '.');
                con_printf(" %7s  ", sz);
                if (ext && (!strcasecmp(ext, ".c") || !strcasecmp(ext, ".h"))) con_set_fg(10);
                else if (ext && !strcasecmp(ext, ".cbc")) con_set_fg(14);
                con_printf("%s\n", e.name);
                bytes += e.size;
            }
            con_default_color();
        } else {
            int l = (int)strlen(e.name) + (e.isdir ? 1 : 0);
            int slots = (l + 2 + w - 1) / w;
            const char *ext = strrchr(e.name, '.');
            if (col + slots * w > cols && col) { con_puts("\n"); col = 0; if (!more_check()) break; }
            if (e.isdir) con_set_fg(12);
            else if (ext && (!strcasecmp(ext, ".c") || !strcasecmp(ext, ".h"))) con_set_fg(10);
            else if (ext && !strcasecmp(ext, ".cbc")) con_set_fg(14);
            con_printf("%s%s", e.name, e.isdir ? "/" : "");
            con_default_color();
            col += l;
            while (col % w) { con_putc(' '); col++; }
            if (col >= cols) { col = 0; }
        }
    }
    free(all);
    if (!lng && col) con_puts("\n");
    if (lng) con_printf("%d entries, %u bytes\n", n, (unsigned)bytes);
    return n;
}

static int c_ls(int argc, char **argv)
{
    char p[VFS_PATH];
    int lng = !strcmp(argv[0], "dir"), i, any = 0;
    if (!need_sd("ls")) return 1;
    for (i = 1; i < argc; i++) if (!strcmp(argv[i], "-l")) lng = 1;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        any = 1;
        if (!resolve("ls", argv[i], p)) return 1;
        {
            int isdir = 0;
            uint32_t sz = 0;
            if (!vfs_stat(p, &isdir, &sz)) { err("ls", "not found", p); continue; }
            if (!isdir) { con_printf("%s  %u bytes\n", p, (unsigned)sz); continue; }
        }
        if (ls_one(p, lng) < 0) err("ls", vfs_error(), p);
    }
    if (!any && ls_one(vfs_cwd, lng) < 0) err("ls", vfs_error(), vfs_cwd);
    return 0;
}

static int c_mkdir(int argc, char **argv)
{
    char p[VFS_PATH];
    int i, rc = 0, parents = 0;
    if (!need_sd("mkdir")) return 1;
    if (argc < 2) { con_puts("usage: mkdir [-p] DIR...\n"); return 1; }
    for (i = 1; i < argc; i++) if (!strcmp(argv[i], "-p")) parents = 1;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p")) continue;
        if (!resolve("mkdir", argv[i], p)) return 1;
        if (parents) {
            char part[VFS_PATH];
            char *s;
            strcpy(part, p);
            for (s = part + 1; *s; s++) {
                if (*s == '/') { *s = 0; if (!vfs_stat(part, 0, 0)) vfs_mkdir(part); *s = '/'; }
            }
            if (!vfs_stat(part, 0, 0) && !vfs_mkdir(part)) { err("mkdir", vfs_error(), p); rc = 1; }
        } else if (!vfs_mkdir(p)) { err("mkdir", vfs_error(), p); rc = 1; }
    }
    return rc;
}

static int rm_tree(const char *p)
{
    int isdir = 0;
    if (!vfs_stat(p, &isdir, 0)) return 0;
    if (isdir) {
        for (;;) {
            /* re-open each time: removing entries while listing is unsafe */
            void *d = vfs_opendir(p);
            vdirent e;
            char sub[VFS_PATH];
            int got;
            if (!d) return 0;
            got = vfs_readdir(d, &e);
            vfs_closedir(d);
            if (!got) break;
            snprintf(sub, sizeof sub, "%s/%s", p, e.name);
            if (!rm_tree(sub)) return 0;
        }
    }
    return vfs_remove(p);
}

static int c_rm(int argc, char **argv)
{
    char p[VFS_PATH];
    int i, rec = 0, rc = 0;
    if (!need_sd("rm")) return 1;
    for (i = 1; i < argc; i++) if (!strcmp(argv[i], "-r") || !strcmp(argv[i], "-rf")) rec = 1;
    if (argc < 2) { con_puts("usage: rm [-r] PATH...\n"); return 1; }
    for (i = 1; i < argc; i++) {
        int isdir = 0;
        if (argv[i][0] == '-') continue;
        if (!resolve("rm", argv[i], p)) return 1;
        if (!strcmp(p, "/")) { err("rm", "refusing to remove /", 0); return 1; }
        if (!vfs_stat(p, &isdir, 0)) { err("rm", "not found", p); rc = 1; continue; }
        if (isdir && !rec) { err("rm", "is a directory (use rm -r or rmdir)", p); rc = 1; continue; }
        if (!(rec ? rm_tree(p) : vfs_remove(p))) { err("rm", vfs_error(), p); rc = 1; }
    }
    return rc;
}

static int c_rmdir(int argc, char **argv)
{
    char p[VFS_PATH];
    int isdir = 0;
    if (!need_sd("rmdir")) return 1;
    if (argc < 2) { con_puts("usage: rmdir DIR\n"); return 1; }
    if (!resolve("rmdir", argv[1], p)) return 1;
    if (!vfs_stat(p, &isdir, 0) || !isdir) { err("rmdir", "no such directory", p); return 1; }
    if (!vfs_remove(p)) { err("rmdir", "directory not empty?", p); return 1; }
    return 0;
}

static int copy_file(const char *from, const char *to)
{
    vfile *a, *b;
    char *buf;
    int n, ok = 1;
    a = vfs_open(from, "r");
    if (!a) { err("cp", vfs_error(), from); return 0; }
    b = vfs_open(to, "w");
    if (!b) { vfs_close(a); err("cp", vfs_error(), to); return 0; }
    buf = (char *)malloc(4096);
    if (!buf) { vfs_close(a); vfs_close(b); return 0; }
    while ((n = vfs_read(a, buf, 4096)) > 0)
        if (vfs_write(b, buf, n) != n) { ok = 0; err("cp", "write failed (card full?)", to); break; }
    free(buf);
    vfs_close(a);
    if (vfs_close(b) != 0) ok = 0;
    return ok;
}

/* "cp a dir" puts a inside dir */
static int target_path(const char *src, const char *dst, char *out)
{
    int isdir = 0;
    if (vfs_stat(dst, &isdir, 0) && isdir) {
        if (strlen(dst) + strlen(vfs_basename(src)) + 2 > VFS_PATH) return 0;
        sprintf(out, "%s%s%s", dst, strcmp(dst, "/") ? "/" : "", vfs_basename(src));
    } else strcpy(out, dst);
    return 1;
}

static int c_cp(int argc, char **argv)
{
    char a[VFS_PATH], b[VFS_PATH], t[VFS_PATH];
    int isdir = 0;
    if (!need_sd("cp")) return 1;
    if (argc < 3) { con_puts("usage: cp FROM TO\n"); return 1; }
    if (!resolve("cp", argv[1], a) || !resolve("cp", argv[2], b) || !target_path(a, b, t)) return 1;
    if (!vfs_stat(a, &isdir, 0)) { err("cp", "not found", a); return 1; }
    if (isdir) { err("cp", "cannot copy a directory", a); return 1; }
    if (!strcmp(a, t)) { err("cp", "source and destination are the same", 0); return 1; }
    return copy_file(a, t) ? 0 : 1;
}

static int c_mv(int argc, char **argv)
{
    char a[VFS_PATH], b[VFS_PATH], t[VFS_PATH];
    if (!need_sd("mv")) return 1;
    if (argc < 3) { con_puts("usage: mv FROM TO\n"); return 1; }
    if (!resolve("mv", argv[1], a) || !resolve("mv", argv[2], b) || !target_path(a, b, t)) return 1;
    if (!vfs_stat(a, 0, 0)) { err("mv", "not found", a); return 1; }
    if (!vfs_rename(a, t)) { err("mv", vfs_error(), t); return 1; }
    return 0;
}

static int c_cat(int argc, char **argv)
{
    char p[VFS_PATH];
    int i, rc = 0, pager = !strcmp(argv[0], "more");
    for (i = 1; i < argc; i++) {
        vfile *f;
        char buf[256];
        int n, col = 0;
        if (!resolve("cat", argv[i], p)) return 1;
        f = vfs_open(p, "r");
        if (!f) { err(argv[0], vfs_error(), p); rc = 1; continue; }
        page_rows = 0;
        col = 0;
        while ((n = vfs_read(f, buf, sizeof buf)) > 0) {
            int k, stop = 0;
            for (k = 0; k < n; k++) {
                char c = buf[k];
                if (c == '\r') continue;
                con_putc(c);
                col = (c == '\n') ? 0 : col + 1;
                if (c == '\n' || col >= con_cols()) {
                    if (col >= con_cols()) col = 0;
                    if (pager && !more_check()) { stop = 1; break; }
                }
            }
            if (stop || con_poll_break()) break;
        }
        vfs_close(f);
        if (col != 0) con_putc('\n');   /* the file did not end with a newline */
    }
    if (argc < 2) { con_printf("usage: %s FILE...\n", argv[0]); return 1; }
    return rc;
}

static int c_touch(int argc, char **argv)
{
    char p[VFS_PATH];
    int i;
    if (!need_sd("touch")) return 1;
    for (i = 1; i < argc; i++) {
        vfile *f;
        if (!resolve("touch", argv[i], p)) return 1;
        if (vfs_stat(p, 0, 0)) continue;
        f = vfs_open(p, "w");
        if (!f) { err("touch", vfs_error(), p); return 1; }
        vfs_close(f);
    }
    return 0;
}

static void hexdump(const uint8_t *d, int n, uint32_t base)
{
    int i, j, per = con_cols() >= 64 ? 16 : 8;
    page_rows = 0;
    for (i = 0; i < n; i += per) {
        if (!more_check()) return;
        con_printf("%05x ", (unsigned)(base + (uint32_t)i));
        for (j = 0; j < per; j++) {
            if (i + j < n) con_printf("%02x ", d[i + j]);
            else con_puts("   ");
        }
        for (j = 0; j < per && i + j < n; j++) con_putc(d[i + j] >= 32 && d[i + j] < 127 ? d[i + j] : '.');
        con_puts("\n");
    }
}

static int c_hex(int argc, char **argv)
{
    char *data;
    int n;
    if (argc < 2) { con_puts("usage: hex FILE\n"); return 1; }
    data = vfs_load(argv[1], &n, 0);
    if (!data) { err("hex", "cannot read", argv[1]); return 1; }
    hexdump((uint8_t *)data, n, 0);
    free(data);
    return 0;
}

static int c_edit(int argc, char **argv)
{
    if (!need_sd("edit")) return 1;
    return editor_open(argc - 1, argv + 1);
}

/* ------------------------------------------------------------------ */
/* CPU clock: cpu_mhz_run while compiling and running, cpu_mhz_idle    */
/* at the prompt and in the editor (0 = cpu_mhz, then the default)     */
/* ------------------------------------------------------------------ */

static int clock_now = -1;

static void clock_set(int mhz)
{
    if (mhz == clock_now) return;
    if (hal_safe_mode()) return;
    if (hal_set_cpu_mhz(mhz)) clock_now = mhz;
}

void clock_run(void)
{
    clock_set(g_conf.cpu_mhz_play ? g_conf.cpu_mhz_play : g_conf.cpu_mhz);
}

void clock_idle(void)
{
    clock_set(g_conf.cpu_mhz);
}

static void inst_progress(const char *p) { con_printf("  %s\n", p); con_flush(); }

static int c_install(int argc, char **argv)
{
    int i, n = 0, force = argc > 1 && !strcmp(argv[1], "-f");
    if (!need_sd("install")) return 1;
    vfs_mkdir("/CT");
    vfs_mkdir(g_conf.song_dir); vfs_mkdir(g_conf.wip_dir); vfs_mkdir(g_conf.kit_dir);
    vfs_mkdir(g_conf.sample_dir); vfs_mkdir(g_conf.loop_dir);
    for (i = 0; i < embedded_count; i++) {
        const EmbeddedFile *f = &embedded_files[i];
        char dir[VFS_PATH];
        char *s;
        if (!force && vfs_stat(f->path, 0, 0)) continue;
        strcpy(dir, f->path);
        for (s = dir + 1; *s; s++) if (*s == '/') { *s = 0; if (!vfs_stat(dir, 0, 0)) vfs_mkdir(dir); *s = '/'; }
        if (vfs_save(f->path, f->data, (int)f->len)) { con_printf("  %s\n", f->path); n++; }
        else err("install", vfs_error(), f->path);
    }
    if (force || !vfs_stat("/CT/samples/kits/acoustic/kck.wav", 0, 0) || !vfs_stat("/CT/loops/break120.wav", 0, 0)) {
        int was = audio_running();
        con_puts("rendering drum samples (acoustic + 808 kits, a loop)...\n");
        con_flush();
        eng_stop();
        audio_stop();
        n += kit_install_samples(inst_progress);
        eng_set_rate(g_conf.sample_rate);
        if (was) audio_start();
    }
    if (!vfs_stat(CONF_PATH, 0, 0)) conf_save();
    con_printf("%d file(s) written%s\n", n, n ? "" : " (all present; install -f overwrites)");
    return 0;
}

static const Cmd cmds[] = {
    {"help", c_help, "help [CMD]", "list commands, or describe one"},
    {"tracker", c_tracker, "tracker [FILE.song]", "open the tracker (F10 there comes back here)"},
    {"t", c_tracker, "t", "same as tracker"},
    {"play", c_play, "play FILE.song | FILE.wav", "play a song or a WAV (44.1 kHz ok); play alone stops"},
    {"stop", c_stop, "stop", "stop playback"},
    {"render", c_render, "render [FILE.song] [OUT.wav]", "render the song to a WAV in the songs folder"},
    {"songs", c_songs, "songs", "list songs in the WIP and songs folders"},
    {"kit", c_kit, "kit [NAME | list | load FILE | save NAME]", "choose, load or save a drum kit"},
    {"samples", c_samples, "samples [FILE.wav]", "list samples in RAM, or load a WAV"},
    {"bpm", c_bpm, "bpm [N]", "show or set the tempo"},
    {"rate", c_rate, "rate [8000|16000|22050|32000]", "live synth sample rate"},
    {"audio", c_audio, "audio [restart]", "audio engine status"},
    {"install", c_install, "install [-f]", "write demo songs, kits, drum samples and a loop to /CT"},
    {"battery", c_battery, "battery", "battery level and charging status"},
    {"shutdown", c_shutdown, "shutdown [N]", "power off (after N seconds)"},
    {"reset", c_reset, "reset [N]", "restart the device (after N seconds)"},
    {"restart", c_reset, "restart [N]", "same as reset"},
    {"width", c_width, "width [40|64]", "switch between 40 and 64 column modes"},
    {"cls", c_cls, "cls", "clear the screen"},
    {"clear", c_cls, "clear", "clear the screen"},
    {"color", c_color, "color FG [BG] | color list | color theme NAME", "CLI colours (saved)"},
    {"theme", c_color, "theme NAME", "CLI colour theme: dos classic turbo green amber paper matrix night"},
    {"font", c_font, "font [8x10|5x10]", "switch font (8x10 = 40 cols, 5x10 = 64 cols)"},
    {"cursor", c_cursor, "cursor [on|off|block|underline|bar]", "show/hide the cursor, or its shape"},
    {"beep", c_beep, "beep [HZ] [MS]", "play a tone"},
    {"mute", c_mute, "mute [on|off]", "mute / unmute all sound"},
    {"df", c_df, "df", "free and used space on the SD card"},
    {"tree", c_tree, "tree [DIR]", "directory tree with sizes and SD usage"},
    {"sd", c_sd, "sd", "SD card information"},
    {"mount", c_mount, "mount", "mount the SD card"},
    {"unmount", c_unmount, "unmount", "unmount the SD card (safe removal)"},
    {"umount", c_unmount, "umount", "same as unmount"},
    {"sync", c_sync, "sync", "flush file system buffers"},
    {"mem", c_mem, "mem", "free SRAM and the largest block"},
    {"free", c_mem, "free", "same as mem"},
    {"uptime", c_uptime, "uptime", "time since boot"},
    {"version", c_version, "version", "version and engine"},
    {"ver", c_version, "ver", "same as version"},
    {"temp", c_temp, "temp", "chip temperature"},
    {"clock", c_clock, "clock [MHZ] | clock play MHZ | clock idle on|off", "CPU speed (base 100 MHz)"},
    {"cpu", c_clock, "cpu [MHZ]", "same as clock"},
    {"backlight", c_backlight, "backlight [0-255] [KBD]", "screen and keyboard backlight"},
    {"exit", c_exit, "exit", "restart (back to the PicoCalc launcher, if any)"},
    {"bye", c_bye, "bye", "say goodbye and power off"},
    {"bootsel", c_bootsel, "bootsel", "reboot into the USB bootloader to flash new firmware"},
    {"history", c_history, "history [-c]", "command history (!N or !! repeats)"},
    {"gpio", c_gpio, "gpio PIN [in|out|up|down|0|1]", "read or set a free GPIO pin"},
    {"alias", c_alias, "alias [NAME=CMD]", "list or define aliases (saved)"},
    {"unalias", c_unalias, "unalias NAME", "remove an alias"},
    {"set", c_set, "set [KEY VALUE] | set save|reload|defaults", "every setting in /CT/calctracker.conf"},
    {"config", c_set, "config [KEY VALUE]", "same as set"},
    {"echo", c_echo, "echo TEXT", "print text"},
    {"sleep", c_sleep, "sleep [S]", "wait S seconds"},
    {"ls", c_ls, "ls [-l] [PATH]", "list a directory"},
    {"dir", c_ls, "dir [PATH]", "long directory listing"},
    {"cd", c_cd, "cd [DIR]", "change directory"},
    {"pwd", c_pwd, "pwd", "print the current directory"},
    {"mkdir", c_mkdir, "mkdir [-p] DIR", "make a directory"},
    {"md", c_mkdir, "md DIR", "same as mkdir"},
    {"rmdir", c_rmdir, "rmdir DIR", "remove an empty directory"},
    {"rd", c_rmdir, "rd DIR", "same as rmdir"},
    {"rm", c_rm, "rm [-r] PATH", "remove files (and directories with -r)"},
    {"del", c_rm, "del FILE", "same as rm"},
    {"cp", c_cp, "cp FROM TO", "copy a file"},
    {"copy", c_cp, "copy FROM TO", "same as cp"},
    {"mv", c_mv, "mv FROM TO", "move or rename"},
    {"ren", c_mv, "ren FROM TO", "same as mv"},
    {"cat", c_cat, "cat FILE", "print a file"},
    {"type", c_cat, "type FILE", "same as cat"},
    {"more", c_cat, "more FILE", "print a file a screen at a time"},
    {"touch", c_touch, "touch FILE", "create an empty file"},
    {"hex", c_hex, "hex FILE", "hex dump of a file"},
    {"edit", c_edit, "edit [FILE...]", "the text editor (F5 in a .song loads it into the tracker)"},
    {"ed", c_edit, "ed [FILE...]", "same as edit"},
    {0, 0, 0, 0}
};

static int c_help(int argc, char **argv)
{
    int i, col = 0, w = con_cols() >= 64 ? 16 : 10;
    if (argc > 1) {
        for (i = 0; cmds[i].name; i++) {
            if (!strcmp(cmds[i].name, argv[1])) {
                con_set_fg(14);
                con_printf("%s\n", cmds[i].usage);
                con_default_color();
                con_printf("  %s\n", cmds[i].help);
                return 0;
            }
        }
        err("help", "no such command", argv[1]);
        return 1;
    }
    con_set_fg(14);
    con_puts("Calc-Tracker commands (help CMD for details):\n");
    con_default_color();
    for (i = 0; cmds[i].name; i++) {
        con_printf("%-*s", w, cmds[i].name);
        col += w;
        if (col + w > con_cols()) { con_puts("\n"); col = 0; }
    }
    if (col) con_puts("\n");
    con_set_fg(8);
    con_puts("Keys: Up/Down history, Tab completes, Ctrl+C cancels/breaks\n");
    con_default_color();
    return 0;
}

/* ------------------------------------------------------------------ */
/* parsing and dispatch                                                */
/* ------------------------------------------------------------------ */

static int split(char *s, char **argv)
{
    int n = 0;
    while (*s && n < MAXARGS) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        if (*s == '"') {
            argv[n++] = ++s;
            while (*s && *s != '"') s++;
        } else {
            argv[n++] = s;
            while (*s && *s != ' ' && *s != '\t') s++;
        }
        if (*s) *s++ = 0;
    }
    argv[n] = 0;
    return n;
}

static int dispatch(char *line, int depth)
{
    char *argv[MAXARGS + 1];
    char buf[256];
    int argc, i;
    const char *a;
    while (*line == ' ' || *line == '\t') line++;
    if (!*line || *line == '#' || *line == ';') return 0;
    snprintf(buf, sizeof buf, "%s", line);
    argc = split(buf, argv);
    if (!argc) return 0;
    /* aliases, at most a few levels deep */
    if (depth < 4 && (a = alias_find(argv[0])) != 0) {
        char exp[320];
        const char *rest = line + strlen(argv[0]);
        snprintf(exp, sizeof exp, "%s%s", a, rest);
        return dispatch(exp, depth + 1);
    }
    for (i = 0; cmds[i].name; i++)
        if (!strcasecmp(cmds[i].name, argv[0])) return cmds[i].fn(argc, argv);
    color_msg(9, "unknown command: %s (try 'help')\n", argv[0]);
    return 1;
}

int shell_exec(const char *line)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line);
    last_rc = dispatch(buf, 0);
    return last_rc;
}

/* ------------------------------------------------------------------ */
/* tab completion                                                      */
/* ------------------------------------------------------------------ */

static int complete(const char *line, int pos, char *out, int cap)
{
    int ws = pos, first, i, nmatch = 0, common = -1;
    char word[VFS_PATH], match[VFS_PATH] = "", dir[VFS_PATH], pre[VFS_PATH];
    const char *base = "";
    while (ws > 0 && line[ws - 1] != ' ') ws--;
    first = 1;
    for (i = 0; i < ws; i++) if (line[i] != ' ') first = 0;
    if (pos - ws >= (int)sizeof word) return -1;
    memcpy(word, line + ws, (size_t)(pos - ws));
    word[pos - ws] = 0;
    if (first && !strchr(word, '/')) {
        for (i = 0; cmds[i].name; i++) {
            if (strncmp(cmds[i].name, word, strlen(word))) continue;
            if (!nmatch) { strcpy(match, cmds[i].name); common = (int)strlen(match); }
            else { int k = 0; while (k < common && match[k] == cmds[i].name[k]) k++; common = k; }
            nmatch++;
        }
        if (nmatch == 1) strcat(match, " ");
        else if (nmatch > 1) match[common] = 0;
    } else if (vfs_mounted()) {
        void *d;
        vdirent e;
        const char *sl = strrchr(word, '/');
        if (sl) {
            int dl = (int)(sl - word) + 1;
            memcpy(pre, word, (size_t)dl);
            pre[dl] = 0;
            base = sl + 1;
        } else { pre[0] = 0; base = word; }
        if (!vfs_resolve(pre[0] ? pre : ".", dir)) return -1;
        d = vfs_opendir(dir);
        if (!d) return -1;
        while (vfs_readdir(d, &e)) {
            char cand[VFS_PATH];
            if (strncasecmp(e.name, base, strlen(base))) continue;
            snprintf(cand, sizeof cand, "%s%s%s", pre, e.name, e.isdir ? "/" : "");
            if (!nmatch) { strcpy(match, cand); common = (int)strlen(match); }
            else { int k = 0; while (k < common && tolower((unsigned char)match[k]) == tolower((unsigned char)cand[k])) k++; common = k; }
            nmatch++;
        }
        vfs_closedir(d);
        if (nmatch == 1 && match[strlen(match) - 1] != '/') strcat(match, " ");
        else if (nmatch > 1) match[common] = 0;
    }
    if (!nmatch) { con_bell(); return -1; }
    if (nmatch > 1 && (int)strlen(match) <= (int)strlen(word)) {
        /* nothing more in common: list the candidates */
        con_puts("\n");
        if (first && !strchr(word, '/')) {
            for (i = 0; cmds[i].name; i++) if (!strncmp(cmds[i].name, word, strlen(word))) con_printf("%s  ", cmds[i].name);
        } else {
            void *d = vfs_opendir(dir);
            vdirent e;
            if (d) {
                while (vfs_readdir(d, &e)) if (!strncasecmp(e.name, base, strlen(base))) con_printf("%s%s  ", e.name, e.isdir ? "/" : "");
                vfs_closedir(d);
            }
        }
        con_puts("\n");
        snprintf(out, (size_t)cap, "%s", line);
        return -2;
    }
    if ((int)(ws + strlen(match) + strlen(line + pos)) >= cap) return -1;
    memcpy(out, line, (size_t)ws);
    strcpy(out + ws, match);
    i = (int)strlen(out);
    strcat(out, line + pos);
    return i;
}

/* ------------------------------------------------------------------ */
/* main loop                                                           */
/* ------------------------------------------------------------------ */

static void make_prompt(char *out, int cap)
{
    const char *p = g_conf.prompt;
    int n = 0;
    while (*p && n < cap - 1) {
        if (p[0] == '$' && p[1] == 'p') { n += snprintf(out + n, (size_t)(cap - n), "%s", vfs_cwd); p += 2; }
        else if (p[0] == '$' && p[1] == 'g') { out[n++] = '>'; p += 2; }
        else out[n++] = *p++;
        if (n >= cap) n = cap - 1;
    }
    out[n] = 0;
}

/* history survives a restart: /CT/history.txt, at most 16 KB */
#define HIST_MAX_BYTES (16 * 1024)

static void history_save(void)
{
    char *buf;
    int i, first = 0, total = 0;
    if (!g_conf.history_save || !vfs_mounted()) return;
    for (i = 0; i < hist.count; i++) total += (int)strlen(hist.lines[i]) + 1;
    while (total > HIST_MAX_BYTES && first < hist.count) total -= (int)strlen(hist.lines[first++]) + 1;
    buf = (char *)malloc((size_t)total + 1);
    if (!buf) return;
    total = 0;
    for (i = first; i < hist.count; i++) {
        size_t l = strlen(hist.lines[i]);
        memcpy(buf + total, hist.lines[i], l);
        total += (int)l;
        buf[total++] = '\n';
    }
    if (!vfs_stat("/CT", 0, 0)) vfs_mkdir("/CT");
    vfs_save(HIST_FILE, buf, total);
    free(buf);
}

static void history_load(void)
{
    int len;
    char *txt, *line, *nl;
    if (!g_conf.history_save || !vfs_mounted()) return;
    txt = vfs_load(HIST_FILE, &len, 0);
    if (!txt) return;
    if (len > HIST_MAX_BYTES) {
        /* keep the newest 16 KB, starting at a line boundary */
        line = txt + len - HIST_MAX_BYTES;
        while (*line && *line != '\n') line++;
    } else line = txt;
    for (; line && *line; line = nl) {
        nl = strchr(line, '\n');
        if (nl) *nl++ = 0;
        if (*line && *line != '\r') le_history_add(&hist, line);
    }
    free(txt);
}

void shell_init(void)
{
    hist.max = g_conf.history;
    le_complete = complete;
    history_load();
}

extern int hal_eof(void) __attribute__((weak));

void shell_main(void)
{
    char line[200], prompt[96];
    for (;;) {
        int n;
        make_prompt(prompt, sizeof prompt);
        con_set_fg(14);
        con_puts(prompt);
        con_default_color();
        n = le_readline(line, sizeof line, "", &hist);
        if (n < 0) {
            if (hal_eof && hal_eof()) return;
            continue;
        }
        if (line[0] == '!') {
            int idx = -1;
            if (line[1] == '!') idx = hist.count - 1;
            else if (isdigit((unsigned char)line[1])) idx = atoi(line + 1) - 1;
            if (idx < 0 || idx >= hist.count) { color_msg(9, "%s: no such history entry\n", line); continue; }
            snprintf(line, sizeof line, "%s", hist.lines[idx]);
            con_printf("%s\n", line);
        }
        le_history_add(&hist, line);
        history_save();
        shell_exec(line);
        con_flush();
    }
}
