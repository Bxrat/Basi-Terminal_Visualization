#ifndef TV_BRIDGE_PROTO_H
#define TV_BRIDGE_PROTO_H

#include <stdint.h>

/* Wire protocol between the C core and the Python vision worker.
   Mirrored in vision/bridge.py; change both together and bump the version.

   Transport
     control : AF_UNIX SOCK_SEQPACKET socketpair (one message per packet)
     frames  : memfd shared memory, split into two equal slots

   Flow (one request in flight at most, so no locks are needed)
     worker -> core  HELLO    seq = protocol version, text = source label,
                              flags = BRIDGE_HELLO_*
     core -> worker  REQUEST  write a height x width x channels uint8 matrix
                              at offset, for play clock clock_ns
       channels 3 (photo mode): width x height RGB pixels
       channels 4 (art mode)  : width = cols, height = rows, each cell
                                [ascii, r, g, b]; the worker picks the glyph
     worker -> core  FRAME    done; same seq/offset/size; clock_ns = position
                              inside the media file of the frame (media
                              sources only, wraps when the video loops)
     worker -> core  ERROR    text = reason; worker exits afterwards
   The core never reads the slot it has requested, and requests the other
   slot only after it switched to the one just delivered. */

#define BRIDGE_PROTOCOL_VERSION 9
#define BRIDGE_CHANNELS_PIXELS  3       /* RGB, uint8, row-major, no padding */
#define BRIDGE_CHANNELS_CELLS   4       /* ascii, r, g, b */
#define BRIDGE_TEXT_MAX         200

/* REQUEST flags: user choices the worker must honour */
#define BRIDGE_FLAG_FILL        (1u << 0)   /* art (engine and raw): flat cells get the
                                               letter fill (lines keep their glyphs) */
#define BRIDGE_FLAG_RAW         (1u << 1)   /* art: classic luminance ramp instead of the
                                               engine (the comparison baseline) */
#define BRIDGE_FLAG_CLASSES     (1u << 2)   /* art: debug view of the cell classifier
                                               (flat / ramp / texture / edge / thin) */
#define BRIDGE_FLAG_LIGHT       (1u << 3)   /* automatic brightness / contrast for dark and
                                               flat scenes (vision/light.py; `b`, --no-light) */

/* HELLO flags: what the source is */
#define BRIDGE_HELLO_MEDIA_FILE (1u << 0)   /* timed file (video): FRAME carries its media
                                               position, the core may play its audio */

enum bridge_msg_type {
    BRIDGE_MSG_HELLO   = 1,
    BRIDGE_MSG_REQUEST = 2,
    BRIDGE_MSG_FRAME   = 3,
    BRIDGE_MSG_ERROR   = 4,
};

/* native byte order (same machine), 72 bytes, no padding: Python "=8I5Q" */
struct bridge_msg {
    uint32_t type;
    uint32_t seq;
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t aspect_x1000;      /* height / width of one matrix element on screen * 1000
                                   (photo: a pixel, art: a terminal cell) */
    uint32_t flags;             /* REQUEST: BRIDGE_FLAG_*, HELLO: BRIDGE_HELLO_* */
    uint32_t reserved;          /* keeps the 64-bit fields aligned; must be 0 */
    uint64_t offset;            /* slot start in shared memory */
    uint64_t capacity;          /* bytes available in the slot */
    uint64_t shm_size;          /* total shared memory size (worker remaps if larger) */
    uint64_t process_ns;        /* worker time spent on the frame */
    uint64_t clock_ns;          /* REQUEST: core play clock (frozen while paused);
                                   timed sources (video) pick their frame from it.
                                   FRAME: media position of the frame */
};

_Static_assert(sizeof(struct bridge_msg) == 72, "bridge_msg layout must match vision/bridge.py");

#endif
