#ifndef TV_PALETTE_H
#define TV_PALETTE_H

#include <stdint.h>

#include "outbuf.h"

enum color_mode {
    COLOR_MONO,
    COLOR_16,
    COLOR_256,
    COLOR_TRUE,
    COLOR_MODE_COUNT,
};

void        palette_init(void);
const char *palette_name(enum color_mode mode);
int         palette_parse(const char *name, enum color_mode *mode);

/* Maps 0xRRGGBB (or COLOR_DEFAULT) to the code actually sent in this mode.
   Comparing quantized codes lets the renderer skip invisible changes. */
uint32_t palette_quantize(enum color_mode mode, uint32_t rgb);
void     palette_emit(struct outbuf *b, enum color_mode mode, uint32_t code, int background);

#endif
