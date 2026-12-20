/* a8_input.cpp - the Quad Ultimate CX's controls (GameAdapterRGBPico
 * data/quad.json). Every control is a direct GPIO, active LOW with the
 * internal pull-up; the Joy-Con stick is two ADC channels.
 *
 *   Ports 1-4 (DB9)   Atari joysticks 1-4 (the 400/800 had four ports;
 *                     XL/XE machines read only the first two)
 *   Joy-Con stick     also joystick 1; its click = fire 1
 *   Red               fire 1
 *   Blue              on-screen keyboard: opens / closes (fire types the
 *                     key; Settings > Keyboard)
 *   Green / Yellow    OPTION / SPACE (2.1: Green = fire, Yellow = nothing -
 *                     the defaults; Game Settings maps every button)
 *   START / SELECT    START / SELECT (GPIO 20 / 19, as in the arcade)
 *   MENU              hold 1 s in a game: back to the game list
 *   Side buttons      game list: up / down; in a game, right = RETURN
 *   Yellow + click    the Joy-Con as paddle 1 / as joystick 1, remembered
 *                     for the game: as a paddle its x is the knob (centre =
 *                     the middle; Settings > Paddle sensitivity), Red /
 *                     click its button. (Real paddles on port 1 come first.)
 *   Paddles           ports 1-2 (pico_paddles.cpp): the 400/800/XL's pots
 *                     0-3; their buttons are the ports' left / right lines
 *
 * Duo 5200 Ultimate (PICO_5200, GameAdapterRGBPico data/duo5200.json): the
 * same device buttons and Joy-Con, but the ports are two Atari 5200
 * controllers instead of DB9 joysticks, and there are no side buttons:
 *
 *   5200 controllers  joysticks 1-2 (pico_5200ctl.cpp): the analog stick
 *                     as directions; Fire A or Fire B = fire; keypad 0-9 =
 *                     the number keys, START = START
 *
 * Duo Ultimate (PICO_DUO, GameAdapterRGBPico data/duoultimate.json; the
 * 160x80 test build): two DB9 ports and the device's own controls, no
 * Joy-Con:
 *
 *   Ports 1-2 (DB9)   Atari joysticks 1-2; paddles (pico_paddles.cpp)
 *   5-way stick       also joystick 1; its press = fire 1 (as the Quad's
 *                     Joy-Con click; RETURN is on the on-screen keyboard)
 *   Red               fire 1
 *   Black / White     START / SELECT
 *   Green / Yellow    OPTION / SPACE;  Blue  on-screen keyboard
 *                     (2.1 defaults: Green fire, Yellow nothing)
 *   MENU              tap in a game: the next Scale mode (2026-12-17:
 *                     Yellow's now, by default); hold 1 s: back to the game list
 *
 * Adafruit Fruit Jam (PICO_FRUITJAM, the headless sound test): only its
 * three buttons - 1 fire, 2 START, 3 the next game on the drive.
 *
 * Duo Ultimate XL PCB (PICO_XL, with PICO_FRUITJAM; GameAdapterRGBPico
 * data/duoxlpcb.json): the Quad's controls on the Duo's two DB9 ports, the
 * device buttons on the PCA9555 expander (xl_board.h: virtual pins that
 * digitalRead() reads), and the Fruit Jam's USB-A pads / keyboard:
 *
 *   Ports 1-2 (DB9)   Atari joysticks 1-2; paddles (pico_paddles.cpp)
 *   Joy-Con stick     also joystick 1; its click = fire 1 (as the Quad)
 *   Red, Green, Yellow, Blue, side buttons: Game Settings' slots (as the Quad)
 *   Black / White     START / SELECT (as the Duo)
 *   MENU              tap: the next Scale mode (as Pico2Arcade's MENU tap;
 *                     the keyboard is Blue's - 2026-12-17: Yellow's now, by
 *                     default; a tap closes the keyboard); hold 1 s: the game list
 *   USB pads          their D-pad / stick joystick 1 (through the "5-way"
 *                     slot here, PIN_5WAY), B A X Y L R the slots Red Green
 *                     Yellow Blue side L side R, Start / Select START /
 *                     SELECT, both MENU; a second pad player 2 (as the
 *                     Fruit Jam's)
 *
 * A 5200 game (any device; a8_is_5200) has its own controls:
 *
 *   Joy-Con stick     controller 1's analog stick (POKEY pots 0/1)
 *   Red / click       bottom fire;  Green  top fire
 *   START / SELECT    START / PAUSE;  Yellow  * (2.1: nothing by default)
 *   Blue              the keypad on screen: 0-9 * # START PAUSE RESET
 *   5200 controllers  (Duo) the real thing: analog sticks, bottom (A) and
 *                     top (B) fire, keypads (START PAUSE RESET too). The
 *                     Joy-Con, once moved, stands in for controller 1's stick.
 *   Paddles           (Quad, ports 1-2) a pair stands in for that port's
 *                     5200 controller: paddle A = the stick's x, B = its y
 *                     (turned right = right / down); A's button = bottom
 *                     fire, B's = top fire.
 */
#include <Arduino.h>
#include "a8_input.h"
#include "a8_platform.h"
#include "a8_display.h"
#include "a8_osk.h"
#include "vcs_host.h"
#include "a8_settings.h"
#include "pico_5200ctl.h"
#include "pico_paddles.h"
#include "pico_audio.h"                    /* the menus' sound; the serial monitor's sound keys */
#ifdef PICO_FRUITJAM
#include "a8_display.h"                    /* V: the next HDMI mode */
#endif
#ifdef PICO_XL
#include "xl_board.h"                      /* the expander's buttons (virtual pins) */
#endif

extern "C" {
#include "akey.h"
}

#ifdef PICO_5200
static const int NUM_PORTS = 2;
static const int PIN_SIDE_UP = -1, PIN_SIDE_DOWN = -1;              /* none */
#elif defined(PICO_DUO)
static const int NUM_PORTS = 2;
static const int8_t PORT_PINS[2][5] = {     /* up down left right fire */
    { 16, 17, 18, 19, 13 },
    { 26, 27, 34, 35, 36 },
};
static const int PIN_SIDE_UP = -1, PIN_SIDE_DOWN = -1;              /* none */
#elif defined(PICO_FRUITJAM)
/* Adafruit Fruit Jam: no joystick port. Port 1 is the serial monitor's
 * "virtual controller" (virtual pins from VPIN_BASE: no GPIO, see low() and
 * serial_poll below), so the loops over the ports stay as they are. Its
 * GPIO 24-39 are I2S, SD card and NeoPixels here, 12-21 HDMI and the
 * codec's I2C. */
enum { VPIN_BASE = 48,                      /* above the RP2350B's GPIO 0-47 */
       VP_UP = VPIN_BASE, VP_DOWN, VP_LEFT, VP_RIGHT, VP_FIRE, VP_SELECT, VP_OPTION, VP_BLUE,
       VP_GREEN, VP_YELLOW, VP_SIDE_L, VP_SIDE_R,  /* a USB pad's B, X, L, R (A8_USB_HOST) */
       VPIN_END };
#ifdef PICO_XL
/* The Duo XL PCB's DB9 ports (adapter data/duoxlpcb.json; the Duo's
 * circuits, relabelled): port 1 up 32, down 33, left 37, right 28, fire 25;
 * port 2 up 26, down 46, left 34, right 35, fire 36. GPIO 32 is the debug
 * UART's TX in XL_DEBUG_UART builds: port 1's up isn't read then. The
 * serial monitor's and USB pad 1's directions come in as PIN_5WAY. */
static const int NUM_PORTS = 2;
static const int8_t PORT_PINS[2][5] = {     /* up down left right fire */
    { XL_DEBUG_UART ? -1 : 32, 33, 37, 28, 25 },
    { 26, 46, 34, 35, 36 },
};
static const int PIN_SIDE_UP = XL_EXP_PIN(XL_EXP_BIT_SIDE_L), PIN_SIDE_DOWN = XL_EXP_PIN(XL_EXP_BIT_SIDE_R);
#else
static const int NUM_PORTS = 1;
static const int8_t PORT_PINS[1][5] = {     /* up down left right fire */
    { VP_UP, VP_DOWN, VP_LEFT, VP_RIGHT, VP_FIRE },
};
#ifdef A8_USB_HOST
/* a USB pad's L / R: Game Settings' side-button slots */
static const int PIN_SIDE_UP = VP_SIDE_L, PIN_SIDE_DOWN = VP_SIDE_R;
#else
static const int PIN_SIDE_UP = -1, PIN_SIDE_DOWN = -1;              /* none */
#endif
#endif  /* !PICO_XL */
#else
static const int NUM_PORTS = 4;
static const int8_t PORT_PINS[4][5] = {     /* up down left right fire */
    { 28, 29, 30, 31, 12 },
    { 24, 25, 26, 27, 10 },
    { 32, 33, 34, 35, 11 },
    { 36, 37, 38, 39, 13 },
};
static const int PIN_SIDE_UP = 3, PIN_SIDE_DOWN = 2;
#endif
#ifdef PICO_DUO
static const int PIN_RED = 20, PIN_GREEN = 9, PIN_BLUE = 10, PIN_YELLOW = 21;
static const int PIN_SELECT = 24, PIN_START = 22, PIN_MENU = 23, PIN_CLICK = -1;   /* White, Black */
static const int PIN_JOY_X = -1, PIN_JOY_Y = -1;                     /* no Joy-Con */
static const int8_t PIN_5WAY[4] = { 25, 8, 12, 6 };                  /* up down left right */
static const int PIN_RETURN = 7;                                     /* the 5-way's press */
#elif defined(PICO_XL)
/* The expander's buttons (xl_board.h); the Joy-Con on ADC 44 / 45 as the
 * Quad's (adapter data/duoxlpcb.json: up / down 45, left / right 44).
 * TODO: XL PCB: check the Joy-Con's directions on the board (the Quad's
 * sense is assumed). PIN_5WAY: the serial monitor's and USB pad 1's
 * directions (virtual pins), as joystick 1's. */
/* (2026-12-19: the main fire - the first slot, "PIN_RED" here, FIRE and the
 * menus' OK - is the Green button, the bottom (south) one, as a pad's
 * bottom button and the adapter's button 0 (data/duoxlpcb.json); Red, the
 * right one, is the second slot. The names on screen follow:
 * A8_GREEN_FIRE) */
static const int PIN_RED = XL_EXP_PIN(XL_EXP_BIT_GREEN), PIN_GREEN = XL_EXP_PIN(XL_EXP_BIT_RED);
static const int PIN_BLUE = XL_EXP_PIN(XL_EXP_BIT_BLUE), PIN_YELLOW = XL_EXP_PIN(XL_EXP_BIT_YELLOW);
static const int PIN_SELECT = XL_EXP_PIN(XL_EXP_BIT_WHITE), PIN_START = XL_EXP_PIN(XL_EXP_BIT_BLACK);
static const int PIN_MENU = XL_EXP_PIN(XL_EXP_BIT_MENU), PIN_CLICK = XL_EXP_PIN(XL_EXP_BIT_CLICK);
static const int PIN_JOY_X = 44, PIN_JOY_Y = 45;
static const int8_t PIN_5WAY[4] = { VP_UP, VP_DOWN, VP_LEFT, VP_RIGHT };
static const int PIN_RETURN = PIN_SIDE_DOWN;                         /* the right side button */
#elif defined(PICO_FRUITJAM)
/* The Fruit Jam's three buttons (active LOW, pulled up): button 1 (GPIO 0,
 * also BOOT) = fire, button 2 (GPIO 4) = START, button 3 (GPIO 5) = MENU
 * (tap: keyboard, hold: the game list). In the game list (a8_input_menu):
 * 1 down, 3 tap up, 2 OK, 3 held back. Headless (no list): button 3 = the
 * next game on the drive instead (a8_input_next_game, main.cpp). SELECT,
 * OPTION and Blue (the keyboard) only from the serial monitor. No Joy-Con. */
#ifdef A8_USB_HOST
/* With the USB host, a pad's A, B, X, Y, L, R are Game Settings' slots
 * (Red - with button 1 -, Green, Yellow, Blue, side L, side R): mapped per
 * game like the other devices' buttons. */
static const int PIN_RED = 0, PIN_GREEN = VP_GREEN, PIN_BLUE = VP_BLUE, PIN_YELLOW = VP_YELLOW;
#else
static const int PIN_RED = 0, PIN_GREEN = -1, PIN_BLUE = VP_BLUE, PIN_YELLOW = -1;
#endif
#ifdef A8_HEADLESS
static const int PIN_SELECT = VP_SELECT, PIN_START = 4, PIN_MENU = -1, PIN_CLICK = -1;
static const int PIN_NEXT_GAME = 5;
#else
static const int PIN_SELECT = VP_SELECT, PIN_START = 4, PIN_MENU = 5, PIN_CLICK = -1;
#endif
static const int PIN_JOY_X = -1, PIN_JOY_Y = -1;
static const int8_t PIN_5WAY[4] = { -1, -1, -1, -1 };
static const int PIN_RETURN = PIN_SIDE_DOWN;                         /* none */
/* (PIN_RETURN == PIN_SIDE_DOWN reads as "none"; with the USB host
 * PIN_SIDE_DOWN is the pad's R) */
#else
#ifdef A8_GREEN_FIRE
/* (the Quad: Green - GPIO 15, the adapter's button 0 since 2026-12-19,
 * data/quad.json - the first slot, FIRE; Red the second, as the Duo XL) */
static const int PIN_RED = 15, PIN_GREEN = 14, PIN_BLUE = 16, PIN_YELLOW = 17;
#else
static const int PIN_RED = 14, PIN_GREEN = 15, PIN_BLUE = 16, PIN_YELLOW = 17;
#endif
static const int PIN_SELECT = 19, PIN_START = 20, PIN_MENU = 18, PIN_CLICK = 21;
static const int PIN_JOY_X = 44, PIN_JOY_Y = 45;
static const int8_t PIN_5WAY[4] = { -1, -1, -1, -1 };
static const int PIN_RETURN = PIN_SIDE_DOWN;                         /* the right side button */
#endif

/* Game Settings' buttons (A8_GB_*, a8_settings.h): what each one does is
 * per game (a8_settings_game_action). The "click" slot is the Duo's 5-way
 * press (no Joy-Con there); the right side button is the Quad's RETURN. */
#ifdef PICO_DUO
static const int PIN_SLOT_CLICK = PIN_RETURN;
#else
static const int PIN_SLOT_CLICK = PIN_CLICK;
#endif
static const int SLOT_PINS[A8_GB_COUNT] = { PIN_RED, PIN_GREEN, PIN_YELLOW, PIN_SLOT_CLICK,
                                            PIN_SIDE_UP, PIN_SIDE_DOWN, PIN_BLUE };

/* ---- Joy-Con ---------------------------------------------------------
 * The centre is assumed at the first reading (averaged at start-up); as the
 * stick moves, the lowest and highest readings are kept, and once it has
 * gone well past the centre BOTH ways the centre becomes their midpoint
 * (one side alone would skew it). A direction counts outside a dead zone
 * of 30 % of the half-range around the centre (left / right: 65 % in the
 * menus); until both sides are known,
 * a nominal half-range stands in. */
struct JoyAxis { int pin; int first, lo, hi; };
static const int NOMINAL_HALF = 1000;       /* of 2048: until it has moved */
static JoyAxis joy_x = { PIN_JOY_X }, joy_y = { PIN_JOY_Y };

static void axis_init(JoyAxis &a, int v) { a.first = a.lo = a.hi = v; }

/* Centre and half-range in use (see above). */
static void axis_centre(const JoyAxis &a, int *centre, int *half) {
    bool both = a.first - a.lo >= NOMINAL_HALF * 6 / 10 && a.hi - a.first >= NOMINAL_HALF * 6 / 10;
    *centre = both ? (a.lo + a.hi) / 2 : a.first;
    *half = both ? (a.hi - a.lo) / 2 : NOMINAL_HALF;
}

static int axis_sample(JoyAxis &a) {
    if (a.pin < 0) return a.first;           /* none: always at rest */
    int v = analogRead(a.pin);
    if (v < a.lo) a.lo = v;
    if (v > a.hi) a.hi = v;
    return v;
}

/* (2026-12-17: from the rest position, each side by its own travel, as
 * axis_pot - not from the middle of the travel: the Duo XL's Joy-Con rests
 * ~18 % off that, so once it had gone both ways a resting stick sat at the
 * dead zone's edge and the keyboard / menus stuck on a direction.) */
static int8_t axis_dir(const JoyAxis &a, int v, int dead_pct = 30) {
    const int lo_half = a.first - a.lo >= NOMINAL_HALF * 6 / 10 ? a.first - a.lo : NOMINAL_HALF;
    const int hi_half = a.hi - a.first >= NOMINAL_HALF * 6 / 10 ? a.hi - a.first : NOMINAL_HALF;
    if (v < a.first - lo_half * dead_pct / 100) return -1;
    if (v > a.first + hi_half * dead_pct / 100) return 1;
    return 0;
}

/* As a 5200 pot: 6 (left / up) .. 114 (centre) .. 220 (right / down), the
 * stick's position as it is - no dead zone: a game reads every bit of
 * movement, as from a real 5200 stick. (It had an 8 % dead zone, returning
 * A8_POT_NONE inside it; dead zones are for the menus and the keyboard,
 * which use the directions, joycon_read's dead_x_pct.) */
static const int POT_MIN = 6, POT_CENTRE = 114, POT_MAX = 220;
/* (2026-12-13: from the rest position, each side by its own travel - not
 * from the middle of the travel, axis_centre: the Duo XL's Joy-Con goes
 * further one way than the other, its middle 19 pots off its rest, so at
 * rest it read 133 instead of 114 - always "pushed" (the USB D-pad then
 * never steered a 5200 game) and the game's stick pulled right / down.
 * Each side's travel once it has gone well that way, else the nominal.) */
static int16_t axis_pot(const JoyAxis &a, int v) {
    const int centre = a.first;
    const int lo_half = a.first - a.lo >= NOMINAL_HALF * 6 / 10 ? a.first - a.lo : NOMINAL_HALF;
    const int hi_half = a.hi - a.first >= NOMINAL_HALF * 6 / 10 ? a.hi - a.first : NOMINAL_HALF;
    int d = v - centre;
    int p = d > 0 ? POT_CENTRE + d * (POT_MAX - POT_CENTRE) / hi_half
                  : POT_CENTRE + d * (POT_CENTRE - POT_MIN) / lo_half;
    if (p < POT_MIN) p = POT_MIN;
    if (p > POT_MAX) p = POT_MAX;
    return (int16_t)p;
}

#ifdef PICO_FRUITJAM
/* ---- the serial monitor as a controller (Fruit Jam) ----------------------
 * A terminal sends key presses, not releases: a key holds its (virtual or
 * real) pin down for a short while, kept down by the terminal's key repeat.
 *   arrows / w a s d   joystick 1 (game list: up / down)
 *   space              fire (game list: OK)
 *   Enter              START (button 2; game list: OK)
 *   Esc / m            MENU held (button 3: back / the game list)
 *   Tab / e            SELECT      o  OPTION      k  the on-screen keyboard
 *   V                  the next HDMI mode     O  sound: Fruit Jam / HDMI
 * Anything else goes to the sound's bench keys (pico_audio_key). */
static uint32_t vpin_until[VPIN_END];      /* indexed by pin: down until this millis() */

static void vpin_press(int p, uint32_t ms) { if (p >= 0 && p < VPIN_END) vpin_until[p] = millis() + ms; }
static bool vpin_down(int p) {
    return p >= 0 && p < VPIN_END && (int32_t)(vpin_until[p] - millis()) > 0;
}

static void serial_key(int c) {
    static const uint32_t TAP = 150, HOLD = 1200;
    switch (c) {
    case 'w': case 'W': vpin_press(VP_UP, TAP); break;
    case 's':           vpin_press(VP_DOWN, TAP); break;
    case 'a':           vpin_press(VP_LEFT, TAP); break;
    case 'd': case 'D': vpin_press(VP_RIGHT, TAP); break;
    case ' ':           vpin_press(VP_FIRE, TAP); break;
    case 13: case 10:   vpin_press(PIN_START, TAP); break;
    case 27: case 'm':  vpin_press(PIN_MENU, HOLD); break;
    case 9: case 'e':   vpin_press(VP_SELECT, TAP); break;
    case 'o':           vpin_press(VP_OPTION, TAP); break;
    case 'k':           vpin_press(VP_BLUE, TAP); break;
#ifdef A8_HDMI
    case 'V':           a8_display_next_hdmi_mode(); break;
#ifdef A8_HDMI_AUDIO
    case 'O':           pico_audio_toggle_hdmi(); break;
#endif
#endif
    default:            pico_audio_key(c); break;
    }
}

static void serial_poll(void) {
    /* arrows come as Esc [ A..D: a lone Esc is MENU once nothing follows */
    static int esc = 0;                    /* 1: Esc seen, 2: Esc [ seen */
    static uint32_t esc_at = 0;
    while (Serial.available() > 0) {
        int c = Serial.read();
        if (esc == 1) {
            if (c == '[') { esc = 2; continue; }
            esc = 0;
            serial_key(27);
        } else if (esc == 2) {
            esc = 0;
            if (c == 'A') vpin_press(VP_UP, 150);
            else if (c == 'B') vpin_press(VP_DOWN, 150);
            else if (c == 'C') vpin_press(VP_RIGHT, 150);
            else if (c == 'D') vpin_press(VP_LEFT, 150);
            continue;                      /* another sequence: ignored */
        }
        if (c == 27) { esc = 1; esc_at = millis(); continue; }
        serial_key(c);
    }
    if (esc == 1 && millis() - esc_at > 30) { esc = 0; serial_key(27); }
}

#ifdef A8_USB_HOST
/* ---- the USB host ports (Fruit Jam) --------------------------------------
 * A USB gamepad and / or keyboard on the Fruit Jam's USB-A ports: TinyUSB's
 * host stack over Pico-PIO-USB (D+ GPIO 1, D- 2; 5 V switched by GPIO 11),
 * run on core 0 (a8_input_usb_task, from the input polling - see there);
 * its reports land here and are read as held buttons - the same virtual pins the serial
 * monitor taps, but held exactly as long as the button or key is (not
 * through the serial port: memory, read every frame).
 *   Gamepad (the Adafruit SNES-style pad, 081F:E401, and pads with its
 *   report - X, Y axes in bytes 0-1, buttons in 5-6; a hat in byte 5's low
 *   nibble, where there is one):
 *     D-pad    joystick 1 / menus: move      Select   SELECT
 *     Start    START                         Start + Select  MENU (tap:
 *     B, A, X, Y, L, R: Game Settings' slots            keyboard, hold: the
 *       Red, Green, Yellow, Blue, side L, side R -       game list)
 *       mapped per game (by default B, A fire - a 5200 game: B the bottom
 *       one, A the top -, X OPTION, Y the on-screen keyboard, L SPACE, R
 *       RETURN). (B first: the main fire, as button 1; it was A.)
 *     menus: A OK, B back, X Game Settings (the game under the cursor)
 *   A second pad is player 2: its D-pad joystick 2 (a 5200 game:
 *   controller 2), its slots through the same map - fire to joystick 2,
 *   the rest (keys, OPTION ...) as player 1's; its Start / Select START /
 *   SELECT, not MENU. Pads are numbered as they connect.
 *   Keyboard (boot protocol): types into the Atari's keyboard (by character,
 *   as a US PC keyboard; Ctrl: CTRL), and
 *     arrows   joystick 1 (Ctrl + arrows: the Atari's cursor keys)
 *     Left Alt / Right Ctrl   fire (Red's slot)   F1  HELP
 *     F2 OPTION   F3 SELECT   F4 START       F5  RESET (warm)
 *     F12      MENU                          Home  CLEAR
 *     menus: arrows move, Enter OK, Esc / Backspace back
 *   A 5200 game: digits are the keypad, * and # (Shift 8 / Shift 3, or the
 *   number pad's), F3 PAUSE, F4 START, F5 RESET.
 * Other pads: their HID report descriptor says where the X / Y axes, the
 * hat and buttons 1-16 are (any HID gamepad or joystick); button 1 is the
 * main one (B's slot, the main fire), then 2 A, 3 X, 4 Y, 5 / 7 L, 6 / 8 R,
 * 9 Select, 10 Start - all but Start / Select can be mapped per game
 * anyway. Settings > Controller test shows a pad's raw
 * report and the numbers of the buttons held. Not HID (an Xbox-style
 * XInput pad): it connects, but nothing reads it (the log says which
 * devices connected). */
/* The host, the pads' and the keyboard's state, the HID report descriptor
 * parser: the shared usb_pads module (extern/usb_pads - Pico2Arcade has
 * the same files; moved there from here, comments and all). Compiled here,
 * not as a file of its own: an extra object file reorders the other
 * boards' linker veneers. What follows maps it onto the Atari. */
#include "usb_pads.cpp"
/* the pads' button profiles (a8_usbmap.h; 2026-12-18): a pad's buttons as
 * Settings > Players > Set up a USB pad learnt them - padb(n) everywhere
 * below instead of usb_pads_buttons(n) (Controller test: the raw ones) */
#include "a8_usbmap.h"
#define A8_USBMAP_PROFILES 1
#include "a8_usbmap_impl.h"
static uint32_t padb(int n) { return usbmap_apply(n, usb_pads_buttons(n)); }
/* the pads past USB pad 1 - USB pad 2 and (A8_BLE) the BT pads, usb_pads 2,
 * 3 - together, where any of them does (the menus, HOME) */
static uint32_t padb_others(void) {
    uint32_t b = 0;
    for (int n = 1; n < USB_PADS_MAX; n++) b |= padb(n);
    return b;
}
#ifdef A8_BLE
/* BLE pads through the Duo XL's ESP32-C3 (a8_ble.h, 2026-12-19): they come
 * in as usb_pads 2, 3 (BT pad 1, 2) - read as USB pads everywhere below */
#include "a8_ble.h"
#define A8_BLE_LINK 1
#include "a8_ble_impl.h"
#endif
static bool    usb_in_game = false;                      /* a8_input_frame: yes, a8_input_menu: no */
/* Players (2026-12-18): USB pad 1 another player than the Joy-Con's - its
 * own (as pad 2), not through the unit's buttons and D-pad (low, five_way)
 * in a game */
static bool    usb1_apart = false;

#ifndef A8_USB_PIO
#define A8_USB_PIO 2                         /* (build-time: the PIO block, DMA channel) */
#endif
#ifndef A8_USB_DMA
#define A8_USB_DMA 11
#endif

/* Core 0, once (a8_input_init). */
static void usb_start(void) {
#ifdef PICO_XL
    /* the XL PCB: D+ 1 (the hub's upstream port), the ports' 5 V on the
     * expander (a virtual pin: digitalWrite() reaches it, xl_board.h) - not
     * the Fruit Jam's GPIO 11, the DB9 pin 7 +5 V switch here */
    const usb_pads_config_t cfg = { XL_USB_DP_PIN, XL_EXP_PIN(XL_EXP_BIT_USB_5V), 1, A8_USB_PIO, A8_USB_DMA };
#else
    const usb_pads_config_t cfg = { PIN_USB_HOST_DP, PIN_5V_EN, PIN_5V_EN_STATE, A8_USB_PIO, A8_USB_DMA };
#endif
    usb_pads_begin(&cfg);
}

/* After a flash write (a8_flash.cpp): the ports are power-cycled (usb_pads.cpp). */
void a8_input_usb_flash_written(void) { usb_pads_power_cycle(); }

/* Core 0: the host stack's task, from the input polling. */
void a8_input_usb_task(void) {
    usb_pads_task();
#ifdef A8_BLE
    ble_poll();                              /* (the BT pads: usb_pads 2, 3) */
#endif
}

/* Keyboard: HID usage -> the Atari key, unshifted / with Shift (US layout;
 * -1: none). */
struct UsbKey { int16_t plain, shifted; };
static UsbKey usb_key(uint8_t u) {
    static const int8_t LETTERS[26] = { AKEY_a, AKEY_b, AKEY_c, AKEY_d, AKEY_e, AKEY_f, AKEY_g, AKEY_h,
                                        AKEY_i, AKEY_j, AKEY_k, AKEY_l, AKEY_m, AKEY_n, AKEY_o, AKEY_p,
                                        AKEY_q, AKEY_r, AKEY_s, AKEY_t, AKEY_u, AKEY_v, AKEY_w, AKEY_x,
                                        AKEY_y, AKEY_z };
    static const int16_t DIGITS[10][2] = {               /* 1..9, 0: as the PC's shifted symbols */
        { AKEY_1, AKEY_SHFT | AKEY_1 }, { AKEY_2, AKEY_AT }, { AKEY_3, AKEY_SHFT | AKEY_3 },
        { AKEY_4, AKEY_SHFT | AKEY_4 }, { AKEY_5, AKEY_SHFT | AKEY_5 }, { AKEY_6, AKEY_CARET },
        { AKEY_7, AKEY_SHFT | AKEY_6 }, { AKEY_8, AKEY_ASTERISK }, { AKEY_9, AKEY_SHFT | AKEY_9 },
        { AKEY_0, AKEY_SHFT | AKEY_0 } };
    if (u >= 0x04 && u <= 0x1D) return { LETTERS[u - 0x04], (int16_t)(AKEY_SHFT | LETTERS[u - 0x04]) };
    if (u >= 0x1E && u <= 0x27) return { DIGITS[u - 0x1E][0], DIGITS[u - 0x1E][1] };
    if (u >= 0x59 && u <= 0x62) {                        /* the number pad's 1..9, 0 */
        int16_t k = DIGITS[u - 0x59][0];
        return { k, k };
    }
    switch (u) {
    case 0x28: case 0x58: return { AKEY_RETURN, AKEY_RETURN };
    case 0x29: return { AKEY_ESCAPE, AKEY_ESCAPE };
    case 0x2A: return { AKEY_BACKSPACE, AKEY_BACKSPACE };
    case 0x2B: return { AKEY_TAB, AKEY_SHFT | AKEY_TAB };
    case 0x2C: return { AKEY_SPACE, AKEY_SPACE };
    case 0x2D: return { AKEY_MINUS, AKEY_UNDERSCORE };
    case 0x2E: return { AKEY_EQUAL, AKEY_PLUS };
    case 0x2F: return { AKEY_BRACKETLEFT, AKEY_BRACKETLEFT };
    case 0x30: return { AKEY_BRACKETRIGHT, AKEY_BRACKETRIGHT };
    case 0x31: return { AKEY_BACKSLASH, AKEY_BAR };
    case 0x33: return { AKEY_SEMICOLON, AKEY_COLON };
    case 0x34: return { AKEY_QUOTE, AKEY_DBLQUOTE };
    case 0x35: return { AKEY_ATARI, AKEY_ATARI };        /* ` : the inverse-video key */
    case 0x36: return { AKEY_COMMA, AKEY_LESS };
    case 0x37: return { AKEY_FULLSTOP, AKEY_GREATER };
    case 0x38: return { AKEY_SLASH, AKEY_SHFT | AKEY_SLASH };
    case 0x39: return { AKEY_CAPSTOGGLE, AKEY_CAPSTOGGLE };
    case 0x3A: return { AKEY_HELP, AKEY_HELP };          /* F1 */
    case 0x49: return { AKEY_INSERT_CHAR, AKEY_INSERT_CHAR };
    case 0x4A: return { AKEY_CLEAR, AKEY_CLEAR };        /* Home */
    case 0x4C: return { AKEY_DELETE_CHAR, AKEY_DELETE_CHAR };
    case 0x54: return { AKEY_SLASH, AKEY_SLASH };        /* the number pad's / * - + . */
    case 0x55: return { AKEY_ASTERISK, AKEY_ASTERISK };
    case 0x56: return { AKEY_MINUS, AKEY_MINUS };
    case 0x57: return { AKEY_PLUS, AKEY_PLUS };
    case 0x63: return { AKEY_FULLSTOP, AKEY_FULLSTOP };
    default:   return { -1, -1 };
    }
}

static bool usb_kbd_has(uint8_t usage) { return usb_pads_kbd_has(usage); }   /* (usb_pads.cpp) */

/* The keyboard's buttons (A8U_*): arrows, fire, the console keys, MENU. */
static uint32_t usb_kbd_buttons(void) {
    if (!usb_pads_keyboard()) return 0;
    const uint8_t *usb_kbd = usb_pads_kbd_report();
    const uint8_t mod = usb_kbd[0];
    uint32_t b = 0;
    if (!(mod & 0x11)) {                                 /* not with Ctrl: the cursor keys */
        if (usb_kbd_has(0x52)) b |= A8U_UP;
        if (usb_kbd_has(0x51)) b |= A8U_DOWN;
        if (usb_kbd_has(0x50)) b |= A8U_LEFT;
        if (usb_kbd_has(0x4F)) b |= A8U_RIGHT;
    }
    if (mod & 0x04 || mod & 0x10) b |= A8U_B;            /* Left Alt, Right Ctrl: fire (Red: B's slot) */
    if (usb_kbd_has(0x3B)) b |= A8U_OPTION;              /* F2 OPTION */
    if (usb_kbd_has(0x3C)) b |= A8U_SELECT;              /* F3 */
    if (usb_kbd_has(0x3D)) b |= A8U_START;               /* F4 */
    if (usb_kbd_has(0x45)) b |= A8U_MENU;                /* F12 MENU */
    return b;
}

/* The key typed (an AKEY_* code with SHIFT / CTRL), or -1. 5200: the keypad. */
static int usb_kbd_akey(bool is5200) {
    if (!usb_pads_keyboard()) return -1;
    const uint8_t *usb_kbd = usb_pads_kbd_report();
    const uint8_t mod = usb_kbd[0];
    const bool shift = mod & 0x22, ctrl = mod & 0x01;    /* (Right Ctrl is fire) */
    for (int i = 2; i < 8; i++) {
        uint8_t u = usb_kbd[i];
        if (!u) continue;
        if (is5200) {
            static const int16_t PAD[10] = { AKEY_5200_1, AKEY_5200_2, AKEY_5200_3, AKEY_5200_4, AKEY_5200_5,
                                             AKEY_5200_6, AKEY_5200_7, AKEY_5200_8, AKEY_5200_9, AKEY_5200_0 };
            if (u >= 0x1E && u <= 0x27) {
                if (shift && u == 0x25) return AKEY_5200_ASTERISK;   /* Shift 8 */
                if (shift && u == 0x20) return AKEY_5200_HASH;       /* Shift 3 */
                return PAD[u - 0x1E];
            }
            if (u >= 0x59 && u <= 0x62) return PAD[u - 0x59];
            if (u == 0x55) return AKEY_5200_ASTERISK;
            if (u == 0x3C) return AKEY_5200_PAUSE;                  /* F3 */
            if (u == 0x3E) return AKEY_5200_RESET;                  /* F5 */
            continue;
        }
        if (ctrl) {                                      /* the Atari's cursor keys */
            if (u == 0x52) return AKEY_CTRL | AKEY_MINUS;
            if (u == 0x51) return AKEY_CTRL | AKEY_EQUAL;
            if (u == 0x50) return AKEY_CTRL | AKEY_PLUS;
            if (u == 0x4F) return AKEY_CTRL | AKEY_ASTERISK;
        }
        UsbKey k = usb_key(u);
        if (k.plain < 0) continue;
        int code = shift ? k.shifted : k.plain;
        if (ctrl) code = (code & ~AKEY_SHFT) | AKEY_CTRL | (shift ? AKEY_SHFT : 0);
        return code;
    }
    return -1;
}

/* Core 0: everything held on the USB ports (the pad and the keyboard). */
static uint32_t usb_buttons(void) {
    static uint32_t seen = 0;
    if (usb_pads_events() != seen) {                     /* (logged here: core 0 has the serial) */
        seen = usb_pads_events();
        for (int i = 0; i < 2; i++) {
            uint16_t vid, pid;
            usb_pads_ids(i, &vid, &pid);
            if (usb_pads_connected(i)) Serial.printf("[usb] gamepad %d: %04x:%04x%c", i + 1, vid, pid, 10);
        }
        Serial.printf("[usb] gamepads %d, keyboard %s%c", usb_pads_connected(0) + usb_pads_connected(1),
                      usb_pads_keyboard() ? "connected" : "none", 10);
    }
    /* (a pad of its own player: its HOME still MENU) */
    /* (and its START + SELECT together, as the pad that is the unit's - held
     * a second, as MENU: leaves the game (a8_input_frame). Each pad's own:
     * one's START and another's SELECT is two players' keys, 2026-12-19) */
    uint32_t own = 0;
    for (int n = usb_in_game && usb1_apart ? 0 : 1; n < USB_PADS_MAX; n++) {
        const uint32_t b = padb(n);
        own |= b & A8U_MENU;
        if ((b & A8U_START) && (b & A8U_SELECT)) own |= A8U_MENU;
    }
    return (usb_in_game && usb1_apart ? 0 : padb(0)) | (usb_in_game ? 0 : usbmap_stick_dirs(0)) |
           usb_kbd_buttons() | own;
}

/* ---- a pad's analog stick in a game, by the range it reports ---------------
 * As the Joy-Con on the other devices (and the same formulas): a 5200
 * game's controller stick (pots 6 .. 114 .. 220), a paddle (Game Settings >
 * Thumbstick: Paddle; 1 .. 228, Paddle center, Settings > Paddle
 * sensitivity), else joystick directions (a 30 % dead zone) - but the
 * centre and travel are the device's own logical range (its report
 * descriptor), not learnt. Pad n (0, 1); false / 0: no analog stick. */
static bool usb_analog(int n) { return usbmap_analog(n);    /* (its profile: which stick steers) */ }
/* (An axis as -1000 .. +1000 of its range: usb_pads_axis, usb_pads.cpp.) */

static bool usb_pots(int n, int16_t *px, int16_t *py) {
    if (!usb_analog(n)) return false;
    const int x = usbmap_axis(n, 0), y = usbmap_axis(n, 1);
    *px = (int16_t)(x > 0 ? POT_CENTRE + x * (POT_MAX - POT_CENTRE) / 1000
                          : POT_CENTRE + x * (POT_CENTRE - POT_MIN) / 1000);
    *py = (int16_t)(y > 0 ? POT_CENTRE + y * (POT_MAX - POT_CENTRE) / 1000
                          : POT_CENTRE + y * (POT_CENTRE - POT_MIN) / 1000);
    return true;
}

static int16_t usb_paddle(int n) {
    static const int GAIN_PCT[A8_PADDLES_LEVELS] = { 100, 100, 100, 125, 167 };   /* (joycon_paddle's) */
    const int x = usbmap_axis(n, 0);
    int v = 114 - a8_settings_game_paddle_ofs() - x * 113 * GAIN_PCT[a8_settings.paddles] / 100 / 1000;
    return (int16_t)(v < 1 ? 1 : v > 228 ? 228 : v);
}

/* ---- a driving controller over USB / BT (2026-12-19) ----------------------
 * An iCode game adapter (2E8A:1100: Standard mode's ID over USB, the PnP ID
 * it gives over BLE) with an Atari driving controller in its port sends the
 * wheel decoded: its X axis a count, a step a click with the adapter's
 * defaults (Resolution 1, no Acceleration; Axis behaviour Circular: it
 * wraps at the ends instead of stopping there). Its changes are the wheel's
 * clicks: summed per player here while that player's 2600 port is a
 * driving controller, and vcs_host.cpp plays them out as its Gray code on
 * UP / DOWN, a click a frame - the raw A / B lines over BLE would be read
 * only at the reports' rate, and a fast turn would skip states. A pad is a
 * wheel once its X moved by a few steps (not a joystick's jump to an end);
 * then, in a driving game, its X is not stick directions (past 30 % it held
 * LEFT / RIGHT, and the car spun). */
/* (A trak-ball in its port - Game Settings > Thumbstick: Trak-ball, 2026-12-19:
 * X and Y both counts, the same way; their changes the ball's steps, summed
 * for the player whose port has the trak-ball - trak_read gives them out a
 * frame at a time. They were read as a stick's push until now: the ball
 * only drifted, by how far its counts were from the middle.) */
/* (2026-12-19, later: by how its axes behave, not its ID - a count, a
 * wheel or a paddle stays where it was left, perfectly still, anywhere; a
 * thumbstick springs back to the middle or jumps to an end. A pad counts
 * once one of its axes sat still, off the middle and short of an end, for
 * COUNT_STILL_MS: a trak-ball / wheel / paddle in an adapter's port.) */
/* (2026-12-20: or once it stepped COUNT_TICKS times in a row, one axis by a
 * click or few - COUNT_TICK_MAX - with the other perfectly still: a driving
 * controller's wheel is turned a few clicks at a time near its middle, and
 * never sat still past COUNT_OFF - the cars only took the fire button. A
 * thumbstick's push goes by many steps a report, and springs back.) */
struct WheelPad { bool have = false, seen = false; int32_t last = 0, last_y = 0; uint32_t still_since = 0;
                  int ticks = 0; int32_t tick_x = 0, tick_y = 0; };
static const uint32_t COUNT_STILL_MS = 600;
static const int COUNT_TICKS = 4, COUNT_TICK_MAX = 3;
static const int COUNT_OFF = 32, COUNT_EDGE = 115;   /* (steps of 127: off the middle, short of an end) */
static int32_t trak_counts_x = 0, trak_counts_y = 0;   /* (not yet given out; + = right / down) */
static bool trak_from_counts = false;        /* (a pad's counts this frame: its X / Y not a stick's push) */
static int trak_player = 0;                  /* (the player trak_read reads: the unit's own - set each frame) */
static WheelPad wheel_pad[USB_PADS_MAX];
static bool wheel_steers[USB_PADS_MAX];      /* its X is the wheel now: no stick directions */
static int wheel_clicks[4];                  /* per player, not yet played out (+ = X up) */
static const int WHEEL_STEP_MAX = 32;        /* more steps in one report: a joystick, not a turn */
static const int WHEEL_QUEUE_MAX = 8;
static bool usb_wheel(int n) {
    return usb_pads_connected(n) && usb_pads_analog(n) && wheel_pad[n].seen;   /* (wheel_poll: it counts) */
}
/* A paddle pair over USB / BT (2026-12-19): the same game adapter with
 * paddles in its port sends paddle A as its X, paddle B as its Y (and
 * their buttons as its buttons 1 and 2) - both of its player's port, A and
 * B; its Y was joystick UP / DOWN until now, and the BT pads had no paddle
 * at all (only USB pad 1 and 2's X did). In a paddle game (Game Settings >
 * Thumbstick: Paddle, or a 2600 paddle game by default). */
static bool usb_paddle_pair(int n) { return usb_wheel(n); }
static int16_t usb_paddle_axis(int n, int axis) {
    static const int GAIN_PCT[A8_PADDLES_LEVELS] = { 100, 100, 100, 125, 167 };   /* (joycon_paddle's) */
    const int x = usbmap_axis(n, axis);
    int v = 114 - a8_settings_game_paddle_ofs() - x * 113 * GAIN_PCT[a8_settings.paddles] / 100 / 1000;
    return (int16_t)(v < 1 ? 1 : v > 228 ? 228 : v);
}

static void wheel_poll(int n, int player) {
    WheelPad &w = wheel_pad[n];
    if (!usb_pads_connected(n) || !usb_pads_analog(n)) { w = WheelPad(); wheel_steers[n] = false; return; }
    const bool driving = player >= 0 && player < 4 && vcs_port_driving(player);
    /* (a trak-ball game, not the 2600's: any pad's counts - the game has one
     * trak-ball, on port 1; 2026-12-19: only the unit's own player's were
     * taken, and a trak-ball on an adapter's port 2 - USB 2, player 2 - was
     * stick presses) */
    const bool trak = !driving && a8_settings_game_trak();
    (void)trak_player;
    /* in the adapter's own steps, -127 .. 127: the BT bridge's axes are 16
     * bits, the adapter's value * 256 (a click was 256 counts here, and all
     * were taken for a joystick's jumps - no steering, 2026-12-19) */
    auto steps = [n](int axis, int32_t *a) -> bool {
        int32_t v, lo, hi;
        usb_pads_axis_raw(n, axis, &v, &lo, &hi);
        const int32_t span = hi - lo + 1;
        if (span < 2) return false;
        *a = (int32_t)((v * 256 + (v >= 0 ? span / 2 : -span / 2)) / span);
        return true;
    };
    auto moved = [](int32_t a, int32_t last) -> int32_t {
        int32_t d = a - last;
        if (d > 127) d -= 255;                   /* (Circular: past an end to the other, -127 .. 127) */
        else if (d < -127) d += 255;
        return d >= -WHEEL_STEP_MAX && d <= WHEEL_STEP_MAX ? d : 0;   /* (more: a joystick's jump) */
    };
    int32_t a, ay = 0;
    if (!steps(0, &a)) return;
    const bool has_y = steps(1, &ay);
    if (!w.seen && w.have) {                     /* (does it count? - still, off the middle, short of an end) */
        auto rests = [](int32_t v) { const int32_t m = v < 0 ? -v : v; return m >= COUNT_OFF && m <= COUNT_EDGE; };
        if (a == w.last && ay == w.last_y && (rests(a) || (has_y && rests(ay)))) {
            const uint32_t now = millis() | 1;
            if (!w.still_since) w.still_since = now;
            else if (now - w.still_since >= COUNT_STILL_MS) {
                w.seen = true;
#if defined(PICO_XL) && XL_DEBUG_UART
                xl_dbg("[trak] pad %d counts (x %ld, y %ld still %lu ms)\r\n", n + 1, (long)a, (long)ay,
                       (unsigned long)(now - w.still_since));
#endif
            }
        } else {
            w.still_since = 0;
        }
        const int32_t dx = a - w.last, dy = ay - w.last_y;   /* (or it ticks: one axis a click or few, the other still) */
        auto tick = [](int32_t d) { return d != 0 && d >= -COUNT_TICK_MAX && d <= COUNT_TICK_MAX; };
        if ((tick(dx) && dy == 0) || (tick(dy) && dx == 0)) {
            w.tick_x += dx;
            w.tick_y += dy;
            if (++w.ticks >= COUNT_TICKS) {
                w.seen = true;
                if (driving) {                   /* (the clicks it took to tell: the car turns by them too) */
                    int c = wheel_clicks[player] + (int)w.tick_x;
                    wheel_clicks[player] = c > WHEEL_QUEUE_MAX ? WHEEL_QUEUE_MAX : c < -WHEEL_QUEUE_MAX ? -WHEEL_QUEUE_MAX : c;
                }
                if (trak) { trak_counts_x += w.tick_x; trak_counts_y += w.tick_y; }
#if defined(PICO_XL) && XL_DEBUG_UART
                xl_dbg("[trak] pad %d counts (ticked %d, x %ld, y %ld)\r\n", n + 1, w.ticks, (long)a, (long)ay);
#endif
            }
        } else if (dx != 0 || dy != 0) {
            w.ticks = 0;
            w.tick_x = w.tick_y = 0;
        }
        if (w.seen) {                            /* (this report's steps were taken above) */
            w.last = a;
            w.last_y = ay;
            wheel_steers[n] = driving || trak;
            if (trak) trak_from_counts = true;
            return;
        }
    }
#if defined(PICO_XL) && XL_DEBUG_UART
    if (trak && w.have && w.seen && (a != w.last || ay != w.last_y)) {   /* (a trak-ball's frames: what came, what was taken) */
        int32_t v, lo, hi, vy, loy, hiy;
        usb_pads_axis_raw(n, 0, &v, &lo, &hi);
        usb_pads_axis_raw(n, 1, &vy, &loy, &hiy);
        xl_dbg("[trak] pad %d: x %ld (%ld..%ld) -> %ld, step %ld%s; y %ld (%ld..%ld) -> %ld, step %ld%s\r\n", n + 1,
               (long)v, (long)lo, (long)hi, (long)a, (long)(a - w.last), moved(a, w.last) || a == w.last ? "" : " DROPPED",
               (long)vy, (long)loy, (long)hiy, (long)ay, (long)(ay - w.last_y),
               moved(ay, w.last_y) || ay == w.last_y ? "" : " DROPPED");
    }
#endif
    if (w.have) {
        const int32_t d = moved(a, w.last), dy = has_y ? moved(ay, w.last_y) : 0;
        if (d != 0 && w.seen) {
            if (driving) {
                int c = wheel_clicks[player] + (int)d;
                wheel_clicks[player] = c > WHEEL_QUEUE_MAX ? WHEEL_QUEUE_MAX : c < -WHEEL_QUEUE_MAX ? -WHEEL_QUEUE_MAX : c;
            }
        }
        if (trak && w.seen) {
            trak_counts_x += d;
            trak_counts_y += dy;
        }
    }
    w.last = a;
    w.last_y = ay;
    w.have = true;
    wheel_steers[n] = w.seen && (driving || trak);
    if (trak && w.seen) trak_from_counts = true;
}

static uint8_t usb_stick_dirs(int n) {
    if (!usb_analog(n)) return 0;
    if (wheel_steers[n]) return 0;           /* (a wheel's X: its clicks, wheel_poll) */
    const int x = usbmap_axis(n, 0), y = usbmap_axis(n, 1);
    uint8_t d = 0;
    if (x < -300) d |= A8_LEFT;
    if (x > 300)  d |= A8_RIGHT;
    if (y < -300) d |= A8_UP;
    if (y > 300)  d |= A8_DOWN;
    return d;
}

/* Player 2's pad: what it holds (A8U_*). */
static uint32_t usb_pad2(void) { return padb(1); }

/* A pad's A8U_* as Game Settings' slots (A8_GB_* bits). */
static uint32_t usb_slots(uint32_t b) {
    uint32_t s = 0;
    if (b & A8U_B) s |= 1u << A8_GB_RED;                 /* B: the first slot (button 1's) */
    if (b & A8U_A) s |= 1u << A8_GB_GREEN;
    if (b & A8U_X) s |= 1u << A8_GB_YELLOW;
    if (b & A8U_Y) s |= 1u << A8_GB_BLUE;
    if (b & A8U_L) s |= 1u << A8_GB_SIDE_L;
    if (b & A8U_R) s |= 1u << A8_GB_SIDE_R;
    return s;
}

/* A virtual pin (or button 2 / 3's GPIO) held by the USB pad / keyboard. */
static bool usb_down(int p) {
    const uint32_t b = usb_buttons();
    if (!b) return false;
    const bool combo = (b & A8U_START) && (b & A8U_SELECT);   /* MENU */
    switch (p) {
    case VP_UP:     return b & A8U_UP;
    case VP_DOWN:   return b & A8U_DOWN;
    case VP_LEFT:   return b & A8U_LEFT;
    case VP_RIGHT:  return b & A8U_RIGHT;
    case VP_OPTION: return b & A8U_OPTION;               /* (the keyboard's F2) */
    case VP_SELECT: return (b & A8U_SELECT) && !combo;
    case VP_GREEN:  return b & A8U_A;                    /* the slots: B is Red (button 1's) */
    case VP_YELLOW: return b & A8U_X;
    case VP_BLUE:   return b & A8U_Y;
    case VP_SIDE_L: return b & A8U_L;
    case VP_SIDE_R: return b & A8U_R;
    default: break;
    }
    if (p == PIN_RED)   return b & A8U_B;
    if (p == PIN_START) return (b & A8U_START) && !combo;
    if (p == PIN_MENU)  return combo || (b & A8U_MENU);
#ifdef PICO_XL
    /* the XL's slots are the expander's buttons, not the virtual ones above */
    if (p == PIN_GREEN)     return b & A8U_A;
    if (p == PIN_YELLOW)    return b & A8U_X;
    if (p == PIN_BLUE)      return b & A8U_Y;
    if (p == PIN_SIDE_UP)   return b & A8U_L;
    if (p == PIN_SIDE_DOWN) return b & A8U_R;
    if (p == PIN_SELECT)    return (b & A8U_SELECT) && !combo;
#endif
    return false;
}

void a8_input_usb_diag(A8UsbDiag *d) {
    for (int n = 0; n < USB_PADS_MAX; n++) {   /* (2, 3: the BT pads) */
        d->pad[n] = usb_pads_connected(n);
        usb_pads_ids(n, &d->vid[n], &d->pid[n]);
        /* (as games see it: through its profile, its steering stick) */
        d->mapped[n] = usbmap_of(n) != nullptr;
        /* (its stick's directions without a profile too - a pad that steers
         * with a stick, not a hat: the BT Duo XL's lamps U D L R never lit,
         * 2026-12-19) */
        d->buttons[n] = d->mapped[n] ? padb(n) | usbmap_stick_dirs(n) : usb_pads_buttons(n) | usb_pads_stick_dirs(n);
        d->numbers[n] = usb_pads_numbers(n);
        d->raw_len[n] = (uint8_t)usb_pads_raw(n, d->raw[n]);
        d->sticks[n] = !d->pad[n] || !usb_pads_analog(n) ? 0 : usb_pads_analog2(n) ? 2 : 1;
        for (int a = 0; a < 4; a++) d->axis[n][a] = (int16_t)(a < 2 * d->sticks[n] ? usb_pads_axis(n, a) : 0);
    }
    d->keyboard = usb_pads_keyboard();
    for (int i = 0; i < 8; i++) d->kbd[i] = usb_pads_kbd_report()[i];
    d->key = usb_kbd_akey(false);
}
#endif

/* A real button (GPIO) or a key standing in for it. */
/* (or the USB pad / keyboard: A8_USB_HOST) */
#ifdef PICO_XL
/* (and the expander's buttons, virtual pins past the GPIOs and VPIN_END) */
static inline bool hw_pin(int p) { return p < VPIN_BASE || p >= XL_EXP_PIN_BASE; }
#else
static inline bool hw_pin(int p) { return p < VPIN_BASE; }
#endif
/* A device button alone (the menus: a USB pad's buttons mean other things there) */
static inline bool hw_low(int p) { return p >= 0 && hw_pin(p) && digitalRead(p) == LOW; }
static inline bool low(int p) {
#ifdef A8_USB_HOST
    return p >= 0 && ((hw_pin(p) && digitalRead(p) == LOW) || vpin_down(p) || usb_down(p));
#else
    return p >= 0 && ((hw_pin(p) && digitalRead(p) == LOW) || vpin_down(p));
#endif
}
#else
static inline bool low(int p) { return p >= 0 && digitalRead(p) == LOW; }
static inline bool hw_low(int p) { return low(p); }
#endif

/* The Duo's 5-way as joystick directions (none elsewhere). */
/* ---- the trak-ball (Game Settings > Thumbstick: Trak-ball) -----------------
 * The stick's push is the ball's speed: none within TRAK_DEAD pots of the
 * centre (a trak-ball at rest must not creep - a speed, unlike a paddle's
 * place, adds up), then rising with the square of the push, slow near the
 * centre for aiming. A direction (the D-pad, a joystick on port 1) turns it
 * at TRAK_DIGITAL. In the core's units (input.c: a frame's move x speed 3 /
 * 2, 16 a step); full push ~12 steps a frame (was ~3, TRAK_DIV 300 and
 * TRAK_DIGITAL 20: much slower than a real ball in Missile Command; 100 / 50
 * still 25 % slow, 2026-12-13). */
static const int TRAK_DEAD = 8, TRAK_DIV = 80, TRAK_DIGITAL = 62;
static int trak_speed(int p) {          /* p: a pot (6 .. 114 .. 220) */
    int d = p - POT_CENTRE;
    if (d > -TRAK_DEAD && d < TRAK_DEAD) return 0;
    d += d > 0 ? -TRAK_DEAD : TRAK_DEAD;
    return d * (d < 0 ? -d : d) / TRAK_DIV;
}
static void trak_read(a8_input_t &in, uint8_t dirs);   /* (below joycon_read) */

static uint8_t five_way(void) {
    uint8_t d = 0;
    if (low(PIN_5WAY[0])) d |= A8_UP;
    if (low(PIN_5WAY[1])) d |= A8_DOWN;
    if (low(PIN_5WAY[2])) d |= A8_LEFT;
    if (low(PIN_5WAY[3])) d |= A8_RIGHT;
    return d;
}


void a8_input_init(void) {
#ifdef A8_USB_HOST
    usb_start();                           /* the USB host ports (core 0) */
#endif
#ifdef PICO_DUO
    /* The Duo's DB9 pins 7 and 8 are switched (GameAdapterRGBPico main.cpp,
     * docs/PIN7_PIN8_CONTROL_DESIGN.md); put them in Atari mode, pin 7 =
     * +5 V (the paddles' supply) and pin 8 = ground (the joysticks' common).
     * Order matters: the ground switch (GPIO29) opens before the +5 V FETs
     * (GPIO11 low) turn on, and pin 8's +5 V side (GPIO31) is off before
     * its ground side (GPIO30) closes - either pair on at once is a short. */
    digitalWrite(29, LOW);  pinMode(29, OUTPUT); digitalWrite(29, LOW);
    digitalWrite(11, LOW);  pinMode(11, OUTPUT); digitalWrite(11, LOW);
    digitalWrite(31, LOW);  pinMode(31, OUTPUT); digitalWrite(31, LOW);
    pinMode(30, OUTPUT);    digitalWrite(30, HIGH);
#endif
#ifdef PICO_5200
    ctl5200_init();
#else
    for (auto &port : PORT_PINS)
        for (int8_t p : port) pinMode(p, INPUT_PULLUP);
    paddles_init();
#endif
    const int buttons[] = { PIN_RED, PIN_GREEN, PIN_BLUE, PIN_YELLOW, PIN_SELECT,
                            PIN_START, PIN_MENU, PIN_CLICK, PIN_SIDE_UP, PIN_SIDE_DOWN,
                            PIN_5WAY[0], PIN_5WAY[1], PIN_5WAY[2], PIN_5WAY[3], PIN_RETURN };
    for (int p : buttons) if (p >= 0) pinMode(p, INPUT_PULLUP);
#if defined(PICO_FRUITJAM) && defined(A8_HEADLESS)
    pinMode(PIN_NEXT_GAME, INPUT_PULLUP);
#endif
    if (PIN_JOY_X < 0) { axis_init(joy_x, 2048); axis_init(joy_y, 2048); return; }
    /* Joy-Con: a first guess at the centre; it keeps learning (axis_sample) */
    analogReadResolution(12);
    delay(20);                               /* let the ADC settle */
    long sx = 0, sy = 0;
    for (int i = 0; i < 32; i++) { sx += analogRead(PIN_JOY_X); sy += analogRead(PIN_JOY_Y); delay(1); }
    axis_init(joy_x, (int)(sx / 32));
    axis_init(joy_y, (int)(sy / 32));
}

/* The Joy-Con's x as paddle 1's pot: the centre is the paddle's middle,
 * full left 228, full right 1 - at Medium sensitivity and below over the
 * whole travel, High and Very high reaching the ends sooner (as a real
 * paddle: 50 % of its turn at Medium, 40, 30). */
static int16_t joycon_paddle(void) {
    static const int GAIN_PCT[A8_PADDLES_LEVELS] = { 100, 100, 100, 125, 167 };
    int v = axis_sample(joy_x), centre, half;
    axis_centre(joy_x, &centre, &half);
    /* Game Settings > Paddle center: the rest position, moved (+ = right) */
    int p = 114 - a8_settings_game_paddle_ofs()
            - (v - centre) * 113 * GAIN_PCT[a8_settings.paddles] / 100 / half;
    return (int16_t)(p < 1 ? 1 : p > 228 ? 228 : p);
}

/* One Joy-Con reading: its directions, and (pot_x/pot_y given) its
 * position as 5200 pots. */
static uint8_t joycon_read(int16_t *pot_x = nullptr, int16_t *pot_y = nullptr, int dead_x_pct = 30,
                           int dead_y_pct = 30) {
    int vx = axis_sample(joy_x), vy = axis_sample(joy_y);
    if (pot_x) *pot_x = axis_pot(joy_x, vx);
    if (pot_y) *pot_y = axis_pot(joy_y, vy);
    int8_t x = axis_dir(joy_x, vx, dead_x_pct), y = axis_dir(joy_y, vy, dead_y_pct);
    uint8_t d = 0;
    if (x < 0) d |= A8_LEFT;
    if (x > 0) d |= A8_RIGHT;
    if (y < 0) d |= A8_UP;
    if (y > 0) d |= A8_DOWN;
    return d;
}

/* The on-screen keyboard's dead zone (% of each side's travel, both
 * ways): a cursor move wants a real push (2026-12-17: 30, as in a game,
 * let it wander). */
static const int OSK_JOY_DEAD = 55;

static void trak_read(a8_input_t &in, uint8_t dirs) {
    int16_t px = POT_CENTRE, py = POT_CENTRE;
    joycon_read(&px, &py);
    int dx = trak_speed(px), dy = trak_speed(py);
#ifdef A8_USB_HOST
    int16_t ux, uy;
    if (!usb1_apart && !usb_wheel(0) && usb_pots(0, &ux, &uy)) { dx += trak_speed(ux); dy += trak_speed(uy); }   /* pad 1's analog stick */
    /* a trak-ball's counts (wheel_poll): a count a step of the core's -
     * (delta * 3) >> 1 units a frame, 16 a step (input.c, mouse speed 3);
     * what doesn't come out even carried to the next frame */
    if (trak_from_counts) {
        static int32_t owe_x = 0, owe_y = 0;     /* (units) */
        owe_x += trak_counts_x * 16;
        owe_y += trak_counts_y * 16;
        trak_counts_x = trak_counts_y = 0;
        const int32_t cx = owe_x * 2 / 3, cy = owe_y * 2 / 3;
        owe_x -= (cx * 3) >> 1;
        owe_y -= (cy * 3) >> 1;
        dx += cx;
        dy += cy;
    }
#endif
    if (!dx) dx = (dirs & A8_LEFT) ? -TRAK_DIGITAL : (dirs & A8_RIGHT) ? TRAK_DIGITAL : 0;
    if (!dy) dy = (dirs & A8_UP) ? -TRAK_DIGITAL : (dirs & A8_DOWN) ? TRAK_DIGITAL : 0;
    in.trak = 1;
    in.trak_dx = (int16_t)dx;
    in.trak_dy = (int16_t)dy;
}

#ifdef PICO_5200
/* the analog stick as a joystick: past `edge` of its travel (pot units,
 * of ~107 each way) - about a third in a game, 70 % in the menus. `edge_pos`
 * (if given) is the edge for right / down instead: that side of a 5200 pot is
 * the more sensitive one (the long charge times, ~2300 at rest to ~8850 pushed
 * hard on a bench stick), so the menus want 85 % there (2026-11-18). */
static uint8_t port_dirs(int n, int edge = 36, int edge_pos = -1) {
    int16_t x = ctl5200_pot(n, 0), y = ctl5200_pot(n, 1);
    if (x < 0) return 0;
    if (edge_pos < 0) edge_pos = edge;
    uint8_t d = 0;
    if (x < 114 - edge)     d |= A8_LEFT;
    if (x > 114 + edge_pos) d |= A8_RIGHT;
    if (y < 114 - edge)     d |= A8_UP;
    if (y > 114 + edge_pos) d |= A8_DOWN;
    return d;
}
static const int MENU_EDGE = 75;        /* left / up: 70 % of 108 */
static const int MENU_EDGE_POS = 90;    /* right / down: 85 % of 106 */
static bool port_fire(int n) { return ctl5200_fire_a(n) || ctl5200_fire_b(n); }
static bool port_fire_a(int n) { return ctl5200_fire_a(n); }
static bool port_fire_b(int n) { return ctl5200_fire_b(n); }
static void ports_poll(void) { ctl5200_poll(); }
/* keypad key (ctl5200_key) as the 5200's and as the 800's key */
static const int KEYPAD_5200[15] = {
    AKEY_5200_0, AKEY_5200_1, AKEY_5200_2, AKEY_5200_3, AKEY_5200_4, AKEY_5200_5, AKEY_5200_6,
    AKEY_5200_7, AKEY_5200_8, AKEY_5200_9, AKEY_5200_ASTERISK, AKEY_5200_HASH,
    AKEY_5200_START, AKEY_5200_PAUSE, AKEY_5200_RESET };
static const int KEYPAD_800[12] = {
    AKEY_0, AKEY_1, AKEY_2, AKEY_3, AKEY_4, AKEY_5, AKEY_6, AKEY_7, AKEY_8, AKEY_9, -1, -1 };
#else
static uint8_t port_dirs(int n, int edge = 0, int edge_pos = -1) {
    (void)edge; (void)edge_pos;
    uint8_t d = 0;
    if (low(PORT_PINS[n][0])) d |= A8_UP;
    if (low(PORT_PINS[n][1])) d |= A8_DOWN;
    if (low(PORT_PINS[n][2])) d |= A8_LEFT;
    if (low(PORT_PINS[n][3])) d |= A8_RIGHT;
    return d;
}
static bool port_fire(int n) { return low(PORT_PINS[n][4]); }
static bool port_fire_a(int n) { return port_fire(n); }
static bool port_fire_b(int n) { (void)n; return false; }
static void ports_poll(void) { paddles_poll(); }
static const int MENU_EDGE = 0;
static const int MENU_EDGE_POS = 0;
#endif

/* ---- in a game ------------------------------------------------------- */

static uint32_t menu_since = 0;           /* when MENU went down (if menu_down) */
static bool menu_down = false, menu_seen_up = false;

static bool osk_running = false;
static bool game_cfg_wanted = false;      /* the keyboard's gear key: Game Settings */

/* The device buttons held now, through the game's Game Settings. Yellow and
 * the click count for nothing while they're the Joy-Con switch (skip_yc). */
struct Mapped { bool fire, top, start, select, option, keyboard, scale; int key; uint8_t j2; };
static Mapped mapped_buttons(bool is5200, bool skip_yc) {
    Mapped m = { false, false, false, false, false, false, false, -1, 0 };
    for (int slot = 0; slot < A8_GB_COUNT; slot++) {
        if (!low(SLOT_PINS[slot])) continue;
        if (skip_yc && (slot == A8_GB_YELLOW || slot == A8_GB_CLICK)) continue;
        uint8_t a = a8_settings_game_action(slot, is5200);
        switch (a) {
        case A8_ACT_NONE:     break;
        case A8_ACT_FIRE:     m.fire = true; break;
        case A8_ACT_TOP_FIRE: m.top = true; break;
        case A8_ACT_START:    m.start = true; break;
        case A8_ACT_SELECT:   m.select = true; break;
        case A8_ACT_OPTION:   m.option = true; break;
        case A8_ACT_KEYBOARD: m.keyboard = true; break;     /* a press: open / close */
        case A8_ACT_SCALE:    m.scale = true; break;        /* a press: the next mode */
        case A8_ACT_J2_UP:    m.j2 |= A8_UP; break;          /* joystick 2 (twin-stick) */
        case A8_ACT_J2_DOWN:  m.j2 |= A8_DOWN; break;
        case A8_ACT_J2_LEFT:  m.j2 |= A8_LEFT; break;
        case A8_ACT_J2_RIGHT: m.j2 |= A8_RIGHT; break;
        default:              if (a < 0x40) m.key = a; break;   /* an AKEY_* key */
        }
    }
    return m;
}

bool a8_input_take_game_settings(void) {
    bool w = game_cfg_wanted;
    game_cfg_wanted = false;
    return w;
}

bool a8_input_has_slot(int slot) {
    return slot >= 0 && slot < A8_GB_COUNT && SLOT_PINS[slot] >= 0;
}

bool a8_input_has_joycon(void) {
#ifdef A8_USB_HOST
    if (usb_analog(0)) return true;          /* a USB pad's analog stick stands in */
#endif
    return PIN_JOY_X >= 0;
}

bool a8_input_osk_paused(void) {
    return a8_osk_is_open() && !osk_running && a8_settings.keyboard != A8_KBD_KEEP_RUNNING;
}

bool a8_input_frame(void) {
#ifdef PICO_FRUITJAM
    serial_poll();
#endif
#ifdef A8_USB_HOST
    a8_input_usb_task();
    usb_in_game = true;                      /* a pad's analog stick: the analog paths */
#endif
    a8_input_t in;
    memset(&in, 0, sizeof(in));
    for (int n = 0; n < 8; n++) in.pot[n] = A8_POT_NONE;
    /* Players (Settings > Players, the game's preset; 2026-12-18): the
     * player each controller is - pb the Joy-Con's (and the unit's buttons,
     * the on-screen keyboard's), pport a DB9 port's, pu a USB pad's (-1: no
     * one's). The defaults: port 1, the Joy-Con, pad 1 player 1; port 2,
     * pad 2 player 2 - as before. */
#ifdef PICO_XL
    const int pb = a8_settings_player_of(A8_SRC_BUILTIN);
    int pport[NUM_PORTS];
    for (int n = 0; n < NUM_PORTS; n++) pport[n] = a8_settings_player_of(A8_SRC_PORT1 + n);
    const int pu[USB_PADS_MAX] = { a8_settings_player_of(A8_SRC_USB1), a8_settings_player_of(A8_SRC_USB2),
                                   a8_settings_player_of(A8_SRC_BT1), a8_settings_player_of(A8_SRC_BT2) };   /* (BT: A8_BLE) */
#else
    const int pb = 0;
    int pport[NUM_PORTS];
    for (int n = 0; n < NUM_PORTS; n++) pport[n] = n;
#ifdef A8_USB_HOST
    const int pu[USB_PADS_MAX] = { 0, 1, 0, 1 };
#endif
#endif
    const int pj2 = (pb + 1) & 3;          /* joystick 2 of a twin-stick game: the next player */
#ifdef A8_USB_HOST
    usb1_apart = pu[0] != pb;
    /* a wheel's clicks, to its player's driving controller (wheel_poll) */
    trak_from_counts = false;
    trak_player = pb;
    for (int pad = 0; pad < USB_PADS_MAX; pad++) wheel_poll(pad, (pad == 0 && !usb1_apart) ? pb : pu[pad]);
#endif
    in.key = -1;
    uint8_t nav;                          /* moves the on-screen keyboard's cursor */
    uint8_t osk_pad_nav = 0;              /* ... and the pads of their own players' (2026-12-19) */
    bool osk_pad_fire = false;
    bool kb_level = false, scale_level = false;   /* buttons mapped to Keyboard / Next scale */
    ports_poll();
#ifdef PICO_5200
    int pad = ctl5200_key();
#endif
    if (a8_is_5200()) {
        /* the Joy-Con is controller 1's analog stick; a controller's own
         * directions count while the Joy-Con rests (input.c) */
        for (int n = 0; n < NUM_PORTS; n++) {
            const int p = pport[n];
            if (p < 0) continue;
            in.stick[p] |= port_dirs(n);
            if (port_fire_a(n)) in.trig[p] = 1;
            if (port_fire_b(n)) in.shift = 1;
        }
#ifdef PICO_5200
        for (int n = 0; n < 2; n++) {         /* the controllers' own sticks */
            in.pot[2 * n] = ctl5200_pot(n, 0);
            in.pot[2 * n + 1] = ctl5200_pot(n, 1);
        }
        if (pad >= 0) in.key = KEYPAD_5200[pad];
#else
        for (int n = 0; n < 2; n++) {         /* paddles as a 5200 controller */
            if (!paddles_present(n)) continue;
            const int pl = pport[n];          /* (its player's) */
            if (pl < 0) continue;
            for (int a = 0; a < 2; a++) {
                int16_t p = paddles_pot(n, a);   /* 1 (right) .. 228 */
                in.pot[2 * pl + a] = p > 0 ? (int16_t)(POT_MIN + (228 - p) * (POT_MAX - POT_MIN) / 227) : A8_POT_NONE;
            }
            /* their buttons are the left / right lines, not directions */
            in.trig[pl] = (in.stick[pl] & A8_LEFT) != 0;
            if (in.stick[pl] & A8_RIGHT) in.shift = 1;
            in.stick[pl] = 0;
        }
#endif
        /* the Joy-Con is controller 1's analog stick, with no dead zone (its
         * position as it is, axis_pot). Whichever was moved last steers: a
         * real controller 1 (Duo 5200) or a digital direction (a joystick on
         * port 1, the Duo's 5-way) takes over while the Joy-Con rests, and
         * the Joy-Con takes it back once it's clearly pushed (past 15 % -
         * only to tell a push from a resting stick's wander; not a dead
         * zone: from then on every bit of its movement counts). (It used to
         * count only while pushed past 15 %: a dead zone in the game.) */
        in.stick[pb] |= five_way();
        int16_t jx, jy;
        nav = in.stick[pb] | joycon_read(&jx, &jy, a8_osk_is_open() ? OSK_JOY_DEAD : 30,
                                        a8_osk_is_open() ? OSK_JOY_DEAD : 30);
#ifdef A8_USB_HOST
        const bool usb_stick = !usb1_apart && usb_pots(0, &jx, &jy);   /* pad 1's analog stick, as the Joy-Con */
        if (usb_stick) nav |= usb_stick_dirs(0);
#else
        const bool usb_stick = false;
#endif
        /* (the takeover past 30 pots, ~28 % of a side, since 2026-12-13 - was
         * 16: a resting Joy-Con a few pots off its centre must never hold
         * the D-pad off. Only who steers: once the Joy-Con steers, all of
         * its movement goes to the game, no dead zone. Paddle games take the
         * Joy-Con elsewhere, joycon_paddle.) */
        static const int TAKEOVER = 30;
        bool pushed = jx < 114 - TAKEOVER || jx > 114 + TAKEOVER || jy < 114 - TAKEOVER || jy > 114 + TAKEOVER;
        bool c1_rests = (in.pot[2 * pb] == A8_POT_NONE || in.pot[2 * pb] == 114) &&
                        (in.pot[2 * pb + 1] == A8_POT_NONE || in.pot[2 * pb + 1] == 114);
        bool other_steers = !c1_rests || (in.stick[pb] & (A8_UP | A8_DOWN | A8_LEFT | A8_RIGHT));
        static bool joy_steers = true;
        if (pushed) joy_steers = true;
        else if (other_steers) joy_steers = false;
        if (joy_steers && (PIN_JOY_X >= 0 || usb_stick)) {
            in.pot[2 * pb] = jx;
            in.pot[2 * pb + 1] = jy;
        }
        /* A digital direction (a USB pad's D-pad - PIN_5WAY -, a joystick on
         * port 1) while the analog stick rests: the stick's pots at its edges
         * that way, centre on the other axis. input.c reads the directions
         * only while both pots are exactly 114, and a pot that isn't there
         * never is - a USB pad's own analog stick at rest a few counts off,
         * a 5200 controller seen on the DB9 ports: the D-pad did nothing in
         * 5200 games on the Duo XL (2026-12-13; the Joy-Con, an analog
         * stick, worked). */
        if (!joy_steers && (in.stick[pb] & (A8_UP | A8_DOWN | A8_LEFT | A8_RIGHT))) {
            const uint8_t d = in.stick[pb];
            in.pot[2 * pb] = (d & A8_LEFT) ? POT_MIN : (d & A8_RIGHT) ? POT_MAX : POT_CENTRE;
            in.pot[2 * pb + 1] = (d & A8_UP) ? POT_MIN : (d & A8_DOWN) ? POT_MAX : POT_CENTRE;
        }
        /* Game Settings > Horizontal center: controller 1's stick x, moved
         * (+ = right) - at rest too, where the core would read 114. Not
         * while a direction is held without an analog value (the Duo's
         * 5-way): the core reads those only when both pots are at 114. */
        int hofs = a8_settings_game_paddle_ofs();
        if (hofs) {
            if (in.pot[2 * pb] != A8_POT_NONE) {
                int x = in.pot[2 * pb] + hofs;
                in.pot[2 * pb] = (int16_t)(x < POT_MIN ? POT_MIN : x > POT_MAX ? POT_MAX : x);
            } else if (!(in.stick[pb] & (A8_UP | A8_DOWN | A8_LEFT | A8_RIGHT))) {
                int x = 114 + hofs;
                in.pot[2 * pb] = (int16_t)(x < POT_MIN ? POT_MIN : x > POT_MAX ? POT_MAX : x);
            }
        }
        /* Red / click (Duo: the 5-way's press): bottom fire; Green: top
         * fire; Yellow: * - unless the game's Game Settings say otherwise
         * (2.1 defaults: Yellow nothing) */
        Mapped m = mapped_buttons(true, false);
        if (m.fire) in.trig[pb] = 1;
        if (m.top) in.shift = 1;
        if (m.key >= 0) in.key = m.key;
        if (m.j2) {                           /* controller 2's stick to the edges: */
            in.stick[pj2] |= m.j2;              /* its directions, which the core reads */
            in.pot[2 * pj2] = in.pot[2 * pj2 + 1] = A8_POT_NONE;   /* when the pots are at rest */
        }
        kb_level = m.keyboard;
        scale_level = m.scale;
        if (low(PIN_SELECT)) in.key = AKEY_5200_PAUSE;
        if (low(PIN_START))  in.key = AKEY_5200_START;
    } else {
        for (int n = 0; n < NUM_PORTS; n++) {
            const int p = pport[n];
            if (p < 0) continue;
            in.stick[p] |= port_dirs(n);
            if (port_fire(n)) in.trig[p] = 1;
        }
#ifndef PICO_5200
        for (int n = 0; n < 2; n++) {         /* paddles: A, B per port (its player's pair) */
            const int p = pport[n];
            if (p < 0) continue;
            for (int a = 0; a < 2; a++)
                if (in.pot[2 * p + a] == A8_POT_NONE) in.pot[2 * p + a] = paddles_pot(n, a);
        }
#else
        if (pad >= 0 && pad < 12) in.key = KEYPAD_800[pad];
        if (pad == 12) in.start = 1;
#endif
        /* Yellow + click: the Joy-Con as paddle 1 or joystick 1 (both
         * buttons count for nothing else until they're let go) */
        static bool combo = false;
        bool yellow = low(PIN_YELLOW), click = low(PIN_CLICK);
        if (yellow && click && !combo) {
            /* (Joystick, Paddle, Trak-ball in turn, since 2026-12-13; a
             * 2600 game: Driving for Trak-ball) */
            if (vcs_running() && a8_settings_game_paddle()) {
                a8_settings_set_game_driving(true);
                a8_display_toast("DRIVING");
            } else if (vcs_running() && a8_settings_game_driving()) {
                a8_settings_set_game_driving(false);
                a8_display_toast("JOYSTICK");
            } else if (a8_settings_game_paddle()) {
                a8_settings_set_game_trak(true);
                a8_display_toast("TRAK-BALL");
            } else if (a8_settings_game_trak()) {
                a8_settings_set_game_trak(false);
                a8_display_toast("JOYSTICK");
            } else {
                a8_settings_set_game_paddle(true);
                a8_display_toast("PADDLE");             /* (11 characters at most) */
            }
        }
        if (yellow && click) combo = true;
        else if (!yellow && !click) combo = false;
        bool joy_paddle = a8_settings_game_paddle();
#if defined(PICO_QUAD) || defined(PICO_XL)
        if (paddles_present(0)) joy_paddle = false;     /* the real ones */
#endif
        uint8_t joy = joycon_read(nullptr, nullptr, a8_osk_is_open() ? OSK_JOY_DEAD : 30,
                                  a8_osk_is_open() ? OSK_JOY_DEAD : 30) | five_way();
#ifdef A8_USB_HOST
        if (!usb1_apart) joy |= usb_stick_dirs(0);                    /* pad 1's analog stick, as the Joy-Con */
#endif
        nav = in.stick[pb] | joy;
        /* Red / click: fire; Green: OPTION; Yellow: SPACE; right side
         * (2.1 defaults: Green fire, Yellow nothing) -
         * button: RETURN (Duo: the 5-way's press is fire) - unless the
         * game's Game Settings say otherwise */
        Mapped m = mapped_buttons(false, combo);
        bool fire = m.fire;
        if (joy_paddle && !a8_osk_is_open()) {
#ifdef A8_USB_HOST
            in.pot[2 * pb] = !usb1_apart && usb_analog(0) ? usb_paddle(0) : joycon_paddle();
            if (!usb1_apart && usb_paddle_pair(0)) {     /* (a paddle pair: B as its Y, its button 2) */
                in.pot[2 * pb + 1] = usb_paddle_axis(0, 1);
                if (padb(0) & A8U_A) in.stick[pb] |= A8_RIGHT;
            }
#else
            in.pot[2 * pb] = joycon_paddle();
#endif
            if (fire) in.stick[pb] |= A8_LEFT;           /* paddle 1's button */
        } else if (a8_settings_game_trak() && !a8_osk_is_open()) {
            trak_read(in, in.stick[pb] | five_way());    /* (port 1's joystick and the D-pad too) */
            if (fire) in.trig[pb] = 1;
        } else {
            if (!a8_settings_game_stick_off()) in.stick[pb] |= joy;   /* (Thumbstick Off: the port's own) */
            if (fire) in.trig[pb] = 1;
        }
        in.start  |= low(PIN_START) || m.start;
        in.select = low(PIN_SELECT) || m.select;
        in.option = m.option;
#ifdef PICO_FRUITJAM
        if (low(VP_OPTION)) in.option = 1;          /* (the serial key, the USB keyboard's F2) */
#endif
        if (m.key >= 0) in.key = m.key;
        in.stick[pj2] |= m.j2;                  /* joystick 2 (twin-stick games) */
        kb_level = m.keyboard;
        scale_level = m.scale;

        /* Right side button (Duo: the 5-way's press): RETURN. On the Duo the
         * press is fire 1 instead — a press on a stick is expected to fire
         * (it was RETURN, which pauses many games); RETURN is on the keyboard. */
        /* (Both are now the defaults of Game Settings' slots, mapped above.) */
    }

#ifdef A8_USB_HOST
    /* Player 2's USB pad: its D-pad joystick 2 (a 5200 game: controller 2),
     * its slots through the game's map - fire to joystick 2, the rest
     * (keys, the console keys) as player 1's; Start / Select START /
     * SELECT (not MENU). */
    /* Its analog stick (by its range, as pad 1's): a 5200 game's controller
     * 2 stick; with Game Settings > Thumbstick: Paddle, paddle 2 (port 1's
     * second paddle - its button the RIGHT line, as a real pair's); else
     * joystick 2's directions. */
    /* (and pad 1, as player pu[0], when that isn't the Joy-Con's: Players,
     * 2026-12-18 - its D-pad, stick and buttons its own, as pad 2's) */
    /* (the BT pads, usb_pads 2, 3 - A8_BLE: their own players, as pad 2) */
    for (int pad = 0; pad < USB_PADS_MAX; pad++) {
        const int pp = pu[pad];
        if ((pad == 0 && !usb1_apart) || pp < 0 || !usb_pads_connected(pad)) continue;
        const uint32_t p2 = padb(pad);
        const bool is5200 = a8_is_5200();
        const bool pair = !is5200 && a8_settings_game_paddle() && usb_paddle_pair(pad) && !a8_osk_is_open();
        const bool paddle2 = !pair && pad == 1 && !is5200 && a8_settings_game_paddle() && usb_analog(1) && !a8_osk_is_open();
        uint8_t d2 = 0;
        if (p2 & A8U_UP) d2 |= A8_UP;
        if (p2 & A8U_DOWN) d2 |= A8_DOWN;
        if (p2 & A8U_LEFT) d2 |= A8_LEFT;
        if (p2 & A8U_RIGHT) d2 |= A8_RIGHT;
        int16_t x2, y2;
        if (is5200 && usb_pots(pad, &x2, &y2)) {
            const bool pushed2 = x2 < 114 - 16 || x2 > 114 + 16 || y2 < 114 - 16 || y2 > 114 + 16;
            /* (resting: only if nothing else of its player's set them - a BT
             * pad on player 1 put its centred stick over the Joy-Con's each
             * frame, and the unit's thumbstick did nothing in a 5200 game,
             * 2026-12-20) */
            const bool free2 = in.pot[2 * pp] == A8_POT_NONE;
            if (pushed2 || (!d2 && free2)) { in.pot[2 * pp] = x2; in.pot[2 * pp + 1] = y2; }
        }
        if (pair) {                                     /* its own player's pair: A, B */
            in.pot[2 * pp] = usb_paddle_axis(pad, 0);
            in.pot[2 * pp + 1] = usb_paddle_axis(pad, 1);
            if (p2 & A8U_A) in.stick[pp] |= A8_RIGHT;  /* paddle B's button */
        } else if (paddle2) in.pot[2 * pb + 1] = usb_paddle(1);   /* (the Joy-Con's paddle pair: its second) */
        else d2 |= usb_stick_dirs(pad);
        /* (the on-screen keyboard open: this pad moves its cursor and types
         * with its FIRE too - a pad of its own player opened it but couldn't
         * steer it, 2026-12-19; nav and in.trig[pb] are the keyboard's, below) */
        if (a8_osk_is_open()) {
            osk_pad_nav |= d2;
            if (p2 & A8U_B) osk_pad_fire = true;
        }
        in.stick[pp] |= d2;
        if (d2 && is5200 && in.pot[2 * pp] == A8_POT_NONE) in.pot[2 * pp] = in.pot[2 * pp + 1] = A8_POT_NONE;
        /* (a 5200 game: controller 2's D-pad as its stick's edges, as pad 1's
         * above - unless its analog stick is pushed) */
        if (d2 && is5200) {
            const bool pushed2 = usb_pots(pad, &x2, &y2) &&
                                 (x2 < 114 - 16 || x2 > 114 + 16 || y2 < 114 - 16 || y2 > 114 + 16);
            if (!pushed2) {
                in.pot[2 * pp] = (d2 & A8_LEFT) ? POT_MIN : (d2 & A8_RIGHT) ? POT_MAX : POT_CENTRE;
                in.pot[2 * pp + 1] = (d2 & A8_UP) ? POT_MIN : (d2 & A8_DOWN) ? POT_MAX : POT_CENTRE;
            }
        }
        const uint32_t slots = usb_slots(pair ? p2 & ~(uint32_t)A8U_A : p2);   /* (a pair: button 2 is B's) */
        for (int slot = 0; slot < A8_GB_COUNT; slot++) {
            if (!(slots & (1u << slot))) continue;
            uint8_t a = a8_settings_game_action(slot, is5200);
            if ((a == A8_ACT_FIRE || a == A8_ACT_TOP_FIRE) && pair) in.stick[pp] |= A8_LEFT;   /* paddle A's button */
            else if ((a == A8_ACT_FIRE || a == A8_ACT_TOP_FIRE) && paddle2) in.stick[pb] |= A8_RIGHT;   /* paddle 2's button */
            else if (a == A8_ACT_FIRE || a == A8_ACT_TOP_FIRE) in.trig[pp] = 1;
            else if (a == A8_ACT_START) { if (is5200) in.key = AKEY_5200_START; else in.start = 1; }
            else if (a == A8_ACT_SELECT) in.select = 1;
            else if (a == A8_ACT_OPTION) in.option = 1;
            /* (a pad of its own player - USB pad 2, the BT pads - opens the
             * on-screen keyboard and steps the scale too: only the unit's
             * own did, 2026-12-19) */
            else if (a == A8_ACT_KEYBOARD) kb_level = true;
            else if (a == A8_ACT_SCALE) scale_level = true;
            else if (a < 0x40 && in.key < 0) in.key = a;          /* an AKEY_* key */
        }
        /* (both together: MENU, held a second leaves the game - usb_buttons;
         * not the Atari's START and SELECT meanwhile) */
        const bool combo2 = (p2 & A8U_START) && (p2 & A8U_SELECT);
        if ((p2 & A8U_START) && !combo2) { if (is5200) in.key = AKEY_5200_START; else in.start = 1; }
        if ((p2 & A8U_SELECT) && !combo2) { if (is5200) in.key = AKEY_5200_PAUSE; else in.select = 1; }
    }
    /* a USB keyboard's key (not while the on-screen one is open); F5: the
     * Atari's RESET, once a press */
    if (!a8_osk_is_open()) {
        int k = usb_kbd_akey(a8_is_5200());
        if (k >= 0) in.key = k;
        static bool f5_was = false;
        bool f5 = usb_pads_keyboard() && usb_kbd_has(0x3E) && !a8_is_5200();
        if (f5 && !f5_was) { a8_request_warmstart(); a8_display_toast("RESET"); }
        f5_was = f5;
    }
#endif
    /* Blue: the on-screen keyboard, open / close on each press. (It used to
     * be RETURN on a tap as well, and a short first press typed a RETURN
     * before the keyboard opened.) */
    /* (Now: any button mapped to Keyboard - Blue's default, Game Settings -
     * and a MENU tap, below.) */
    static bool blue_was = true;          /* one still held from the menu: ignored */
    uint32_t t = millis();
    bool blue = kb_level;
    if (blue && !blue_was) {
        if (a8_osk_is_open()) a8_osk_close();
        else a8_osk_open();
    }
    blue_was = blue;
    /* Next scale (a mapped button): the game's own Scale, the next mode */
    static bool scale_was = true;
    if (scale_level && !scale_was) {
        a8_settings_next_scale();
        a8_display_toast(a8_screen_scale_names[a8_settings_scale_now()]);
    }
    scale_was = scale_level;

    /* The keyboard takes joystick 1 and its fire: the stick moves the
     * cursor (auto-repeat), fire types the key (held while fire is). */
    if (a8_osk_is_open()) {
        nav |= osk_pad_nav;                  /* (the other pads': above) */
        if (osk_pad_fire) in.trig[pb] = 1;
        /* Red and the click type a key whatever the game maps them to
         * (Game Settings), so a remapped Red can't lock the keyboard */
        if (low(PIN_RED) || low(PIN_CLICK) || low(PIN_SLOT_CLICK)) in.trig[pb] = 1;
        static uint8_t dirs_was = 0;
        static uint32_t repeat_at = 0;
        uint8_t dirs = nav;
        uint8_t edge = dirs & ~dirs_was;
        if (dirs && dirs == dirs_was && (int32_t)(t - repeat_at) >= 0) { edge = dirs; repeat_at = t + 120; }
        else if (edge) repeat_at = t + 350;
        dirs_was = dirs;
        int dx = (edge & A8_RIGHT) ? 1 : (edge & A8_LEFT) ? -1 : 0;
        int dy = (edge & A8_DOWN) ? 1 : (edge & A8_UP) ? -1 : 0;
        if (dx || dy) { a8_osk_move(dx, dy); pico_audio_beep(); }   /* (a move: a beep) */
        /* Typing: the game runs while fire holds the key down (at least
         * KEY_DOWN_FRAMES) and KEY_UP_FRAMES after, so it sees a whole
         * press and release; otherwise it stays paused. */
        static const int KEY_DOWN_FRAMES = 4, KEY_UP_FRAMES = 4;
        static int down_left = 0, up_left = 0, key = -1;
        static bool fire_was = false;
        bool fire_edge = in.trig[pb] && !fire_was;
        fire_was = in.trig[pb];
        if (fire_edge && a8_osk_key() == A8_OSK_DRIVE) {    /* DRV: not an Atari key */
            /* (no longer on the keyboard: Game Settings' Disk drive 1) */
            bool on = a8_toggle_drive1();
            a8_display_toast(on ? "DRIVE ON" : "DRIVE OFF");
            in.trig[pb] = 0;
            if (a8_settings.keyboard == A8_KBD_ONE_KEY) a8_osk_close();
        }
        if (fire_edge && a8_osk_key() == A8_OSK_RESET) {    /* RST: the Atari's RESET key */
            a8_request_warmstart();                         /* once (a8_platform.c) */
            a8_display_toast("RESET");
            in.trig[pb] = 0;
            a8_osk_close();                                 /* the game runs it at once */
        }
        if (fire_edge && a8_osk_key() == A8_OSK_GAME) {     /* the gear: Game Settings */
            game_cfg_wanted = true;                         /* main.cpp opens it */
            in.trig[pb] = 0;
            a8_osk_close();
        }
#ifdef A8_VCS
        /* a 2600 switch: flipped, shown on its key and as a toast */
        if (fire_edge && (a8_osk_key() == A8_OSK_VCS_LDIFF || a8_osk_key() == A8_OSK_VCS_RDIFF)) {
            const int w = a8_osk_key() == A8_OSK_VCS_RDIFF;
            vcs_toggle_difficulty(w);
            a8_osk_vcs_labels();
            a8_display_toast(w ? (vcs_difficulty_b(1) ? "R DIFF: B" : "R DIFF: A")     /* (11 characters at most) */
                               : (vcs_difficulty_b(0) ? "L DIFF: B" : "L DIFF: A"));
            in.trig[pb] = 0;
            if (a8_settings.keyboard == A8_KBD_ONE_KEY) a8_osk_close();
        }
        if (fire_edge && a8_osk_key() == A8_OSK_VCS_COLOR) {
            vcs_toggle_color();
            a8_osk_vcs_labels();
            a8_display_toast(vcs_color() ? "COLOR" : "B/W");
            in.trig[pb] = 0;
            if (a8_settings.keyboard == A8_KBD_ONE_KEY) a8_osk_close();
        }
#endif
        if (fire_edge && a8_osk_key() == A8_OSK_CTRL) {     /* CTRL: with the next key */
            a8_osk_set_ctrl(!a8_osk_ctrl());
            in.trig[pb] = 0;
        }
        if (key < 0 && in.trig[pb] && a8_osk_key() >= 0) {  /* a new key (not DRV / RST / the gear / CTRL) */
            key = a8_osk_key();
            if (a8_osk_ctrl()) {                       /* (Ctrl + T ...) */
                char t[12];
                int r, i, n;
                a8_osk_cursor(&r, &i);
                snprintf(t, sizeof t, "CTRL+%s", a8_osk_row(r, &n)[i].label);
                a8_display_toast(t);                   /* (sent: say so) */
                key |= AKEY_CTRL;
                a8_osk_set_ctrl(false);
            }
            down_left = KEY_DOWN_FRAMES;
            up_left = KEY_UP_FRAMES;
        }
        if (key >= 0) {
            if (in.trig[pb] || down_left > 0) {         /* down */
                in.key = key;
                if (down_left > 0) down_left--;
            } else if (up_left > 0) {                  /* up, the game still runs */
                up_left--;
            } else {
                key = -1;                              /* done: pause again ... */
                if (a8_settings.keyboard == A8_KBD_ONE_KEY)
                    a8_osk_close();                    /* ... or close, one key typed */
            }
        }
        osk_running = key >= 0;
        in.stick[pb] = 0;
        in.trig[pb] = 0;
        in.pot[2 * pb] = in.pot[2 * pb + 1] = A8_POT_NONE;
        in.shift = 0;
    } else {
        osk_running = false;
    }
    a8_input = in;
#if defined(PICO_XL) && defined(A8_USB_HOST) && defined(XL_DEBUG_UART)
    /* (debug build: a 2600 game's pads once a second - a wheel over BT gave
     * no steering and no fire, 2026-12-19) */
    {
        static uint32_t last_log = 0;
        if (vcs_running() && millis() - last_log >= 1000) {
            last_log = millis();
            for (int n = 0; n < USB_PADS_MAX; n++) {
                if (!usb_pads_connected(n)) continue;
                uint16_t vid, pid;
                usb_pads_ids(n, &vid, &pid);
                int32_t v, lo, hi;
                usb_pads_axis_raw(n, 0, &v, &lo, &hi);
                const UsbProfile *u = usbmap_of(n);
                xl_dbg("[wheel] pad %d %04x:%04x x %ld (%ld..%ld) btns %04x mapped %08lx player %d analog %d seen %d steers %d"
                       " profile %s fire=%d red/green=%d\r\n",
                       n, vid, pid, (long)v, (long)lo, (long)hi, usb_pads_numbers(n), (unsigned long)padb(n),
                       (n == 0 && !usb1_apart) ? pb : pu[n], usb_pads_analog(n), wheel_pad[n].seen, wheel_steers[n],
                       u ? (u->bt ? "bt" : "usb") : "none", u ? u->num[UF_FIRE] + 1 : 0, u ? u->num[UF_GREEN] + 1 : 0);
            }
            xl_dbg("[wheel] driving p1 %d p2 %d  trig %d %d  stick %02x %02x  clicks %d %d\r\n",
                   vcs_port_driving(0), vcs_port_driving(1), in.trig[0], in.trig[1],
                   in.stick[0], in.stick[1], wheel_clicks[0], wheel_clicks[1]);
        }
    }
#endif


    /* MENU held 1 s: leave the game. A press already down when the game
     * started (from the menu) counts only after it has been released.
     * 160x80 panel: a shorter press (a tap) picks the next Scale mode.
     * (Now, on every device, a tap opens / closes the on-screen keyboard,
     * so Blue is free to map; Scale is the Next scale action and Game
     * Settings > Scale.) */
    bool m = low(PIN_MENU);
    if (!m) {
        /* (2026-12-13: a tap is the next Scale mode again, shown as a
         * toast, as Pico2Arcade's MENU tap steps its Width - the keyboard
         * is Blue's (Game Settings: Keyboard, its default); with the
         * keyboard open a tap still closes it) */
        if (menu_seen_up && menu_down && millis() - menu_since < 1000) {
#if defined(PICO_FRUITJAM) && !defined(PICO_XL)
            if (true) {                    /* (the Fruit Jam: no Blue - its tap stays the keyboard) */
                if (a8_osk_is_open()) a8_osk_close();
                else a8_osk_open();
                Serial.printf("[input] MENU tap (%lu ms): keyboard %s\n",
                              (unsigned long)(millis() - menu_since), a8_osk_is_open() ? "open" : "closed");
            } else
#endif
            /* (2026-12-17: no longer the next Scale mode - Yellow's by
             * default now, Game Settings) */
            if (a8_osk_is_open()) {
                a8_osk_close();
                Serial.printf("[input] MENU tap (%lu ms): keyboard closed\n", (unsigned long)(millis() - menu_since));
            }
        }
        menu_seen_up = true; menu_down = false; return false;
    }
    if (!menu_seen_up) return false;
    uint32_t now = millis();
    /* (menu_since used to be `now | 1`, non-zero as the "down" mark: on an
     * even millisecond that is 1 ms ahead, now - menu_since wrapped to
     * 4294967295 and a tap left the game) */
    if (!menu_down) { menu_down = true; menu_since = now; }
    if (now - menu_since < 1000) return false;
    Serial.printf("[input] MENU held %lu ms: leaving the game\n", (unsigned long)(now - menu_since));
    return true;
}

/* ---- game list ------------------------------------------------------- */

static const int MENU_JOY_DEAD_X = 70;     /* % of each side's travel (30 in a game; 65 before 2026-12-17) */

/* Every menu screen polls a8_input_menu: it feeds the menus' sound, and a
 * new press of a direction (a move) beeps (pico_audio.cpp: only while the
 * menus have the sound - not in a game's menus). */
static bool menu_paging = false;      /* the game list: the side buttons page (a8_input_menu_page) */

static uint8_t menu_sound(uint8_t b) {
    static uint8_t prev = 0;
    const uint8_t mv = b & (A8M_UP | A8M_DOWN | A8M_LEFT | A8M_RIGHT);
    if (mv & ~prev) pico_audio_menu_beep();
    prev = mv;
    pico_audio_menu_poll();
#ifdef PICO_XL
    a8_settings_game_screen_poll();      /* (Sound output Auto: the speaker off with a TV on HDMI) */
#endif
    return b;
}

#ifdef A8_USB_HOST
/* The USB pads and keyboard in the menus (the Fruit Jam's and the XL's). */
/* The last menu read's BACK came from a pad's Red alone (its second
 * button: back in the pages under the game list), not MENU, HOME, START +
 * SELECT or the keyboard's Esc - the game list opens Game Settings with it
 * instead of leaving Atari 8 (2026-12-19). */
static bool menu_back_soft = false;
bool a8_input_menu_back_soft(void) { return menu_back_soft; }

static uint8_t menu_usb(uint8_t b) {
    const bool hard_back = (b & A8M_BACK) != 0;      /* (MENU, HOME, START + SELECT: before this) */
    /* the pad's A: OK; B and the keyboard's Esc / Backspace: back; X: Game
     * Settings (Green on the other devices); Enter: OK */
    /* (player 2's pad too: D-pad / stick, A, B, X, Start as player 1's) */
    /* (a pad with a profile, 2026-12-18: its FIRE - B's slot, the game's
     * fire - is OK here, not back, and its Green Green; HOME (MENU) backs
     * out. Before, FIRE did what HOME does.) */
    /* (then as pads go - FIRE, Green, Yellow being the pad's A, B, X: FIRE
     * OK, Green back, Yellow Game Settings; no row of its own for back) */
    /* (every pad so, 2026-12-19: FIRE - B's slot, button 1 by HID numbers,
     * the bottom of the four on an SNES-style pad and most BLE pads - OK,
     * Green - the right one - back; a pad without a profile had button 1
     * as back here and fire in a game) */
    auto menu_bits = [](int n, uint32_t v) -> uint32_t {
        (void)n;
        uint32_t o = v & ~(A8U_A | A8U_B);
        if (v & A8U_B) o |= A8U_A;                       /* FIRE: OK */
        if (v & A8U_A) o |= A8U_B;                       /* Green: back */
        return o;                                        /* (Yellow: X's, Game Settings) */
    };
    uint32_t u2 = 0;                                     /* (and the BT pads: A8_BLE) */
    for (int n = 1; n < USB_PADS_MAX; n++) u2 |= menu_bits(n, padb(n)) | usbmap_stick_dirs(n);
    /* (the pads' own buttons: the keyboard's fire keys share B's slot, and
     * Alt shouldn't be "back" here - the keyboard has Enter and Esc) */
    const uint32_t u = menu_bits(0, padb(0)) | (u2 & ~(A8U_START | A8U_SELECT));
    if (u2 & A8U_UP)    b |= A8M_UP;
    if (u2 & A8U_DOWN)  b |= A8M_DOWN;
    if (u2 & A8U_LEFT)  b |= A8M_LEFT;
    if (u2 & A8U_RIGHT) b |= A8M_RIGHT;
    if (u2 & A8U_START) b |= A8M_OK;
    const bool k_back = usb_pads_keyboard() && (usb_kbd_has(0x29) || usb_kbd_has(0x2A));
    if (u & A8U_A) b |= A8M_OK;
    if (((u & A8U_B) && !(u & A8U_A)) || k_back) { b &= ~A8M_OK; b |= A8M_BACK; }
    menu_back_soft = (b & A8M_BACK) && !hard_back && !k_back;
    if (u & A8U_X) b |= A8M_GREEN;
    if (usb_pads_keyboard() && (usb_kbd_has(0x28) || usb_kbd_has(0x58))) b |= A8M_OK;
    return b;
}
#else
bool a8_input_menu_back_soft(void) { return false; }
#endif

#if defined(PICO_FRUITJAM) && !defined(PICO_XL)
/* Three buttons: 1 down, 2 OK, 3 tap up / held (0.6 s) back; and the
 * serial monitor's keys. */
uint8_t a8_input_menu(void) {
    serial_poll();
#ifdef A8_USB_HOST
    a8_input_usb_task();
    usb_in_game = false;                     /* a pad's analog stick: directions here */
#endif
    uint8_t b = 0;
    static bool m_down = false;
    static uint32_t m_since = 0, up_until = 0;
    uint32_t now = millis();
    bool m = low(PIN_MENU);
    if (m && !m_down) { m_down = true; m_since = now; }
    if (!m && m_down) {
        m_down = false;
        if (now - m_since < 600) up_until = now + 60;   /* a tap: UP for a moment */
    }
    if (m_down && now - m_since >= 600) b |= A8M_BACK;
    if ((int32_t)(up_until - now) > 0) b |= A8M_UP;
    uint8_t d = port_dirs(0);
    if (d & A8_UP)    b |= A8M_UP;
    if ((d & A8_DOWN) || digitalRead(PIN_RED) == LOW) b |= A8M_DOWN;   /* button 1 (a pad's A: OK) */
    if (d & A8_LEFT)  b |= A8M_LEFT;
    if (d & A8_RIGHT) b |= A8M_RIGHT;
    if (low(PIN_START) || port_fire(0)) b |= A8M_OK;
    if (low(PIN_SELECT)) b |= A8M_ALT;
#ifdef A8_USB_HOST
    b = menu_usb(b);
#else
    if (low(PIN_GREEN)) b |= A8M_GREEN;
#endif
    return menu_sound(b);
}
#else
/* (The XL PCB too: its device buttons through hw_low - alone, a USB pad's
 * buttons are read the Fruit Jam's way by menu_usb; its D-pad / stick and
 * the serial monitor's arrows come in through five_way.) */
uint8_t a8_input_menu(void) {
#ifdef PICO_XL
    serial_poll();
    a8_input_usb_task();
    usb_in_game = false;                     /* a pad's analog stick: directions here */
#endif
    uint8_t b = 0;
    ports_poll();
    /* left / right change values in Settings: the Joy-Con needs a firm push */
    /* (the Joy-Con pushed on a slant: up / down alone, not left / right as
     * well - the game list changed tabs on the way up / down, 2026-12-17) */
    uint8_t jc = joycon_read(nullptr, nullptr, MENU_JOY_DEAD_X);
    if (jc & (A8_UP | A8_DOWN)) jc &= (uint8_t)~(A8_LEFT | A8_RIGHT);
    uint8_t d = port_dirs(0, MENU_EDGE, MENU_EDGE_POS) | jc | five_way();
    if ((d & A8_UP)   || (!menu_paging && hw_low(PIN_SIDE_UP)))   b |= A8M_UP;
    if ((d & A8_DOWN) || (!menu_paging && hw_low(PIN_SIDE_DOWN))) b |= A8M_DOWN;
    if (d & A8_LEFT)  b |= A8M_LEFT;
    if (d & A8_RIGHT) b |= A8M_RIGHT;
#if defined(PICO_XL) && defined(A8_MENU_MUSIC)
    {   /* the Joy-Con's click: the menus' next song (2026-12-17; was OK - Red,
         * a joystick's fire, START still are) */
        static bool click_was = true;            /* (one held from before: not a press) */
        const bool click = hw_low(PIN_CLICK);
        if (click && !click_was) pico_audio_menu_next_song();
        click_was = click;
    }
    if (port_fire(0) || hw_low(PIN_RED) || hw_low(PIN_START) ||
#else
    if (port_fire(0) || hw_low(PIN_RED) || hw_low(PIN_CLICK) || hw_low(PIN_START) ||
#endif
        (PIN_RETURN != PIN_SIDE_DOWN && hw_low(PIN_RETURN))) b |= A8M_OK;    /* Duo: the 5-way's press */
    if (hw_low(PIN_MENU)) b |= A8M_BACK;
    if (hw_low(PIN_SELECT)) b |= A8M_ALT;
    if (hw_low(PIN_GREEN)) b |= A8M_GREEN;
#ifdef PICO_XL
    if (vpin_down(VP_FIRE)) b |= A8M_OK;     /* the serial monitor's space */
    if (vpin_down(VP_SELECT)) b |= A8M_ALT;
    if (port_fire(1)) b |= A8M_OK;           /* (a joystick on port 2 too) */
    {   /* the pads' Start + Select / the keyboard's F12: back, as in a game */
        const uint32_t u = padb(0);
        /* (START + SELECT on any pad: USB pad 2's, the BT pads' too, 2026-12-19) */
        bool combo = (u & A8U_START) && (u & A8U_SELECT);
        for (int n = 1; n < USB_PADS_MAX; n++) {
            const uint32_t o = padb(n);
            if ((o & A8U_START) && (o & A8U_SELECT)) combo = true;
        }
        if (combo || ((usb_kbd_buttons() | u | padb_others()) & A8U_MENU)) b |= A8M_BACK;
        else if (u & A8U_START) b |= A8M_OK;
        else if (u & A8U_SELECT) b |= A8M_ALT;
    }
    b = menu_usb(b);
#endif
    return menu_sound(b);
}

#endif

void a8_input_menu_paging(bool on) { menu_paging = on; }

uint8_t a8_input_menu_page(void) {
    uint8_t b = 0;
    if (hw_low(PIN_SIDE_UP))   b |= A8M_LEFT;
    if (hw_low(PIN_SIDE_DOWN)) b |= A8M_RIGHT;
#ifdef A8_USB_HOST
    const uint32_t u = padb(0) | padb_others();   /* a pad's L / R */
    if (u & A8U_L) b |= A8M_LEFT;
    if (u & A8U_R) b |= A8M_RIGHT;
#endif
    return b;
}

/* The game list's Blue: a favourite or not (the button only - a pad's Y
 * is Yellow there). */
bool a8_input_menu_blue(void) { return hw_low(PIN_BLUE); }

bool a8_input_menu_yellow(void) {
    bool y = hw_low(PIN_YELLOW);
#ifdef A8_USB_HOST
    if ((padb(0) | padb_others()) & A8U_Y) y = true;
#endif
    return y;
}

/* ---- controller test (a8_ctltest.cpp) ---------------------------------- */

void a8_input_joycon_diag(int raw[2], int centre[2], int lo[2], int hi[2], int16_t pot[2]) {
#ifdef A8_USB_HOST
    /* (only where there's no thumbstick - the Fruit Jam: on the Duo XL a
     * USB pad 1 with a stick took the thumbstick's box, and it never moved,
     * 2026-12-19) */
    if (joy_x.pin < 0 && usb_analog(0)) {    /* a USB pad's analog stick: as reported, its range */
        for (int a = 0; a < 2; a++) {
            int32_t v, lmin, lmax;
            usb_pads_axis_raw(0, a, &v, &lmin, &lmax);
            raw[a] = (int)v;
            lo[a] = (int)lmin;
            hi[a] = (int)lmax;
            centre[a] = (int)((lmin + lmax) / 2);
        }
        usb_pots(0, &pot[0], &pot[1]);
        return;
    }
#endif
    JoyAxis *axes[2] = { &joy_x, &joy_y };
    for (int a = 0; a < 2; a++) {
        raw[a] = axis_sample(*axes[a]);
        int half;
        axis_centre(*axes[a], &centre[a], &half);
        lo[a] = axes[a]->lo;
        hi[a] = axes[a]->hi;
        pot[a] = axis_pot(*axes[a], raw[a]);
    }
}

bool a8_input_button(int which) {
#ifdef A8_USB_HOST
    /* (a screen polling only this - Controller test - must keep the USB
     * reports coming, or a pad's last one, "held", never changes: waiting
     * for MENU's release hung there) */
    a8_input_usb_task();
#endif
    static const int PINS[A8B_COUNT] = { PIN_RED, PIN_GREEN, PIN_BLUE, PIN_YELLOW,
                                         PIN_START, PIN_SELECT, PIN_CLICK, PIN_MENU,
                                         PIN_SIDE_UP, PIN_SIDE_DOWN };
    return which >= 0 && which < A8B_COUNT && low(PINS[which]);
}

uint8_t a8_input_port_dirs(int n, bool *fire) {
    ports_poll();
    if (n < 0 || n >= NUM_PORTS) { *fire = false; return 0; }
    *fire = port_fire(n);
    return port_dirs(n);
}

int a8_input_num_ports(void) { return NUM_PORTS; }

uint8_t a8_input_five_way(bool *press) {
    *press = PIN_RETURN != PIN_SIDE_DOWN && low(PIN_RETURN);
    return five_way();
}

#if defined(PICO_FRUITJAM) && defined(A8_HEADLESS)
/* Button 3 pressed (a new press, 30 ms debounce). */
bool a8_input_next_game(void) {
    static bool was_down = true;           /* held at start: not a press */
    static uint32_t since = 0;
    bool down = low(PIN_NEXT_GAME);
    uint32_t now = millis();
    if (down != was_down) {
        if (!since) since = now;
        if (now - since < 30) return false;
        was_down = down;
        since = 0;
        return down;
    }
    since = 0;
    return false;
}
#endif

#ifdef A8_USB_HOST
/* Settings > Players > Set up a USB pad (a8_usbmap.h) */
#define A8_USBMAP_SCREEN 1
#include "a8_usbmap_impl.h"
#endif

#ifdef A8_BLE
/* Settings > Players > Bluetooth pads (a8_ble.h) */
#define A8_BLE_SCREEN 1
#include "a8_ble_impl.h"
#endif

uint8_t a8_input_pads_connected(void) {
    uint8_t m = 0;
#ifdef A8_USB_HOST
    for (int n = 0; n < USB_PADS_MAX && n < 8; n++) if (usb_pads_connected(n)) m |= 1u << n;
#endif
    return m;
}

bool a8_input_battery(int *pct, bool *charging, bool *full) {
#ifdef A8_BLE
    if (!ble_present() || (ble.pflags & 0x20)) return false;   /* (bit 5: no battery) */
    *pct = ble.batt_pct > 100 ? 100 : ble.batt_pct;
    *charging = (ble.pflags & 0x02) != 0;
    *full = (ble.pflags & 0x04) != 0;
    return true;
#else
    (void)pct; (void)charging; (void)full;
    return false;
#endif
}

int a8_input_pad_battery(int bt) {
#ifdef A8_BLE
    if (bt < 0 || bt > 1) return -1;
    int s = bt;
    if (ble_extra_of >= 0 && bt == 1 - ble_extra_of) s = ble_extra_of;   /* (a two-pad device's second: its battery) */
    if (!ble.slot[s].mounted && s == bt) return -1;
    const uint8_t b = ble.slot[s].batt;
    return b > 100 ? -1 : b;
#else
    (void)bt;
    return -1;
#endif
}

int a8_input_wheel_take(int player) {
#ifdef A8_USB_HOST
    if (player < 0 || player > 3) return 0;
    const int c = wheel_clicks[player];
    wheel_clicks[player] = 0;
    return c;
#else
    (void)player;
    return 0;
#endif
}
