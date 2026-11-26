/* ctrender.c - host tool: render a .song (or one pattern) to a WAV, and
 * other offline checks used by the tests.
 *
 *   ctrender SONG OUT.wav [RATE] [BITS] [PATTERN]   render (PATTERN: one pattern)
 *   ctrender --roundtrip SONG                        parse, write, parse, compare
 *   ctrender --demo OUT.wav                          the built-in demo song
 *   ctrender --install                               kit samples + loop into the SD root
 *   ctrender --pad KIT N RATE OUT.wav                one pad of a built-in kit, offline (with room)
 *
 * Paths are host paths; the "SD card" root is $CALCIDE_ROOT (default ./sdroot).
 */
#include "ct.h"
#include "config.h"
#include "vfs.h"
#include "hal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *t;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    t = (char *)malloc((size_t)n + 1);
    if (fread(t, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(t); return 0; }
    t[n] = 0;
    fclose(f);
    return t;
}

static void progress(int pct) { (void)pct; }
static void iprog(const char *p) { printf("  %s\n", p); }

int main(int argc, char **argv)
{
    char err[128];
    conf_defaults();
    vfs_mount();
    smp_init(1024);
    eng_init(16000);
    song_init(&g_song);
    if (argc >= 2 && !strcmp(argv[1], "--install")) {
        int n = kit_install_samples(iprog);
        printf("%d files\n", n);
        return n > 0 ? 0 : 1;
    }
    if (argc >= 6 && !strcmp(argv[1], "--pad")) {
        Kit k;
        int rate = atoi(argv[4]), n, pad = atoi(argv[3]) - 1, i;
        int16_t *pcm;
        void *f;
        int32_t buf[2];
        if (!kit_builtin(&k, argv[2]) || pad < 0 || pad >= CT_PADS) { fprintf(stderr, "no such kit/pad\n"); return 1; }
        pcm = (int16_t *)malloc(sizeof(int16_t) * (size_t)rate * 3);
        n = drum_render(&k.pad[pad], rate, pcm, rate * 3);
        f = wav_create(argv[5], rate, 1, 16);
        if (!f) return 1;
        for (i = 0; i < n; i++) { buf[0] = buf[1] = (int32_t)pcm[i] << 8; wav_write(f, buf, 1, 1, 16); }
        wav_finish(f);
        printf("%s\n", k.pad[pad].name);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--roundtrip")) {
        char *t = slurp(argv[2]), *a, *b;
        int la, lb;
        if (!t) { fprintf(stderr, "can't read %s\n", argv[2]); return 1; }
        if (!songfile_parse(&g_song, t, err, sizeof err)) { fprintf(stderr, "%s: %s\n", argv[2], err); return 1; }
        a = songfile_write(&g_song, &la);
        if (!songfile_parse(&g_song, a, err, sizeof err)) { fprintf(stderr, "re-parse: %s\n", err); puts(a); return 1; }
        b = songfile_write(&g_song, &lb);
        if (la != lb || memcmp(a, b, (size_t)la)) { fprintf(stderr, "round trip differs\n"); fputs(a, stdout); fputs("----\n", stdout); fputs(b, stdout); return 1; }
        if (argc > 3 && !strcmp(argv[3], "-p")) fputs(a, stdout);
        printf("ok: %d patterns, %u steps, %d bytes\n", song_pat_count(&g_song), (unsigned)song_steps(&g_song), la);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--demo")) {
        song_demo(&g_song);
        return render_song_wav(argv[2], 44100, 16, PLAY_SONG, 0, progress) ? 0 : 1;
    }
    if (argc < 3) {
        fprintf(stderr, "usage: ctrender SONG OUT.wav [RATE] [BITS] [PATTERN]\n");
        return 2;
    }
    {
        char *t = slurp(argv[1]);
        int rate = argc > 3 ? atoi(argv[3]) : 44100, bits = argc > 4 ? atoi(argv[4]) : 16;
        int pat = argc > 5 ? atoi(argv[5]) : -1, ok;
        if (!t) { fprintf(stderr, "can't read %s\n", argv[1]); return 1; }
        if (!songfile_parse(&g_song, t, err, sizeof err)) { fprintf(stderr, "%s: %s\n", argv[1], err); return 1; }
        /* the WAV path is a host path: render through the VFS at its root */
        ok = render_song_wav(argv[2], rate, bits, pat >= 0 ? PLAY_PATTERN : PLAY_SONG, pat >= 0 ? pat : 0, progress);
        if (!ok) { fprintf(stderr, "render failed: %s\n", vfs_error()); return 1; }
        printf("rendered %s: %u steps\n", argv[2], (unsigned)song_steps(&g_song));
        return 0;
    }
}
