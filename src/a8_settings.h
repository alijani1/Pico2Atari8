/* a8_settings.h - the Settings screen and the choices it keeps. */
#ifndef A8_SETTINGS_H
#define A8_SETTINGS_H

#include "a8_scale.h"                /* A8_SCALE_*: Scale on the 160x80 panel */

/* On-screen keyboard modes */
enum { A8_KBD_ONE_KEY = 0,        /* paused; the first key typed is sent and closes it */
       A8_KBD_AUTO_PAUSE,         /* paused; each key runs the game briefly; Blue closes */
       A8_KBD_KEEP_RUNNING,       /* the game keeps running */
       A8_KBD_MODES };

/* Paddle sensitivity (Quad): how much of the paddle's turn spans 1..228 */
enum { A8_PADDLES_VERY_LOW = 0,   /* all of it */
       A8_PADDLES_LOW,            /* 75 % */
       A8_PADDLES_MEDIUM,         /* 50 % */
       A8_PADDLES_HIGH,           /* 40 % */
       A8_PADDLES_VERY_HIGH,      /* 30 % */
       A8_PADDLES_LEVELS };

struct A8Settings {
    int  keyboard;                /* A8_KBD_* */
    bool fps;                     /* FPS overlay */
    bool machine_800;             /* default machine: false = 800XL, true = 400/800 */
    bool pal;                     /* TV system: false = NTSC */
    int  paddles;                 /* A8_PADDLES_*: paddle sensitivity (Quad) */
    int  scale;                   /* A8_SCALE_*: how the picture is shrunk (160x80 panel) */
    int  screen_mode;             /* the Fruit Jam's HDMI mode (a8_display_hdmi_mode_name) */
    int  sound_out;               /* the Fruit Jam's sound: pico_audio_set_sound_output */
    int  game_screen;             /* the Duo XL's Game screen: A8_GAMESCR_* */
    int  list_tab;                /* the game list's tab (a8_menu.cpp: All, 800, 5200, 2600) */
};
/* The game list's tab, kept for the next start: saved now if it changed
 * (the game list, as a game is picked). */
void a8_settings_save_list_tab(int tab);

/* Settings > Game screen (the Duo XL): where a game goes. Auto: HDMI only
 * when a TV answers on the HDMI port (DDC), else both; HDMI only: the LCD
 * not sent the game (its SPI traffic made the TV drop out); Both: both. */
enum { A8_GAMESCR_AUTO, A8_GAMESCR_HDMI, A8_GAMESCR_BOTH, A8_GAMESCRS };
/* At a game's start: the LCD beside HDMI in it (Game screen; Auto asks the TV). */
bool a8_settings_lcd_in_game(void);
void a8_settings_game_screen_poll(void);   /* Auto in a game: follow the HDMI cable */

extern A8Settings a8_settings;

void a8_settings_load(void);      /* from flash (defaults if none): at boot */
void a8_settings_screen(void);    /* the Settings screen; saves on the way out if changed */
/* Settings for every game, also in Game Settings (so a game needn't be
 * left for them): Volume, and the Fruit Jam's Sound output. Applied at
 * once; the output is saved with the game's settings when it ends. */
void a8_settings_volume_step(int dir);         /* -1 / +1: 10 % down / up */
const char *a8_settings_sound_name(int o);
void a8_settings_sound_step(int dir);          /* -1 / +1: the previous / next output */

/* Per game (by its path in the game list): the Joy-Con as paddle 1 instead
 * of joystick 1 (400/800/XL games; Yellow + click switches, a8_input.cpp). */
void a8_settings_set_game(const char *path);   /* the game being started */
bool a8_settings_game_paddle(void);
void a8_settings_set_game_paddle(bool on);     /* kept in RAM until ... */
/* ... or as a trak-ball (a CX22 in trak-ball mode, for games that read one):
 * one or the other, setting one clears the paddle / trak-ball */
bool a8_settings_game_trak(void);
void a8_settings_set_game_trak(bool on);
/* A 2600 game: the Joy-Con as a driving controller (Indy 500) - the
 * Thumbstick's third mode for it (Trak-ball's for an 8-bit game). */
bool a8_settings_game_driving(void);
void a8_settings_set_game_driving(bool on);
/* A 2600 paddle / driving game (its database entry, or the core's guess):
 * the Joy-Con as that unless the Thumbstick was picked for the game - for
 * this start, not saved; a8_settings_game_stick_auto() true until it's
 * picked (Game Settings shows it in green). */
void a8_settings_game_default_stick(bool driving);
/* The Thumbstick is the database's default (Game Settings: green - one of
 * the choices; picking it follows the database again). */
bool a8_settings_game_stick_auto(void);
/* The database's default: 0 none, 1 Paddle, 2 Driving (a game running, or
 * looked up from the game list: a8_settings_game_default_stick). */
int  a8_settings_game_stick_default(void);
/* Thumbstick Off: the Joy-Con, the D-pad and USB pad 1's stick not on port 1
 * in the game (the on-screen keyboard still moves with them) - a real
 * controller there alone. */
bool a8_settings_game_stick_off(void);
/* A favourite (the game list's FAV tab; Game Settings > Favorite) - the
 * game a8_settings_set_game picked / any game's by its path. */
bool a8_settings_game_fav(void);
void a8_settings_set_game_fav(bool on);

/* Players (the Duo XL, 2026-12-18): which Atari player (0..3; -1 none)
 * each controller is. Settings > Players holds the map for every game;
 * a game's Game Settings > Players may change it: Swap 1-2, or the USB
 * pads as players 3 and 4 (the 400/800 and the 5200 have four ports; the
 * XL / XE and the 2600 two - a player past them does nothing). */
/* (BT1 / BT2: the Bluetooth pads - a8_ble.h, the Duo XL's A8_BLE; 2026-12-19) */
enum { A8_SRC_PORT1, A8_SRC_PORT2, A8_SRC_BUILTIN, A8_SRC_USB1, A8_SRC_USB2, A8_SRC_BT1, A8_SRC_BT2, A8_SRCS };
enum { A8_PLAYERS_DEFAULT, A8_PLAYERS_SWAP, A8_PLAYERS_USB34, A8_PLAYER_PRESETS };
int  a8_settings_player(int src);                 /* the map for every game */
int  a8_settings_player_default(int src);         /* ... as it comes */
void a8_settings_set_player(int src, int player);
/* Settings > Controllers > Two-pad BT devices (2026-12-19): a BT device
 * with two pads' reports (the Duo XL as a BT pad) as BT pad 1 and 2 - on;
 * off: its first pad only, the other BT slot free for another pad. */
bool a8_settings_bt_multi(void);
/* Settings > List style (2026-12-19, A8_UI_FONTS builds): the game list as
 * 5 two-line rows (0, the default) or 3 cards - the game before, the one
 * picked (large), the one after (1). Saved with the settings. */
enum { A8_LIST_ROWS = 0, A8_LIST_CARDS = 1 };
int a8_settings_list_style(void);
/* Settings > Menu music: on (Process covers pauses it, a8_menu.cpp) */
bool a8_settings_menu_music(void);
void a8_settings_set_bt_multi(bool on);
int  a8_settings_player_of(int src);              /* this game's: its preset applied */
int  a8_settings_game_players(void);              /* A8_PLAYERS_* */
void a8_settings_set_game_players(int preset);
const char *a8_settings_players_name(int preset);
void a8_settings_players_screen(void);            /* Settings > Players (saves nothing: the caller) */
void a8_settings_controllers_screen(void);        /* Settings > Controllers: pairing, a pad's buttons, Controller test */
/* Settings as the game list's gear tab (2026-12-19: the tabs stay shown;
 * a8_menu.cpp draws and drives the rows). FIRE on a row with a value
 * highlights it - LEFT / RIGHT change it - and FIRE again (or MENU, up,
 * down) ends that, saved; FIRE on a page (Players, Controllers, Controller
 * test) opens it. LEFT / RIGHT otherwise: the tabs. */
int  a8_settings_tab_rows(void);
void a8_settings_tab_draw_row(int i, int x, int y, int w, int h, int font, bool sel, bool editing);
int  a8_settings_tab_ok(int i);                   /* 1: a value to change now; 2: a page was open (redraw);
                                                   * 3: Process covers - the game list's to do (a8_menu.cpp) */
void a8_settings_tab_change(int i, int dir);
void a8_settings_tab_done(int i, bool fire);      /* editing ended (FIRE: Screen mode tries the one picked) */
const char *a8_settings_tab_hint(int i, bool editing);
bool a8_settings_path_fav(const char *path);
/* The game list's icons (2026-12-19): A8_GI_CUSTOM - its own Game Settings
 * saved -, and A8_GI_TYPE: the controller its Thumbstick is set to
 * (A8_GI_NONE: not set - a 2600 game's database, else a joystick). */
enum { A8_GI_NONE = 0, A8_GI_STICK = 1, A8_GI_PADDLE = 2, A8_GI_DRIVING = 3, A8_GI_TRAK = 4,
       A8_GI_TYPE = 0x07, A8_GI_CUSTOM = 0x80 };
uint8_t a8_settings_path_info(const char *path);
void a8_settings_set_game_stick_off(bool on);
void a8_settings_save_game(void);              /* ... the game ends (if it changed) */

/* Game Settings (a8_gamecfg.cpp), per game like the Joy-Con mode: what
 * each device button does. Blue, START, SELECT, MENU and the sticks stay
 * fixed. The "click" slot is the Joy-Con's click, or the Duo's 5-way press;
 * the side buttons are the Quad's. */
enum { A8_GB_RED, A8_GB_GREEN, A8_GB_YELLOW, A8_GB_CLICK, A8_GB_SIDE_L, A8_GB_SIDE_R,
       A8_GB_BLUE,                /* (added last: the stored order) - Keyboard by default */
       A8_GB_COUNT };
/* A button's action: an AKEY_* key with no SHIFT / CTRL (0x00 - 0x3F; on a
 * 5200 the keypad's AKEY_5200_*), or one of these. */
#define A8_ACT_NONE     0xF0
#define A8_ACT_FIRE     0xF1      /* joystick 1's fire (paddle 1's button in paddle mode;
                                     a 5200's bottom fire) */
#define A8_ACT_TOP_FIRE 0xF2      /* a 5200's top fire */
#define A8_ACT_START    0xF3      /* 400/800/XL console keys */
#define A8_ACT_SELECT   0xF4
#define A8_ACT_OPTION   0xF5
#define A8_ACT_KEYBOARD 0xF6      /* the on-screen keyboard: open / close (Blue's default) */
#define A8_ACT_SCALE    0xF7      /* the next picture Scale mode (the game's own) */
#define A8_ACT_J2_UP    0xF8      /* joystick 2 (a 5200: controller 2's stick) up ... */
#define A8_ACT_J2_DOWN  0xF9
#define A8_ACT_J2_LEFT  0xFA
#define A8_ACT_J2_RIGHT 0xFB      /* ... right: twin-stick games (Robotron) */
#define A8_ACT_DEFAULT  0xFF      /* stored: the button's default */
uint8_t a8_settings_game_action(int slot, bool is5200);     /* never A8_ACT_DEFAULT */
uint8_t a8_settings_default_action(int slot, bool is5200);
void    a8_settings_set_game_action(int slot, bool is5200, uint8_t act);
bool    a8_settings_game_buttons_custom(bool is5200);       /* any button not on its default */
void    a8_settings_game_reset(void);                       /* everything back to defaults */
/* Disk drive 1 switched off once the game has loaded (a8_platform.c,
 * a8_drive1_auto_off_poll) - for the few disk games that won't start
 * while a drive answers. */
bool    a8_settings_game_drive_off(void);
void    a8_settings_set_game_drive_off(bool on);
/* The machine for this game: A8_MACH_DEFAULT = Settings > Default machine
 * (SELECT in the list still starts the other one). */
enum { A8_MACH_DEFAULT = 0, A8_MACH_XL, A8_MACH_800, A8_MACH_COUNT };
int     a8_settings_game_machine(void);
void    a8_settings_set_game_machine(int m);
/* The Joy-Con paddle's centre (at rest), moved by this much of the pot's
 * range: + = to the right. The pot runs 1 (right) .. 228 (left), centre
 * 114, so -A8_PADDLE_OFS_MAX .. +A8_PADDLE_OFS_MAX.
 * In a 5200 game ("Horizontal center"): controller 1's stick x (6 left ..
 * 114 .. 220 right), + = to the right as well (a8_input.cpp). */
#define A8_PADDLE_OFS_MAX 113
int     a8_settings_game_paddle_ofs(void);
void    a8_settings_set_game_paddle_ofs(int ofs);
/* Picture Scale: Settings > Scale is the default; a game can have its own
 * (Game Settings, and the Next scale action). */
int  a8_settings_scale_now(void);              /* the mode in use: the game's, or the default */
int  a8_settings_game_scale(void);             /* 0 = the default, else mode + 1 */
void a8_settings_set_game_scale(int s);
void a8_settings_next_scale(void);             /* the game's own: the next mode (saved as above) */

#endif
