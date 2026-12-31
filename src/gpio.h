#ifndef GPIO_H
#define GPIO_H

#include <stdbool.h>

#include "config.h"

typedef enum {
    GPIO_EVT_NONE = 0,
    GPIO_EVT_BLACK_SHORT,
    GPIO_EVT_BLACK_LONG,
    GPIO_EVT_WHITE_SHORT,
    GPIO_EVT_WHITE_LONG,
    GPIO_EVT_RED_SHORT,
    GPIO_EVT_RED_LONG
} GPIOEvent;

typedef void (*GPIOEventCb)(GPIOEvent evt, void *ctx);

typedef struct {
    int pin;
    bool has_press;
    double press_ts;
    double last_edge;
    bool prev_pressed;
    bool long_fired;
} ButtonState;

typedef struct {
    int line_fd;
    int num_lines;
    double debounce;
    double long_press;
    double min_press;
    ButtonState btns[3];
} GPIOController;

/* Inicializa los botones GPIO. */
void gpio_init(GPIOController *g, const AppConfig *cfg);

/* Libera los GPIO. */
void gpio_shutdown(GPIOController *g);

/* Poll de los botones. Llama al callback con los eventos detectados. */
void gpio_poll(GPIOController *g, double now, GPIOEventCb cb, void *ctx);

#endif /* GPIO_H */
