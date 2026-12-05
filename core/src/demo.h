#ifndef TV_DEMO_H
#define TV_DEMO_H

#include <stdint.h>

/* Built-in animated test pattern (stands in for the vision bridge).
   Smooth gradients, a sharp-edged moving disc and a 1-pixel checker block
   exercise color quantization, diff rendering and fine detail. */
void demo_render(uint8_t *pixels, int width, int height, float pixel_aspect, double seconds);

#endif
