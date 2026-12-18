/* pico_handoff.cpp — see pico_handoff.h. */
#include <Arduino.h>
#include <hardware/structs/watchdog.h>
#include "pico_handoff.h"
#ifdef PICO_XL
#include "xl_board.h"
#endif

#ifdef A8_LCD_MIRROR
/* a8_display.cpp: the LCD's transfer finished before the reset (its CS is
 * tied low: a reset in the middle of a byte misaligns the panel) */
extern "C" void a8_display_lcd_quiesce(void);
#define LCD_QUIESCE() a8_display_lcd_quiesce()
#else
#define LCD_QUIESCE() ((void)0)
#endif

extern "C" int handoff_volume_read(void) {
    uint32_t v = watchdog_hw->scratch[HANDOFF_SCRATCH_VOLUME];
    if ((v & 0xFFFF0000u) != HANDOFF_VOLUME_TAG) return -1;
    int pct = (int)(v & 0xFF);
    return pct <= 100 ? pct : -1;
}

/* Option flags live in bits 8..15 of the volume register; keep them when the
 * volume changes and vice versa. */
static uint32_t handoff_flag_bits(void) {
    uint32_t v = watchdog_hw->scratch[HANDOFF_SCRATCH_VOLUME];
    return ((v & 0xFFFF0000u) == HANDOFF_VOLUME_TAG) ? (v & 0xFF00u) : 0;
}

extern "C" void handoff_volume_write(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    watchdog_hw->scratch[HANDOFF_SCRATCH_VOLUME] =
        HANDOFF_VOLUME_TAG | handoff_flag_bits() | (uint32_t)pct;
}

extern "C" int handoff_flags_read(void) {
    uint32_t v = watchdog_hw->scratch[HANDOFF_SCRATCH_VOLUME];
    if ((v & 0xFFFF0000u) != HANDOFF_VOLUME_TAG) return -1;
    return (int)((v >> 8) & 0xFF);
}

extern "C" void handoff_flags_write(int flags) {
    uint32_t v = watchdog_hw->scratch[HANDOFF_SCRATCH_VOLUME];
    uint32_t pct = ((v & 0xFFFF0000u) == HANDOFF_VOLUME_TAG) ? (v & 0xFFu) : 100;
    watchdog_hw->scratch[HANDOFF_SCRATCH_VOLUME] =
        HANDOFF_VOLUME_TAG | ((uint32_t)(flags & 0xFF) << 8) | pct;
}

extern "C" void handoff_relaunch_arcade(void) {
    Serial.println("[handoff] relaunch arcade");
#ifdef PICO_XL
    xl_dbg("[handoff] relaunch arcade at %lu ms\r\n", (unsigned long)millis());   /* (the bench: exit froze) */
#endif
    watchdog_hw->scratch[HANDOFF_SCRATCH_ARCADE] = HANDOFF_RELAUNCH_MAGIC;
    delay(50);
    LCD_QUIESCE();
#ifdef PICO_XL
    xl_dbg("[handoff] LCD quiet, rebooting\r\n");
    delay(5);                                    /* (the line out of the UART) */
#endif
    rp2040.reboot();
}

extern "C" void handoff_exit_to_cartreader(void) {
    Serial.println("[handoff] exit to CartReader");
    watchdog_hw->scratch[HANDOFF_SCRATCH_ARCADE] = 0;
    delay(50);
    LCD_QUIESCE();
    rp2040.reboot();
}
