#include <string.h>

#include "encode.h"

#define GLYPH_UPPER_HALF 0x2580u

static const char *encoder_names[ENC_COUNT] = { "half", "ascii" };
static const char luminance_ramp[] = " .:-=+*#%@";
#define RAMP_LAST ((int)sizeof luminance_ramp - 2)

const char *encoder_name(enum encoder enc)
{
    return enc < ENC_COUNT ? encoder_names[enc] : "?";
}

int encoder_parse(const char *name, enum encoder *enc)
{
    for (int index = 0; index < ENC_COUNT; index++)
        if (strcmp(name, encoder_names[index]) == 0) {
            *enc = (enum encoder)index;
            return 0;
        }
    return -1;
}

void encoder_pixel_size(enum encoder enc, int cols, int rows, int *width, int *height)
{
    *width = cols;
    *height = enc == ENC_HALF ? rows * 2 : rows;
}

float encoder_pixel_aspect(enum encoder enc)
{
    /* terminal cells are roughly twice as tall as wide */
    return enc == ENC_HALF ? 1.0f : 2.0f;
}

static inline uint32_t pack_rgb(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

/* BT.601 luma in fixed point */
static inline int luma(int r, int g, int b)
{
    return (r * 77 + g * 150 + b * 29) >> 8;
}

static inline uint32_t ramp_glyph(int y)
{
    return (uint32_t)luminance_ramp[y * RAMP_LAST / 255];
}

void encode_cells(struct grid *g, int top, const uint8_t *cells, int cols, int rows,
                  enum color_mode color)
{
    int visible_cols = cols < g->cols ? cols : g->cols;
    for (int row = 0; row < rows && top + row < g->rows; row++) {
        const uint8_t *src = cells + (size_t)row * cols * 4;
        struct cell *line = grid_at(g, 0, top + row);
        for (int col = 0; col < visible_cols; col++, src += 4) {
            struct cell *c = &line[col];
            c->glyph = (src[0] >= 0x20 && src[0] <= 0x7E) ? src[0] : ' ';
            c->fg = color == COLOR_MONO ? COLOR_DEFAULT
                                        : ((uint32_t)src[1] << 16) | ((uint32_t)src[2] << 8) | src[3];
            c->bg = COLOR_DEFAULT;
            c->attr = ATTR_NONE;
        }
    }
}

void encode_frame(struct grid *g, int top, const uint8_t *pixels, int width, int height,
                  enum encoder enc, enum color_mode color, int utf8)
{
    int cols = width < g->cols ? width : g->cols;
    int half = enc == ENC_HALF;
    int cell_rows = half ? height / 2 : height;
    int use_half_glyph = half && utf8 && color != COLOR_MONO;
    size_t stride = (size_t)width * 3;

    for (int row = 0; row < cell_rows && top + row < g->rows; row++) {
        const uint8_t *upper = pixels + (size_t)(half ? row * 2 : row) * stride;
        const uint8_t *lower = half ? upper + stride : upper;
        struct cell *line = grid_at(g, 0, top + row);
        for (int col = 0; col < cols; col++) {
            const uint8_t *a = upper + col * 3, *b = lower + col * 3;
            struct cell *c = &line[col];
            c->attr = ATTR_NONE;
            if (use_half_glyph) {
                c->glyph = GLYPH_UPPER_HALF;
                c->fg = pack_rgb(a);
                c->bg = pack_rgb(b);
                continue;
            }
            int r = (a[0] + b[0]) >> 1, gr = (a[1] + b[1]) >> 1, bl = (a[2] + b[2]) >> 1;
            c->glyph = ramp_glyph(luma(r, gr, bl));
            c->fg = color == COLOR_MONO ? COLOR_DEFAULT
                                        : ((uint32_t)r << 16) | ((uint32_t)gr << 8) | (uint32_t)bl;
            c->bg = COLOR_DEFAULT;
        }
    }
}
