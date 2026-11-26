/* songfile.c - .song and .kit files: a small C-like language for sound.
 *
 *   // comments, and block comments
 *   song "Title" { bpm = 120; swing = 0; groove = swing; scale = 4; }
 *   kit "808";                               a built-in kit, or a block:
 *   kit "mine" { pad 1 = kick { name = "KCK"; tune = -2; decay = 70; } }
 *   inst 2 "Bass" { wave = saw; filter = lp, 40, 60; adsr = 0, 50, 80, 20; }
 *   track 1 "Kick" { inst = 1; vol = 120; }
 *   pattern 0 {
 *       length = 16;
 *       0: 1 pad1 v120;                      row: track note [inst] [vN pN lN] [FX]
 *       4: 4 C-2 02 v100 l2 C40;
 *       for (i = 0; i < 16; i += 2) note(i, 3, pad4, 1, 80);
 *       euclid(2, 5, 16, 0, pad2);
 *   }
 *   chain 0 { 0, 0, 1 +5, 2 x2; }            pattern [+/-transpose] [xrepeat]
 *   order { 0, 1; }
 *   scene 1 { pattern = 2; mutes = 0x05; }
 *
 * Loading a file fills the tracker; saving writes the same language back,
 * with loops and generators expanded into plain rows.
 */
#include "ct.h"
#include "vfs.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <strings.h>

/* ------------------------------------------------------------------ */
/* notes                                                               */
/* ------------------------------------------------------------------ */

static const char *nn[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};

const char *note_name(int note, char out[4])
{
    int m, o;
    if (note == NOTE_EMPTY) { strcpy(out, "---"); return out; }
    if (note == NOTE_OFF) { strcpy(out, "OFF"); return out; }
    m = NOTE_MIDI(note);
    o = m / 12 - 1;
    out[0] = nn[m % 12][0];
    out[1] = nn[m % 12][1];
    out[2] = (char)(o < 0 ? '-' : '0' + (o > 9 ? 9 : o));
    if (o < 0) { out[1] = nn[m % 12][1] == '#' ? '#' : '-'; out[2] = 'L'; }
    out[3] = 0;
    return out;
}

/* "C-4" "C#4" "Db4" "C4" -> cell note; -1 if not a note */
int parse_note(const char *s)
{
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};   /* A B C D E F G */
    int n, i = 1, oct;
    if (!strcasecmp(s, "OFF") || !strcmp(s, "===")) return NOTE_OFF;
    if (!strcmp(s, "---")) return NOTE_EMPTY;
    if (s[0] < 'A' || s[0] > 'G') return -1;
    n = base[s[0] - 'A'];
    if (s[1] == '#') { n++; i = 2; }
    else if (s[1] == 'b') { n--; i = 2; }
    else if (s[1] == '-') i = 2;
    if (s[i] < '0' || s[i] > '9' || s[i + 1]) return -1;
    oct = s[i] - '0';
    n += (oct + 1) * 12;
    if (n < 0 || n > 127) return -1;
    return n + 1;
}

/* ------------------------------------------------------------------ */
/* the lexer                                                           */
/* ------------------------------------------------------------------ */

enum { T_EOF = 0, T_NUM, T_STR, T_NOTE, T_ID, T_P };

typedef struct {
    const char *src, *p;
    int line;
    int type;
    long num;
    char text[64];
    char *err; int errlen;
    int failed;
    Song *s;
    /* loop variables */
    char vname[8][12];
    long vval[8];
    int nvars;
} Lx;

static void fail(Lx *L, const char *msg)
{
    if (!L->failed) snprintf(L->err, (size_t)L->errlen, "line %d: %s", L->line, msg);
    L->failed = 1;
}

static void next(Lx *L)
{
    const char *p = L->p;
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') { if (*p == '\n') L->line++; p++; }
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') L->line++; p++; }
            if (*p) p += 2;
            continue;
        }
        break;
    }
    L->text[0] = 0;
    if (!*p) { L->type = T_EOF; L->p = p; return; }
    /* notes: C-4 C#4 Db4 C4, and --- / OFF / === */
    if ((*p >= 'A' && *p <= 'G') || (p[0] == '-' && p[1] == '-' && p[2] == '-') || (p[0] == '=' && p[1] == '=' && p[2] == '=')) {
        int n = 0;
        char w[5];
        const char *q = p;
        while (n < 4 && q[n] && (isalnum((unsigned char)q[n]) || q[n] == '#' || q[n] == '-' || q[n] == '=')) { w[n] = q[n]; n++; }
        w[n] = 0;
        while (n > 0) {
            int v;
            w[n] = 0;
            v = parse_note(w);
            if (v >= 0 && !isalnum((unsigned char)p[n]) && p[n] != '#') {
                L->type = T_NOTE; L->num = v; memcpy(L->text, w, (size_t)n + 1); L->p = p + n; return;
            }
            n--;
        }
    }
    if (isalpha((unsigned char)*p) || *p == '_') {
        int n = 0;
        while ((isalnum((unsigned char)*p) || *p == '_') && n < 62) L->text[n++] = *p++;
        L->text[n] = 0;
        while (isalnum((unsigned char)*p) || *p == '_') p++;
        if (!strcasecmp(L->text, "OFF")) { L->type = T_NOTE; L->num = NOTE_OFF; L->p = p; return; }
        L->type = T_ID; L->p = p; return;
    }
    if (isdigit((unsigned char)*p)) {
        char *e;
        L->num = strtol(p, &e, 0);
        p = e;
        L->type = T_NUM; L->p = p; return;
    }
    if (*p == '"') {
        int n = 0;
        p++;
        while (*p && *p != '"' && *p != '\n') { if (n < 62) L->text[n++] = *p; p++; }
        L->text[n] = 0;
        if (*p == '"') p++;
        L->type = T_STR; L->p = p; return;
    }
    L->type = T_P;
    L->text[0] = *p;
    L->text[1] = 0;
    /* two-character operators */
    if ((p[0] == '+' && p[1] == '=') || (p[0] == '-' && p[1] == '=') || (p[0] == '+' && p[1] == '+') ||
        (p[0] == '<' && p[1] == '=') || (p[0] == '>' && p[1] == '=') || (p[0] == '=' && p[1] == '=') || (p[0] == '!' && p[1] == '=') ||
        (p[0] == '&' && p[1] == '&') || (p[0] == '|' && p[1] == '|')) {
        L->text[1] = p[1]; L->text[2] = 0; p++;
    }
    L->p = p + 1;
}

static int is(Lx *L, const char *punct) { return L->type == T_P && strcmp(L->text, punct) == 0; }
static int accept(Lx *L, const char *punct) { if (is(L, punct)) { next(L); return 1; } return 0; }
static void expect(Lx *L, const char *punct)
{
    char m[48];
    if (accept(L, punct)) return;
    snprintf(m, sizeof m, "expected '%s' near '%s'", punct, L->text);
    fail(L, m);
}

/* ------------------------------------------------------------------ */
/* expressions                                                         */
/* ------------------------------------------------------------------ */

static long *var_ref(Lx *L, const char *name, int create)
{
    int i;
    for (i = 0; i < L->nvars; i++) if (!strcmp(L->vname[i], name)) return &L->vval[i];
    if (!create || L->nvars >= 8) return 0;
    snprintf(L->vname[L->nvars], sizeof L->vname[0], "%s", name);
    L->vval[L->nvars] = 0;
    return &L->vval[L->nvars++];
}

static long expr(Lx *L);
static long cmp_expr(Lx *L);

static long primary(Lx *L)
{
    long v = 0;
    if (L->type == T_NUM) { v = L->num; next(L); return v; }
    if (accept(L, "-")) return -primary(L);
    if (accept(L, "+")) return primary(L);
    if (accept(L, "(")) { v = cmp_expr(L); expect(L, ")"); return v; }
    if (L->type == T_ID) {
        long *r = var_ref(L, L->text, 0);
        if (!r) { char m[64]; snprintf(m, sizeof m, "unknown name '%s'", L->text); fail(L, m); next(L); return 0; }
        next(L);
        return *r;
    }
    fail(L, "expected a number");
    next(L);
    return 0;
}

static long term(Lx *L)
{
    long v = primary(L);
    for (;;) {
        if (accept(L, "*")) v *= primary(L);
        else if (accept(L, "/")) { long d = primary(L); v = d ? v / d : 0; }
        else if (accept(L, "%")) { long d = primary(L); v = d ? v % d : 0; }
        else return v;
    }
}

static long expr(Lx *L)
{
    long v = term(L);
    for (;;) {
        if (accept(L, "+")) v += term(L);
        else if (accept(L, "-")) v -= term(L);
        else return v;
    }
}

/* comparisons, && and || (inside parentheses): 1 or 0 */
static long rel_expr(Lx *L)
{
    long a = expr(L), b;
    if (accept(L, "==")) { b = expr(L); return a == b; }
    if (accept(L, "!=")) { b = expr(L); return a != b; }
    if (accept(L, "<=")) { b = expr(L); return a <= b; }
    if (accept(L, ">=")) { b = expr(L); return a >= b; }
    if (accept(L, "<")) { b = expr(L); return a < b; }
    if (accept(L, ">")) { b = expr(L); return a > b; }
    return a;
}

static long cmp_expr(Lx *L)
{
    long a = rel_expr(L);
    for (;;) {
        if (accept(L, "&&")) { long b = rel_expr(L); a = a && b; }
        else if (accept(L, "||")) { long b = rel_expr(L); a = a || b; }
        else return a;
    }
}

/* a note value: C-4, OFF, ---, padN, a pad name of the kit, or a number */
static int note_val(Lx *L)
{
    int v = -1, i;
    if (L->type == T_NOTE) { v = (int)L->num; next(L); return v; }
    if (L->type == T_ID) {
        if (!strncasecmp(L->text, "pad", 3) && isdigit((unsigned char)L->text[3])) {
            int p = atoi(L->text + 3);
            if (p >= 1 && p <= CT_PADS) { next(L); return 36 + p; }
        }
        for (i = 0; i < CT_PADS; i++) if (!strcasecmp(L->text, L->s->kit.pad[i].name)) { next(L); return 36 + i + 1; }
    }
    /* a MIDI number, possibly computed: 36 + i */
    if (L->type == T_NUM || is(L, "(") || (L->type == T_ID && var_ref(L, L->text, 0))) {
        v = (int)expr(L);
        return v < 0 ? 1 : v > 127 ? 128 : v + 1;
    }
    fail(L, "expected a note (C-4, OFF, padN)");
    next(L);
    return 0;
}

/* ------------------------------------------------------------------ */
/* key = value lists                                                   */
/* ------------------------------------------------------------------ */

typedef struct { int n; long v[8]; char s[8][48]; int isstr[8]; } Vals;

static const char *wave_names[W_COUNT] = {"pulse", "saw", "tri", "sine", "noise", "fm"};
static const char *ftype_names[4] = {"lp", "hp", "bp", "off"};
static const char *chord_names[CH_COUNT] = {"off", "major", "minor", "power", "sus4", "maj7", "min7", "octave"};
static const char *arp_names[ARP_COUNT] = {"off", "up", "down", "updown", "random", "played"};
static const char *lfo_names[LT_COUNT] = {"cutoff", "pitch", "pw", "amp"};
static const char *groove_names[GR_COUNT] = {"straight", "swing", "shuffle", "dotted", "triplet", "human", "push", "lazy"};
static const char *type_names[3] = {"synth", "kit", "sample"};
static const char *pwave_names[3] = {"sine", "tri", "square"};

const char *ct_groove_name(int g) { return (g >= 0 && g < GR_COUNT) ? groove_names[g] : "straight"; }
const char *ct_wave_name(int w) { return (w >= 0 && w < W_COUNT) ? wave_names[w] : "pulse"; }
const char *ct_ftype_name(int f) { return (f >= 0 && f < 4) ? ftype_names[f] : "lp"; }
const char *ct_chord_name(int c) { return (c >= 0 && c < CH_COUNT) ? chord_names[c] : "off"; }
const char *ct_arp_name(int a) { return (a >= 0 && a < ARP_COUNT) ? arp_names[a] : "off"; }
const char *ct_lfo_name(int l) { return (l >= 0 && l < LT_COUNT) ? lfo_names[l] : "cutoff"; }
const char *ct_type_name(int t) { return (t >= 0 && t < 3) ? type_names[t] : "synth"; }

static int lookup(const char *s, const char **names, int n)
{
    int i;
    for (i = 0; i < n; i++) if (!strcasecmp(s, names[i])) return i;
    return -1;
}

int ct_groove_find(const char *s) { return lookup(s, groove_names, GR_COUNT); }

static void values(Lx *L, Vals *v)
{
    v->n = 0;
    do {
        if (v->n >= 8) { fail(L, "too many values"); return; }
        v->isstr[v->n] = 0;
        v->s[v->n][0] = 0;
        if (L->type == T_STR || L->type == T_ID || (L->type == T_NOTE && !strcasecmp(L->text, "off"))) {
            snprintf(v->s[v->n], sizeof v->s[0], "%s", L->text);
            v->isstr[v->n] = 1;
            if (L->type == T_ID) {
                long *r = var_ref(L, L->text, 0);
                if (r) { v->v[v->n] = *r; v->isstr[v->n] = 0; }
            }
            next(L);
        } else if (L->type == T_NOTE) {
            v->v[v->n] = L->num - 1; snprintf(v->s[v->n], sizeof v->s[0], "%s", L->text);
            next(L);
        } else v->v[v->n] = expr(L);
        v->n++;
    } while (accept(L, ","));
}

static int vint(Lx *L, const Vals *v, int i, int lo, int hi)
{
    long x;
    if (i >= v->n) return lo;
    if (v->isstr[i]) {
        if (!strcasecmp(v->s[i], "on") || !strcasecmp(v->s[i], "yes") || !strcasecmp(v->s[i], "true")) return hi > 0 ? 1 : 0;
        if (!strcasecmp(v->s[i], "off") || !strcasecmp(v->s[i], "no") || !strcasecmp(v->s[i], "false")) return 0;
        fail(L, "expected a number");
        return lo;
    }
    x = v->v[i];
    return (int)(x < lo ? lo : x > hi ? hi : x);
}

static int vname(Lx *L, const Vals *v, int i, const char **names, int n)
{
    int r;
    if (i >= v->n) return 0;
    if (!v->isstr[i]) return (int)(v->v[i] < 0 ? 0 : v->v[i] >= n ? n - 1 : v->v[i]);
    r = lookup(v->s[i], names, n);
    if (r < 0) { char m[64]; snprintf(m, sizeof m, "unknown value '%s'", v->s[i]); fail(L, m); return 0; }
    return r;
}

/* ------------------------------------------------------------------ */
/* blocks                                                              */
/* ------------------------------------------------------------------ */

static void song_block(Lx *L, Song *s)
{
    if (L->type == T_STR) { snprintf(s->title, sizeof s->title, "%s", L->text); next(L); }
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        char key[32];
        Vals v;
        if (L->type != T_ID) { fail(L, "expected a setting name"); return; }
        snprintf(key, sizeof key, "%s", L->text);
        next(L);
        expect(L, "=");
        values(L, &v);
        expect(L, ";");
        if (!strcmp(key, "bpm") || !strcmp(key, "tempo")) s->bpm = vint(L, &v, 0, 20, 400);
        else if (!strcmp(key, "swing")) s->swing = vint(L, &v, 0, 0, 100);
        else if (!strcmp(key, "groove")) s->groove = vname(L, &v, 0, groove_names, GR_COUNT);
        else if (!strcmp(key, "scale") || !strcmp(key, "steps_per_beat")) s->steps_per_beat = vint(L, &v, 0, 1, 8);
        else if (!strcmp(key, "transpose")) s->transpose = vint(L, &v, 0, -48, 48);
        else if (!strcmp(key, "volume")) s->master_vol = vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "delay")) { s->delay_time = vint(L, &v, 0, 1, 16); s->delay_fb = vint(L, &v, 1, 0, 120); s->delay_mix = vint(L, &v, 2, 0, 127); }
        else if (!strcmp(key, "comp")) { s->comp_thresh = vint(L, &v, 0, 0, 127); s->comp_ratio = vint(L, &v, 1, 1, 20); }
        else if (!strcmp(key, "clip")) s->clip = vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "crush")) s->crush = vint(L, &v, 0, 0, 15);
        else if (!strcmp(key, "downsample")) s->downsample = vint(L, &v, 0, 0, 32);
        else if (!strcmp(key, "title")) snprintf(s->title, sizeof s->title, "%s", v.s[0]);
        else { char m[64]; snprintf(m, sizeof m, "unknown song setting '%s'", key); fail(L, m); }
    }
}

static void inst_block(Lx *L, Song *s)
{
    int n;
    Inst *in;
    if (L->type != T_NUM) { fail(L, "expected an instrument number"); return; }
    n = (int)L->num;
    next(L);
    if (n < 1 || n > CT_MAX_INST) { fail(L, "instrument number must be 1-32"); return; }
    in = &s->inst[n - 1];
    if (L->type == T_ID && !is(L, "{")) {
        /* inst 3 preset "Name" { ... } */
        int p;
        for (p = 0; p < inst_preset_count(); p++) if (!strcasecmp(L->text, inst_preset_name(p))) break;
        if (p < inst_preset_count()) { inst_default(in, p); next(L); }
        else {
            char m[160];
            int q, o = snprintf(m, sizeof m, "unknown preset '%s' (", L->text);
            for (q = 0; q < inst_preset_count() && o < (int)sizeof m - 12; q++) o += snprintf(m + o, sizeof m - (size_t)o, "%s%s", q ? " " : "", inst_preset_name(q));
            snprintf(m + o, sizeof m - (size_t)o, ")");
            fail(L, m);
            return;
        }
    }
    if (L->type == T_STR) { snprintf(in->name, sizeof in->name, "%s", L->text); next(L); }
    if (accept(L, ";")) return;
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        char key[32];
        Vals v;
        if (L->type != T_ID) { fail(L, "expected an instrument setting"); return; }
        snprintf(key, sizeof key, "%s", L->text);
        next(L);
        expect(L, "=");
        values(L, &v);
        expect(L, ";");
        if (!strcmp(key, "type")) in->type = (uint8_t)vname(L, &v, 0, type_names, 3);
        else if (!strcmp(key, "preset")) {
            int p; char nm[12];
            memcpy(nm, in->name, sizeof nm);
            for (p = 0; p < inst_preset_count(); p++) if (!strcasecmp(v.s[0], inst_preset_name(p))) break;
            if (p < inst_preset_count()) { inst_default(in, p); memcpy(in->name, nm, sizeof nm); }
            else fail(L, "unknown preset");
        }
        else if (!strcmp(key, "name")) snprintf(in->name, sizeof in->name, "%s", v.s[0]);
        else if (!strcmp(key, "wave")) in->wave = (uint8_t)vname(L, &v, 0, wave_names, W_COUNT);
        else if (!strcmp(key, "pw")) in->pw = (uint8_t)vint(L, &v, 0, 1, 127);
        else if (!strcmp(key, "pwm")) { in->pwm_rate = (uint8_t)vint(L, &v, 0, 0, 127); in->pwm_depth = (uint8_t)vint(L, &v, 1, 0, 127); }
        else if (!strcmp(key, "filter")) {
            in->ftype = (uint8_t)vname(L, &v, 0, ftype_names, 4);
            if (v.n > 1) in->cutoff = (uint8_t)vint(L, &v, 1, 0, 127);
            if (v.n > 2) in->res = (uint8_t)vint(L, &v, 2, 0, 127);
        }
        else if (!strcmp(key, "cutoff")) in->cutoff = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "res") || !strcmp(key, "resonance")) in->res = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "fenv")) { in->fenv = (int8_t)vint(L, &v, 0, -64, 63); in->fatk = (uint8_t)vint(L, &v, 1, 0, 127); if (v.n > 2) in->fdec = (uint8_t)vint(L, &v, 2, 0, 127); }
        else if (!strcmp(key, "lfo")) { in->lfo_target = (uint8_t)vname(L, &v, 0, lfo_names, LT_COUNT); in->lfo_rate = (uint8_t)vint(L, &v, 1, 0, 127); in->lfo_depth = (uint8_t)vint(L, &v, 2, 0, 127); }
        else if (!strcmp(key, "adsr")) { in->atk = (uint8_t)vint(L, &v, 0, 0, 127); in->dec = (uint8_t)vint(L, &v, 1, 0, 127); in->sus = (uint8_t)vint(L, &v, 2, 0, 127); in->rel = (uint8_t)vint(L, &v, 3, 0, 127); }
        else if (!strcmp(key, "fm")) { in->fm_ratio = (uint8_t)vint(L, &v, 0, 1, 32); in->fm_index = (uint8_t)vint(L, &v, 1, 0, 127); in->fm_dec = (uint8_t)vint(L, &v, 2, 0, 127); }
        else if (!strcmp(key, "sub")) in->sub = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "unison")) { in->unison = (uint8_t)vint(L, &v, 0, 1, CT_UNISON); if (v.n > 1) in->detune = (uint8_t)vint(L, &v, 1, 0, 100); }
        else if (!strcmp(key, "detune")) in->detune = (uint8_t)vint(L, &v, 0, 0, 100);
        else if (!strcmp(key, "glide")) in->glide = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "chord")) in->chord = (uint8_t)vname(L, &v, 0, chord_names, CH_COUNT);
        else if (!strcmp(key, "arp")) {
            in->arp = (uint8_t)vname(L, &v, 0, arp_names, ARP_COUNT);
            if (v.n > 1) in->arp_rate = (uint8_t)vint(L, &v, 1, 1, 8);
            if (v.n > 2) in->arp_gate = (uint8_t)vint(L, &v, 2, 5, 100);
            if (v.n > 3) in->arp_oct = (uint8_t)vint(L, &v, 3, 1, 3);
        }
        else if (!strcmp(key, "vol")) in->vol = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "pan")) in->pan = (int8_t)vint(L, &v, 0, -64, 63);
        else if (!strcmp(key, "transpose")) in->transpose = (int8_t)vint(L, &v, 0, -48, 48);
        else if (!strcmp(key, "fine")) in->fine = (int8_t)vint(L, &v, 0, -50, 50);
        else if (!strcmp(key, "sample")) { snprintf(in->sample_path, sizeof in->sample_path, "%s", v.s[0]); in->type = IT_SAMPLE; }
        else if (!strcmp(key, "root")) in->root = (uint8_t)(v.n && !v.isstr[0] ? vint(L, &v, 0, 0, 127) : (v.n ? (parse_note(v.s[0]) > 0 ? parse_note(v.s[0]) - 1 : 60) : 60));
        else if (!strcmp(key, "loop")) in->loop = (uint8_t)vint(L, &v, 0, 0, 1);
        else if (!strcmp(key, "crush")) in->crush = (uint8_t)vint(L, &v, 0, 0, 15);
        else if (!strcmp(key, "downsample")) in->downsample = (uint8_t)vint(L, &v, 0, 0, 32);
        else if (!strcmp(key, "drive")) in->drive = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "send")) in->delay_send = (uint8_t)vint(L, &v, 0, 0, 127);
        else { char m[64]; snprintf(m, sizeof m, "unknown instrument setting '%s'", key); fail(L, m); }
    }
}

static void track_block(Lx *L, Song *s)
{
    int n;
    Track *t;
    if (L->type != T_NUM) { fail(L, "expected a track number"); return; }
    n = (int)L->num;
    next(L);
    if (n < 1 || n > CT_TRACKS) { fail(L, "track number must be 1-8"); return; }
    t = &s->track[n - 1];
    if (L->type == T_STR) { snprintf(t->name, sizeof t->name, "%s", L->text); next(L); }
    if (accept(L, ";")) return;
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        char key[32];
        Vals v;
        if (L->type != T_ID) { fail(L, "expected a track setting"); return; }
        snprintf(key, sizeof key, "%s", L->text);
        next(L);
        expect(L, "=");
        values(L, &v);
        expect(L, ";");
        if (!strcmp(key, "inst")) t->inst = (uint8_t)vint(L, &v, 0, 1, CT_MAX_INST);
        else if (!strcmp(key, "vol")) t->vol = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "pan")) t->pan = (int8_t)vint(L, &v, 0, -64, 63);
        else if (!strcmp(key, "mute")) t->mute = (uint8_t)vint(L, &v, 0, 0, 1);
        else if (!strcmp(key, "solo")) t->solo = (uint8_t)vint(L, &v, 0, 0, 1);
        else if (!strcmp(key, "send")) t->delay_send = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "crush")) t->crush = (uint8_t)vint(L, &v, 0, 0, 15);
        else if (!strcmp(key, "downsample")) t->downsample = (uint8_t)vint(L, &v, 0, 0, 32);
        else if (!strcmp(key, "name")) snprintf(t->name, sizeof t->name, "%s", v.s[0]);
        else if (!strcmp(key, "euclid")) { t->euclid_hits = (uint8_t)vint(L, &v, 0, 0, 64); t->euclid_steps = (uint8_t)vint(L, &v, 1, 1, 64); t->euclid_rot = (uint8_t)vint(L, &v, 2, 0, 63); }
        else { char m[64]; snprintf(m, sizeof m, "unknown track setting '%s'", key); fail(L, m); }
    }
}

static void pad_block(Lx *L, Kit *k)
{
    int n;
    Pad *p;
    if (L->type != T_NUM) { fail(L, "expected a pad number"); return; }
    n = (int)L->num;
    next(L);
    if (n < 1 || n > CT_PADS) { fail(L, "pad number must be 1-16"); return; }
    p = &k->pad[n - 1];
    expect(L, "=");
    if (L->type == T_ID || L->type == T_STR) {
        int m = drum_model_find(L->text);
        if (m < 0) { fail(L, "unknown drum model"); return; }
        p->model = (uint8_t)m;
        next(L);
    }
    p->slot = -1;
    if (accept(L, ";")) return;
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        char key[32];
        Vals v;
        if (L->type != T_ID) { fail(L, "expected a pad setting"); return; }
        snprintf(key, sizeof key, "%s", L->text);
        next(L);
        expect(L, "=");
        values(L, &v);
        expect(L, ";");
        if (!strcmp(key, "name")) { snprintf(p->name, sizeof p->name, "%.3s", v.s[0]); }
        else if (!strcmp(key, "tune")) p->tune = (int8_t)vint(L, &v, 0, -24, 24);
        else if (!strcmp(key, "decay")) p->decay = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "tone")) p->tone = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "level")) p->level = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "pan")) p->pan = (int8_t)vint(L, &v, 0, -64, 63);
        else if (!strcmp(key, "choke")) p->choke = (uint8_t)vint(L, &v, 0, 0, 4);
        else if (!strcmp(key, "crush")) p->crush = (uint8_t)vint(L, &v, 0, 0, 15);
        else if (!strcmp(key, "room")) p->room = (uint8_t)vint(L, &v, 0, 0, 127);
        else if (!strcmp(key, "wave")) p->wave = (uint8_t)vname(L, &v, 0, pwave_names, 3);
        else if (!strcmp(key, "sample")) snprintf(p->path, sizeof p->path, "%s", v.s[0]);
        else if (!strcmp(key, "model")) { int m = drum_model_find(v.s[0]); if (m >= 0) p->model = (uint8_t)m; }
        else { char m[64]; snprintf(m, sizeof m, "unknown pad setting '%s'", key); fail(L, m); }
    }
}

static void kit_block(Lx *L, Kit *k)
{
    char name[48];
    if (L->type == T_ID && !strcmp(L->text, "file")) {
        char err[80];
        next(L);
        if (L->type != T_STR) { fail(L, "expected a file name"); return; }
        if (!kitfile_load(k, L->text, err, sizeof err)) { fail(L, err); return; }
        next(L);
        expect(L, ";");
        return;
    }
    if (L->type != T_STR && L->type != T_ID && L->type != T_NUM) { fail(L, "expected a kit name"); return; }
    snprintf(name, sizeof name, "%s", L->type == T_NUM ? "808" : L->text);
    if (L->type == T_NUM) snprintf(name, sizeof name, "%ld", L->num);
    next(L);
    if (accept(L, ";")) {
        if (!kit_builtin(k, name)) { char m[80]; snprintf(m, sizeof m, "no built-in kit '%s' (808 909 lofi chiptune acoustic)", name); fail(L, m); }
        return;
    }
    if (!kit_builtin(k, name)) kit_builtin(k, "808");
    snprintf(k->name, sizeof k->name, "%s", name);
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        if (L->type == T_ID && !strcmp(L->text, "pad")) { next(L); pad_block(L, k); }
        else if (L->type == T_ID && !strcmp(L->text, "base")) {
            next(L); expect(L, "=");
            if (L->type == T_STR || L->type == T_ID || (L->type == T_NOTE && !strcasecmp(L->text, "off"))) { kit_builtin(k, L->text); snprintf(k->name, sizeof k->name, "%s", name); next(L); }
            expect(L, ";");
        }
        else { fail(L, "expected 'pad N = model { ... }'"); return; }
    }
}

/* ------------------------------------------------------------------ */
/* patterns                                                            */
/* ------------------------------------------------------------------ */

static void put_note(Lx *L, Pattern *p, int row, int track, int note, int inst, int vel, int prob, int len, int fx, int fxv)
{
    Cell *c;
    if (row < 0 || row >= CT_MAX_STEPS) { fail(L, "row out of range (0-63)"); return; }
    if (track < 1 || track > CT_TRACKS) { fail(L, "track out of range (1-8)"); return; }
    if (row >= p->len) {
        /* rows past the length grow the pattern */
        while (p->len <= row && p->len < CT_MAX_STEPS) p->len += 16;
    }
    c = &p->c[row][track - 1];
    if (note >= 0) c->note = (uint8_t)note;
    if (inst >= 0) c->inst = (uint8_t)inst;
    if (vel >= 0) c->vel = (uint8_t)(vel > 127 ? 127 : vel);
    if (prob >= 0) c->prob = (uint8_t)(prob < 1 ? 1 : prob > 100 ? 100 : prob);
    if (len >= 0) c->len = (uint8_t)(len > 64 ? 64 : len);
    if (fx > 0) { c->fx = (uint8_t)fx; c->fxv = (uint8_t)fxv; }
}

static int fn_args(Lx *L, long *a, int max, int *notes_at, int nnotes)
{
    /* arguments: expressions, except at positions in notes_at, which are notes */
    int n = 0, i;
    expect(L, "(");
    if (accept(L, ")")) return 0;
    do {
        int isnote = 0;
        for (i = 0; i < nnotes; i++) if (notes_at[i] == n) isnote = 1;
        if (n >= max) { fail(L, "too many arguments"); return n; }
        a[n++] = isnote ? note_val(L) : expr(L);
    } while (accept(L, ","));
    expect(L, ")");
    return n;
}

static void pat_statement(Lx *L, Pattern *p);

static void pat_for(Lx *L, Pattern *p)
{
    /* for (v = A; v < B; v += C) statement */
    char name[12];
    long *var, limit_op = 0, step;
    const char *cond_p, *body_p;
    int cond_line, body_line, guard = 0;
    expect(L, "(");
    if (L->type != T_ID) { fail(L, "expected a loop variable"); return; }
    snprintf(name, sizeof name, "%s", L->text);
    next(L);
    expect(L, "=");
    var = var_ref(L, name, 1);
    if (!var) { fail(L, "too many loop variables"); return; }
    *var = expr(L);
    expect(L, ";");
    /* remember where the condition starts; re-lex it each iteration */
    cond_p = L->p; cond_line = L->line;
    {
        char save_text[64]; int save_type = L->type; long save_num = L->num;
        memcpy(save_text, L->text, sizeof save_text);
        for (;;) {
            long lhs, rhs, ok;
            char op[3];
            /* restore the lexer at the condition */
            L->p = cond_p; L->line = cond_line; L->type = save_type; L->num = save_num;
            memcpy(L->text, save_text, sizeof save_text);
            lhs = expr(L);
            snprintf(op, sizeof op, "%s", L->text);
            next(L);
            rhs = expr(L);
            expect(L, ";");
            ok = !strcmp(op, "<") ? lhs < rhs : !strcmp(op, "<=") ? lhs <= rhs : !strcmp(op, ">") ? lhs > rhs :
                 !strcmp(op, ">=") ? lhs >= rhs : !strcmp(op, "!=") ? lhs != rhs : !strcmp(op, "==") ? lhs == rhs : 0;
            /* increment: v++ | v += E | v -= E | v = E */
            if (L->type != T_ID || strcmp(L->text, name)) { fail(L, "the loop must step its own variable"); return; }
            next(L);
            if (accept(L, "++")) step = 1;
            else if (accept(L, "+=")) step = expr(L);
            else if (accept(L, "-=")) step = -expr(L);
            else { fail(L, "expected ++, += or -="); return; }
            expect(L, ")");
            body_p = L->p; body_line = L->line;
            if (!ok || L->failed) {
                /* skip the body once, without running it */
                int depth = 0;
                if (is(L, "{")) {
                    do {
                        if (is(L, "{")) depth++;
                        if (is(L, "}")) depth--;
                        next(L);
                    } while (depth > 0 && L->type != T_EOF);
                } else {
                    while (!is(L, ";") && L->type != T_EOF) next(L);
                    next(L);
                }
                (void)limit_op; (void)body_p; (void)body_line;
                return;
            }
            pat_statement(L, p);
            if (L->failed) return;
            var = var_ref(L, name, 0);
            *var += step;
            if (++guard > 1024) { fail(L, "loop runs too long"); return; }
        }
    }
}

static void pat_statement(Lx *L, Pattern *p)
{
    if (L->failed) return;
    if (accept(L, "{")) {
        while (!L->failed && !accept(L, "}")) {
            if (L->type == T_EOF) { fail(L, "missing '}'"); return; }
            pat_statement(L, p);
        }
        return;
    }
    if (L->type == T_ID) {
        char id[32];
        snprintf(id, sizeof id, "%s", L->text);
        if (!strcmp(id, "length") || !strcmp(id, "len")) {
            long n;
            next(L); expect(L, "="); n = expr(L); expect(L, ";");
            if (n < 1) n = 1;
            if (n > CT_MAX_STEPS) n = CT_MAX_STEPS;
            p->len = (int)n;
            return;
        }
        if (!strcmp(id, "for")) { next(L); pat_for(L, p); return; }
        if (!strcmp(id, "note")) {
            long a[8]; int at[1] = {2}, n;
            next(L);
            n = fn_args(L, a, 8, at, 1);
            if (n < 3) { fail(L, "note(row, track, NOTE [, inst, vel, len, prob])"); return; }
            put_note(L, p, (int)a[0], (int)a[1], (int)a[2], n > 3 ? (int)a[3] : -1, n > 4 ? (int)a[4] : -1,
                     n > 6 ? (int)a[6] : -1, n > 5 ? (int)a[5] : -1, 0, 0);
            expect(L, ";");
            return;
        }
        if (!strcmp(id, "euclid")) {
            long a[8]; int at[1] = {4}, n;
            next(L);
            n = fn_args(L, a, 8, at, 1);
            expect(L, ";");
            if (n < 5) { fail(L, "euclid(track, hits, steps, rotate, NOTE [, inst, vel])"); return; }
            if (a[0] < 1 || a[0] > CT_TRACKS) { fail(L, "track out of range"); return; }
            pat_euclid(p, (int)a[0] - 1, (int)a[1], (int)a[2], (int)a[3], (int)a[4], n > 5 ? (int)a[5] : 0, n > 6 ? (int)a[6] : 100);
            return;
        }
        if (!strcmp(id, "fill")) {
            long a[6]; int at[1] = {2}, n;
            next(L);
            n = fn_args(L, a, 6, at, 1);
            expect(L, ";");
            if (n < 3) { fail(L, "fill(track, row, NOTE [, style, inst])"); return; }
            if (a[0] < 1 || a[0] > CT_TRACKS) { fail(L, "track out of range"); return; }
            pat_fill(p, (int)a[0] - 1, (int)a[1], (int)a[2], n > 4 ? (int)a[4] : 0, n > 3 ? (int)a[3] : 0);
            return;
        }
        if (!strcmp(id, "fx")) {
            long a[4]; int n;
            char letter = 0;
            next(L);
            expect(L, "(");
            a[0] = expr(L); expect(L, ",");
            a[1] = expr(L); expect(L, ",");
            if (L->type == T_STR || L->type == T_ID || L->type == T_NOTE) { letter = (char)toupper((unsigned char)L->text[0]); next(L); }
            expect(L, ",");
            a[2] = expr(L);
            expect(L, ")"); expect(L, ";");
            n = 3; (void)n;
            put_note(L, p, (int)a[0], (int)a[1], -1, -1, -1, -1, -1, letter, (int)a[2]);
            return;
        }
    }
    /* ROW ':' TRACK NOTE [INST] [vN] [pN] [lN] [FXX] ';' */
    {
        long row = expr(L), track;
        int note, inst = -1, vel = -1, prob = -1, len = -1, fx = 0, fxv = 0;
        expect(L, ":");
        track = expr(L);
        note = note_val(L);
        while (!L->failed && !is(L, ";")) {
            if (L->type == T_NUM) { inst = (int)L->num; next(L); continue; }
            if (L->type == T_ID) {
                const char *t = L->text;
                char c = (char)tolower((unsigned char)t[0]);
                if ((c == 'v' || c == 'p' || c == 'l') && isdigit((unsigned char)t[1])) {
                    int x = atoi(t + 1);
                    if (c == 'v') vel = x; else if (c == 'p') prob = x; else len = x;
                    next(L); continue;
                }
                if (isupper((unsigned char)t[0]) && strlen(t) == 3 && isxdigit((unsigned char)t[1]) && isxdigit((unsigned char)t[2])) {
                    fx = t[0]; fxv = (int)strtol(t + 1, 0, 16);
                    next(L); continue;
                }
            }
            if (L->type == T_NOTE && strlen(L->text) == 3 && isxdigit((unsigned char)L->text[1]) && isxdigit((unsigned char)L->text[2])) {
                /* an effect like "C40" looks like a note to the lexer only if it is 2 chars; keep for safety */
                fx = L->text[0]; fxv = (int)strtol(L->text + 1, 0, 16);
                next(L); continue;
            }
            {
                char m[64];
                snprintf(m, sizeof m, "unexpected '%s' in a step", L->text);
                fail(L, m);
                return;
            }
        }
        /* store before the ';' is read, so errors name this line */
        if (!(note == NOTE_EMPTY && inst < 0 && !fx))
            put_note(L, p, (int)row, (int)track, note == NOTE_EMPTY ? -1 : note, inst, vel, prob, len, fx, fxv);
        expect(L, ";");
    }
}

static void pattern_block(Lx *L, Song *s)
{
    long n;
    Pattern *p;
    n = expr(L);
    if (n < 0 || n >= CT_MAX_PAT) { fail(L, "pattern number must be 0-63"); return; }
    p = song_pat(s, (int)n);
    if (!p) { fail(L, "out of memory for patterns"); return; }
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        if (L->type == T_EOF) { fail(L, "missing '}'"); return; }
        pat_statement(L, p);
    }
}

static void chain_block(Lx *L, Song *s)
{
    long n;
    int i = 0;
    Chain *c;
    n = expr(L);
    if (n < 0 || n >= CT_MAX_CHAIN) { fail(L, "chain number must be 0-31"); return; }
    c = &s->chain[n];
    memset(c, 0, sizeof *c);
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        ChainEntry *e;
        if (accept(L, ",") || accept(L, ";")) continue;
        if (i >= CT_CHAIN_LEN) { fail(L, "a chain holds 16 patterns"); return; }
        e = &c->e[i++];
        e->used = 1;
        e->repeat = 1;
        e->pat = (uint8_t)primary(L);
        for (;;) {
            if (accept(L, "+")) { e->transpose = (int8_t)primary(L); continue; }
            if (is(L, "-")) { next(L); e->transpose = (int8_t)-primary(L); continue; }
            if (L->type == T_ID && L->text[0] == 'x' && isdigit((unsigned char)L->text[1])) { e->repeat = (uint8_t)atoi(L->text + 1); next(L); continue; }
            break;
        }
    }
}

static void order_block(Lx *L, Song *s)
{
    int i = 0;
    for (i = 0; i < CT_ORDER_LEN; i++) s->order[i] = -1;
    i = 0;
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        if (accept(L, ",") || accept(L, ";")) continue;
        if (i >= CT_ORDER_LEN) { fail(L, "the order holds 64 chains"); return; }
        s->order[i++] = (int8_t)expr(L);
    }
}

static void scene_block(Lx *L, Song *s)
{
    long n = expr(L);
    Scene *sc;
    if (n < 1 || n > CT_SCENES) { fail(L, "scene number must be 1-8"); return; }
    sc = &s->scene[n - 1];
    sc->used = 1;
    expect(L, "{");
    while (!L->failed && !accept(L, "}")) {
        char key[32];
        Vals v;
        if (L->type != T_ID) { fail(L, "expected a scene setting"); return; }
        snprintf(key, sizeof key, "%s", L->text);
        next(L); expect(L, "="); values(L, &v); expect(L, ";");
        if (!strcmp(key, "pattern")) sc->pat = (uint8_t)vint(L, &v, 0, 0, CT_MAX_PAT - 1);
        else if (!strcmp(key, "mutes")) sc->mutes = (uint8_t)vint(L, &v, 0, 0, 255);
    }
}

static int parse_all(Lx *L, Song *s, Kit *kit_only)
{
    next(L);
    while (!L->failed && L->type != T_EOF) {
        char id[32];
        if (L->type != T_ID) { char m[64]; snprintf(m, sizeof m, "unexpected '%s'", L->text); fail(L, m); break; }
        snprintf(id, sizeof id, "%s", L->text);
        next(L);
        if (kit_only) {
            if (!strcmp(id, "kit")) kit_block(L, kit_only);
            else { fail(L, "a .kit file holds one kit block"); }
            continue;
        }
        if (!strcmp(id, "song")) song_block(L, s);
        else if (!strcmp(id, "kit")) kit_block(L, &s->kit);
        else if (!strcmp(id, "inst")) inst_block(L, s);
        else if (!strcmp(id, "track")) track_block(L, s);
        else if (!strcmp(id, "pattern")) pattern_block(L, s);
        else if (!strcmp(id, "chain")) chain_block(L, s);
        else if (!strcmp(id, "order")) order_block(L, s);
        else if (!strcmp(id, "scene")) scene_block(L, s);
        else { char m[64]; snprintf(m, sizeof m, "unknown block '%s'", id); fail(L, m); }
    }
    return !L->failed;
}

void eng_lock_for_edit(void);
void eng_unlock(void);

int songfile_parse(Song *dst, const char *text, char *err, int errlen)
{
    Song *s = (Song *)calloc(1, sizeof(Song));
    Lx L;
    int ok, i;
    if (!s) { snprintf(err, (size_t)errlen, "out of memory"); return 0; }
    song_init(s);
    /* song_init made pattern 0 and chain 0; a file says what it wants */
    free(s->pat[0]); s->pat[0] = 0;
    memset(&L, 0, sizeof L);
    L.src = L.p = text;
    L.line = 1;
    L.err = err; L.errlen = errlen;
    L.s = s;
    err[0] = 0;
    ok = parse_all(&L, s, 0);
    if (!ok) { song_free(s); free(s); return 0; }
    if (!s->pat[0] && !song_pat_count(s)) song_pat(s, 0);
    /* an order that names nothing: play chain 0 */
    if (s->order[0] < 0) s->order[0] = 0;
    {
        int any = 0;
        for (i = 0; i < CT_CHAIN_LEN; i++) if (s->chain[0].e[i].used) any = 1;
        if (!any) {
            int k = 0;
            for (i = 0; i < CT_MAX_PAT && k < CT_CHAIN_LEN; i++)
                if (s->pat[i]) { s->chain[0].e[k].used = 1; s->chain[0].e[k].pat = (uint8_t)i; s->chain[0].e[k].repeat = 1; k++; }
        }
    }
    eng_lock_for_edit();
    snprintf(s->name, sizeof s->name, "%s", dst->name);
    song_free(dst);
    memcpy(dst, s, sizeof *s);
    eng_unlock();
    free(s);
    /* samples for sample instruments and pads */
    kit_load_samples(&dst->kit);
    for (i = 0; i < CT_MAX_INST; i++) {
        Inst *in = &dst->inst[i];
        if (in->type == IT_SAMPLE && in->sample_path[0]) {
            int sl = smp_find(vfs_basename(in->sample_path));
            if (sl < 0 && vfs_mounted()) sl = smp_load_wav(in->sample_path, 32000);
            if (sl >= 0) in->sample = (uint8_t)sl;
        }
    }
    return 1;
}

int songfile_load(Song *s, const char *path, char *err, int errlen)
{
    int len;
    char *t = vfs_load(path, &len, 1);
    int ok;
    if (!t) { snprintf(err, (size_t)errlen, "can't read %s", path); return 0; }
    ok = songfile_parse(s, t, err, errlen);
    free(t);
    if (ok) snprintf(s->name, sizeof s->name, "%s", vfs_basename(path));
    return ok;
}

int kitfile_load(Kit *k, const char *path, char *err, int errlen)
{
    int len;
    char *t = vfs_load(path, &len, 1);
    Lx L;
    Song *tmp;
    int ok;
    if (!t) { snprintf(err, (size_t)errlen, "can't read %s", path); return 0; }
    tmp = (Song *)calloc(1, sizeof(Song));
    if (!tmp) { free(t); snprintf(err, (size_t)errlen, "out of memory"); return 0; }
    memset(&L, 0, sizeof L);
    L.src = L.p = t; L.line = 1; L.err = err; L.errlen = errlen; L.s = tmp;
    memcpy(&tmp->kit, k, sizeof *k);
    ok = parse_all(&L, tmp, &tmp->kit);
    if (ok) memcpy(k, &tmp->kit, sizeof *k);
    free(tmp);
    free(t);
    return ok;
}

/* ------------------------------------------------------------------ */
/* writing                                                             */
/* ------------------------------------------------------------------ */

typedef struct { char *buf; int len, cap; int bad; } Sb;

static void sb_printf(Sb *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void sb_printf(Sb *b, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (b->bad) return;
    for (;;) {
        va_start(ap, fmt);
        n = vsnprintf(b->buf + b->len, (size_t)(b->cap - b->len), fmt, ap);
        va_end(ap);
        if (n < b->cap - b->len) { b->len += n; return; }
        {
            int nc = b->cap * 2 + n + 256;
            char *nb = (char *)realloc(b->buf, (size_t)nc);
            if (!nb) { b->bad = 1; return; }
            b->buf = nb; b->cap = nc;
        }
    }
}

static void write_pad(Sb *b, int i, const Pad *p, const Pad *ref)
{
    sb_printf(b, "    pad %d = %s { name = \"%s\";", i + 1, drum_model_name(p->model), p->name);
    if (!ref || p->tune != ref->tune) sb_printf(b, " tune = %d;", p->tune);
    if (!ref || p->decay != ref->decay) sb_printf(b, " decay = %d;", p->decay);
    if (!ref || p->tone != ref->tone) sb_printf(b, " tone = %d;", p->tone);
    if (!ref || p->level != ref->level) sb_printf(b, " level = %d;", p->level);
    if (!ref || p->pan != ref->pan) sb_printf(b, " pan = %d;", p->pan);
    if (!ref || p->choke != ref->choke) sb_printf(b, " choke = %d;", p->choke);
    if (!ref || p->crush != ref->crush) sb_printf(b, " crush = %d;", p->crush);
    if (!ref || p->wave != ref->wave) sb_printf(b, " wave = %s;", pwave_names[p->wave % 3]);
    if (!ref || p->room != ref->room) sb_printf(b, " room = %d;", p->room);
    if (p->path[0] && (!ref || strcmp(p->path, ref->path))) sb_printf(b, " sample = \"%s\";", p->path);
    sb_printf(b, " }\n");
}

static void write_kit(Sb *b, const Kit *k, int standalone)
{
    Kit ref;
    int i, same = 1, has_ref = kit_builtin(&ref, k->name);
    if (has_ref) for (i = 0; i < CT_PADS; i++) {
        const Pad *p = &k->pad[i], *r = &ref.pad[i];
        if (strcmp(p->name, r->name) || p->model != r->model || p->tune != r->tune || p->decay != r->decay ||
            p->tone != r->tone || p->level != r->level || p->pan != r->pan || p->choke != r->choke ||
            p->crush != r->crush || p->wave != r->wave || p->room != r->room || strcmp(p->path, r->path)) same = 0;
    }
    if (has_ref && same && !standalone) { sb_printf(b, "kit \"%s\";\n\n", k->name); return; }
    sb_printf(b, "kit \"%s\" {\n", k->name);
    for (i = 0; i < CT_PADS; i++) write_pad(b, i, &k->pad[i], 0);
    sb_printf(b, "}\n\n");
}

static void write_inst(Sb *b, int i, const Inst *in)
{
    sb_printf(b, "inst %d \"%s\" {\n", i + 1, in->name);
    sb_printf(b, "    type = %s;", type_names[in->type % 3]);
    if (in->type == IT_KIT) { sb_printf(b, " vol = %d;\n}\n\n", in->vol); return; }
    if (in->type == IT_SAMPLE && in->sample_path[0]) sb_printf(b, " sample = \"%s\"; root = %d; loop = %d;", in->sample_path, in->root, in->loop);
    sb_printf(b, "\n    wave = %s; pw = %d; pwm = %d, %d;\n", wave_names[in->wave % W_COUNT], in->pw, in->pwm_rate, in->pwm_depth);
    sb_printf(b, "    filter = %s, %d, %d; fenv = %d, %d, %d; drive = %d;\n", ftype_names[in->ftype & 3], in->cutoff, in->res,
              in->fenv, in->fatk, in->fdec, in->drive);
    sb_printf(b, "    adsr = %d, %d, %d, %d; lfo = %s, %d, %d;\n", in->atk, in->dec, in->sus, in->rel,
              lfo_names[in->lfo_target % LT_COUNT], in->lfo_rate, in->lfo_depth);
    sb_printf(b, "    fm = %d, %d, %d; sub = %d; unison = %d, %d; glide = %d;\n", in->fm_ratio, in->fm_index, in->fm_dec,
              in->sub, in->unison, in->detune, in->glide);
    sb_printf(b, "    chord = %s; arp = %s, %d, %d, %d;\n", chord_names[in->chord % CH_COUNT], arp_names[in->arp % ARP_COUNT],
              in->arp_rate, in->arp_gate, in->arp_oct);
    sb_printf(b, "    vol = %d; pan = %d; transpose = %d; fine = %d; crush = %d; downsample = %d; send = %d;\n}\n\n",
              in->vol, in->pan, in->transpose, in->fine, in->crush, in->downsample, in->delay_send);
}

static int inst_used(const Song *s, int i)
{
    int t, p, r;
    Inst d;
    for (t = 0; t < CT_TRACKS; t++) if (s->track[t].inst == i + 1) return 1;
    for (p = 0; p < CT_MAX_PAT; p++) if (s->pat[p])
        for (r = 0; r < s->pat[p]->len; r++) for (t = 0; t < CT_TRACKS; t++) if (s->pat[p]->c[r][t].inst == i + 1) return 1;
    /* edited from the default? */
    {
        static const int presets[16] = {10, 1, 0, 4, 2, 3, 6, 9, 8, 5, 7, 12, 13, 11, 11, 11};
        inst_default(&d, i < 16 ? presets[i] : 0);
        return memcmp(&d, &s->inst[i], sizeof d) != 0;
    }
}

char *songfile_write(const Song *s, int *len)
{
    Sb b = {0, 0, 0, 0};
    int i, t, r;
    char nm[4];
    b.cap = 4096;
    b.buf = (char *)malloc((size_t)b.cap);
    if (!b.buf) return 0;
    b.buf[0] = 0;
    sb_printf(&b, "// %s - Calc-Tracker song (%s)\n\n", s->name, CT_VERSION);
    sb_printf(&b, "song \"%s\" {\n    bpm = %d; swing = %d; groove = %s; scale = %d; transpose = %d;\n",
              s->title, s->bpm, s->swing, groove_names[s->groove % GR_COUNT], s->steps_per_beat, s->transpose);
    sb_printf(&b, "    volume = %d; delay = %d, %d, %d; comp = %d, %d; clip = %d; crush = %d; downsample = %d;\n}\n\n",
              s->master_vol, s->delay_time, s->delay_fb, s->delay_mix, s->comp_thresh, s->comp_ratio, s->clip, s->crush, s->downsample);
    write_kit(&b, &s->kit, 0);
    for (i = 0; i < CT_MAX_INST; i++) if (inst_used(s, i)) write_inst(&b, i, &s->inst[i]);
    for (t = 0; t < CT_TRACKS; t++) {
        const Track *tr = &s->track[t];
        sb_printf(&b, "track %d \"%s\" { inst = %d; vol = %d; pan = %d; send = %d;", t + 1, tr->name, tr->inst, tr->vol, tr->pan, tr->delay_send);
        if (tr->mute) sb_printf(&b, " mute = 1;");
        if (tr->solo) sb_printf(&b, " solo = 1;");
        if (tr->crush) sb_printf(&b, " crush = %d;", tr->crush);
        if (tr->downsample) sb_printf(&b, " downsample = %d;", tr->downsample);
        sb_printf(&b, " euclid = %d, %d, %d; }\n", tr->euclid_hits, tr->euclid_steps, tr->euclid_rot);
    }
    sb_printf(&b, "\n");
    for (i = 0; i < CT_MAX_PAT; i++) {
        const Pattern *p = s->pat[i];
        if (!p) continue;
        sb_printf(&b, "pattern %d {\n    length = %d;\n", i, p->len);
        for (r = 0; r < p->len; r++) for (t = 0; t < CT_TRACKS; t++) {
            const Cell *c = &p->c[r][t];
            int ino;
            if (c->note == NOTE_EMPTY && !c->fx && !c->inst) continue;
            ino = c->inst ? c->inst : s->track[t].inst;
            if (c->note != NOTE_EMPTY && c->note != NOTE_OFF && ino >= 1 && ino <= CT_MAX_INST &&
                s->inst[ino - 1].type == IT_KIT && NOTE_MIDI(c->note) >= 36 && NOTE_MIDI(c->note) < 52)
                sb_printf(&b, "    %d: %d pad%d", r, t + 1, NOTE_MIDI(c->note) - 35);
            else sb_printf(&b, "    %d: %d %s", r, t + 1, note_name(c->note, nm));
            if (c->inst) sb_printf(&b, " %02d", c->inst);
            if (c->vel != VEL_DEFAULT) sb_printf(&b, " v%d", c->vel);
            if (c->prob && c->prob < 100) sb_printf(&b, " p%d", c->prob);
            if (c->len) sb_printf(&b, " l%d", c->len);
            if (c->fx) sb_printf(&b, " %c%02X", c->fx, c->fxv);
            sb_printf(&b, ";\n");
        }
        sb_printf(&b, "}\n\n");
    }
    for (i = 0; i < CT_MAX_CHAIN; i++) {
        int k, any = 0;
        for (k = 0; k < CT_CHAIN_LEN; k++) if (s->chain[i].e[k].used) any = 1;
        if (!any) continue;
        sb_printf(&b, "chain %d {", i);
        for (k = 0; k < CT_CHAIN_LEN; k++) {
            const ChainEntry *e = &s->chain[i].e[k];
            if (!e->used) continue;
            sb_printf(&b, " %d", e->pat);
            if (e->transpose) sb_printf(&b, " %+d", e->transpose);
            if (e->repeat > 1) sb_printf(&b, " x%d", e->repeat);
            sb_printf(&b, ",");
        }
        if (b.len && b.buf[b.len - 1] == ',') b.len--;
        sb_printf(&b, " }\n");
    }
    sb_printf(&b, "order {");
    for (i = 0; i < CT_ORDER_LEN && s->order[i] >= 0; i++) sb_printf(&b, "%s %d", i ? "," : "", s->order[i]);
    sb_printf(&b, " }\n");
    for (i = 0; i < CT_SCENES; i++) if (s->scene[i].used)
        sb_printf(&b, "scene %d { pattern = %d; mutes = 0x%02X; }\n", i + 1, s->scene[i].pat, s->scene[i].mutes);
    if (b.bad) { free(b.buf); return 0; }
    if (len) *len = b.len;
    return b.buf;
}

int songfile_save(const Song *s, const char *path)
{
    int len, ok;
    char *t = songfile_write(s, &len);
    if (!t) return 0;
    ok = vfs_save(path, t, len);
    free(t);
    return ok;
}

int kitfile_save(const Kit *k, const char *path)
{
    Sb b = {0, 0, 0, 0};
    int ok;
    b.cap = 2048;
    b.buf = (char *)malloc((size_t)b.cap);
    if (!b.buf) return 0;
    b.buf[0] = 0;
    sb_printf(&b, "// %s - Calc-Tracker drum kit\n\n", k->name);
    write_kit(&b, k, 1);
    ok = !b.bad && vfs_save(path, b.buf, b.len);
    free(b.buf);
    return ok;
}
