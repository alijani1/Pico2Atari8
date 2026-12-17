/* xl_board.h - the Duo Ultimate XL PCB's own parts (PICO_XL; GameAdapterRGBPico
 * docs/DUO_XL_SCHEMATIC.md, include/xl_expander.hpp, src/main.cpp): what the
 * Fruit Jam build (PICO_FRUITJAM, which the XL build also defines) doesn't
 * have. The code is xl_board_impl.h, compiled inside main.cpp (an extra
 * object file would reorder the other boards' linker veneers).
 *
 *   PCA9555 expander  0x20 on I2C0 (SDA 20, SCL 21, shared with the codec),
 *                     INT# on GPIO 0. Bits 0-6 red, green, blue, yellow,
 *                     black, white, menu (pressed = 0), 7 the Joy-Con click,
 *                     8 / 9 the left / right side buttons, 12 the USB-A
 *                     ports' 5 V (output, high = on). Read as virtual pins
 *                     XL_EXP_PIN(bit) = 64 + bit: digitalRead() /
 *                     digitalWrite() take them (overridden here), so the
 *                     button code and the shared usb_pads module (its 5 V
 *                     "pin") stay as they are. Cached: read again when INT#
 *                     is low, or every 50 ms.
 *   Flash clock       80 MHz (clk_sys 240 / 3): dvhstx's start-up sets 120,
 *                     which crashed this board at random (a constructor
 *                     after dvhstx's).
 *   LCD clock         SCK (GPIO 10) driven high from the very start (a
 *                     constructor): the panel's CS is tied to GND, so one
 *                     stray clock edge shifts every later byte.
 *   DB9 pins 7 / 8    Atari mode: pin 7 +5 V (the paddles' supply), pin 8
 *                     ground (GPIO 11 / 29 / 30 / 31; 11 and 31 active LOW
 *                     here, include/pin78.hpp there).
 *   Debug UART        -DXL_DEBUG_UART=1: UART0 TX on GPIO 32 (DB9 port 1
 *                     pin 1 - its "up" isn't read then), 115200 8N1.
 */
#ifndef XL_BOARD_H
#define XL_BOARD_H

#include <stdint.h>
#include <stdbool.h>

#define XL_EXP_PIN_BASE        64
#define XL_EXP_PIN(bit)        (XL_EXP_PIN_BASE + (bit))
#define XL_EXP_BIT_RED         0
#define XL_EXP_BIT_GREEN       1
#define XL_EXP_BIT_BLUE        2
#define XL_EXP_BIT_YELLOW      3
#define XL_EXP_BIT_BLACK       4
#define XL_EXP_BIT_WHITE       5
#define XL_EXP_BIT_MENU        6
#define XL_EXP_BIT_CLICK       7
#define XL_EXP_BIT_SIDE_L      8
#define XL_EXP_BIT_SIDE_R      9
#define XL_EXP_BIT_USB_5V      12

#define XL_USB_DP_PIN          1     /* the USB-A hub's upstream port: D+ 1, D- 2 */
#define XL_DBG_TX_PIN          32

#ifndef XL_DEBUG_UART
#define XL_DEBUG_UART 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* First thing in setup(), core 0: clk_peri to clk_sys (the LCD's 120 MHz
 * SPI, I2C), the debug UART, the expander (keeps the ports' 5 V as the
 * adapter left it), the DB9 ports in Atari mode. */
void xl_board_early(void);
bool xl_exp_present(void);
/* Refresh the cached inputs if INT# says something changed (or 50 ms). */
void xl_exp_poll(void);
/* Cached level of a bit: 1 = high (button released). */
int  xl_exp_read(uint8_t bit);
/* An output bit (only XL_EXP_BIT_USB_5V is one). */
void xl_exp_write(uint8_t bit, bool high);
/* A line on the debug UART (XL_DEBUG_UART; nothing otherwise). */
void xl_dbg(const char *fmt, ...);
/* A TV on the HDMI port: its EDID answers at 0x50 on DDC (the expander's I2C). */
bool xl_tv_present(void);

#ifdef __cplusplus
}
#endif

#endif
