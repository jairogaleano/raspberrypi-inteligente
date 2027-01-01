/* Carga de configuración: valores por defecto + parsing de config.yaml. */
#define _DEFAULT_SOURCE

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* Valores por defecto                                                       */
/* ------------------------------------------------------------------------- */

void config_init_defaults(AppConfig *cfg, const char *base_dir) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->oled_addr = 0x3C;
    cfg->oled_width = 128;
    cfg->oled_height = 64;
    cfg->oled_bus = 1;

    cfg->gpio_black = 17;
    cfg->gpio_white = 27;
    cfg->gpio_red = 5;
    cfg->gpio_debounce = 0.12;
    cfg->gpio_long_press = 1.0;
    cfg->gpio_min_press = 0.04;
    cfg->gpio_both_window = 0.20;
    cfg->gpio_poll_interval = 0.05;

    snprintf(cfg->mpd_host, sizeof(cfg->mpd_host), "localhost");
    cfg->mpd_port = 6600;
    snprintf(cfg->mpd_hcjb_url, sizeof(cfg->mpd_hcjb_url),
             "https://streamingecuador.net:8287/hcjb");
    snprintf(cfg->mpd_favorite_artist, sizeof(cfg->mpd_favorite_artist),
             "Mägo de Oz");
    snprintf(cfg->mpd_library_path, sizeof(cfg->mpd_library_path),
             "biblioteca");

    cfg->ui_bars_seconds = 60;
    cfg->ui_info_seconds_per_page = 4;
    cfg->ui_sleep_bars = 0.04;
    cfg->ui_sleep_info = 0.30;
    cfg->ui_sleep_mpd_scroll = 0.08;
    cfg->ui_ttl_mpd = 2.0;
    cfg->ui_check_mpd_interval = 5.0;
    snprintf(cfg->ui_ssd_mount_path, sizeof(cfg->ui_ssd_mount_path),
             "/mnt/ssd-old");

    snprintf(cfg->audio_sounds_dir, sizeof(cfg->audio_sounds_dir),
             "%.490s/sounds", base_dir);
    snprintf(cfg->audio_mpg123, sizeof(cfg->audio_mpg123), "mpg123");

    snprintf(cfg->espectro_fifo, sizeof(cfg->espectro_fifo), "/tmp/mpd.fifo");
    cfg->espectro_num_bars = 12;
    cfg->espectro_ascii_max = 62;
    cfg->espectro_gain = 0.001;
    cfg->espectro_debug = false;

    const char *def_opts[] = {"Radio HCJB", "Favoritos", "Aleatorio todo",
                              "Volumen", "Detener"};
    cfg->menu_count = 5;
    for (int i = 0; i < 5; i++) {
        snprintf(cfg->menu_options[i], sizeof(cfg->menu_options[i]), "%s",
                 def_opts[i]);
    }
    cfg->oled_idle_seconds = 600;
}

static char *trim_ws(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static void strip_quotes(char *s) {
    size_t len = strlen(s);
    if (len >= 2 && ((s[0] == '"' && s[len - 1] == '"') ||
                     (s[0] == '\'' && s[len - 1] == '\''))) {
        memmove(s, s + 1, len - 2);
        s[len - 2] = '\0';
    }
}

static void strip_yaml_comment(char *s) {
    bool in_sq = false, in_dq = false;
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '\'' && !in_dq) in_sq = !in_sq;
        else if (s[i] == '"' && !in_sq) in_dq = !in_dq;
        else if (s[i] == '#' && !in_sq && !in_dq) {
            if (i == 0 || isspace((unsigned char)s[i - 1])) {
                s[i] = '\0';
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Carga YAML                                                                */
/* ------------------------------------------------------------------------- */

void config_load_yaml(AppConfig *cfg, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[512];
    char section[64] = "";
    bool in_menu_list = false;

    while (fgets(line, sizeof(line), f)) {
        strip_yaml_comment(line);
        int indent = 0;
        while (line[indent] == ' ') indent++;
        char *t = trim_ws(line);
        if (*t == '\0') continue;

        if (in_menu_list && t[0] == '-' && (t[1] == ' ' || t[1] == '\t')) {
            char *item = trim_ws(t + 1);
            strip_quotes(item);
            if (cfg->menu_count < MAX_MENU_OPTS && *item) {
                snprintf(cfg->menu_options[cfg->menu_count++], 64, "%s", item);
            }
            continue;
        }

        char *colon = strchr(t, ':');
        if (!colon) continue;
        *colon = '\0';
        char *key = trim_ws(t);
        char *val = trim_ws(colon + 1);

        if (indent == 0 && *val == '\0') {
            snprintf(section, sizeof(section), "%s", key);
            in_menu_list = false;
            continue;
        }

        if (strcmp(section, "menu") == 0 && strcmp(key, "options") == 0) {
            cfg->menu_count = 0;
            if (*val == '[') {
                char *p = val + 1;
                char *end = strrchr(p, ']');
                if (end) *end = '\0';
                char *tok = strtok(p, ",");
                while (tok && cfg->menu_count < MAX_MENU_OPTS) {
                    char *it = trim_ws(tok);
                    strip_quotes(it);
                    if (*it)
                        snprintf(cfg->menu_options[cfg->menu_count++], 64,
                                 "%s", it);
                    tok = strtok(NULL, ",");
                }
                in_menu_list = false;
            } else if (*val == '\0') {
                in_menu_list = true;
            }
            continue;
        }
        in_menu_list = false;
        strip_quotes(val);

        if (strcmp(section, "oled") == 0) {
            if (strcmp(key, "i2c_address") == 0)
                cfg->oled_addr = (int)strtol(val, NULL, 0);
            else if (strcmp(key, "width") == 0)
                cfg->oled_width = atoi(val);
            else if (strcmp(key, "height") == 0)
                cfg->oled_height = atoi(val);
            else if (strcmp(key, "i2c_bus") == 0)
                cfg->oled_bus = atoi(val);
            else if (strcmp(key, "idle_seconds") == 0)
                cfg->oled_idle_seconds = atoi(val);
        } else if (strcmp(section, "gpio") == 0) {
            if (strcmp(key, "btn_black") == 0)
                cfg->gpio_black = atoi(val);
            else if (strcmp(key, "btn_white") == 0)
                cfg->gpio_white = atoi(val);
            else if (strcmp(key, "btn_red") == 0)
                cfg->gpio_red = atoi(val);
            else if (strcmp(key, "debounce") == 0)
                cfg->gpio_debounce = atof(val);
            else if (strcmp(key, "long_press") == 0)
                cfg->gpio_long_press = atof(val);
            else if (strcmp(key, "min_press") == 0)
                cfg->gpio_min_press = atof(val);
            else if (strcmp(key, "both_window") == 0)
                cfg->gpio_both_window = atof(val);
            else if (strcmp(key, "poll_interval") == 0)
                cfg->gpio_poll_interval = atof(val);
        } else if (strcmp(section, "mpd") == 0) {
            if (strcmp(key, "host") == 0)
                snprintf(cfg->mpd_host, sizeof(cfg->mpd_host), "%s", val);
            else if (strcmp(key, "port") == 0)
                cfg->mpd_port = atoi(val);
            else if (strcmp(key, "hcjb_url") == 0)
                snprintf(cfg->mpd_hcjb_url, sizeof(cfg->mpd_hcjb_url), "%s",
                         val);
            else if (strcmp(key, "favorite_artist") == 0)
                snprintf(cfg->mpd_favorite_artist,
                         sizeof(cfg->mpd_favorite_artist), "%s", val);
            else if (strcmp(key, "library_path") == 0)
                snprintf(cfg->mpd_library_path, sizeof(cfg->mpd_library_path),
                         "%s", val);
        } else if (strcmp(section, "ui") == 0) {
            if (strcmp(key, "bars_seconds") == 0)
                cfg->ui_bars_seconds = atoi(val);
            else if (strcmp(key, "info_seconds_per_page") == 0)
                cfg->ui_info_seconds_per_page = atoi(val);
            else if (strcmp(key, "sleep_bars") == 0)
                cfg->ui_sleep_bars = atof(val);
            else if (strcmp(key, "sleep_info") == 0)
                cfg->ui_sleep_info = atof(val);
            else if (strcmp(key, "sleep_mpd_scroll") == 0)
                cfg->ui_sleep_mpd_scroll = atof(val);
            else if (strcmp(key, "ttl_mpd") == 0)
                cfg->ui_ttl_mpd = atof(val);
            else if (strcmp(key, "check_mpd_interval") == 0)
                cfg->ui_check_mpd_interval = atof(val);
            else if (strcmp(key, "ssd_mount_path") == 0)
                snprintf(cfg->ui_ssd_mount_path,
                         sizeof(cfg->ui_ssd_mount_path), "%s", val);
        } else if (strcmp(section, "audio") == 0) {
            if (strcmp(key, "sounds_dir") == 0)
                snprintf(cfg->audio_sounds_dir, sizeof(cfg->audio_sounds_dir),
                         "%s", val);
            else if (strcmp(key, "mpg123") == 0)
                snprintf(cfg->audio_mpg123, sizeof(cfg->audio_mpg123), "%s",
                         val);
        } else if (strcmp(section, "espectro") == 0) {
            if (strcmp(key, "fifo") == 0)
                snprintf(cfg->espectro_fifo, sizeof(cfg->espectro_fifo), "%s",
                         val);
            else if (strcmp(key, "num_bars") == 0)
                cfg->espectro_num_bars = atoi(val);
            else if (strcmp(key, "ascii_max_range") == 0)
                cfg->espectro_ascii_max = atoi(val);
            else if (strcmp(key, "gain") == 0)
                cfg->espectro_gain = atof(val);
            else if (strcmp(key, "debug") == 0)
                cfg->espectro_debug = (strcmp(val, "true") == 0 ||
                                       strcmp(val, "1") == 0 ||
                                       strcmp(val, "yes") == 0);
        }
    }
    fclose(f);

    if (cfg->espectro_num_bars < 1) cfg->espectro_num_bars = 12;
    if (cfg->espectro_num_bars > MAX_BARS) cfg->espectro_num_bars = MAX_BARS;
    if (cfg->menu_count == 0) {
        snprintf(cfg->menu_options[0], 64, "Radio HCJB");
        cfg->menu_count = 1;
    }
    /* Acotar geometría OLED para no desbordar el framebuffer estático. */
    if (cfg->oled_width < 1) cfg->oled_width = OLED_MAX_WIDTH;
    if (cfg->oled_width > OLED_MAX_WIDTH) cfg->oled_width = OLED_MAX_WIDTH;
    if (cfg->oled_height < 8) cfg->oled_height = OLED_MAX_PAGES * 8;
    if (cfg->oled_height > OLED_MAX_PAGES * 8)
        cfg->oled_height = OLED_MAX_PAGES * 8;
    cfg->oled_height = (cfg->oled_height / 8) * 8;
    if (cfg->oled_height < 8) cfg->oled_height = 8;
}
