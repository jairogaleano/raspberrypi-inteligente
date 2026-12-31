/* Botones GPIO vía <linux/gpio.h> (3 botones: arriba + 2 abajo). */
#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "config.h"
#include "gpio.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* API pública                                                               */
/* ------------------------------------------------------------------------- */

void gpio_init(GPIOController *g, const AppConfig *cfg) {
    memset(g, 0, sizeof(*g));
    g->line_fd = -1;
    g->btns[0].pin = cfg->gpio_black;
    g->btns[1].pin = cfg->gpio_white;
    g->btns[2].pin = cfg->gpio_red;
    g->num_lines = (cfg->gpio_red >= 0) ? 3 : 2;
    g->debounce = cfg->gpio_debounce;
    g->long_press = cfg->gpio_long_press;
    g->min_press = cfg->gpio_min_press;

    const char *chips[] = {"/dev/gpiochip0", "/dev/gpiochip4"};
    bool perm_denied = false;
    for (int i = 0; i < 2; i++) {
        int chip_fd = open(chips[i], O_RDONLY);
        if (chip_fd < 0) {
            if (errno == EACCES) perm_denied = true;
            continue;
        }

        struct gpiohandle_request req;
        memset(&req, 0, sizeof(req));
        for (int b = 0; b < g->num_lines; b++) {
            req.lineoffsets[b] = (uint32_t)g->btns[b].pin;
        }
        req.lines = (uint32_t)g->num_lines;
        snprintf(req.consumer_label, sizeof(req.consumer_label), "multimedia");
        req.flags = GPIOHANDLE_REQUEST_INPUT | GPIOHANDLE_REQUEST_BIAS_PULL_UP;

        if (ioctl(chip_fd, GPIO_GET_LINEHANDLE_IOCTL, &req) < 0) {
            req.flags = GPIOHANDLE_REQUEST_INPUT;
            if (ioctl(chip_fd, GPIO_GET_LINEHANDLE_IOCTL, &req) < 0) {
                close(chip_fd);
                continue;
            }
        }
        close(chip_fd);
        g->line_fd = req.fd;
        if (g->num_lines == 3) {
            utils_log_msg(
                "GPIO 3 botones en %s: negro=%d (arriba), blanco=%d (abajo izq), "
                "rojo=%d (abajo der)",
                chips[i], g->btns[0].pin, g->btns[1].pin, g->btns[2].pin);
        } else {
            utils_log_msg("GPIO 2 botones en %s: negro=%d, blanco=%d",
                          chips[i], g->btns[0].pin, g->btns[1].pin);
        }
        return;
    }
    utils_log_msg("WARN: GPIO no disponible (%s)%s",
                  perm_denied ? "[revisa grupo 'gpio']" : "",
                  perm_denied ? "" : "");
}

void gpio_shutdown(GPIOController *g) {
    if (g->line_fd >= 0) {
        close(g->line_fd);
        g->line_fd = -1;
    }
}

void gpio_poll(GPIOController *g, double now, GPIOEventCb cb, void *ctx) {
    if (g->line_fd < 0 || !cb) return;
    struct gpiohandle_data data;
    memset(&data, 0, sizeof(data));
    if (ioctl(g->line_fd, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &data) < 0) return;

    static const GPIOEvent short_evts[3] = {
        GPIO_EVT_BLACK_SHORT, GPIO_EVT_WHITE_SHORT, GPIO_EVT_RED_SHORT
    };
    static const GPIOEvent long_evts[3] = {
        GPIO_EVT_BLACK_LONG, GPIO_EVT_WHITE_LONG, GPIO_EVT_RED_LONG
    };

    for (int i = 0; i < g->num_lines; i++) {
        ButtonState *b = &g->btns[i];
        bool pressed = (data.values[i] == 0);

        if (pressed && !b->prev_pressed) {
            if ((now - b->last_edge) >= g->debounce) {
                b->press_ts = now;
                b->last_edge = now;
                b->has_press = true;
                b->long_fired = false;
            }
        } else if (pressed && b->has_press && !b->long_fired) {
            if ((now - b->press_ts) >= g->long_press) {
                b->long_fired = true;
                cb(long_evts[i], ctx);
            }
        } else if (!pressed && b->prev_pressed) {
            if (b->has_press && !b->long_fired) {
                double dur = now - b->press_ts;
                if (dur >= g->min_press) {
                    cb(short_evts[i], ctx);
                }
            }
            b->has_press = false;
            b->long_fired = false;
            b->last_edge = now;
        }
        b->prev_pressed = pressed;
    }
}
