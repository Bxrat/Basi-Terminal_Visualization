#ifndef TV_UI_H
#define TV_UI_H

#include <stddef.h>

#include "grid.h"
#include "palette.h"

struct ui_stats {
    const char *source;
    double worker_ms;           /* < 0: no worker */
    const char *encoder;
    enum color_mode color;
    int utf8;
    int cols;
    int rows;
    double fps;
    int fps_target;
    double frame_ms;
    size_t frame_bytes;
    int paused;
    const char *audio;          /* NULL: no sound for this source / session */
};

void ui_status_bar(struct grid *g, int y, const struct ui_stats *s);
void ui_help(struct grid *g, int view_rows, enum color_mode color, int utf8);
void ui_notice(struct grid *g, int view_rows, const char *text);
void ui_too_small(struct grid *g, int min_cols, int min_rows);

#endif
