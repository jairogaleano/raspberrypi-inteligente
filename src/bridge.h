#ifndef BRIDGE_H
#define BRIDGE_H

#include <stdbool.h>
#include <pthread.h>

#include "config.h"
#include "mpd.h"
#include "gpio.h"
#include "oled.h"
#include "audio.h"
#include "sys.h"

struct BridgeController; /* forward declaration */

#define BRIDGE_SOCKET_PATH "/tmp/raspberrypi-inteligente.sock"
#define BRIDGE_BUFFER_SIZE 4096

/* Crea e inicializa el bridge (asigna memoria interna). Devuelve NULL si falla. */
struct BridgeController *bridge_create(MultimediaApp *app);

/* Detiene el hilo, cierra el socket y libera la memoria. */
void bridge_destroy(struct BridgeController *b);

/* Hilo de trabajo del bridge. */
void *bridge_thread(void *arg);

#endif /* BRIDGE_H */
