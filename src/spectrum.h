#ifndef SPECTRUM_H
#define SPECTRUM_H

#include <stdbool.h>
#include <stddef.h>

#include "config.h"

#define MAX_BARS 64
#define FFT_SIZE 1024

typedef struct {
    int num_bars;
    int ascii_max;
    double gain;
    bool debug;
    int latest_bars[MAX_BARS];
    int fifo_fd;
    bool fifo_open;
    bool available;
    char fifo_path[MAX_PATH_LEN];
    double last_fft_ts;
    /* Buffer circular + drenaje continuo del FIFO (parche multimedia-rpi) */
    uint8_t partial[4];
    int partial_len;
    double ring[FFT_SIZE];
    int ring_pos;
    int ring_filled;
} SpectrumAnalyzer;

/* Inicializa el analizador de espectro (abre el FIFO de MPD). */
void spectrum_init(SpectrumAnalyzer *s, const AppConfig *cfg);

/* Actualiza las barras del espectro leyendo el FIFO. */
void spectrum_update(SpectrumAnalyzer *s);

/* Toma una instantánea de las barras en out_bars. */
void spectrum_snapshot(SpectrumAnalyzer *s, int *out_bars);

#endif /* SPECTRUM_H */
