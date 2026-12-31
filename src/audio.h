#ifndef AUDIO_H
#define AUDIO_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#include "config.h"
#include "mpd.h"

#define SOUND_QUEUE_CAP 16
#define SOUND_MAX_CLIPS 4

typedef struct {
    char clips[SOUND_MAX_CLIPS][64];
    int count;
    bool pause_mpd;
} SoundItem;

typedef struct {
    char sounds_dir[MAX_PATH_LEN];
    char mpg123_bin[128];
    MPDController *mpd;

    SoundItem queue[SOUND_QUEUE_CAP];
    int q_head;
    int q_tail;
    int q_len;

    atomic_bool stop;
    bool has_mpg123;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    pthread_t thread;
} SoundPlayer;

/* Inicializa el reproductor de sonidos (hilo de trabajo no bloqueante). */
void audio_init(SoundPlayer *sp, const AppConfig *cfg, MPDController *mpd);

/* Detiene el hilo y libera recursos. */
void audio_shutdown(SoundPlayer *sp);

/* Encolar uno o dos clips para reproducir. */
void audio_enqueue(SoundPlayer *sp, const char *c1, const char *c2,
                   bool pause_mpd, bool flush_pending);

#endif /* AUDIO_H */
