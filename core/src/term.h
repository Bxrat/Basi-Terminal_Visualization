#ifndef TV_TERM_H
#define TV_TERM_H

#include "palette.h"

struct term_caps {
    int utf8;
    enum color_mode color;
    const char *term;         /* $TERM, or "(unset)" */
    const char *colorterm;    /* $COLORTERM, or "(unset)" */
    const char *codeset;
};

void term_detect_caps(struct term_caps *caps);

/* term_init saves the tty state, installs crash/exit restore hooks and enters
   raw mode + alternate screen. term_leave restores; it is idempotent and safe
   to call from a signal handler. */
int  term_init(void);
int  term_enter(void);
void term_leave(void);
void term_suspend(void);
int  term_size(int *cols, int *rows);

#endif
