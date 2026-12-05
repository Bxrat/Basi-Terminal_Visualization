#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "bridge.h"
#include "config.h"
#include "errors.h"

#ifndef TV_ROOT
#define TV_ROOT "."
#endif

/* fixed descriptor numbers inside the worker */
#define WORKER_SHM_FD 3
#define WORKER_CTL_FD 4

static size_t round_up(size_t value, size_t step)
{
    return (value + step - 1) / step * step;
}

static void resolve_paths(char *python, size_t python_len, char *root, size_t root_len)
{
    const char *env_root = getenv("BASI_ROOT");
    snprintf(root, root_len, "%s", env_root && *env_root ? env_root : TV_ROOT);

    const char *env_python = getenv("BASI_PYTHON");
    if (env_python && *env_python) {
        snprintf(python, python_len, "%s", env_python);
        return;
    }
    snprintf(python, python_len, "%s/.venv/bin/python", root);
    if (access(python, X_OK) != 0)
        snprintf(python, python_len, "python3");
}

/* worker stderr goes to $XDG_STATE_HOME/basi/worker.log (never to the tty) */
static void resolve_log_path(char *path, size_t len)
{
    const char *state = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    char dir[200];
    if (state && *state)
        snprintf(dir, sizeof dir, "%s/basi", state);
    else if (home && *home)
        snprintf(dir, sizeof dir, "%s/.local/state/basi", home);
    else
        snprintf(dir, sizeof dir, "/tmp/basi-%d", (int)getuid());

    /* create each missing level */
    for (char *slash = strchr(dir + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        mkdir(dir, 0700);
        *slash = '/';
    }
    mkdir(dir, 0700);
    snprintf(path, len, "%s/worker.log", dir);
}

/* Runs in the forked child only. The core is single-threaded, so plain libc
   calls (snprintf, setenv) are safe between fork and exec. */
static void exec_worker(const char *python, const char *root, const char *source,
                        const char *log_path, int shm_fd, int ctl_fd)
{
    sigset_t empty;
    sigemptyset(&empty);
    sigprocmask(SIG_SETMASK, &empty, NULL);     /* the core blocks signals for signalfd */
    signal(SIGPIPE, SIG_DFL);
    setsid();                                   /* no controlling tty, no job control signals */

    /* move to high numbers first so dup2 onto 3/4 cannot clobber them */
    int shm_high = fcntl(shm_fd, F_DUPFD_CLOEXEC, 10);
    int ctl_high = fcntl(ctl_fd, F_DUPFD_CLOEXEC, 10);
    if (shm_high < 0 || ctl_high < 0
        || dup2(shm_high, WORKER_SHM_FD) < 0 || dup2(ctl_high, WORKER_CTL_FD) < 0)
        _exit(126);

    int null_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    int log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    dup2(null_fd, STDIN_FILENO);
    dup2(null_fd, STDOUT_FILENO);
    dup2(log_fd >= 0 ? log_fd : null_fd, STDERR_FILENO);

    char python_path[PATH_MAX * 2];
    const char *old_path = getenv("PYTHONPATH");
    if (old_path && *old_path)
        snprintf(python_path, sizeof python_path, "%s:%s", root, old_path);
    else
        snprintf(python_path, sizeof python_path, "%s", root);
    setenv("PYTHONPATH", python_path, 1);
    setenv("BASI_SHM_FD", "3", 1);
    setenv("BASI_CTL_FD", "4", 1);

    execlp(python, python, "-m", TV_WORKER_MODULE, source, (char *)NULL);
    char reason[PATH_MAX + 128];
    int len = snprintf(reason, sizeof reason, "cannot execute python '%s': %s\n", python, strerror(errno));
    if (len > 0 && write(STDERR_FILENO, reason, (size_t)len) < 0)
        _exit(127);
    _exit(127);
}

int bridge_start(struct bridge *b, const char *source)
{
    memset(b, 0, sizeof *b);
    b->pid = -1;
    b->sock = b->shm_fd = -1;

    char root[PATH_MAX], python[PATH_MAX + 32];   /* python may be root + "/.venv/bin/python" */
    resolve_paths(python, sizeof python, root, sizeof root);
    resolve_log_path(b->log_path, sizeof b->log_path);
    snprintf(b->label, sizeof b->label, "%s", source);

    b->shm_fd = memfd_create("basi-frames", MFD_CLOEXEC);
    if (b->shm_fd < 0)
        return TV_ERR_BRIDGE_SETUP;

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0)
        return TV_ERR_BRIDGE_SETUP;

    pid_t pid = fork();
    if (pid < 0) {
        close(pair[0]);
        close(pair[1]);
        return TV_ERR_BRIDGE_SETUP;
    }
    if (pid == 0)
        exec_worker(python, root, source, b->log_path, b->shm_fd, pair[1]);

    close(pair[1]);
    b->pid = pid;
    b->sock = pair[0];
    fcntl(b->sock, F_SETFL, fcntl(b->sock, F_GETFL) | O_NONBLOCK);
    return TV_OK;
}

static int bridge_receive_after_failure(struct bridge *b);

static int send_msg(struct bridge *b, const struct bridge_msg *msg)
{
    ssize_t sent;
    do {
        sent = send(b->sock, msg, sizeof *msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);
    if (sent == (ssize_t)sizeof *msg)
        return TV_OK;
    if (sent < 0 && errno == EPIPE)
        return bridge_receive_after_failure(b);
    return TV_ERR_BRIDGE_PROTOCOL;
}

/* Grows both slots. Only called with no request in flight; the frame on
   screen is dropped because the slot layout moves. */
static int grow_slots(struct bridge *b, size_t need)
{
    size_t capacity = round_up(need, TV_BRIDGE_SLOT_STEP);
    size_t total = capacity * 2;
    if (b->shm) {
        munmap(b->shm, b->shm_size);
        b->shm = NULL;
    }
    if (ftruncate(b->shm_fd, (off_t)total) != 0)
        return TV_ERR_OUT_OF_MEMORY;
    void *map = mmap(NULL, total, PROT_READ, MAP_SHARED, b->shm_fd, 0);
    if (map == MAP_FAILED)
        return TV_ERR_OUT_OF_MEMORY;
    b->shm = map;
    b->shm_size = total;
    b->slot_capacity = capacity;
    b->has_frame = 0;
    return TV_OK;
}

int bridge_request(struct bridge *b, const struct bridge_frame_spec *spec)
{
    if (b->pending || spec->width <= 0 || spec->height <= 0)
        return TV_OK;
    size_t need = (size_t)spec->width * (size_t)spec->height * (size_t)spec->channels;
    if (need > b->slot_capacity) {
        int err = grow_slots(b, need);
        if (err)
            return err;
    }
    int slot = b->has_frame ? !b->shown_slot : 0;

    struct bridge_msg *msg = &b->request;
    memset(msg, 0, sizeof *msg);
    msg->type = BRIDGE_MSG_REQUEST;
    msg->seq = ++b->seq;
    msg->width = (uint32_t)spec->width;
    msg->height = (uint32_t)spec->height;
    msg->channels = (uint32_t)spec->channels;
    msg->aspect_x1000 = (uint32_t)(spec->aspect * 1000.0f);
    msg->flags = spec->flags;
    msg->offset = (uint64_t)slot * b->slot_capacity;
    msg->capacity = b->slot_capacity;
    msg->shm_size = b->shm_size;
    msg->clock_ns = spec->clock_ns;

    int err = send_msg(b, msg);
    if (!err)
        b->pending = 1;
    return err;
}

static void copy_text(char *dst, size_t dst_len, const char *src, size_t src_len)
{
    size_t n = src_len < dst_len - 1 ? src_len : dst_len - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* Never trust the worker: a frame must answer the request in flight exactly. */
static int accept_frame(struct bridge *b, const struct bridge_msg *msg)
{
    const struct bridge_msg *req = &b->request;
    if (!b->pending || msg->seq != req->seq || msg->offset != req->offset
        || msg->width != req->width || msg->height != req->height
        || msg->channels != req->channels)
        return TV_ERR_BRIDGE_PROTOCOL;
    b->pending = 0;
    b->has_frame = 1;
    b->shown_slot = msg->offset == 0 ? 0 : 1;
    b->frame_width = (int)msg->width;
    b->frame_height = (int)msg->height;
    b->frame_channels = (int)msg->channels;
    b->frame_flags = req->flags;
    b->process_ns = msg->process_ns;
    b->frame_clock_ns = req->clock_ns;
    b->frame_media_ns = msg->clock_ns;
    b->frames_received++;
    return TV_OK;
}

int bridge_receive(struct bridge *b, int *got_frame)
{
    char packet[sizeof(struct bridge_msg) + BRIDGE_TEXT_MAX];
    int peer_reset = 0;
    *got_frame = 0;
    for (;;) {
        ssize_t n = recv(b->sock, packet, sizeof packet, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            /* a worker that exits with our request unread resets the socket once;
               messages it sent before (e.g. ERROR) are still queued behind that */
            if (errno == ECONNRESET && !peer_reset) {
                peer_reset = 1;
                continue;
            }
            if (errno == EAGAIN && !peer_reset)
                return TV_OK;
            return TV_ERR_WORKER_EXITED;
        }
        if (n == 0)
            return TV_ERR_WORKER_EXITED;
        if ((size_t)n < sizeof(struct bridge_msg))
            return TV_ERR_BRIDGE_PROTOCOL;

        struct bridge_msg msg;
        memcpy(&msg, packet, sizeof msg);
        const char *text = packet + sizeof msg;
        size_t text_len = (size_t)n - sizeof msg;

        switch (msg.type) {
        case BRIDGE_MSG_HELLO:
            if (msg.seq != BRIDGE_PROTOCOL_VERSION)
                return TV_ERR_BRIDGE_PROTOCOL;
            if (text_len)
                copy_text(b->label, sizeof b->label, text, text_len);
            b->media_file = (msg.flags & BRIDGE_HELLO_MEDIA_FILE) != 0;
            break;
        case BRIDGE_MSG_FRAME: {
            int err = accept_frame(b, &msg);
            if (err)
                return err;
            *got_frame = 1;
            break;
        }
        case BRIDGE_MSG_ERROR:
            copy_text(b->error, sizeof b->error, text, text_len);
            return TV_ERR_WORKER_ERROR;
        default:
            return TV_ERR_BRIDGE_PROTOCOL;
        }
    }
}

/* The worker is gone; it may still have left an ERROR in the socket explaining why. */
static int bridge_receive_after_failure(struct bridge *b)
{
    int got_frame;
    int err = bridge_receive(b, &got_frame);
    return err == TV_ERR_WORKER_ERROR ? err : TV_ERR_WORKER_EXITED;
}

const uint8_t *bridge_frame(const struct bridge *b)
{
    if (!b->has_frame)
        return NULL;
    return b->shm + (size_t)b->shown_slot * b->slot_capacity;
}

int bridge_log_tail(const struct bridge *b, char *line, size_t len)
{
    FILE *log = fopen(b->log_path, "r");
    if (!log)
        return -1;
    char buffer[512];
    line[0] = '\0';
    while (fgets(buffer, sizeof buffer, log)) {
        buffer[strcspn(buffer, "\n")] = '\0';
        if (buffer[0])
            snprintf(line, len, "%s", buffer);
    }
    fclose(log);
    return line[0] ? 0 : -1;
}

/* Closing the socket makes the worker's recv() return EOF; kill only if it lingers. */
void bridge_stop(struct bridge *b)
{
    if (b->sock >= 0) {
        close(b->sock);
        b->sock = -1;
    }
    if (b->pid > 0) {
        struct timespec pause = { 0, 10 * 1000000L };
        int waited_ms = 0;
        while (waitpid(b->pid, NULL, WNOHANG) == 0) {
            if (waited_ms >= TV_BRIDGE_STOP_TIMEOUT_MS) {
                kill(b->pid, SIGKILL);
                waitpid(b->pid, NULL, 0);
                break;
            }
            nanosleep(&pause, NULL);
            waited_ms += 10;
        }
        b->pid = -1;
    }
    if (b->shm) {
        munmap(b->shm, b->shm_size);
        b->shm = NULL;
    }
    if (b->shm_fd >= 0) {
        close(b->shm_fd);
        b->shm_fd = -1;
    }
}
