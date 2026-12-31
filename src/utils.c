/* Utilidades generales: tiempo, log, sueño, helpers de configuración. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "utils.h"

double utils_now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void utils_log_msg(const char *fmt, ...) {
    time_t t = time(NULL);
    struct tm tm_now;
    localtime_r(&t, &tm_now);
    printf("[%02d:%02d:%02d] ", tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

void utils_sleep_sec(double sec) {
    if (sec <= 0.0) return;
    struct timespec req;
    req.tv_sec = (time_t)sec;
    req.tv_nsec = (long)((sec - (double)req.tv_sec) * 1e9);
    if (req.tv_nsec < 0) req.tv_nsec = 0;
    if (req.tv_nsec >= 1000000000L) {
        req.tv_sec += 1;
        req.tv_nsec -= 1000000000L;
    }
    nanosleep(&req, NULL);
}

bool utils_binary_exists(const char *name) {
    if (!name || !*name) return false;
    if (strchr(name, '/')) {
        return access(name, X_OK) == 0;
    }
    const char *path_env = getenv("PATH");
    if (!path_env) path_env = "/usr/local/bin:/usr/bin:/bin";
    char *copy = strdup(path_env);
    if (!copy) return false;
    bool found = false;
    char *saveptr = NULL;
    for (char *dir = strtok_r(copy, ":", &saveptr); dir; dir = strtok_r(NULL, ":", &saveptr)) {
        char full[MAX_PATH_LEN];
        snprintf(full, sizeof(full), "%s/%s", *dir ? dir : ".", name);
        if (access(full, X_OK) == 0) {
            found = true;
            break;
        }
    }
    free(copy);
    return found;
}

/* Buffer estático para devolver valores de YAML (no liberar). */
static char yaml_value_buf[MAX_STR_LEN];

void utils_get_base_dir(char *out, size_t out_sz) {
    char exe[MAX_PATH_LEN];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = '\0';
            snprintf(out, out_sz, "%s", exe);
            return;
        }
    }
    snprintf(out, out_sz, ".");
}

const char *utils_yaml_get(const char *path, const char *key) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;

    char line[512];
    yaml_value_buf[0] = '\0';

    while (fgets(line, sizeof(line), f)) {
        /* Quitar comentarios # fuera de comillas */
        bool in_sq = false, in_dq = false;
        for (size_t i = 0; line[i]; i++) {
            if (line[i] == '\'' && !in_dq) in_sq = !in_sq;
            else if (line[i] == '"' && !in_sq) in_dq = !in_dq;
            else if (line[i] == '#' && !in_sq && !in_dq) {
                if (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t') {
                    line[i] = '\0';
                    break;
                }
            }
        }

        int indent = 0;
        while (line[indent] == ' ') indent++;
        char *t = line + indent;
        while (*t == ' ' || *t == '\t') t++;
        if (*t == '\0') continue;

        char *colon = strchr(t, ':');
        if (!colon) continue;
        *colon = '\0';
        char *k = t;
        char *v = colon + 1;
        while (*k == ' ' || *k == '\t') k++;
        while (*v == ' ' || *v == '\t') v++;

        /* Quitar comillas alrededor del valor */
        size_t len = strlen(v);
        if (len >= 2 && ((v[0] == '"' && v[len - 1] == '"') ||
                         (v[0] == '\'' && v[len - 1] == '\''))) {
            memmove(v, v + 1, len - 2);
            v[len - 2] = '\0';
        }

        if (strcmp(k, key) == 0) {
            snprintf(yaml_value_buf, sizeof(yaml_value_buf), "%s", v);
            fclose(f);
            return yaml_value_buf;
        }
    }

    fclose(f);
    return NULL;
}
