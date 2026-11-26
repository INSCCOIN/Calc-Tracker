/* shell.h - the Calc-Tracker command line. */
#ifndef SHELL_H
#define SHELL_H


void shell_init(void);
void shell_main(void);                       /* never returns */
int  shell_exec(const char *line);           /* run one command line */
void clock_run(void);                        /* cpu_mhz_run while compiling/running */
void clock_idle(void);                       /* cpu_mhz_idle otherwise */

/* files embedded in the firmware (examples, the compiler's own source) */
typedef struct { const char *path; const unsigned char *data; unsigned len; } EmbeddedFile;
extern const EmbeddedFile embedded_files[];
extern const int embedded_count;

#endif
