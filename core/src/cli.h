#ifndef TV_CLI_H
#define TV_CLI_H

#include "encode.h"
#include "palette.h"

enum view_mode {
    VIEW_ART,                   /* worker picks an ASCII glyph + colour per cell */
    VIEW_PHOTO,                 /* worker sends pixels, the core encodes them */
};

struct options {
    int fps;
    int color_forced;           /* 0: use detected mode */
    enum color_mode color;
    int ascii_forced;
    enum encoder encoder;       /* photo mode only */
    enum view_mode mode;
    int fill;                   /* art mode: fill cells without edges */
    int raw;                    /* art mode: classic luminance ramp (baseline, default) */
    int engine;                 /* art mode: start with the engine instead of raw + fill */
    int no_light;               /* no automatic brightness / contrast for dark scenes */
    int classes;                /* art mode: cell classifier debug view */
    int mute;                   /* start with video sound off */
    int print_caps;
    int print_stats;            /* summary on stderr after exit */
    const char *source;         /* NULL or "demo": C test pattern, else vision worker */
};

/* Returns 0 to run, 1 if the program should exit successfully (help/version),
   -1 on a usage error (message already printed). */
int cli_parse(int argc, char **argv, struct options *opt);

#endif
