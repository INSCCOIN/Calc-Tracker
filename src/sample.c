/* sample.c - the sample pool, WAV import/export, slicing, time-stretch.
 *
 * Samples are mono int16 in RAM. The pool is a byte budget (sample_pool_kb
 * in the config file) on top of malloc. Slices share their parent's data.
 *
 * Import reads 8/16/24/32-bit PCM and 32-bit float, mono or stereo, at any
 * rate. Stereo is mixed down; the rate is converted to at most max_rate with
 * a two-pole low-pass (when going down) and cubic Hermite interpolation.
 * Export writes 8, 16 (both TPDF dithered), 24-bit PCM or 32-bit float.
 */
#include "ct.h"
#include "vfs.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

Sample g_samples[CT_MAX_SAMPLES];
static int8_t parent_of[CT_MAX_SAMPLES];
static int pool_size, pool_used;
static char err[64];

void eng_lock_for_edit(void);
void eng_unlock(void);

const char *smp_error(void) { return err; }

void smp_init(int pool_kb)
{
    int i;
    pool_size = pool_kb * 1024;
    for (i = 0; i < CT_MAX_SAMPLES; i++) parent_of[i] = -1;
}

int smp_pool_free(void) { return pool_size - pool_used; }
int smp_pool_size(void) { return pool_size; }

int smp_find(const char *name)
{
    int i;
    for (i = 0; i < CT_MAX_SAMPLES; i++) if (g_samples[i].used && strcmp(g_samples[i].name, name) == 0) return i;
    return -1;
}

static int free_slot(void)
{
    int i;
    for (i = 0; i < CT_MAX_SAMPLES; i++) if (!g_samples[i].used && !g_samples[i].data) return i;
    return -1;
}

int smp_alloc(const char *name, int32_t len, int rate)
{
    int s = free_slot();
    size_t bytes = (size_t)len * sizeof(int16_t);
    int16_t *d;
    if (s < 0) { snprintf(err, sizeof err, "no free sample slots"); return -1; }
    if (len <= 0) { snprintf(err, sizeof err, "empty sample"); return -1; }
    if (pool_used + (int)bytes > pool_size) { snprintf(err, sizeof err, "sample pool full (%d KB free)", smp_pool_free() / 1024); return -1; }
    d = (int16_t *)calloc((size_t)len, sizeof(int16_t));
    if (!d) { snprintf(err, sizeof err, "out of memory"); return -1; }
    pool_used += (int)bytes;
    memset(&g_samples[s], 0, sizeof g_samples[s]);
    snprintf(g_samples[s].name, sizeof g_samples[s].name, "%s", name);
    g_samples[s].data = d;
    g_samples[s].len = len;
    g_samples[s].rate = rate;
    g_samples[s].loop_start = 0;
    g_samples[s].loop_end = len;
    parent_of[s] = -1;
    __sync_synchronize();
    g_samples[s].used = 1;
    return s;
}

void smp_free(int slot)
{
    int i;
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].data) return;
    eng_lock_for_edit();
    for (i = 0; i < CT_MAX_SAMPLES; i++)
        if (parent_of[i] == slot) { g_samples[i].used = 0; g_samples[i].data = 0; parent_of[i] = -1; }
    g_samples[slot].used = 0;
    if (parent_of[slot] < 0) {
        pool_used -= (int)(g_samples[slot].len * (int)sizeof(int16_t));
        free(g_samples[slot].data);
    }
    g_samples[slot].data = 0;
    parent_of[slot] = -1;
    eng_unlock();
}

void smp_free_all(void)
{
    int i;
    for (i = 0; i < CT_MAX_SAMPLES; i++) if (parent_of[i] < 0) smp_free(i);
}

/* ------------------------------------------------------------------ */
/* WAV reading                                                         */
/* ------------------------------------------------------------------ */

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

int wav_read_header(void *fp, WavInfo *w)
{
    vfile *f = (vfile *)fp;
    uint8_t h[12], ch[8], fmt[40];
    int have_fmt = 0;
    memset(w, 0, sizeof *w);
    if (vfs_read(f, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    for (;;) {
        uint32_t sz;
        if (vfs_read(f, ch, 8) != 8) return 0;
        sz = rd32(ch + 4);
        if (!memcmp(ch, "fmt ", 4)) {
            int n = sz > sizeof fmt ? (int)sizeof fmt : (int)sz;
            if (vfs_read(f, fmt, n) != n) return 0;
            if (sz > (uint32_t)n) vfs_seek(f, (int32_t)(sz - (uint32_t)n), 1);
            w->fmt = rd16(fmt);
            w->channels = rd16(fmt + 2);
            w->rate = (int)rd32(fmt + 4);
            w->bits = rd16(fmt + 14);
            if (w->fmt == 0xFFFE && n >= 26) w->fmt = rd16(fmt + 24);   /* WAVE_FORMAT_EXTENSIBLE */
            have_fmt = 1;
        } else if (!memcmp(ch, "data", 4)) {
            w->data_off = (uint32_t)vfs_tell(f);
            w->data_len = sz;
            return have_fmt && (w->fmt == 1 || w->fmt == 3) && w->channels >= 1 && w->channels <= 2 &&
                   w->rate >= 1000 && w->rate <= 192000 &&
                   (w->bits == 8 || w->bits == 16 || w->bits == 24 || w->bits == 32);
        } else vfs_seek(f, (int32_t)(sz + (sz & 1)), 1);
    }
}

/* one mono sample from raw bytes, full scale = 32768 (as int32 Q8 for headroom) */
static int32_t conv(const uint8_t *p, const WavInfo *w)
{
    int c;
    int32_t sum = 0;
    for (c = 0; c < w->channels; c++) {
        int32_t v;
        switch (w->bits) {
        case 8: v = ((int32_t)p[0] - 128) << 16; p += 1; break;
        case 16: v = (int32_t)(int16_t)rd16(p) << 8; p += 2; break;
        case 24: v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8; p += 3; break;
        default:
            if (w->fmt == 3) { float fl; memcpy(&fl, p, 4); if (fl > 1) fl = 1; if (fl < -1) fl = -1; v = (int32_t)(fl * 8388607.0f); }
            else v = (int32_t)rd32(p) >> 8;
            p += 4; break;
        }
        sum += v / w->channels;
    }
    return sum;     /* Q23 */
}

int smp_load_wav(const char *path, int max_rate)
{
    vfile *f = vfs_open(path, "r");
    WavInfo w;
    int bpf, slot, out_rate;
    uint32_t frames, outn, i, got = 0;
    uint8_t buf[512];
    int bl = 0, bp = 0;
    int32_t hist[4] = {0, 0, 0, 0};
    uint64_t pos = 0, stepq;          /* Q16 input position */
    uint32_t in_idx = 0;
    int32_t lp1 = 0, lp2 = 0, a_q = 65536;
    const char *base;
    if (!f) { snprintf(err, sizeof err, "can't open %s", path); return -1; }
    if (!wav_read_header(f, &w)) { vfs_close(f); snprintf(err, sizeof err, "not a PCM/float WAV"); return -1; }
    bpf = w.channels * (w.bits / 8);
    frames = w.data_len / (uint32_t)bpf;
    out_rate = w.rate > max_rate ? max_rate : w.rate;
    outn = (uint32_t)((uint64_t)frames * (uint32_t)out_rate / (uint32_t)w.rate);
    base = vfs_basename(path);
    slot = smp_alloc(base, (int32_t)outn, out_rate);
    if (slot < 0) { vfs_close(f); return -1; }
    stepq = ((uint64_t)w.rate << 16) / (uint32_t)out_rate;
    if (out_rate < w.rate) {
        /* one-pole x2 low-pass near the new Nyquist */
        double fc = 0.45 * out_rate / w.rate;
        a_q = (int32_t)((1.0 - __builtin_exp(-6.2831853 * fc)) * 65536.0);
    }
    for (i = 0; i < outn; i++) {
        uint32_t need = (uint32_t)(pos >> 16) + 2;     /* we need input index need */
        int32_t y0, y1, y2, y3, t, c0, c1, c2, c3, out;
        while (in_idx <= need && got < frames) {
            int32_t x;
            if (bp + bpf > bl) {
                int rest = bl - bp;
                memmove(buf, buf + bp, (size_t)rest);
                bl = rest + vfs_read(f, buf + rest, (int)sizeof buf - rest);
                bp = 0;
                if (bl < bpf) { got = frames; break; }
            }
            x = conv(buf + bp, &w);
            bp += bpf;
            got++;
            if (a_q < 65536) {
                lp1 += (int32_t)(((int64_t)(x - lp1) * a_q) >> 16);
                lp2 += (int32_t)(((int64_t)(lp1 - lp2) * a_q) >> 16);
                x = lp2;
            }
            hist[0] = hist[1]; hist[1] = hist[2]; hist[2] = hist[3]; hist[3] = x;
            in_idx++;
        }
        /* cubic Hermite between hist[1] and hist[2] */
        y0 = hist[0] >> 8; y1 = hist[1] >> 8; y2 = hist[2] >> 8; y3 = hist[3] >> 8;
        t = (int32_t)(pos & 0xFFFF);
        c0 = y1;
        c1 = (y2 - y0) / 2;
        c2 = y0 - (5 * y1) / 2 + 2 * y2 - y3 / 2;
        c3 = (y3 - y0) / 2 + (3 * (y1 - y2)) / 2;
        out = (int32_t)((((((int64_t)c3 * t >> 16) + c2) * t >> 16) + c1) * t >> 16) + c0;
        if (out > 32767) out = 32767;
        if (out < -32768) out = -32768;
        g_samples[slot].data[i] = (int16_t)out;
        pos += stepq;
    }
    vfs_close(f);
    return slot;
}

/* ------------------------------------------------------------------ */
/* WAV writing                                                         */
/* ------------------------------------------------------------------ */

typedef struct { vfile *f; uint32_t bytes; int channels, bits, rate; uint32_t dith; } WavOut;

static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void header(uint8_t *h, int rate, int ch, int bits, uint32_t bytes)
{
    int fmt = bits == 32 ? 3 : 1;
    memcpy(h, "RIFF", 4); wr32(h + 4, 36 + bytes); memcpy(h + 8, "WAVEfmt ", 8);
    wr32(h + 16, 16); wr16(h + 20, (uint16_t)fmt); wr16(h + 22, (uint16_t)ch);
    wr32(h + 24, (uint32_t)rate); wr32(h + 28, (uint32_t)(rate * ch * bits / 8));
    wr16(h + 32, (uint16_t)(ch * bits / 8)); wr16(h + 34, (uint16_t)bits);
    memcpy(h + 36, "data", 4); wr32(h + 40, bytes);
}

void *wav_create(const char *path, int rate, int channels, int bits)
{
    WavOut *o;
    uint8_t h[44];
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) bits = 16;
    o = (WavOut *)calloc(1, sizeof *o);
    if (!o) return 0;
    o->f = vfs_open(path, "w");
    if (!o->f) { free(o); snprintf(err, sizeof err, "can't create %s", path); return 0; }
    o->channels = channels; o->bits = bits; o->dith = 0x9E3779B9u;
    o->rate = rate;
    header(h, rate, channels, bits, 0);
    vfs_write(o->f, h, 44);
    return o;
}

/* lr: interleaved stereo, full scale = 1 << 23 */
int wav_write(void *wp, const int32_t *lr, int frames, int channels, int bits)
{
    WavOut *o = (WavOut *)wp;
    uint8_t buf[512];
    int n = 0, i, c;
    (void)channels; (void)bits;
    for (i = 0; i < frames; i++) {
        for (c = 0; c < o->channels; c++) {
            int32_t v = o->channels == 1 ? (lr[2 * i] + lr[2 * i + 1]) / 2 : lr[2 * i + c];
            int32_t d;
            if (n + 4 > (int)sizeof buf) { vfs_write(o->f, buf, n); o->bytes += (uint32_t)n; n = 0; }
            if (v > 8388607) v = 8388607;
            if (v < -8388608) v = -8388608;
            switch (o->bits) {
            case 8:
                o->dith = o->dith * 1664525u + 1013904223u;
                d = (int32_t)((o->dith >> 16) & 0xFFFF) - (int32_t)((o->dith >> 8) & 0xFFFF);
                v = (v + d) >> 16;
                if (v > 127) v = 127;
                if (v < -128) v = -128;
                buf[n++] = (uint8_t)(v + 128);
                break;
            case 16:
                o->dith = o->dith * 1664525u + 1013904223u;
                d = (int32_t)((o->dith >> 24) & 0xFF) - (int32_t)((o->dith >> 16) & 0xFF);
                v = (v + d) >> 8;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                wr16(buf + n, (uint16_t)(int16_t)v); n += 2;
                break;
            case 24:
                buf[n++] = (uint8_t)v; buf[n++] = (uint8_t)(v >> 8); buf[n++] = (uint8_t)(v >> 16);
                break;
            default: {
                float fl = (float)v / 8388608.0f;
                memcpy(buf + n, &fl, 4); n += 4;
            }
            }
        }
    }
    if (n) { vfs_write(o->f, buf, n); o->bytes += (uint32_t)n; }
    return frames;
}

int wav_finish(void *wp)
{
    WavOut *o = (WavOut *)wp;
    uint8_t h[44];
    int ok;
    if (!o) return 0;
    header(h, o->rate, o->channels, o->bits, o->bytes);
    vfs_seek(o->f, 0, 0);
    ok = vfs_write(o->f, h, 44) == 44;
    vfs_close(o->f);
    free(o);
    return ok;
}

int smp_save_wav(int slot, const char *path, int bits)
{
    const Sample *s;
    void *f;
    int32_t buf[2 * 128];
    int32_t i = 0;
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].used) return 0;
    s = &g_samples[slot];
    f = wav_create(path, s->rate, 1, bits);
    if (!f) return 0;
    while (i < s->len) {
        int k, m = s->len - i > 128 ? 128 : (int)(s->len - i);
        for (k = 0; k < m; k++) buf[2 * k] = buf[2 * k + 1] = (int32_t)s->data[i + k] << 8;
        wav_write(f, buf, m, 1, bits);
        i += m;
    }
    return wav_finish(f);
}

/* ------------------------------------------------------------------ */
/* editing                                                             */
/* ------------------------------------------------------------------ */

/* slice points: equal parts, or (n == 0) where the level jumps */
static int find_slices(const Sample *s, int n, int32_t *pts)
{
    int i, k = 0;
    if (n > 0) {
        for (i = 0; i < n; i++) pts[i] = (int32_t)((int64_t)s->len * i / n);
        pts[n] = s->len;
        return n;
    }
    {
        int win = s->rate / 100, w;
        int32_t prev = 0, last = -s->rate;
        if (win < 32) win = 32;
        for (w = 0; w + win <= s->len && k < 16; w += win) {
            int32_t e = 0;
            for (i = 0; i < win; i++) { int32_t v = s->data[w + i]; e += (v < 0 ? -v : v) >> 4; }
            e /= win;
            if (e > 64 && e > prev * 2 && w - last > s->rate / 12) { pts[k++] = w; last = w; }
            prev = e;
        }
        if (k == 0) pts[k++] = 0;
        pts[0] = pts[0] > win ? pts[0] - win / 2 : 0;
        pts[k] = s->len;
        return k;
    }
}

int smp_slice(int slot, int nslices, int first_pad, Kit *k)
{
    int32_t pts[17];
    int n, i, made = 0;
    Sample *s;
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].used) return 0;
    if (nslices > 16) nslices = 16;
    s = &g_samples[slot];
    n = find_slices(s, nslices, pts);
    for (i = 0; i < n && first_pad + i < CT_PADS; i++) {
        int c = free_slot();
        if (c < 0) break;
        memset(&g_samples[c], 0, sizeof g_samples[c]);
        snprintf(g_samples[c].name, sizeof g_samples[c].name, "%.14s#%d", s->name, i + 1);
        g_samples[c].data = s->data + pts[i];
        g_samples[c].len = pts[i + 1] - pts[i];
        g_samples[c].rate = s->rate;
        g_samples[c].loop_end = g_samples[c].len;
        parent_of[c] = (int8_t)slot;
        __sync_synchronize();
        g_samples[c].used = 1;
        if (k) {
            Pad *p = &k->pad[first_pad + i];
            p->slot = (int8_t)c;
            snprintf(p->name, sizeof p->name, "S%02d", i + 1);
            p->level = 110; p->tune = 0; p->decay = 127; p->pan = 0; p->choke = 0; p->crush = 0;
            snprintf(p->path, sizeof p->path, "#%d/%d", i + 1, nslices);
        }
        made++;
    }
    return made;
}

int smp_stretch(int slot, int percent)
{
    /* overlap-add with a Hann window: length changes, pitch does not */
    const int W = 512, Hs = 128;
    const Sample *s;
    int32_t outn, o, ns;
    int c, i;
    char name[24];
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].used) return -1;
    if (percent < 25) percent = 25;
    if (percent > 400) percent = 400;
    s = &g_samples[slot];
    outn = (int32_t)((int64_t)s->len * percent / 100);
    snprintf(name, sizeof name, "%.15s~%d", s->name, percent);
    c = smp_alloc(name, outn, s->rate);
    if (c < 0) return -1;
    {
        int16_t *out = g_samples[c].data;
        static int16_t hann[512];
        static int have;
        if (!have) { for (i = 0; i < W; i++) hann[i] = (int16_t)(16383.0 * (0.5 - 0.5 * __builtin_cos(6.2831853 * i / W))); have = 1; }
        /* frames at output hop Hs read input at Ha = Hs * 100 / percent */
        for (ns = 0, o = 0; o < outn; o += Hs, ns++) {
            int32_t ipos = (int32_t)((int64_t)o * 100 / percent);
            for (i = 0; i < W; i++) {
                int32_t ii = ipos + i, oo = o + i;
                int32_t v = ii < s->len ? s->data[ii] : 0;
                if (oo >= outn) break;
                /* 4x overlap of a Hann window sums to 2 -> scale by 1/2 */
                {
                    int32_t a = out[oo] + ((v * hann[i]) >> 15);
                    out[oo] = (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
                }
            }
        }
    }
    return c;
}

int smp_reverse(int slot)
{
    Sample *s;
    int32_t a, b;
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].used) return 0;
    s = &g_samples[slot];
    for (a = 0, b = s->len - 1; a < b; a++, b--) { int16_t t = s->data[a]; s->data[a] = s->data[b]; s->data[b] = t; }
    return 1;
}

int smp_normalize(int slot)
{
    Sample *s;
    int32_t i, pk = 1;
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].used) return 0;
    s = &g_samples[slot];
    for (i = 0; i < s->len; i++) { int32_t v = s->data[i] < 0 ? -s->data[i] : s->data[i]; if (v > pk) pk = v; }
    for (i = 0; i < s->len; i++) s->data[i] = (int16_t)((int32_t)s->data[i] * 32000 / pk);
    return 1;
}

/* one slice of a parent sample as its own slot (for kits saved with
 * "file.wav#k/n" pad paths) */
int smp_slice_child(int parent, int k, int n)
{
    int32_t pts[17];
    int cnt, c;
    Sample *s;
    if (parent < 0 || parent >= CT_MAX_SAMPLES || !g_samples[parent].used) return -1;
    s = &g_samples[parent];
    cnt = find_slices(s, n > 16 ? 16 : n, pts);
    if (k < 1 || k > cnt) return -1;
    c = free_slot();
    if (c < 0) return -1;
    memset(&g_samples[c], 0, sizeof g_samples[c]);
    snprintf(g_samples[c].name, sizeof g_samples[c].name, "%.14s#%d", s->name, k);
    g_samples[c].data = s->data + pts[k - 1];
    g_samples[c].len = pts[k] - pts[k - 1];
    g_samples[c].rate = s->rate;
    g_samples[c].loop_end = g_samples[c].len;
    parent_of[c] = (int8_t)parent;
    __sync_synchronize();
    g_samples[c].used = 1;
    return c;
}

/* cut the silent tail (below about -50 dB) and cap the length; frees RAM */
void smp_trim(int slot, int32_t max_len)
{
    Sample *sm;
    int32_t i, last = 0;
    int16_t *nd;
    if (slot < 0 || slot >= CT_MAX_SAMPLES || !g_samples[slot].used || parent_of[slot] >= 0) return;
    sm = &g_samples[slot];
    for (i = 0; i < sm->len; i++) if (sm->data[i] > 100 || sm->data[i] < -100) last = i;
    last += sm->rate / 200;                   /* 5 ms of tail */
    if (max_len > 0 && last > max_len) last = max_len;
    if (last >= sm->len || last < 16) return;
    /* fade the last 5 ms so the cut does not click */
    {
        int32_t f = sm->rate / 200, k;
        for (k = 0; k < f && last - 1 - k >= 0; k++) sm->data[last - 1 - k] = (int16_t)(sm->data[last - 1 - k] * k / f);
    }
    nd = (int16_t *)realloc(sm->data, sizeof(int16_t) * (size_t)last);
    if (!nd) return;
    pool_used -= (int)((sm->len - last) * (int32_t)sizeof(int16_t));
    sm->data = nd;
    sm->len = last;
    if (sm->loop_end > last) sm->loop_end = last;
}
