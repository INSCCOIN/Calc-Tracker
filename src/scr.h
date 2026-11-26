/* scr.h - the tracker's line-based screen (see scr.c). */
#ifndef SCR_H
#define SCR_H

#include "hal.h"

#define SCR_MAXCOLS 64
#define SCR_MAXLINES 40
#define SCR_STATUS1 0
#define SCR_STATUS2 1
#define SCR_HEADER 2
#define SCR_BODY 3              /* first body line */

/* cell attribute: background and foreground palette roles (COL_*) */
#define CA(fg, bg) ((((bg) & 15) << 4) | ((fg) & 15))

void scr_layout(int comfortable);
int  scr_body_rows(void);
int  scr_line_detail(void);
int  scr_line_keys(void);
int  scr_lines(void);
int  scr_cols(int line);
void scr_clear(void);
void scr_clear_line(int line, int attr);
void scr_put(int line, int col, int ch, int attr);
int  scr_text(int line, int col, const char *s, int attr);
int  scr_printf(int line, int col, int attr, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
void scr_attr(int line, int col, int n, int attr);
void scr_invert(int line, int col, int n);
void scr_cursor(int line, int col);     /* -1: none */
void scr_invalidate(void);
void scr_flush(void);

#endif
