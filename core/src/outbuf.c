#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>

#include "outbuf.h"

int outbuf_init(struct outbuf *b, size_t cap)
{
    b->data = malloc(cap);
    b->len = 0;
    b->cap = b->data ? cap : 0;
    return b->data ? 0 : -1;
}

void outbuf_free(struct outbuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

int outbuf_reserve(struct outbuf *b, size_t total)
{
    if (total <= b->cap)
        return 0;
    size_t new_cap = b->cap ? b->cap : 1024;
    while (new_cap < total)
        new_cap *= 2;
    char *data = realloc(b->data, new_cap);
    if (!data)
        return -1;
    b->data = data;
    b->cap = new_cap;
    return 0;
}

int outbuf_flush(struct outbuf *b, int fd)
{
    size_t offset = 0;
    while (offset < b->len) {
        ssize_t written = write(fd, b->data + offset, b->len - offset);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN) {
                struct pollfd pfd = { .fd = fd, .events = POLLOUT };
                poll(&pfd, 1, -1);
                continue;
            }
            return -1;
        }
        offset += (size_t)written;
    }
    b->len = 0;
    return 0;
}
