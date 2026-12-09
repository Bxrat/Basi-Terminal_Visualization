#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "audio.h"
#include "config.h"

#define AUDIO_EXEC_FAILED 127

static int is_ssh_session(void)
{
    const char *names[] = { "SSH_CONNECTION", "SSH_CLIENT", "SSH_TTY" };
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++) {
        const char *value = getenv(names[index]);
        if (value && *value)
            return 1;
    }
    return 0;
}

void audio_init(struct audio *au, const char *path, int muted)
{
    memset(au, 0, sizeof *au);
    au->pid = -1;
    au->local = !is_ssh_session();
    au->muted = muted;
    /* "file:" keeps names starting with '-' or containing ':' from being read as options/protocols */
    snprintf(au->url, sizeof au->url, "file:%s", path);
}

/* Runs in the forked child only (single-threaded parent: libc is safe here). */
static void exec_player(const char *url, uint64_t media_ns, pid_t parent)
{
    sigset_t empty;
    sigemptyset(&empty);
    sigprocmask(SIG_SETMASK, &empty, NULL);     /* the core blocks signals for signalfd */
    signal(SIGPIPE, SIG_DFL);
    setsid();                                   /* no tty, no job control signals */
    /* dies with basi, even on SIGKILL; the parent may already be gone */
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent)
        _exit(AUDIO_EXEC_FAILED);

    int null_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    dup2(null_fd, STDIN_FILENO);
    dup2(null_fd, STDOUT_FILENO);
    dup2(null_fd, STDERR_FILENO);

    /* -ss alone lands on the video keyframe before the position (the demuxer
       seeks the default stream): measured 3-4.4 s early on the test videos,
       so the sound fell behind after every pause. -ss keeps the seek fast,
       atrim drops the audio between that keyframe and the position: playback
       starts exactly there (measured 0 ms off, docs/actions_taken.txt #032). */
    char start[32], trim[48];
    snprintf(start, sizeof start, "%.3f", (double)media_ns / 1e9);
    snprintf(trim, sizeof trim, "atrim=start=%s", start);
    execlp(TV_AUDIO_PLAYER, TV_AUDIO_PLAYER, "-nodisp", "-vn", "-sn", "-autoexit",
           "-loglevel", "quiet", "-ss", start, "-af", trim, url, (char *)NULL);
    _exit(AUDIO_EXEC_FAILED);
}

/* Reaps a player that ended on its own (end of file, no audio stream, exec failure). */
static void audio_reap(struct audio *au)
{
    int status;
    if (au->pid <= 0 || waitpid(au->pid, &status, WNOHANG) != au->pid)
        return;
    au->pid = -1;
    if (WIFEXITED(status) && WEXITSTATUS(status) == AUDIO_EXEC_FAILED)
        au->unavailable = 1;
}

static void audio_start(struct audio *au, uint64_t media_ns, uint64_t play_ns)
{
    audio_stop(au);
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0)
        return;                 /* no sound this time; retried on the next jump/resume */
    if (pid == 0)
        exec_player(au->url, media_ns, parent);
    au->pid = pid;
    au->has_base = 1;
    au->base_media_ns = media_ns;
    au->base_play_ns = play_ns;
    au->starts++;
}

void audio_stop(struct audio *au)
{
    if (au->pid > 0) {
        kill(au->pid, SIGKILL);     /* stateless player: nothing to flush */
        while (waitpid(au->pid, NULL, 0) < 0 && errno == EINTR)
            ;
        au->pid = -1;
    }
    au->has_base = 0;
}

void audio_sync(struct audio *au, int want, uint64_t media_ns, uint64_t play_ns)
{
    audio_reap(au);
    if (!want || !au->local || au->muted || au->unavailable) {
        audio_stop(au);
        return;
    }
    if (au->has_base) {
        /* running, or ended at the end of the file: leave it unless the video jumped */
        int64_t expected = (int64_t)(au->base_media_ns + (play_ns - au->base_play_ns));
        int64_t drift = expected - (int64_t)media_ns;
        if (llabs(drift) < (int64_t)TV_AUDIO_RESYNC_MS * 1000000)
            return;
    }
    audio_start(au, media_ns, play_ns);
}

const char *audio_label(const struct audio *au)
{
    if (!au->local)
        return NULL;
    if (au->unavailable)
        return "no " TV_AUDIO_PLAYER;
    return au->muted ? "mute" : "snd";
}
