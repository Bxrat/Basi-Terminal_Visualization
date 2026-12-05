#ifndef TV_BRIDGE_H
#define TV_BRIDGE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "bridge_proto.h"

/* What the core asks for; one frame of a height x width x channels matrix. */
struct bridge_frame_spec {
    int width;
    int height;
    int channels;               /* BRIDGE_CHANNELS_PIXELS or BRIDGE_CHANNELS_CELLS */
    float aspect;               /* on-screen height / width of one element */
    uint32_t flags;             /* BRIDGE_FLAG_* */
    uint64_t clock_ns;          /* play clock */
};

/* Owns the Python worker process, the shared pixel memory and the control
   socket. Single-threaded: driven from the core's poll loop. */
struct bridge {
    pid_t pid;
    int sock;
    int shm_fd;
    uint8_t *shm;
    size_t shm_size;
    size_t slot_capacity;

    int pending;                /* a request is in flight */
    uint32_t seq;
    struct bridge_msg request;  /* the request in flight */

    int has_frame;
    int shown_slot;
    int frame_width;
    int frame_height;
    int frame_channels;
    uint32_t frame_flags;
    uint64_t process_ns;
    uint64_t frames_received;
    uint64_t frame_clock_ns;    /* play clock the shown frame was requested for */
    uint64_t frame_media_ns;    /* its position inside the media file */

    int media_file;             /* HELLO: source is a timed file (video) */

    char label[BRIDGE_TEXT_MAX + 1];
    char error[BRIDGE_TEXT_MAX + 1];
    char log_path[256];
};

int  bridge_start(struct bridge *b, const char *source);
void bridge_stop(struct bridge *b);

/* Asks for the next frame into the slot not on screen. No-op while one is in flight. */
int  bridge_request(struct bridge *b, const struct bridge_frame_spec *spec);

/* Reads all pending messages; *got_frame is set when a new frame became current. */
int  bridge_receive(struct bridge *b, int *got_frame);

const uint8_t *bridge_frame(const struct bridge *b);

/* Last non-empty line of the worker log (usually the exception); -1 if none. */
int bridge_log_tail(const struct bridge *b, char *line, size_t len);

#endif
