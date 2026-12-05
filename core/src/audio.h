#ifndef TV_AUDIO_H
#define TV_AUDIO_H

#include <limits.h>
#include <stdint.h>
#include <sys/types.h>

/* Sound of media files: an audio-only ffplay child, started at the media
   position the core wants and killed on pause; restarting it is how the core
   keeps it in sync (resume, loop, seek). Optional: without ffplay the video
   plays silently. Never in an SSH session: the sound would come out of the
   remote machine's speakers. */
struct audio {
    pid_t pid;                  /* > 0 while a player runs */
    int local;                  /* not an SSH session */
    int muted;
    int unavailable;            /* the player could not be executed */
    char url[PATH_MAX + 8];

    /* where the running (or naturally ended) player was started */
    int has_base;
    uint64_t base_media_ns;
    uint64_t base_play_ns;
    unsigned starts;            /* for --stats */
};

void audio_init(struct audio *au, const char *path, int muted);

/* Keeps the player at media position media_ns (play clock play_ns), or stops
   it when want is 0. Restarts only on start/resume or a jump of more than
   TV_AUDIO_RESYNC_MS between the player's expected and the wanted position. */
void audio_sync(struct audio *au, int want, uint64_t media_ns, uint64_t play_ns);

void audio_stop(struct audio *au);

/* Status bar text; NULL when sound is not applicable (SSH session). */
const char *audio_label(const struct audio *au);

#endif
