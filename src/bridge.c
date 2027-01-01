/* Bridge JSON sobre socket UNIX para comunicación Python <-> cuerpo C.
 * Expone comandos de MPD, GPIO, OLED, sistema y audio al asistente Python. */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "app.h"
#include "bridge.h"
#include "utils.h"

struct BridgeController {
    int listen_fd;
    bool running;
    pthread_t thread;
    MultimediaApp *app;
};

/* ------------------------------------------------------------------------- */
/* Helpers JSON mínimos                                                      */
/* ------------------------------------------------------------------------- */

/* Extrae el valor de un campo string "clave": "valor" del JSON. Devuelve
 * puntero estático interno (no liberar) o NULL si no existe. */
static const char *json_get_str(const char *json, const char *key,
                                char *out, size_t out_sz) {
    char search[128];
    snprintf(search, sizeof(search), "\"%s\"", key);
    const char *p = strstr(json, search);
    if (!p) return NULL;
    p += strlen(search);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if (*p != '"') return NULL;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < out_sz) {
        if (*p == '\\' && p[1]) { p++; out[i++] = *p; }
        else out[i++] = *p;
        p++;
    }
    out[i] = '\0';
    return out;
}

/* Envía una respuesta JSON al cliente. */
static void bridge_send(int fd, const char *resultado,
                        const char *error) {
    char resp[BRIDGE_BUFFER_SIZE];
    int n;
    if (error) {
        n = snprintf(resp, sizeof(resp),
                     "{\"ok\":false,\"error\":\"%s\"}\n", error);
    } else {
        n = snprintf(resp, sizeof(resp),
                     "{\"ok\":true,\"resultado\":\"%s\"}\n",
                     resultado ? resultado : "");
    }
    if (n > 0 && n < (int)sizeof(resp)) {
        ssize_t written = 0;
        while (written < n) {
            ssize_t w = write(fd, resp + written, (size_t)(n - written));
            if (w < 0) {
                if (errno == EINTR) continue;
                break;
            }
            written += w;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Ejecución de comandos                                                     */
/* ------------------------------------------------------------------------- */

static void bridge_exec_cmd(struct BridgeController *b, const char *cmd,
                            const char *arg1, const char *arg2,
                            char *resultado, size_t res_sz) {
    MultimediaApp *app = b->app;
    resultado[0] = '\0';

    if (strcmp(cmd, "mpc_play") == 0) {
        bool playing = mpd_toggle(&app->mpd);
        snprintf(resultado, res_sz, playing ? "play" : "pausa");
    } else if (strcmp(cmd, "mpc_pause") == 0) {
        mpd_simple_cmd(&app->mpd, "pause 1");
        snprintf(resultado, res_sz, "pausa");
    } else if (strcmp(cmd, "mpc_stop") == 0) {
        mpd_simple_cmd(&app->mpd, "stop");
        snprintf(resultado, res_sz, "stop");
    } else if (strcmp(cmd, "mpc_next") == 0) {
        mpd_simple_cmd(&app->mpd, "next");
        snprintf(resultado, res_sz, "siguiente");
    } else if (strcmp(cmd, "mpc_prev") == 0) {
        mpd_simple_cmd(&app->mpd, "previous");
        snprintf(resultado, res_sz, "anterior");
    } else if (strcmp(cmd, "mpc_status") == 0) {
        char title[MAX_STR_LEN], artist[MAX_STR_LEN], icon[16];
        int vol = -1;
        bool playing = false;
        mpd_get_state(&app->mpd, true, title, sizeof(title), artist,
                      sizeof(artist), icon, sizeof(icon), &vol, &playing);
        snprintf(resultado, res_sz,
                 "estado=%s|titulo=%s|artista=%s|volumen=%d|icono=%s",
                 playing ? "play" : "pausa", title, artist, vol, icon);
    } else if (strcmp(cmd, "mpc_setvol") == 0) {
        if (arg1) {
            int vol = atoi(arg1);
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            int nv = mpd_volume_delta(&app->mpd, vol - mpd_get_cached_volume(&app->mpd));
            snprintf(resultado, res_sz, "volumen=%d", nv);
        } else {
            snprintf(resultado, res_sz, "volumen=%d", mpd_get_cached_volume(&app->mpd));
        }
    } else if (strcmp(cmd, "mpc_clear_add_url") == 0) {
        if (arg1) {
            mpd_clear_add_url(&app->mpd, arg1);
            snprintf(resultado, res_sz, "url cargada");
        } else {
            snprintf(resultado, res_sz, "falta url");
        }
    } else if (strcmp(cmd, "mpc_findadd_artist") == 0) {
        if (arg1) {
            mpd_findadd_artist(&app->mpd, arg1);
            snprintf(resultado, res_sz, "artista añadido");
        } else {
            snprintf(resultado, res_sz, "falta artista");
        }
    } else if (strcmp(cmd, "mpc_add_random_library") == 0) {
        mpd_add_random_library(&app->mpd);
        snprintf(resultado, res_sz, "biblioteca aleatoria");
    } else if (strcmp(cmd, "mpc_resume_if_paused") == 0) {
        mpd_resume_if_paused(&app->mpd);
        snprintf(resultado, res_sz, "ok");
    } else if (strcmp(cmd, "temp_cpu") == 0) {
        double temp = sys_cpu_temp();
        snprintf(resultado, res_sz, "%.1f C", temp);
    } else if (strcmp(cmd, "gpio_read") == 0) {
        if (arg1) {
            int pin = atoi(arg1);
            char path[64];
            snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", pin);
            FILE *f = fopen(path, "r");
            if (!f) {
                snprintf(resultado, res_sz, "pin %d no exportado en sysfs", pin);
            } else {
                int v = -1;
                if (fscanf(f, "%d", &v) == 1) {
                    snprintf(resultado, res_sz, "%d", v);
                } else {
                    snprintf(resultado, res_sz, "no se pudo leer pin %d", pin);
                }
                fclose(f);
            }
        } else {
            snprintf(resultado, res_sz, "falta pin");
        }
    } else if (strcmp(cmd, "oled_show") == 0) {
        if (arg1) {
            double dur = arg2 ? atof(arg2) : 3.0;
            oled_show_override(&app->oled, "info", arg1, dur, false);
            snprintf(resultado, res_sz, "mostrado");
        } else {
            snprintf(resultado, res_sz, "falta texto");
        }
    } else if (strcmp(cmd, "oled_clear") == 0) {
        app->oled.override_until = 0.0;
        snprintf(resultado, res_sz, "override limpiado");
    } else if (strcmp(cmd, "systemctl") == 0) {
        if (arg1 && arg2) {
            char cmdline[256];
            snprintf(cmdline, sizeof(cmdline), "systemctl %s %s 2>&1", arg2, arg1);
            FILE *f = popen(cmdline, "r");
            if (!f) {
                snprintf(resultado, res_sz, "no se pudo ejecutar systemctl");
            } else {
                char out[512] = "";
                char tmp[128];
                while (fgets(tmp, sizeof(tmp), f)) {
                    strncat(out, tmp, sizeof(out) - strlen(out) - 1);
                }
                pclose(f);
                snprintf(resultado, res_sz, "%s", out[0] ? out : "ok");
            }
        } else {
            snprintf(resultado, res_sz, "falta servicio o acción");
        }
    } else if (strcmp(cmd, "shell") == 0) {
        if (arg1) {
            FILE *f = popen(arg1, "r");
            if (!f) {
                snprintf(resultado, res_sz, "no se pudo ejecutar comando");
            } else {
                char out[1024] = "";
                char tmp[256];
                while (fgets(tmp, sizeof(tmp), f)) {
                    strncat(out, tmp, sizeof(out) - strlen(out) - 1);
                }
                pclose(f);
                snprintf(resultado, res_sz, "%s", out[0] ? out : "ok");
            }
        } else {
            snprintf(resultado, res_sz, "falta comando");
        }
    } else if (strcmp(cmd, "quit") == 0) {
        snprintf(resultado, res_sz, "adios");
    } else {
        snprintf(resultado, res_sz, "comando desconocido: %s", cmd);
    }
}

/* Atiende una conexión de cliente. */
static void bridge_handle_client(int fd, struct BridgeController *b) {
    char buf[BRIDGE_BUFFER_SIZE];
    while (b->running) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n <= 0) break;
        buf[n] = '\0';

        /* Procesar línea por línea */
        char *line = buf;
        char *nl;
        while ((nl = strchr(line, '\n')) != NULL) {
            *nl = '\0';
            if (strlen(line) == 0) { line = nl + 1; continue; }

            /* Extraer cmd y argumentos */
            char cmd[128] = "";
            char arg1[256] = "";
            char arg2[256] = "";
            json_get_str(line, "cmd", cmd, sizeof(cmd));
            json_get_str(line, "arg1", arg1, sizeof(arg1));
            json_get_str(line, "arg2", arg2, sizeof(arg2));

            char resultado[BRIDGE_BUFFER_SIZE] = "";
            bridge_exec_cmd(b, cmd, arg1, arg2, resultado, sizeof(resultado));

            bool quit = (strcmp(cmd, "quit") == 0);
            bridge_send(fd, resultado, NULL);
            if (quit) { close(fd); return; }

            line = nl + 1;
        }
    }
    close(fd);
}

void *bridge_thread(void *arg) {
    struct BridgeController *b = (struct BridgeController *)arg;

    /* Eliminar socket anterior si existe */
    unlink(BRIDGE_SOCKET_PATH);

    b->listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (b->listen_fd < 0) {
        utils_log_msg("bridge: no se pudo crear socket");
        return NULL;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", BRIDGE_SOCKET_PATH);

    if (bind(b->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        utils_log_msg("bridge: bind falló en %s", BRIDGE_SOCKET_PATH);
        close(b->listen_fd);
        b->listen_fd = -1;
        return NULL;
    }

    if (listen(b->listen_fd, 5) < 0) {
        utils_log_msg("bridge: listen falló");
        close(b->listen_fd);
        b->listen_fd = -1;
        return NULL;
    }

    utils_log_msg("bridge: escuchando en %s", BRIDGE_SOCKET_PATH);

    while (b->running) {
        struct sockaddr_un client_addr;
        socklen_t client_len = sizeof(client_addr);
        int client_fd = accept(b->listen_fd,
                               (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
            if (errno == EINTR) continue;
            if (!b->running) break;
            utils_log_msg("bridge: accept error");
            continue;
        }
        bridge_handle_client(client_fd, b);
    }

    close(b->listen_fd);
    unlink(BRIDGE_SOCKET_PATH);
    b->listen_fd = -1;
    return NULL;
}

struct BridgeController *bridge_create(MultimediaApp *app) {
    struct BridgeController *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->app = app;
    b->running = true;
    if (pthread_create(&b->thread, NULL, bridge_thread, b) != 0) {
        free(b);
        return NULL;
    }
    return b;
}

void bridge_destroy(struct BridgeController *b) {
    if (!b) return;
    b->running = false;
    if (b->listen_fd >= 0) {
        /* Conectar para despertar el accept */
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd >= 0) {
            struct sockaddr_un addr;
            memset(&addr, 0, sizeof(addr));
            addr.sun_family = AF_UNIX;
            snprintf(addr.sun_path, sizeof(addr.sun_path), "%s",
                     BRIDGE_SOCKET_PATH);
            connect(fd, (struct sockaddr *)&addr, sizeof(addr));
            close(fd);
        }
    }
    pthread_join(b->thread, NULL);
    if (b->listen_fd >= 0) close(b->listen_fd);
    unlink(BRIDGE_SOCKET_PATH);
    free(b);
}
