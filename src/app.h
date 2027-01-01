#ifndef APP_H
#define APP_H

#include <pthread.h>
#include <stdbool.h>

#include "audio.h"
#include "config.h"
#include "gpio.h"
#include "mpd.h"
#include "oled.h"
#include "spectrum.h"
#include "sys.h"

struct BridgeController; /* forward declaration */

typedef enum {
    APP_NORMAL = 0,
    APP_MENU,
    APP_VOLUMEN
} AppState;

typedef struct {
    AppConfig cfg;
    OLEDDisplay oled;
    SpectrumAnalyzer spectrum;
    MPDController mpd;
    SoundPlayer sound;
    GPIOController gpio;
    SysMetrics metrics;
    struct BridgeController *bridge;
    pthread_mutex_t oled_lock;

    AppState state;
    int menu_opt;
    int page_idx;
    double phase_start;
    bool phase_bars;
    double last_page_change;
    double last_mpd_check;
    double last_render;
    bool music_playing;
    double pause_since;
    double last_activity;
    unsigned long gpio_event_seq;
} MultimediaApp;

/* Inicializa la aplicación (incluye el bridge). */
void app_init(MultimediaApp *app, const char *cfg_path);

/* Detiene la aplicación (incluye el bridge). */
void app_shutdown(MultimediaApp *app);

/* Bucle principal de un tick. */
void app_tick(MultimediaApp *app, double now);

/* Renderiza la pantalla actual. */
void app_render(MultimediaApp *app, double now);

/* Manejador de eventos GPIO. */
void app_on_gpio(GPIOEvent evt, void *ctx);

#endif /* APP_H */
