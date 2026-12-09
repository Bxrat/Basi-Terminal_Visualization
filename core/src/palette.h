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
/* For a glyph's colour: on_default_bg (no background of its own) never maps
   to black in 16-colour mode, the glyph would vanish on the console. */
uint32_t palette_quantize_fg(enum color_mode mode, uint32_t rgb, int on_default_bg);
/* Where the 16 colours come from: "linux console (sysfs)", "... (VGA)", "xterm" */
const char *palette16_name(void);
/* bold: the cell is bold; in 16-colour mode a normal colour is sent with
   "normal intensity" (22) / "blink off" (25) unless it is: the Linux console
   turns intensity on with 90-97 (blink with 100-107) and keeps it, so later
   normal colours would be shown bright (vt.c, docs/actions_taken.txt #034) */
void     palette_emit(struct outbuf *b, enum color_mode mode, uint32_t code, int background, int bold);

#endif
