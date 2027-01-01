/* Cliente MPD por socket TCP directo (sin subprocesos mpc). */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "config.h"
#include "mpd.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* Helpers internos                                                          */
/* ------------------------------------------------------------------------- */

static void mpd_quote(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (j + 1 < dst_sz) dst[j++] = '"';
    for (size_t i = 0; src[i] && j + 3 < dst_sz; i++) {
        if (src[i] == '"' || src[i] == '\\') dst[j++] = '\\';
        dst[j++] = src[i];
    }
    if (j + 1 < dst_sz) dst[j++] = '"';
    dst[j] = '\0';
}

int mpd_connect_sock(const char *host, int port) {
    struct addrinfo hints, *res = NULL, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);

    if (getaddrinfo(host, port_str, &hints, &res) != 0) return -1;

    int fd = -1;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

/* ------------------------------------------------------------------------- */
/* API pública                                                               */
/* ------------------------------------------------------------------------- */

void mpd_init(MPDController *m, const AppConfig *cfg) {
    memset(m, 0, sizeof(*m));
    snprintf(m->host, sizeof(m->host), "%s", cfg->mpd_host);
    m->port = cfg->mpd_port;
    snprintf(m->hcjb_url, sizeof(m->hcjb_url), "%s", cfg->mpd_hcjb_url);
    snprintf(m->favorite_artist, sizeof(m->favorite_artist), "%s",
             cfg->mpd_favorite_artist);
    snprintf(m->library_path, sizeof(m->library_path), "%s",
             cfg->mpd_library_path);
    m->cache_ttl = cfg->ui_ttl_mpd;
    snprintf(m->cached_icon, sizeof(m->cached_icon), "stop");
    m->cached_volume = -1;
    pthread_mutex_init(&m->lock, NULL);
}

bool mpd_send_cmds(MPDController *m, const char **cmds, int ncmds,
                   MPDResponse *out) {
    if (out) {
        memset(out, 0, sizeof(*out));
        out->volume = -1;
    }

    int fd = mpd_connect_sock(m->host, m->port);
    if (fd < 0) return false;

    FILE *fp = fdopen(fd, "r+");
    if (!fp) {
        close(fd);
        return false;
    }

    char line[1024];
    bool ok = false;
    if (fgets(line, sizeof(line), fp) && strncmp(line, "OK", 2) == 0) {
        if (ncmds > 1) {
            fprintf(fp, "command_list_begin\n");
            for (int i = 0; i < ncmds; i++) fprintf(fp, "%s\n", cmds[i]);
            fprintf(fp, "command_list_end\n");
        } else {
            fprintf(fp, "%s\n", cmds[0]);
        }
        fflush(fp);

        while (fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 &&
                   (line[l - 1] == '\n' || line[l - 1] == '\r'))
                line[--l] = '\0';
            if (strcmp(line, "OK") == 0) {
                ok = true;
                break;
            }
            if (strncmp(line, "ACK", 3) == 0) {
                utils_log_msg("MPD ACK: %s", line);
                break;
            }
            if (!out) continue;
            char *sep = strstr(line, ": ");
            if (!sep) continue;
            *sep = '\0';
            const char *k = line;
            const char *v = sep + 2;
            if (strcmp(k, "state") == 0)
                snprintf(out->state, sizeof(out->state), "%s", v);
            else if (strcmp(k, "volume") == 0) {
                out->volume = atoi(v);
                out->has_volume = true;
            } else if (strcmp(k, "Artist") == 0)
                snprintf(out->artist, sizeof(out->artist), "%s", v);
            else if (strcmp(k, "Title") == 0)
                snprintf(out->title, sizeof(out->title), "%s", v);
            else if (strcmp(k, "Name") == 0)
                snprintf(out->name, sizeof(out->name), "%s", v);
            else if (strcmp(k, "file") == 0)
                snprintf(out->file, sizeof(out->file), "%s", v);
        }
        fprintf(fp, "close\n");
        fflush(fp);
    }

    fclose(fp);
    return ok;
}

void mpd_invalidate(MPDController *m) {
    pthread_mutex_lock(&m->lock);
    m->cache_ts = 0.0;
    pthread_mutex_unlock(&m->lock);
}

bool mpd_get_state(MPDController *m, bool force, char *title, size_t tsz,
                   char *artist, size_t asz, char *icon, size_t isz,
                   int *vol, bool *playing) {
    double now = utils_now_sec();
    pthread_mutex_lock(&m->lock);
    if (!force && (now - m->cache_ts) < m->cache_ttl) {
        if (title) snprintf(title, tsz, "%s", m->cached_title);
        if (artist) snprintf(artist, asz, "%s", m->cached_artist);
        if (icon) snprintf(icon, isz, "%s", m->cached_icon);
        if (vol) *vol = m->cached_volume;
        if (playing) *playing = m->cached_playing;
        bool ret = m->cached_playing;
        pthread_mutex_unlock(&m->lock);
        return ret;
    }
    pthread_mutex_unlock(&m->lock);

    const char *cmds[2] = {"status", "currentsong"};
    MPDResponse resp;
    bool ok = mpd_send_cmds(m, cmds, 2, &resp);

    char out_title[MAX_STR_LEN] = "";
    char out_artist[MAX_STR_LEN] = "";
    char out_icon[16] = "stop";
    bool is_playing = false;

    if (ok &&
        (strcmp(resp.state, "play") == 0 || strcmp(resp.state, "pause") == 0)) {
        if (strcmp(resp.state, "play") == 0) {
            snprintf(out_icon, sizeof(out_icon), "play");
            is_playing = true;
        } else {
            snprintf(out_icon, sizeof(out_icon), "pausa");
        }
        snprintf(out_artist, sizeof(out_artist), "%s",
                 resp.artist[0] ? resp.artist : resp.name);
        if (resp.title[0]) {
            snprintf(out_title, sizeof(out_title), "%s", resp.title);
        } else if (resp.file[0]) {
            if (strncmp(resp.file, "http://", 7) == 0 ||
                strncmp(resp.file, "https://", 8) == 0) {
                snprintf(out_title, sizeof(out_title), "%.255s",
                         resp.name[0] ? resp.name : resp.file);
            } else {
                const char *base = strrchr(resp.file, '/');
                base = base ? base + 1 : resp.file;
                snprintf(out_title, sizeof(out_title), "%.255s", base);
                char *dot = strrchr(out_title, '.');
                if (dot) *dot = '\0';
            }
        }
    }

    int out_vol = (ok && resp.has_volume) ? resp.volume : -1;

    pthread_mutex_lock(&m->lock);
    m->cache_ts = now;
    snprintf(m->cached_title, sizeof(m->cached_title), "%s", out_title);
    snprintf(m->cached_artist, sizeof(m->cached_artist), "%s", out_artist);
    snprintf(m->cached_icon, sizeof(m->cached_icon), "%s", out_icon);
    if (ok && resp.has_volume) m->cached_volume = out_vol;
    m->cached_playing = is_playing;
    pthread_mutex_unlock(&m->lock);

    if (title) snprintf(title, tsz, "%s", out_title);
    if (artist) snprintf(artist, asz, "%s", out_artist);
    if (icon) snprintf(icon, isz, "%s", out_icon);
    if (vol) *vol = out_vol;
    if (playing) *playing = is_playing;
    return is_playing;
}

int mpd_get_cached_volume(MPDController *m) {
    pthread_mutex_lock(&m->lock);
    int v = m->cached_volume;
    pthread_mutex_unlock(&m->lock);
    return v;
}

bool mpd_is_playing(MPDController *m, bool force) {
    bool playing = false;
    mpd_get_state(m, force, NULL, 0, NULL, 0, NULL, 0, NULL, &playing);
    return playing;
}

bool mpd_toggle(MPDController *m) {
    const char *st_cmd[1] = {"status"};
    MPDResponse resp;
    if (!mpd_send_cmds(m, st_cmd, 1, &resp)) return false;

    bool playing = false;
    if (strcmp(resp.state, "play") == 0) {
        const char *c[1] = {"pause 1"};
        mpd_send_cmds(m, c, 1, NULL);
        playing = false;
    } else if (strcmp(resp.state, "pause") == 0) {
        const char *c[1] = {"pause 0"};
        mpd_send_cmds(m, c, 1, NULL);
        playing = true;
    } else {
        const char *c[1] = {"play"};
        mpd_send_cmds(m, c, 1, NULL);
        if (mpd_send_cmds(m, st_cmd, 1, &resp)) {
            playing = (strcmp(resp.state, "play") == 0);
        }
    }
    mpd_invalidate(m);
    return playing;
}

void mpd_simple_cmd(MPDController *m, const char *cmd) {
    const char *c[1] = {cmd};
    mpd_send_cmds(m, c, 1, NULL);
    mpd_invalidate(m);
}

int mpd_get_current_volume(MPDController *m) {
    const char *st_cmd[1] = {"status"};
    MPDResponse resp;
    if (!mpd_send_cmds(m, st_cmd, 1, &resp) || !resp.has_volume ||
        resp.volume < 0) {
        return -1;
    }
    pthread_mutex_lock(&m->lock);
    m->cached_volume = resp.volume;
    pthread_mutex_unlock(&m->lock);
    return resp.volume;
}

int mpd_volume_delta(MPDController *m, int delta) {
    int cur = mpd_get_current_volume(m);
    if (cur < 0) return -1;
    int nv = cur + delta;
    if (nv < 0) nv = 0;
    if (nv > 100) nv = 100;
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "setvol %d", nv);
    const char *c[1] = {cmd};
    mpd_send_cmds(m, c, 1, NULL);
    pthread_mutex_lock(&m->lock);
    m->cached_volume = nv;
    pthread_mutex_unlock(&m->lock);
    return nv;
}

void mpd_clear_add_url(MPDController *m, const char *url) {
    char q[MAX_STR_LEN + 32], add_cmd[MAX_STR_LEN + 48];
    mpd_quote(url, q, sizeof(q));
    snprintf(add_cmd, sizeof(add_cmd), "add %s", q);
    const char *cmds[3] = {"clear", add_cmd, "play"};
    mpd_send_cmds(m, cmds, 3, NULL);
    mpd_invalidate(m);
}

void mpd_findadd_artist(MPDController *m, const char *artist) {
    char q[160], cmd[192];
    mpd_quote(artist, q, sizeof(q));
    snprintf(cmd, sizeof(cmd), "findadd artist %s", q);
    const char *cmds[4] = {"clear", cmd, "random 1", "play"};
    mpd_send_cmds(m, cmds, 4, NULL);
    mpd_invalidate(m);
}

void mpd_search_play(MPDController *m, const char *query) {
    char q[160], cmd[192];
    mpd_quote(query, q, sizeof(q));
    snprintf(cmd, sizeof(cmd), "searchadd any %s", q);
    const char *cmds[3] = {"clear", cmd, "play"};
    mpd_send_cmds(m, cmds, 3, NULL);
    mpd_invalidate(m);
}

void mpd_queue_list(MPDController *m, char *out, size_t out_sz) {
    if (!out_sz) return;
    out[0] = '\0';
    int fd = mpd_connect_sock(m->host, m->port);
    if (fd < 0) {
        snprintf(out, out_sz, "sin conexión con MPD");
        return;
    }
    FILE *fp = fdopen(fd, "r+");
    if (!fp) {
        close(fd);
        snprintf(out, out_sz, "error abriendo socket MPD");
        return;
    }
    char line[1024];
    if (fgets(line, sizeof(line), fp) && strncmp(line, "OK", 2) == 0) {
        fprintf(fp, "playlistinfo 0:7\n");
        fflush(fp);
        char cur_title[128] = "";
        char cur_file[128] = "";
        int count = 0;
        size_t pos = 0;
        while (fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r'))
                line[--l] = '\0';
            if (strcmp(line, "OK") == 0 || strncmp(line, "ACK", 3) == 0) {
                if (cur_title[0] || cur_file[0]) {
                    const char *label = cur_title[0] ? cur_title : cur_file;
                    pos += (size_t)snprintf(out + pos,
                                            (pos < out_sz) ? (out_sz - pos) : 0,
                                            "%s%d. %s", count ? " | " : "",
                                            count + 1, label);
                    count++;
                }
                break;
            }
            if (strncmp(line, "file: ", 6) == 0) {
                if (cur_title[0] || cur_file[0]) {
                    const char *label = cur_title[0] ? cur_title : cur_file;
                    pos += (size_t)snprintf(out + pos,
                                            (pos < out_sz) ? (out_sz - pos) : 0,
                                            "%s%d. %s", count ? " | " : "",
                                            count + 1, label);
                    count++;
                    cur_title[0] = '\0';
                }
                snprintf(cur_file, sizeof(cur_file), "%.127s", line + 6);
            } else if (strncmp(line, "Title: ", 7) == 0) {
                snprintf(cur_title, sizeof(cur_title), "%.127s", line + 7);
            }
        }
        fprintf(fp, "close\n");
        fflush(fp);
    }
    fclose(fp);
    if (!out[0]) snprintf(out, out_sz, "cola vacía");
}

void mpd_add_random_library(MPDController *m) {
    char q[160], cmd[192];
    mpd_quote(m->library_path, q, sizeof(q));
    snprintf(cmd, sizeof(cmd), "add %s", q);
    const char *cmds[4] = {"clear", cmd, "random 1", "play"};
    mpd_send_cmds(m, cmds, 4, NULL);
    mpd_invalidate(m);
}

/* Reanuda MPD si él mismo lo pausó (evita que una pausa interna quede atrapada). */
void mpd_resume_if_paused(MPDController *m) {
    const char *st_cmd[1] = {"status"};
    MPDResponse resp;
    if (!mpd_send_cmds(m, st_cmd, 1, &resp)) return;
    if (strcmp(resp.state, "pause") == 0) {
        const char *c[1] = {"pause 0"};
        mpd_send_cmds(m, c, 1, NULL);
        mpd_invalidate(m);
    }
}
