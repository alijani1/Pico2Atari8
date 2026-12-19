/* a8_ctltest.cpp - Settings > Controller test: every control live, to see
 * that it works and reaches its full range.
 *
 *   Duo 5200: each 5200 controller - plugged in or not, its stick as a dot
 *             (the 5200 pot value it gives the game), the raw charge-time
 *             counts with the rest and range learnt so far, Fire A / B and
 *             the keys held;
 *   Quad:     the four joystick ports' directions and fire; paddles on
 *             ports 1-2 - each one's pot value (1..228, a bar), the raw
 *             charge-time count with the range learnt so far, its button;
 *             the side buttons;
 *   both:     the Joy-Con (raw, centre, range, pot) and the device buttons;
 *   Duo Ultimate (160x80): the two ports, their paddles' pot values, the
 *             5-way and the device buttons, in one compact screen.
 *
 * Calibration is learnt as you go: move each stick all the way round (turn
 * each paddle fully right) once and the range fills in. MENU goes back.
 */
#include <Arduino.h>
#include <stdarg.h>
#include "a8_ctltest.h"
#include "a8_display.h"
#include "a8_input.h"
#include "a8_platform.h"
#include "pico_5200ctl.h"
#include "pico_paddles.h"
#if XL_DEBUG_UART
#include "xl_board.h"                    /* xl_dbg (debug builds) */
#endif

static const uint16_t COL_BG = TFT_BLACK, COL_TEXT = TFT_WHITE, COL_TITLE = 0xFD20,
                      COL_HINT = TFT_DARKGREY, COL_ON = TFT_GREEN, COL_OFF = 0x4208,
                      COL_DOT = 0x07FF, COL_BOX = TFT_DARKGREY;

/* A stick box: the dot at pot (6..220, 114 = centre) x / y. */
struct Box { int x, y, size, dot_x = -1, dot_y = -1; };
static const int DOT = 5;

static void box_frame(Box &b) {
    TFT_eSPI &tft = a8_tft();
    tft.drawRect(b.x, b.y, b.size, b.size, COL_BOX);
    tft.drawFastHLine(b.x + 1, b.y + b.size / 2, b.size - 2, COL_OFF);
    tft.drawFastVLine(b.x + b.size / 2, b.y + 1, b.size - 2, COL_OFF);
    b.dot_x = b.dot_y = -1;
}

static void box_dot(Box &b, int px, int py, bool show) {
    TFT_eSPI &tft = a8_tft();
    int inner = b.size - 2 - DOT;
    int x = show ? b.x + 1 + (px - 6) * inner / 214 : -1;
    int y = show ? b.y + 1 + (py - 6) * inner / 214 : -1;
    if (x == b.dot_x && y == b.dot_y) return;
    if (b.dot_x >= 0) {
        tft.fillRect(b.dot_x, b.dot_y, DOT, DOT, COL_BG);
        /* the cross hairs it may have covered */
        tft.drawFastHLine(b.x + 1, b.y + b.size / 2, b.size - 2, COL_OFF);
        tft.drawFastVLine(b.x + b.size / 2, b.y + 1, b.size - 2, COL_OFF);
    }
    if (show) tft.fillRect(x, y, DOT, DOT, COL_DOT);
    b.dot_x = x;
    b.dot_y = y;
}

static void text_at(int x, int y, uint16_t fg, const char *fmt, ...) {
    char buf[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    TFT_eSPI &tft = a8_tft();
    tft.setTextFont(1);
    tft.setTextColor(fg, COL_BG);
    tft.setCursor(x, y);
    tft.print(buf);
}

/* A label lit while its button is held. */
static void lamp(int x, int y, const char *label, bool on) {
    TFT_eSPI &tft = a8_tft();
    int w = (int)strlen(label) * 6 + 6;
    tft.fillRect(x, y, w, 12, on ? COL_ON : COL_OFF);
    tft.setTextFont(1);
    tft.setTextColor(on ? TFT_BLACK : COL_TEXT, on ? COL_ON : COL_OFF);
    tft.setCursor(x + 3, y + 2);
    tft.print(label);
}

static void draw_buttons(int y) {
#ifdef A8_GREEN_FIRE
    /* (A8B_RED: the first slot - the Green button on the Duo XL, a8_input.h) */
    static const char *const NAMES[A8B_MENU + 1] = { "GREEN", "RED", "BLUE", "YELLOW", "START",
                                                     "SELECT", "CLICK", "MENU" };
#else
    static const char *const NAMES[A8B_MENU + 1] = { "RED", "GREEN", "BLUE", "YELLOW", "START",
                                                     "SELECT", "CLICK", "MENU" };
#endif
    int x = 4;
    for (int b = 0; b <= A8B_MENU; b++) {
        lamp(x, y, NAMES[b], a8_input_button(b));
        x += (int)strlen(NAMES[b]) * 6 + 10;
    }
}

static void draw_joycon(Box &box, int y) {
    int raw[2], centre[2], lo[2], hi[2];
    int16_t pot[2];
    a8_input_joycon_diag(raw, centre, lo, hi, pot);
    box_dot(box, pot[0] < 0 ? 114 : pot[0], pot[1] < 0 ? 114 : pot[1], true);
    for (int a = 0; a < 2; a++)
        text_at(box.x + box.size + 8, y + a * 10, COL_TEXT, "%c %4d  centre %4d  %4d-%4d  pot %3d  ",
                a ? 'Y' : 'X', raw[a], centre[a], lo[a], hi[a], pot[a] < 0 ? 114 : pot[a]);
}

#ifdef PICO_5200
static const char *const KEY_NAMES[15] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
                                           "*", "#", "ST", "PA", "RE" };

static void draw_controller(int n, Box &box) {
    int x0 = n * 160 + 4;
    bool there = ctl5200_present(n);
    text_at(x0, 30, there ? COL_ON : COL_HINT, "CONTROLLER %d %s", n + 1, there ? "OK         " : "not plugged");
    box_dot(box, there ? ctl5200_pot(n, 0) : 114, there ? ctl5200_pot(n, 1) : 114, there);
    for (int a = 0; a < 2; a++) {
        uint32_t c, rest, lo, hi;
        ctl5200_diag(n, a, &c, &rest, &lo, &hi);
        int y = 44 + a * 40;
        int tx = box.x + box.size + 4;
        text_at(tx, y,      COL_TEXT, "%c %4lu   ", a ? 'Y' : 'X', (unsigned long)c);
        text_at(tx, y + 10, COL_HINT, "r %4lu   ", (unsigned long)rest);
        text_at(tx, y + 20, COL_HINT, "%4lu-%4lu", (unsigned long)lo, (unsigned long)hi);
        text_at(tx, y + 30, COL_TEXT, "pot %3d ", there ? ctl5200_pot(n, a) : 114);
    }
    lamp(x0, 128, "FIRE A", ctl5200_fire_a(n));
    lamp(x0 + 50, 128, "FIRE B", ctl5200_fire_b(n));
    char keys[48] = "";
    uint16_t k = ctl5200_keys(n);
    for (int i = 0; i < 15; i++)
        if (k & (1u << i)) { strcat(keys, KEY_NAMES[i]); strcat(keys, " "); }
    text_at(x0, 146, COL_TEXT, "keys %-20s", ctl5200_keypad_found() ? keys : "(no keypad chip)");
}
#endif

#ifdef PICO_QUAD
/* A paddle: its pot as a bar (moving the way the knob turns: 228 at the
 * left, 1 at the right), the count and range, and its button (A = the
 * port's left line, B = right). */
static const int BAR_W = 100;
static void draw_paddles(int n, int bar_at[2]) {
    int x0 = n * 160 + 4;
    bool there = paddles_present(n);
    text_at(x0, 82, there ? COL_ON : COL_HINT, "PADDLES %d %s", n + 1, there ? "OK         " : "not plugged");
    bool fire;
    uint8_t d = a8_input_port_dirs(n, &fire);
    TFT_eSPI &tft = a8_tft();
    for (int a = 0; a < 2; a++) {
        int y = 96 + a * 30;
        int16_t pot = paddles_pot(n, a);
        int bx = pot > 0 ? x0 + 1 + (228 - pot) * (BAR_W - 5) / 227 : -1;
        if (bx != bar_at[a]) {
            tft.fillRect(x0, y, BAR_W, 8, COL_OFF);
            if (bx >= 0) tft.fillRect(bx, y, 3, 8, COL_DOT);
            bar_at[a] = bx;
        }
        lamp(x0 + BAR_W + 6, y - 2, a ? "B" : "A", d & (a ? A8_RIGHT : A8_LEFT));
        uint32_t c, lo, hi;
        paddles_diag(n, a, &c, &lo, &hi);
        text_at(x0, y + 11, COL_TEXT, "%5lu %4lu-%4lu p%3d ", (unsigned long)c,
                (unsigned long)lo, (unsigned long)hi, pot > 0 ? pot : 0);
    }
}
#endif

#ifdef A8_USB_HOST
/* The Fruit Jam's USB ports: the pad (its USB IDs, what it holds, its raw
 * report - to map another pad), the keyboard (its keys, the Atari key). */
/* (a row drawn again only when it changed - a BT pad's reports come all
 * the time, its stick never quite still: every row redrawn every pass
 * starved the menus' music, 2026-12-19; reset as the screen opens) */
static char usb_last_line[4][64];
static uint32_t usb_last_lamps[4];
static bool usb_last_valid[4];
static void draw_usb(int y) {
    A8UsbDiag d;
    a8_input_usb_diag(&d);
    static const char *const N[12] = { "U", "D", "L", "R", "A", "B", "X", "Y", "L1", "R1", "SEL", "START" };
    /* (two rows: USB pad 1 / 2 - or, while that one isn't plugged, BT pad
     * 1 / 2: usb_pads 2, 3, A8_BLE, 2026-12-19) */
    /* (four rows where there are BT pads - USB pad 1, 2, BT pad 1, 2: with
     * both USB pads plugged the BT ones were never shown, 2026-12-19) */
#ifdef A8_BLE
    /* (from 76: the ports' FIRE lamps reach 74; the keyboard's line then
     * beside THUMBSTICK, at 160) */
    const int rows = A8_DIAG_PADS > 2 ? 4 : 2, step = rows == 4 ? 21 : 26, ly = rows == 4 ? 9 : 10;
    if (rows == 4) y = 76;
#else
    const int rows = 2, step = 26, ly = 10;
#endif
    int raw_pad = -1;                                    /* (the pad whose report changed last: its bytes) */
    for (int row = 0; row < rows; row++, y += step) {
        const bool bt = row >= 2;
        const int n = row;
        char hex[52] = "", num[20] = "";
        for (int i = 0; i < d.raw_len[n] && i < 16; i++) snprintf(hex + i * 3, 4, "%02x ", d.raw[n][i]);
        for (int i = 0; i < 16; i++)                     /* the buttons held, by number */
            if (d.numbers[n] & (1u << i)) snprintf(num + strlen(num), sizeof(num) - strlen(num), "%d ", i + 1);
        /* (2026-12-19: its name, its ID, its axes as bars - X, Y, the right
         * stick's X, Y: an adapter's paddle B is its Y - and the buttons held
         * by number; its report's bytes on a line of their own, below - the
         * row showed the first 8 only: a 16-bit Y never in them) */
        char line[64];
        const char *nm = bt ? "BT " : "USB";
        const int k = bt ? row - 1 : n + 1;
        if (d.pad[n]) snprintf(line, sizeof(line), "%s %d %04x:%04x", nm, k, d.vid[n], d.pid[n]);
        else snprintf(line, sizeof(line), "%s %d %-9s", nm, k, "none");   /* (15 at most: the bars at 100) */
        /* (what's drawn, to tell a change: the bars' places, the numbers) */
        char key[64];
        int bar[4];
        for (int a = 0; a < 4; a++) bar[a] = a < 2 * d.sticks[n] ? (d.axis[n][a] + 1000) * 26 / 2000 : -1;
        snprintf(key, sizeof(key), "%s|%d %d %d %d|%s", line, bar[0], bar[1], bar[2], bar[3], num);
        static char hex_last[4][52];
        if (strcmp(hex, hex_last[row])) { strcpy(hex_last[row], hex); if (d.pad[n]) raw_pad = n; }
        const uint32_t lamps = d.buttons[n] ^ (d.mapped[n] ? 0x80000000u : 0);
        if (usb_last_valid[row] && lamps == usb_last_lamps[row] && !strcmp(key, usb_last_line[row])) continue;
        const bool lamps_same = usb_last_valid[row] && lamps == usb_last_lamps[row];
        usb_last_valid[row] = true;
        usb_last_lamps[row] = lamps;
        strcpy(usb_last_line[row], key);
        text_at(4, y, d.pad[n] ? COL_ON : COL_HINT, "%s", line);
        {   /* the axes: a bar each, its letter before it (none: dark) */
            TFT_eSPI &tft = a8_tft();
            static const char *const AX[4] = { "X", "Y", "RX", "RY" };
            int bx = 100;
            for (int a = 0; a < 4; a++) {
                const int lw = (int)strlen(AX[a]) * 6;
                text_at(bx, y, bar[a] >= 0 ? COL_TEXT : COL_OFF, "%s", AX[a]);
                const int x0 = bx + lw + 2;
                tft.fillRect(x0, y, 30, 7, COL_OFF);
                tft.drawFastVLine(x0 + 15, y, 7, COL_BOX);   /* (its centre) */
                if (bar[a] >= 0) tft.fillRect(x0 + 1 + bar[a], y, 3, 7, COL_DOT);
                bx = x0 + 34;
            }
            text_at(bx, y, COL_ON, "%-9s", num[0] ? num : "");
        }
#if XL_DEBUG_UART
        {   /* (debug builds: what the lamps are drawn from, as it changes - a
             * BT pad's lamps never lit, 2026-12-19) */
            static uint32_t was[4] = { 1, 1, 1, 1 };
            static uint16_t wasn[4];
            if (d.buttons[n] != was[n] || d.numbers[n] != wasn[n]) {
                was[n] = d.buttons[n];
                wasn[n] = d.numbers[n];
                xl_dbg("[test] pad %d: on %d mapped %d buttons %08lx numbers %04x raw %s\r\n", n + 1, d.pad[n],
                       d.mapped[n], (unsigned long)d.buttons[n], d.numbers[n], hex);
            }
        }
#endif
        if (lamps_same) continue;
        int x = 4;
        if (d.mapped[n]) {                               /* its profile: the unit's names */
#ifdef A8_GREEN_FIRE
            /* (FIRE the Green, the second Red - it still said GRN, 2026-12-19) */
            static const char *const M[13] = { "U", "D", "L", "R", "FIRE", "RED", "YEL", "BLU", "L1", "R1",
                                               "SEL", "STA", "HOME" };
#else
            static const char *const M[13] = { "U", "D", "L", "R", "FIRE", "GRN", "YEL", "BLU", "L1", "R1",
                                               "SEL", "STA", "HOME" };
#endif
            static const uint32_t B[13] = { A8U_UP, A8U_DOWN, A8U_LEFT, A8U_RIGHT, A8U_B, A8U_A, A8U_X, A8U_Y,
                                            A8U_L, A8U_R, A8U_SELECT, A8U_START, A8U_MENU };
            for (int i = 0; i < 13; i++) {
                lamp(x, y + ly, M[i], d.buttons[n] & B[i]);
                x += (int)strlen(M[i]) * 6 + 9;
            }
        } else
        for (int i = 0; i < 12; i++) {
            lamp(x, y + ly, N[i], d.buttons[n] & (1u << i));
            x += (int)strlen(N[i]) * 6 + 10;
        }
    }
    y -= 42;                                             /* (the keyboard line: y + 42 - under the last row) */
    if (d.keyboard) {
        char k[28] = "";
        for (int i = 2; i < 8; i++) if (d.kbd[i]) snprintf(k + strlen(k), sizeof(k) - strlen(k), "%02x ", d.kbd[i]);
        char a[8];
        if (d.key >= 0) snprintf(a, sizeof(a), "%02x", d.key & 0xFF);
        else snprintf(a, sizeof(a), "-");
        if (rows == 4) text_at(80, 160, COL_ON, "KEYBOARD mod %02x keys %-15s atari %-3s", d.kbd[0], k, a);
        else text_at(4, y + 42, COL_ON, "USB KEYBOARD mod %02x keys %-15s atari %-3s", d.kbd[0], k, a);
    } else {
        if (rows == 4) {
            /* (no keyboard: the report of the pad that changed last, its
             * bytes - 13 fit; 2026-12-19) */
            static int raw_shown = -1;
            if (raw_pad >= 0) raw_shown = raw_pad;
            if (raw_shown >= 0 && d.pad[raw_shown]) {
                char h[40] = "";
                for (int i = 0; i < d.raw_len[raw_shown] && i < 12; i++) snprintf(h + i * 3, 4, "%02x ", d.raw[raw_shown][i]);
                text_at(80, 160, COL_HINT, "%s %d: %-36s", raw_shown >= 2 ? "BT" : "USB",
                        raw_shown >= 2 ? raw_shown - 1 : raw_shown + 1, h);
            } else text_at(80, 160, COL_HINT, "KEYBOARD not plugged                    ");
        }
        else text_at(4, y + 42, COL_HINT, "USB KEYBOARD not plugged                              ");
    }
}
#endif

#ifdef PICO_TINY_SCREEN
/* A small lamp: 9 px tall, lit while held. */
static void tiny_lamp(int x, int y, const char *label, bool on) {
    TFT_eSPI &tft = a8_tft();
    int w = (int)strlen(label) * 6 + 2;
    tft.fillRect(x, y, w, 9, on ? COL_ON : COL_OFF);
    tft.setTextFont(1);
    tft.setTextColor(on ? TFT_BLACK : COL_TEXT, on ? COL_ON : COL_OFF);
    tft.setCursor(x + 1, y + 1);
    tft.print(label);
}

/* 160x80: ports, paddles, 5-way, buttons - a row each. MENU goes back. */
void a8_ctltest_screen(void) {
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(COL_BG);
    tft.setTextFont(1);
    tft.setTextWrap(false);
    tft.setTextColor(COL_TITLE, COL_BG);
    tft.setCursor(2, 0);
    tft.print("CONTROLLER TEST");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(160 - 2 - 6 * 9, 0);
    tft.print("MENU:back");
    tft.drawFastHLine(0, 8, 160, COL_HINT);
    while (a8_input_button(A8B_MENU)) delay(10);       /* a press still held: not ours */
    for (;;) {
        for (int n = 0; n < 2; n++) {                   /* ports 1-2 */
            bool fire;
            uint8_t d = a8_input_port_dirs(n, &fire);
            int y = 11 + n * 11;
            text_at(2, y + 1, COL_TEXT, "P%d", n + 1);
            tiny_lamp(16, y, "U", d & A8_UP);
            tiny_lamp(26, y, "D", d & A8_DOWN);
            tiny_lamp(36, y, "L", d & A8_LEFT);
            tiny_lamp(46, y, "R", d & A8_RIGHT);
            tiny_lamp(56, y, "F", fire);
            /* its paddles: pot values (1 = turned right .. 228), "--" unplugged */
            int16_t a = paddles_pot(n, 0), b = paddles_pot(n, 1);
            if (paddles_present(n)) text_at(72, y + 1, COL_ON, "pad %3d %3d ", a > 0 ? a : 0, b > 0 ? b : 0);
            else                    text_at(72, y + 1, COL_HINT, "pad  --  -- ");
        }
        bool press;
        uint8_t w = a8_input_five_way(&press);
        text_at(2, 34, COL_TEXT, "5W");
        tiny_lamp(16, 33, "U", w & A8_UP);
        tiny_lamp(26, 33, "D", w & A8_DOWN);
        tiny_lamp(36, 33, "L", w & A8_LEFT);
        tiny_lamp(46, 33, "R", w & A8_RIGHT);
        tiny_lamp(56, 33, "P", press);
        static const char *const NAMES[] = { "RED", "GRN", "BLU", "YEL", "BLK", "WHT", "MNU" };
        static const int WHICH[] = { A8B_RED, A8B_GREEN, A8B_BLUE, A8B_YELLOW, A8B_START, A8B_SELECT, A8B_MENU };
        for (int i = 0; i < 7; i++)
            tiny_lamp(2 + (i % 4) * 26, 46 + (i / 4) * 11, NAMES[i], a8_input_button(WHICH[i]));
        text_at(2, 70, COL_HINT, "Turn paddles fully right.");
        if (a8_input_button(A8B_MENU)) break;
        delay(16);
    }
    while (a8_input_button(A8B_MENU)) delay(10);
}
#else
void a8_ctltest_screen(void) {
#ifdef A8_USB_HOST
    for (bool &v : usb_last_valid) v = false;
#endif
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(COL_BG);
    tft.setTextFont(2);
    tft.setTextColor(COL_TITLE, COL_BG);
    tft.setCursor(8, 4);
    tft.print("CONTROLLER TEST");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(220, 4);
    tft.print("MENU: back");
    tft.drawFastHLine(0, 23, 320, COL_HINT);
    /* (52 characters: 59 ran past the edge at "its r", 2026-12-19) */
    text_at(4, 230, COL_HINT, "Move each stick all the way round to learn its range.");

#ifdef PICO_5200
    Box pads[2] = { { 4, 42, 82 }, { 164, 42, 82 } };
    for (Box &b : pads) box_frame(b);
#endif
#ifdef PICO_QUAD
    int bar_at[2][2] = { { -2, -2 }, { -2, -2 } };       /* force the first draw */
#endif
    Box joy = { 4, 170, 34 };
    text_at(4, 160, COL_HINT, "THUMBSTICK");   /* (was "JOY-CON": the part's name, not the user's, 2026-12-19) */
    box_frame(joy);

    while (a8_input_button(A8B_MENU)) delay(10);       /* a press still held: not ours */
    for (;;) {
#ifdef PICO_5200
        a8_input_menu();                                 /* polls the controllers */
        for (int n = 0; n < 2; n++) draw_controller(n, pads[n]);
#else
        for (int n = 0; n < a8_input_num_ports(); n++) {
            bool fire;
            uint8_t d = a8_input_port_dirs(n, &fire);
            int x = 4 + n * 78, y = 34;
            text_at(x, y, COL_TEXT, "PORT %d", n + 1);
            lamp(x, y + 12, "U", d & A8_UP);
            lamp(x + 14, y + 12, "D", d & A8_DOWN);
            lamp(x + 28, y + 12, "L", d & A8_LEFT);
            lamp(x + 42, y + 12, "R", d & A8_RIGHT);
            lamp(x, y + 28, "FIRE", fire);
        }
#ifdef PICO_QUAD
        for (int n = 0; n < 2; n++) draw_paddles(n, bar_at[n]);
        lamp(46, 198, "SIDE L", a8_input_button(A8B_SIDE_L));
        lamp(96, 198, "SIDE R", a8_input_button(A8B_SIDE_R));
#endif
#endif
#ifdef A8_USB_HOST
        a8_input_menu();                                 /* (feeds the menus' sound) */
        draw_usb(90);
#endif
        draw_joycon(joy, 178);
        draw_buttons(212);
        if (a8_input_button(A8B_MENU)) break;
        delay(16);
    }
    while (a8_input_button(A8B_MENU)) delay(10);
}
#endif
