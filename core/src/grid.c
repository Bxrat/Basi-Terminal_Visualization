#include <stdlib.h>
#include <wchar.h>

#include "grid.h"

int grid_resize(struct grid *g, int cols, int rows)
{
    size_t count = (size_t)cols * (size_t)rows;
    struct cell *cells = calloc(count ? count : 1, sizeof *cells);
    if (!cells)
        return -1;
    free(g->cells);
    g->cells = cells;
    g->cols = cols;
    g->rows = rows;
    return 0;
}

void grid_free(struct grid *g)
{
    free(g->cells);
    g->cells = NULL;
    g->cols = g->rows = 0;
}

void grid_fill(struct grid *g, int x, int y, int w, int h, struct cell value)
{
    int x_end = x + w > g->cols ? g->cols : x + w;
    int y_end = y + h > g->rows ? g->rows : y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    for (int row = y; row < y_end; row++) {
        struct cell *line = grid_at(g, 0, row);
        for (int col = x; col < x_end; col++)
            line[col] = value;
    }
}

/* Decodes one code point; malformed input yields '?' and advances one byte. */
static int utf8_next(const unsigned char *s, uint32_t *cp)
{
    if (s[0] < 0x80) {
        *cp = s[0];
        return 1;
    }
    int len = (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
    if (!len) {
        *cp = '?';
        return 1;
    }
    uint32_t value = s[0] & (0x7F >> len);
    for (int index = 1; index < len; index++) {
        if ((s[index] & 0xC0) != 0x80) {
            *cp = '?';
            return 1;
        }
        value = (value << 6) | (s[index] & 0x3F);
    }
    *cp = value;
    return len;
}

/* Writes text clipped to the row; returns the column after the last glyph. */
int grid_text(struct grid *g, int x, int y, const char *utf8,
              uint32_t fg, uint32_t bg, uint32_t attr)
{
    if (y < 0 || y >= g->rows)
        return x;
    const unsigned char *s = (const unsigned char *)utf8;
    while (*s) {
        uint32_t cp;
        s += utf8_next(s, &cp);
        /* every cell is one column: wide (CJK, fullwidth), combining and
           non-printable characters would shift the row, so they become '?' */
        if (cp >= 0x80 && wcwidth((wchar_t)cp) != 1)
            cp = '?';
        if (x >= 0 && x < g->cols) {
            struct cell *c = grid_at(g, x, y);
            c->glyph = cp;
            c->fg = fg;
            c->bg = bg;
            c->attr = attr;
        }
        x++;
    }
    return x;
}

int text_width(const char *utf8)
{
    int width = 0;
    for (const unsigned char *s = (const unsigned char *)utf8; *s; s++)
        if ((*s & 0xC0) != 0x80)
            width++;
    return width;
}
