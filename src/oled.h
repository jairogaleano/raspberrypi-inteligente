#ifndef OLED_H
#define OLED_H

#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "mpd.h"
#include "sys.h"

#define OLED_MAX_WIDTH 128
#define OLED_MAX_PAGES 8
#define GLYPH_CACHE_SLOTS 192

typedef enum {
    FONT_NORMAL = 0,
    FONT_BOLD,
    FONT_MEDIA,
    FONT_IP,
    FONT_GRANDE,
    FONT_BOLD_MEDIA,
    FONT_COUNT
} FontId;

typedef struct {
    bool used;
    uint32_t codepoint;
    int bitmap_left;
    int bitmap_top;
    int width;
    int rows;
    int pitch;
    unsigned pixel_mode;
    long advance_x;
    uint8_t *bitmap;
    size_t bitmap_cap;
} GlyphEntry;

typedef struct {
    int i2c_fd;
    int width;
    int height;
    int pages;
    uint8_t fb[1024];
    uint8_t last_fb[1024];
    bool has_last_fb;
    bool oled_powered;
    double override_until;

    /* FreeType */
    FT_Library ft;
    FT_Face faces[FONT_COUNT];
    bool ft_ok;
    GlyphEntry *glyphs[FONT_COUNT];
    GlyphEntry scratch;

    char mpd_scroll_text[MAX_STR_LEN];
    int mpd_scroll_width;
    int mpd_scroll_x;
    double mpd_scroll_last;
    bool mpd_scroll_done;
    double mpd_scroll_done_time;

    double peak_bars[OLED_MAX_WIDTH];
    double peak_last_ts;
} OLEDDisplay;

/* Inicializa la OLED y FreeType. */
void oled_init(OLEDDisplay *d, const AppConfig *cfg);

/* Apaga y libera recursos de la OLED. */
void oled_shutdown(OLEDDisplay *d);

/* Descarga el framebuffer si cambió (dirty flag). force lo descarga siempre. */
void oled_flush(OLEDDisplay *d, bool force);

/* Muestra un texto de override temporal en la OLED. */
void oled_show_override(OLEDDisplay *d, const char *tipo, const char *texto,
                        double duracion, bool persistente);

/* Páginas de información (reloj, red, sistema, uptime, discos, MPD). */
void oled_page_clock(OLEDDisplay *d, MPDController *mpd);
void oled_page_net(OLEDDisplay *d, MPDController *mpd);
void oled_page_system(OLEDDisplay *d, SysMetrics *sm, MPDController *mpd);
void oled_page_uptime(OLEDDisplay *d, SysMetrics *sm, MPDController *mpd);
void oled_page_disks(OLEDDisplay *d, const char *ssd_path, MPDController *mpd);
void oled_page_mpd(OLEDDisplay *d, MPDController *mpd, double sleep_scroll);
void oled_draw_info_page(OLEDDisplay *d, int idx, SysMetrics *sm,
                         MPDController *mpd, const AppConfig *cfg);

/* Menú y volumen. */
void oled_show_menu(OLEDDisplay *d, const AppConfig *cfg, int selected_idx);
void oled_show_volume(OLEDDisplay *d, int vol);
void oled_draw_bars(OLEDDisplay *d, const int *bars, int num_bars, int ascii_max);

/* Reinicia el scroll del texto MPD. */
void oled_reset_mpd_scroll(OLEDDisplay *d);

/* Enciende/apaga el panel OLED. */
void oled_power_on(OLEDDisplay *d);
void oled_power_off(OLEDDisplay *d);

#endif /* OLED_H */
