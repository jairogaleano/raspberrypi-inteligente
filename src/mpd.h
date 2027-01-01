#ifndef MPD_H
#define MPD_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

#include "config.h"

#define MPD_CACHE_TTL_DEFAULT 2.0

typedef struct {
    char state[16];
    int volume;
    bool has_volume;
    char artist[MAX_STR_LEN];
    char title[MAX_STR_LEN];
    char name[MAX_STR_LEN];
    char file[MAX_PATH_LEN];
} MPDResponse;

typedef struct {
    char host[128];
    int port;
    char hcjb_url[MAX_STR_LEN];
    char favorite_artist[128];
    char library_path[128];
    double cache_ttl;

    /* internos */
    double cache_ts;
    char cached_title[MAX_STR_LEN];
    char cached_artist[MAX_STR_LEN];
    char cached_icon[16];
    int cached_volume;
    bool cached_playing;
    char last_icon[16];
    pthread_mutex_t lock;
} MPDController;

/* Inicializa el controlador MPD. */
void mpd_init(MPDController *m, const AppConfig *cfg);

/* Conecta al socket MPD y devuelve el fd (o -1). */
int mpd_connect_sock(const char *host, int port);

/* Envía comandos MPD y opcionalmente rellena la respuesta. */
bool mpd_send_cmds(MPDController *m, const char **cmds, int ncmds, MPDResponse *out);

/* Invalida la caché de estado MPD. */
void mpd_invalidate(MPDController *m);

/* Obtiene el estado actual (usa caché si es reciente). */
bool mpd_get_state(MPDController *m, bool force, char *title, size_t tsz,
                   char *artist, size_t asz, char *icon, size_t isz,
                   int *vol, bool *playing);

/* Devuelve el volumen cacheado. */
int mpd_get_cached_volume(MPDController *m);

/* Comprueba si MPD está reproduciendo. */
bool mpd_is_playing(MPDController *m, bool force);

/* Toggle play/pause. */
bool mpd_toggle(MPDController *m);

/* Envía un comando simple. */
void mpd_simple_cmd(MPDController *m, const char *cmd);

/* Obtiene el volumen actual. */
int mpd_get_current_volume(MPDController *m);

/* Ajusta el volumen por un delta. */
int mpd_volume_delta(MPDController *m, int delta);

/* Limpia la cola y añade una URL. */
void mpd_clear_add_url(MPDController *m, const char *url);

/* Busca y añade canciones de un artista. */
void mpd_findadd_artist(MPDController *m, const char *artist);

/* Busca canciones por título/artista/álbum (insensible a mayúsculas) y reproduce. */
void mpd_search_play(MPDController *m, const char *query);

/* Lista las primeras canciones de la cola actual de MPD. */
void mpd_queue_list(MPDController *m, char *out, size_t out_sz);

/* Añade toda la biblioteca aleatoriamente. */
void mpd_add_random_library(MPDController *m);

/* Reanuda MPD si él mismo lo pausó (evita que una pausa interna quede atrapada). */
void mpd_resume_if_paused(MPDController *m);

#endif /* MPD_H */
