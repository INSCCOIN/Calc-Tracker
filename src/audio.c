/* audio.c - the live audio output, key clicks, WAV streaming.
 *
 * The engine renders into the HAL's buffers. With core_split = 1 the
 * render runs on core 1 (core 0 keeps the UI and the file system); with 0
 * it runs in the DMA interrupt on core 0.
 *
 * WAV playback streams from the SD card: core 0 reads the file into a ring
 * buffer and the audio callback drains it, so a 44.1 kHz stereo file plays
 * without loading it into RAM. This is the only place 44.1 kHz is used live;
 * the synth itself runs at 8, 16, 22.05 or 32 kHz.
 */
#include "ct.h"
#include "hal.h"
#include "vfs.h"
#include "config.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static volatile int running;
static char err[64];

/* WAV streaming state */
#define RING 8192                       /* stereo frames */
static int16_t *ring;
static volatile uint32_t ring_w, ring_r;
static volatile int streaming;

const char *audio_error(void) { return err; }
int audio_running(void) { return running; }
int audio_load(void) { return running ? hal_audio_load() : 0; }

static void engine_cb(int16_t *lr, int frames)
{
    if (streaming) {
        int i;
        for (i = 0; i < frames; i++) {
            if (ring_r != ring_w) {
                uint32_t k = ring_r % RING;
                lr[2 * i] = ring[2 * k];
                lr[2 * i + 1] = ring[2 * k + 1];
                ring_r++;
            } else lr[2 * i] = lr[2 * i + 1] = 0;
        }
        return;
    }
    eng_render(lr, frames);
    if (g_conf.channels == 1) {
        int i;
        for (i = 0; i < frames; i++) {
            int16_t m = (int16_t)(((int32_t)lr[2 * i] + lr[2 * i + 1]) / 2);
            lr[2 * i] = lr[2 * i + 1] = m;
        }
    }
}

int audio_start(void)
{
    int rate = g_conf.sample_rate;
    if (running) return 1;
    if (rate != 8000 && rate != 16000 && rate != 22050 && rate != 32000) rate = 16000;
    if (eng_rate() != rate) eng_set_rate(rate);
    g_bit_depth = g_conf.bit_depth;
    eng_set_float_master(g_conf.bit_depth == 32);
    hal_audio_volume(g_conf.mute ? 0 : g_conf.volume);
    if (!hal_audio_start(rate, g_conf.buffer_size, g_conf.core_split, engine_cb)) {
        snprintf(err, sizeof err, "audio output failed to start");
        return 0;
    }
    running = 1;
    return 1;
}

void audio_stop(void)
{
    if (!running) return;
    hal_audio_stop();
    running = 0;
}

/* ------------------------------------------------------------------ */
/* UI sounds                                                           */
/* ------------------------------------------------------------------ */

void ui_click(void)
{
    if (!g_conf.click || g_conf.mute) return;
    if (running) eng_click(0);
    else hal_tone(2000, 2);
}

void ui_beep(void)
{
    if (!g_conf.ui_beeps || g_conf.mute) return;
    if (running) eng_click(1);
    else hal_tone(880, 40);
}

/* ------------------------------------------------------------------ */
/* WAV streaming                                                       */
/* ------------------------------------------------------------------ */

static int32_t conv1(const uint8_t *p, int bits, int fmt)
{
    switch (bits) {
    case 8: return ((int32_t)p[0] - 128) << 8;
    case 16: return (int16_t)(p[0] | (p[1] << 8));
    case 24: return (int16_t)(p[1] | (p[2] << 8));
    default:
        if (fmt == 3) { float f; memcpy(&f, p, 4); if (f > 1) f = 1; if (f < -1) f = -1; return (int32_t)(f * 32767.0f); }
        return (int16_t)(p[2] | (p[3] << 8));
    }
}

int audio_play_wav(const char *path, int (*poll)(int pos_ms, int len_ms))
{
    vfile *f = vfs_open(path, "r");
    WavInfo w;
    int was = running, bpf, stopped = 0, len_ms;
    uint32_t left;
    uint8_t buf[1024];
    if (!f) { snprintf(err, sizeof err, "can't open %s", path); return -1; }
    if (!wav_read_header(f, &w)) { vfs_close(f); snprintf(err, sizeof err, "not a PCM/float WAV file"); return -1; }
    if (w.rate > 48000) { vfs_close(f); snprintf(err, sizeof err, "%d Hz is above 48 kHz", w.rate); return -1; }
    if (!ring) ring = (int16_t *)malloc(sizeof(int16_t) * 2 * RING);
    if (!ring) { vfs_close(f); snprintf(err, sizeof err, "out of memory"); return -1; }
    eng_stop();
    audio_stop();
    ring_w = ring_r = 0;
    streaming = 1;
    bpf = w.channels * w.bits / 8;
    left = w.data_len;
    len_ms = (int)((uint64_t)(w.data_len / (uint32_t)bpf) * 1000u / (uint32_t)w.rate);
    hal_audio_volume(g_conf.mute ? 0 : g_conf.volume);
    if (!hal_audio_start(w.rate, g_conf.buffer_size, g_conf.core_split, engine_cb)) {
        streaming = 0; vfs_close(f); snprintf(err, sizeof err, "audio output failed"); return -1;
    }
    running = 1;
    while (left > 0 || ring_r != ring_w) {
        /* top up the ring */
        while (left > 0 && (ring_w - ring_r) < RING - 256) {
            int want = (int)((RING - 256 - (ring_w - ring_r)) * (uint32_t)bpf);
            int n, i;
            if (want > (int)sizeof buf) want = (int)sizeof buf;
            want -= want % bpf;
            if ((uint32_t)want > left) want = (int)left;
            n = vfs_read(f, buf, want);
            if (n <= 0) { left = 0; break; }
            left -= (uint32_t)n;
            for (i = 0; i + bpf <= n; i += bpf) {
                int32_t l = conv1(buf + i, w.bits, w.fmt);
                int32_t r = w.channels > 1 ? conv1(buf + i + w.bits / 8, w.bits, w.fmt) : l;
                uint32_t k = ring_w % RING;
                if (g_conf.channels == 1) l = r = (l + r) / 2;
                ring[2 * k] = (int16_t)l;
                ring[2 * k + 1] = (int16_t)r;
                ring_w++;
            }
        }
        if (!hal_audio_realtime()) ring_r = ring_w;     /* host batch: nothing drains it */
        if (poll) {
            uint32_t played = ring_r;
            if (poll((int)((uint64_t)played * 1000u / (uint32_t)w.rate), len_ms)) { stopped = 1; break; }
        }
        hal_sleep_ms(2);
    }
    vfs_close(f);
    hal_audio_stop();
    running = 0;
    streaming = 0;
    if (was) audio_start();
    return stopped;
}
