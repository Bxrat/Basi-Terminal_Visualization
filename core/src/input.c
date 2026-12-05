#include <errno.h>
#include <unistd.h>

#include "config.h"
#include "input.h"

static enum key csi_key(unsigned char final, int param)
{
    switch (final) {
    case 'A': return KEY_UP;
    case 'B': return KEY_DOWN;
    case 'C': return KEY_RIGHT;
    case 'D': return KEY_LEFT;
    case 'H': return KEY_HOME;
    case 'F': return KEY_END;
    case '~':
        switch (param) {
        case 1: case 7: return KEY_HOME;
        case 4: case 8: return KEY_END;
        case 3:         return KEY_DELETE;
        case 5:         return KEY_PAGE_UP;
        case 6:         return KEY_PAGE_DOWN;
        }
        return KEY_NONE;
    }
    return KEY_NONE;
}

/* s points at ESC followed by '[' or 'O'. Returns bytes consumed. */
static int parse_escape(const unsigned char *s, int n, struct key_event *event)
{
    int index = 2, param = 0, first_param = 1;
    /* parameter and intermediate bytes: 0x20..0x3F */
    while (index < n && s[index] >= 0x20 && s[index] < 0x40) {
        if (s[index] >= '0' && s[index] <= '9' && first_param)
            param = param * 10 + (s[index] - '0');
        else if (s[index] == ';')
            first_param = 0;
        index++;
    }
    if (index >= n)
        return n;   /* truncated sequence: drop it */
    event->key = csi_key(s[index], param);
    return index + 1;
}

static int decode_utf8(const unsigned char *s, int n, uint32_t *cp)
{
    int len = (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 1;
    if (len == 1 || len > n) {
        *cp = s[0];
        return 1;
    }
    uint32_t value = s[0] & (0x7F >> len);
    for (int index = 1; index < len; index++)
        value = (value << 6) | (s[index] & 0x3F);
    *cp = value;
    return len;
}

int input_read(int fd, struct key_event *events, int max_events)
{
    unsigned char buffer[TV_INPUT_BUFFER];
    ssize_t n = read(fd, buffer, sizeof buffer);
    if (n < 0)
        return (errno == EAGAIN || errno == EINTR) ? 0 : -1;

    int count = 0, index = 0;
    while (index < n && count < max_events) {
        unsigned char byte = buffer[index];
        struct key_event *event = &events[count];
        event->key = KEY_NONE;
        event->ch = 0;

        if (byte == 0x1b) {
            if (index + 1 < n && (buffer[index + 1] == '[' || buffer[index + 1] == 'O')) {
                index += parse_escape(buffer + index, (int)n - index, event);
            } else {
                event->key = KEY_ESC;   /* lone ESC, or Alt+key: the key follows as its own event */
                index++;
            }
        } else if (byte == '\r' || byte == '\n') {
            event->key = KEY_ENTER;
            index++;
        } else if (byte == '\t') {
            event->key = KEY_TAB;
            index++;
        } else if (byte == 0x7f || byte == 0x08) {
            event->key = KEY_BACKSPACE;
            index++;
        } else if (byte < 0x20) {
            event->key = KEY_CTRL;
            event->ch = (uint32_t)byte + 'a' - 1;
            index++;
        } else {
            event->key = KEY_CHAR;
            index += decode_utf8(buffer + index, (int)n - index, &event->ch);
        }
        if (event->key != KEY_NONE)
            count++;
    }
    return count;
}
