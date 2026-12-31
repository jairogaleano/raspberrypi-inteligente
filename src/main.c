/* Punto de entrada del proyecto multimedia unificado (C). */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "app.h"
#include "config.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* Señales                                                                   */
/* ------------------------------------------------------------------------- */

static volatile sig_atomic_t running = 1;

static void on_sigterm(int sig) {
    (void)sig;
    running = 0;
}

/* ------------------------------------------------------------------------- */
/* main                                                                      */
/* ------------------------------------------------------------------------- */

int main(int argc, char **argv) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigterm;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    char base_dir[MAX_PATH_LEN];
    utils_get_base_dir(base_dir, sizeof(base_dir));

    char cfg_path[MAX_PATH_LEN + 32];
    if (argc > 1 && argv[1][0]) {
        snprintf(cfg_path, sizeof(cfg_path), "%s", argv[1]);
    } else {
        snprintf(cfg_path, sizeof(cfg_path), "%s/config.yaml", base_dir);
        if (access(cfg_path, R_OK) != 0 && access("config.yaml", R_OK) == 0) {
            snprintf(cfg_path, sizeof(cfg_path), "config.yaml");
        }
    }

    MultimediaApp app;
    app_init(&app, cfg_path);

    oled_init(&app.oled, &app.cfg);
    spectrum_init(&app.spectrum, &app.cfg);
    mpd_init(&app.mpd, &app.cfg);
    audio_init(&app.sound, &app.cfg, &app.mpd);
    gpio_init(&app.gpio, &app.cfg);
    sys_cpu_percent(&app.metrics);

    app.state = APP_NORMAL;
    app.phase_start = utils_now_sec();
    app.last_page_change = app.phase_start;
    app.last_activity = utils_now_sec();

    utils_log_msg("Multimedia unificado (C) iniciado.");

    while (running) {
        double now = utils_now_sec();
        gpio_poll(&app.gpio, now, app_on_gpio, &app);
        app_tick(&app, now);
        double rest = app.cfg.gpio_poll_interval - (utils_now_sec() - now);
        if (rest > 0.0) utils_sleep_sec(rest);
    }

    utils_log_msg("Deteniendo multimedia...");
    app_shutdown(&app);
    audio_shutdown(&app.sound);
    memset(app.spectrum.latest_bars, 0, sizeof(app.spectrum.latest_bars));
    oled_shutdown(&app.oled);
    gpio_shutdown(&app.gpio);
    utils_log_msg("Multimedia unificado detenido.");
    return 0;
}
