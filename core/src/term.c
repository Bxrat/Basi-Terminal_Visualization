#include <errno.h>
#include <langinfo.h>
#include <locale.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "errors.h"
#include "term.h"

/* alt screen, hide cursor, no autowrap (writing the last cell must not scroll) */
static const char enter_sequence[] = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[H\x1b[2J";
static const char leave_sequence[] = "\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l";

static struct termios saved_state;
static volatile sig_atomic_t raw_active = 0;
static const int crash_signals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };

static void write_all(const char *s, size_t n)
{
    while (n) {
        ssize_t written = write(STDOUT_FILENO, s, n);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return;
        }
        s += written;
        n -= (size_t)written;
    }
}

void term_detect_caps(struct term_caps *caps)
{
    setlocale(LC_CTYPE, "");
    const char *codeset = nl_langinfo(CODESET);
    const char *term = getenv("TERM");
    const char *colorterm = getenv("COLORTERM");

    caps->codeset = codeset ? codeset : "(unknown)";
    caps->utf8 = codeset && (strcasecmp(codeset, "UTF-8") == 0 || strcasecmp(codeset, "utf8") == 0);
    caps->term = term ? term : "(unset)";
    caps->colorterm = colorterm ? colorterm : "(unset)";

    if (!term || strcmp(term, "dumb") == 0)
        caps->color = COLOR_MONO;
    else if (colorterm && (strstr(colorterm, "truecolor") || strstr(colorterm, "24bit")))
        caps->color = COLOR_TRUE;
    else if (strstr(term, "256color"))
        caps->color = COLOR_256;
    else
        caps->color = COLOR_16;
}

int term_enter(void)
{
    if (raw_active)
        return TV_OK;
    struct termios raw = saved_state;
    cfmakeraw(&raw);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0)
        return TV_ERR_TERMIOS;
    write_all(enter_sequence, sizeof enter_sequence - 1);
    raw_active = 1;
    return TV_OK;
}

void term_leave(void)
{
    if (!raw_active)
        return;
    raw_active = 0;
    write_all(leave_sequence, sizeof leave_sequence - 1);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved_state);
}

/* SA_RESETHAND: after restoring the tty the signal is re-raised with its default action */
static void crash_handler(int sig)
{
    term_leave();
    raise(sig);
}

int term_init(void)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return TV_ERR_NOT_A_TTY;
    if (tcgetattr(STDIN_FILENO, &saved_state) != 0)
        return TV_ERR_TERMIOS;

    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = crash_handler;
    action.sa_flags = SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    for (size_t index = 0; index < sizeof crash_signals / sizeof crash_signals[0]; index++)
        if (sigaction(crash_signals[index], &action, NULL) != 0)
            return TV_ERR_SIGNAL_SETUP;
    atexit(term_leave);
    return term_enter();
}

/* Ctrl+Z arrives as a byte in raw mode: restore the shell's tty, then stop ourselves. */
void term_suspend(void)
{
    term_leave();
    raise(SIGSTOP);
    term_enter();
}

int term_size(int *cols, int *rows)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) != 0 || ws.ws_col == 0 || ws.ws_row == 0)
        return -1;
    *cols = ws.ws_col;
    *rows = ws.ws_row;
    return 0;
}
