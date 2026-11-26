/* main.c - Calc-Tracker boot sequence.
 *
 * hardware, SD card, /CT/calctracker.conf (written with defaults on first
 * boot), console, base CPU clock, audio engine, the last song (or the
 * built-in demo), then the tracker or the CLI.
 */
#include "hal.h"
#include "console.h"
#include "config.h"
#include "vfs.h"
#include "shell.h"
#include "ct.h"
#include "ui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static void banner(void)
{
    con_set_color(15, 1);
    con_printf("%-*s", con_cols(), "  Calc-Tracker " CT_VERSION " for the PicoCalc");
    con_putc('\n');
    con_default_color();
    con_printf("%s at %d MHz, %u KB free", hal_chip(), hal_cpu_khz() / 1000, (unsigned)(hal_ram_free() / 1024));
    if (vfs_mounted()) {
        uint32_t t, f;
        if (vfs_space(&t, &f)) con_printf(", SD %u MB free", (unsigned)(f / 1024));
    } else con_printf(", no SD card");
    con_printf("\naudio %d Hz %d-bit %s, pool %d KB\n", g_conf.sample_rate, g_conf.bit_depth,
               g_conf.channels == 1 ? "mono" : "stereo", smp_pool_size() / 1024);
    con_set_fg(8);
    con_puts("'tracker' (or 't') opens the tracker, 'help' lists commands.\n\n");
    con_default_color();
}

static void splash(void)
{
    /* a box in CP437 line characters, centred on the 40-column screen */
    static const char *art[] = {
        "\xC9\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xBB",
        "\xBA                                 \xBA",
        "\xBA     C A L C - T R A C K E R     \xBA",
        "\xBA                                 \xBA",
        "\xBA \xDB \xB0 \xB0 \xB0 \xDB \xB0 \xDB \xB0 \xDB \xB0 \xB0 \xB0 \xDB \xB0 \xB0 \xDB \xBA",
        "\xBA                                 \xBA",
        "\xC8\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xCD\xBC",
    };
    int i;
    con_set_width(40);
    con_clear();
    for (i = 0; i < 7; i++) {
        con_gotoxy(3, 9 + i);
        con_set_fg(i == 2 ? 11 : i == 4 ? 13 : 9);
        con_puts(art[i]);
    }
    con_set_fg(14);
    con_gotoxy(15, 17); con_puts(CT_VERSION);
    con_set_fg(7);
    con_gotoxy(4, 19); con_puts("tracker & beat maker for PicoCalc");
    con_set_fg(8);
    con_gotoxy(7, 21); con_puts("Esc at power-on: safe mode");
    con_default_color();
    con_flush();
    hal_sleep_ms(g_conf.splash_ms);
    con_set_width(g_conf.width);
    con_clear();
}

int calcide_main(void)
{
    int fresh = 0;
    conf_defaults();
    hal_init();
    if (vfs_mount()) {
        if (!conf_load()) fresh = 1;
    }
    hal_reconfigure();
    hal_backlight(g_conf.backlight);
    hal_kbdlight(g_conf.kbd_light);
    con_init();
    shell_init();
    if (!hal_safe_mode()) clock_idle();             /* the base clock (default 100 MHz) */
    if (!hal_safe_mode() && g_conf.splash && (!hal_batch() || getenv("CT_SPLASH"))) splash();
    if (fresh && vfs_mounted()) {
        vfs_mkdir("/CT");
        conf_save();
    }
    if (vfs_mounted() && g_conf.home[0]) {
        int isdir = 0;
        if (vfs_stat(g_conf.home, &isdir, 0) && isdir) snprintf(vfs_cwd, sizeof vfs_cwd, "%s", g_conf.home);
    }
    smp_init(g_conf.pool_kb);
    eng_init(g_conf.sample_rate);
    g_master_transpose = g_conf.transpose;
    g_count_in_bars = g_conf.count_in;
    song_init(&g_song);
    {
        char err[96];
        int loaded = 0;
        if (vfs_mounted() && g_conf.last_song[0] && vfs_stat(g_conf.last_song, 0, 0))
            loaded = songfile_load(&g_song, g_conf.last_song, err, sizeof err);
        if (!loaded) song_demo(&g_song);
    }
    banner();
    if (fresh && vfs_mounted()) {
        con_set_fg(11);
        con_puts("First boot: wrote " CONF_PATH "\nRun 'install' for the demo songs, kits, drum samples and a loop.\n\n");
        con_default_color();
    }
    if (!vfs_mounted()) {
        con_set_fg(12);
        con_puts("No SD card: songs can't be saved. Insert one and type 'mount'.\n\n");
        con_default_color();
    }
    if (hal_safe_mode() && !hal_batch()) con_puts("Safe mode (Esc at boot): clock and autoexec skipped\n");
    else if (g_conf.autoexec[0]) shell_exec(g_conf.autoexec);
    if (!hal_safe_mode() && g_conf.boot_tracker && !hal_batch()) tracker_run();
    con_flush();
    shell_main();
    con_flush();
    return 0;
}
