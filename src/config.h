#ifndef CONFIG_H
#define CONFIG_H

#include <stddef.h>
#include <stdbool.h>

#define MAX_STR_LEN 256
#define MAX_PATH_LEN 512
#define MAX_MENU_OPTS 8
#define MAX_BARS 64
#define OLED_MAX_WIDTH 128
#define OLED_MAX_PAGES 8

typedef struct {
    int oled_addr;
    int oled_width;
    int oled_height;
    int oled_bus;

    int gpio_black;
    int gpio_white;
    int gpio_red;
    double gpio_debounce;
    double gpio_long_press;
    double gpio_min_press;
    double gpio_both_window;
    double gpio_poll_interval;

    char mpd_host[128];
    int mpd_port;
    char mpd_hcjb_url[MAX_STR_LEN];
    char mpd_favorite_artist[128];
    char mpd_library_path[128];

    int ui_bars_seconds;
    int ui_info_seconds_per_page;
    double ui_sleep_bars;
    double ui_sleep_info;
    double ui_sleep_mpd_scroll;
    double ui_ttl_mpd;
    double ui_check_mpd_interval;
    char ui_ssd_mount_path[MAX_PATH_LEN];

    char audio_sounds_dir[MAX_PATH_LEN];
    char audio_mpg123[128];

    char espectro_fifo[MAX_PATH_LEN];
    int espectro_num_bars;
    int espectro_ascii_max;
    double espectro_gain;
    bool espectro_debug;

    char menu_options[MAX_MENU_OPTS][64];
    int menu_count;
    int oled_idle_seconds;
} AppConfig;

/* Inicializa cfg con valores por defecto. */
void config_init_defaults(AppConfig *cfg, const char *base_dir);

/* Carga config.yaml sobre cfg (sobrescribe los defectos). */
void config_load_yaml(AppConfig *cfg, const char *path);

#endif /* CONFIG_H */
