#ifndef TV_ENCODE_H
#define TV_ENCODE_H

#include <stdint.h>

#include "grid.h"
#include "palette.h"

/* Pixel buffer (RGB, row-major) -> character cells.
   Braille and quadrant encoders join here in a later stage. */
enum encoder {
    ENC_HALF,       /* upper half block: 1x2 pixels per cell, fg = top, bg = bottom */
    ENC_ASCII,      /* luminance ramp: 1x1 pixel per cell */
    ENC_COUNT,
};

const char *encoder_name(enum encoder enc);
int         encoder_parse(const char *name, enum encoder *enc);

/* pixel grid needed to fill cols x rows cells, and the pixel's height/width ratio */
void  encoder_pixel_size(enum encoder enc, int cols, int rows, int *width, int *height);
float encoder_pixel_aspect(enum encoder enc);

/* Writes rows [top, top + height-in-cells) of the grid. Falls back to the
   luminance ramp when the half block cannot be shown (no UTF-8 or mono). */
void encode_frame(struct grid *g, int top, const uint8_t *pixels, int width, int height,
                  enum encoder enc, enum color_mode color, int utf8);

/* Art mode: the worker already chose every glyph. cells is rows x cols x 4
   ([ascii, r, g, b]); non-printable codes become blanks, mono drops colour. */
void encode_cells(struct grid *g, int top, const uint8_t *cells, int cols, int rows,
                  enum color_mode color);

#endif
