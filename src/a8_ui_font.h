/* a8_ui_font.h - the menus' anti-aliased fonts (2026-12-19): Inter (SIL
 * Open Font License, tools/fonts/Inter-OFL.txt) at a few sizes, compiled
 * into flash by tools/make_ui_fonts.py (src/a8_ui_fonts_data.h).
 *
 * Builds with A8_UI_FONTS only: the Duo XL for now (its Atari 8 slot has
 * the room; the others' are tighter). Drawn on a8_tft() from tables in
 * flash, glyph by glyph (a8_ui_font.cpp): no malloc, nothing loaded -
 * TFT_eSPI's smooth fonts (loadFont) malloc their metrics each load, and
 * slowed the list (2026-12-19). Printable ASCII only. a8_uf_end() does
 * nothing now (kept for the menu's calls).
 * Each call feeds the menu music first (pico_audio_menu_poll): drawing
 * the list is slow enough to empty its buffer otherwise.
 *
 * y is the text's baseline. The edges are blended with bg (the screen
 * isn't read): give the colour the text is drawn on. */
#ifndef A8_UI_FONT_H
#define A8_UI_FONT_H

#include <stdint.h>

#ifdef A8_UI_FONTS
enum {
    A8_UF_SMALL,   /* Inter Regular 11 px: hints, a row's second line */
    A8_UF_LABEL,   /* Inter Medium 11 px: tabs, the counter, the status bar */
    A8_UF_BODY,    /* Inter Medium 13 px: names */
    A8_UF_TITLE,   /* Inter SemiBold 15 px: the current game's name */
    A8_UF_BIG,     /* Inter SemiBold 16 px: a tile's letter, titles */
    A8_UF_FONTS
};
void a8_uf_end(void);   /* (nothing now) */
int a8_uf_width(int f, const char *s);
/* the x after it */
int a8_uf_print(int f, int x, int y, const char *s, uint16_t fg, uint16_t bg);
/* cut to maxw px ("..." at its end when cut) */
int a8_uf_print_fit(int f, int x, int y, int maxw, const char *s, uint16_t fg, uint16_t bg);
/* its right end at xr */
void a8_uf_print_right(int f, int xr, int y, const char *s, uint16_t fg, uint16_t bg);
/* centred on cx */
void a8_uf_print_centre(int f, int cx, int y, const char *s, uint16_t fg, uint16_t bg);
/* the font's cap height (px): text centred on cy has its baseline at
 * cy + a8_uf_cap(f) / 2 */
int a8_uf_cap(int f);
#endif

#endif
