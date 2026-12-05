#ifndef TV_INPUT_H
#define TV_INPUT_H

#include <stdint.h>

enum key {
    KEY_NONE,
    KEY_CHAR,       /* ch = unicode code point */
    KEY_CTRL,       /* ch = lowercase letter, e.g. 'c' for Ctrl+C */
    KEY_ESC,
    KEY_ENTER,
    KEY_TAB,
    KEY_BACKSPACE,
    KEY_DELETE,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
};

struct key_event {
    enum key key;
    uint32_t ch;
};

/* Reads what is available on fd (call after poll) and decodes it.
   Returns the number of events, 0 if nothing usable, -1 on read error. */
int input_read(int fd, struct key_event *events, int max_events);

#endif
