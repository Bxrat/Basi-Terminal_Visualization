#include <string.h>

#include "config.h"
#include "errors.h"
#include "render.h"

#define GLYPH_INVALID 0xFFFFFFFFu   /* never produced by a back grid */
#define COLOR_UNSET   0xFE000000u   /* "nothing emitted yet" for the SGR cache */
#define ATTR_UNSET    0xFFFFFFFFu

int renderer_init(struct renderer *r, enum color_mode color, int utf8)
{
    memset(r, 0, sizeof *r);
    r->color = color;
    r->utf8 = utf8;
    return outbuf_init(&r->out, TV_OUTBUF_INITIAL) ? TV_ERR_OUT_OF_MEMORY : TV_OK;
}

void renderer_free(struct renderer *r)
{
    grid_free(&r->front);
    outbuf_free(&r->out);
}

int renderer_resize(struct renderer *r, int cols, int rows)
{
    if (grid_resize(&r->front, cols, rows))
        return TV_ERR_OUT_OF_MEMORY;
    renderer_invalidate(r);
    return TV_OK;
}

void renderer_invalidate(struct renderer *r)
{
    size_t count = (size_t)r->front.cols * (size_t)r->front.rows;
    for (size_t index = 0; index < count; index++)
        r->front.cells[index].glyph = GLYPH_INVALID;
    r->clear_pending = 1;
}

void renderer_set_color(struct renderer *r, enum color_mode color)
{
    r->color = color;
    renderer_invalidate(r);
}

static void put_attrs(struct outbuf *b, uint32_t attr)
{
    OUTBUF_LIT(b, "\x1b[0m");
    if (attr & ATTR_BOLD)
        OUTBUF_LIT(b, "\x1b[1m");
    if (attr & ATTR_REVERSE)
        OUTBUF_LIT(b, "\x1b[7m");
}

static void put_cursor(struct outbuf *b, int x, int y)
{
    OUTBUF_LIT(b, "\x1b[");
    outbuf_put_uint(b, (unsigned)y + 1);
    OUTBUF_LIT(b, ";");
    outbuf_put_uint(b, (unsigned)x + 1);
    OUTBUF_LIT(b, "H");
}

int renderer_present(struct renderer *r, const struct grid *back, int fd)
{
    int cols = back->cols, rows = back->rows;
    size_t count = (size_t)cols * (size_t)rows;
    if (outbuf_reserve(&r->out, count * TV_MAX_BYTES_PER_CELL + TV_FRAME_OVERHEAD))
        return TV_ERR_OUT_OF_MEMORY;

    struct outbuf *b = &r->out;
    b->len = 0;
    OUTBUF_LIT(b, "\x1b[?2026h");   /* synchronized update: terminal shows the frame atomically */
    size_t header_len = b->len;
    if (r->clear_pending) {
        OUTBUF_LIT(b, "\x1b[0m\x1b[2J");
        r->clear_pending = 0;
    }

    int cursor_x = -1, cursor_y = -1;
    uint32_t last_fg = COLOR_UNSET, last_bg = COLOR_UNSET, last_attr = ATTR_UNSET;

    for (int y = 0; y < rows; y++) {
        const struct cell *back_line = back->cells + (size_t)y * cols;
        struct cell *front_line = r->front.cells + (size_t)y * cols;
        for (int x = 0; x < cols; x++) {
            const struct cell *src = &back_line[x];
            struct cell *dst = &front_line[x];

            uint32_t glyph = src->glyph;
            if (glyph < 0x20 || (!r->utf8 && glyph > 0x7E))
                glyph = glyph < 0x20 ? ' ' : '?';
            uint32_t fg = palette_quantize_fg(r->color, src->fg, src->bg == COLOR_DEFAULT);
            uint32_t bg = palette_quantize(r->color, src->bg);
            if (dst->glyph == glyph && dst->fg == fg && dst->bg == bg && dst->attr == src->attr)
                continue;

            if (cursor_x != x || cursor_y != y)
                put_cursor(b, x, y);
            if (src->attr != last_attr) {
                put_attrs(b, src->attr);
                last_attr = src->attr;
                last_fg = last_bg = COLOR_UNSET;
            }
            if (fg != last_fg) {
                palette_emit(b, r->color, fg, 0, (src->attr & ATTR_BOLD) != 0);
                last_fg = fg;
            }
            if (bg != last_bg) {
                palette_emit(b, r->color, bg, 1, (src->attr & ATTR_BOLD) != 0);
                last_bg = bg;
            }
            outbuf_put_utf8(b, glyph);

            dst->glyph = glyph;
            dst->fg = fg;
            dst->bg = bg;
            dst->attr = src->attr;
            /* after the last column the cursor position is terminal-dependent */
            cursor_x = x + 1 < cols ? x + 1 : -1;
            cursor_y = y;
        }
    }

    if (b->len == header_len) {
        b->len = 0;
        r->last_bytes = 0;
        return TV_OK;
    }
    OUTBUF_LIT(b, "\x1b[0m\x1b[?2026l");
    r->last_bytes = b->len;
    return outbuf_flush(b, fd) ? TV_ERR_IO : TV_OK;
}
