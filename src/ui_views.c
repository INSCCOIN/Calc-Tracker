/* ui_views.c - the other tracker views: drum pads, instrument editor, kit
 * editor, song/chains, performance, mixer, sampler and help.
 */
#include "ui.h"
#include "console.h"
#include "config.h"
#include "vfs.h"
#include "hal.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

/* ------------------------------------------------------------------ */
/* a generic list of parameters                                        */
/* ------------------------------------------------------------------ */

enum { PK_U8 = 0, PK_S8, PK_INT, PK_STR, PK_SEP };

typedef struct {
    const char *name;
    int kind;
    void *p;
    int lo, hi;
    const char *(*nm)(int);
    int size;                   /* PK_STR buffer size */
} Prm;

static int prm_get(const Prm *q)
{
    switch (q->kind) {
    case PK_U8: return *(uint8_t *)q->p;
    case PK_S8: return *(int8_t *)q->p;
    case PK_INT: return *(int *)q->p;
    }
    return 0;
}

static void prm_set(const Prm *q, int v)
{
    if (v < q->lo) v = q->lo;
    if (v > q->hi) v = q->hi;
    switch (q->kind) {
    case PK_U8: *(uint8_t *)q->p = (uint8_t)v; break;
    case PK_S8: *(int8_t *)q->p = (int8_t)v; break;
    case PK_INT: *(int *)q->p = v; break;
    }
}

static void prm_draw(const Prm *ps, int n, int sel, int *top, int x0, int width, int line0, int rows)
{
    int i;
    if (sel < *top) *top = sel;
    if (sel >= *top + rows) *top = sel - rows + 1;
    for (i = 0; i < rows; i++) {
        int l = line0 + i, idx = *top + i;
        const Prm *q;
        char val[40];
        if (idx >= n) break;
        q = &ps[idx];
        if (q->kind == PK_SEP) {
            scr_printf(l, x0, CA(COL_BAR, COL_BG), "%-*.*s", width, width, q->name);
            continue;
        }
        if (q->kind == PK_STR) snprintf(val, sizeof val, "%s", (char *)q->p);
        else if (q->nm) snprintf(val, sizeof val, "%s", q->nm(prm_get(q)));
        else snprintf(val, sizeof val, "%d", prm_get(q));
        scr_printf(l, x0, CA(COL_FG, COL_BG), "%-11.11s", q->name);
        scr_printf(l, x0 + 11, CA(idx == sel ? COL_BG : COL_INST, idx == sel ? COL_CURSOR : COL_BG), "%-9.9s", val);
        /* a bar for 0..127 values */
        if (q->kind != PK_STR && !q->nm && q->hi >= 100 && width > 22) {
            int span = q->hi - q->lo, w = width - 22, f = span ? (prm_get(q) - q->lo) * w / span : 0, b;
            for (b = 0; b < w; b++) scr_put(l, x0 + 21 + b, b < f ? 0xFE : 0xFA, CA(b < f ? COL_ACCENT : COL_DIM, COL_BG));
        }
    }
}

/* 1 if the key changed something */
static int prm_key(const Prm *ps, int n, int *sel, int k)
{
    const Prm *q;
    int step = 0;
    if (k == KEY_UP) { do { (*sel)--; } while (*sel > 0 && ps[*sel].kind == PK_SEP); if (*sel < 0) *sel = 0; if (ps[*sel].kind == PK_SEP) (*sel)++; return 0; }
    if (k == KEY_DOWN) { do { (*sel)++; } while (*sel < n - 1 && ps[*sel].kind == PK_SEP); if (*sel >= n) *sel = n - 1; return 0; }
    if (*sel < 0 || *sel >= n) return 0;
    q = &ps[*sel];
    if (q->kind == PK_STR) {
        if (k == '\n' || k == '\r' || k == KEY_RIGHT) {
            char b[64];
            snprintf(b, sizeof b, "%s", (char *)q->p);
            if (ui_prompt(q->name, b, q->size < (int)sizeof b ? q->size : (int)sizeof b)) { snprintf((char *)q->p, (size_t)q->size, "%s", b); return 1; }
        }
        return 0;
    }
    if (k == KEY_LEFT) step = -1;
    else if (k == KEY_RIGHT) step = 1;
    else if (k == KEY_SLEFT) step = -10;
    else if (k == KEY_SRIGHT) step = 10;
    else if (k == '\n' || k == '\r') {
        char b[16];
        snprintf(b, sizeof b, "%d", prm_get(q));
        if (ui_prompt(q->name, b, sizeof b)) { prm_set(q, atoi(b)); return 1; }
        return 0;
    }
    if (!step) return 0;
    prm_set(q, prm_get(q) + step);
    return 1;
}

/* ------------------------------------------------------------------ */
/* pads                                                                */
/* ------------------------------------------------------------------ */

static const char pad_keys[CT_PADS + 1] = "1234qwerasdfzxcv";

int pad_from_key(int k)
{
    const char *q;
    if (k >= 'A' && k <= 'Z') k += 32;
    q = k ? strchr(pad_keys, k) : 0;
    return q ? (int)(q - pad_keys) : -1;
}

static void hit_pad(int pad, int vel)
{
    U.pad_flash[pad] = 1;
    U.pad_flash_ms[pad] = hal_millis();
    eng_live_pad(pad, vel);
    /* live recording into the pattern at the playhead */
    if (g_rec) {
        Pattern *p = ui_pat();
        int t, target = -1, r;
        if (!p) return;
        for (t = 0; t < CT_TRACKS && target < 0; t++) {
            if (!ui_track_is_kit(t)) continue;
            for (r = 0; r < p->len; r++) if (p->c[r][t].note == 36 + pad + 1) { target = t; break; }
        }
        if (target < 0 && ui_track_is_kit(U.trk)) target = U.trk;
        for (t = 0; t < CT_TRACKS && target < 0; t++) if (ui_track_is_kit(t)) target = t;
        if (target < 0) return;
        r = g_seq.mode != PLAY_STOP ? (g_seq.row > 0 ? g_seq.row - 1 : 0) : U.row;
        if (g_seq.mode != PLAY_STOP && g_seq.pat != U.pat) return;
        if (r >= p->len) r = 0;
        p->c[r][target].note = (uint8_t)(36 + pad + 1);
        p->c[r][target].vel = (uint8_t)vel;
        ui_mark_dirty();
        if (g_seq.mode == PLAY_STOP && U.step) { U.row = (U.row + U.step) % p->len; }
    }
}

void view_pads_draw(void)
{
    int i, rows = scr_body_rows();
    int bh = rows >= 32 ? 7 : 6;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_printf(SCR_HEADER, 0, CA(COL_BAR, COL_BG), "DRUM MACHINE  kit: %-10s", g_song.kit.name);
    for (i = 0; i < rows; i++) scr_clear_line(SCR_BODY + i, CA(COL_FG, COL_BG));
    for (i = 0; i < CT_PADS; i++) {
        const Pad *p = &g_song.kit.pad[i];
        int col = (i % 4) * 10, l = SCR_BODY + (i / 4) * bh;
        int lit = U.pad_flash[i] && hal_millis() - U.pad_flash_ms[i] < 120;
        int a = lit ? CA(COL_BG, COL_ACCENT) : (i == U.pad ? CA(COL_BAR, COL_SEL) : CA(COL_FG, COL_SBG));
        int r, c;
        if (!lit) U.pad_flash[i] = 0;
        for (r = 0; r < bh - 1; r++) for (c = 0; c < 9; c++) scr_put(l + r, col + c, ' ', a);
        scr_printf(l, col + 1, a, "%c  %-3.3s", toupper((unsigned char)pad_keys[i]), p->name);
        scr_printf(l + 1, col + 1, a, "%-7.7s", p->path[0] && p->slot >= 0 ? "sample" : drum_model_name(p->model));
        {
            int w = p->level * 7 / 127, b;
            for (b = 0; b < 7; b++) scr_put(l + 2, col + 1 + b, b < w ? 0xFE : 0xFA, a);
        }
        if (bh > 4) scr_printf(l + 3, col + 1, a, "t%+d d%d", p->tune, p->decay);
        if (bh > 5) scr_printf(l + 4, col + 1, a, "%s", p->choke ? "choke" : "");
    }
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_printf(dl, 0, CA(COL_DIM, COL_BG), "%s  Shift = accent   Tab = next kit   k = edit pad   Space = rec",
                        g_rec ? "REC: hits go into the pattern" : "play the pads");
    }
    ui_keys_line("[1234 qwer asdf zxcv] Pads  [k] Kit editor  [Tab] Kit  [Enter] Play");
}

int view_pads_key(int k)
{
    int p = pad_from_key(k);
    if (p >= 0) { U.pad = p; hit_pad(p, (k >= 'A' && k <= 'Z') ? 127 : 100); return 1; }
    switch (k) {
    case '\t': {
        int i, n = kit_builtin_count();
        for (i = 0; i < n; i++) if (!strcmp(g_song.kit.name, kit_builtin_name(i))) break;
        i = (i + 1) % n;
        kit_builtin(&g_song.kit, kit_builtin_name(i));
        kit_load_samples(&g_song.kit);
        ui_mark_dirty();
        ui_msg("kit %s", g_song.kit.name);
        return 1;
    }
    case 'k': U.view = V_KIT; return 1;
    case ' ': g_rec = !g_rec; return 1;
    case KEY_LEFT: U.pad = (U.pad + 15) % 16; return 1;
    case KEY_RIGHT: U.pad = (U.pad + 1) % 16; return 1;
    case KEY_UP: U.pad = (U.pad + 12) % 16; return 1;
    case KEY_DOWN: U.pad = (U.pad + 4) % 16; return 1;
    case KEY_ESC: U.view = V_PATTERN; return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the instrument editor                                               */
/* ------------------------------------------------------------------ */

static const char *nm_type(int v) { return ct_type_name(v); }
static const char *nm_wave(int v) { return ct_wave_name(v); }
static const char *nm_ftype(int v) { return ct_ftype_name(v); }
static const char *nm_chord(int v) { return ct_chord_name(v); }
static const char *nm_arp(int v) { return ct_arp_name(v); }
static const char *nm_lfo(int v) { return ct_lfo_name(v); }
static const char *nm_onoff(int v) { return v ? "on" : "off"; }
static const char *nm_note(int v) { static char b[4]; return note_name(v + 1, b); }
static const char *nm_smp(int v)
{
    static char b[24];
    if (v >= 0 && v < CT_MAX_SAMPLES && g_samples[v].used) snprintf(b, sizeof b, "%d:%s", v, g_samples[v].name);
    else snprintf(b, sizeof b, "%d:(empty)", v);
    return b;
}
static const char *nm_ratio(int v) { static char b[8]; snprintf(b, sizeof b, "%d.%d", v / 2, (v & 1) * 5); return b; }
static const char *nm_pct(int v) { static char b[8]; snprintf(b, sizeof b, "%d%%", v); return b; }
static const char *nm_arprate(int v) { static char b[8]; snprintf(b, sizeof b, "%d/step", v); return b; }

static int inst_params(Inst *in, Prm *ps)
{
    int n = 0;
#define P(N_, K_, F_, L_, H_, X_) ps[n].name = N_; ps[n].kind = K_; ps[n].p = &in->F_; ps[n].lo = L_; ps[n].hi = H_; ps[n].nm = X_; ps[n].size = 0; n++
#define SEP(N_) ps[n].name = N_; ps[n].kind = PK_SEP; ps[n].p = 0; n++
    ps[n].name = "name"; ps[n].kind = PK_STR; ps[n].p = in->name; ps[n].size = sizeof in->name; ps[n].nm = 0; n++;
    P("type", PK_U8, type, 0, 2, nm_type);
    if (in->type == IT_KIT) { P("volume", PK_U8, vol, 0, 127, 0); return n; }
    SEP("-- oscillator ---------------");
    P("wave", PK_U8, wave, 0, W_COUNT - 1, nm_wave);
    P("pulse width", PK_U8, pw, 1, 127, 0);
    P("pwm rate", PK_U8, pwm_rate, 0, 127, 0);
    P("pwm depth", PK_U8, pwm_depth, 0, 127, 0);
    P("sub osc", PK_U8, sub, 0, 127, 0);
    P("unison", PK_U8, unison, 1, CT_UNISON, 0);
    P("detune", PK_U8, detune, 0, 100, 0);
    P("glide", PK_U8, glide, 0, 127, 0);
    P("fm ratio", PK_U8, fm_ratio, 1, 32, nm_ratio);
    P("fm index", PK_U8, fm_index, 0, 127, 0);
    P("fm decay", PK_U8, fm_dec, 0, 127, 0);
    SEP("-- filter -------------------");
    P("filter", PK_U8, ftype, 0, 3, nm_ftype);
    P("cutoff", PK_U8, cutoff, 0, 127, 0);
    P("resonance", PK_U8, res, 0, 127, 0);
    P("env amount", PK_S8, fenv, -64, 63, 0);
    P("env attack", PK_U8, fatk, 0, 127, 0);
    P("env decay", PK_U8, fdec, 0, 127, 0);
    P("drive", PK_U8, drive, 0, 127, 0);
    SEP("-- amp / lfo ----------------");
    P("attack", PK_U8, atk, 0, 127, 0);
    P("decay", PK_U8, dec, 0, 127, 0);
    P("sustain", PK_U8, sus, 0, 127, 0);
    P("release", PK_U8, rel, 0, 127, 0);
    P("lfo target", PK_U8, lfo_target, 0, LT_COUNT - 1, nm_lfo);
    P("lfo rate", PK_U8, lfo_rate, 0, 127, 0);
    P("lfo depth", PK_U8, lfo_depth, 0, 127, 0);
    SEP("-- chord / arp --------------");
    P("chord", PK_U8, chord, 0, CH_COUNT - 1, nm_chord);
    P("arp", PK_U8, arp, 0, ARP_COUNT - 1, nm_arp);
    P("arp rate", PK_U8, arp_rate, 1, 8, nm_arprate);
    P("arp gate", PK_U8, arp_gate, 5, 100, nm_pct);
    P("arp octaves", PK_U8, arp_oct, 1, 3, 0);
    SEP("-- mix ----------------------");
    P("volume", PK_U8, vol, 0, 127, 0);
    P("pan", PK_S8, pan, -64, 63, 0);
    P("transpose", PK_S8, transpose, -48, 48, 0);
    P("fine", PK_S8, fine, -50, 50, 0);
    P("bitcrush", PK_U8, crush, 0, 15, 0);
    P("downsample", PK_U8, downsample, 0, 32, 0);
    P("delay send", PK_U8, delay_send, 0, 127, 0);
    if (in->type == IT_SAMPLE) {
        SEP("-- sample -------------------");
        P("sample", PK_U8, sample, 0, CT_MAX_SAMPLES - 1, nm_smp);
        P("root note", PK_U8, root, 0, 127, nm_note);
        P("loop", PK_U8, loop, 0, 1, nm_onoff);
    }
#undef P
#undef SEP
    return n;
}

static Prm iprm[64];
static int itop;

void view_inst_draw(void)
{
    Inst *in = &g_song.inst[U.inst - 1];
    int n = inst_params(in, iprm), rows = scr_body_rows(), i;
    if (U.iparam >= n) U.iparam = n - 1;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_printf(SCR_HEADER, 0, CA(COL_BAR, COL_BG), "INSTRUMENT %02d  %-10s %s", U.inst, in->name, ct_type_name(in->type));
    for (i = 0; i < rows; i++) scr_clear_line(SCR_BODY + i, CA(COL_FG, COL_BG));
    prm_draw(iprm, n, U.iparam, &itop, 0, 40, SCR_BODY, rows);
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_text(dl, 0, "a-g play (A-G sharp)  [ ] octave  </> instrument  p preset", CA(COL_DIM, COL_BG));
    }
    ui_keys_line("[Up/Dn] Param  [L/R] Change  [Shift+L/R] x10  [Esc] Back");
}

int view_inst_key(int k)
{
    Inst *in = &g_song.inst[U.inst - 1];
    int n = inst_params(in, iprm);
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};
    if (k >= 'a' && k <= 'g') { eng_live_note(U.trk, 12 * (U.octave + 1) + base[k - 'a'] + 1, 100, U.inst); return 1; }
    if (k >= 'A' && k <= 'G') { eng_live_note(U.trk, 12 * (U.octave + 1) + base[k - 'A'] + 2, 100, U.inst); return 1; }
    switch (k) {
    case '<': case KEY_PGUP: U.inst = U.inst > 1 ? U.inst - 1 : CT_MAX_INST; return 1;
    case '>': case KEY_PGDN: U.inst = U.inst < CT_MAX_INST ? U.inst + 1 : 1; return 1;
    case '[': if (U.octave > 0) U.octave--; return 1;
    case ']': if (U.octave < 8) U.octave++; return 1;
    case KEY_ESC: U.view = V_PATTERN; return 1;
    case 'p': {
        char b[16] = "";
        char lab[96];
        int i, pos = 0;
        pos = snprintf(lab, sizeof lab, "preset:");
        for (i = 0; i < inst_preset_count() && pos < (int)sizeof lab - 10; i++) pos += snprintf(lab + pos, sizeof lab - (size_t)pos, " %s", inst_preset_name(i));
        ui_msg("%s", lab);
        if (ui_prompt("Preset name:", b, sizeof b)) {
            for (i = 0; i < inst_preset_count(); i++) if (!strcmp(b, inst_preset_name(i))) break;
            if (i < inst_preset_count()) { inst_default(in, i); ui_mark_dirty(); ui_msg("preset %s", b); }
            else ui_msg("no preset '%s'", b);
        }
        return 1;
    }
    case 'k': if (in->type == IT_KIT) U.view = V_KIT; return 1;
    }
    if (prm_key(iprm, n, &U.iparam, k)) {
        ui_mark_dirty();
        if (in->type == IT_KIT && U.view == V_INST) { /* stays */ }
        return 1;
    }
    return k == KEY_UP || k == KEY_DOWN;
}

/* ------------------------------------------------------------------ */
/* the kit editor                                                      */
/* ------------------------------------------------------------------ */

static const char *nm_model(int v) { return drum_model_name(v); }
static const char *nm_pwave(int v) { static const char *w[3] = {"sine", "tri", "square"}; return w[v % 3]; }

static int pad_params(Pad *p, Prm *ps)
{
    int n = 0;
#define P(N_, K_, F_, L_, H_, X_) ps[n].name = N_; ps[n].kind = K_; ps[n].p = &p->F_; ps[n].lo = L_; ps[n].hi = H_; ps[n].nm = X_; ps[n].size = 0; n++
    ps[n].name = "name"; ps[n].kind = PK_STR; ps[n].p = p->name; ps[n].size = sizeof p->name; ps[n].nm = 0; n++;
    P("model", PK_U8, model, 0, DM_COUNT - 1, nm_model);
    P("tune", PK_S8, tune, -24, 24, 0);
    P("decay", PK_U8, decay, 0, 127, 0);
    P("tone", PK_U8, tone, 0, 127, 0);
    P("level", PK_U8, level, 0, 127, 0);
    P("pan", PK_S8, pan, -64, 63, 0);
    P("choke grp", PK_U8, choke, 0, 4, 0);
    P("bitcrush", PK_U8, crush, 0, 15, 0);
    P("tone wave", PK_U8, wave, 0, 2, nm_pwave);
    P("room", PK_U8, room, 0, 127, 0);
    ps[n].name = "sample"; ps[n].kind = PK_STR; ps[n].p = p->path; ps[n].size = sizeof p->path; ps[n].nm = 0; n++;
#undef P
    return n;
}

static Prm kprm[16];
static int ktop;

void view_kit_draw(void)
{
    Pad *pd = &g_song.kit.pad[U.pad];
    int n = pad_params(pd, kprm), rows = scr_body_rows(), i;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_printf(SCR_HEADER, 0, CA(COL_BAR, COL_BG), "KIT EDITOR  %-10s pad %d", g_song.kit.name, U.pad + 1);
    for (i = 0; i < rows; i++) scr_clear_line(SCR_BODY + i, CA(COL_FG, COL_BG));
    for (i = 0; i < CT_PADS && i < rows; i++) {
        const Pad *p = &g_song.kit.pad[i];
        int a = i == U.pad ? CA(COL_BG, COL_ACCENT) : CA(COL_FG, COL_BG);
        scr_printf(SCR_BODY + i, 0, a, "%c %-3.3s", toupper((unsigned char)pad_keys[i]), p->name);
        if (p->path[0]) scr_put(SCR_BODY + i, 6, p->slot >= 0 ? 0xFE : '?', CA(COL_INST, COL_BG));
    }
    prm_draw(kprm, n, U.kparam, &ktop, 8, 32, SCR_BODY, rows);
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else if (pd->path[0]) scr_printf(dl, 0, CA(pd->slot >= 0 ? COL_INST : COL_REC, COL_BG), "%s %.50s", pd->slot >= 0 ? "loaded" : "missing", pd->path);
        else scr_text(dl, 0, "pad keys play + select   PgUp/PgDn pad   Enter on sample: path", CA(COL_DIM, COL_BG));
    }
    ui_keys_line("[Ctrl+S] Save kit  [Ctrl+O] Load kit  [Tab] Built-in  [Esc] Back");
}

int view_kit_key(int k)
{
    Pad *pd = &g_song.kit.pad[U.pad];
    int n = pad_params(pd, kprm), p = pad_from_key(k);
    if (p >= 0) { U.pad = p; eng_live_pad(p, 110); return 1; }
    switch (k) {
    case KEY_PGUP: U.pad = (U.pad + 15) % 16; eng_live_pad(U.pad, 110); return 1;
    case KEY_PGDN: U.pad = (U.pad + 1) % 16; eng_live_pad(U.pad, 110); return 1;
    case ' ': eng_live_pad(U.pad, 110); return 1;
    case KEY_ESC: U.view = V_PADS; return 1;
    case '\t': {
        int i, nk = kit_builtin_count();
        for (i = 0; i < nk; i++) if (!strcmp(g_song.kit.name, kit_builtin_name(i))) break;
        i = (i + 1) % nk;
        kit_builtin(&g_song.kit, kit_builtin_name(i));
        kit_load_samples(&g_song.kit);
        ui_mark_dirty();
        return 1;
    }
    case KEY_CTRL('s'): {
        char b[32], path[VFS_PATH];
        snprintf(b, sizeof b, "%s", g_song.kit.name);
        if (!vfs_mounted()) { ui_msg("no SD card"); return 1; }
        if (ui_prompt("Save kit as:", b, sizeof b) && b[0]) {
            vfs_mkdir("/CT"); vfs_mkdir(g_conf.kit_dir);
            snprintf(g_song.kit.name, sizeof g_song.kit.name, "%s", b);
            snprintf(path, sizeof path, "%s/%s.kit", g_conf.kit_dir, b);
            if (kitfile_save(&g_song.kit, path)) ui_msg("saved %s", path); else ui_msg("save failed");
        }
        return 1;
    }
    case KEY_CTRL('o'): {
        char path[VFS_PATH], err[80];
        if (ui_browse(g_conf.kit_dir, "kit", path, sizeof path, "Kit")) {
            if (kitfile_load(&g_song.kit, path, err, sizeof err)) { kit_load_samples(&g_song.kit); ui_msg("loaded %s", path); ui_mark_dirty(); }
            else ui_msg("%s", err);
        }
        return 1;
    }
    }
    if (prm_key(kprm, n, &U.kparam, k)) {
        ui_mark_dirty();
        if (U.kparam == n - 1) kit_load_samples(&g_song.kit);   /* the sample path changed */
        eng_live_pad(U.pad, 110);
        return 1;
    }
    return k == KEY_UP || k == KEY_DOWN;
}

/* ------------------------------------------------------------------ */
/* song: the order (chains) and the chain being edited                 */
/* ------------------------------------------------------------------ */

static int chain_field;

void view_song_draw(void)
{
    int rows = scr_body_rows(), i, ch;
    static int otop, ctop;
    int playing = g_seq.mode == PLAY_SONG;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_text(SCR_HEADER, 0, "ORDER", U.song_col == 0 ? CA(COL_BAR, COL_BG) : CA(COL_FG, COL_BG));
    ch = g_song.order[U.order_row];
    if (ch < 0) ch = U.chain_sel;
    else U.chain_sel = ch;
    scr_printf(SCR_HEADER, 12, U.song_col == 1 ? CA(COL_BAR, COL_BG) : CA(COL_FG, COL_BG), "CHAIN %02d  pat  tr  rep", ch);
    if (U.order_row < otop) otop = U.order_row;
    if (U.order_row >= otop + rows) otop = U.order_row - rows + 1;
    if (U.chain_row < ctop) ctop = U.chain_row;
    if (U.chain_row >= ctop + rows) ctop = U.chain_row - rows + 1;
    for (i = 0; i < rows; i++) {
        int l = SCR_BODY + i, o = otop + i, c = ctop + i;
        scr_clear_line(l, CA(COL_FG, COL_BG));
        if (o < CT_ORDER_LEN) {
            int a = CA(COL_DIM, COL_BG);
            scr_printf(l, 0, a, "%02d", o);
            if (g_song.order[o] >= 0) scr_printf(l, 3, CA(COL_INST, COL_BG), "C%02d", g_song.order[o]);
            else scr_text(l, 3, "---", CA(COL_DIM, COL_BG));
            if (playing && g_seq.order_pos == o) scr_put(l, 7, 0x10, CA(COL_PLAY, COL_BG));
            if (U.song_col == 0 && o == U.order_row) scr_attr(l, 3, 3, CA(COL_BG, COL_CURSOR));
        }
        if (c < CT_CHAIN_LEN && ch >= 0 && ch < CT_MAX_CHAIN) {
            const ChainEntry *e = &g_song.chain[ch].e[c];
            scr_printf(l, 12, CA(COL_DIM, COL_BG), "%02d", c);
            if (e->used) {
                scr_printf(l, 22, CA(g_song.pat[e->pat] ? COL_NOTE : COL_REC, COL_BG), "P%02d", e->pat);
                scr_printf(l, 27, CA(COL_FX, COL_BG), "%+3d", e->transpose);
                scr_printf(l, 32, CA(COL_FG, COL_BG), "x%d", e->repeat ? e->repeat : 1);
            } else scr_text(l, 22, "---", CA(COL_DIM, COL_BG));
            if (playing && g_seq.order_pos == U.order_row && g_seq.chain_pos == c) scr_put(l, 20, 0x10, CA(COL_PLAY, COL_BG));
            if (U.song_col == 1 && c == U.chain_row) {
                static const int fx[3] = {22, 27, 32};
                static const int fw[3] = {3, 3, 3};
                scr_attr(l, fx[chain_field % 3], fw[0], CA(COL_BG, COL_CURSOR));
                (void)fw;
            }
        }
    }
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_printf(dl, 0, CA(COL_DIM, COL_BG), "song: %u steps  digits set  +/- transpose  x repeat  Del clear",
                        (unsigned)song_steps(&g_song));
    }
    ui_keys_line("[L/R] Order/Chain  [Tab] Field  [Enter] Play from here  [Esc] Back");
}

int view_song_key(int k)
{
    int ch = g_song.order[U.order_row] >= 0 ? g_song.order[U.order_row] : U.chain_sel;
    ChainEntry *e = (ch >= 0 && ch < CT_MAX_CHAIN) ? &g_song.chain[ch].e[U.chain_row] : 0;
    switch (k) {
    case KEY_LEFT: U.song_col = 0; return 1;
    case KEY_RIGHT: U.song_col = 1; return 1;
    case KEY_UP:
        if (U.song_col == 0) { if (U.order_row > 0) U.order_row--; U.chain_row = 0; }
        else if (U.chain_row > 0) U.chain_row--;
        return 1;
    case KEY_DOWN:
        if (U.song_col == 0) { if (U.order_row < CT_ORDER_LEN - 1) U.order_row++; U.chain_row = 0; }
        else if (U.chain_row < CT_CHAIN_LEN - 1) U.chain_row++;
        return 1;
    case '\t': chain_field = (chain_field + 1) % 3; return 1;
    case '\n': case '\r':
        if (g_seq.mode != PLAY_STOP) eng_stop();
        else { if (!audio_running()) audio_start(); eng_play(PLAY_SONG, U.order_row, 0); }
        return 1;
    case KEY_ESC: U.view = V_PATTERN; return 1;
    case KEY_DEL: case '.':
        if (U.song_col == 0) { int i; for (i = U.order_row; i < CT_ORDER_LEN - 1; i++) g_song.order[i] = g_song.order[i + 1]; g_song.order[CT_ORDER_LEN - 1] = -1; }
        else if (e) memset(e, 0, sizeof *e);
        ui_mark_dirty();
        return 1;
    case KEY_INS:
        if (U.song_col == 0) { int i; for (i = CT_ORDER_LEN - 1; i > U.order_row; i--) g_song.order[i] = g_song.order[i - 1]; g_song.order[U.order_row] = (int8_t)U.chain_sel; ui_mark_dirty(); }
        return 1;
    case '+': if (e && e->used) { e->transpose++; ui_mark_dirty(); } return 1;
    case '-': if (e && e->used) { e->transpose--; ui_mark_dirty(); } return 1;
    case 'x': if (e && e->used) { e->repeat = (uint8_t)(e->repeat >= 16 ? 1 : e->repeat + 1); ui_mark_dirty(); } return 1;
    case 'e': if (e && e->used) { U.pat = e->pat; U.view = V_PATTERN; } return 1;
    }
    if (k >= '0' && k <= '9') {
        int d = k - '0';
        if (U.song_col == 0) {
            int v = g_song.order[U.order_row];
            v = (v < 0 ? 0 : v % 10) * 10 + d;
            if (v >= CT_MAX_CHAIN) v = d;
            /* the order may not have gaps */
            while (U.order_row > 0 && g_song.order[U.order_row - 1] < 0) U.order_row--;
            g_song.order[U.order_row] = (int8_t)v;
        } else if (e) {
            if (!e->used) { memset(e, 0, sizeof *e); e->used = 1; e->repeat = 1; }
            if (chain_field == 0) {
                int v = (e->pat % 10) * 10 + d;
                if (v >= CT_MAX_PAT) v = d;
                e->pat = (uint8_t)v;
                song_pat(&g_song, v);
            } else if (chain_field == 1) e->transpose = (int8_t)((e->transpose % 10) * 10 + d);
            else e->repeat = (uint8_t)(d ? d : 1);
        }
        ui_mark_dirty();
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* performance                                                         */
/* ------------------------------------------------------------------ */

static const char scene_keys[CT_SCENES + 1] = "zxcvbnm,";
static const char scene_store[CT_SCENES + 1] = "ZXCVBNM<";
static const char solo_keys[CT_TRACKS + 1] = "!@#$%^&*";

void view_perf_draw(void)
{
    int rows = scr_body_rows(), i, t;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_text(SCR_HEADER, 0, "PERFORMANCE   1-8 mute  shift solo", CA(COL_BAR, COL_BG));
    for (i = 0; i < rows; i++) scr_clear_line(SCR_BODY + i, CA(COL_FG, COL_BG));
    for (t = 0; t < CT_TRACKS; t++) {
        int l = SCR_BODY + t;
        const Track *T = &g_song.track[t];
        int lv = g_seq.track_level[t] * 20 / 16000, b;
        if (lv > 20) lv = 20;
        scr_printf(l, 0, T->mute ? CA(COL_DIM, COL_BG) : CA(COL_FG, COL_BG), "%d %-8.8s", t + 1, T->name);
        scr_text(l, 11, T->mute ? "M" : "-", T->mute ? CA(COL_BG, COL_REC) : CA(COL_DIM, COL_BG));
        scr_text(l, 13, T->solo ? "S" : "-", T->solo ? CA(COL_BG, COL_INST) : CA(COL_DIM, COL_BG));
        for (b = 0; b < 20; b++) scr_put(l, 16 + b, b < lv ? 0xDB : 0xFA, CA(b >= 16 ? COL_REC : b >= 12 ? COL_BAR : COL_INST, COL_BG));
    }
    /* patterns */
    scr_text(SCR_BODY + 9, 0, "PATTERNS (Enter queue, Space jump)", CA(COL_BAR, COL_BG));
    for (i = 0; i < CT_MAX_PAT; i++) {
        int l = SCR_BODY + 10 + i / 8, x = (i % 8) * 5;
        int a = g_song.pat[i] ? CA(COL_NOTE, COL_BG) : CA(COL_DIM, COL_BG);
        uint32_t q;
        int queued = 0;
        for (q = g_seq.qhead; q != g_seq.qtail; q++) if ((g_seq.queue[q & 15] & 0xFF) == i) queued = 1;
        if (l >= SCR_BODY + rows) break;
        if (g_seq.mode != PLAY_STOP && g_seq.pat == i) a = CA(COL_BG, COL_PLAY);
        else if (queued) a = CA(COL_BG, COL_FX);
        if (i == U.perf_pat) a = CA(COL_BG, COL_CURSOR);
        scr_printf(l, x, a, " %02d ", i);
    }
    if (rows > 19) {
        int l = SCR_BODY + 19;
        scr_text(l, 0, "SCENES z x c v b n m ,  (shift = store)", CA(COL_BAR, COL_BG));
        for (i = 0; i < CT_SCENES; i++) {
            const Scene *s = &g_song.scene[i];
            if (s->used) scr_printf(l + 1, i * 5, CA(COL_ACCENT, COL_BG), "%c:%02d", scene_keys[i], s->pat);
            else scr_printf(l + 1, i * 5, CA(COL_DIM, COL_BG), "%c:--", scene_keys[i]);
        }
    }
    if (rows > 23) {
        static const char *ls[4] = {"idle", "armed (next bar)", "recording", "looping"};
        scr_printf(SCR_BODY + 22, 0, CA(COL_FG, COL_BG), "LOOPER: %s", ls[looper_state() & 3]);
        scr_text(SCR_BODY + 23, 0, "l arm 1 bar  L 2 bars  r resample  k clear", CA(COL_DIM, COL_BG));
    }
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_printf(dl, 0, CA(COL_DIM, COL_BG), "playing %02d  bar %d  queue %d  %s", g_seq.pat, g_seq.bar,
                        (int)(g_seq.qtail - g_seq.qhead), g_seq.fill ? "FILL next bar" : "");
    }
    ui_keys_line("[f] Fill  [Enter] Queue  [Space] Jump  [l] Loop  [F5] Song  [Esc] Back");
}

int view_perf_key(int k)
{
    const char *q;
    int i;
    if (k >= '1' && k <= '8') { g_song.track[k - '1'].mute ^= 1; return 1; }
    if (k && (q = strchr(solo_keys, k)) != 0) { g_song.track[q - solo_keys].solo ^= 1; return 1; }
    if (k && (q = strchr(scene_keys, k)) != 0) {
        int s = (int)(q - scene_keys);
        if (!g_song.scene[s].used) { ui_msg("scene %d is empty (Shift+%c stores)", s + 1, toupper(k)); return 1; }
        if (g_seq.mode == PLAY_STOP) {
            for (i = 0; i < CT_TRACKS; i++) g_song.track[i].mute = (g_song.scene[s].mutes >> i) & 1;
            U.pat = g_song.scene[s].pat;
            ui_play_toggle(PLAY_PATTERN);
        } else eng_queue_pattern(g_song.scene[s].pat | ((s + 1) << 8));
        ui_msg("scene %d", s + 1);
        return 1;
    }
    if (k && (q = strchr(scene_store, k)) != 0) {
        int s = (int)(q - scene_store);
        Scene *sc = &g_song.scene[s];
        sc->used = 1;
        sc->pat = (uint8_t)(g_seq.mode != PLAY_STOP ? g_seq.pat : U.perf_pat);
        sc->mutes = 0;
        for (i = 0; i < CT_TRACKS; i++) if (g_song.track[i].mute) sc->mutes |= (uint8_t)(1 << i);
        ui_mark_dirty();
        ui_msg("stored scene %d: pattern %02d", s + 1, sc->pat);
        return 1;
    }
    switch (k) {
    case KEY_LEFT: if (U.perf_pat > 0) U.perf_pat--; return 1;
    case KEY_RIGHT: if (U.perf_pat < CT_MAX_PAT - 1) U.perf_pat++; return 1;
    case KEY_UP: if (U.perf_pat >= 8) U.perf_pat -= 8; return 1;
    case KEY_DOWN: if (U.perf_pat < CT_MAX_PAT - 8) U.perf_pat += 8; return 1;
    case '\n': case '\r':
        if (!g_song.pat[U.perf_pat]) song_pat(&g_song, U.perf_pat);
        if (g_seq.mode == PLAY_STOP) { U.pat = U.perf_pat; ui_play_toggle(PLAY_PATTERN); }
        else { eng_queue_pattern(U.perf_pat); ui_msg("queued %02d", U.perf_pat); }
        return 1;
    case ' ':
        if (!g_song.pat[U.perf_pat]) return 1;
        if (!audio_running()) audio_start();
        U.pat = U.perf_pat;
        eng_play(PLAY_PATTERN, U.perf_pat, 0);
        return 1;
    case 'f': eng_fill_next(); ui_msg("fill on the next bar"); return 1;
    case 'l': case 'L': {
        int bars = looper_arm(k == 'L' ? 2 : 1);
        if (bars) ui_msg("looper armed: %d bar%s", bars, bars > 1 ? "s" : "");
        else ui_msg("looper: %s", smp_error());
        if (g_seq.mode == PLAY_STOP) ui_play_toggle(PLAY_PATTERN);
        return 1;
    }
    case 'r': {
        char nm[24];
        int s;
        snprintf(nm, sizeof nm, "resample%02d", (int)(hal_millis() / 1000 % 100));
        s = looper_to_sample(nm);
        if (s >= 0) ui_msg("loop saved as sample %d (%s)", s, nm); else ui_msg("nothing looping");
        return 1;
    }
    case 'k': looper_clear(); ui_msg("looper cleared"); return 1;
    case KEY_ESC: U.view = V_PATTERN; return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* mixer and master effects                                            */
/* ------------------------------------------------------------------ */

static const char *nm_groove(int v) { return ct_groove_name(v); }
static const char *nm_scale(int v)
{
    switch (v) { case 2: return "1/8"; case 3: return "1/8T"; case 4: return "1/16"; case 6: return "1/16T"; case 8: return "1/32"; }
    { static char b[8]; snprintf(b, sizeof b, "%d/beat", v); return b; }
}
static const char *nm_comp(int v) { static char b[8]; if (v >= 127) return "off"; snprintf(b, sizeof b, "%d", v); return b; }

static int mix_track = 0;

static int mix_params(Prm *ps)
{
    int n = 0;
    Track *T = &g_song.track[mix_track];
#define Q(N_, K_, F_, L_, H_, X_) ps[n].name = N_; ps[n].kind = K_; ps[n].p = F_; ps[n].lo = L_; ps[n].hi = H_; ps[n].nm = X_; ps[n].size = 0; n++
    ps[n].name = "-- track (Tab: next) -------"; ps[n].kind = PK_SEP; n++;
    ps[n].name = "name"; ps[n].kind = PK_STR; ps[n].p = T->name; ps[n].size = sizeof T->name; ps[n].nm = 0; n++;
    Q("instrument", PK_U8, &T->inst, 1, CT_MAX_INST, 0);
    Q("volume", PK_U8, &T->vol, 0, 127, 0);
    Q("pan", PK_S8, &T->pan, -64, 63, 0);
    Q("delay send", PK_U8, &T->delay_send, 0, 127, 0);
    Q("bitcrush", PK_U8, &T->crush, 0, 15, 0);
    Q("downsample", PK_U8, &T->downsample, 0, 32, 0);
    Q("mute", PK_U8, &T->mute, 0, 1, nm_onoff);
    Q("solo", PK_U8, &T->solo, 0, 1, nm_onoff);
    ps[n].name = "-- song / groove -----------"; ps[n].kind = PK_SEP; n++;
    Q("bpm", PK_INT, &g_song.bpm, 20, 400, 0);
    Q("swing", PK_INT, &g_song.swing, 0, 100, 0);
    Q("groove", PK_INT, &g_song.groove, 0, GR_COUNT - 1, nm_groove);
    Q("step size", PK_INT, &g_song.steps_per_beat, 1, 8, nm_scale);
    Q("transpose", PK_INT, &g_song.transpose, -24, 24, 0);
    ps[n].name = "-- master ------------------"; ps[n].kind = PK_SEP; n++;
    Q("volume", PK_INT, &g_song.master_vol, 0, 127, 0);
    Q("delay time", PK_INT, &g_song.delay_time, 1, 16, 0);
    Q("delay fdbk", PK_INT, &g_song.delay_fb, 0, 120, 0);
    Q("delay mix", PK_INT, &g_song.delay_mix, 0, 127, 0);
    Q("comp thresh", PK_INT, &g_song.comp_thresh, 0, 127, nm_comp);
    Q("comp ratio", PK_INT, &g_song.comp_ratio, 1, 20, 0);
    Q("soft clip", PK_INT, &g_song.clip, 0, 127, 0);
    Q("bitcrush", PK_INT, &g_song.crush, 0, 15, 0);
    Q("downsample", PK_INT, &g_song.downsample, 0, 32, 0);
#undef Q
    return n;
}

static Prm mprm[32];
static int mtop;

void view_mix_draw(void)
{
    int n = mix_params(mprm), rows = scr_body_rows(), i, t;
    if (U.mix_param < 1) U.mix_param = 1;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    for (t = 0; t < CT_TRACKS; t++) {
        int lv = g_seq.track_level[t] * 4 / 16000;
        scr_printf(SCR_HEADER, t * 5, t == mix_track ? CA(COL_BG, COL_BAR) : CA(COL_FG, COL_BG), "%d", t + 1);
        for (i = 0; i < 4; i++) scr_put(SCR_HEADER, t * 5 + 1 + i, i < lv ? 0xDB : 0xFA, CA(i >= 3 ? COL_REC : COL_INST, COL_BG));
    }
    for (i = 0; i < rows; i++) scr_clear_line(SCR_BODY + i, CA(COL_FG, COL_BG));
    prm_draw(mprm, n, U.mix_param, &mtop, 0, 40, SCR_BODY, rows);
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_printf(dl, 0, CA(COL_DIM, COL_BG), "track %d %s   master peak %d%%%s", mix_track + 1, g_song.track[mix_track].name,
                        (int)(g_seq.level_l * 100 / 32768), g_seq.clipped ? "  CLIP" : "");
        g_seq.clipped = 0;
    }
    ui_keys_line("[Tab] Track  [Up/Dn] Param  [L/R] Change  [Shift+L/R] x10  [Esc] Back");
}

int view_mix_key(int k)
{
    int n = mix_params(mprm);
    if (k == '\t') { mix_track = (mix_track + 1) % CT_TRACKS; return 1; }
    if (k >= '1' && k <= '8') { mix_track = k - '1'; return 1; }
    if (k == KEY_ESC) { U.view = V_PATTERN; return 1; }
    if (prm_key(mprm, n, &U.mix_param, k)) {
        ui_mark_dirty();
        if (g_song.groove == GR_TRIPLET) g_song.steps_per_beat = 3;
        return 1;
    }
    return k == KEY_UP || k == KEY_DOWN;
}

/* ------------------------------------------------------------------ */
/* sampler                                                             */
/* ------------------------------------------------------------------ */

static char last_src[48];

static int used_slots(int *list)
{
    int i, n = 0;
    for (i = 0; i < CT_MAX_SAMPLES; i++) if (g_samples[i].used) list[n++] = i;
    return n;
}

void view_sampler_draw(void)
{
    int list[CT_MAX_SAMPLES], n = used_slots(list), rows = scr_body_rows(), i;
    static int top;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_printf(SCR_HEADER, 0, CA(COL_BAR, COL_BG), "SAMPLER  pool %dK/%dK free", smp_pool_free() / 1024, smp_pool_size() / 1024);
    if (U.smp_row >= n) U.smp_row = n ? n - 1 : 0;
    if (U.smp_row < top) top = U.smp_row;
    if (U.smp_row >= top + rows - 3) top = U.smp_row - (rows - 3) + 1;
    for (i = 0; i < rows; i++) scr_clear_line(SCR_BODY + i, CA(COL_FG, COL_BG));
    if (!n) scr_text(SCR_BODY, 1, "no samples: o = import a WAV / loop", CA(COL_DIM, COL_BG));
    for (i = 0; i < rows - 3 && top + i < n; i++) {
        const Sample *s = &g_samples[list[top + i]];
        int l = SCR_BODY + i;
        scr_printf(l, 0, CA(COL_FG, COL_BG), "%02d %-17.17s %5.2fs %5d", list[top + i], s->name,
                   (double)s->len / (s->rate ? s->rate : 1), (int)s->rate);
        if (top + i == U.smp_row) scr_invert(l, 0, 40);
    }
    {
        static const char *ls[4] = {"idle", "armed", "recording", "looping"};
        int l = SCR_BODY + rows - 2;
        scr_printf(l, 0, CA(COL_ACCENT, COL_BG), "looper: %-9s  l arm  R resample  k clear", ls[looper_state() & 3]);
        scr_text(l + 1, 0, "b bounce pattern -> sample instrument", CA(COL_DIM, COL_BG));
    }
    {
        int dl = scr_line_detail();
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 3000) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_text(dl, 0, "s slice>pads  t stretch  r reverse  n normalize  w write  x delete", CA(COL_DIM, COL_BG));
    }
    ui_keys_line("[o] Import  [Space] Play  [i] To inst  [s] Slice  [t] Stretch  [Esc]");
}

int view_sampler_key(int k)
{
    int list[CT_MAX_SAMPLES], n = used_slots(list);
    int slot = n ? list[U.smp_row < n ? U.smp_row : n - 1] : -1;
    switch (k) {
    case KEY_UP: if (U.smp_row > 0) U.smp_row--; return 1;
    case KEY_DOWN: if (U.smp_row < n - 1) U.smp_row++; return 1;
    case ' ': case '\n': case '\r': if (slot >= 0) eng_preview_sample(slot, 60); return 1;
    case KEY_ESC: U.view = V_PATTERN; return 1;
    case 'o': {
        char path[VFS_PATH];
        if (!vfs_mounted()) { ui_msg("no SD card"); return 1; }
        if (ui_browse(g_conf.loop_dir, "wav", path, sizeof path, "Import")) {
            int s = smp_load_wav(path, smp_pool_size() < 128 * 1024 ? 11025 : eng_rate());
            if (s >= 0) { snprintf(last_src, sizeof last_src, "%s", path); ui_msg("loaded %s into slot %d", vfs_basename(path), s); }
            else ui_msg("%s", smp_error());
        }
        return 1;
    }
    case 's': {
        char b[8] = "8";
        int made, i, nsl;
        if (slot < 0) return 1;
        if (!ui_prompt("Slices (0 = auto, 1-16):", b, sizeof b)) return 1;
        nsl = atoi(b);
        made = smp_slice(slot, nsl, 0, &g_song.kit);
        for (i = 0; i < made && last_src[0]; i++) {
            char tmp[48];
            snprintf(tmp, sizeof tmp, "%.36s#%d/%d", last_src, i + 1, nsl);
            snprintf(g_song.kit.pad[i].path, sizeof g_song.kit.pad[i].path, "%s", tmp);
        }
        snprintf(g_song.kit.name, sizeof g_song.kit.name, "sliced");
        ui_mark_dirty();
        ui_msg("%d slices on pads 1-%d (F3 to play)", made, made);
        return 1;
    }
    case 't': {
        char b[8] = "150";
        int s;
        if (slot < 0) return 1;
        if (!ui_prompt("Stretch to % of length (25-400):", b, sizeof b)) return 1;
        s = smp_stretch(slot, atoi(b));
        if (s >= 0) ui_msg("stretched into slot %d", s); else ui_msg("%s", smp_error());
        return 1;
    }
    case 'r': if (slot >= 0) { smp_reverse(slot); ui_msg("reversed"); } return 1;
    case 'n': if (slot >= 0) { smp_normalize(slot); ui_msg("normalized"); } return 1;
    case 'x': if (slot >= 0 && ui_confirm("Delete this sample?")) { eng_kill_all(); smp_free(slot); } return 1;
    case 'w': {
        char b[40], path[VFS_PATH];
        if (slot < 0 || !vfs_mounted()) return 1;
        snprintf(b, sizeof b, "%s", g_samples[slot].name);
        {
            char *d = strrchr(b, '.');
            if (d) *d = 0;
        }
        if (!ui_prompt("Write WAV as:", b, sizeof b)) return 1;
        vfs_mkdir(g_conf.sample_dir);
        snprintf(path, sizeof path, "%s/%s.wav", g_conf.sample_dir, b);
        ui_msg(smp_save_wav(slot, path, g_conf.export_bits == 8 ? 8 : 16) ? "wrote %s" : "write failed: %s", path);
        return 1;
    }
    case 'i': {
        int i;
        if (slot < 0) return 1;
        for (i = 13; i < CT_MAX_INST; i++) if (g_song.inst[i].type == IT_SAMPLE && (g_song.inst[i].sample == slot || !g_song.inst[i].sample_path[0])) break;
        if (i >= CT_MAX_INST) i = CT_MAX_INST - 1;
        inst_default(&g_song.inst[i], 11);
        g_song.inst[i].sample = (uint8_t)slot;
        snprintf(g_song.inst[i].name, sizeof g_song.inst[i].name, "%.11s", g_samples[slot].name);
        if (last_src[0] && strstr(last_src, g_samples[slot].name)) snprintf(g_song.inst[i].sample_path, sizeof g_song.inst[i].sample_path, "%s", last_src);
        g_song.track[U.trk].inst = (uint8_t)(i + 1);
        ui_mark_dirty();
        ui_msg("sample %d -> instrument %d on track %d (C-4 = original pitch)", slot, i + 1, U.trk + 1);
        return 1;
    }
    case 'l': {
        char b[4] = "1";
        int bars;
        if (!ui_prompt("Loop bars (1-8):", b, sizeof b)) return 1;
        bars = looper_arm(atoi(b));
        if (bars) ui_msg("armed for %d bar(s): recording starts on the next bar", bars);
        else ui_msg("%s", smp_error());
        if (g_seq.mode == PLAY_STOP) ui_play_toggle(PLAY_PATTERN);
        return 1;
    }
    case 'R': {
        int s = looper_to_sample("resample");
        ui_msg(s >= 0 ? "resampled the loop into slot %d" : "nothing is looping", s);
        return 1;
    }
    case 'k': looper_clear(); return 1;
    case 'b': ui_command("bounce"); return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* help                                                                */
/* ------------------------------------------------------------------ */

static const char *help_text[] = {
    "CALC-TRACKER " CT_VERSION " - KEYS",
    "",
    "F1 help    F2 pattern   F3 drum pads",
    "F4 inst    F5 play song F6 song/chains",
    "F7 perform F8 mixer     F9 sampler",
    "F10/Ctrl+Q CLI  Esc back  : command",
    "",
    "-- everywhere --",
    "Enter     play/stop the pattern",
    "F5        play/stop the song",
    "Ctrl+S    save to WIP folder",
    "Ctrl+O    open   Ctrl+N new",
    "Ctrl+T    edit the .song as text",
    "",
    "-- pattern --",
    "arrows    move   Shift+arrows select",
    "Tab       4 tracks / 2 wide tracks",
    "Space     record (edit) on/off",
    "a-g       note (A-G = sharp)",
    "0-9       octave of the note",
    "1-9 0 !@#$%^  drum pads (kit tracks)",
    "=         note off    . Del clear",
    "[ ]       octave   < > pattern",
    "+ - * /   transpose (semi / octave)",
    "i         instrument   n step grid",
    "m s       mute / solo the track",
    "Ctrl+C/X/V copy cut paste",
    "Ctrl+D    duplicate (or double)",
    "Ctrl+R    reverse   Ctrl+G random",
    "Ctrl+E    euclid    Ctrl+F fill",
    "Ctrl+L    length    Ctrl+Z undo",
    "",
    "-- columns --",
    "note inst vel(hex) | wide view adds",
    "prob(1-9=10-90%) len(steps) fx",
    "",
    "-- effects (letter + hex) --",
    "Bx crush  Cxx cutoff  Dx delay x/16",
    "Gxx glide Kxx cut     Pxx pan(40=C)",
    "Rxx retrig Sxx send   Txx tempo",
    "Vxx volume Wxx pulse width",
    "",
    "-- : commands --",
    "bpm N  swing N  groove NAME  scale N",
    "len N  pat N  euclid H S R  fill",
    "rand N rev dup double tr N clear",
    "kit NAME  save [N]  load [N]  new",
    "render [N]  bounce  edit  demo",
    "metro  follow  grid  count N  q",
    "",
    "grooves: straight swing shuffle",
    " dotted triplet human push lazy",
    "kits: 808 909 lofi chiptune acoustic",
};
#define NHELP ((int)(sizeof help_text / sizeof help_text[0]))

void view_help_draw(void)
{
    int rows = scr_body_rows(), i;
    if (U.help_top > NHELP - rows) U.help_top = NHELP - rows;
    if (U.help_top < 0) U.help_top = 0;
    scr_clear_line(SCR_HEADER, CA(COL_BAR, COL_BG));
    scr_text(SCR_HEADER, 0, "HELP", CA(COL_BAR, COL_BG));
    for (i = 0; i < rows; i++) {
        int l = SCR_BODY + i, h = U.help_top + i;
        scr_clear_line(l, CA(COL_FG, COL_BG));
        if (h < NHELP) scr_text(l, 0, help_text[h], help_text[h][0] == '-' ? CA(COL_BAR, COL_BG) : CA(COL_FG, COL_BG));
    }
    scr_clear_line(scr_line_detail(), CA(COL_FG, COL_BG));
    ui_keys_line("[Up/Dn] Scroll  [Esc] Back");
}

int view_help_key(int k)
{
    switch (k) {
    case KEY_UP: U.help_top--; return 1;
    case KEY_DOWN: U.help_top++; return 1;
    case KEY_PGUP: U.help_top -= 20; return 1;
    case KEY_PGDN: U.help_top += 20; return 1;
    case KEY_ESC: case KEY_F1: U.view = U.prev_view == V_HELP ? V_PATTERN : U.prev_view; return 1;
    }
    return 0;
}
