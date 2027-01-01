/* Lógica principal de la aplicación multimedia unificada. */
#define _DEFAULT_SOURCE

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "app.h"
#include "bridge.h"
#include "config.h"
#include "oled.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* Acciones de aplicación                                                    */
/* ------------------------------------------------------------------------- */

static void app_adjust_volume(MultimediaApp *app, int delta) {
    int vol = mpd_volume_delta(&app->mpd, delta);
    if (vol < 0) {
        oled_show_volume(&app->oled, -1);
        return;
    }
    int vol_tts = ((vol + 2) / 5) * 5;
    if (vol_tts > 100) vol_tts = 100;
    char clip[24];
    snprintf(clip, sizeof(clip), "vol_%d", vol_tts);
    audio_enqueue(&app->sound, clip, NULL, true, true);
    oled_show_volume(&app->oled, vol);
}

static void app_exit_overlay_mode(MultimediaApp *app) {
    app->state = APP_NORMAL;
    app->oled.override_until = 0.0;
    app->last_render = 0.0;
    utils_log_msg("Volviendo a modo normal");
    audio_enqueue(&app->sound, "saliendo", NULL, true, true);
}

static void app_switch_oled_view(MultimediaApp *app) {
    double now = utils_now_sec();
    app->oled.override_until = 0.0;
    app->last_render = 0.0;
    if (app->music_playing && app->phase_bars) {
        app->phase_bars = false;
        app->phase_start = now;
        app->page_idx = 0;
        app->last_page_change = now;
        oled_reset_mpd_scroll(&app->oled);
        utils_log_msg("Vista OLED manual: páginas de información");
    } else if (app->music_playing && app->page_idx == 5) {
        app->phase_bars = true;
        app->phase_start = now;
        utils_log_msg("Vista OLED manual: espectro nativo (C)");
    } else {
        app->page_idx = (app->page_idx + 1) % 6;
        app->phase_start = now;
        app->last_page_change = now;
        if (app->page_idx == 5) oled_reset_mpd_scroll(&app->oled);
        utils_log_msg("Vista OLED manual: página %d", app->page_idx);
    }
}

static void app_confirm_option(MultimediaApp *app) {
    const char *opt = app->cfg.menu_options[app->menu_opt];
    utils_log_msg("Confirmando: %s", opt);

    if (strcmp(opt, "Radio HCJB") == 0) {
        audio_enqueue(&app->sound, "cargando_radio", NULL, true, true);
        oled_show_override(&app->oled, "cargando", "RADIO HCJB", 3.0, false);
        mpd_clear_add_url(&app->mpd, app->cfg.mpd_hcjb_url);
        app->state = APP_NORMAL;
    } else if (strcmp(opt, "Favoritos") == 0) {
        audio_enqueue(&app->sound, "cargando_musica", NULL, true, true);
        oled_show_override(&app->oled, "cargando", "FAVORITOS", 3.0, false);
        mpd_findadd_artist(&app->mpd, app->cfg.mpd_favorite_artist);
        app->state = APP_NORMAL;
    } else if (strcmp(opt, "Aleatorio todo") == 0) {
        audio_enqueue(&app->sound, "cargando_musica", NULL, true, true);
        oled_show_override(&app->oled, "cargando", "ALEATORIO TODO", 3.0, false);
        mpd_add_random_library(&app->mpd);
        app->state = APP_NORMAL;
    } else if (strcmp(opt, "Volumen") == 0) {
        int vol = mpd_get_current_volume(&app->mpd);
        audio_enqueue(&app->sound, "volumen_modo", NULL, true, true);
        oled_show_volume(&app->oled, vol);
        app->state = APP_VOLUMEN;
        utils_log_msg("Entrando en modo volumen");
    } else if (strcmp(opt, "Detener") == 0) {
        mpd_simple_cmd(&app->mpd, "stop");
        audio_enqueue(&app->sound, "stop", NULL, false, true);
        oled_show_override(&app->oled, "stop", "DETENIDO", 2.0, false);
        app->state = APP_NORMAL;
    }
}

static void app_menu_step(MultimediaApp *app, int delta) {
    app->menu_opt =
        (app->menu_opt + delta + app->cfg.menu_count) % app->cfg.menu_count;
    char clip[24];
    snprintf(clip, sizeof(clip), "opcion_%d", app->menu_opt + 1);
    oled_show_menu(&app->oled, &app->cfg, app->menu_opt);
    audio_enqueue(&app->sound, clip, NULL, true, true);
}

/* ------------------------------------------------------------------------- */
/* Manejador de eventos GPIO                                                 */
/* ------------------------------------------------------------------------- */

void app_on_gpio(GPIOEvent evt, void *ctx) {
    MultimediaApp *app = (MultimediaApp *)ctx;
    double now = utils_now_sec();
    pthread_mutex_lock(&app->oled_lock);
    app->last_activity = now;
    app->gpio_event_seq++;
    utils_log_msg("GPIO evento: %d (estado=%d)", (int)evt, (int)app->state);

    switch (evt) {
        case GPIO_EVT_BLACK_SHORT:
            if (app->state == APP_VOLUMEN) {
                app_exit_overlay_mode(app);
            } else if (app->state == APP_MENU) {
                app_confirm_option(app);
            } else {
                bool playing = mpd_toggle(&app->mpd);
                if (playing) {
                    audio_enqueue(&app->sound, "play", NULL, true, true);
                    oled_show_override(&app->oled, "play", "PLAY", 2.0, false);
                } else {
                    audio_enqueue(&app->sound, "pausa", NULL, true, true);
                    oled_show_override(&app->oled, "pausa", "PAUSA", 2.0, false);
                }
            }
            break;

        case GPIO_EVT_BLACK_LONG:
            if (app->state == APP_MENU || app->state == APP_VOLUMEN) {
                app_exit_overlay_mode(app);
            } else {
                app->state = APP_MENU;
                app->menu_opt = 0;
                utils_log_msg("Entrando en menu");
                oled_show_menu(&app->oled, &app->cfg, 0);
                audio_enqueue(&app->sound, "menu", "opcion_1", true, true);
            }
            break;

        case GPIO_EVT_WHITE_SHORT:
            if (app->state == APP_VOLUMEN) {
                app_adjust_volume(app, -5);
            } else if (app->state == APP_MENU) {
                app_menu_step(app, -1);
            } else {
                mpd_simple_cmd(&app->mpd, "previous");
                audio_enqueue(&app->sound, "anterior", NULL, true, true);
                oled_show_override(&app->oled, "anterior", "ANTERIOR", 2.0, false);
            }
            break;

        case GPIO_EVT_WHITE_LONG:
            if (app->state == APP_VOLUMEN) {
                app_adjust_volume(app, -10);
            } else if (app->state == APP_MENU) {
                app_exit_overlay_mode(app);
            } else {
                int vol = mpd_get_current_volume(&app->mpd);
                audio_enqueue(&app->sound, "volumen_modo", NULL, true, true);
                oled_show_volume(&app->oled, vol);
                app->state = APP_VOLUMEN;
                utils_log_msg("Entrando directo en modo volumen");
            }
            break;

        case GPIO_EVT_RED_SHORT:
            if (app->state == APP_VOLUMEN) {
                app_adjust_volume(app, +5);
            } else if (app->state == APP_MENU) {
                app_menu_step(app, +1);
            } else {
                mpd_simple_cmd(&app->mpd, "next");
                audio_enqueue(&app->sound, "siguiente", NULL, true, true);
                oled_show_override(&app->oled, "siguiente", "SIGUIENTE", 2.0, false);
            }
            break;

        case GPIO_EVT_RED_LONG:
            if (app->state == APP_VOLUMEN) {
                app_adjust_volume(app, +10);
            } else if (app->state == APP_MENU) {
                app_menu_step(app, +1);
            } else {
                app_switch_oled_view(app);
            }
            break;

        default:
            break;
    }
    pthread_mutex_unlock(&app->oled_lock);
}

/* ------------------------------------------------------------------------- */
/* Renderizado                                                               */
/* ------------------------------------------------------------------------- */

void app_render(MultimediaApp *app, double now) {
    pthread_mutex_lock(&app->oled_lock);
    if (now < app->oled.override_until) {
        pthread_mutex_unlock(&app->oled_lock);
        return;
    }

    double interval;
    if (app->phase_bars && app->music_playing) {
        interval = app->cfg.ui_sleep_bars;
    } else if (app->page_idx == 5 && app->oled.mpd_scroll_width > app->oled.width - 2) {
        interval = app->cfg.ui_sleep_mpd_scroll;
    } else {
        interval = app->cfg.ui_sleep_info;
    }

    if ((now - app->last_render) < interval) {
        pthread_mutex_unlock(&app->oled_lock);
        return;
    }
    app->last_render = now;

    if (app->phase_bars && app->music_playing) {
        int bars[MAX_BARS];
        spectrum_snapshot(&app->spectrum, bars);
        oled_draw_bars(&app->oled, bars, app->spectrum.num_bars,
                       app->cfg.espectro_ascii_max);
    } else {
        oled_draw_info_page(&app->oled, app->page_idx, &app->metrics, &app->mpd,
                            &app->cfg);
    }
    pthread_mutex_unlock(&app->oled_lock);
}

/* ------------------------------------------------------------------------- */
/* Tick principal                                                            */
/* ------------------------------------------------------------------------- */

void app_tick(MultimediaApp *app, double now) {
    if ((now - app->last_mpd_check) >= app->cfg.ui_check_mpd_interval) {
        bool nuevo = mpd_is_playing(&app->mpd, false);
        if (nuevo != app->music_playing) {
            app->music_playing = nuevo;
            app->phase_start = now;
            app->page_idx = 0;
            app->last_page_change = now;
            oled_reset_mpd_scroll(&app->oled);
            if (nuevo) {
                app->phase_bars = true;
                app->pause_since = 0.0;
            } else {
                app->phase_bars = false;
                app->pause_since = now;
            }
        }
        app->last_mpd_check = now;
    }

    /* El visualizador nativo drena /tmp/mpd.fifo continuamente mientras MPD
       reproduce, así que MPD nunca descarta audio por falta de lector y el
       espectro va sincronizado con el audio. */
    if (app->music_playing) {
        app->pause_since = 0.0;
        spectrum_update(&app->spectrum);
    } else {
        if (app->pause_since <= 0.0) {
            app->pause_since = now;
        }
    }

    /* Idle-off de la OLED: apaga el panel tras idle_seconds sin música
       ni pulsaciones de botón. Cualquier actividad lo reenciende al instante. */
    if (app->cfg.oled_idle_seconds > 0) {
        pthread_mutex_lock(&app->oled_lock);
        bool active = app->music_playing ||
                      ((now - app->last_activity) <
                       (double)app->cfg.oled_idle_seconds);
        if (active && !app->oled.oled_powered) {
            oled_power_on(&app->oled);
            oled_flush(&app->oled, true);
            app->oled.oled_powered = true;
            utils_log_msg("OLED reencendida por actividad");
        } else if (!active && app->oled.oled_powered) {
            oled_power_off(&app->oled);
            app->oled.oled_powered = false;
            utils_log_msg("OLED apagada por inactividad (%d s)",
                          app->cfg.oled_idle_seconds);
        }
        pthread_mutex_unlock(&app->oled_lock);
    }

    if (app->phase_bars && app->music_playing) {
        if ((now - app->phase_start) >= (double)app->cfg.ui_bars_seconds) {
            app->phase_bars = false;
            app->phase_start = now;
            app->page_idx = 0;
            app->last_page_change = now;
            oled_reset_mpd_scroll(&app->oled);
            /* El visualizador nativo sigue drenando el FIFO mientras MPD
               reproduce, aunque la OLED muestre páginas de información. */
        }
    } else {
        double info_dur = (double)(app->cfg.ui_info_seconds_per_page * 6);
        if (app->music_playing && (now - app->phase_start) >= info_dur) {
            app->phase_bars = true;
            app->phase_start = now;
        } else if ((now - app->last_page_change) >=
                   (double)app->cfg.ui_info_seconds_per_page) {
            app->page_idx = (app->page_idx + 1) % 6;
            app->last_page_change = now;
            if (app->page_idx == 5) oled_reset_mpd_scroll(&app->oled);
        }
    }

    app_render(app, now);
}

/* ------------------------------------------------------------------------- */
/* Inicialización                                                            */
/* ------------------------------------------------------------------------- */

void app_init(MultimediaApp *app, const char *cfg_path) {
    char base_dir[MAX_PATH_LEN];
    utils_get_base_dir(base_dir, sizeof(base_dir));

    memset(app, 0, sizeof(*app));
    pthread_mutex_init(&app->oled_lock, NULL);
    config_init_defaults(&app->cfg, base_dir);
    if (access(cfg_path, R_OK) == 0) {
        config_load_yaml(&app->cfg, cfg_path);
        utils_log_msg("Configuración cargada: %s", cfg_path);
    } else {
        utils_log_msg("WARN: no se encontró config.yaml (%s); usando valores por defecto",
                      cfg_path);
    }

    app->bridge = bridge_create(app);
    if (!app->bridge) {
        utils_log_msg("ERROR: no se pudo crear el bridge");
    }
}

void app_shutdown(MultimediaApp *app) {
    if (app->bridge) {
        bridge_destroy(app->bridge);
        app->bridge = NULL;
    }
    pthread_mutex_destroy(&app->oled_lock);
}
