/* Pantalla OLED SSD1306 + FreeType2. */
#define _DEFAULT_SOURCE

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <linux/i2c-dev.h>

#include "config.h"
#include "mpd.h"
#include "oled.h"
#include "sys.h"
#include "utils.h"

/* ------------------------------------------------------------------------- */
/* Comandos SSD1306                                                          */
/* ------------------------------------------------------------------------- */

#define CMD_DISPLAY_OFF 0xAE
#define CMD_DISPLAY_ON 0xAF
#define CMD_SET_CONTRAST 0x81
#define CMD_DISPLAY_ALL_ON_RESUME 0xA4
#define CMD_NORMAL_DISPLAY 0xA6
#define CMD_SET_SEGMENT_REMAP 0xA1
#define CMD_SET_COM_SCAN_DIR 0xC8
#define CMD_SET_MULTIPLEX 0xA8
#define CMD_SET_DISPLAY_OFFSET 0xD3
#define CMD_SET_START_LINE 0x40
#define CMD_SET_CLOCK_DIV 0xD5
#define CMD_SET_CHARGE_PUMP 0x8D
#define CMD_SET_MEMORY_MODE 0x20
#define CMD_SET_COLUMN_ADDR 0x21
#define CMD_SET_PAGE_ADDR 0x22
#define CMD_SET_COM_PINS 0xDA
#define CMD_SET_PRECHARGE 0xD9
#define CMD_SET_VCOM_DETECT 0xDB

static int ssd1306_cmd(int fd, uint8_t cmd) {
    uint8_t pkt[2] = {0x00, cmd};
    return (write(fd, pkt, 2) == 2) ? 0 : -1;
}

static int ssd1306_cmds(int fd, const uint8_t *cmds, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (ssd1306_cmd(fd, cmds[i]) < 0) return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* UTF-8                                                                     */
/* ------------------------------------------------------------------------- */

static uint32_t utf8_next(const char **p) {
    const unsigned char *s = (const unsigned char *)(*p);
    if (!*s) return 0;
    uint32_t cp;
    if (s[0] < 0x80) {
        cp = s[0];
        *p += 1;
    } else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        *p += 2;
    } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) |
             ((uint32_t)(s[2] & 0x3F));
        *p += 3;
    } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *p += 4;
    } else {
        cp = '?';
        *p += 1;
    }
    return cp;
}

/* ------------------------------------------------------------------------- */
/* Framebuffer                                                               */
/* ------------------------------------------------------------------------- */

static void oled_clear_fb(OLEDDisplay *d) {
    memset(d->fb, 0, sizeof(d->fb));
}

static inline void oled_pixel(OLEDDisplay *d, int x, int y, bool on) {
    if (x < 0 || x >= d->width || y < 0 || y >= d->height) return;
    int idx = x + (y >> 3) * d->width;
    uint8_t mask = (uint8_t)(1U << (y & 7));
    if (on) d->fb[idx] |= mask;
    else d->fb[idx] &= (uint8_t)~mask;
}

static void oled_fill_rect(OLEDDisplay *d, int x, int y, int w, int h, bool on) {
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            oled_pixel(d, xx, yy, on);
        }
    }
}

static void oled_hline_color(OLEDDisplay *d, int x0, int x1, int y, bool on) {
    for (int x = x0; x <= x1; x++) oled_pixel(d, x, y, on);
}

static void oled_hline(OLEDDisplay *d, int x0, int x1, int y) {
    oled_hline_color(d, x0, x1, y, true);
}

static void oled_dotted_hline(OLEDDisplay *d, int x0, int x1, int y) {
    for (int x = x0; x <= x1; x += 2) oled_pixel(d, x, y, true);
}

static void oled_fill_round_rect(OLEDDisplay *d, int x, int y, int w, int h,
                                 int r, bool on) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) {
        oled_fill_rect(d, x, y, w, h, on);
        return;
    }
    for (int yy = 0; yy < h; yy++) {
        int inset = 0;
        if (yy == 0 || yy == h - 1) inset = (r >= 2) ? 2 : 1;
        else if (r >= 3 && (yy == 1 || yy == h - 2)) inset = 1;
        if (inset * 2 < w) {
            oled_hline_color(d, x + inset, x + w - 1 - inset, y + yy, on);
        }
    }
}

static void oled_draw_round_rect(OLEDDisplay *d, int x, int y, int w, int h,
                                 int r) {
    if (w <= 2 || h <= 2) return;
    int ins = (r >= 2) ? 2 : 1;
    oled_hline(d, x + ins, x + w - 1 - ins, y);
    oled_hline(d, x + ins, x + w - 1 - ins, y + h - 1);
    for (int yy = ins; yy < h - ins; yy++) {
        oled_pixel(d, x, y + yy, true);
        oled_pixel(d, x + w - 1, y + yy, true);
    }
    if (r >= 2) {
        oled_pixel(d, x + 1, y + 1, true);
        oled_pixel(d, x + w - 2, y + 1, true);
        oled_pixel(d, x + 1, y + h - 2, true);
        oled_pixel(d, x + w - 2, y + h - 2, true);
    }
}

static void oled_fill_triangle(OLEDDisplay *d, int x0, int y0, int x1, int y1,
                               int x2, int y2) {
    int minx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    int maxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    int miny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    int maxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    for (int y = miny; y <= maxy; y++) {
        for (int x = minx; x <= maxx; x++) {
            int e0 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
            int e1 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
            int e2 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
            if ((e0 >= 0 && e1 >= 0 && e2 >= 0) ||
                (e0 <= 0 && e1 <= 0 && e2 <= 0)) {
                oled_pixel(d, x, y, true);
            }
        }
    }
}

static void oled_draw_arc(OLEDDisplay *d, int cx, int cy, int r,
                          double deg_start, double deg_end) {
    const double pi = 3.14159265358979323846;
    for (double deg = deg_start; deg <= deg_end; deg += 4.0) {
        double rad = deg * pi / 180.0;
        int x = cx + (int)lround((double)r * cos(rad));
        int y = cy + (int)lround((double)r * sin(rad));
        oled_pixel(d, x, y, true);
    }
}

/* ------------------------------------------------------------------------- */
/* Fuente bitmap 5x7 (fallback)                                              */
/* ------------------------------------------------------------------------- */

static const uint8_t FONT5X7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00}, {0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06}, {0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40}, {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00},
    {0x7F,0x10,0x28,0x44,0x00}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,0x08},
    {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x7F,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00}, {0x08,0x04,0x08,0x10,0x08}
};

static int fallback_font_scale(FontId fid) {
    return (fid == FONT_GRANDE || fid == FONT_IP) ? 2 : 1;
}

/* ------------------------------------------------------------------------- */
/* Caché de glifos FreeType                                                  */
/* ------------------------------------------------------------------------- */

static void glyph_cache_free(OLEDDisplay *d) {
    for (int i = 0; i < FONT_COUNT; i++) {
        if (!d->glyphs[i]) continue;
        for (int j = 0; j < GLYPH_CACHE_SLOTS; j++) free(d->glyphs[i][j].bitmap);
        free(d->glyphs[i]);
        d->glyphs[i] = NULL;
    }
    free(d->scratch.bitmap);
    d->scratch.bitmap = NULL;
    d->scratch.bitmap_cap = 0;
    d->scratch.used = false;
}

static GlyphEntry *glyph_get(OLEDDisplay *d, FontId fid, uint32_t cp) {
    if (!d->ft_ok || !d->faces[fid]) return NULL;

    if (!d->glyphs[fid]) {
        d->glyphs[fid] = calloc(GLYPH_CACHE_SLOTS, sizeof(GlyphEntry));
    }

    GlyphEntry *slot = NULL;
    if (d->glyphs[fid]) {
        const unsigned h = (unsigned)((cp * 2654435761u) % GLYPH_CACHE_SLOTS);
        for (unsigned i = 0; i < GLYPH_CACHE_SLOTS; i++) {
            GlyphEntry *e = &d->glyphs[fid][(h + i) % GLYPH_CACHE_SLOTS];
            if (!e->used) {
                slot = e;
                break;
            }
            if (e->codepoint == cp) return e;
        }
    }
    if (!slot) slot = &d->scratch;

    FT_Face face = d->faces[fid];
    if (FT_Load_Char(face, cp, FT_LOAD_RENDER) != 0) return NULL;
    FT_GlyphSlot g = face->glyph;
    FT_Bitmap *bm = &g->bitmap;

    const size_t need = (bm->rows > 0 && bm->pitch > 0)
                            ? (size_t)bm->rows * (size_t)bm->pitch
                            : 1;
    if (slot->bitmap_cap < need) {
        uint8_t *nb = realloc(slot->bitmap, need);
        if (!nb) return NULL;
        slot->bitmap = nb;
        slot->bitmap_cap = need;
    }
    if (bm->buffer && need > 1) {
        memcpy(slot->bitmap, bm->buffer, (size_t)bm->rows * (size_t)bm->pitch);
    } else {
        slot->bitmap[0] = 0;
    }

    slot->used = true;
    slot->codepoint = cp;
    slot->bitmap_left = g->bitmap_left;
    slot->bitmap_top = g->bitmap_top;
    slot->width = (int)bm->width;
    slot->rows = (int)bm->rows;
    slot->pitch = (int)bm->pitch;
    slot->pixel_mode = (unsigned)bm->pixel_mode;
    slot->advance_x = (long)g->advance.x;
    return slot;
}

static int oled_text_width(OLEDDisplay *d, FontId fid, const char *text) {
    if (!d->ft_ok || !d->faces[fid]) {
        int scale = fallback_font_scale(fid);
        int chars = 0;
        const char *p = text;
        while (*p) {
            utf8_next(&p);
            chars++;
        }
        return chars * 6 * scale;
    }
    int width = 0;
    const char *p = text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        GlyphEntry *gl = glyph_get(d, fid, cp);
        if (gl) width += (int)(gl->advance_x >> 6);
    }
    return width;
}

static int oled_micro_width(const char *text) {
    int chars = 0;
    const char *p = text;
    while (*p) {
        utf8_next(&p);
        chars++;
    }
    return chars > 0 ? (chars * 6 - 1) : 0;
}

static void oled_draw_micro_text(OLEDDisplay *d, int x, int y, const char *text,
                                 bool on) {
    int pen_x = x;
    const char *p = text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == 0xB0) cp = '*';
        else if (cp == 0x25B2) cp = '^';
        else if (cp == 0x25BC) cp = 'v';
        else if (cp == 0xE1 || cp == 0xC1) cp = 'A';
        else if (cp == 0xE9 || cp == 0xC9) cp = 'E';
        else if (cp == 0xED || cp == 0xCD) cp = 'I';
        else if (cp == 0xF3 || cp == 0xD3) cp = 'O';
        else if (cp == 0xFA || cp == 0xDA) cp = 'U';
        else if (cp == 0xF1 || cp == 0xD1) cp = 'N';
        if (cp < 32 || cp > 126) cp = '?';
        const uint8_t *glyph = FONT5X7[cp - 32];
        for (int col = 0; col < 5; col++) {
            uint8_t bits = glyph[col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1U << row)) {
                    oled_pixel(d, pen_x + col, y + row, on);
                }
            }
        }
        pen_x += 6;
    }
}

static void oled_draw_text_fallback(OLEDDisplay *d, FontId fid, int x, int y,
                                    const char *text, bool on) {
    int scale = fallback_font_scale(fid);
    int pen_x = x;
    const char *p = text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp < 32 || cp > 126) cp = '?';
        const uint8_t *glyph = FONT5X7[cp - 32];
        for (int col = 0; col < 5; col++) {
            uint8_t bits = glyph[col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1U << row)) {
                    oled_fill_rect(d, pen_x + col * scale, y + row * scale,
                                   scale, scale, on);
                }
            }
        }
        pen_x += 6 * scale;
    }
}

static void oled_draw_text_color(OLEDDisplay *d, FontId fid, int x, int y,
                                 const char *text, bool on) {
    if (!d->ft_ok || !d->faces[fid]) {
        oled_draw_text_fallback(d, fid, x, y, text, on);
        return;
    }
    int ascender = 0;
    if (d->ft_ok && d->faces[fid]) {
        ascender = (int)(d->faces[fid]->size->metrics.ascender >> 6);
    }
    int baseline_y = y + ascender;
    int pen_x = x;
    const char *p = text;

    while (*p) {
        uint32_t cp = utf8_next(&p);
        GlyphEntry *gl = glyph_get(d, fid, cp);
        if (!gl) continue;
        int gx = pen_x + gl->bitmap_left;
        int gy = baseline_y - gl->bitmap_top;

        if (gl->pixel_mode == FT_PIXEL_MODE_GRAY) {
            for (int r = 0; r < gl->rows; r++) {
                const uint8_t *row = gl->bitmap + (size_t)r * (size_t)gl->pitch;
                for (int c = 0; c < gl->width; c++) {
                    if (row[c] >= 110) {
                        oled_pixel(d, gx + c, gy + r, on);
                    }
                }
            }
        } else if (gl->pixel_mode == FT_PIXEL_MODE_MONO) {
            for (int r = 0; r < gl->rows; r++) {
                const uint8_t *row = gl->bitmap + (size_t)r * (size_t)gl->pitch;
                for (int c = 0; c < gl->width; c++) {
                    if (row[c >> 3] & (0x80 >> (c & 7))) {
                        oled_pixel(d, gx + c, gy + r, on);
                    }
                }
            }
        }
        pen_x += (int)(gl->advance_x >> 6);
    }
}

static void oled_draw_text(OLEDDisplay *d, FontId fid, int x, int y,
                           const char *text) {
    oled_draw_text_color(d, fid, x, y, text, true);
}

static void oled_truncate(OLEDDisplay *d, FontId fid, const char *src, char *dst,
                          size_t dst_sz, int max_w) {
    snprintf(dst, dst_sz, "%s", src);
    if (oled_text_width(d, fid, dst) <= max_w) return;

    size_t len = strlen(dst);
    while (len > 0) {
        do {
            len--;
        } while (len > 0 && ((unsigned char)dst[len] & 0xC0) == 0x80);
        dst[len] = '\0';
        char tmp[MAX_STR_LEN + 4];
        snprintf(tmp, sizeof(tmp), "%.250s...", dst);
        if (oled_text_width(d, fid, tmp) <= max_w) {
            snprintf(dst, dst_sz, "%.255s", tmp);
            return;
        }
    }
    dst[0] = '\0';
}

/* ------------------------------------------------------------------------- */
/* I2C / inicialización                                                      */
/* ------------------------------------------------------------------------- */

void oled_flush(OLEDDisplay *d, bool force) {
    if (d->i2c_fd < 0) return;
    if (d->width <= 0 || d->width > OLED_MAX_WIDTH || d->pages <= 0) return;

    const size_t fb_len = (size_t)d->width * (size_t)d->pages;
    if (!force && d->has_last_fb &&
        memcmp(d->fb, d->last_fb, fb_len) == 0) {
        return;
    }
    const uint8_t addr_cmds[] = {
        0x21, 0x00, (uint8_t)(d->width - 1),
        0x22, 0x00, (uint8_t)(d->pages - 1)
    };
    if (ssd1306_cmds(d->i2c_fd, addr_cmds, sizeof(addr_cmds)) < 0) return;

    uint8_t pkt[OLED_MAX_WIDTH + 1];
    pkt[0] = 0x40;
    for (int page = 0; page < d->pages; page++) {
        memcpy(pkt + 1, d->fb + (size_t)page * (size_t)d->width,
               (size_t)d->width);
        if (write(d->i2c_fd, pkt, (size_t)d->width + 1) !=
            (ssize_t)(size_t)d->width + 1) {
            return;
        }
    }
    memcpy(d->last_fb, d->fb, fb_len);
    d->has_last_fb = true;
}

void oled_init(OLEDDisplay *d, const AppConfig *cfg) {
    memset(d, 0, sizeof(*d));
    d->i2c_fd = -1;
    d->width = cfg->oled_width;
    d->height = cfg->oled_height;
    d->pages = cfg->oled_height / 8;

    char dev[32];
    snprintf(dev, sizeof(dev), "/dev/i2c-%d", cfg->oled_bus);
    d->i2c_fd = open(dev, O_RDWR);
    if (d->i2c_fd < 0) {
        utils_log_msg(
            "WARN: no se pudo abrir %s: %s%s (modo sin OLED)", dev,
            strerror(errno),
            errno == EACCES ? " [revisa grupo 'i2c']" : "");
    } else if (ioctl(d->i2c_fd, I2C_SLAVE, cfg->oled_addr) < 0) {
        utils_log_msg("WARN: ioctl I2C_SLAVE 0x%02X falló: %s", cfg->oled_addr,
                      strerror(errno));
        close(d->i2c_fd);
        d->i2c_fd = -1;
    } else {
        const uint8_t mux_ratio = (uint8_t)(d->height - 1);
        const uint8_t com_pins = (d->height == 32) ? 0x02 : 0x12;
        const uint8_t init_seq[] = {
            0xAE, 0xD5, 0x80, 0xA8, mux_ratio, 0xD3, 0x00, 0x40,
            0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, com_pins,
            0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6,
            0x2E, 0xAF
        };
        if (ssd1306_cmds(d->i2c_fd, init_seq, sizeof(init_seq)) < 0) {
            utils_log_msg("ERROR inicializando OLED SSD1306");
            close(d->i2c_fd);
            d->i2c_fd = -1;
        } else {
            oled_clear_fb(d);
            oled_flush(d, true);
            d->oled_powered = true;
            utils_log_msg("OLED SSD1306 inicializado en 0x%02X (%s)",
                          cfg->oled_addr, dev);
        }
    }

    if (FT_Init_FreeType(&d->ft) == 0) {
        const char *normal_candidates[] = {
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
            "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
            NULL
        };
        const char *bold_candidates[] = {
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
            "/usr/share/fonts/truetype/freefont/FreeSansBold.ttf",
            NULL
        };
        const char *normal_ttf = NULL;
        const char *bold_ttf = NULL;
        for (int i = 0; normal_candidates[i]; i++) {
            if (access(normal_candidates[i], R_OK) == 0) {
                normal_ttf = normal_candidates[i];
                break;
            }
        }
        for (int i = 0; bold_candidates[i]; i++) {
            if (access(bold_candidates[i], R_OK) == 0) {
                bold_ttf = bold_candidates[i];
                break;
            }
        }
        if (!bold_ttf) bold_ttf = normal_ttf;

        struct { FontId id; const char *path; FT_UInt px; } specs[FONT_COUNT] = {
            {FONT_NORMAL, normal_ttf, 11},
            {FONT_BOLD, bold_ttf, 12},
            {FONT_MEDIA, normal_ttf, 15},
            {FONT_IP, bold_ttf, 16},
            {FONT_GRANDE, bold_ttf, 24},
            {FONT_BOLD_MEDIA, bold_ttf, 15},
        };
        d->ft_ok = (normal_ttf != NULL || bold_ttf != NULL);
        if (!d->ft_ok) {
            utils_log_msg("WARN: fuentes TrueType no encontradas; usando fuente "
                          "bitmap integrada 5x7");
            FT_Done_FreeType(d->ft);
            d->ft = NULL;
        } else {
            for (int i = 0; i < FONT_COUNT; i++) {
                if (specs[i].path &&
                    FT_New_Face(d->ft, specs[i].path, 0,
                                &d->faces[specs[i].id]) == 0) {
                    FT_Set_Pixel_Sizes(d->faces[specs[i].id], 0, specs[i].px);
                } else {
                    d->faces[specs[i].id] = NULL;
                }
            }
        }
    } else {
        utils_log_msg("WARN: FreeType2 no inicializó; usando fuente bitmap "
                      "integrada 5x7");
    }
}

void oled_shutdown(OLEDDisplay *d) {
    if (d->i2c_fd >= 0) {
        oled_clear_fb(d);
        oled_flush(d, true);
        ssd1306_cmd(d->i2c_fd, CMD_DISPLAY_OFF);
        close(d->i2c_fd);
        d->i2c_fd = -1;
    }
    if (d->ft_ok) {
        for (int i = 0; i < FONT_COUNT; i++) {
            if (d->faces[i]) FT_Done_Face(d->faces[i]);
        }
        FT_Done_FreeType(d->ft);
        d->ft_ok = false;
    }
    glyph_cache_free(d);
}

/* ------------------------------------------------------------------------- */
/* Iconos                                                                    */
/* ------------------------------------------------------------------------- */

static void oled_draw_icon(OLEDDisplay *d, const char *tipo, int cx, int cy,
                           int size) {
    int h = size / 2;
    if (strcmp(tipo, "play") == 0) {
        oled_fill_triangle(d, cx - h + 2, cy - h, cx - h + 2, cy + h, cx + h,
                           cy);
    } else if (strcmp(tipo, "pausa") == 0) {
        int w = (size / 4 > 3) ? (size / 4) : 3;
        oled_fill_rect(d, cx - h + 1, cy - h, w, size + 1, true);
        oled_fill_rect(d, cx + h - w, cy - h, w, size + 1, true);
    } else if (strcmp(tipo, "siguiente") == 0) {
        oled_fill_triangle(d, cx - h, cy - h + 1, cx - h, cy + h - 1, cx, cy);
        oled_fill_triangle(d, cx, cy - h + 1, cx, cy + h - 1, cx + h, cy);
    } else if (strcmp(tipo, "anterior") == 0) {
        oled_fill_triangle(d, cx, cy - h + 1, cx, cy + h - 1, cx - h, cy);
        oled_fill_triangle(d, cx + h, cy - h + 1, cx + h, cy + h - 1, cx, cy);
    } else if (strcmp(tipo, "menu") == 0) {
        for (int dy = -4; dy <= 4; dy += 4) {
            oled_fill_rect(d, cx - h, cy + dy - 1, size + 1, 3, true);
        }
    } else if (strcmp(tipo, "volumen") == 0) {
        oled_fill_rect(d, cx - h, cy - 3, h - 1, 7, true);
        oled_fill_triangle(d, cx - 2, cy - 3, cx + 3, cy - h, cx + 3, cy + h);
        oled_fill_triangle(d, cx - 2, cy - 3, cx + 3, cy + h, cx - 2, cy + 3);
        oled_draw_arc(d, cx + 2, cy, 5, -55.0, 55.0);
        oled_draw_arc(d, cx + 2, cy, 9, -55.0, 55.0);
    } else if (strcmp(tipo, "cargando") == 0) {
        oled_draw_arc(d, cx, cy, h, 30.0, 310.0);
        oled_fill_triangle(d, cx + h - 3, cy - 3, cx + h + 2, cy - 1,
                           cx + h - 1, cy + 3);
    } else if (strcmp(tipo, "opcion") == 0) {
        oled_fill_triangle(d, cx, cy - h, cx + h, cy, cx - h, cy);
        oled_fill_triangle(d, cx, cy + h, cx + h, cy, cx - h, cy);
    } else if (strcmp(tipo, "stop") == 0) {
        oled_fill_rect(d, cx - h + 2, cy - h + 2, size - 3, size - 3, true);
    }
}

/* ------------------------------------------------------------------------- */
/* Overlay temporal                                                          */
/* ------------------------------------------------------------------------- */

/* Dibuja texto multilínea con ajuste de palabras (hasta 4 líneas de FONT_NORMAL)
 * dentro de un marco redondeado para respuestas del asistente. */
static void oled_draw_wrapped_lines(OLEDDisplay *d, const char *texto) {
    const int max_lines = 4;
    const int x0 = 6;
    const int max_w = d->width - 12;
    const int line_y[4] = {6, 19, 32, 45};

    oled_draw_round_rect(d, 2, 2, d->width - 4, d->height - 4, 3);

    const char *p = texto;
    for (int ln = 0; ln < max_lines && *p; ln++) {
        while (*p == ' ') p++;
        if (!*p) break;

        if (ln == max_lines - 1) {
            char rem[MAX_STR_LEN];
            size_t r = 0;
            while (p[r] && r + 1 < sizeof(rem)) {
                rem[r] = (p[r] == '\n' || p[r] == '\r') ? ' ' : p[r];
                r++;
            }
            rem[r] = '\0';
            char fit[MAX_STR_LEN];
            oled_truncate(d, FONT_NORMAL, rem, fit, sizeof(fit), max_w);
            oled_draw_text(d, FONT_NORMAL, x0, line_y[ln], fit);
            break;
        }

        char line[MAX_STR_LEN];
        size_t len = 0;
        size_t last_space_len = 0;
        const char *last_space_p = NULL;
        const char *cur = p;

        while (*cur && *cur != '\n' && *cur != '\r' && len + 4 < sizeof(line)) {
            /* Avanzar un codepoint UTF-8 completo */
            size_t clen = 1;
            unsigned char c = (unsigned char)*cur;
            if ((c & 0xE0) == 0xC0 && cur[1]) clen = 2;
            else if ((c & 0xF0) == 0xE0 && cur[1] && cur[2]) clen = 3;
            else if ((c & 0xF8) == 0xF0 && cur[1] && cur[2] && cur[3]) clen = 4;

            if (len + clen >= sizeof(line)) break;
            memcpy(line + len, cur, clen);
            line[len + clen] = '\0';

            if (oled_text_width(d, FONT_NORMAL, line) > max_w) {
                line[len] = '\0';
                break;
            }
            len += clen;
            if (*cur == ' ') {
                last_space_len = len - 1;
                last_space_p = cur + 1;
            }
            cur += clen;
        }

        if (*cur == '\n' || *cur == '\r') {
            line[len] = '\0';
            p = cur + 1;
        } else if (*cur && last_space_p) {
            line[last_space_len] = '\0';
            p = last_space_p;
        } else {
            line[len] = '\0';
            p = cur;
        }
        oled_draw_text(d, FONT_NORMAL, x0, line_y[ln], line);
    }
}

void oled_show_override(OLEDDisplay *d, const char *tipo, const char *texto,
                        double duracion, bool persistente) {
    d->override_until = persistente ? 1e18 : (utils_now_sec() + duracion);
    if (d->i2c_fd < 0) return;

    oled_clear_fb(d);

    if ((strcmp(tipo, "info") == 0 || strcmp(tipo, "voz") == 0) &&
        oled_text_width(d, FONT_NORMAL, texto) > d->width - 18) {
        oled_draw_wrapped_lines(d, texto);
        oled_flush(d, false);
        return;
    }

    oled_draw_round_rect(d, 4, 3, d->width - 8, d->height - 6, 3);
    oled_draw_icon(d, tipo, d->width / 2, 21, 16);

    FontId fid = FONT_BOLD_MEDIA;
    if (oled_text_width(d, fid, texto) > d->width - 18) fid = FONT_BOLD;
    if (oled_text_width(d, fid, texto) > d->width - 18) fid = FONT_NORMAL;

    char fit[MAX_STR_LEN];
    oled_truncate(d, fid, texto, fit, sizeof(fit), d->width - 16);
    int w = oled_text_width(d, fid, fit);
    int x = (d->width - w) / 2;
    if (x < 8) x = 8;
    oled_draw_text(d, fid, x, 37, fit);
    oled_flush(d, false);
}

/* ------------------------------------------------------------------------- */
/* Cabecera de página                                                        */
/* ------------------------------------------------------------------------- */

static void oled_header_modern(OLEDDisplay *d, const char *titulo, int page_idx,
                               int total_pages, bool playing) {
    char fit[64];
    int max_tag_w =
        (total_pages > 0) ? 74 : (d->width - 14);
    oled_truncate(d, FONT_NORMAL, titulo, fit, sizeof(fit), max_tag_w);
    int tw = oled_text_width(d, FONT_NORMAL, fit);
    int pill_w = tw + 8;
    if (pill_w < 24) pill_w = 24;
    oled_draw_text_color(d, FONT_NORMAL, 6, 1, fit, true);

    if (playing) {
        oled_draw_icon(d, "play", 86, 6, 6);
    }

    if (total_pages > 0) {
        int start_x = d->width - total_pages * 5 - 2;
        for (int i = 0; i < total_pages; i++) {
            int cx = start_x + i * 5;
            if (i == page_idx) {
                oled_fill_round_rect(d, cx, 5, 4, 4, 1, true);
            } else {
                oled_fill_rect(d, cx + 1, 6, 2, 2, true);
            }
        }
    }
    oled_dotted_hline(d, 2, d->width - 3, 14);
}

/* ------------------------------------------------------------------------- */
/* Barra de progreso                                                         */
/* ------------------------------------------------------------------------- */

static void oled_progress_bar(OLEDDisplay *d, int x, int y, int w, int h,
                              double pct) {
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    oled_draw_round_rect(d, x, y, w, h, 2);
    int inner_max = w - 4;
    if (inner_max < 1) return;
    int fill = (int)lround((double)inner_max * pct / 100.0);
    if (fill > 0) {
        oled_fill_rect(d, x + 2, y + 2, fill, h - 4, true);
    }
}

/* ------------------------------------------------------------------------- */
/* Páginas de información                                                    */
/* ------------------------------------------------------------------------- */

void oled_page_clock(OLEDDisplay *d, MPDController *mpd) {
    time_t t = time(NULL);
    struct tm tm_now;
    localtime_r(&t, &tm_now);

    char fecha[32], hm[16], sec[8];
    strftime(fecha, sizeof(fecha), "%d/%m/%Y", &tm_now);
    strftime(hm, sizeof(hm), "%H:%M", &tm_now);
    strftime(sec, sizeof(sec), ":%S", &tm_now);

    char icon[16];
    bool playing = mpd_get_state(mpd, false, NULL, 0, NULL, 0, icon, sizeof(icon),
                                 NULL, NULL);
    oled_header_modern(d, fecha, 0, 6, playing);

    int w_hm = oled_text_width(d, FONT_GRANDE, hm);
    int w_sec = oled_text_width(d, FONT_MEDIA, sec);
    int total_w = w_hm + w_sec + 2;
    int x = (d->width - total_w) / 2;
    if (x < 2) x = 2;
    oled_draw_text(d, FONT_GRANDE, x, 19, hm);
    oled_draw_text(d, FONT_MEDIA, x + w_hm + 2, 26, sec);

    oled_dotted_hline(d, 2, d->width - 3, 50);
    static const char *dias[7] = {"DOM", "LUN", "MAR", "MIE", "JUE", "VIE", "SAB"};
    int wday = (tm_now.tm_wday >= 0 && tm_now.tm_wday < 7) ? tm_now.tm_wday : 0;
    oled_draw_micro_text(d, 3, 54, dias[wday], true);

    const char *st =
        playing ? "MPD: PLAY"
                : (strcmp(icon, "pausa") == 0 ? "MPD: PAUSA" : "MPD: STOP");
    int sw = oled_micro_width(st);
    oled_draw_micro_text(d, d->width - sw - 3, 54, st, true);
}

void oled_page_net(OLEDDisplay *d, MPDController *mpd) {
    char tipo[64], ip[64];
    net_get_type(tipo, sizeof(tipo));
    net_get_ip(ip, sizeof(ip));

    bool playing = mpd_is_playing(mpd, false);
    oled_header_modern(d, "RED", 1, 6, playing);

    oled_draw_round_rect(d, 2, 18, d->width - 4, 28, 3);
    FontId fid = FONT_IP;
    if (oled_text_width(d, fid, ip) > d->width - 14) fid = FONT_BOLD;
    int x = (d->width - oled_text_width(d, fid, ip)) / 2;
    if (x < 6) x = 6;
    oled_draw_text(d, fid, x, 24, ip);

    oled_dotted_hline(d, 2, d->width - 3, 50);
    char iface_up[32];
    snprintf(iface_up, sizeof(iface_up), "%.20s", tipo);
    for (int i = 0; iface_up[i]; i++) iface_up[i] = (char)toupper((unsigned char)iface_up[i]);
    oled_draw_micro_text(d, 3, 54, iface_up, true);

    const char *link_txt = (strcmp(ip, "Sin red") == 0) ? "DESCONECTADO" : "EN LINEA";
    int lw = oled_micro_width(link_txt);
    oled_draw_micro_text(d, d->width - lw - 3, 54, link_txt, true);
}

void oled_page_system(OLEDDisplay *d, SysMetrics *sm, MPDController *mpd) {
    bool playing = mpd_is_playing(mpd, false);
    oled_header_modern(d, "SISTEMA", 2, 6, playing);

    double cpu = sys_cpu_percent(sm);
    double ram = sys_ram_percent();
    double sd = sys_disk_percent("/");
    double temp = sys_cpu_temp();

    char buf[32];
    snprintf(buf, sizeof(buf), "CPU %3.0f%%", cpu);
    oled_draw_micro_text(d, 3, 19, buf, true);
    oled_progress_bar(d, 56, 18, 70, 8, cpu);

    snprintf(buf, sizeof(buf), "RAM %3.0f%%", ram);
    oled_draw_micro_text(d, 3, 30, buf, true);
    oled_progress_bar(d, 56, 29, 70, 8, ram);

    snprintf(buf, sizeof(buf), "SD  %3.0f%%", sd);
    oled_draw_micro_text(d, 3, 41, buf, true);
    oled_progress_bar(d, 56, 40, 70, 8, sd);

    oled_dotted_hline(d, 2, d->width - 3, 51);
    snprintf(buf, sizeof(buf), "TEMP %.1fC", temp);
    oled_draw_micro_text(d, 3, 55, buf, true);
    const char *arch = "ARM64 1GB";
    oled_draw_micro_text(d, d->width - oled_micro_width(arch) - 3, 55, arch, true);
}

void oled_page_uptime(OLEDDisplay *d, SysMetrics *sm, MPDController *mpd) {
    bool playing = mpd_is_playing(mpd, false);
    oled_header_modern(d, "UPTIME", 3, 6, playing);

    char texto[48] = "N/D";
    FILE *f = fopen("/proc/uptime", "r");
    if (f) {
        double segs = 0.0;
        if (fscanf(f, "%lf", &segs) == 1) {
            long total = (long)segs;
            long dias = total / 86400;
            long horas = (total % 86400) / 3600;
            long mins = (total % 3600) / 60;
            if (dias > 0)
                snprintf(texto, sizeof(texto), "%ldd %ldh %ldm", dias, horas, mins);
            else
                snprintf(texto, sizeof(texto), "%ldh %ldm", horas, mins);
        }
        fclose(f);
    }

    oled_draw_round_rect(d, 2, 18, d->width - 4, 28, 3);
    FontId fid = FONT_GRANDE;
    if (oled_text_width(d, fid, texto) > d->width - 14) fid = FONT_IP;
    if (oled_text_width(d, fid, texto) > d->width - 14) fid = FONT_BOLD;
    int x = (d->width - oled_text_width(d, fid, texto)) / 2;
    if (x < 6) x = 6;
    oled_draw_text(d, fid, x, 20, texto);

    oled_dotted_hline(d, 2, d->width - 3, 50);
    char left[24], right[24];
    snprintf(left, sizeof(left), "CPU %.0f%%", sys_cpu_percent(sm));
    snprintf(right, sizeof(right), "TEMP %.1fC", sys_cpu_temp());
    oled_draw_micro_text(d, 3, 54, left, true);
    oled_draw_micro_text(d, d->width - oled_micro_width(right) - 3, 54, right, true);
}

void oled_page_disks(OLEDDisplay *d, const char *ssd_path,
                     MPDController *mpd) {
    bool playing = mpd_is_playing(mpd, false);
    oled_header_modern(d, "DISCOS", 4, 6, playing);

    double uso_sd = sys_disk_percent("/");
    char pct[16];
    oled_draw_micro_text(d, 3, 18, "SD /", true);
    snprintf(pct, sizeof(pct), "%.0f%%", uso_sd);
    oled_draw_micro_text(d, d->width - oled_micro_width(pct) - 3, 18, pct, true);
    oled_progress_bar(d, 2, 27, d->width - 4, 8, uso_sd);

    oled_draw_micro_text(d, 3, 40, "SSD", true);
    if (sys_is_mountpoint(ssd_path)) {
        double uso_ssd = sys_disk_percent(ssd_path);
        snprintf(pct, sizeof(pct), "%.0f%%", uso_ssd);
        oled_draw_micro_text(d, d->width - oled_micro_width(pct) - 3, 40, pct, true);
        oled_progress_bar(d, 2, 49, d->width - 4, 8, uso_ssd);
    } else {
        const char *st = "NO MONTADO";
        oled_draw_micro_text(d, d->width - oled_micro_width(st) - 3, 40, st, true);
        oled_draw_round_rect(d, 2, 49, d->width - 4, 8, 2);
        const char *msg = "SIN UNIDAD";
        oled_draw_micro_text(d, (d->width - oled_micro_width(msg)) / 2, 50, msg, true);
    }
}

void oled_page_mpd(OLEDDisplay *d, MPDController *mpd, double sleep_scroll) {
    char titulo[MAX_STR_LEN], artista[MAX_STR_LEN], icon[16];
    bool playing = mpd_get_state(mpd, false, titulo, sizeof(titulo), artista,
                                 sizeof(artista), icon, sizeof(icon), NULL, NULL);
    oled_header_modern(d, "MPD", 5, 6, playing);

    int vol = mpd_get_cached_volume(mpd);

    if (!titulo[0] && !artista[0]) {
        oled_draw_round_rect(d, 2, 18, d->width - 4, 28, 3);
        const char *idle_txt = "Sin reproduccion";
        int ix = (d->width - oled_text_width(d, FONT_NORMAL, idle_txt)) / 2;
        oled_draw_text(d, FONT_NORMAL, ix, 26, idle_txt);
        oled_dotted_hline(d, 2, d->width - 3, 50);
        oled_draw_micro_text(d, 3, 54, "N:PLAY/MENU", true);
        if (vol >= 0) {
            char vtxt[16];
            snprintf(vtxt, sizeof(vtxt), "VOL %d%%", vol);
            oled_draw_micro_text(d, d->width - oled_micro_width(vtxt) - 3, 54, vtxt, true);
        }
        return;
    }

    const char *art_src = artista[0] ? artista : "Desconocido";
    const char *tit_src = titulo[0] ? titulo : "Sin titulo";

    char art_fit[MAX_STR_LEN];
    oled_truncate(d, FONT_NORMAL, art_src, art_fit, sizeof(art_fit),
                  d->width - 6);
    oled_draw_text(d, FONT_NORMAL, 3, 17, art_fit);

    int tw = oled_text_width(d, FONT_BOLD_MEDIA, tit_src);
    double now = utils_now_sec();
    if (strcmp(tit_src, d->mpd_scroll_text) != 0) {
        snprintf(d->mpd_scroll_text, sizeof(d->mpd_scroll_text), "%s", tit_src);
        d->mpd_scroll_width = tw;
        d->mpd_scroll_x = 3;
        d->mpd_scroll_last = now;
        d->mpd_scroll_done = false;
        d->mpd_scroll_done_time = 0.0;
    }

    if (tw > d->width - 6) {
        if (!d->mpd_scroll_done && (now - d->mpd_scroll_last) >= sleep_scroll) {
            d->mpd_scroll_x -= 3;
            d->mpd_scroll_last = now;
        }
        if (!d->mpd_scroll_done && (d->mpd_scroll_x + d->mpd_scroll_width) <= (d->width - 4)) {
            d->mpd_scroll_done = true;
            d->mpd_scroll_done_time = now;
        }
        if (d->mpd_scroll_done && (now - d->mpd_scroll_done_time) >= 1.0) {
            d->mpd_scroll_x = 3;
            d->mpd_scroll_done = false;
            d->mpd_scroll_done_time = 0.0;
            d->mpd_scroll_last = now;
        }
    }

    oled_draw_text(d, FONT_BOLD_MEDIA, d->mpd_scroll_x, 30, tit_src);

    oled_dotted_hline(d, 2, d->width - 3, 50);
    const char *st =
        playing ? "PLAY"
                : (strcmp(icon, "pausa") == 0 ? "PAUSA" : "STOP");
    oled_draw_micro_text(d, 3, 54, st, true);
    if (vol >= 0) {
        char vtxt[16];
        snprintf(vtxt, sizeof(vtxt), "VOL %d%%", vol);
        oled_draw_micro_text(d, d->width - oled_micro_width(vtxt) - 3, 54, vtxt, true);
    }
}

void oled_draw_info_page(OLEDDisplay *d, int idx, SysMetrics *sm,
                         MPDController *mpd, const AppConfig *cfg) {
    if (d->i2c_fd < 0) return;
    oled_clear_fb(d);
    switch (idx % 6) {
        case 0: oled_page_clock(d, mpd); break;
        case 1: oled_page_net(d, mpd); break;
        case 2: oled_page_system(d, sm, mpd); break;
        case 3: oled_page_uptime(d, sm, mpd); break;
        case 4: oled_page_disks(d, cfg->ui_ssd_mount_path, mpd); break;
        case 5: oled_page_mpd(d, mpd, cfg->ui_sleep_mpd_scroll); break;
    }
    oled_flush(d, false);
}

/* ------------------------------------------------------------------------- */
/* Menú y volumen                                                            */
/* ------------------------------------------------------------------------- */

void oled_show_menu(OLEDDisplay *d, const AppConfig *cfg, int selected_idx) {
    d->override_until = 1e18;
    if (d->i2c_fd < 0) return;

    oled_clear_fb(d);
    oled_header_modern(d, "MENÚ", -1, 0, false);

    char count_txt[16];
    snprintf(count_txt, sizeof(count_txt), "%d/%d", selected_idx + 1,
             cfg->menu_count);
    int cw = oled_micro_width(count_txt);
    oled_draw_micro_text(d, d->width - cw - 3, 4, count_txt, true);

    int visible = (cfg->menu_count < 3) ? cfg->menu_count : 3;
    int start = 0;
    if (cfg->menu_count > 3) {
        start = selected_idx - 1;
        if (start < 0) start = 0;
        if (start > cfg->menu_count - 3) start = cfg->menu_count - 3;
    }

    for (int row = 0; row < visible; row++) {
        int idx = start + row;
        int y = 16 + row * 12;
        bool active = (idx == selected_idx);
        char label[72], fit[72];
        snprintf(label, sizeof(label), "%s%s", active ? "> " : "  ",
                 cfg->menu_options[idx]);
        oled_truncate(d, FONT_NORMAL, label, fit, sizeof(fit), d->width - 10);

        if (active) {
            oled_fill_round_rect(d, 2, y, d->width - 4, 12, 2, true);
            oled_draw_text_color(d, FONT_NORMAL, 6, y, fit, false);
        } else {
            oled_draw_text_color(d, FONT_NORMAL, 6, y, fit, true);
        }
    }

    oled_dotted_hline(d, 2, d->width - 3, 53);
    const char *hint = "B:-  N:OK  R:+";
    int hw = oled_micro_width(hint);
    oled_draw_micro_text(d, (d->width - hw) / 2, 56, hint, true);
    oled_flush(d, false);
}

void oled_show_volume(OLEDDisplay *d, int vol) {
    d->override_until = 1e18;
    if (d->i2c_fd < 0) return;

    oled_clear_fb(d);
    oled_header_modern(d, "VOLUMEN", -1, 0, false);
    oled_draw_icon(d, "volumen", d->width - 12, 6, 8);

    char txt[24];
    if (vol < 0) snprintf(txt, sizeof(txt), "N/D");
    else snprintf(txt, sizeof(txt), "%d%%", vol);

    int w = oled_text_width(d, FONT_GRANDE, txt);
    oled_draw_text(d, FONT_GRANDE, (d->width - w) / 2, 16, txt);

    oled_progress_bar(d, 6, 42, d->width - 12, 8,
                      (vol < 0) ? 0.0 : (double)vol);
    oled_dotted_hline(d, 2, d->width - 3, 53);
    const char *hint = "B:-5  N:SALIR  R:+5";
    int hw = oled_micro_width(hint);
    oled_draw_micro_text(d, (d->width - hw) / 2, 56, hint, true);
    oled_flush(d, false);
}

void oled_draw_bars(OLEDDisplay *d, const int *bars, int num_bars, int ascii_max) {
    if (d->i2c_fd < 0) return;
    oled_clear_fb(d);
    if (num_bars < 1) num_bars = 1;
    if (num_bars > MAX_BARS) num_bars = MAX_BARS;
    if (ascii_max < 1) ascii_max = 62;

    double now = utils_now_sec();
    double dt = (d->peak_last_ts > 0.0) ? (now - d->peak_last_ts) : 0.04;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.2) dt = 0.2;
    d->peak_last_ts = now;

    int gap = 2;
    int bar_w = (d->width - 10 - (num_bars - 1) * gap) / num_bars;
    if (bar_w < 2) bar_w = 2;
    int total_w = num_bars * bar_w + (num_bars - 1) * gap;
    int x_start = (d->width - total_w) / 2;
    if (x_start < 0) x_start = 0;

    int max_h = d->height - 4;
    for (int i = 0; i < num_bars; i++) {
        int x = x_start + i * (bar_w + gap);
        int h = (int)lround((double)bars[i] * (double)max_h / (double)ascii_max);
        if (h < 0) h = 0;
        if (h > max_h) h = max_h;

        /* Barras segmentadas estilo LED (3px encendido + 1px espacio) */
        for (int sy = 0; sy < h; sy += 4) {
            int seg_h = (h - sy >= 3) ? 3 : (h - sy);
            oled_fill_rect(d, x, d->height - 1 - sy - seg_h, bar_w, seg_h, true);
        }

        /* Indicador de pico con caída suave */
        if ((double)h >= d->peak_bars[i]) {
            d->peak_bars[i] = (double)h;
        } else {
            d->peak_bars[i] -= 26.0 * dt;
            if (d->peak_bars[i] < (double)h) d->peak_bars[i] = (double)h;
        }
        int ph = (int)lround(d->peak_bars[i]);
        if (ph >= 2) {
            int cap_y = d->height - 1 - ph - 1;
            if (cap_y < 0) cap_y = 0;
            oled_fill_rect(d, x, cap_y, bar_w, 2, true);
        }
    }
    oled_flush(d, false);
}

void oled_reset_mpd_scroll(OLEDDisplay *d) {
    d->mpd_scroll_text[0] = '\0';
    d->mpd_scroll_width = 0;
    d->mpd_scroll_x = 0;
    d->mpd_scroll_last = 0.0;
    d->mpd_scroll_done = false;
    d->mpd_scroll_done_time = 0.0;
}

void oled_power_on(OLEDDisplay *d) {
    if (d->i2c_fd < 0) return;
    ssd1306_cmd(d->i2c_fd, CMD_DISPLAY_ON);
}

void oled_power_off(OLEDDisplay *d) {
    if (d->i2c_fd < 0) return;
    ssd1306_cmd(d->i2c_fd, CMD_DISPLAY_OFF);
}
