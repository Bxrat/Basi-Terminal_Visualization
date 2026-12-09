#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include "app.h"
#include "audio.h"
#include "bridge.h"
#include "clock.h"
#include "config.h"
#include "demo.h"
#include "encode.h"
#include "errors.h"
#include "grid.h"
#include "input.h"
#include "palette.h"
#include "render.h"
#include "term.h"
#include "ui.h"
#include "version.h"

enum { POLL_INPUT, POLL_SIGNAL, POLL_TIMER, POLL_BRIDGE, POLL_COUNT };

struct app {
    struct renderer renderer;
    struct grid back;
    uint8_t *pixels;
    size_t pixels_cap;
    int pixels_valid;

    /* source: built-in demo, or frames from the Python vision worker */
    int use_bridge;
    struct bridge bridge;
    uint64_t worker_ns_total;
    struct audio audio;         /* sound of media files */

    enum view_mode mode;
    int fill;
    int raw;                    /* art: baseline ramp instead of the engine */
    int classes;                /* art: classifier debug view (wins over raw) */
    int light;                  /* automatic brightness / contrast (worker) */
    enum encoder encoder;       /* photo mode */
    enum color_mode color;
    int utf8;
    int cols, rows;

    int running, paused, show_help;
    int fps_target;
    double fps, frame_ms;
    uint64_t last_tick_ns;
    uint64_t play_ns;           /* play clock: drives the demo and timed sources, frozen while paused */
    uint64_t play_last_ns;

    int signal_fd, timer_fd;
    int error;

    /* totals for --stats */
    uint64_t frames, frame_ns_total, bytes_total, run_start_ns;
};

static double smooth(double current, double sample)
{
    return current <= 0.0 ? sample : current + TV_STAT_SMOOTHING * (sample - current);
}

static int arm_timer(int fd, int fps)
{
    long period_ns = 1000000000L / fps;
    struct itimerspec spec;
    memset(&spec, 0, sizeof spec);
    spec.it_interval.tv_sec = period_ns / 1000000000L;
    spec.it_interval.tv_nsec = period_ns % 1000000000L;
    spec.it_value = spec.it_interval;
    return timerfd_settime(fd, 0, &spec, NULL);
}

static int setup_signals(void)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGWINCH);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGHUP);
    sigaddset(&set, SIGQUIT);
    sigaddset(&set, SIGCONT);
    if (sigprocmask(SIG_BLOCK, &set, NULL) != 0)
        return -1;
    signal(SIGPIPE, SIG_IGN);   /* a dead ssh pipe becomes EPIPE -> clean exit */
    return signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC);
}

static int app_resize(struct app *a)
{
    int cols, rows;
    if (term_size(&cols, &rows))
        return TV_ERR_IO;
    if (cols == a->cols && rows == a->rows)
        return TV_OK;
    if (grid_resize(&a->back, cols, rows) || renderer_resize(&a->renderer, cols, rows))
        return TV_ERR_OUT_OF_MEMORY;
    /* largest pixel grid any encoder needs: 1x2 pixels per cell, RGB */
    size_t need = (size_t)cols * (size_t)rows * 2 * 3;
    if (need > a->pixels_cap) {
        uint8_t *pixels = realloc(a->pixels, need);
        if (!pixels)
            return TV_ERR_OUT_OF_MEMORY;
        a->pixels = pixels;
        a->pixels_cap = need;
    }
    a->cols = cols;
    a->rows = rows;
    a->pixels_valid = 0;
    return TV_OK;
}

static void app_advance_clock(struct app *a)
{
    uint64_t now = clock_ns();
    /* the clock starts with the first frame: the worker's start-up is not playback */
    int started = !a->use_bridge || a->bridge.frames_received;
    if (!a->paused && started)
        a->play_ns += now - a->play_last_ns;
    a->play_last_ns = now;
}

static const char *view_label(const struct app *a)
{
    if (a->mode == VIEW_PHOTO)
        return encoder_name(a->encoder);
    if (a->classes)
        return "classes";
    if (a->raw)
        return a->fill ? "raw+fill" : "raw";
    return a->fill ? "art+fill" : "art";     /* f: letter fill of flat areas, as in raw */
}

/* the view, and ",nolight" while the automatic light (b) is off */
static const char *mode_label(const struct app *a)
{
    static char label[48];
    if (!a->use_bridge || a->light)
        return view_label(a);
    snprintf(label, sizeof label, "%s,nolight", view_label(a));
    return label;
}

/* Without the worker the built-in pattern stands in; art mode shows it through
   the ascii ramp since glyph choice belongs to the worker. */
static void draw_demo(struct app *a, int view_rows)
{
    enum encoder enc = a->mode == VIEW_ART ? ENC_ASCII : a->encoder;
    int width, height;
    encoder_pixel_size(enc, a->cols, view_rows, &width, &height);
    /* paused: reuse the last pixels, the frame costs only the encode + an empty diff */
    if (!a->paused || !a->pixels_valid) {
        demo_render(a->pixels, width, height, encoder_pixel_aspect(enc), (double)a->play_ns / 1e9);
        a->pixels_valid = 1;
    }
    encode_frame(&a->back, 0, a->pixels, width, height, enc, a->color, a->utf8);
}

/* The matrix the core would ask for right now. */
static struct bridge_frame_spec current_spec(const struct app *a)
{
    struct bridge_frame_spec spec = { .clock_ns = a->play_ns };
    int view_rows = a->rows - TV_STATUS_ROWS;
    if (a->mode == VIEW_ART) {
        spec.width = a->cols;
        spec.height = view_rows;
        spec.channels = BRIDGE_CHANNELS_CELLS;
        spec.aspect = encoder_pixel_aspect(ENC_ASCII);     /* one terminal cell */
        spec.flags = (a->fill ? BRIDGE_FLAG_FILL : 0) | (a->raw ? BRIDGE_FLAG_RAW : 0) |
                     (a->classes ? BRIDGE_FLAG_CLASSES : 0);
    } else {
        encoder_pixel_size(a->encoder, a->cols, view_rows, &spec.width, &spec.height);
        spec.channels = BRIDGE_CHANNELS_PIXELS;
        spec.aspect = encoder_pixel_aspect(a->encoder);
    }
    if (a->light)
        spec.flags |= BRIDGE_FLAG_LIGHT;
    return spec;
}

/* A delivered frame is drawn only if it is exactly what we would ask for now:
   after a resize or a mode switch a stale frame is dropped, never drawn shifted. */
static int frame_is_current(const struct app *a)
{
    if (!bridge_frame(&a->bridge))
        return 0;
    struct bridge_frame_spec spec = current_spec(a);
    return a->bridge.frame_width == spec.width && a->bridge.frame_height == spec.height
        && a->bridge.frame_channels == spec.channels && a->bridge.frame_flags == spec.flags;
}

static void draw_worker_frame(struct app *a, int view_rows)
{
    if (!frame_is_current(a)) {
        if (!a->bridge.frames_received)
            ui_notice(&a->back, view_rows, "waiting for vision worker...");
        return;
    }
    /* zero copy: read the worker's matrix straight from shared memory */
    const uint8_t *frame = bridge_frame(&a->bridge);
    if (a->bridge.frame_channels == BRIDGE_CHANNELS_CELLS)
        encode_cells(&a->back, 0, frame, a->bridge.frame_width, a->bridge.frame_height, a->color);
    else
        encode_frame(&a->back, 0, frame, a->bridge.frame_width, a->bridge.frame_height,
                     a->encoder, a->color, a->utf8);
}

static void app_frame(struct app *a)
{
    uint64_t start = clock_ns();
    app_advance_clock(a);

    struct cell blank = { ' ', COLOR_DEFAULT, COLOR_DEFAULT, ATTR_NONE };
    grid_fill(&a->back, 0, 0, a->cols, a->rows, blank);

    if (a->cols < TV_MIN_COLS || a->rows < TV_MIN_ROWS) {
        ui_too_small(&a->back, TV_MIN_COLS, TV_MIN_ROWS);
    } else {
        int view_rows = a->rows - TV_STATUS_ROWS;
        if (a->use_bridge)
            draw_worker_frame(a, view_rows);
        else
            draw_demo(a, view_rows);

        struct ui_stats stats = {
            .source = a->use_bridge ? a->bridge.label : "demo",
            .worker_ms = a->use_bridge ? (double)a->bridge.process_ns / 1e6 : -1.0,
            .encoder = mode_label(a),
            .color = a->color, .utf8 = a->utf8, .cols = a->cols, .rows = a->rows,
            .fps = a->fps, .fps_target = a->fps_target, .frame_ms = a->frame_ms,
            .frame_bytes = a->renderer.last_bytes, .paused = a->paused,
            .audio = a->use_bridge && a->bridge.media_file ? audio_label(&a->audio) : NULL,
        };
        ui_status_bar(&a->back, a->rows - 1, &stats);
        if (a->show_help)
            ui_help(&a->back, view_rows, a->color, a->utf8);
    }

    int err = renderer_present(&a->renderer, &a->back, STDOUT_FILENO);
    if (err) {
        a->error = err;
        a->running = 0;
    }
    uint64_t elapsed = clock_ns() - start;
    a->frame_ms = smooth(a->frame_ms, (double)elapsed / 1e6);
    a->frames++;
    a->frame_ns_total += elapsed;
    a->bytes_total += a->renderer.last_bytes;
}

/* Sound follows the video: the media position now is that of the shown frame
   plus the play clock elapsed since it was requested. */
static void app_sync_audio(struct app *a)
{
    if (!a->use_bridge || !a->bridge.media_file || !a->bridge.frames_received)
        return;
    app_advance_clock(a);
    uint64_t media_ns = a->bridge.frame_media_ns + (a->play_ns - a->bridge.frame_clock_ns);
    audio_sync(&a->audio, !a->paused, media_ns, a->play_ns);
}

/* Asks the worker for the next frame at the current view size (no-op while one is in flight). */
static void app_request(struct app *a)
{
    if (!a->use_bridge || a->cols < TV_MIN_COLS || a->rows < TV_MIN_ROWS)
        return;
    /* paused: no requests, unless the frame on screen no longer fits (resize, mode, fill) */
    if (a->paused && frame_is_current(a))
        return;
    app_advance_clock(a);
    struct bridge_frame_spec spec = current_spec(a);
    int err = bridge_request(&a->bridge, &spec);
    if (err) {
        a->error = err;
        a->running = 0;
    }
}

static void app_set_fps(struct app *a, int fps)
{
    if (fps < TV_MIN_FPS) fps = TV_MIN_FPS;
    if (fps > TV_MAX_FPS) fps = TV_MAX_FPS;
    a->fps_target = fps;
    arm_timer(a->timer_fd, fps);
}

static void app_handle_key(struct app *a, const struct key_event *event)
{
    switch (event->key) {
    case KEY_ESC:
        if (a->show_help)
            a->show_help = 0;
        else
            a->running = 0;
        break;
    case KEY_CTRL:
        if (event->ch == 'c')
            a->running = 0;
        else if (event->ch == 'l')
            renderer_invalidate(&a->renderer);
        else if (event->ch == 'z') {
            term_suspend();
            renderer_invalidate(&a->renderer);
        }
        break;
    case KEY_CHAR:
        switch (event->ch) {
        case 'q': case 'Q':
            a->running = 0;
            break;
        case 'h': case '?':
            a->show_help = !a->show_help;
            break;
        case ' ':
            app_advance_clock(a);   /* count time up to the toggle with the old state */
            a->paused = !a->paused;
            app_sync_audio(a);
            break;
        case 's':
            a->audio.muted = !a->audio.muted;
            app_sync_audio(a);
            break;
        case 'm':
            a->mode = a->mode == VIEW_ART ? VIEW_PHOTO : VIEW_ART;
            a->pixels_valid = 0;
            app_request(a);
            break;
        case 'f':
            if (a->mode == VIEW_ART) {
                a->fill = !a->fill;
                app_request(a);
            }
            break;
        case 'r':
            if (a->mode == VIEW_ART) {
                a->raw = !a->raw;
                app_request(a);
            }
            break;
        case 'd':
            if (a->mode == VIEW_ART) {
                a->classes = !a->classes;
                app_request(a);
            }
            break;
        case 'e':
            if (a->mode == VIEW_PHOTO) {
                a->encoder = (enum encoder)((a->encoder + 1) % ENC_COUNT);
                a->pixels_valid = 0;
                app_request(a);
            }
            break;
        case 'b':
            a->light = !a->light;
            app_request(a);
            break;
        case 'c':
            a->color = (enum color_mode)((a->color + 1) % COLOR_MODE_COUNT);
            renderer_set_color(&a->renderer, a->color);
            app_request(a);         /* redraw now, also while paused */
            break;
        case '+': case '=':
            app_set_fps(a, a->fps_target + TV_FPS_STEP);
            break;
        case '-':
            app_set_fps(a, a->fps_target - TV_FPS_STEP);
            break;
        }
        break;
    default:
        break;
    }
}

static void app_handle_signals(struct app *a)
{
    struct signalfd_siginfo info;
    while (read(a->signal_fd, &info, sizeof info) == (ssize_t)sizeof info) {
        switch (info.ssi_signo) {
        case SIGWINCH: {
            int err = app_resize(a);
            if (err) {
                a->error = err;
                a->running = 0;
            }
            break;
        }
        case SIGCONT:   /* resumed after an external stop: the screen may be stale */
            term_enter();
            renderer_invalidate(&a->renderer);
            break;
        default:
            a->running = 0;
            break;
        }
    }
}

static void app_free(struct app *a)
{
    if (a->signal_fd >= 0) close(a->signal_fd);
    if (a->timer_fd >= 0) close(a->timer_fd);
    if (a->use_bridge) {
        audio_stop(&a->audio);
        bridge_stop(&a->bridge);
    }
    renderer_free(&a->renderer);
    grid_free(&a->back);
    free(a->pixels);
}

static void print_stats(const struct app *a)
{
    double seconds = (double)(clock_ns() - a->run_start_ns) / 1e9;
    if (!a->frames || seconds <= 0.0)
        return;
    fprintf(stderr, "frames      %llu in %.2f s (%.1f fps, target %d)\n",
            (unsigned long long)a->frames, seconds, a->frames / seconds, a->fps_target);
    fprintf(stderr, "frame time  %.3f ms avg (build + diff + write)\n",
            (double)a->frame_ns_total / a->frames / 1e6);
    fprintf(stderr, "output      %.1f KB/frame avg, %.2f MB/s\n",
            (double)a->bytes_total / a->frames / 1024.0, (double)a->bytes_total / seconds / 1e6);
    fprintf(stderr, "mode        %dx%d, %s, %s, %s\n", a->cols, a->rows,
            mode_label(a), palette_name(a->color), a->utf8 ? "utf-8" : "ascii");
    if (a->use_bridge && a->bridge.frames_received)
        fprintf(stderr, "worker      %llu frames, %.3f ms avg processing (%s)\n",
                (unsigned long long)a->bridge.frames_received,
                (double)a->worker_ns_total / a->bridge.frames_received / 1e6, a->bridge.label);
    if (a->use_bridge && a->bridge.media_file) {
        const char *label = audio_label(&a->audio);
        fprintf(stderr, "audio       %s, player started %u times\n",
                label ? label : "off (ssh session)", a->audio.starts);
    }
}

/* Details the generic error message cannot carry; printed after the tty is restored. */
static void print_worker_detail(const struct app *a, int err)
{
    char last_line[256];
    if (err == TV_ERR_WORKER_ERROR && a->bridge.error[0])
        fprintf(stderr, TV_NAME ": worker: %s\n", a->bridge.error);
    else if (err == TV_ERR_WORKER_EXITED && bridge_log_tail(&a->bridge, last_line, sizeof last_line) == 0)
        fprintf(stderr, TV_NAME ": worker: %s\n", last_line);
    if (err == TV_ERR_WORKER_EXITED || err == TV_ERR_WORKER_ERROR || err == TV_ERR_BRIDGE_PROTOCOL)
        fprintf(stderr, TV_NAME ": worker log: %s\n", a->bridge.log_path);
}

static void resolve_modes(const struct options *opt, const struct term_caps *caps,
                          enum color_mode *color, int *utf8)
{
    *color = opt->color_forced ? opt->color : caps->color;
    *utf8 = caps->utf8 && !opt->ascii_forced;
}

int app_print_caps(const struct options *opt)
{
    struct term_caps caps;
    term_detect_caps(&caps);
    enum color_mode color;
    int utf8, cols, rows;
    resolve_modes(opt, &caps, &color, &utf8);
    printf("TERM       %s\n", caps.term);
    printf("COLORTERM  %s\n", caps.colorterm);
    printf("codeset    %s\n", caps.codeset);
    printf("tty        %s\n", isatty(STDOUT_FILENO) ? "yes" : "no");
    if (term_size(&cols, &rows) == 0)
        printf("size       %dx%d\n", cols, rows);
    printf("color      %s%s\n", palette_name(color), opt->color_forced ? " (forced)" : "");
    palette_init();
    printf("palette16  %s, hue rule\n", palette16_name());
    printf("charset    %s%s\n", utf8 ? "utf-8" : "ascii", opt->ascii_forced ? " (forced)" : "");
    return TV_OK;
}

int app_run(const struct options *opt)
{
    struct app a;
    memset(&a, 0, sizeof a);
    a.signal_fd = a.timer_fd = -1;
    a.encoder = opt->encoder;
    a.mode = opt->mode;
    /* default: raw + letter fill, light enough for any machine; the engine
       (r key, --engine) costs ~3x more per frame (decision 2026-12-06) */
    a.raw = opt->raw || !opt->engine;
    a.fill = opt->fill || !opt->engine;
    a.classes = opt->classes;
    a.light = !opt->no_light;
    a.fps_target = opt->fps;
    a.running = 1;

    struct term_caps caps;
    term_detect_caps(&caps);
    resolve_modes(opt, &caps, &a.color, &a.utf8);
    palette_init();

    int err = renderer_init(&a.renderer, a.color, a.utf8);
    if (err)
        goto done;
    if ((a.signal_fd = setup_signals()) < 0) {
        err = TV_ERR_SIGNAL_SETUP;
        goto done;
    }
    if ((a.timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)) < 0
        || arm_timer(a.timer_fd, a.fps_target) != 0) {
        err = TV_ERR_TIMER_SETUP;
        goto done;
    }
    if (opt->source && strcmp(opt->source, "demo") != 0) {
        a.use_bridge = 1;
        audio_init(&a.audio, opt->source, opt->mute);
        if ((err = bridge_start(&a.bridge, opt->source)) != TV_OK)
            goto done;
    }
    if ((err = term_init()) != TV_OK)
        goto done;
    if ((err = app_resize(&a)) != TV_OK)
        goto done;

    a.play_last_ns = a.last_tick_ns = a.run_start_ns = clock_ns();
    app_request(&a);
    app_frame(&a);

    struct pollfd fds[POLL_COUNT] = {
        [POLL_INPUT]  = { .fd = STDIN_FILENO, .events = POLLIN },
        [POLL_SIGNAL] = { .fd = a.signal_fd,  .events = POLLIN },
        [POLL_TIMER]  = { .fd = a.timer_fd,   .events = POLLIN },
        [POLL_BRIDGE] = { .fd = a.use_bridge ? a.bridge.sock : -1, .events = POLLIN },
    };
    struct key_event events[TV_MAX_KEYS_PER_READ];

    while (a.running) {
        if (poll(fds, POLL_COUNT, -1) < 0) {
            if (errno == EINTR)
                continue;
            a.error = TV_ERR_IO;
            break;
        }
        int need_frame = 0;

        if (fds[POLL_INPUT].revents & (POLLHUP | POLLERR)) {
            a.running = 0;
        } else if (fds[POLL_INPUT].revents & POLLIN) {
            int count = input_read(STDIN_FILENO, events, TV_MAX_KEYS_PER_READ);
            if (count < 0)
                a.running = 0;
            for (int index = 0; index < count && a.running; index++)
                app_handle_key(&a, &events[index]);
            need_frame = 1;     /* react to keys immediately, not on the next tick */
        }
        if (fds[POLL_SIGNAL].revents & POLLIN) {
            app_handle_signals(&a);
            need_frame = 1;
        }
        if (fds[POLL_TIMER].revents & POLLIN) {
            uint64_t expirations;
            if (read(a.timer_fd, &expirations, sizeof expirations) > 0) {
                /* missed ticks are dropped: we render once, never catch up */
                if (a.use_bridge) {
                    app_request(&a);    /* the frame is drawn when the worker answers */
                } else {
                    uint64_t now = clock_ns();
                    a.fps = smooth(a.fps, 1e9 / (double)(now - a.last_tick_ns));
                    a.last_tick_ns = now;
                    need_frame = 1;
                }
            }
        }
        if (fds[POLL_BRIDGE].revents & (POLLIN | POLLHUP | POLLERR)) {
            int got_frame = 0;
            int err_bridge = bridge_receive(&a.bridge, &got_frame);
            if (err_bridge) {
                a.error = err_bridge;
                a.running = 0;
            } else if (got_frame) {
                if (!frame_is_current(&a))
                    app_request(&a);    /* stale size/mode: ask again right away */
                uint64_t now = clock_ns();
                a.fps = smooth(a.fps, 1e9 / (double)(now - a.last_tick_ns));
                a.last_tick_ns = now;
                a.worker_ns_total += a.bridge.process_ns;
                app_sync_audio(&a);
                need_frame = 1;
            }
        }
        if (need_frame && a.running)
            app_frame(&a);
    }
    if (!err)
        err = a.error;

done:
    term_leave();
    if (a.use_bridge)
        print_worker_detail(&a, err);
    if (opt->print_stats)
        print_stats(&a);
    app_free(&a);
    return err;
}
