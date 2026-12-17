/* xl_board_impl.h - see xl_board.h. Compiled inside main.cpp (PICO_XL only).
 * After GameAdapterRGBPico src/xl_expander.cpp and src/main.cpp (xlSetFlashClock,
 * xlHoldLcdClock), which the Duo XL PCB's bring-up (2026-12-10 / 11) shaped. */
#include <Arduino.h>
#include <stdarg.h>
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "hardware/watchdog.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/ioqspi.h"
#include "xl_board.h"

/* ---- flash clock ------------------------------------------------------------
 * The HDMI driver's clock set-up (dvhstx's preinit, a constructor at priority
 * 101) sets the QMI clock to clk_sys / 2 = 120 MHz: the flash chip's limit,
 * and on the XL PCB both cores crashed at random every few minutes (corrupted
 * instruction fetches; adapter bring-up 2026-12-11). XL_QMI_CLKDIV 3 = 80 MHz:
 * set after dvhstx's, while only core 0 runs. (The adapter sets the same
 * before it chain-boots us, but our own dvhstx preinit runs again.) */
#ifndef XL_QMI_CLKDIV
#define XL_QMI_CLKDIV 3
#endif
static void __no_inline_not_in_flash_func(xl_set_flash_clock)(void) {
    uint32_t irq = save_and_disable_interrupts();
    /* flash deselected first (as dvhstx's set_qmi_timing does) */
    while ((ioqspi_hw->io[1].status & IO_QSPI_GPIO_QSPI_SS_STATUS_OUTTOPAD_BITS) !=
           IO_QSPI_GPIO_QSPI_SS_STATUS_OUTTOPAD_BITS) {}
    qmi_hw->m[0].timing = (qmi_hw->m[0].timing & ~QMI_M0_TIMING_CLKDIV_BITS) |
                          ((uint32_t)XL_QMI_CLKDIV << QMI_M0_TIMING_CLKDIV_LSB);
    (void)*(volatile uint32_t *)0x14000000;   /* a read through XIP applies it */
    restore_interrupts(irq);
}
__attribute__((constructor(110))) static void xl_flash_clock_init(void) { xl_set_flash_clock(); }

/* ---- LCD clock held high ------------------------------------------------------
 * The LCD's CS is tied to GND: nothing re-aligns the panel's bit counter, and
 * one stray rising edge on SCK shifts every later byte (white screen until
 * power-off). Left floating until the LCD starts, a spike on the flex (the
 * USB-A ports' 5 V switching on) counted as an edge. So SCK is an output,
 * high, from before setup() (a8_display.cpp starts SPI1 in mode 3 without
 * letting it drop).
 * Software restarts (a game launch / return, any watchdog reboot - this
 * image always starts after one, chained by the adapter) don't reset the
 * panel - its reset is on RUN - but they do reset the GPIOs: SCK drops low
 * (pull-down) and the line below raises it again = one rising edge, one
 * stray bit (mode 3 samples on the rising edge). Seven more clocks complete
 * that byte, with MOSI and DC low: a NOP command. A power-up (or RUN low)
 * resets the panel with the chip, and it ignores the edge while it comes out
 * of reset: no extra clocks then. As the adapter's xlHoldLcdClock
 * (GameAdapterRGBPico a9df6c0, src/main.cpp); a8_display_lcd_quiesce()
 * leaves no transfer running at a reboot. */
__attribute__((constructor)) static void xl_hold_lcd_clock(void) {
    gpio_init(TFT_SCLK);
    gpio_put(TFT_SCLK, 1);
    gpio_set_dir(TFT_SCLK, GPIO_OUT);
    if (watchdog_caused_reboot()) {
        gpio_init(TFT_MOSI); gpio_put(TFT_MOSI, 0); gpio_set_dir(TFT_MOSI, GPIO_OUT);
        gpio_init(TFT_DC);   gpio_put(TFT_DC, 0);   gpio_set_dir(TFT_DC, GPIO_OUT);
        for (int i = 0; i < 7; i++) {
            gpio_put(TFT_SCLK, 0); busy_wait_us_32(1);
            gpio_put(TFT_SCLK, 1); busy_wait_us_32(1);
        }
    }
}

/* ---- debug UART ---------------------------------------------------------- */

extern "C" void xl_dbg(const char *fmt, ...) {
#if XL_DEBUG_UART
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    uart_puts(uart0, line);
#else
    (void)fmt;
#endif
}

/* ---- the PCA9555 expander -------------------------------------------------
 * The SDK's i2c0 directly (not Wire): the codec driver (PicoTlv320, in
 * pico_audio.cpp) uses i2c0 through the SDK too and keeps a bus that is
 * already running, so the expander starts it here first. Both from core 0. */
static i2c_inst_t *const XL_I2C = i2c0;
static const uint XL_I2C_SDA = 20, XL_I2C_SCL = 21;
static const uint XL_EXP_INT = 0;            /* INT# (open drain, 10 kOhm to 3V3) */
static const uint8_t XL_EXP_ADDR = 0x20;
static const uint8_t REG_INPUT0 = 0x00, REG_OUTPUT0 = 0x02, REG_CONFIG0 = 0x06;
static const uint32_t XL_I2C_TIMEOUT_US = 2000;

/* A TV on HDMI: its EDID answers at 0x50 on DDC, which is on this bus (as
 * Pico2Arcade's pico_input_xl_tv_present). Twice: a TV waking its DDC. */
extern "C" bool xl_tv_present(void) {
    if (!(i2c_get_hw(XL_I2C)->enable & 1u)) return false;
    uint8_t b;
    for (int i = 0; i < 2; i++)
        if (i2c_read_timeout_us(XL_I2C, 0x50, &b, 1, false, XL_I2C_TIMEOUT_US) == 1) return true;
    return false;
}

static bool     xl_present = false;
static uint16_t xl_inputs = 0xFFFF;          /* released until read */
static uint16_t xl_outputs = 0xFFFF;         /* the output latch */
static uint32_t xl_last_read = 0, xl_last_try = 0;

static bool xl_write16(uint8_t reg, uint16_t v) {
    const uint8_t b[3] = { reg, (uint8_t)(v & 0xFF), (uint8_t)(v >> 8) };
    return i2c_write_timeout_us(XL_I2C, XL_EXP_ADDR, b, 3, false, XL_I2C_TIMEOUT_US) == 3;
}

static bool xl_read16(uint8_t reg, uint16_t *v) {
    uint8_t b[2];
    if (i2c_write_timeout_us(XL_I2C, XL_EXP_ADDR, &reg, 1, true, XL_I2C_TIMEOUT_US) != 1) return false;
    if (i2c_read_timeout_us(XL_I2C, XL_EXP_ADDR, b, 2, false, XL_I2C_TIMEOUT_US) != 2) return false;
    *v = (uint16_t)b[0] | ((uint16_t)b[1] << 8);
    return true;
}

/* Free a bus a half-finished transfer left with SDA held low (up to 9 clocks
 * by hand, then a stop), then start I2C0 on its pins at 100 kHz (as the
 * adapter: the board has 4.7 kOhm pull-ups; the internal ones too). */
static void xl_bus_start(void) {
    gpio_init(XL_I2C_SCL); gpio_init(XL_I2C_SDA);
    gpio_pull_up(XL_I2C_SCL); gpio_pull_up(XL_I2C_SDA);
    sleep_us(50);
    for (int i = 0; i < 9 && !gpio_get(XL_I2C_SDA); i++) {
        gpio_put(XL_I2C_SCL, 0); gpio_set_dir(XL_I2C_SCL, GPIO_OUT); sleep_us(5);
        gpio_set_dir(XL_I2C_SCL, GPIO_IN); sleep_us(5);
    }
    gpio_put(XL_I2C_SDA, 0); gpio_set_dir(XL_I2C_SDA, GPIO_OUT); sleep_us(5);
    gpio_set_dir(XL_I2C_SDA, GPIO_IN); sleep_us(5);
    i2c_init(XL_I2C, 100000);
    gpio_set_function(XL_I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(XL_I2C_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(XL_I2C_SDA); gpio_pull_up(XL_I2C_SCL);
}

static void xl_exp_refresh(void) {
    if (!xl_present) return;
    uint16_t v;
    if (xl_read16(REG_INPUT0, &v)) xl_inputs = v;      /* (reading also clears INT#) */
    xl_last_read = millis();
}

/* Configure it (bit 12 the only output); true if it answered. The latch is
 * written before the pin becomes an output (no glitch). */
static bool xl_exp_setup(void) {
    xl_last_try = millis();
    xl_present = xl_write16(REG_OUTPUT0, xl_outputs) &&
                 xl_write16(REG_CONFIG0, (uint16_t)~(1u << XL_EXP_BIT_USB_5V));
    if (xl_present) xl_exp_refresh();
    return xl_present;
}

static void xl_exp_begin(void) {
    if (!(i2c_get_hw(XL_I2C)->enable & 1u)) xl_bus_start();
    gpio_init(XL_EXP_INT);
    gpio_set_dir(XL_EXP_INT, GPIO_IN);
    gpio_pull_up(XL_EXP_INT);
    /* The USB-A ports' 5 V as the adapter left it: switching them off and
     * on again here would be a needless power-cycle of the pads (and an
     * inrush on a weak supply). From a power-up straight into this image
     * (bit 12 still an input) they start off; usb_pads_begin() (a8_input.cpp)
     * switches them on. */
    uint16_t out = 0xFFFF, cfg = 0xFFFF;
    bool on = xl_read16(REG_CONFIG0, &cfg) && !(cfg & (1u << XL_EXP_BIT_USB_5V)) &&
              xl_read16(REG_OUTPUT0, &out) && (out & (1u << XL_EXP_BIT_USB_5V));
    xl_outputs = on ? 0xFFFF : (uint16_t)(0xFFFF & ~(1u << XL_EXP_BIT_USB_5V));
    xl_exp_setup();
    Serial.printf("[xl] PCA9555 expander at 0x%02X: %s, inputs 0x%04X, USB-A 5 V %s%c",
                  XL_EXP_ADDR, xl_present ? "found" : "NOT FOUND", xl_inputs, on ? "on" : "off", 10);
    xl_dbg("[xl] expander %s, inputs %04x, usb 5v %s\r\n", xl_present ? "found" : "NOT FOUND",
           xl_inputs, on ? "on" : "off");
}

extern "C" bool xl_exp_present(void) { return xl_present; }

extern "C" void xl_exp_poll(void) {
    if (!xl_present) {
        /* not found: try again each second (a stuck bus restarted first) */
        if (millis() - xl_last_try >= 1000) {
            xl_bus_start();
            if (xl_exp_setup()) Serial.println("[xl] PCA9555 found on a retry");
        }
        return;
    }
    if (!gpio_get(XL_EXP_INT) || millis() - xl_last_read >= 50) xl_exp_refresh();
}

extern "C" int xl_exp_read(uint8_t bit) { return (xl_inputs >> (bit & 15)) & 1; }

extern "C" void xl_exp_write(uint8_t bit, bool high) {
    const uint16_t m = (uint16_t)(1u << (bit & 15));
    xl_outputs = high ? (xl_outputs | m) : (xl_outputs & ~m);   /* kept for a retry */
    if (xl_present) xl_write16(REG_OUTPUT0, xl_outputs);
}

/* digitalWrite() / digitalRead() for the expander's virtual pins: the core's
 * are weak aliases of __digitalWrite / __digitalRead, so these replace them
 * and hand every real GPIO on unchanged. (The core's pinMode() ignores pins
 * past the GPIOs, so pinMode(INPUT_PULLUP / OUTPUT) on them is harmless.) */
extern "C" void __digitalWrite(pin_size_t ulPin, PinStatus ulVal);
extern "C" PinStatus __digitalRead(pin_size_t ulPin);
extern "C" void digitalWrite(pin_size_t ulPin, PinStatus ulVal) {
    if (ulPin >= XL_EXP_PIN_BASE && ulPin < XL_EXP_PIN_BASE + 16) {
        xl_exp_write((uint8_t)(ulPin - XL_EXP_PIN_BASE), ulVal != LOW);
        return;
    }
    __digitalWrite(ulPin, ulVal);
}
extern "C" PinStatus digitalRead(pin_size_t ulPin) {
    if (ulPin >= XL_EXP_PIN_BASE && ulPin < XL_EXP_PIN_BASE + 16) {
        xl_exp_poll();                       /* one GPIO read (INT#) unless something changed */
        return xl_exp_read((uint8_t)(ulPin - XL_EXP_PIN_BASE)) ? HIGH : LOW;
    }
    return __digitalRead(ulPin);
}

/* ---- DB9 pins 7 / 8 -------------------------------------------------------
 * Atari mode, as the Duo (a8_input.cpp PICO_DUO): pin 7 = +5 V (the paddles'
 * supply), pin 8 = ground (the joysticks' common). On the XL PCB (MOSFETs and
 * an OR-gate interlock; adapter include/pin78.hpp): GPIO 11 LOW = pin 7 +5 V
 * on, 29 HIGH = pin 7 to GND, 31 LOW = pin 8 +5 V on (active LOW here, unlike
 * the Duo), 30 HIGH = pin 8 to GND. Each line's latch is set before it
 * becomes an output; the GND / +5 V side of a pin goes off at least 2 us
 * before the other side comes on; 12 mA (29 / 30 drive FET gates directly). */
static void xl_p78_out(uint pin, bool level) {
    gpio_set_drive_strength(pin, GPIO_DRIVE_STRENGTH_12MA);
    gpio_disable_pulls(pin);
    gpio_put(pin, level);
    gpio_set_dir(pin, GPIO_OUT);
    gpio_set_function(pin, GPIO_FUNC_SIO);
}

static void xl_db9_atari_mode(void) {
    xl_p78_out(29, false);                   /* pin 7: GND off */
    xl_p78_out(31, true);                    /* pin 8: +5 V off */
    sleep_us(5);
    xl_p78_out(11, false);                   /* pin 7: +5 V on */
    xl_p78_out(30, true);                    /* pin 8: GND on */
}

/* ---- start-up ----------------------------------------------------------- */

extern "C" void xl_board_early(void) {
    /* clk_peri on clk_sys (240 MHz from the HDMI driver's set-up): the LCD's
     * SPI runs at clk_peri / 2 = 120 MHz; before the I2C / UART start (their
     * dividers come from it). */
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, sys_hz, sys_hz);
#if XL_DEBUG_UART
    uart_init(uart0, 115200);
    gpio_set_function(XL_DBG_TX_PIN, GPIO_FUNC_UART);
    xl_dbg("\r\n[a8] Pico2Atari8 (Duo XL) start, sys %lu MHz, peri %lu MHz\r\n",
           (unsigned long)(sys_hz / 1000000), (unsigned long)(clock_get_hz(clk_peri) / 1000000));
#endif
    xl_db9_atari_mode();
    xl_exp_begin();
}
