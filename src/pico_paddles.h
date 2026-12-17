/* pico_paddles.h - Atari paddles on the Quad Ultimate CX's ports 1 and 2
 * (GameAdapterRGBPico data/quad.json: pins 5 / 9 on GPIO 42 / 43 and 40 / 41,
 * src/pio_rc.cpp). The paddles' buttons are the ports' left / right lines,
 * read with the joystick. PICO_QUAD, and the Duo Ultimate (PICO_DUO: port 1
 * on GPIO 40 / 41, port 2 on 42 / 43, data/duoultimate.json). */
#ifndef PICO_PADDLES_H
#define PICO_PADDLES_H

#include <stdint.h>

#if defined(PICO_QUAD) || defined(PICO_DUO) || defined(PICO_XL)

void paddles_init(void);
/* Call often (once a frame or more): collects the last pot reading once it's
 * in and starts the next. */
void paddles_poll(void);

bool    paddles_present(int port);           /* port 0 / 1: paddles plugged in */
/* A paddle as an Atari pot, over the whole 1 (turned right) .. 228; the
 * paddle's own counts are clipped to about half its turn first
 * (pico_paddles.cpp). -1 if none. paddle 0 = A (pin 5, its button is left),
 * 1 = B (pin 9, right). */
int16_t paddles_pot(int port, int paddle);

/* Controller test: a paddle's last count (0.8 us each; 12000 = timed out)
 * and the range seen. */
void    paddles_diag(int port, int paddle, uint32_t *count, uint32_t *lo, uint32_t *hi);
void    paddles_report(void);            /* the counts' spread since the last call: a log line */

#elif !defined(PICO_5200)
/* No paddle ports (the Fruit Jam test build): none ever plugged in. */
static inline void    paddles_init(void) {}
static inline void    paddles_poll(void) {}
static inline void    paddles_report(void) {}
static inline bool    paddles_present(int port) { (void)port; return false; }
static inline int16_t paddles_pot(int port, int paddle) { (void)port; (void)paddle; return -1; }
static inline void    paddles_diag(int port, int paddle, uint32_t *count, uint32_t *lo, uint32_t *hi) {
    (void)port; (void)paddle; *count = *lo = *hi = 0;
}
#endif
#endif
