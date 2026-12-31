/* Reproductor de sonidos TTS (cola secuencial con mpg123, no bloqueante). */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "audio.h"
#include "config.h"
#include "mpd.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* Helpers internos                                                          */
/* ------------------------------------------------------------------------- */

static bool audio_file_exists(SoundPlayer *sp, const char *name, char *path_out,
                              size_t sz) {
    snprintf(path_out, sz, "%s/%s.mp3", sp->sounds_dir, name);
    return access(path_out, R_OK) == 0;
}

static void audio_play_clip(SoundPlayer *sp, const char *name) {
    if (!sp->has_mpg123) return;
    char path[MAX_PATH_LEN + 80];
    if (!audio_file_exists(sp, name, path, sizeof(path))) return;

    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        char *argv[] = {sp->mpg123_bin, "-q", path, NULL};
        execvp(sp->mpg123_bin, argv);
        _exit(127);
    }
    int st = 0;
    waitpid(pid, &st, 0);
}

/* ------------------------------------------------------------------------- */
/* Hilo de trabajo                                                           */
/* ------------------------------------------------------------------------- */

static void *audio_worker(void *arg) {
    SoundPlayer *sp = (SoundPlayer *)arg;
    bool paused_by_me = false;

    while (1) {
        pthread_mutex_lock(&sp->lock);
        while (sp->q_len == 0 && !atomic_load(&sp->stop)) {
            pthread_cond_wait(&sp->cond, &sp->lock);
        }
        if (atomic_load(&sp->stop)) {
            pthread_mutex_unlock(&sp->lock);
            break;
        }
        SoundItem item = sp->queue[sp->q_head];
        sp->q_head = (sp->q_head + 1) % SOUND_QUEUE_CAP;
        sp->q_len--;
        pthread_mutex_unlock(&sp->lock);

        if (item.pause_mpd && !paused_by_me) {
            if (mpd_is_playing(sp->mpd, true)) {
                mpd_simple_cmd(sp->mpd, "pause 1");
                paused_by_me = true;
                utils_sleep_sec(0.25);
            }
        }

        for (int i = 0; i < item.count && !atomic_load(&sp->stop); i++) {
            audio_play_clip(sp, item.clips[i]);
        }

        pthread_mutex_lock(&sp->lock);
        bool empty_now = (sp->q_len == 0);
        pthread_mutex_unlock(&sp->lock);
        if (paused_by_me && empty_now && !atomic_load(&sp->stop)) {
            mpd_resume_if_paused(sp->mpd);
            paused_by_me = false;
        }
    }

    if (paused_by_me) mpd_resume_if_paused(sp->mpd);
    return NULL;
}

/* ------------------------------------------------------------------------- */
/* API pública                                                               */
/* ------------------------------------------------------------------------- */

void audio_init(SoundPlayer *sp, const AppConfig *cfg, MPDController *mpd) {
    memset(sp, 0, sizeof(*sp));
    snprintf(sp->sounds_dir, sizeof(sp->sounds_dir), "%s",
             cfg->audio_sounds_dir);
    snprintf(sp->mpg123_bin, sizeof(sp->mpg123_bin), "%s",
             cfg->audio_mpg123);
    sp->mpd = mpd;
    sp->has_mpg123 = utils_binary_exists(sp->mpg123_bin);
    if (!sp->has_mpg123) {
        utils_log_msg("WARN: binario '%s' no encontrado; locuciones TTS "
                      "deshabilitadas",
                      sp->mpg123_bin);
    }
    if (access(sp->sounds_dir, R_OK | X_OK) != 0) {
        utils_log_msg("WARN: directorio de sonidos no accesible '%s'",
                      sp->sounds_dir);
    }
    pthread_mutex_init(&sp->lock, NULL);
    pthread_cond_init(&sp->cond, NULL);
    atomic_init(&sp->stop, false);
    pthread_create(&sp->thread, NULL, audio_worker, sp);
}

void audio_shutdown(SoundPlayer *sp) {
    pthread_mutex_lock(&sp->lock);
    atomic_store(&sp->stop, true);
    pthread_cond_broadcast(&sp->cond);
    pthread_mutex_unlock(&sp->lock);
    pthread_join(sp->thread, NULL);
}

void audio_enqueue(SoundPlayer *sp, const char *c1, const char *c2,
                   bool pause_mpd, bool flush_pending) {
    if (!sp->has_mpg123) return;
    SoundItem item;
    memset(&item, 0, sizeof(item));
    item.pause_mpd = pause_mpd;
    char tmp[MAX_PATH_LEN + 80];
    if (c1 && audio_file_exists(sp, c1, tmp, sizeof(tmp))) {
        snprintf(item.clips[item.count++], 64, "%s", c1);
    }
    if (c2 && audio_file_exists(sp, c2, tmp, sizeof(tmp))) {
        snprintf(item.clips[item.count++], 64, "%s", c2);
    }
    if (item.count == 0) return;

    pthread_mutex_lock(&sp->lock);
    if (flush_pending) {
        sp->q_head = 0;
        sp->q_tail = 0;
        sp->q_len = 0;
    }
    if (sp->q_len < SOUND_QUEUE_CAP) {
        sp->queue[sp->q_tail] = item;
        sp->q_tail = (sp->q_tail + 1) % SOUND_QUEUE_CAP;
        sp->q_len++;
        pthread_cond_signal(&sp->cond);
    }
    pthread_mutex_unlock(&sp->lock);
}
