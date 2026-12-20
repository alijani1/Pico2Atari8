/* a8_input.h - the device's controls, for the game list and for the game. */
#ifndef A8_INPUT_H
#define A8_INPUT_H

#include <stddef.h>
#include <stdint.h>

/* Game list buttons (a8_input_menu) */
#define A8M_UP    0x01
#define A8M_DOWN  0x02
#define A8M_LEFT  0x04
#define A8M_RIGHT 0x08
#define A8M_OK    0x10
#define A8M_BACK  0x20
#define A8M_ALT   0x40     /* SELECT: start the game as a 400/800 */
#define A8M_GREEN 0x80     /* Green: the game's Game Settings (a8_gamecfg.cpp) */
/* the last a8_input_menu()'s A8M_BACK was a pad's Red alone (back in a
 * page; the game list: Game Settings, not leaving Atari 8) */
bool a8_input_menu_back_soft(void);
/* (the Duo XL and the Quad: their Green button is the first slot - FIRE,
 * OK - and Red the second, 2026-12-19, as the adapter's button 0; the
 * slots' names on screen swapped to match) */
#if defined(PICO_XL) || defined(PICO_QUAD)
#define A8_GREEN_FIRE 1
#endif

void    a8_input_init(void);
/* Fill a8_input for the next frame. True = MENU held: leave the game. */
bool    a8_input_frame(void);
/* The on-screen keyboard is open and no key is being typed: hold the game. */
bool    a8_input_osk_paused(void);
uint8_t a8_input_menu(void);
/* Yellow (the device's, a USB pad's Y) is down: the game list's next tab.
 * Read after a8_input_menu (which polls the USB pads). */
bool    a8_input_menu_yellow(void);
bool    a8_input_menu_blue(void);      /* the game list: Blue (a favourite) */
/* The game list: the side (shoulder) buttons page instead of moving a row -
 * on, a8_input_menu leaves them out and a8_input_menu_page gives them as
 * A8M_LEFT (L) / A8M_RIGHT (R). */
void    a8_input_menu_paging(bool on);
uint8_t a8_input_menu_page(void);

/* The on-screen keyboard's gear key was picked: open Game Settings (once). */
bool    a8_input_take_game_settings(void);
/* Game Settings: this device has the button (A8_GB_*) / a Joy-Con. */
bool    a8_input_has_slot(int slot);
bool    a8_input_has_joycon(void);

/* Controller test (a8_ctltest.cpp): the Joy-Con's raw reading, its centre
 * and the range seen so far, and as a 5200 pot (A8_POT_NONE at rest); the
 * device buttons; a port's directions and fire. */
enum { A8B_RED, A8B_GREEN, A8B_BLUE, A8B_YELLOW, A8B_START, A8B_SELECT, A8B_CLICK, A8B_MENU,
       A8B_SIDE_L, A8B_SIDE_R,     /* Quad only */
       A8B_COUNT };
void    a8_input_joycon_diag(int raw[2], int centre[2], int lo[2], int hi[2], int16_t pot[2]);
bool    a8_input_button(int which);
#ifdef A8_USB_HOST
/* The Fruit Jam's USB host ports (a8_input.cpp): the task (core 0: the
 * input polling calls it; a8_input_init starts the host); and for
 * Controller test, what is plugged in and held. */
void    a8_input_usb_task(void);
/* After a flash write (a8_flash.cpp): the ports are power-cycled. */
void    a8_input_usb_flash_written(void);
enum { A8U_UP = 1, A8U_DOWN = 2, A8U_LEFT = 4, A8U_RIGHT = 8, A8U_A = 16, A8U_B = 32, A8U_X = 64,
       A8U_Y = 128, A8U_L = 256, A8U_R = 512, A8U_SELECT = 1024, A8U_START = 2048,
       A8U_OPTION = 4096, A8U_MENU = 8192 };    /* (the last two: the keyboard's F2, F12) */
/* (pads 0, 1 the USB ports', 2, 3 the BT pads - A8_BLE, 2026-12-19:
 * usb_pads' USB_PADS_MAX) */
#define A8_DIAG_PADS 4
struct A8UsbDiag {
    bool pad[A8_DIAG_PADS], keyboard;   /* player 1's, player 2's pad */
    uint16_t vid[A8_DIAG_PADS], pid[A8_DIAG_PADS];
    uint32_t buttons[A8_DIAG_PADS];     /* A8U_* (through its profile, if it has one: 2026-12-18) */
    bool mapped[A8_DIAG_PADS];          /* it has a profile (Settings > Players > Set up a USB pad) */
    uint16_t numbers[A8_DIAG_PADS];     /* its buttons 1-16 held (bit n - 1; read by its layout) */
    uint8_t raw[A8_DIAG_PADS][16], raw_len[A8_DIAG_PADS];   /* their last reports */
    /* (2026-12-19) its analog axes, -1000 .. +1000 of their range: X, Y (the
     * left stick; an iCode adapter's paddle pair: A, B), the right stick's
     * X, Y; sticks: 0 none, 1 the left, 2 both */
    int16_t axis[A8_DIAG_PADS][4];
    uint8_t sticks[A8_DIAG_PADS];
    uint8_t kbd[8];               /* the keyboard's last report */
    int key;                      /* the Atari key it types now, or -1 */
};
void    a8_input_usb_diag(A8UsbDiag *d);
#endif
#ifdef PICO_XL
/* A part of the Atari screen buffer that is idle while the game list and
 * its settings are up (a8_menu_pick), for buffers the menus need now and
 * then - not the heap, ~2 KB is left there on the Duo XL with HDMI, the LCD
 * and the BT pads (2026-12-19). nullptr once a game is picked (a zip's
 * unpacking and the game use the buffer then). In the buffer: the card's
 * sector and ROM paths (0-8 KB), the scan's zip directory (8-24.6 KB), the
 * game list (39 KB on); these between. */
static const size_t A8_SCRATCH_USBMAP  = 25600;   /* a8_usbmap: the profiles' text (2 KB) */
static const size_t A8_SCRATCH_BLE_MAP = 27648;   /* a8_ble: a pad's report map (1 KB) */
static const size_t A8_SCRATCH_BLE_RES = 28672;   /* a8_ble: the pairing scan's list (512 bytes) */
static const size_t A8_SCRATCH_COVERS  = 29184;   /* a8_covers: the covers known (4.5 KB; its cache: the zip
                                                   * directory's place, after the scan) */
static const size_t A8_SCRATCH_END     = 33792;
uint8_t *a8_menu_scratch(size_t at, size_t len);
#endif
uint8_t a8_input_port_dirs(int n, bool *fire);
int     a8_input_num_ports(void);
/* The Duo Ultimate's 5-way (A8_UP ... directions; *press = its press);
 * 0 / false elsewhere. */
uint8_t a8_input_five_way(bool *press);
#if defined(PICO_FRUITJAM) && defined(A8_HEADLESS)
/* The Fruit Jam's button 3 was pressed: go to the next game (headless). */
bool    a8_input_next_game(void);
#endif

#endif

/* The menus' status bar (2026-12-19): which pads are connected - bit n:
 * usb_pads n (USB pad 1, 2, BT pad 1, 2) - and (A8_BLE: the bridge says)
 * the unit's battery: false with none known; *pct 0-100, *charging, *full. */
uint8_t a8_input_pads_connected(void);
bool    a8_input_battery(int *pct, bool *charging, bool *full);
/* a pad's own battery (A8_BLE: BT pad n - 0, 1 - as its pad reports it,
 * bridge 1.37+): 0-100, -1 not known */
int     a8_input_pad_battery(int bt);
/* A driving controller over USB / BT (an iCode adapter's wheel, 2026-12-19):
 * the clicks it turned for player n (0-3) since the last call, + = its X
 * up; cleared. Only while that player's 2600 port is a driving controller. */
int     a8_input_wheel_take(int player);
