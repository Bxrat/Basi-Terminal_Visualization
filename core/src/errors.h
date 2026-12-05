#ifndef TV_ERRORS_H
#define TV_ERRORS_H

enum tv_error {
    TV_OK = 0,
    TV_ERR_NOT_A_TTY,
    TV_ERR_TERMIOS,
    TV_ERR_OUT_OF_MEMORY,
    TV_ERR_SIGNAL_SETUP,
    TV_ERR_TIMER_SETUP,
    TV_ERR_IO,
    TV_ERR_BRIDGE_SETUP,
    TV_ERR_BRIDGE_PROTOCOL,
    TV_ERR_WORKER_EXITED,
    TV_ERR_WORKER_ERROR,
};

const char *tv_strerror(enum tv_error err);

#endif
