#ifndef TV_CONFIG_H
#define TV_CONFIG_H

/* frame pacing */
#define TV_DEFAULT_FPS        30
#define TV_MIN_FPS            1
#define TV_MAX_FPS            120
#define TV_FPS_STEP           5

/* layout */
#define TV_MIN_COLS           40
#define TV_MIN_ROWS           10
#define TV_STATUS_ROWS        1

/* exponential moving average weight for displayed stats */
#define TV_STAT_SMOOTHING     0.1

/* buffers */
#define TV_INPUT_BUFFER       256
#define TV_MAX_KEYS_PER_READ  64
#define TV_OUTBUF_INITIAL     (64 * 1024)
/* worst case bytes per changed cell: cursor move + reset/attrs + fg + bg + glyph */
#define TV_MAX_BYTES_PER_CELL 80
#define TV_FRAME_OVERHEAD     256

/* vision bridge */
#define TV_WORKER_MODULE          "vision.worker"
#define TV_BRIDGE_SLOT_STEP       (1024 * 1024)   /* slot sizes grow in 1 MiB steps */
#define TV_BRIDGE_STOP_TIMEOUT_MS 500             /* then SIGKILL */

/* audio of media files (local sessions only) */
#define TV_AUDIO_PLAYER           "ffplay"
#define TV_AUDIO_RESYNC_MS        150   /* restart the player if the video jumps further */

#endif
