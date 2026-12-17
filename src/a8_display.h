/* a8_display.h - the TFT: menus on core 0, the emulated screen from core 1. */
#ifndef A8_DISPLAY_H
#define A8_DISPLAY_H

#include <TFT_eSPI.h>

TFT_eSPI &a8_tft(void);
/* The frame snapshot (75 KB), free to use before a game starts. */
uint8_t *a8_display_scratch(size_t *size);

void a8_display_init(void);        /* panel on, landscape, DMA (core 0, at boot) */
void a8_display_palette(void);     /* Colours_table -> panel colours */
void a8_display_start(void);       /* hand the panel to core 1 for the game */
void a8_display_stop(void);        /* ... and take it back */
void a8_display_core1_loop(void);  /* core 1: send a frame when one is ready */
void a8_display_refresh(void);     /* paused: show the last frame again (with overlays) */
void a8_display_set_lcd_in_game(bool on);   /* the LCD mirror in a game (A8_LCD_MIRROR: Settings > Game screen) */
void a8_display_set_fps(bool on);
/* Scale STRETCH spreads the picture's rows top .. top + lines - 1 over all
 * 240 (an 8-bit game: 24 and 192, the playfield; a 2600 game: the lines it
 * draws, vcs_host.cpp). HDMI builds (the LCD mirror too); else none. */
void a8_display_set_stretch(int top, int lines);
/* Colours_table changed in a game (a PAL 2600 game's palette): the screens' colours again. */
void a8_display_palette_changed(void);  /* "E60 S58" overlay (Settings > FPS display) */
void a8_display_toast(const char *text);   /* message top-left for 2 s (digits, D E F I N O R S V) */
void a8_display_stats(uint32_t *shown, uint32_t *skipped);
/* Average push time (us) and rows sent per push, since the last call. */
uint32_t a8_display_push_us(uint32_t *avg_rows);
#ifdef A8_HDMI
/* HDMI set-up line on the serial monitor (at start). */
void a8_display_report(void);
/* Stream restarts seen (a frame that began before the last one ended: the
 * line interrupt came too late, the display re-syncs) since start, and the
 * longest time between two lines (us) since the last call. */
void a8_display_hdmi_health(uint32_t *restarts, uint32_t *gap_max_us);
#ifdef PICO_XL
void a8_display_xl_watch(void);         /* core 1: HDMI stream restarts on the debug UART */
#endif
#ifdef A8_HDMI_AUDIO
/* Sound over HDMI on / off (restarts the output); false if the mode has
 * no room for it. On: whether it is; gaps: silence packets the driver had
 * to send (the queue ran dry). */
bool a8_display_set_hdmi_audio(bool on);
bool a8_display_hdmi_audio(void);
uint32_t a8_display_hdmi_audio_gaps(void);
/* Since the last call: the longest wait between core 1's sound feeds (us),
 * and the feeds that found the sound ring empty with the queue short. */
void a8_display_hdmi_audio_stats(uint32_t *feed_max_us, uint32_t *dry);
#endif
/* Step to the next HDMI video mode (serial monitor key V). */
void a8_display_next_hdmi_mode(void);
/* Settings > Screen mode: the modes (0 .. modes - 1), their short names,
 * the build's default, the one running; set: before a8_display_init the
 * one it starts in, after it a switch (waits; false if it didn't start). */
int  a8_display_hdmi_modes(void);
int  a8_display_hdmi_mode_default(void);
int  a8_display_hdmi_mode(void);
const char *a8_display_hdmi_mode_name(int m);
bool a8_display_set_hdmi_mode(int m);
#endif

#endif
