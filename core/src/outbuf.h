#ifndef TV_OUTBUF_H
#define TV_OUTBUF_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Growable byte buffer for one frame of terminal output.
   Callers reserve the worst case once per frame, then append unchecked. */
struct outbuf {
    char *data;
    size_t len;
    size_t cap;
};

int  outbuf_init(struct outbuf *b, size_t cap);
void outbuf_free(struct outbuf *b);
int  outbuf_reserve(struct outbuf *b, size_t total);
int  outbuf_flush(struct outbuf *b, int fd);

static inline void outbuf_put(struct outbuf *b, const char *s, size_t n)
{
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

#define OUTBUF_LIT(b, s) outbuf_put((b), (s), sizeof(s) - 1)

static inline void outbuf_put_uint(struct outbuf *b, unsigned value)
{
    char digits[10];
    int count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (count)
        b->data[b->len++] = digits[--count];
}

static inline void outbuf_put_utf8(struct outbuf *b, uint32_t cp)
{
    char *p = b->data + b->len;
    if (cp < 0x80) {
        p[0] = (char)cp;
        b->len += 1;
    } else if (cp < 0x800) {
        p[0] = (char)(0xC0 | (cp >> 6));
        p[1] = (char)(0x80 | (cp & 0x3F));
        b->len += 2;
    } else if (cp < 0x10000) {
        p[0] = (char)(0xE0 | (cp >> 12));
        p[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        p[2] = (char)(0x80 | (cp & 0x3F));
        b->len += 3;
    } else {
        p[0] = (char)(0xF0 | (cp >> 18));
        p[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        p[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        p[3] = (char)(0x80 | (cp & 0x3F));
        b->len += 4;
    }
}

#endif
