#include <string.h>

#include "grid.h"
#include "palette.h"

static const uint8_t ansi16_rgb[16][3] = {
    {   0,   0,   0 }, { 205,   0,   0 }, {   0, 205,   0 }, { 205, 205,   0 },
    {   0,   0, 238 }, { 205,   0, 205 }, {   0, 205, 205 }, { 229, 229, 229 },
    { 127, 127, 127 }, { 255,   0,   0 }, {   0, 255,   0 }, { 255, 255,   0 },
    {  92,  92, 255 }, { 255,   0, 255 }, {   0, 255, 255 }, { 255, 255, 255 },
};
static const int cube_level[6] = { 0, 95, 135, 175, 215, 255 };
static const char *mode_names[COLOR_MODE_COUNT] = { "mono", "16", "256", "true" };

/* nearest ansi16 index for every 5-bit-per-channel color */
static uint8_t lut16[32 * 32 * 32];

static int distance_sq(int r1, int g1, int b1, int r2, int g2, int b2)
{
    return (r1 - r2) * (r1 - r2) + (g1 - g2) * (g1 - g2) + (b1 - b2) * (b1 - b2);
}

void palette_init(void)
{
    for (int r5 = 0; r5 < 32; r5++)
        for (int g5 = 0; g5 < 32; g5++)
            for (int b5 = 0; b5 < 32; b5++) {
                int r = (r5 << 3) | (r5 >> 2), g = (g5 << 3) | (g5 >> 2), b = (b5 << 3) | (b5 >> 2);
                int best_index = 0, best_distance = 1 << 30;
                for (int index = 0; index < 16; index++) {
                    const uint8_t *p = ansi16_rgb[index];
                    int distance = distance_sq(r, g, b, p[0], p[1], p[2]);
                    if (distance < best_distance) {
                        best_distance = distance;
                        best_index = index;
                    }
                }
                lut16[(r5 << 10) | (g5 << 5) | b5] = (uint8_t)best_index;
            }
}

const char *palette_name(enum color_mode mode)
{
    return mode < COLOR_MODE_COUNT ? mode_names[mode] : "?";
}

int palette_parse(const char *name, enum color_mode *mode)
{
    for (int index = 0; index < COLOR_MODE_COUNT; index++)
        if (strcmp(name, mode_names[index]) == 0) {
            *mode = (enum color_mode)index;
            return 0;
        }
    if (strcmp(name, "truecolor") == 0 || strcmp(name, "24bit") == 0) {
        *mode = COLOR_TRUE;
        return 0;
    }
    return -1;
}

static int cube_index(int value)
{
    return value < 48 ? 0 : value < 115 ? 1 : (value - 35) / 40;
}

static uint32_t rgb_to_256(int r, int g, int b)
{
    int ri = cube_index(r), gi = cube_index(g), bi = cube_index(b);
    int cube_distance = distance_sq(r, g, b, cube_level[ri], cube_level[gi], cube_level[bi]);
    int average = (r + g + b) / 3;
    int gray_index = average > 238 ? 23 : (average - 3) / 10;
    if (gray_index < 0)
        gray_index = 0;
    int gray_value = 8 + 10 * gray_index;
    int gray_distance = distance_sq(r, g, b, gray_value, gray_value, gray_value);
    if (cube_distance <= gray_distance)
        return (uint32_t)(16 + 36 * ri + 6 * gi + bi);
    return (uint32_t)(232 + gray_index);
}

uint32_t palette_quantize(enum color_mode mode, uint32_t rgb)
{
    if (rgb == COLOR_DEFAULT || mode == COLOR_MONO)
        return COLOR_DEFAULT;
    int r = (int)(rgb >> 16) & 0xFF, g = (int)(rgb >> 8) & 0xFF, b = (int)rgb & 0xFF;
    switch (mode) {
    case COLOR_TRUE: return rgb & 0xFFFFFF;
    case COLOR_256:  return rgb_to_256(r, g, b);
    case COLOR_16:   return lut16[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)];
    default:         return COLOR_DEFAULT;
    }
}

void palette_emit(struct outbuf *b, enum color_mode mode, uint32_t code, int background)
{
    if (mode == COLOR_MONO)
        return;
    if (code == COLOR_DEFAULT) {
        if (background)
            OUTBUF_LIT(b, "\x1b[49m");
        else
            OUTBUF_LIT(b, "\x1b[39m");
        return;
    }
    switch (mode) {
    case COLOR_TRUE:
        if (background)
            OUTBUF_LIT(b, "\x1b[48;2;");
        else
            OUTBUF_LIT(b, "\x1b[38;2;");
        outbuf_put_uint(b, (code >> 16) & 0xFF);
        OUTBUF_LIT(b, ";");
        outbuf_put_uint(b, (code >> 8) & 0xFF);
        OUTBUF_LIT(b, ";");
        outbuf_put_uint(b, code & 0xFF);
        OUTBUF_LIT(b, "m");
        break;
    case COLOR_256:
        if (background)
            OUTBUF_LIT(b, "\x1b[48;5;");
        else
            OUTBUF_LIT(b, "\x1b[38;5;");
        outbuf_put_uint(b, code);
        OUTBUF_LIT(b, "m");
        break;
    case COLOR_16:
        OUTBUF_LIT(b, "\x1b[");
        outbuf_put_uint(b, code < 8 ? (background ? 40 : 30) + code
                                    : (background ? 100 : 90) + code - 8);
        OUTBUF_LIT(b, "m");
        break;
    default:
        break;
    }
}
