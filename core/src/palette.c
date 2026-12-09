#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "grid.h"
#include "palette.h"

/* 16-colour mode (decision 2026-12-07, docs/actions_taken.txt #034):
     palette : on the Linux console (TERM=linux) the console's own colours,
               read from /sys/module/vt/parameters/default_{red,grn,blu}, or
               the VGA values when unreadable; other terminals keep the xterm
               table (their 16 colours differ per terminal)
     colour  : hue rule (decision 2026-12-09, #041): in CIE LAB, a cell with
               chroma below HUE_MIN_CHROMA is a grey (dark grey, light grey
               or white by lightness); any other cell gets the palette colour
               of the nearest hue (red, brown / yellow, green, cyan, blue,
               magenta), its dark or bright member by lightness. Muted game
               and film colours used to fall on greys (82-95 % of the cells
               with the nearest colour); dark browns now stay brown. Replaces
               the nearest colour + Bayer dithering (#034-#039) and the
               worker's chroma gamma (#040). Measured on 28 frames of 7
               videos: greys 61 -> 47 %, wrong hues 2.2 -> 0 %, browns lost
               to grey 32 -> 9 %, flicker lower; colours look more saturated
               than the source (4x4 error 18.6 -> 26.5): telling the areas
               apart matters more here (emergency viewing).
     black   : a glyph drawn on the default (black) background never gets
               black: it would vanish; photo cells have their own
               background, black stays a grey there */
static const uint8_t xterm16_rgb[16][3] = {
    {   0,   0,   0 }, { 205,   0,   0 }, {   0, 205,   0 }, { 205, 205,   0 },
    {   0,   0, 238 }, { 205,   0, 205 }, {   0, 205, 205 }, { 229, 229, 229 },
    { 127, 127, 127 }, { 255,   0,   0 }, {   0, 255,   0 }, { 255, 255,   0 },
    {  92,  92, 255 }, { 255,   0, 255 }, {   0, 255, 255 }, { 255, 255, 255 },
};
static const uint8_t vga16_rgb[16][3] = {
    {   0,   0,   0 }, { 170,   0,   0 }, {   0, 170,   0 }, { 170,  85,   0 },
    {   0,   0, 170 }, { 170,   0, 170 }, {   0, 170, 170 }, { 170, 170, 170 },
    {  85,  85,  85 }, { 255,  85,  85 }, {  85, 255,  85 }, { 255, 255,  85 },
    {  85,  85, 255 }, { 255,  85, 255 }, {  85, 255, 255 }, { 255, 255, 255 },
};
static const int cube_level[6] = { 0, 95, 135, 175, 215, 255 };
static const char *mode_names[COLOR_MODE_COUNT] = { "mono", "16", "256", "true" };

static uint8_t ansi16_rgb[16][3];          /* the palette in use */
static const char *palette16_source = "xterm";

/* colour index for every 6-bit-per-channel colour: any colour / never black.
   Each channel is rounded to the nearest of 64 levels (#042): the earlier 5
   bits cut downwards moved the channels of a grey apart (55,57,47 became
   49,57,41) and 5.6 % of the grey cells came out green or blue; rounded 6
   bits: 2.1 %, the rest are greys with a real faint tint */
#define LEVELS 64
static uint8_t lut16[LEVELS * LEVELS * LEVELS];
static uint8_t lut16_visible[LEVELS * LEVELS * LEVELS];
static uint8_t level_of[256];               /* channel value -> nearest of the 64 levels */
static int lut16_ready;                     /* built on first use: 16-colour mode only (~0.1 s) */

#define HUE_MIN_CHROMA 10.0         /* LAB chroma below this: a grey */
#define HUE_SCALE 30.0              /* degrees of hue difference ... */
#define LIGHTNESS_SCALE 25.0        /* ... weigh like this much lightness difference */

static int distance_sq(int r1, int g1, int b1, int r2, int g2, int b2)
{
    return (r1 - r2) * (r1 - r2) + (g1 - g2) * (g1 - g2) + (b1 - b2) * (b1 - b2);
}

/* sRGB (0-255) -> linear light (0-1) */
static void rgb_to_linear(int r, int g, int b, double c[3])
{
    c[0] = r / 255.0;
    c[1] = g / 255.0;
    c[2] = b / 255.0;
    for (int i = 0; i < 3; i++)
        c[i] = c[i] <= 0.04045 ? c[i] / 12.92 : pow((c[i] + 0.055) / 1.055, 2.4);
}

/* linear light -> CIE LAB, D65 white */
static void linear_to_lab(const double c[3], double lab[3])
{
    double x = (0.4124 * c[0] + 0.3576 * c[1] + 0.1805 * c[2]) / 0.95047;
    double y = 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
    double z = (0.0193 * c[0] + 0.1192 * c[1] + 0.9505 * c[2]) / 1.08883;
    double f[3] = { x, y, z };
    for (int i = 0; i < 3; i++)
        f[i] = f[i] > 216.0 / 24389.0 ? cbrt(f[i]) : (24389.0 / 27.0 * f[i] + 16.0) / 116.0;
    lab[0] = 116.0 * f[1] - 16.0;
    lab[1] = 500.0 * (f[0] - f[1]);
    lab[2] = 200.0 * (f[1] - f[2]);
}

/* the hue rule for one colour; greys / chromatic: candidate indices */
static int hue_rule(const double lab[3], double palette_lab[16][3], const double palette_hue[16],
                    const int *greys, int grey_count)
{
    static const int chromatic[12] = { 1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 13, 14 };
    double chroma = sqrt(lab[1] * lab[1] + lab[2] * lab[2]);
    int best = greys[0];
    double best_distance = 1e30;
    if (chroma < HUE_MIN_CHROMA) {
        for (int i = 0; i < grey_count; i++) {
            double d = fabs(lab[0] - palette_lab[greys[i]][0]);
            if (d < best_distance) {
                best_distance = d;
                best = greys[i];
            }
        }
        return best;
    }
    double hue = atan2(lab[2], lab[1]) * (180.0 / M_PI);
    for (int i = 0; i < 12; i++) {
        int index = chromatic[i];
        double turn = fmod(fabs(hue - palette_hue[index]), 360.0);
        if (turn > 180.0)
            turn = 360.0 - turn;
        double h = turn / HUE_SCALE, l = (lab[0] - palette_lab[index][0]) / LIGHTNESS_SCALE;
        double d = h * h + l * l;
        if (d < best_distance) {
            best_distance = d;
            best = index;
        }
    }
    return best;
}

/* "0,170,...": 16 comma separated values, 0 when not exactly that */
static int read_vt_channel(const char *name, int out[16])
{
    char path[96], line[160];
    snprintf(path, sizeof path, "/sys/module/vt/parameters/default_%s", name);
    FILE *file = fopen(path, "r");
    if (!file)
        return 0;
    int count = 0;
    if (fgets(line, sizeof line, file)) {
        char *cursor = line;
        while (count < 16) {
            char *end;
            long value = strtol(cursor, &end, 10);
            if (end == cursor || value < 0 || value > 255)
                break;
            out[count++] = (int)value;
            cursor = *end == ',' ? end + 1 : end;
        }
    }
    fclose(file);
    return count == 16;
}

static void choose_palette16(void)
{
    const char *term = getenv("TERM");
    if (!term || strcmp(term, "linux") != 0) {
        memcpy(ansi16_rgb, xterm16_rgb, sizeof ansi16_rgb);
        palette16_source = "xterm";
        return;
    }
    int red[16], green[16], blue[16];
    if (read_vt_channel("red", red) && read_vt_channel("grn", green) && read_vt_channel("blu", blue)) {
        for (int index = 0; index < 16; index++) {
            ansi16_rgb[index][0] = (uint8_t)red[index];
            ansi16_rgb[index][1] = (uint8_t)green[index];
            ansi16_rgb[index][2] = (uint8_t)blue[index];
        }
        palette16_source = "linux console (sysfs)";
    } else {
        memcpy(ansi16_rgb, vga16_rgb, sizeof ansi16_rgb);
        palette16_source = "linux console (VGA)";
    }
}

void palette_init(void)
{
    choose_palette16();
    lut16_ready = 0;
}

/* the two 16-colour tables, from the palette chosen by palette_init() */
static void build_lut16(void)
{
    double palette_lab[16][3], palette_hue[16];
    for (int index = 0; index < 16; index++) {
        double linear[3];
        rgb_to_linear(ansi16_rgb[index][0], ansi16_rgb[index][1], ansi16_rgb[index][2], linear);
        linear_to_lab(linear, palette_lab[index]);
        palette_hue[index] = atan2(palette_lab[index][2], palette_lab[index][1]) * (180.0 / M_PI);
    }
    static const int greys_any[4] = { 0, 8, 7, 15 }, greys_visible[3] = { 8, 7, 15 };
    for (int v = 0; v < 256; v++)
        level_of[v] = (uint8_t)((v * (LEVELS - 1) + 127) / 255);
    /* each level's channel value and its linear light, once */
    double level_linear[LEVELS];
    for (int q = 0; q < LEVELS; q++) {
        int value = (q * 255 + (LEVELS - 1) / 2) / (LEVELS - 1);
        double c[3];
        rgb_to_linear(value, value, value, c);
        level_linear[q] = c[0];
    }
    for (int rq = 0; rq < LEVELS; rq++)
        for (int gq = 0; gq < LEVELS; gq++)
            for (int bq = 0; bq < LEVELS; bq++) {
                double linear[3] = { level_linear[rq], level_linear[gq], level_linear[bq] }, lab[3];
                linear_to_lab(linear, lab);
                int key = (rq * LEVELS + gq) * LEVELS + bq;
                lut16[key] = (uint8_t)hue_rule(lab, palette_lab, palette_hue, greys_any, 4);
                lut16_visible[key] = (uint8_t)hue_rule(lab, palette_lab, palette_hue, greys_visible, 3);
            }
    lut16_ready = 1;
}

const char *palette16_name(void)
{
    return palette16_source;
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
    return palette_quantize_fg(mode, rgb, 0);
}

uint32_t palette_quantize_fg(enum color_mode mode, uint32_t rgb, int on_default_bg)
{
    if (rgb == COLOR_DEFAULT || mode == COLOR_MONO)
        return COLOR_DEFAULT;
    int r = (int)(rgb >> 16) & 0xFF, g = (int)(rgb >> 8) & 0xFF, b = (int)rgb & 0xFF;
    switch (mode) {
    case COLOR_TRUE: return rgb & 0xFFFFFF;
    case COLOR_256:  return rgb_to_256(r, g, b);
    case COLOR_16: {
        if (!lut16_ready)
            build_lut16();
        int key = (level_of[r] * LEVELS + level_of[g]) * LEVELS + level_of[b];
        return on_default_bg ? lut16_visible[key] : lut16[key];
    }
    default:         return COLOR_DEFAULT;
    }
}

void palette_emit(struct outbuf *b, enum color_mode mode, uint32_t code, int background, int bold)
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
        if (code < 8 && background)
            OUTBUF_LIT(b, "25;");
        else if (code < 8 && !bold)
            OUTBUF_LIT(b, "22;");
        outbuf_put_uint(b, code < 8 ? (background ? 40 : 30) + code
                                    : (background ? 100 : 90) + code - 8);
        OUTBUF_LIT(b, "m");
        break;
    default:
        break;
    }
}
