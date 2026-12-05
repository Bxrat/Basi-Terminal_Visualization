#include <math.h>
#include <stddef.h>

#include "demo.h"

#define PI_F         3.14159265f
#define PLASMA_SCALE 8.0f
#define DISC_RADIUS  0.18f      /* fraction of height */
#define CHECKER_W    0.2f       /* fraction of width */
#define CHECKER_H    0.3f       /* fraction of height */

static inline uint8_t channel(float phase)
{
    return (uint8_t)(127.5f + 127.5f * sinf(phase));
}

void demo_render(uint8_t *pixels, int width, int height, float pixel_aspect, double seconds)
{
    float t = (float)seconds;
    float disc_x = width * (0.5f + 0.35f * cosf(t * 0.7f));
    float disc_y = height * (0.5f + 0.35f * sinf(t * 0.9f));
    float radius = height * DISC_RADIUS * pixel_aspect;   /* in horizontal pixel units */
    int checker_w = (int)(width * CHECKER_W), checker_h = (int)(height * CHECKER_H);

    for (int y = 0; y < height; y++) {
        float fy = (float)y / height * PLASMA_SCALE;
        float dy = (y - disc_y) * pixel_aspect;
        uint8_t *p = pixels + (size_t)y * width * 3;
        for (int x = 0; x < width; x++, p += 3) {
            if (x < checker_w && y < checker_h) {
                uint8_t v = ((x + y) & 1) ? 255 : 0;
                p[0] = p[1] = p[2] = v;
                continue;
            }
            float dx = x - disc_x;
            float distance = sqrtf(dx * dx + dy * dy);
            if (distance < radius) {
                uint8_t v = distance > radius - 1.5f ? 0 : 240;
                p[0] = p[1] = p[2] = v;
                continue;
            }
            float fx = (float)x / width * PLASMA_SCALE;
            float cx = fx - PLASMA_SCALE / 2, cy = fy - PLASMA_SCALE / 2;
            float v = sinf(fx + t) + sinf((fy + t) * 0.5f) + sinf((fx + fy + t) * 0.5f)
                    + sinf(sqrtf(cx * cx + cy * cy) + t);
            v *= PI_F * 0.25f;
            p[0] = channel(v);
            p[1] = channel(v + 2.094f);
            p[2] = channel(v + 4.189f);
        }
    }
}
