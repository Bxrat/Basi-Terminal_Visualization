#include "errors.h"

const char *tv_strerror(enum tv_error err)
{
    switch (err) {
    case TV_OK:                       return "ok";
    case TV_ERR_NOT_A_TTY:            return "stdin/stdout is not a terminal";
    case TV_ERR_TERMIOS:              return "cannot configure terminal (termios)";
    case TV_ERR_OUT_OF_MEMORY:        return "out of memory";
    case TV_ERR_SIGNAL_SETUP:         return "cannot set up signal handling";
    case TV_ERR_TIMER_SETUP:          return "cannot set up frame timer";
    case TV_ERR_IO:                   return "terminal i/o error";
    case TV_ERR_BRIDGE_SETUP:         return "cannot start the vision worker (memfd/socket/fork)";
    case TV_ERR_BRIDGE_PROTOCOL:      return "vision worker broke the bridge protocol";
    case TV_ERR_WORKER_EXITED:        return "vision worker exited unexpectedly";
    case TV_ERR_WORKER_ERROR:         return "vision worker reported an error";
    }
    return "unknown error";
}
