#ifndef TV_RENDER_H
#define TV_RENDER_H

#include <stddef.h>

#include "grid.h"
#include "outbuf.h"
#include "palette.h"

/* Owns a copy of what the terminal currently shows (front, with quantized
   colors) and writes only the cells of the next frame that differ. */
struct renderer {
    struct grid front;
    struct outbuf out;
    enum color_mode color;
    int utf8;
    int clear_pending;
    size_t last_bytes;
};

int  renderer_init(struct renderer *r, enum color_mode color, int utf8);
void renderer_free(struct renderer *r);
int  renderer_resize(struct renderer *r, int cols, int rows);
void renderer_invalidate(struct renderer *r);
void renderer_set_color(struct renderer *r, enum color_mode color);
int  renderer_present(struct renderer *r, const struct grid *back, int fd);

#endif
