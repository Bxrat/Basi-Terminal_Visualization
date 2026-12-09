#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli.h"
#include "config.h"
#include "version.h"

#define OPT_CAPS  1000
#define OPT_STATS 1001
#define OPT_FILL  1002
#define OPT_MUTE  1003
#define OPT_RAW   1004
#define OPT_CLASSES 1005
#define OPT_ENGINE 1006
#define OPT_NO_LIGHT 1008

static void print_usage(FILE *out)
{
    fprintf(out,
        "Usage: " TV_NAME " [options] [source]\n"
        "\n"
        "Character based terminal viewer for images, video, cameras and screens.\n"
        "With no source (or 'demo') the built-in C test pattern is shown.\n"
        "Any other source is opened by the Python vision worker:\n"
        "  FILE              image or video file\n"
        "  cam, cam:N        camera /dev/video0, /dev/videoN (or the device path itself)\n"
        "  screen, screen:N  X11 desktop, screen N (default 1)\n"
        "  test              the worker's test pattern\n"
        "\n"
        "Options:\n"
        "  -f, --fps N            target frame rate (%d-%d, default %d)\n"
        "  -c, --color MODE       true | 256 | 16 | mono (default: detected)\n"
        "  -m, --mode MODE        art | photo (default: art)\n"
        "      --engine           art: start with the engine (heavier) instead of raw + fill\n"
        "      --no-light         no automatic brightness / contrast for dark scenes\n"
        "      --fill             art: letter fill of flat areas (on by default in raw)\n"
        "      --raw              art: classic luminance ramp (the default)\n"
        "      --classes          art: debug view of the cell classes\n"
        "      --mute             start videos without sound (no sound over SSH anyway)\n"
        "  -e, --encoder NAME     photo: half | ascii (default: half)\n"
        "  -a, --ascii            ASCII only output (serial consoles, no UTF-8)\n"
        "      --caps             print detected terminal capabilities and exit\n"
        "      --stats            print frame statistics after exit\n"
        "  -h, --help             show this help\n"
        "  -V, --version          show version\n"
        "\n"
        "Keys: q quit, h help, space pause, m mode, f fill, r raw, d classes, e encoder, b light, c color, s sound, +/- fps\n",
        TV_MIN_FPS, TV_MAX_FPS, TV_DEFAULT_FPS);
}

static int usage_error(const char *message, const char *value)
{
    fprintf(stderr, TV_NAME ": %s '%s'\n", message, value);
    fprintf(stderr, "Try '" TV_NAME " --help'.\n");
    return -1;
}

int cli_parse(int argc, char **argv, struct options *opt)
{
    static const struct option long_options[] = {
        { "fps",     required_argument, NULL, 'f' },
        { "color",   required_argument, NULL, 'c' },
        { "encoder", required_argument, NULL, 'e' },
        { "mode",    required_argument, NULL, 'm' },
        { "fill",    no_argument,       NULL, OPT_FILL },
        { "mute",    no_argument,       NULL, OPT_MUTE },
        { "raw",     no_argument,       NULL, OPT_RAW },
        { "engine",  no_argument,       NULL, OPT_ENGINE },
        { "no-light", no_argument,      NULL, OPT_NO_LIGHT },
        { "classes", no_argument,       NULL, OPT_CLASSES },
        { "ascii",   no_argument,       NULL, 'a' },
        { "caps",    no_argument,       NULL, OPT_CAPS },
        { "stats",   no_argument,       NULL, OPT_STATS },
        { "help",    no_argument,       NULL, 'h' },
        { "version", no_argument,       NULL, 'V' },
        { NULL, 0, NULL, 0 },
    };

    memset(opt, 0, sizeof *opt);
    opt->fps = TV_DEFAULT_FPS;
    opt->encoder = ENC_HALF;
    opt->mode = VIEW_ART;

    int option;
    while ((option = getopt_long(argc, argv, "f:c:e:m:ahV", long_options, NULL)) != -1) {
        switch (option) {
        case 'f': {
            char *end;
            long fps = strtol(optarg, &end, 10);
            if (*end || fps < TV_MIN_FPS || fps > TV_MAX_FPS)
                return usage_error("invalid fps", optarg);
            opt->fps = (int)fps;
            break;
        }
        case 'c':
            if (palette_parse(optarg, &opt->color))
                return usage_error("unknown color mode", optarg);
            opt->color_forced = 1;
            break;
        case 'e':
            if (encoder_parse(optarg, &opt->encoder))
                return usage_error("unknown encoder", optarg);
            break;
        case 'm':
            if (strcmp(optarg, "art") == 0)
                opt->mode = VIEW_ART;
            else if (strcmp(optarg, "photo") == 0)
                opt->mode = VIEW_PHOTO;
            else
                return usage_error("unknown mode", optarg);
            break;
        case OPT_FILL:
            opt->fill = 1;
            break;
        case OPT_RAW:
            opt->raw = 1;
            break;
        case OPT_ENGINE:
            opt->engine = 1;
            break;
        case OPT_NO_LIGHT:
            opt->no_light = 1;
            break;
        case OPT_CLASSES:
            opt->classes = 1;
            break;
        case OPT_MUTE:
            opt->mute = 1;
            break;
        case 'a':
            opt->ascii_forced = 1;
            break;
        case OPT_CAPS:
            opt->print_caps = 1;
            break;
        case OPT_STATS:
            opt->print_stats = 1;
            break;
        case 'h':
            print_usage(stdout);
            return 1;
        case 'V':
            printf(TV_NAME " " TV_VERSION "\n");
            return 1;
        default:
            fprintf(stderr, "Try '" TV_NAME " --help'.\n");
            return -1;
        }
    }
    if (optind < argc)
        opt->source = argv[optind++];
    if (optind < argc)
        return usage_error("unexpected argument", argv[optind]);
    return 0;
}
