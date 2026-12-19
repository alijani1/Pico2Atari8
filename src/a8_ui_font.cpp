/* a8_ui_font.cpp - the menus' anti-aliased fonts (a8_ui_font.h).
 *
 * The glyphs are drawn here from tables in flash (a8_ui_fonts_data.h, made
 * by tools/make_ui_fonts.py): no TFT_eSPI loadFont (2026-12-19) - loading a
 * font mallocs its metrics, seven blocks each time, and the heap is kept
 * clear of that on HDMI builds; nothing is loaded or freed here. */
#include "a8_ui_font.h"

#ifdef A8_UI_FONTS
#include <string.h>
#include "a8_display.h"
#include "a8_ui_fonts_data.h"
#include "pico_audio.h"

static const A8UfFont *const FONTS[A8_UF_FONTS] = {
    &A8UiFontSmall, &A8UiFontLabel, &A8UiFontBody, &A8UiFontTitle, &A8UiFontBig,
};
/* (Inter's cap height is 0.727 of its size) */
static const uint8_t CAP[A8_UF_FONTS] = { 8, 8, 9, 11, 12 };

int a8_uf_cap(int f) { return f >= 0 && f < A8_UF_FONTS ? CAP[f] : 8; }

void a8_uf_end(void) {}   /* (nothing loaded: kept for the callers, a8_ui_font.h) */

static const A8UfFont &uf_font(int f) { return *FONTS[f >= 0 && f < A8_UF_FONTS ? f : 0]; }
static const A8UfGlyph *glyph(const A8UfFont &F, char c) {
    const unsigned u = (unsigned char)c;
    return u >= 0x20 && u < 0x7F ? &F.g[u - 0x20] : &F.g['?' - 0x20];   /* (ASCII only) */
}

static int width(const A8UfFont &F, const char *s, int n) {
    int w = 0;
    for (int i = 0; i < n && s[i]; i++) w += glyph(F, s[i])->adv;
    return w;
}
int a8_uf_width(int f, const char *s) { return width(uf_font(f), s, 1 << 30); }

/* (an edge pixel: a of 255 fg over bg, in RGB565) */
static uint16_t blend(uint8_t a, uint16_t fg, uint16_t bg) {
    const uint32_t r = (((fg >> 11) & 31) * a + ((bg >> 11) & 31) * (255 - a)) / 255;
    const uint32_t g = (((fg >> 5) & 63) * a + ((bg >> 5) & 63) * (255 - a)) / 255;
    const uint32_t b = ((fg & 31) * a + (bg & 31) * (255 - a)) / 255;
    return (uint16_t)(r << 11 | g << 5 | b);
}

static int draw(int f, int x, int y, const char *s, int n, uint16_t fg, uint16_t bg) {
    TFT_eSPI &tft = a8_tft();
    const A8UfFont &F = uf_font(f);
    pico_audio_menu_poll();                 /* (the menu music, between strings) */
    /* (the edges' 4 levels between bg and fg, worked out once a string) */
    uint16_t mix[5];
    for (int k = 1; k < 4; k++) mix[k] = blend((uint8_t)(k * 64), fg, bg);
    for (int i = 0; i < n && s[i]; i++) {
        const A8UfGlyph &g = *glyph(F, s[i]);
        const uint8_t *bits = F.bits + g.at;
        const int gx = x + g.dx, gy = y - g.dy;
        for (int r = 0; r < g.h; r++) {
            int run = -1;                   /* (a run of solid pixels: one line) */
            for (int c = 0; c <= g.w; c++) {
                const uint8_t a = c < g.w ? pgm_read_byte(bits + r * g.w + c) : 0;
                if (a >= 0xF0) { if (run < 0) run = c; continue; }
                if (run >= 0) { tft.drawFastHLine(gx + run, gy + r, c - run, fg); run = -1; }
                if (a >= 0x20) tft.drawPixel(gx + c, gy + r, mix[(a + 32) >> 6 > 3 ? 3 : (a + 32) >> 6]);
            }
        }
        x += g.adv;
    }
    return x;
}

int a8_uf_print(int f, int x, int y, const char *s, uint16_t fg, uint16_t bg) {
    return draw(f, x, y, s, 1 << 30, fg, bg);
}

int a8_uf_print_fit(int f, int x, int y, int maxw, const char *s, uint16_t fg, uint16_t bg) {
    if (maxw <= 0) return x;
    const A8UfFont &F = uf_font(f);
    const int len = (int)strlen(s);
    if (width(F, s, len) <= maxw) return draw(f, x, y, s, len, fg, bg);
    /* cut: as many characters as fit with "..." after them (no space before it) */
    const int dots = width(F, "...", 3);
    int n = len;
    while (n > 0 && width(F, s, n) + dots > maxw) n--;
    while (n > 0 && s[n - 1] == ' ') n--;
    x = draw(f, x, y, s, n, fg, bg);
    return draw(f, x, y, "...", 3, fg, bg);
}

void a8_uf_print_right(int f, int xr, int y, const char *s, uint16_t fg, uint16_t bg) {
    draw(f, xr - a8_uf_width(f, s), y, s, 1 << 30, fg, bg);
}

void a8_uf_print_centre(int f, int cx, int y, const char *s, uint16_t fg, uint16_t bg) {
    draw(f, cx - a8_uf_width(f, s) / 2, y, s, 1 << 30, fg, bg);
}
#endif
