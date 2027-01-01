/* Visualizador de espectro nativo en C (FFT radix-2 sobre el FIFO de MPD).
 *
 * Aplicado parche multimedia-rpi:
 *   - Normalización PCM int16_t -> [-1.0, 1.0]
 *   - Drenaje continuo del FIFO con buffer circular (FFT_SIZE muestras)
 *   - Bandas logarítmicas dinámicas (60 Hz - 16000 Hz) + compensación de agudos
 *   - Caída suavizada de las barras (target * 3 / 4)
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config.h"
#include "spectrum.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* FFT radix-2 in-place, decimation-in-time                                  */
/* ------------------------------------------------------------------------- */

static void fft_radix2(double *real, double *imag, int n) {
    if (n <= 1) return;

    /* Bit-reversal permutation */
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double tr = real[i], ti = imag[i];
            real[i] = real[j];
            imag[i] = imag[j];
            real[j] = tr;
            imag[j] = ti;
        }
    }

    /* Mariposas */
    for (int len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * M_PI / len;
        double wlen_r = cos(ang), wlen_i = sin(ang);
        for (int i = 0; i < n; i += len) {
            double w_r = 1.0, w_i = 0.0;
            int half = len >> 1;
            for (int j = 0; j < half; j++) {
                int k = i + j;
                int l = i + j + half;
                double tr = real[l] * w_r - imag[l] * w_i;
                double ti = real[l] * w_i + imag[l] * w_r;
                real[l] = real[k] - tr;
                imag[l] = imag[k] - ti;
                real[k] += tr;
                imag[k] += ti;
                double nxt_wr = w_r * wlen_r - w_i * wlen_i;
                double nxt_wi = w_r * wlen_i + w_i * wlen_r;
                w_r = nxt_wr;
                w_i = nxt_wi;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Ventana de Hann                                                           */
/* ------------------------------------------------------------------------- */

static void apply_hann_window(double *samples, int n) {
    for (int i = 0; i < n; i++) {
        samples[i] *= 0.5 * (1.0 - cos(2.0 * M_PI * i / (n - 1)));
    }
}

/* ------------------------------------------------------------------------- */
/* API pública                                                               */
/* ------------------------------------------------------------------------- */

void spectrum_init(SpectrumAnalyzer *s, const AppConfig *cfg) {
    memset(s, 0, sizeof(*s));
    s->num_bars = cfg->espectro_num_bars;
    s->ascii_max = cfg->espectro_ascii_max;
    s->gain = cfg->espectro_gain;
    s->debug = cfg->espectro_debug;
    s->fifo_fd = -1;
    s->fifo_open = false;
    s->available = true;
    s->last_fft_ts = 0.0;
    s->partial_len = 0;
    s->ring_pos = 0;
    s->ring_filled = 0;
    snprintf(s->fifo_path, sizeof(s->fifo_path), "%s", cfg->espectro_fifo);

    if (access(cfg->espectro_fifo, F_OK) != 0) {
        utils_log_msg(
            "WARN: FIFO '%s' no existe; el visualizador se verá a cero hasta "
            "que MPD lo cree",
            cfg->espectro_fifo);
        s->available = false;
    }
    utils_log_msg("Visualizador de espectro nativo (C) inicializado: %d barras, "
                  "rango %d, ganancia %.2f, debug %d",
                  s->num_bars, s->ascii_max, s->gain, s->debug ? 1 : 0);
}

void spectrum_update(SpectrumAnalyzer *s) {
    if (!s->available) {
        memset(s->latest_bars, 0, sizeof(s->latest_bars));
        return;
    }

    double now = utils_now_sec();
    if (now - s->last_fft_ts < 0.04) { /* ~25 fps */
        return;
    }
    s->last_fft_ts = now;

    /* Abrir FIFO si no está abierto */
    if (s->fifo_fd < 0) {
        s->fifo_fd = open(s->fifo_path, O_RDONLY | O_NONBLOCK);
        if (s->fifo_fd < 0) {
            s->fifo_open = false;
            memset(s->latest_bars, 0, sizeof(s->latest_bars));
            return;
        }
        s->fifo_open = true;
    }

    /* Drenar todo el PCM disponible (con límite de seguridad) hacia el
     * buffer circular. Respeta límites de 4 bytes (frame estéreo S16_LE). */
    uint8_t buf[8192];
    size_t drained = 0;
    const size_t max_drain = 65536;
    bool got_data = false;

    while (drained < max_drain) {
        ssize_t r = read(s->fifo_fd, buf, sizeof(buf));
        if (r < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            /* Error: cerrar y reintentar */
            close(s->fifo_fd);
            s->fifo_fd = -1;
            s->fifo_open = false;
            s->partial_len = 0;
            s->ring_pos = 0;
            s->ring_filled = 0;
            memset(s->latest_bars, 0, sizeof(s->latest_bars));
            return;
        }
        if (r == 0) break; /* EOF temporal (sin escritor) */

        got_data = true;
        drained += (size_t)r;

        /* Decodificar frames estéreo S16_LE respetando límites de 4 bytes */
        for (ssize_t i = 0; i < r; i++) {
            s->partial[s->partial_len++] = buf[i];
            if (s->partial_len == 4) {
                int16_t ch_l = 0, ch_r = 0;
                memcpy(&ch_l, s->partial, sizeof(ch_l));
                memcpy(&ch_r, s->partial + 2, sizeof(ch_r));
                s->partial_len = 0;

                /* Mezcla mono normalizada a [-1.0, 1.0] */
                s->ring[s->ring_pos] = ((double)ch_l + (double)ch_r) * 0.5 / 32768.0;
                s->ring_pos = (s->ring_pos + 1) % FFT_SIZE;
                if (s->ring_filled < FFT_SIZE) s->ring_filled++;
            }
        }
    }

    if (!got_data || s->ring_filled < FFT_SIZE) {
        return;
    }

    /* Copiar en orden cronológico y aplicar ventana de Hann */
    double samples[FFT_SIZE];
    for (int i = 0; i < FFT_SIZE; i++) {
        samples[i] = s->ring[(s->ring_pos + i) % FFT_SIZE];
    }
    apply_hann_window(samples, FFT_SIZE);

    /* FFT */
    double real[FFT_SIZE], imag[FFT_SIZE];
    for (int i = 0; i < FFT_SIZE; i++) {
        real[i] = samples[i];
        imag[i] = 0.0;
    }
    fft_radix2(real, imag, FFT_SIZE);

    /* Calcular magnitudes (normalizadas para ventana de Hann) */
    double mag[FFT_SIZE / 2];
    for (int i = 0; i < FFT_SIZE / 2; i++) {
        mag[i] = sqrt(real[i] * real[i] + imag[i] * imag[i]) / (double)FFT_SIZE;
    }

    /* Bandas logarítmicas dinámicas (60 Hz - 16000 Hz) */
    double bin_width = 44100.0 / (double)FFT_SIZE;
    int nb = s->num_bars;
    if (nb < 1) nb = 1;
    if (nb > MAX_BARS) nb = MAX_BARS;

    const double f_min = 60.0;
    const double f_max = 16000.0;
    const double log_ratio = log(f_max / f_min);

    for (int b = 0; b < nb; b++) {
        double lo = f_min * exp(log_ratio * ((double)b / (double)nb));
        double hi = f_min * exp(log_ratio * ((double)(b + 1) / (double)nb));
        int start_bin = (int)floor(lo / bin_width);
        int end_bin = (int)ceil(hi / bin_width);
        if (start_bin < 1) start_bin = 1;
        if (end_bin > FFT_SIZE / 2) end_bin = FFT_SIZE / 2;
        if (end_bin <= start_bin) end_bin = start_bin + 1;

        double peak = 0.0;
        for (int i = start_bin; i < end_bin; i++) {
            if (mag[i] > peak) peak = mag[i];
        }

        /* Compensación suave de agudos + escala logarítmica en dB */
        double tilt = 1.0 + 0.15 * (double)b;
        double val = peak * s->gain * tilt;
        if (val < 1e-6) val = 1e-6;
        double db = 20.0 * log10(val);
        if (db < -60.0) db = -60.0;
        if (db > 0.0) db = 0.0;

        int target = (int)lround(((db + 60.0) / 60.0) * (double)s->ascii_max);
        if (target < 0) target = 0;
        if (target > s->ascii_max) target = s->ascii_max;
        if (target >= s->latest_bars[b]) {
            s->latest_bars[b] = target;
        } else {
            /* Caída suavizada: 75 % anterior + 25 % nuevo */
            s->latest_bars[b] = (s->latest_bars[b] * 3 + target) / 4;
        }

        if (s->debug)
            utils_log_msg("espectro debug: barra %d peak=%.6f val=%.4f db=%.1f target=%d bar=%d",
                          b, peak, val, db, target, s->latest_bars[b]);
    }
    if (s->debug) {
        char linea[256] = "espectro debug: barras=";
        size_t pos = strlen(linea);
        for (int b = 0; b < nb && b < MAX_BARS && pos < sizeof(linea) - 4; b++) {
            pos += snprintf(linea + pos, sizeof(linea) - pos, "%d ", s->latest_bars[b]);
        }
        utils_log_msg("%s", linea);
    }
}

void spectrum_snapshot(SpectrumAnalyzer *s, int *out_bars) {
    memcpy(out_bars, s->latest_bars,
           (size_t)s->num_bars * sizeof(int));
}
