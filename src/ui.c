/* ui.c - the tracker: main loop, status bars, pattern view, step view,
 * prompts, the file browser and ':' commands.
 *
 * Pattern view (one row = one 1/16 step):
 *
 *   SONG: demo.song   T:120  O:4  PAT:03/16  BAR:4         >  CPU 23%
 *   BPM:120  Swing:0  Rec:*  Ch:1  Vol:7   groove straight  808
 *   ## Kick     Snare    Hats     Bass
 *   00 C-2 01 F ...
 *   [detail: the cell under the cursor in full]
 *   [Enter] Play  [F5] Play All  [i] Inst  [n] Step  [Ctrl+S] Save
 */
#include "ui.h"
#include "console.h"
#include "config.h"
#include "vfs.h"
#include "hal.h"
#include "editor.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <ctype.h>

UiState U;

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

Pattern *ui_pat(void)
{
    Pattern *p = song_pat(&g_song, U.pat);
    return p;
}

int ui_track_inst(int t)
{
    int i = g_song.track[t].inst;
    return (i < 1 || i > CT_MAX_INST) ? 1 : i;
}

int ui_track_is_kit(int t) { return g_song.inst[ui_track_inst(t) - 1].type == IT_KIT; }

/* the note a step toggle writes: the track's first note, a pad, or C-octave */
int ui_default_note(int t)
{
    Pattern *p = ui_pat();
    int r;
    if (p) for (r = 0; r < p->len; r++) {
        int n = p->c[r][t].note;
        if (n && n != NOTE_OFF) return n;
    }
    if (ui_track_is_kit(t)) {
        static const int def_pad[CT_TRACKS] = {1, 2, 4, 3, 5, 6, 7, 8};
        return 36 + def_pad[t];
    }
    return 12 * (U.octave + 1) + 1;
}

void ui_mark_dirty(void) { U.dirty = 1; }

void ui_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(U.msg, sizeof U.msg, fmt, ap);
    va_end(ap);
    U.msg_ms = hal_millis();
    U.redraw = 1;
}

void ui_keys_line(const char *s)
{
    int l = scr_line_keys();
    scr_clear_line(l, CA(COL_SFG, COL_SBG));
    scr_text(l, 0, s, CA(COL_SFG, COL_SBG));
}

static int key(void)
{
    int k = con_inkey();
    return k;
}

static int wait_key(void)
{
    int k;
    uint32_t t = hal_millis();
    int blink = 1;
    for (;;) {
        k = key();
        if (k >= 0) return k;
        if (hal_millis() - t > 500) { t = hal_millis(); blink = !blink; U.redraw = 1; return -2 - blink; }
        hal_sleep_ms(4);
    }
}

/* a one-line prompt on the key line; 1 = Enter, 0 = Esc */
int ui_prompt(const char *label, char *buf, int cap)
{
    int len = (int)strlen(buf), l = scr_line_keys(), blink = 1;
    for (;;) {
        int k, c0;
        scr_clear_line(l, CA(COL_FG, COL_SBG));
        c0 = scr_text(l, 0, label, CA(COL_ACCENT, COL_SBG));
        c0 = scr_text(l, c0, " ", CA(COL_FG, COL_SBG));
        {
            int off = len - (63 - c0);
            if (off < 0) off = 0;
            scr_text(l, c0, buf + off, CA(COL_FG, COL_SBG));
            scr_cursor(l, blink ? c0 + len - off : -1);
        }
        scr_flush();
        k = wait_key();
        if (k == -2 || k == -3) { blink = (k == -3); continue; }
        blink = 1;
        if (k == '\n' || k == '\r') { scr_cursor(-1, -1); U.redraw = 1; return 1; }
        if (k == KEY_ESC) { scr_cursor(-1, -1); U.redraw = 1; return 0; }
        if (k == '\b' || k == KEY_DEL) { if (len) buf[--len] = 0; continue; }
        if (k >= 32 && k < 127 && len < cap - 1) { buf[len++] = (char)k; buf[len] = 0; }
    }
}

int ui_confirm(const char *q)
{
    char b[4] = "";
    char lab[80];
    snprintf(lab, sizeof lab, "%s (y/n)", q);
    if (!ui_prompt(lab, b, sizeof b)) return 0;
    return b[0] == 'y' || b[0] == 'Y';
}

static int ext_ok(const char *name, const char *exts)
{
    const char *dot = strrchr(name, '.');
    char e[8];
    int i;
    if (!exts || !*exts) return 1;
    if (!dot) return 0;
    for (i = 0; i < 7 && dot[i + 1]; i++) e[i] = (char)tolower((unsigned char)dot[i + 1]);
    e[i] = 0;
    return strstr(exts, e) != 0;
}

/* a file list in the body; returns 1 with the chosen path */
int ui_browse(const char *dir, const char *exts, char *out, int cap, const char *title)
{
    vdirent *ents = (vdirent *)malloc(sizeof(vdirent) * 96);
    char cwd[VFS_PATH];
    int n = 0, sel = 0, top = 0, i;
    if (!ents) { ui_msg("out of memory"); return 0; }
    snprintf(cwd, sizeof cwd, "%s", dir);
    for (;;) {
        void *d;
        n = 0;
        if (strcmp(cwd, "/") != 0) { strcpy(ents[0].name, ".."); ents[0].isdir = 1; ents[0].size = 0; n = 1; }
        d = vfs_opendir(cwd);
        if (d) {
            vdirent e;
            while (n < 96 && vfs_readdir(d, &e)) if (e.isdir || ext_ok(e.name, exts)) ents[n++] = e;
            vfs_closedir(d);
        }
        if (sel >= n) sel = n ? n - 1 : 0;
        for (;;) {
            int rows = scr_body_rows(), k;
            ui_draw_status();
            scr_clear_line(SCR_HEADER, CA(COL_BAR, COL_BG));
            scr_printf(SCR_HEADER, 0, CA(COL_BAR, COL_BG), "%.12s %.27s", title, cwd);
            if (sel < top) top = sel;
            if (sel >= top + rows) top = sel - rows + 1;
            for (i = 0; i < rows; i++) {
                int l = SCR_BODY + i, e = top + i;
                scr_clear_line(l, CA(COL_FG, COL_BG));
                if (e >= n) continue;
                if (ents[e].isdir) scr_printf(l, 1, CA(COL_INST, COL_BG), "%-30.30s <DIR>", ents[e].name);
                else scr_printf(l, 1, CA(COL_FG, COL_BG), "%-30.30s %4uK", ents[e].name, (unsigned)((ents[e].size + 1023) / 1024));
                if (e == sel) scr_invert(l, 0, 40);
            }
            if (!n) scr_text(SCR_BODY, 1, vfs_mounted() ? "(empty)" : "(no SD card)", CA(COL_DIM, COL_BG));
            scr_clear_line(scr_line_detail(), CA(COL_FG, COL_BG));
            ui_keys_line("[Enter] Open  [Backspace] Up  [Esc] Cancel");
            scr_flush();
            k = wait_key();
            if (k < 0) continue;
            if (k == KEY_ESC) { U.redraw = 1; free(ents); return 0; }
            if (k == KEY_UP && sel > 0) sel--;
            else if (k == KEY_DOWN && sel < n - 1) sel++;
            else if (k == KEY_PGUP) { sel -= rows; if (sel < 0) sel = 0; }
            else if (k == KEY_PGDN) { sel += rows; if (sel >= n) sel = n - 1; if (sel < 0) sel = 0; }
            else if (k == '\b' && strcmp(cwd, "/") != 0) {
                char *s = strrchr(cwd, '/');
                if (s == cwd) cwd[1] = 0; else if (s) *s = 0;
                sel = 0; top = 0;
                break;
            } else if ((k == '\n' || k == '\r') && n) {
                if (ents[sel].isdir) {
                    if (!strcmp(ents[sel].name, "..")) { char *s = strrchr(cwd, '/'); if (s == cwd) cwd[1] = 0; else if (s) *s = 0; }
                    else { size_t L = strlen(cwd); snprintf(cwd + L, sizeof cwd - L, "%s%s", L > 1 ? "/" : "", ents[sel].name); }
                    sel = 0; top = 0;
                    break;
                }
                snprintf(out, (size_t)cap, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", ents[sel].name);
                U.redraw = 1;
                free(ents);
                return 1;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* clock: fast while playing, base when idle                           */
/* ------------------------------------------------------------------ */

static int clock_state = -1;

static void clock_update(void)
{
    int playing = g_seq.mode != PLAY_STOP;
    int want;
    if (playing) U.last_play_ms = hal_millis();
    if (!g_conf.idle_clock) want = 1;
    else want = playing || hal_millis() - U.last_play_ms < 3000;
    if (want == clock_state) return;
    clock_state = want;
    {
        int mhz = want && g_conf.cpu_mhz_play ? g_conf.cpu_mhz_play : g_conf.cpu_mhz;
        if (mhz && hal_cpu_khz() / 1000 != mhz && hal_set_cpu_mhz(mhz)) hal_audio_retime();
    }
}

/* ------------------------------------------------------------------ */
/* status bars                                                         */
/* ------------------------------------------------------------------ */

static const char *view_names[V_COUNT] = {"PATTERN", "STEP", "PADS", "INST", "KIT", "SONG", "PERFORM", "MIXER", "SAMPLER", "HELP"};

void ui_draw_status(void)
{
    int a = CA(COL_SFG, COL_SBG), hi = CA(COL_BAR, COL_SBG);
    int c, bar = 0, spbar = (g_song.steps_per_beat ? g_song.steps_per_beat : 4) * 4;
    int playing = g_seq.mode != PLAY_STOP;
    Pattern *p = ui_pat();
    int pat_shown = playing ? g_seq.pat : U.pat;
    scr_clear_line(SCR_STATUS1, a);
    scr_clear_line(SCR_STATUS2, a);
    if (playing) bar = g_seq.row > 0 ? (g_seq.row - 1) / spbar + 1 : 1;
    else bar = U.row / spbar + 1;
    c = scr_text(SCR_STATUS1, 0, "SONG: ", a);
    c = scr_printf(SCR_STATUS1, c, hi, "%-14.14s", g_song.name);
    c = scr_printf(SCR_STATUS1, c, a, " T:%d  O:%d  PAT:%02d/%02d  BAR:%d", g_song.bpm, U.octave, pat_shown,
                   song_pat_count(&g_song), bar);
    if (playing) {
        scr_put(SCR_STATUS1, 50, 0x10, CA(COL_INST, COL_SBG));
        scr_text(SCR_STATUS1, 51, g_seq.mode == PLAY_SONG ? "SONG" : "PAT", CA(COL_INST, COL_SBG));
    } else scr_text(SCR_STATUS1, 50, "STOP", CA(COL_DIM, COL_SBG));
    scr_printf(SCR_STATUS1, 56, a, "CPU%3d%%", audio_load());
    (void)p;
    c = scr_printf(SCR_STATUS2, 0, a, "BPM:%d  Swing:%d  Rec:", g_song.bpm, g_song.swing);
    scr_put(SCR_STATUS2, c, 0x07, g_rec ? CA(COL_REC, COL_SBG) : CA(COL_DIM, COL_SBG));
    c = scr_printf(SCR_STATUS2, c + 1, a, "  Ch:%d  Vol:%d", U.trk + 1, g_conf.volume / 11);
    c = scr_printf(SCR_STATUS2, c, CA(COL_DIM, COL_SBG), "  %s", ct_groove_name(g_song.groove));
    scr_printf(SCR_STATUS2, 46, CA(COL_ACCENT, COL_SBG), "%-8.8s", g_song.kit.name);
    scr_printf(SCR_STATUS2, 55, CA(COL_BAR, COL_SBG), "%-9s", view_names[U.view]);
    if (g_seq.qtail != g_seq.qhead) scr_printf(SCR_STATUS1, 43, CA(COL_FX, COL_SBG), "Q:%d", (int)(g_seq.qtail - g_seq.qhead));
    if (looper_state()) {
        static const char *ls[4] = {"", "ARM", "REC", "LOOP"};
        scr_text(SCR_STATUS2, 41, ls[looper_state() & 3], CA(COL_REC, COL_SBG));
    }
}

/* ------------------------------------------------------------------ */
/* the pattern view                                                    */
/* ------------------------------------------------------------------ */

static int page_rows(void)
{
    int rows = scr_body_rows(), b = g_conf.beat_every > 0 ? g_conf.beat_every : 4;
    int pr = rows - rows % b;
    return pr > 0 ? pr : rows;
}

static int ntracks_shown(void) { return U.wide ? 2 : 4; }
static int track_w(void) { return U.wide ? 18 : 9; }

static void sel_bounds(Sel *s)
{
    if (U.sel_on) {
        s->t0 = U.sel_t0 < U.trk ? U.sel_t0 : U.trk;
        s->t1 = U.sel_t0 < U.trk ? U.trk : U.sel_t0;
        s->r0 = U.sel_r0 < U.row ? U.sel_r0 : U.row;
        s->r1 = U.sel_r0 < U.row ? U.row : U.sel_r0;
    } else {
        Pattern *p = ui_pat();
        s->t0 = s->t1 = U.trk;
        s->r0 = 0;
        s->r1 = p ? p->len - 1 : 15;
    }
}

static void draw_cell(int l, int col, const Pattern *p, int r, int t, int held, int base_attr_bg, int is_cur_row)
{
    const Cell *c = &p->c[r][t];
    char nm[4];
    int bg = base_attr_bg;
    int ino = c->inst ? c->inst : ui_track_inst(t);
    int kit = ino >= 1 && ino <= CT_MAX_INST && g_song.inst[ino - 1].type == IT_KIT;
    int fg_note = COL_NOTE, x = col;
    int f;
    /* note */
    if (c->note == NOTE_EMPTY) {
        if (held) scr_text(l, x, held == 2 ? " | " : " : ", CA(COL_DIM, bg));
        else scr_text(l, x, "---", CA(COL_DIM, bg));
    } else if (c->note == NOTE_OFF) scr_text(l, x, "OFF", CA(COL_FX, bg));
    else if (kit && NOTE_MIDI(c->note) >= 36 && NOTE_MIDI(c->note) < 52) {
        scr_printf(l, x, CA(COL_ACCENT, bg), "%-3.3s", g_song.kit.pad[NOTE_MIDI(c->note) - 36].name);
    } else scr_text(l, x, note_name(c->note, nm), CA(fg_note, bg));
    x += 4;
    /* instrument */
    if (c->inst) scr_printf(l, x, CA(COL_INST, bg), "%02d", c->inst);
    else scr_text(l, x, "..", CA(COL_DIM, bg));
    x += 3;
    /* velocity (one hex digit = vel / 8) */
    if (c->vel != VEL_DEFAULT) scr_put(l, x, "0123456789ABCDEF"[c->vel >> 3], CA(COL_FG, bg));
    else scr_put(l, x, '.', CA(COL_DIM, bg));
    x += 1;
    if (U.wide) {
        x++;
        /* probability: '-' = 100%, 1-9 = 10-90% */
        if (c->prob && c->prob < 100) scr_put(l, x, '0' + (c->prob + 5) / 10 % 10 + (c->prob < 10 ? 0 : 0), CA(COL_FX, bg));
        else scr_put(l, x, '-', CA(COL_DIM, bg));
        x += 2;
        if (c->len) scr_printf(l, x, CA(COL_FG, bg), "%02d", c->len);
        else scr_text(l, x, "..", CA(COL_DIM, bg));
        x += 3;
        if (c->fx) scr_printf(l, x, CA(COL_FX, bg), "%c%02X", c->fx, c->fxv);
        else scr_text(l, x, "...", CA(COL_DIM, bg));
    } else if (c->fx) scr_put(l, x, '*', CA(COL_FX, bg));
    else if (c->prob && c->prob < 100) scr_put(l, x, '%', CA(COL_FX, bg));
    /* cursor */
    if (is_cur_row && t == U.trk) {
        static const int fpos[F_NFIELDS] = {0, 4, 7, 9, 11, 14, 15};
        static const int fw[F_NFIELDS] = {3, 2, 1, 1, 2, 1, 2};
        f = U.field;
        if (!U.wide && f > F_VEL) f = F_VEL;
        scr_attr(l, col + fpos[f], fw[f], CA(COL_BG, COL_CURSOR));
    }
}

static void draw_pattern(void)
{
    Pattern *p = ui_pat();
    int rows = scr_body_rows(), i, t, nt = ntracks_shown(), tw = track_w();
    int playing = g_seq.mode != PLAY_STOP && g_seq.pat == U.pat;
    int prow = playing ? (g_seq.row > 0 ? g_seq.row - 1 : 0) : -1;
    int held[CT_TRACKS], r;
    Sel s;
    if (!p) { scr_text(SCR_BODY, 0, "out of memory", CA(COL_REC, COL_BG)); return; }
    if (U.row >= p->len) U.row = p->len - 1;
    /* scrolling */
    if (playing && g_conf.follow && !U.sel_on) {
        if (g_conf.follow_page) { int pr = page_rows(); U.top = prow - prow % pr; }
        else U.top = prow - rows / 2;
    } else {
        if (U.row < U.top) U.top = U.row;
        if (U.row >= U.top + rows) U.top = U.row - rows + 1;
    }
    if (U.top > p->len - rows) U.top = p->len - rows;
    if (U.top < 0) U.top = 0;
    /* header */
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_text(SCR_HEADER, 0, "##", CA(COL_DIM, COL_BG));
    for (t = 0; t < nt; t++) {
        int tr = U.tleft + t, x = 3 + t * tw;
        const Track *T;
        int a;
        if (tr >= CT_TRACKS) break;
        T = &g_song.track[tr];
        a = tr == U.trk ? CA(COL_BAR, COL_BG) : CA(COL_FG, COL_BG);
        if (T->mute) a = CA(COL_DIM, COL_BG);
        scr_printf(SCR_HEADER, x, a, "%d%-*.*s", tr + 1, tw - 2, tw - 2, T->name);
        if (T->mute) scr_put(SCR_HEADER, x + tw - 2, 'M', CA(COL_REC, COL_BG));
        if (T->solo) scr_put(SCR_HEADER, x + tw - 2, 'S', CA(COL_INST, COL_BG));
    }
    /* held notes above the view, for the length display */
    for (t = 0; t < CT_TRACKS; t++) {
        held[t] = 0;
        for (r = 0; r < U.top; r++) {
            const Cell *c = &p->c[r][t];
            if (c->note == NOTE_OFF) held[t] = 0;
            else if (c->note) held[t] = ui_track_is_kit(t) && !c->inst ? 0 : (c->len ? -(r + c->len) : 1);
            else if (held[t] < 0 && r >= -held[t]) held[t] = 0;
        }
        if (held[t] < 0 && U.top >= -held[t]) held[t] = 0;
    }
    sel_bounds(&s);
    for (i = 0; i < rows; i++) {
        int l = SCR_BODY + i;
        r = U.top + i;
        scr_clear_line(l, CA(COL_FG, COL_BG));
        if (r >= p->len) continue;
        {
            int bar = g_conf.bar_every > 0 && r % g_conf.bar_every == 0;
            int beat = g_conf.beat_every > 0 && r % g_conf.beat_every == 0;
            int na = bar ? CA(COL_BAR, COL_BG) : beat ? CA(COL_BEAT, COL_BG) : CA(COL_DIM, COL_BG);
            scr_printf(l, 0, na, "%02d", r);
        }
        for (t = 0; t < nt; t++) {
            int tr = U.tleft + t, x = 3 + t * tw, bg = COL_BG, hd = 0;
            const Cell *c;
            if (tr >= CT_TRACKS) break;
            c = &p->c[r][tr];
            /* note length: rows a note still sounds */
            if (c->note == NOTE_OFF) held[tr] = 0;
            else if (c->note) held[tr] = (ui_track_is_kit(tr) && !c->inst) ? 0 : (c->len ? -(r + c->len) : 1);
            else {
                if (held[tr] < 0) { hd = r < -held[tr] ? 2 : 0; if (!hd) held[tr] = 0; }
                else if (held[tr] > 0) hd = 1;
            }
            if (U.sel_on && tr >= s.t0 && tr <= s.t1 && r >= s.r0 && r <= s.r1) bg = COL_SEL;
            draw_cell(l, x, p, r, tr, c->note ? 0 : hd, bg, r == U.row);
        }
        /* bar lines in bold yellow */
        if (g_conf.bar_every > 0 && r % g_conf.bar_every == 0 && r != prow) scr_put(l, 2, 0xB3, CA(COL_BAR, COL_BG));
        else if (g_conf.beat_every > 0 && r % g_conf.beat_every == 0 && r != prow) scr_put(l, 2, 0xB3, CA(COL_BEAT, COL_BG));
        if (r == prow) {
            if (g_conf.playhead == 0) scr_invert(l, 0, 40);
            else {
                int c2;
                for (c2 = 0; c2 < 40; c2++) {
                    /* bright: the row's text in the playhead colour on its own background */
                    scr_attr(l, c2, 1, CA(COL_PLAY, COL_PLAYBG));
                }
            }
            scr_put(l, 2, 0x10, g_conf.playhead == 0 ? CA(COL_BG, COL_PLAY) : CA(COL_PLAY, COL_PLAYBG));
        }
    }
    /* detail line */
    {
        int dl = scr_line_detail();
        const Cell *c = &p->c[U.row][U.trk];
        int ino = c->inst ? c->inst : ui_track_inst(U.trk);
        char nm[4];
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else {
            int x = scr_printf(dl, 0, CA(COL_DIM, COL_BG), "T%d ", U.trk + 1);
            x = scr_printf(dl, x, CA(COL_NOTE, COL_BG), "%s ", note_name(c->note, nm));
            x = scr_printf(dl, x, CA(COL_INST, COL_BG), "i%02d %-8.8s ", ino, g_song.inst[ino - 1].name);
            x = scr_printf(dl, x, CA(COL_FG, COL_BG), "v%-3d p%d%% l%s ", c->vel == VEL_DEFAULT ? 100 : c->vel,
                           c->prob ? c->prob : 100, c->len ? "" : "--");
            if (c->len) x = scr_printf(dl, x - 3, CA(COL_FG, COL_BG), "%-2d ", c->len);
            if (c->fx) x = scr_printf(dl, x, CA(COL_FX, COL_BG), "%c%02X ", c->fx, c->fxv);
            if (U.sel_on) scr_printf(dl, 50, CA(COL_ACCENT, COL_BG), "SEL %dx%d", s.t1 - s.t0 + 1, s.r1 - s.r0 + 1);
            else scr_printf(dl, 52, CA(COL_DIM, COL_BG), "len %d st%d", p->len, U.step);
        }
    }
    ui_keys_line("[Enter] Play  [F5] Play All  [i] Inst  [n] Step  [Ctrl+S] Save");
}

static void move_cursor(int dr, int dt)
{
    Pattern *p = ui_pat();
    int nt = ntracks_shown();
    if (!p) return;
    U.row += dr;
    if (U.row < 0) U.row = p->len - 1;
    if (U.row >= p->len) U.row = 0;
    if (dt) {
        U.trk += dt;
        if (U.trk < 0) U.trk = 0;
        if (U.trk >= CT_TRACKS) U.trk = CT_TRACKS - 1;
    }
    if (U.trk < U.tleft) U.tleft = U.trk;
    if (U.trk >= U.tleft + nt) U.tleft = U.trk - nt + 1;
}

static void field_move(int d)
{
    int maxf = U.wide ? F_FXV : F_VEL;
    U.field += d;
    if (U.field < 0) {
        if (U.trk > 0) { U.trk--; U.field = maxf; move_cursor(0, 0); } else U.field = 0;
    } else if (U.field > maxf) {
        if (U.trk < CT_TRACKS - 1) { U.trk++; U.field = 0; move_cursor(0, 0); } else U.field = maxf;
    }
}

static void preview(int t, int note, int vel)
{
    eng_live_note(t, note, vel, 0);
}

static void advance(void) { if (U.step) move_cursor(U.step, 0); }

static int hexval(int k)
{
    if (k >= '0' && k <= '9') return k - '0';
    if (k >= 'a' && k <= 'f') return k - 'a' + 10;
    if (k >= 'A' && k <= 'F') return k - 'A' + 10;
    return -1;
}

static void edit_key(int k)
{
    Pattern *p = ui_pat();
    Cell *c;
    int kit, h;
    if (!p) return;
    c = &p->c[U.row][U.trk];
    kit = ui_track_is_kit(U.trk);
    switch (U.field) {
    case F_NOTE: {
        int n = -1;
        if (kit) {
            static const char sh[] = "!@#$%^";
            const char *q = strchr(sh, k);
            if (k >= '1' && k <= '9') n = 36 + (k - '0');
            else if (k == '0') n = 36 + 10;
            else if (q && k) n = 36 + 11 + (int)(q - sh);
        } else {
            static const int base[7] = {9, 11, 0, 2, 4, 5, 7};
            if (k >= 'a' && k <= 'g') n = 12 * (U.octave + 1) + base[k - 'a'] + 1;
            else if (k >= 'A' && k <= 'G') n = 12 * (U.octave + 1) + base[k - 'A'] + 2;
            else if (k >= '0' && k <= '9' && c->note && c->note != NOTE_OFF) {
                int m = NOTE_MIDI(c->note) % 12;
                n = 12 * (k - '0' + 1) + m + 1;
                U.octave = k - '0';
                if (n > 128) n = 128;
            }
        }
        if (k == '=' || k == '`') { c->note = NOTE_OFF; ui_mark_dirty(); advance(); return; }
        if (n > 0) {
            c->note = (uint8_t)n;
            if (!c->inst && !kit) { /* track default instrument */ }
            ui_mark_dirty();
            preview(U.trk, n, c->vel == VEL_DEFAULT ? 100 : c->vel);
            if (!(k >= '0' && k <= '9') || kit) advance();
        }
        return;
    }
    case F_INST:
        if (k >= '0' && k <= '9') {
            int v = (c->inst % 10) * 10 + (k - '0');
            if (v > CT_MAX_INST) v = k - '0';
            c->inst = (uint8_t)v;
            ui_mark_dirty();
        }
        return;
    case F_VEL:
        if ((h = hexval(k)) >= 0) { c->vel = (uint8_t)(h * 8 + 7); ui_mark_dirty(); advance(); }
        return;
    case F_PROB:
        if (k >= '1' && k <= '9') { c->prob = (uint8_t)((k - '0') * 10); ui_mark_dirty(); advance(); }
        else if (k == '0' || k == '-') { c->prob = 100; ui_mark_dirty(); advance(); }
        return;
    case F_LEN:
        if (k >= '0' && k <= '9') { int v = (c->len % 10) * 10 + (k - '0'); if (v > 64) v = k - '0'; c->len = (uint8_t)v; ui_mark_dirty(); }
        return;
    case F_FX:
        if (k >= 'a' && k <= 'z') k -= 32;
        if (k >= 'A' && k <= 'Z') { c->fx = (uint8_t)k; ui_mark_dirty(); U.field = F_FXV; }
        return;
    case F_FXV:
        if ((h = hexval(k)) >= 0) { c->fxv = (uint8_t)(((c->fxv << 4) | h) & 0xFF); ui_mark_dirty(); }
        return;
    }
}

static void clear_field(void)
{
    Pattern *p = ui_pat();
    Cell *c;
    if (!p) return;
    c = &p->c[U.row][U.trk];
    switch (U.field) {
    case F_NOTE: c->note = NOTE_EMPTY; c->inst = 0; c->vel = VEL_DEFAULT; c->len = 0; break;
    case F_INST: c->inst = 0; break;
    case F_VEL: c->vel = VEL_DEFAULT; break;
    case F_PROB: c->prob = 100; break;
    case F_LEN: c->len = 0; break;
    default: c->fx = 0; c->fxv = 0; break;
    }
    ui_mark_dirty();
}

void ui_play_toggle(int mode)
{
    if (g_seq.mode != PLAY_STOP) { eng_stop(); return; }
    if (!audio_running()) audio_start();
    clock_update();
    if (mode == PLAY_SONG) eng_play(PLAY_SONG, U.song_col == 0 ? U.order_row : 0, 0);
    else eng_play(PLAY_PATTERN, U.pat, 0);
}

static void edit_op(int which)
{
    Pattern *p = ui_pat();
    Sel s;
    if (!p) return;
    sel_bounds(&s);
    pat_undo_save(p, U.pat);
    switch (which) {
    case 'c': pat_copy(p, s); ui_msg("copied %d x %d", s.t1 - s.t0 + 1, s.r1 - s.r0 + 1); return;
    case 'x': pat_copy(p, s); pat_clear(p, s); ui_msg("cut"); break;
    case 'v': pat_paste(p, U.trk, U.row); ui_msg("pasted"); break;
    case 'd':
        if (U.sel_on) { pat_duplicate(p, s); ui_msg("duplicated rows %d-%d", s.r0, s.r1); }
        else if (p->len < CT_MAX_STEPS) { pat_double(p); ui_msg("pattern doubled to %d steps", p->len); }
        break;
    case 'r': pat_reverse(p, s); ui_msg("reversed"); break;
    case 'g': {
        int kit = ui_track_is_kit(s.t0);
        pat_randomize(p, s, kit ? 40 : 30, kit, 12 * (U.octave + 1), 0);
        ui_msg("randomized");
        break;
    }
    case '+': pat_transpose(p, s, 1); break;
    case '-': pat_transpose(p, s, -1); break;
    case '*': pat_transpose(p, s, 12); break;
    case '/': pat_transpose(p, s, -12); break;
    case 'f': {
        int spbar = (g_song.steps_per_beat ? g_song.steps_per_beat : 4) * 4;
        int from = p->len - spbar < 0 ? 0 : p->len - spbar;
        pat_fill(p, U.trk, U.sel_on ? s.r0 : from, ui_default_note(U.trk), 0, 0);
        ui_msg("fill on track %d", U.trk + 1);
        break;
    }
    }
    ui_mark_dirty();
}

static void euclid_prompt(int t)
{
    char b[32];
    int h, s, r;
    Track *T = &g_song.track[t];
    Pattern *p = ui_pat();
    snprintf(b, sizeof b, "%d %d %d", T->euclid_hits, T->euclid_steps, T->euclid_rot);
    if (!p || !ui_prompt("Euclid hits steps rotate:", b, sizeof b)) return;
    if (sscanf(b, "%d %d %d", &h, &s, &r) < 2) { ui_msg("need: hits steps [rotate]"); return; }
    if (sscanf(b, "%d %d %d", &h, &s, &r) < 3) r = 0;
    pat_undo_save(p, U.pat);
    T->euclid_hits = (uint8_t)h; T->euclid_steps = (uint8_t)s; T->euclid_rot = (uint8_t)r;
    pat_euclid(p, t, h, s, r, ui_default_note(t), 0, 110);
    ui_mark_dirty();
    ui_msg("euclid(%d,%d) rot %d on track %d", h, s, r, t + 1);
}

static int pattern_key(int k)
{
    Pattern *p = ui_pat();
    if (!p) return 0;
    switch (k) {
    case KEY_UP: U.sel_on = 0; move_cursor(-1, 0); return 1;
    case KEY_DOWN: U.sel_on = 0; move_cursor(1, 0); return 1;
    case KEY_LEFT: U.sel_on = 0; field_move(-1); return 1;
    case KEY_RIGHT: U.sel_on = 0; field_move(1); return 1;
    case KEY_SUP: case KEY_SDOWN: case KEY_SLEFT: case KEY_SRIGHT:
        if (!U.sel_on) { U.sel_on = 1; U.sel_r0 = U.row; U.sel_t0 = U.trk; }
        if (k == KEY_SUP && U.row > 0) U.row--;
        if (k == KEY_SDOWN && U.row < p->len - 1) U.row++;
        if (k == KEY_SLEFT) move_cursor(0, -1);
        if (k == KEY_SRIGHT) move_cursor(0, 1);
        if (U.row < U.top) U.top = U.row;
        return 1;
    case KEY_PGUP: move_cursor(-page_rows(), 0); if (U.row < 0) U.row = 0; return 1;
    case KEY_PGDN: { int r = U.row + page_rows(); U.row = r >= p->len ? p->len - 1 : r; return 1; }
    case KEY_HOME: U.row = 0; return 1;
    case KEY_END: U.row = p->len - 1; return 1;
    case '\t': U.wide = !U.wide; if (!U.wide && U.field > F_VEL) U.field = F_VEL; move_cursor(0, 0); return 1;
    case ' ': g_rec = !g_rec; ui_msg(g_rec ? "record (edit) on" : "record (edit) off"); return 1;
    case 'i': U.inst = p->c[U.row][U.trk].inst ? p->c[U.row][U.trk].inst : ui_track_inst(U.trk);
        U.view = g_song.inst[U.inst - 1].type == IT_KIT ? V_KIT : V_INST; return 1;
    case 'n': U.view = V_STEP; U.step_trk = U.trk; U.step_col = U.row; return 1;
    case 'm': g_song.track[U.trk].mute = !g_song.track[U.trk].mute; ui_mark_dirty(); return 1;
    case 's': g_song.track[U.trk].solo = !g_song.track[U.trk].solo; ui_mark_dirty(); return 1;
    case '[': if (U.octave > 0) U.octave--; return 1;
    case ']': if (U.octave < 8) U.octave++; return 1;
    case '<': if (U.pat > 0) { U.pat--; U.row = 0; } return 1;
    case '>': if (U.pat < CT_MAX_PAT - 1) { U.pat++; if (!ui_pat()) U.pat--; U.row = 0; } return 1;
    case '+': case '-': case '*': case '/': edit_op(k); return 1;
    case '.': case KEY_DEL: if (g_rec) { clear_field(); if (k == '.') advance(); } return 1;
    case '\b': if (g_rec) { clear_field(); move_cursor(-1, 0); } return 1;
    case KEY_CTRL('c'): edit_op('c'); return 1;
    case KEY_CTRL('x'): edit_op('x'); return 1;
    case KEY_CTRL('v'): edit_op('v'); return 1;
    case KEY_CTRL('d'): edit_op('d'); return 1;
    case KEY_CTRL('r'): edit_op('r'); return 1;
    case KEY_CTRL('g'): edit_op('g'); return 1;
    case KEY_CTRL('f'): edit_op('f'); return 1;
    case KEY_CTRL('e'): euclid_prompt(U.trk); return 1;
    case KEY_CTRL('z'): { int r = pat_undo(&g_song); if (r >= 0) { U.pat = r; ui_msg("undo"); } return 1; }
    case KEY_CTRL('l'): {
        int n = p->len >= 64 ? 16 : p->len + 16;
        p->len = n; ui_mark_dirty(); ui_msg("pattern length %d", n); return 1;
    }
    }
    if (k >= 32 && k < 127) {
        if (g_rec) edit_key(k);
        else if (U.field == F_NOTE) {
            /* not recording: the keys just play */
            int saved = U.field, d = U.dirty;
            Pattern *pp = ui_pat();
            Cell keep = pp->c[U.row][U.trk];
            int oldrow = U.row;
            edit_key(k);
            pp->c[oldrow][U.trk] = keep;
            U.row = oldrow;
            U.field = saved;
            U.dirty = d;            /* nothing changed */
        }
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* the step (x0x) view: tracks x steps                                 */
/* ------------------------------------------------------------------ */

static void draw_step(void)
{
    Pattern *p = ui_pat();
    int t, s, page, span = 32, playing = g_seq.mode != PLAY_STOP && g_seq.pat == U.pat;
    int prow = playing ? (g_seq.row > 0 ? g_seq.row - 1 : 0) : -1;
    if (!p) return;
    if (U.step_col >= p->len) U.step_col = p->len - 1;
    page = U.step_col / span;
    if (playing && g_conf.follow) page = prow / span;
    scr_clear_line(SCR_HEADER, CA(COL_DIM, COL_BG));
    scr_printf(SCR_HEADER, 0, CA(COL_DIM, COL_BG), "TRK   ");
    for (s = 0; s < span && page * span + s < p->len; s++) {
        int st = page * span + s;
        int a = st % 16 == 0 ? CA(COL_BAR, COL_BG) : st % 4 == 0 ? CA(COL_BEAT, COL_BG) : CA(COL_DIM, COL_BG);
        scr_put(SCR_HEADER, 6 + s, st % 4 == 0 ? '0' + (st / 4) % 10 : 0xFA, a);
    }
    for (t = 0; t < scr_body_rows(); t++) scr_clear_line(SCR_BODY + t, CA(COL_FG, COL_BG));
    for (t = 0; t < CT_TRACKS; t++) {
        int l = SCR_BODY + t * 2;
        const Track *T = &g_song.track[t];
        int a = t == U.step_trk ? CA(COL_BAR, COL_BG) : CA(COL_FG, COL_BG);
        int held = 0;
        if (T->mute) a = CA(COL_DIM, COL_BG);
        scr_printf(l, 0, a, "%d%-4.4s", t + 1, T->name);
        if (T->mute) scr_put(l, 5, 'M', CA(COL_REC, COL_BG));
        if (T->solo) scr_put(l, 5, 'S', CA(COL_INST, COL_BG));
        for (s = 0; s < page * span; s++) {
            const Cell *c = &p->c[s][t];
            if (c->note == NOTE_OFF) held = 0; else if (c->note) held = c->len ? s + c->len : (ui_track_is_kit(t) ? 0 : 999);
        }
        for (s = 0; s < span && page * span + s < p->len; s++) {
            int st = page * span + s;
            const Cell *c = &p->c[st][t];
            int ch, ca;
            if (c->note && c->note != NOTE_OFF) {
                int v = c->vel == VEL_DEFAULT ? 100 : c->vel;
                ch = v >= 100 ? 0xDB : v >= 64 ? 0xB2 : 0xB1;
                ca = c->prob && c->prob < 100 ? CA(COL_FX, COL_BG) : CA(ui_track_is_kit(t) ? COL_ACCENT : COL_NOTE, COL_BG);
                held = c->len ? st + c->len : (ui_track_is_kit(t) ? 0 : 999);
            } else if (c->note == NOTE_OFF) { ch = 'x'; ca = CA(COL_FX, COL_BG); held = 0; }
            else if (held > st) { ch = '='; ca = CA(COL_DIM, COL_BG); }
            else { ch = st % 4 == 0 ? 0xF9 : 0xFA; ca = CA(st % 16 == 0 ? COL_BEAT : COL_DIM, COL_BG); }
            if (st == prow) ca = CA(COL_BG, COL_PLAY);
            if (t == U.step_trk && st == U.step_col) ca = CA(COL_BG, COL_CURSOR);
            scr_put(l, 6 + s, ch, ca);
        }
        /* a level meter under the track */
        {
            int lv = g_seq.track_level[t] * 30 / 16000, i;
            if (lv > 30) lv = 30;
            for (i = 0; i < lv; i++) scr_put(l + 1, 6 + i, 0xC4, CA(i > 24 ? COL_REC : COL_INST, COL_BG));
        }
    }
    {
        int dl = scr_line_detail();
        const Cell *c = &p->c[U.step_col][U.step_trk];
        char nm[4];
        scr_clear_line(dl, CA(COL_FG, COL_BG));
        if (U.msg[0] && hal_millis() - U.msg_ms < 2500) scr_text(dl, 0, U.msg, CA(COL_BAR, COL_BG));
        else scr_printf(dl, 0, CA(COL_FG, COL_BG), "T%d step %02d %s v%d p%d%%  page %d/%d  len %d", U.step_trk + 1, U.step_col,
                        note_name(c->note, nm), c->vel == VEL_DEFAULT ? 100 : c->vel, c->prob ? c->prob : 100, page + 1,
                        (p->len + span - 1) / span, p->len);
    }
    ui_keys_line("[Spc] Hit [1-9] Vel [p] Prob [e] Euclid [f] Fill [n] Back");
}

static int step_key(int k)
{
    Pattern *p = ui_pat();
    Cell *c;
    if (!p) return 0;
    c = &p->c[U.step_col][U.step_trk];
    switch (k) {
    case KEY_LEFT: U.step_col = U.step_col > 0 ? U.step_col - 1 : p->len - 1; return 1;
    case KEY_RIGHT: U.step_col = U.step_col < p->len - 1 ? U.step_col + 1 : 0; return 1;
    case KEY_UP: if (U.step_trk > 0) U.step_trk--; U.trk = U.step_trk; return 1;
    case KEY_DOWN: if (U.step_trk < CT_TRACKS - 1) U.step_trk++; U.trk = U.step_trk; return 1;
    case KEY_PGUP: U.step_col = U.step_col >= 32 ? U.step_col - 32 : 0; return 1;
    case KEY_PGDN: U.step_col = U.step_col + 32 < p->len ? U.step_col + 32 : p->len - 1; return 1;
    case ' ':
        pat_undo_save(p, U.pat);
        if (c->note && c->note != NOTE_OFF) { c->note = NOTE_EMPTY; c->vel = VEL_DEFAULT; c->inst = 0; c->len = 0; }
        else { c->note = (uint8_t)ui_default_note(U.step_trk); c->vel = VEL_DEFAULT; preview(U.step_trk, c->note, 100); }
        ui_mark_dirty();
        return 1;
    case 'p': {
        static const int pr[5] = {100, 75, 50, 25, 10};
        int i, cur = c->prob ? c->prob : 100;
        for (i = 0; i < 5 && pr[i] != cur; i++) {}
        c->prob = (uint8_t)pr[(i + 1) % 5];
        ui_msg("probability %d%%", c->prob);
        ui_mark_dirty();
        return 1;
    }
    case 'e': euclid_prompt(U.step_trk); return 1;
    case 'f': U.trk = U.step_trk; edit_op('f'); return 1;
    case 'm': g_song.track[U.step_trk].mute = !g_song.track[U.step_trk].mute; return 1;
    case 's': g_song.track[U.step_trk].solo = !g_song.track[U.step_trk].solo; return 1;
    case 'n': case KEY_ESC: U.view = V_PATTERN; U.trk = U.step_trk; U.row = U.step_col; return 1;
    case '=': case 'l': c->len = (uint8_t)(c->len < 16 ? c->len + 1 : 0); ui_mark_dirty(); return 1;
    case '<': if (U.pat > 0) U.pat--; return 1;
    case '>': if (U.pat < CT_MAX_PAT - 1) { U.pat++; if (!ui_pat()) U.pat--; } return 1;
    case KEY_CTRL('l'): p->len = p->len >= 64 ? 16 : p->len + 16; ui_mark_dirty(); return 1;
    }
    if (k >= '1' && k <= '9') {
        if (!c->note || c->note == NOTE_OFF) c->note = (uint8_t)ui_default_note(U.step_trk);
        c->vel = (uint8_t)((k - '0') * 127 / 9);
        ui_mark_dirty();
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */

static void mkdirs(void)
{
    vfs_mkdir("/CT");
    vfs_mkdir(g_conf.song_dir);
    vfs_mkdir(g_conf.wip_dir);
    vfs_mkdir(g_conf.kit_dir);
    vfs_mkdir(g_conf.sample_dir);
    vfs_mkdir(g_conf.loop_dir);
}

void ui_save_song(int quiet)
{
    char path[VFS_PATH];
    if (!vfs_mounted()) { ui_msg("no SD card"); return; }
    mkdirs();
    if (!strstr(g_song.name, ".song")) {
        size_t L = strlen(g_song.name);
        if (L + 6 < sizeof g_song.name) strcat(g_song.name, ".song");
    }
    snprintf(path, sizeof path, "%s/%s", g_conf.wip_dir, g_song.name);
    if (songfile_save(&g_song, path)) {
        U.dirty = 0;
        U.last_save_ms = hal_millis();
        snprintf(g_conf.last_song, sizeof g_conf.last_song, "%s", path);
        if (!quiet) { ui_msg("saved %s", path); ui_beep(); }
    } else ui_msg("save failed: %s", vfs_error());
}

void ui_load_song(const char *path)
{
    char err[96];
    const char *dot = strrchr(path, '.');
    if (dot && (!strcmp(dot, ".wav") || !strcmp(dot, ".WAV"))) {
        ui_msg("playing %s (any key stops)", vfs_basename(path));
        scr_flush();
        audio_play_wav(path, 0);
        return;
    }
    eng_stop();
    if (songfile_load(&g_song, path, err, sizeof err)) {
        U.pat = 0; U.row = 0; U.trk = 0; U.top = 0; U.dirty = 0;
        snprintf(g_conf.last_song, sizeof g_conf.last_song, "%s", path);
        ui_msg("loaded %s", path);
    } else { ui_msg("%s", err); ui_beep(); }
}

static void edit_as_text(void)
{
    char path[VFS_PATH], err[96];
    if (!vfs_mounted()) { ui_msg("no SD card"); return; }
    ui_save_song(1);
    snprintf(path, sizeof path, "%s/%s", g_conf.wip_dir, g_song.name);
    con_invalidate();
    con_clear();
    editor_run(path);
    if (!songfile_load(&g_song, path, err, sizeof err)) {
        ui_msg("%s - fix it with :edit", err);
        ui_beep();
    } else ui_msg("reloaded %s", g_song.name);
    scr_invalidate();
}

/* ------------------------------------------------------------------ */
/* ':' commands                                                        */
/* ------------------------------------------------------------------ */

static void render_progress(int pct)
{
    int dl = scr_line_detail();
    scr_clear_line(dl, CA(COL_FG, COL_BG));
    scr_printf(dl, 0, CA(COL_BAR, COL_BG), "rendering... %d%%", pct);
    scr_flush();
}

void ui_command(const char *line)
{
    char cmd[24] = "", a1[64] = "", a2[32] = "", a3[32] = "";
    int n = sscanf(line, "%23s %63s %31s %31s", cmd, a1, a2, a3);
    Pattern *p = ui_pat();
    if (n <= 0) return;
    if (!strcmp(cmd, "bpm") || !strcmp(cmd, "tempo")) { int v = atoi(a1); if (v >= 20 && v <= 400) g_song.bpm = v; ui_mark_dirty(); }
    else if (!strcmp(cmd, "swing")) { g_song.swing = atoi(a1); if (g_song.groove == GR_STRAIGHT && g_song.swing) g_song.groove = GR_SWING; ui_mark_dirty(); }
    else if (!strcmp(cmd, "groove")) {
        int g = ct_groove_find(a1);
        if (g < 0) ui_msg("grooves: straight swing shuffle dotted triplet human push lazy");
        else { g_song.groove = g; g_song.steps_per_beat = g == GR_TRIPLET ? 3 : (g_song.steps_per_beat == 3 ? 4 : g_song.steps_per_beat); ui_mark_dirty(); }
    }
    else if (!strcmp(cmd, "scale")) { int v = atoi(a1); if (v >= 1 && v <= 8) g_song.steps_per_beat = v; ui_mark_dirty(); }
    else if (!strcmp(cmd, "len") || !strcmp(cmd, "length")) { int v = atoi(a1); if (p && v >= 1 && v <= 64) p->len = v; ui_mark_dirty(); }
    else if (!strcmp(cmd, "pat")) { int v = atoi(a1); if (v >= 0 && v < CT_MAX_PAT && song_pat(&g_song, v)) { U.pat = v; U.row = 0; } }
    else if (!strcmp(cmd, "euclid")) {
        if (p) {
            int h = atoi(a1), s = n > 2 ? atoi(a2) : 16, r = n > 3 ? atoi(a3) : 0;
            pat_undo_save(p, U.pat);
            pat_euclid(p, U.trk, h, s, r, ui_default_note(U.trk), 0, 110);
            ui_mark_dirty();
        }
    }
    else if (!strcmp(cmd, "fill")) { if (p) { int st = n > 1 ? atoi(a1) : 0; int spbar = g_song.steps_per_beat * 4; pat_undo_save(p, U.pat); pat_fill(p, U.trk, p->len - spbar, ui_default_note(U.trk), 0, st); ui_mark_dirty(); } }
    else if (!strcmp(cmd, "rand")) { if (p) { Sel s; int d = n > 1 ? atoi(a1) : 35; sel_bounds(&s); pat_undo_save(p, U.pat); pat_randomize(p, s, d, ui_track_is_kit(s.t0), 12 * (U.octave + 1), 0); ui_mark_dirty(); } }
    else if (!strcmp(cmd, "rev")) edit_op('r');
    else if (!strcmp(cmd, "dup")) edit_op('d');
    else if (!strcmp(cmd, "double")) { if (p) { pat_double(p); ui_mark_dirty(); } }
    else if (!strcmp(cmd, "tr") || !strcmp(cmd, "transpose")) { if (p) { Sel s; sel_bounds(&s); pat_undo_save(p, U.pat); pat_transpose(p, s, atoi(a1)); ui_mark_dirty(); } }
    else if (!strcmp(cmd, "clear")) { if (p) { Sel s; sel_bounds(&s); pat_undo_save(p, U.pat); pat_clear(p, s); ui_mark_dirty(); } }
    else if (!strcmp(cmd, "oct")) { int v = atoi(a1); if (v >= 0 && v <= 8) U.octave = v; }
    else if (!strcmp(cmd, "step")) { int v = atoi(a1); if (v >= 0 && v <= 16) U.step = v; }
    else if (!strcmp(cmd, "kit")) {
        char path[VFS_PATH], err[80];
        if (kit_builtin(&g_song.kit, a1)) { kit_load_samples(&g_song.kit); ui_msg("kit %s", a1); }
        else {
            snprintf(path, sizeof path, "%s/%s%s", g_conf.kit_dir, a1, strstr(a1, ".kit") ? "" : ".kit");
            if (kitfile_load(&g_song.kit, path, err, sizeof err)) { kit_load_samples(&g_song.kit); ui_msg("kit %s", path); }
            else ui_msg("%s", err);
        }
        ui_mark_dirty();
    }
    else if (!strcmp(cmd, "name")) { if (a1[0]) { snprintf(g_song.name, sizeof g_song.name, "%s%s", a1, strstr(a1, ".song") ? "" : ".song"); ui_mark_dirty(); } }
    else if (!strcmp(cmd, "title")) { const char *t = strchr(line, ' '); if (t) snprintf(g_song.title, sizeof g_song.title, "%s", t + 1); ui_mark_dirty(); }
    else if (!strcmp(cmd, "save") || !strcmp(cmd, "w")) {
        if (a1[0]) snprintf(g_song.name, sizeof g_song.name, "%s%s", a1, strstr(a1, ".song") ? "" : ".song");
        ui_save_song(0);
    }
    else if (!strcmp(cmd, "load") || !strcmp(cmd, "open")) {
        char path[VFS_PATH];
        if (a1[0]) {
            if (a1[0] == '/') snprintf(path, sizeof path, "%s", a1);
            else snprintf(path, sizeof path, "%s/%s%s", g_conf.wip_dir, a1, strchr(a1, '.') ? "" : ".song");
            ui_load_song(path);
        } else if (ui_browse(g_conf.wip_dir, "song wav", path, sizeof path, "Open")) ui_load_song(path);
    }
    else if (!strcmp(cmd, "new")) {
        if (!U.dirty || ui_confirm("Discard unsaved changes?")) { eng_stop(); eng_lock_for_edit(); song_init(&g_song); eng_unlock(); kit_load_samples(&g_song.kit); U.pat = 0; U.row = 0; U.dirty = 0; }
    }
    else if (!strcmp(cmd, "demo")) { eng_stop(); song_demo(&g_song); U.pat = 0; U.row = 0; }
    else if (!strcmp(cmd, "render") || !strcmp(cmd, "export")) {
        char path[VFS_PATH], base[40];
        int ok;
        const char *dot;
        if (!vfs_mounted()) { ui_msg("no SD card"); return; }
        mkdirs();
        snprintf(base, sizeof base, "%s", a1[0] ? a1 : g_song.name);
        dot = strrchr(base, '.');
        if (dot) base[dot - base] = 0;
        snprintf(path, sizeof path, "%s/%s.wav", g_conf.song_dir, base);
        clock_state = -1; g_seq.mode = PLAY_SONG; clock_update(); g_seq.mode = PLAY_STOP;
        ok = render_song_wav(path, g_conf.export_rate, g_conf.export_bits, PLAY_SONG, U.pat, render_progress);
        ui_msg(ok ? "rendered %s" : "render failed: %s", ok ? path : vfs_error());
        ui_beep();
    }
    else if (!strcmp(cmd, "bounce")) {
        char path[VFS_PATH];
        int slot = -1, i;
        if (!vfs_mounted()) { ui_msg("no SD card"); return; }
        mkdirs();
        snprintf(path, sizeof path, "%s/bounce%02d.wav", g_conf.sample_dir, U.pat);
        if (bounce_pattern(U.pat, path, g_conf.export_rate, 16, &slot)) {
            /* the bounce becomes a sample instrument, ready for a track */
            for (i = 13; i < CT_MAX_INST; i++) if (g_song.inst[i].type == IT_SAMPLE && !g_song.inst[i].sample_path[0]) break;
            if (i < CT_MAX_INST && slot >= 0) {
                Inst *in = &g_song.inst[i];
                in->type = IT_SAMPLE; in->sample = (uint8_t)slot; in->root = 60; in->loop = 0;
                snprintf(in->sample_path, sizeof in->sample_path, "%s", path);
                snprintf(in->name, sizeof in->name, "bounce%02d", U.pat);
                ui_msg("bounced to %s = inst %d (play C-4)", path, i + 1);
            } else ui_msg("bounced to %s", path);
            ui_mark_dirty();
        } else ui_msg("bounce failed");
    }
    else if (!strcmp(cmd, "edit")) edit_as_text();
    else if (!strcmp(cmd, "q") || !strcmp(cmd, "quit") || !strcmp(cmd, "cli")) U.quit = 1;
    else if (!strcmp(cmd, "count")) { g_conf.count_in = atoi(a1); g_count_in_bars = g_conf.count_in; }
    else if (!strcmp(cmd, "metro")) { g_conf.metronome = !g_conf.metronome; g_metronome = g_conf.metronome; ui_msg("metronome %s", g_metronome ? "on" : "off"); }
    else if (!strcmp(cmd, "follow")) { g_conf.follow = !g_conf.follow; ui_msg("follow %s", g_conf.follow ? "on" : "off"); }
    else if (!strcmp(cmd, "grid")) { g_conf.grid = !g_conf.grid; scr_layout(g_conf.grid); scr_invalidate(); }
    else if (!strcmp(cmd, "help")) U.view = V_HELP;
    else ui_msg("unknown command '%s' (F1: help)", cmd);
}

/* ------------------------------------------------------------------ */
/* global keys and the loop                                            */
/* ------------------------------------------------------------------ */

int ui_tracker_key(int k)
{
    switch (k) {
    case KEY_F1: U.prev_view = U.view; U.view = V_HELP; return 1;
    case KEY_F2: U.view = V_PATTERN; return 1;
    case KEY_F3: U.view = V_PADS; return 1;
    case KEY_F4: U.inst = ui_track_inst(U.trk); U.view = V_INST; return 1;
    case KEY_F5: ui_play_toggle(PLAY_SONG); return 1;
    case KEY_F6: U.view = V_SONG; return 1;
    case KEY_F7: U.view = V_PERF; return 1;
    case KEY_F8: U.view = V_MIX; return 1;
    case KEY_F9: U.view = V_SAMPLER; return 1;
    case KEY_F10: case KEY_CTRL('q'): U.quit = 1; return 1;
    case '\n': case '\r': ui_play_toggle(PLAY_PATTERN); return 1;
    case KEY_CTRL('s'): ui_save_song(0); return 1;
    case KEY_CTRL('o'): ui_command("load"); return 1;
    case KEY_CTRL('n'): ui_command("new"); return 1;
    case KEY_CTRL('t'): ui_command("edit"); return 1;
    case ':': {
        char b[80] = "";
        if (ui_prompt(":", b, sizeof b)) ui_command(b);
        return 1;
    }
    }
    return 0;
}

static void draw(void)
{
    ui_draw_status();
    switch (U.view) {
    case V_PATTERN: draw_pattern(); break;
    case V_STEP: draw_step(); break;
    case V_PADS: view_pads_draw(); break;
    case V_INST: view_inst_draw(); break;
    case V_KIT: view_kit_draw(); break;
    case V_SONG: view_song_draw(); break;
    case V_PERF: view_perf_draw(); break;
    case V_MIX: view_mix_draw(); break;
    case V_SAMPLER: view_sampler_draw(); break;
    case V_HELP: view_help_draw(); break;
    }
    scr_flush();
}

static int view_key(int k)
{
    switch (U.view) {
    case V_PATTERN: return pattern_key(k);
    case V_STEP: return step_key(k);
    case V_PADS: return view_pads_key(k);
    case V_INST: return view_inst_key(k);
    case V_KIT: return view_kit_key(k);
    case V_SONG: return view_song_key(k);
    case V_PERF: return view_perf_key(k);
    case V_MIX: return view_mix_key(k);
    case V_SAMPLER: return view_sampler_key(k);
    case V_HELP: return view_help_key(k);
    }
    return 0;
}

static int inited;

int tracker_run(void)
{
    int last_row = -1, last_mode = -1, last_load = -1;
    uint32_t last_meter = 0;
    if (!inited) {
        memset(&U, 0, sizeof U);
        U.octave = g_conf.octave;
        U.step = g_conf.edit_step;
        U.inst = 1;
        U.last_save_ms = hal_millis();
        inited = 1;
    }
    U.quit = 0;
    g_count_in_bars = g_conf.count_in;
    g_metronome = g_conf.metronome;
    g_master_transpose = g_conf.transpose;
    scr_layout(g_conf.grid);
    scr_invalidate();
    if (!audio_running()) audio_start();
    U.redraw = 1;
    while (!U.quit) {
        int k = key();
        if (k >= 0) {
            if (!view_key(k)) ui_tracker_key(k);
            U.redraw = 1;
        }
        if (g_seq.row != last_row || g_seq.mode != last_mode) {
            last_row = g_seq.row; last_mode = g_seq.mode;
            U.redraw = 1;
            clock_update();
        }
        if ((U.view == V_PERF || U.view == V_STEP || U.view == V_PADS || U.view == V_MIX) && hal_millis() - last_meter > 80) {
            last_meter = hal_millis();
            U.redraw = 1;
        }
        if (audio_load() / 5 != last_load) { last_load = audio_load() / 5; U.redraw = 1; }
        if (U.msg[0] && hal_millis() - U.msg_ms > 2600) { U.msg[0] = 0; U.redraw = 1; }
        /* autosave */
        if (g_conf.autosave && U.dirty && vfs_mounted() && hal_millis() - U.last_save_ms > (uint32_t)g_conf.autosave_min * 60000u) {
            ui_save_song(1);
            ui_msg("autosaved %s", g_song.name);
        }
        if (g_seq.mode == PLAY_STOP) clock_update();
        if (U.redraw) { U.redraw = 0; draw(); }
        else hal_sleep_ms(2);
    }
    con_invalidate();
    con_clear();
    return 0;
}
