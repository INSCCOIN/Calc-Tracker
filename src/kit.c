/* kit.c - the built-in drum kits and kit sample management.
 *
 * Every pad is a synthesised drum model (kick, snare, hats ...) with tune,
 * decay, tone and level. A pad can instead point at a .wav on the SD card;
 * that sample is loaded into the sample pool when the kit loads, and the
 * pad plays it (sample-based drums). If the file is missing the pad falls
 * back to its model.
 *
 * 'install' renders the acoustic kit and the 808 kit to WAV files with the
 * offline drum renderer (it adds a little room ambience), so the acoustic
 * kit is sample based out of the box, and writes a demo drum loop to
 * /CT/loops for the slicer.
 */
#include "ct.h"
#include "vfs.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

static const char *mnames[DM_COUNT] = {
    "kick", "snare", "clap", "chat", "ohat", "tom", "rim", "cowbell",
    "crash", "ride", "shaker", "zap", "blip", "noise", "conga", "clave"
};

const char *drum_model_name(int m) { return (m >= 0 && m < DM_COUNT) ? mnames[m] : "kick"; }

int drum_model_find(const char *s)
{
    int i;
    for (i = 0; i < DM_COUNT; i++) if (strcasecmp(s, mnames[i]) == 0) return i;
    return -1;
}

typedef struct { const char *name; uint8_t model; int8_t tune; uint8_t decay, tone, level; int8_t pan; uint8_t choke, crush, wave, room; } PadDef;

#define PADS(...) { __VA_ARGS__ }

static const PadDef k808[CT_PADS] = PADS(
    {"KCK", DM_KICK, 0, 80, 40, 120, 0, 0, 0, 0, 0},
    {"SNR", DM_SNARE, 0, 60, 64, 105, 0, 0, 0, 0, 0},
    {"CLP", DM_CLAP, 0, 64, 64, 100, 0, 0, 0, 0, 0},
    {"CHH", DM_CHAT, 0, 64, 64, 80, 8, 1, 0, 0, 0},
    {"OHH", DM_OHAT, 0, 64, 64, 80, 8, 1, 0, 0, 0},
    {"LTM", DM_TOM, -5, 64, 64, 100, -20, 0, 0, 0, 0},
    {"MTM", DM_TOM, 0, 64, 64, 100, 0, 0, 0, 0, 0},
    {"HTM", DM_TOM, 5, 64, 64, 100, 20, 0, 0, 0, 0},
    {"RIM", DM_RIM, 0, 64, 64, 90, 0, 0, 0, 0, 0},
    {"COW", DM_COWBELL, 0, 64, 64, 80, 10, 0, 0, 0, 0},
    {"CRS", DM_CRASH, 0, 64, 64, 80, -10, 0, 0, 0, 0},
    {"RID", DM_RIDE, 0, 64, 64, 70, 10, 0, 0, 0, 0},
    {"SHK", DM_SHAKER, 0, 64, 64, 80, 0, 0, 0, 0, 0},
    {"CNG", DM_CONGA, 0, 64, 64, 95, 0, 0, 0, 0, 0},
    {"CLV", DM_CLAVE, 0, 64, 64, 90, 0, 0, 0, 0, 0},
    {"ZAP", DM_ZAP, 0, 64, 64, 90, 0, 0, 0, 0, 0}
);

static const PadDef k909[CT_PADS] = PADS(
    {"KCK", DM_KICK, 4, 52, 110, 125, 0, 0, 0, 1, 0},
    {"SNR", DM_SNARE, 3, 58, 96, 110, 0, 0, 0, 1, 0},
    {"CLP", DM_CLAP, 2, 70, 80, 105, 0, 0, 0, 0, 0},
    {"CHH", DM_CHAT, 4, 56, 110, 85, 8, 1, 0, 0, 0},
    {"OHH", DM_OHAT, 4, 60, 110, 85, 8, 1, 0, 0, 0},
    {"LTM", DM_TOM, -3, 60, 80, 100, -20, 0, 0, 1, 0},
    {"MTM", DM_TOM, 2, 60, 80, 100, 0, 0, 0, 1, 0},
    {"HTM", DM_TOM, 7, 60, 80, 100, 20, 0, 0, 1, 0},
    {"RIM", DM_RIM, 2, 60, 90, 95, 0, 0, 0, 0, 0},
    {"COW", DM_COWBELL, 2, 60, 64, 80, 10, 0, 0, 0, 0},
    {"CRS", DM_CRASH, 2, 70, 90, 85, -10, 0, 0, 0, 0},
    {"RID", DM_RIDE, 2, 70, 90, 75, 10, 0, 0, 0, 0},
    {"SHK", DM_SHAKER, 0, 60, 90, 80, 0, 0, 0, 0, 0},
    {"CNG", DM_CONGA, 2, 60, 64, 95, 0, 0, 0, 0, 0},
    {"CLV", DM_CLAVE, 0, 60, 64, 90, 0, 0, 0, 0, 0},
    {"ZAP", DM_ZAP, 3, 60, 64, 90, 0, 0, 0, 0, 0}
);

static const PadDef klofi[CT_PADS] = PADS(
    {"KCK", DM_KICK, -2, 72, 20, 125, 0, 0, 7, 0, 0},
    {"SNR", DM_SNARE, -2, 56, 30, 110, 0, 0, 6, 0, 0},
    {"CLP", DM_CLAP, -2, 60, 30, 100, 0, 0, 6, 0, 0},
    {"CHH", DM_CHAT, -3, 56, 30, 70, 8, 1, 6, 0, 0},
    {"OHH", DM_OHAT, -3, 56, 30, 70, 8, 1, 6, 0, 0},
    {"LTM", DM_TOM, -7, 60, 40, 100, -20, 0, 7, 0, 0},
    {"MTM", DM_TOM, -2, 60, 40, 100, 0, 0, 7, 0, 0},
    {"HTM", DM_TOM, 3, 60, 40, 100, 20, 0, 7, 0, 0},
    {"RIM", DM_RIM, -2, 60, 40, 90, 0, 0, 6, 0, 0},
    {"COW", DM_COWBELL, -4, 60, 40, 75, 10, 0, 6, 0, 0},
    {"CRS", DM_CRASH, -4, 56, 30, 70, -10, 0, 5, 0, 0},
    {"RID", DM_RIDE, -4, 56, 30, 65, 10, 0, 5, 0, 0},
    {"SHK", DM_SHAKER, -2, 56, 30, 75, 0, 0, 6, 0, 0},
    {"CNG", DM_CONGA, -3, 60, 40, 95, 0, 0, 7, 0, 0},
    {"VIN", DM_NOISE, -12, 40, 10, 40, 0, 0, 4, 0, 0},
    {"ZAP", DM_ZAP, -5, 60, 40, 90, 0, 0, 6, 0, 0}
);

static const PadDef kchip[CT_PADS] = PADS(
    {"KCK", DM_KICK, 10, 40, 10, 120, 0, 0, 0, 2, 0},
    {"SNR", DM_NOISE, 0, 46, 80, 105, 0, 0, 0, 0, 0},
    {"BLP", DM_BLIP, 0, 50, 64, 90, 0, 0, 0, 2, 0},
    {"CHH", DM_NOISE, 0, 10, 127, 70, 8, 1, 0, 0, 0},
    {"OHH", DM_NOISE, 0, 50, 127, 70, 8, 1, 0, 0, 0},
    {"LTM", DM_TOM, 0, 50, 64, 100, -20, 0, 0, 2, 0},
    {"MTM", DM_TOM, 5, 50, 64, 100, 0, 0, 0, 2, 0},
    {"HTM", DM_TOM, 10, 50, 64, 100, 20, 0, 0, 2, 0},
    {"BL2", DM_BLIP, 7, 40, 64, 85, 0, 0, 0, 2, 0},
    {"BL3", DM_BLIP, 12, 40, 64, 85, 0, 0, 0, 2, 0},
    {"CRS", DM_NOISE, 0, 90, 100, 70, 0, 0, 0, 0, 0},
    {"BL4", DM_BLIP, -12, 50, 64, 90, 0, 0, 0, 2, 0},
    {"ZAP", DM_ZAP, 0, 50, 64, 90, 0, 0, 0, 2, 0},
    {"ZP2", DM_ZAP, 12, 40, 64, 90, 0, 0, 0, 2, 0},
    {"TRI", DM_BLIP, 0, 60, 64, 100, 0, 0, 0, 1, 0},
    {"NOI", DM_NOISE, -12, 60, 40, 90, 0, 0, 0, 0, 0}
);

static const PadDef kacou[CT_PADS] = PADS(
    {"KCK", DM_KICK, -3, 60, 70, 125, 0, 0, 0, 0, 30},
    {"SNR", DM_SNARE, -2, 70, 90, 115, 0, 0, 0, 1, 50},
    {"STK", DM_RIM, -5, 60, 60, 100, 0, 0, 0, 1, 40},
    {"CHH", DM_CHAT, -2, 70, 50, 85, 8, 1, 0, 0, 25},
    {"OHH", DM_OHAT, -2, 64, 50, 85, 8, 1, 0, 0, 25},
    {"LTM", DM_TOM, -7, 75, 40, 110, -20, 0, 0, 1, 50},
    {"MTM", DM_TOM, -2, 75, 40, 110, 0, 0, 0, 1, 50},
    {"HTM", DM_TOM, 3, 75, 40, 110, 20, 0, 0, 1, 50},
    {"PED", DM_CHAT, -5, 50, 30, 80, 8, 1, 0, 0, 20},
    {"CWB", DM_COWBELL, -2, 64, 64, 75, 10, 0, 0, 0, 30},
    {"CRS", DM_CRASH, -3, 80, 60, 85, -10, 0, 0, 0, 40},
    {"RID", DM_RIDE, -3, 80, 60, 75, 10, 0, 0, 0, 30},
    {"SHK", DM_SHAKER, 0, 64, 60, 80, 0, 0, 0, 0, 20},
    {"CNG", DM_CONGA, -2, 64, 64, 100, 0, 0, 0, 0, 40},
    {"CLV", DM_CLAVE, -2, 64, 64, 90, 0, 0, 0, 0, 40},
    {"TMB", DM_SHAKER, 3, 80, 100, 80, 0, 0, 0, 0, 30}
);

static const struct { const char *name; const PadDef *pads; int sampled; } kits[] = {
    {"808", k808, 0}, {"909", k909, 0}, {"lofi", klofi, 0}, {"chiptune", kchip, 0}, {"acoustic", kacou, 1},
};
#define NKITS ((int)(sizeof kits / sizeof kits[0]))

int kit_builtin_count(void) { return NKITS; }
const char *kit_builtin_name(int i) { return (i >= 0 && i < NKITS) ? kits[i].name : "?"; }

static void lower3(const char *in, char *out)
{
    int i;
    for (i = 0; in[i] && i < 3; i++) out[i] = (char)(in[i] >= 'A' && in[i] <= 'Z' ? in[i] + 32 : in[i]);
    out[i] = 0;
}

int kit_builtin(Kit *k, const char *name)
{
    int i, j;
    for (i = 0; i < NKITS; i++) {
        if (strcasecmp(name, kits[i].name) != 0) continue;
        memset(k, 0, sizeof *k);
        snprintf(k->name, sizeof k->name, "%s", kits[i].name);
        for (j = 0; j < CT_PADS; j++) {
            const PadDef *d = &kits[i].pads[j];
            Pad *p = &k->pad[j];
            memcpy(p->name, d->name, 3);
            p->name[3] = 0;
            p->model = d->model; p->tune = d->tune; p->decay = d->decay; p->tone = d->tone;
            p->level = d->level; p->pan = d->pan; p->choke = d->choke; p->crush = d->crush;
            p->wave = d->wave; p->room = d->room;
            p->slot = -1;
            if (kits[i].sampled) {
                char l[4];
                lower3(d->name, l);
                snprintf(p->path, sizeof p->path, "/CT/samples/kits/%s/%s.wav", kits[i].name, l);
            }
        }
        return 1;
    }
    return 0;
}

void kit_load_samples(Kit *k)
{
    int i;
    /* drop the previous kit's samples */
    for (i = 0; i < CT_MAX_SAMPLES; i++)
        if (g_samples[i].used && (strncmp(g_samples[i].name, "pad:", 4) == 0 || strncmp(g_samples[i].name, "kit:", 4) == 0)) smp_free(i);
    for (i = 0; i < CT_PADS; i++) {
        Pad *p = &k->pad[i];
        char file[48];
        char *hash;
        p->slot = -1;
        if (!p->path[0] || !vfs_mounted()) continue;
        snprintf(file, sizeof file, "%s", p->path);
        hash = strchr(file, '#');
        if (hash) {
            /* "loop.wav#k/n": slice k of n (n = 0: automatic) */
            int kk = 0, nn = 0, parent = -1, j;
            char tag[24];
            *hash = 0;
            sscanf(hash + 1, "%d/%d", &kk, &nn);
            snprintf(tag, sizeof tag, "kit:%.19s", vfs_basename(file));
            for (j = 0; j < CT_MAX_SAMPLES; j++) if (g_samples[j].used && !strcmp(g_samples[j].name, tag)) parent = j;
            if (parent < 0 && vfs_stat(file, 0, 0)) {
                parent = smp_load_wav(file, eng_rate() > 22050 ? eng_rate() : 22050);
                if (parent >= 0) snprintf(g_samples[parent].name, sizeof g_samples[parent].name, "%s", tag);
            }
            if (parent >= 0) {
                int c = smp_slice_child(parent, kk, nn);
                if (c >= 0) p->slot = (int8_t)c;
            }
            continue;
        }
        if (vfs_stat(file, 0, 0)) {
            /* kit samples: no higher than the engine rate, silent tails cut */
            int small = smp_pool_size() < 128 * 1024;     /* RP2040 */
            int s = smp_load_wav(file, small && eng_rate() > 11025 ? 11025 : eng_rate());
            if (s >= 0) {
                int long_pad = p->model == DM_CRASH || p->model == DM_RIDE || p->model == DM_OHAT;
                smp_trim(s, g_samples[s].rate * (long_pad ? (small ? 7 : 12) : (small ? 3 : 6)) / 10);
                snprintf(g_samples[s].name, sizeof g_samples[s].name, "pad:%d", i + 1);
                p->slot = (int8_t)s;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* install: render kits and a loop to the SD card                      */
/* ------------------------------------------------------------------ */

static int write_mono(const char *path, const int16_t *pcm, int n, int rate)
{
    void *f = wav_create(path, rate, 1, 16);
    int32_t buf[256 * 2];
    int i = 0;
    if (!f) return 0;
    while (i < n) {
        int k, m = n - i > 256 ? 256 : n - i;
        for (k = 0; k < m; k++) buf[2 * k] = buf[2 * k + 1] = (int32_t)pcm[i + k] << 8;
        wav_write(f, buf, m, 1, 16);
        i += m;
    }
    return wav_finish(f);
}

int kit_install_samples(void (*progress)(const char *))
{
    static const char *which[] = {"acoustic", "808"};
#if defined(PICO_RP2040) && PICO_RP2040
    const int rate = 16000;
#else
    const int rate = 22050;
#endif
    const int maxn = rate * 3 / 2;
    int16_t *pcm = (int16_t *)malloc(sizeof(int16_t) * (size_t)maxn);
    int w, j, count = 0;
    Kit k;
    char path[96];
    if (!pcm) return 0;
    vfs_mkdir("/CT"); vfs_mkdir("/CT/samples"); vfs_mkdir("/CT/samples/kits"); vfs_mkdir("/CT/loops");
    for (w = 0; w < 2; w++) {
        kit_builtin(&k, which[w]);
        snprintf(path, sizeof path, "/CT/samples/kits/%s", which[w]);
        vfs_mkdir(path);
        for (j = 0; j < CT_PADS; j++) {
            char l[4];
            int n = drum_render(&k.pad[j], rate, pcm, maxn);
            lower3(k.pad[j].name, l);
            snprintf(path, sizeof path, "/CT/samples/kits/%s/%s.wav", which[w], l);
            if (progress) progress(path);
            if (write_mono(path, pcm, n, rate)) count++;
        }
    }
    free(pcm);
    /* a one-bar, 120 BPM loop: kick, snare, hats - for 'slice' */
    {
        const int len = rate * 2;          /* 4 beats at 120 BPM */
        int16_t *mix = (int16_t *)calloc((size_t)len, sizeof(int16_t));
        int16_t *hit = (int16_t *)malloc(sizeof(int16_t) * (size_t)(rate / 2));
        static const struct { int pad, step, vel; } seq[] = {
            {0, 0, 127}, {0, 6, 100}, {0, 10, 110}, {1, 4, 120}, {1, 12, 120}, {1, 15, 60},
            {3, 0, 90}, {3, 2, 70}, {3, 4, 90}, {3, 6, 70}, {3, 8, 90}, {3, 10, 70}, {4, 14, 80}
        };
        int s;
        kit_builtin(&k, "acoustic");
        if (mix && hit) {
            for (s = 0; s < (int)(sizeof seq / sizeof seq[0]); s++) {
                int n = drum_render(&k.pad[seq[s].pad], rate, hit, rate / 2), at = seq[s].step * len / 16, i;
                for (i = 0; i < n && at + i < len; i++) {
                    int32_t v = mix[at + i] + hit[i] * seq[s].vel * 3 / (127 * 4);
                    mix[at + i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
                }
            }
            if (progress) progress("/CT/loops/break120.wav");
            if (write_mono("/CT/loops/break120.wav", mix, len, rate)) count++;
        }
        free(mix);
        free(hit);
    }
    return count;
}
