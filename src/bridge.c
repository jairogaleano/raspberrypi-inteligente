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
#include <sys/wait.h>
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

/* Escapa caracteres especiales JSON (", \, control chars) en out. */
static void json_escape(const char *src, char *out, size_t out_sz) {
    if (!out_sz) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < out_sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 2 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = (char)c;
        } else if (c == '\n') {
            if (j + 2 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = 'n';
        } else if (c == '\r') {
            if (j + 2 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = 'r';
        } else if (c == '\t') {
            if (j + 2 >= out_sz) break;
            out[j++] = '\\';
            out[j++] = 't';
        } else if (c >= 0x20) {
            out[j++] = (char)c;
        }
    }
    out[j] = '\0';
}

/* Envía una respuesta JSON al cliente. */
static void bridge_send(int fd, const char *resultado,
                        const char *error) {
    char esc[BRIDGE_BUFFER_SIZE];
    char resp[BRIDGE_BUFFER_SIZE + 64];
    int n;
    if (error) {
        json_escape(error, esc, sizeof(esc));
        n = snprintf(resp, sizeof(resp),
                     "{\"ok\":false,\"error\":\"%s\"}\n", esc);
    } else {
        json_escape(resultado ? resultado : "", esc, sizeof(esc));
        n = snprintf(resp, sizeof(resp),
                     "{\"ok\":true,\"resultado\":\"%s\"}\n", esc);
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

static bool is_valid_service_name(const char *s) {
    if (!s || !*s) return false;
    for (size_t i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '_' && c != '.' && c != '-' && c != '@') {
            return false;
        }
    }
    return true;
}

static bool run_exec_capture(char *const argv[], char *out, size_t out_sz) {
    int pfd[2];
    if (pipe(pfd) < 0) return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return false;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t total = 0;
    while (total + 1 < out_sz) {
        ssize_t r = read(pfd[0], out + total, out_sz - 1 - total);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        total += (size_t)r;
    }
    out[total] = '\0';
    close(pfd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return true;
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
    } else if (strcmp(cmd, "mpc_search_play") == 0) {
        if (arg1 && arg1[0]) {
            mpd_search_play(&app->mpd, arg1);
            snprintf(resultado, res_sz, "buscando y reproduciendo: %s", arg1);
        } else {
            snprintf(resultado, res_sz, "falta consulta de búsqueda");
        }
    } else if (strcmp(cmd, "mpc_queue") == 0) {
        mpd_queue_list(&app->mpd, resultado, res_sz);
    } else if (strcmp(cmd, "gpio_event_seq") == 0) {
        pthread_mutex_lock(&app->oled_lock);
        unsigned long seq = app->gpio_event_seq;
        pthread_mutex_unlock(&app->oled_lock);
        snprintf(resultado, res_sz, "%lu", seq);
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
        if (arg1 && arg1[0]) {
            double dur = (arg2 && arg2[0]) ? atof(arg2) : 3.0;
            pthread_mutex_lock(&app->oled_lock);
            app->last_activity = utils_now_sec();
            if (!app->oled.oled_powered) {
                oled_power_on(&app->oled);
                app->oled.oled_powered = true;
            }
            oled_show_override(&app->oled, "info", arg1, dur, false);
            pthread_mutex_unlock(&app->oled_lock);
            snprintf(resultado, res_sz, "mostrado");
        } else {
            snprintf(resultado, res_sz, "falta texto");
        }
    } else if (strcmp(cmd, "oled_clear") == 0) {
        pthread_mutex_lock(&app->oled_lock);
        app->oled.override_until = 0.0;
        app->last_render = 0.0;
        pthread_mutex_unlock(&app->oled_lock);
        snprintf(resultado, res_sz, "override limpiado");
    } else if (strcmp(cmd, "systemctl") == 0) {
        if (arg1 && arg1[0] && arg2 && arg2[0]) {
            const bool valid_act =
                (strcmp(arg2, "status") == 0 ||
                 strcmp(arg2, "is-active") == 0 ||
                 strcmp(arg2, "start") == 0 ||
                 strcmp(arg2, "stop") == 0 ||
                 strcmp(arg2, "restart") == 0);
            if (!valid_act || !is_valid_service_name(arg1)) {
                snprintf(resultado, res_sz,
                         "servicio o acción no permitida");
            } else {
                char *argv[] = {"systemctl", (char *)arg2, (char *)arg1, NULL};
                char out[1024] = "";
                if (!run_exec_capture(argv, out, sizeof(out))) {
                    snprintf(resultado, res_sz,
                             "no se pudo ejecutar systemctl");
                } else {
                    snprintf(resultado, res_sz, "%s", out[0] ? out : "ok");
                }
            }
        } else {
            snprintf(resultado, res_sz, "falta servicio o acción");
        }
    } else if (strcmp(cmd, "shell") == 0) {
        if (arg1 && arg1[0]) {
            char *argv_uptime[] = {"uptime", NULL};
            char *argv_df[] = {"df", "-h", NULL};
            char *argv_free[] = {"free", "-h", NULL};
            char *argv_uname[] = {"uname", "-a", NULL};
            char *argv_vc[] = {"vcgencmd", "measure_temp", NULL};
            char *argv_ip[] = {"ip", "-brief", "addr", NULL};
            char *argv_mpc[] = {"mpc", "status", NULL};
            char *argv_who[] = {"who", NULL};
            char **chosen = NULL;
            if (strcmp(arg1, "uptime") == 0) chosen = argv_uptime;
            else if (strcmp(arg1, "df -h") == 0) chosen = argv_df;
            else if (strcmp(arg1, "free -h") == 0) chosen = argv_free;
            else if (strcmp(arg1, "uname -a") == 0) chosen = argv_uname;
            else if (strcmp(arg1, "vcgencmd measure_temp") == 0) chosen = argv_vc;
            else if (strcmp(arg1, "ip addr") == 0 ||
                     strcmp(arg1, "ip -brief addr") == 0) chosen = argv_ip;
            else if (strcmp(arg1, "mpc status") == 0) chosen = argv_mpc;
            else if (strcmp(arg1, "who") == 0) chosen = argv_who;

            if (!chosen) {
                snprintf(resultado, res_sz,
                         "comando no permitido (permitidos: uptime, df -h, "
                         "free -h, uname -a, vcgencmd measure_temp, ip addr, "
                         "mpc status, who)");
            } else {
                char out[1024] = "";
                if (!run_exec_capture(chosen, out, sizeof(out))) {
                    snprintf(resultado, res_sz, "no se pudo ejecutar comando");
                } else {
                    snprintf(resultado, res_sz, "%s", out[0] ? out : "ok");
                }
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
    size_t used = 0;
    while (b->running) {
        if (used >= sizeof(buf) - 1) {
            /* Línea demasiado larga: descartar buffer */
            used = 0;
        }
        ssize_t n = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
        buf[used] = '\0';

        /* Procesar línea por línea */
        char *line = buf;
        char *nl;
        while ((nl = strchr(line, '\n')) != NULL) {
            *nl = '\0';
            if (strlen(line) > 0) {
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
            }
            line = nl + 1;
        }
        size_t rem = used - (size_t)(line - buf);
        if (rem > 0 && line != buf) {
            memmove(buf, line, rem);
        }
        used = rem;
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
    chmod(BRIDGE_SOCKET_PATH, 0600);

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
