#ifndef TV_GRID_H
#define TV_GRID_H

#include <stdint.h>

/* 0xRRGGBB, or this marker for the terminal's own default color */
#define COLOR_DEFAULT 0xFF000000u

enum cell_attr {
    ATTR_NONE    = 0,
    ATTR_BOLD    = 1 << 0,
    ATTR_REVERSE = 1 << 1,
};

/* 16 bytes, no padding: safe to compare field by field */
struct cell {
    uint32_t glyph;     /* unicode code point, always 1 column wide (grid_text enforces it) */
    uint32_t fg;
    uint32_t bg;
    uint32_t attr;
};

struct grid {
    int cols;
    int rows;
    struct cell *cells;
};

int  grid_resize(struct grid *g, int cols, int rows);
void grid_free(struct grid *g);
void grid_fill(struct grid *g, int x, int y, int w, int h, struct cell value);
int  grid_text(struct grid *g, int x, int y, const char *utf8,
               uint32_t fg, uint32_t bg, uint32_t attr);
int  text_width(const char *utf8);

static inline struct cell *grid_at(struct grid *g, int x, int y)
{
    return &g->cells[(long)y * g->cols + x];
}

#endif
