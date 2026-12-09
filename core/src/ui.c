#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "version.h"

#define UI_FG      0xC8C8C8u
#define UI_BG      0x262626u
#define UI_ACCENT  0x5FAFFFu
#define UI_WARN    0xFFAF5Fu
#define UI_PANEL   0x1C1C1Cu

static const char *help_lines[] = {
    "q  Esc  Ctrl+C   quit",
    "h  ?             toggle this help",
    "space            pause / resume",
    "m                art / photo mode",
    "f                art: letter fill of flat areas on / off",
    "r                art: engine / raw (baseline)",
    "d                art: cell classes (debug view)",
    "e                photo: next encoder",
    "b                automatic light (dark scenes) on / off",
    "c                next color mode",
    "s                video sound on / off (local)",
    "+  -             target fps",
    "Ctrl+L           full redraw",
    "Ctrl+Z           suspend to shell",
};
#define HELP_COUNT ((int)(sizeof help_lines / sizeof help_lines[0]))
#define HELP_PADDING 6     /* border + 2 spaces on the left, space + border on the right */

void ui_status_bar(struct grid *g, int y, const struct ui_stats *s)
{
    /* in mono the bar is shown in reverse video since colors are dropped */
    uint32_t attr = s->color == COLOR_MONO ? ATTR_REVERSE : ATTR_NONE;
    struct cell blank = { ' ', UI_FG, UI_BG, attr };
    grid_fill(g, 0, y, g->cols, 1, blank);

    const char *sep = s->utf8 ? " │ " : " | ";
    char text[256];
    int x = grid_text(g, 0, y, " " TV_NAME, UI_ACCENT, UI_BG, attr | ATTR_BOLD);
    snprintf(text, sizeof text, "%s%s%s%s%s%s%s%dx%d%s%5.1f/%d fps%s%5.2f ms%s%7.1f KB/f",
             sep, s->source, sep, s->encoder, sep, palette_name(s->color),
             sep, s->cols, s->rows, sep, s->fps, s->fps_target,
             sep, s->frame_ms, sep, s->frame_bytes / 1024.0);
    x = grid_text(g, x, y, text, UI_FG, UI_BG, attr);
    if (s->worker_ms >= 0.0) {
        snprintf(text, sizeof text, "%spy %5.2f ms", sep, s->worker_ms);
        x = grid_text(g, x, y, text, UI_FG, UI_BG, attr);
    }

    /* right side, by priority: the least important part is dropped first
       when the bar is too narrow (help hint, then sound, never PAUSED) */
    const char *audio = s->audio ? s->audio : "";
    const char *audio_gap = s->audio ? "  " : "";
    for (int keep = 2; keep >= 0; keep--) {
        char right[64];
        snprintf(right, sizeof right, "%s%s%s%s", s->paused ? "PAUSED  " : "",
                 keep >= 1 ? audio : "", keep >= 1 ? audio_gap : "", keep >= 2 ? "h: help " : "");
        int right_x = g->cols - text_width(right);
        if (right_x > x) {
            grid_text(g, right_x, y, right, s->paused ? UI_WARN : UI_FG, UI_BG, attr);
            break;
        }
    }
}

void ui_help(struct grid *g, int view_rows, enum color_mode color, int utf8)
{
    /* the panel grows with its longest line (all ASCII: bytes = columns) */
    int width = 0;
    for (int index = 0; index < HELP_COUNT; index++) {
        int len = (int)strlen(help_lines[index]);
        if (len > width)
            width = len;
    }
    width += HELP_PADDING;
    int height = HELP_COUNT + 4;
    if (width > g->cols || height > view_rows)
        return;
    int left = (g->cols - width) / 2, top = (view_rows - height) / 2;
    uint32_t attr = color == COLOR_MONO ? ATTR_REVERSE : ATTR_NONE;

    struct cell blank = { ' ', UI_FG, UI_PANEL, attr };
    grid_fill(g, left, top, width, height, blank);

    uint32_t h_line = utf8 ? 0x2500 : '-', v_line = utf8 ? 0x2502 : '|';
    uint32_t corners[4] = { '+', '+', '+', '+' };
    if (utf8) {
        corners[0] = 0x250C; corners[1] = 0x2510; corners[2] = 0x2514; corners[3] = 0x2518;
    }
    for (int x = left; x < left + width; x++) {
        grid_at(g, x, top)->glyph = h_line;
        grid_at(g, x, top + height - 1)->glyph = h_line;
    }
    for (int y = top; y < top + height; y++) {
        grid_at(g, left, y)->glyph = v_line;
        grid_at(g, left + width - 1, y)->glyph = v_line;
    }
    grid_at(g, left, top)->glyph = corners[0];
    grid_at(g, left + width - 1, top)->glyph = corners[1];
    grid_at(g, left, top + height - 1)->glyph = corners[2];
    grid_at(g, left + width - 1, top + height - 1)->glyph = corners[3];
    for (int x = left; x < left + width; x++) {
        grid_at(g, x, top)->fg = UI_ACCENT;
        grid_at(g, x, top + height - 1)->fg = UI_ACCENT;
    }
    for (int y = top; y < top + height; y++) {
        grid_at(g, left, y)->fg = UI_ACCENT;
        grid_at(g, left + width - 1, y)->fg = UI_ACCENT;
    }

    grid_text(g, left + 2, top, " " TV_NAME " " TV_VERSION " ", UI_ACCENT, UI_PANEL, attr | ATTR_BOLD);
    for (int index = 0; index < HELP_COUNT; index++)
        grid_text(g, left + 3, top + 2 + index, help_lines[index], UI_FG, UI_PANEL, attr);
}

void ui_notice(struct grid *g, int view_rows, const char *text)
{
    int x = (g->cols - text_width(text)) / 2;
    grid_text(g, x > 0 ? x : 0, view_rows / 2, text, UI_WARN, COLOR_DEFAULT, ATTR_NONE);
}

void ui_too_small(struct grid *g, int min_cols, int min_rows)
{
    char text[64];
    snprintf(text, sizeof text, "terminal too small (%dx%d), need %dx%d",
             g->cols, g->rows, min_cols, min_rows);
    int x = (g->cols - text_width(text)) / 2;
    grid_text(g, x > 0 ? x : 0, g->rows / 2, text, UI_WARN, COLOR_DEFAULT, ATTR_NONE);
}
