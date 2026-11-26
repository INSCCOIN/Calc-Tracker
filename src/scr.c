/* scr.c - the tracker screen: a stack of text lines, each with its own
 * font and height, drawn only when its cells change.
 *
 *   status line 1   5x10 font, 64 columns
 *   status line 2   5x10 font, 64 columns
 *   header          grid font
 *   body rows       grid font: 8x10 (comfortable, 27 rows) or 8x8 (compact, 34 rows)
 *   detail line     5x10 font, 64 columns
 *   key line        5x10 font, 64 columns
 *
 * Nothing is redrawn per frame: every line keeps a copy of what is on the
 * LCD, and scr_flush() sends only lines that differ.
 */
#include "scr.h"
#include "hal.h"
#include "config.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

typedef struct {
    int y, h, font, cols;
    cell_t c[SCR_MAXCOLS], shown[SCR_MAXCOLS];
    int valid;
} Line;

static Line L[SCR_MAXLINES];
static int nlines, nbody, cursor_line = -1, cursor_col = -1;

int scr_body_rows(void) { return nbody; }
int scr_lines(void) { return nlines; }
int scr_cols(int line) { return (line >= 0 && line < nlines) ? L[line].cols : 0; }

static void add(int y, int h, int font, int cols)
{
    Line *l = &L[nlines++];
    l->y = y; l->h = h; l->font = font; l->cols = cols;
    l->valid = 0;
}

void scr_layout(int comfortable)
{
    int y = 0, i, gh = comfortable ? 10 : 8, gf = comfortable ? 0 : 2;
    nlines = 0;
    add(y, 10, 1, 64); y += 10;             /* SCR_STATUS1 */
    add(y, 10, 1, 64); y += 10;             /* SCR_STATUS2 */
    add(y, gh, gf, 40); y += gh;            /* SCR_HEADER */
    nbody = (LCD_H - y - 20) / gh;
    if (nbody > SCR_MAXLINES - 6) nbody = SCR_MAXLINES - 6;
    for (i = 0; i < nbody; i++) { add(y, gh, gf, 40); y += gh; }
    /* any spare pixels go above the two bottom lines */
    y = LCD_H - 20;
    add(y, 10, 1, 64); y += 10;             /* detail */
    add(y, 10, 1, 64);                      /* keys */
    scr_clear();
}

int scr_line_detail(void) { return 3 + nbody; }
int scr_line_keys(void) { return 4 + nbody; }

void scr_clear(void)
{
    int i, c;
    for (i = 0; i < nlines; i++) for (c = 0; c < SCR_MAXCOLS; c++) L[i].c[c] = (cell_t)(' ' | (CA(COL_FG, COL_BG) << 8));
}

void scr_clear_line(int line, int attr)
{
    int c;
    if (line < 0 || line >= nlines) return;
    for (c = 0; c < SCR_MAXCOLS; c++) L[line].c[c] = (cell_t)(' ' | (attr << 8));
}

void scr_put(int line, int col, int ch, int attr)
{
    if (line < 0 || line >= nlines || col < 0 || col >= L[line].cols) return;
    L[line].c[col] = (cell_t)((ch & 0xFF) | ((attr & 0xFF) << 8));
}

int scr_text(int line, int col, const char *s, int attr)
{
    while (*s && col < scr_cols(line)) scr_put(line, col++, (unsigned char)*s++, attr);
    return col;
}

int scr_printf(int line, int col, int attr, const char *fmt, ...)
{
    char buf[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return scr_text(line, col, buf, attr);
}

void scr_attr(int line, int col, int n, int attr)
{
    int i;
    if (line < 0 || line >= nlines) return;
    for (i = col; i < col + n && i < L[line].cols; i++) if (i >= 0) L[line].c[i] = (cell_t)((L[line].c[i] & 0xFF) | ((attr & 0xFF) << 8));
}

void scr_invert(int line, int col, int n)
{
    int i;
    if (line < 0 || line >= nlines) return;
    for (i = col; i < col + n && i < L[line].cols; i++) {
        int a, f, b;
        if (i < 0) continue;
        a = L[line].c[i] >> 8;
        f = a & 15; b = (a >> 4) & 15;
        L[line].c[i] = (cell_t)((L[line].c[i] & 0xFF) | (CA(b, f) << 8));
    }
}

void scr_cursor(int line, int col) { cursor_line = line; cursor_col = col; }

void scr_invalidate(void)
{
    int i;
    for (i = 0; i < nlines; i++) L[i].valid = 0;
}

void scr_flush(void)
{
    int i;
    for (i = 0; i < nlines; i++) {
        Line *l = &L[i];
        int cc = (i == cursor_line) ? cursor_col : -1;
        if (l->valid && memcmp(l->c, l->shown, sizeof(cell_t) * (size_t)l->cols) == 0 && cc < 0) continue;
        hal_draw_cells(l->y, l->h, l->c, l->cols, l->font, g_pal, cc);
        memcpy(l->shown, l->c, sizeof(cell_t) * (size_t)l->cols);
        l->valid = cc < 0;
    }
}
