/* render.c - offline rendering: songs and patterns to WAV files.
 *
 * Rendering stops the live output, runs the engine as fast as it can at
 * the export rate (up to 44.1 kHz or 48 kHz - this is where 44.1 kHz songs
 * come from), writes the file, then restarts the live output at its own
 * rate. "Rendered" songs in /CT/songs are played back with 'play'.
 */
#include "ct.h"
#include "hal.h"
#include "vfs.h"
#include "config.h"
#include <string.h>
#include <stdio.h>

uint32_t song_steps(const Song *s)
{
    uint32_t total = 0;
    int o, k;
    for (o = 0; o < CT_ORDER_LEN && s->order[o] >= 0; o++) {
        int ch = s->order[o];
        if (ch >= CT_MAX_CHAIN) continue;
        for (k = 0; k < CT_CHAIN_LEN; k++) {
            const ChainEntry *e = &s->chain[ch].e[k];
            if (!e->used) { if (k == 0) continue; break; }
            if (e->pat < CT_MAX_PAT && s->pat[e->pat])
                total += (uint32_t)s->pat[e->pat]->len * (e->repeat ? e->repeat : 1);
        }
    }
    return total;
}

static int render(const char *path, int rate, int bits, int mode, int pat, uint32_t steps, void (*progress)(int))
{
    int live_rate = eng_rate(), was = audio_running(), ok = 1, last_pct = -1;
    int channels = g_conf.export_channels == 1 ? 1 : 2;
    uint32_t tail = 0, max_tail;
    int32_t buf[2 * 64];
    void *f;
    if (steps == 0) return 0;
    if (rate < 8000) rate = 8000;
    if (rate > 48000) rate = 48000;
    f = wav_create(path, rate, channels, bits);
    if (!f) return 0;
    audio_stop();
    eng_set_rate(rate);
    eng_set_float_master(bits == 32);
    g_stop_at_tick = steps;
    {
        int saved_rec = g_rec;
        g_rec = 0;                  /* no count-in in a render */
        eng_play(mode, pat, 0);
        g_rec = saved_rec;
    }
    max_tail = (uint32_t)rate * 4;
    for (;;) {
        eng_render32(buf, 64);
        if (!wav_write(f, buf, 64, channels, bits)) { ok = 0; break; }
        if (g_seq.mode == PLAY_STOP) {
            tail += 64;
            if ((tail > (uint32_t)rate / 4 && eng_is_silent()) || tail > max_tail) break;
        }
        if (progress) {
            int pct = (int)((uint64_t)g_seq.ticks * 100u / steps);
            if (pct > 100) pct = 100;
            if (pct != last_pct) { progress(pct); last_pct = pct; }
        }
    }
    g_stop_at_tick = 0;
    ok = wav_finish(f) && ok;
    eng_set_rate(live_rate);
    if (was) audio_start();
    return ok;
}

int render_song_wav(const char *path, int rate, int bits, int mode, int pat, void (*progress)(int pct))
{
    uint32_t steps;
    if (mode == PLAY_SONG) steps = song_steps(&g_song);
    else steps = (pat >= 0 && pat < CT_MAX_PAT && g_song.pat[pat]) ? (uint32_t)g_song.pat[pat]->len : 0;
    if (mode == PLAY_SONG && steps == 0) { mode = PLAY_PATTERN; steps = g_song.pat[pat] ? (uint32_t)g_song.pat[pat]->len : 0; }
    return render(path, rate, bits, mode, pat, steps, progress);
}

int bounce_pattern(int pat, const char *path, int rate, int bits, int *slot_out)
{
    int ok;
    if (pat < 0 || pat >= CT_MAX_PAT || !g_song.pat[pat]) return 0;
    ok = render(path, rate, bits, PLAY_PATTERN, pat, (uint32_t)g_song.pat[pat]->len, 0);
    if (ok && slot_out) *slot_out = smp_load_wav(path, eng_rate());
    return ok;
}
