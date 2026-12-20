/* a8_settings.cpp - the Settings screen and where its choices are kept.
 *
 *   Keyboard         Pause+Auto Resume / Auto-pause / Keep running
 *                                                (on-screen keyboard)
 *   FPS display      Off / On
 *   Volume           0 - 100 %                   (shared with the Quad: it
 *                                                 passes its volume in and
 *                                                 takes it back on exit)
 *   Default machine  800XL / 400/800             (FIRE / START; SELECT in
 *                                                 the game list starts the
 *                                                 other one)
 *   TV system        NTSC / PAL
 *   Paddle sens.     Very low / Low / Medium / High / Very high
 *                                                (Quad; pico_paddles.cpp)
 *   Controller test  every control live (a8_ctltest.cpp)
 *   Sound output     Auto / Headphones / Speaker / Both / HDMI (the Fruit
 *                                                 Jam; HDMI: A8_HDMI_AUDIO)
 *   Game screen      Auto / HDMI only / Both (the Duo XL: the LCD in a game
 *                                                 or not - Auto: not with a TV)
 *   Screen mode      the HDMI modes (the Fruit Jam): left / right picks one
 *                                                (orange: not in use yet),
 *                                                 FIRE tries it, FIRE again
 *                                                 within 10 s keeps it, else
 *                                                 back to the one before.
 *                                                 Button 3 held at power-on:
 *                                                 the build's default.
 *
 * Saved in a 4 KB flash sector of our own (A8_SETTINGS_PHYS), written only
 * when something changed. The same sector holds, after them, the games set
 * to use the Joy-Con as a paddle (a hash of each one's path).
 * From 2.1 that is each game's Game Settings (a8_gamecfg.cpp): what Red,
 * Green, Yellow, the click and the side buttons do, and the Joy-Con as
 * a paddle.
 */
#include <Arduino.h>
#include "a8_settings.h"
#include "a8_version.h"
#include "a8_display.h"
#include "a8_flash.h"
#include "a8_input.h"
#include "a8_ctltest.h"
#include "pico_audio.h"
#include "pico_handoff.h"
#include "a8_usbmap.h"                   /* Players > Set up a USB pad */
#include "a8_ble.h"                      /* Players > Bluetooth pads (A8_BLE) */
#ifdef PICO_XL
#include "xl_board.h"                    /* Yellow at start: the default screen mode */
#include "a8_covers.h"                    /* Process covers (A8_COVERS) */
#endif

static const uint32_t MAGIC = 0x53384133u;    /* "3A8S" (2: no paddles; 1: keyboard was a yes/no) */

struct Stored {
    uint32_t magic;
    uint8_t keyboard, fps, machine_800, pal, paddles, spare[3];
    uint32_t check;
};

/* More settings, a record of their own after Stored (its spare bytes are
 * taken; the games' records start at GAMES_AT): an older build ignores it,
 * and none saved = the defaults. */
static const uint32_t MORE_MAGIC = 0x314D3841u;   /* "A8M1" */
static const int MORE_AT = 32;
struct StoredMore {
    uint32_t magic;
    uint8_t game_screen, spare[7];
    uint32_t check;
};
static uint32_t more_check(const StoredMore &m) {
    uint32_t h = m.magic ^ 0x5A5A5A5Au;
    for (int i = 0; i < 8; i++) h = (h ^ (&m.game_screen)[i]) * 16777619u;
    return h;
}

A8Settings a8_settings = { A8_KBD_AUTO_PAUSE, false, false, false, A8_PADDLES_MEDIUM, A8_SCREEN_SCALE_DEFAULT,   /* (keyboard: One key before 2026-12-17) */
                           0, 0 };

static const char *const KEYBOARD_NAMES[A8_KBD_MODES] = { "Pause+Auto Resume", "Auto-pause", "Keep running" };
static const char *const PADDLES_NAMES[A8_PADDLES_LEVELS] = { "Very low", "Low", "Medium", "High", "Very high" };

/* The games whose Joy-Con is a paddle, at GAMES_AT in the sector. */
/* (Pico2Atari8 2.0: only that list, "JOYP". From 2.1 each game has a
 * Game Settings record instead, "GCF1" - the button mapping, the Joy-Con
 * as a paddle - and a 2.0 list is turned into records at load.) */
static const uint32_t GAMES_MAGIC = 0x50594F4Au;  /* "JOYP" */
static const int MAX_GAMES = 250, GAMES_AT = 64;
struct StoredGames {
    uint32_t magic, count;
    uint32_t hash[MAX_GAMES];
    uint32_t check;
};

static uint32_t games_check(const uint32_t *h, uint32_t n) {
    uint32_t c = GAMES_MAGIC ^ n;
    for (uint32_t i = 0; i < n; i++) c = (c << 5 | c >> 27) ^ h[i];
    return c;
}

/* Game Settings, one record a game that isn't on its defaults (a hash of
 * its path; the oldest goes when the list is full). 16 bytes each, "GCF2".
 * (2.1 test builds had 12-byte "GCF1" records; never released, so not
 * read - those builds' settings start over.) */
static const uint32_t CFG_MAGIC = 0x32464347u;    /* "GCF2" */
static const int MAX_CFGS = 250;
static const int CFG_BTNS = 8;                    /* A8_GB_COUNT, and a spare */
enum { CFG_PADDLE = 0x01,                         /* the Joy-Con is paddle 1 */
       CFG_5200 = 0x02,                           /* btn[] is for a 5200 game */
       CFG_DRIVE_OFF = 0x04,                      /* disk drive 1 off once loaded */
       CFG_MACH_SHIFT = 3, CFG_MACH_MASK = 0x18,  /* A8_MACH_* */
       CFG_TRAK = 0x20,                           /* the Joy-Con is a trak-ball (2026-12-13) */
       /* the Thumbstick picked (Game Settings, Yellow + click): kept even as
        * Joystick, so a 2600 paddle game's database default doesn't come
        * back over it (a8_settings_game_default_paddle; 2026-12-17) */
       CFG_STICK_SET = 0x40,
       CFG_DRIVING = 0x80,                        /* a 2600 game: the Joy-Con a driving controller */
       CFG_STICK_MODES = CFG_PADDLE | CFG_TRAK | CFG_DRIVING,
       CFG_SETTINGS = CFG_PADDLE | CFG_DRIVE_OFF | CFG_MACH_MASK | CFG_TRAK | CFG_STICK_SET | CFG_DRIVING };   /* not on the defaults */
/* GameCfg.spare's bits */
enum { CFG2_STICK_OFF = 0x01,                     /* Thumbstick Off: the Joy-Con / D-pad not port 1 (2026-12-17) */
       CFG2_FAV = 0x02,                           /* a favourite: the game list's FAV tab (2026-12-17) */
       CFG2_PLAYERS = 0x0C, CFG2_PLAYERS_SHIFT = 2 };   /* Game Settings > Players: A8_PLAYERS_* (2026-12-18) */
struct GameCfg {
    uint32_t hash;
    uint8_t flags;
    uint8_t btn[CFG_BTNS];                        /* A8_ACT_*; A8_ACT_DEFAULT = as shipped */
    int8_t ofs;                                   /* Paddle / Horizontal center */
    uint8_t scale;                                /* 0 = Settings > Scale, else mode + 1 */
    uint8_t spare;                                /* CFG2_* (0 before 2026-12-17) */
};
struct StoredCfgs {
    uint32_t magic, count;
    GameCfg cfg[MAX_CFGS];
    uint32_t check;
};
static_assert(sizeof(GameCfg) == 16, "GameCfg is 16 bytes");
static_assert(A8_GB_COUNT <= CFG_BTNS, "the buttons fit the record");
static_assert(GAMES_AT + sizeof(StoredCfgs) <= 4096, "Game Settings fit the sector");
/* The records are read where they are in flash (no RAM copy: RAM is
 * tight); only the game being played / set up is kept here, and save()
 * merges it into the list it writes. */
static GameCfg cur;                       /* the game being played / set up */
static bool cur_set = false, cur_dirty = false;
static uint8_t stick_default = 0;      /* this game's database Thumbstick: 0 none, 1 paddle, 2 driving */
static uint32_t this_game = 0;            /* hash of the game being played */
static bool games_dirty = false;

static uint32_t cfgs_check(uint32_t magic, const void *g, uint32_t bytes, uint32_t n) {
    uint32_t c = magic ^ n;
    const uint8_t *b = (const uint8_t *)g;
    for (uint32_t i = 0; i < bytes; i++) c = (c << 5 | c >> 27) ^ b[i];
    return c;
}

/* What each button does when the game has no setting of its own. Green is
 * a second fire and Yellow does nothing: they used to be OPTION / SPACE
 * (5200: *), easy to hit by accident in the middle of a game - OPTION and
 * SPACE are on the on-screen keyboard, * on the keypad. */
#if defined(PICO_FRUITJAM) && !defined(PICO_XL)   /* (the XL: real buttons, the defaults below) */
/* The Fruit Jam's USB pad (a8_input.cpp): X (the Yellow slot) OPTION and L
 * (side L) SPACE - a pad has no keyboard keys of its own to reach them. */
static const uint8_t DEFAULT_800[A8_GB_COUNT] = {
    A8_ACT_FIRE, A8_ACT_FIRE, A8_ACT_OPTION, A8_ACT_FIRE, 0x21 /* AKEY_SPACE */, 0x0c /* AKEY_RETURN */,
    A8_ACT_KEYBOARD };
#else
/* (Yellow: the next Scale mode since 2026-12-17 - a MENU tap was; nothing
 * before) */
static const uint8_t DEFAULT_800[A8_GB_COUNT] = {
    A8_ACT_FIRE, A8_ACT_FIRE, A8_ACT_SCALE, A8_ACT_FIRE, A8_ACT_NONE, 0x0c /* AKEY_RETURN */,
    A8_ACT_KEYBOARD };
#endif
static const uint8_t DEFAULT_5200[A8_GB_COUNT] = {
    A8_ACT_FIRE, A8_ACT_TOP_FIRE, A8_ACT_SCALE, A8_ACT_FIRE, A8_ACT_NONE, A8_ACT_NONE,
    A8_ACT_KEYBOARD };

static bool cur_is_default(void);

static uint32_t checksum(const Stored &s) {
    return s.magic ^ (s.keyboard << 1) ^ (s.fps << 3) ^ (s.machine_800 << 5) ^ (s.pal << 7) ^
           (s.paddles << 9) ^ (s.spare[0] << 12) ^ 0xA5A5A5A5u    /* spare[0]: scale (0 before) */
           ^ (s.spare[1] << 16) ^ (s.spare[2] << 20);   /* the Fruit Jam's screen mode, sound output
                                                           (+ 1; 0 = the default, and before) */
}

/* The saved records in flash, or nullptr. */
static const StoredCfgs *flash_cfgs(void) {
    const StoredCfgs *c = (const StoredCfgs *)(a8_flash_read(A8_SETTINGS_PHYS) + GAMES_AT);
    if (c->magic == CFG_MAGIC && c->count <= (uint32_t)MAX_CFGS &&
        c->check == cfgs_check(CFG_MAGIC, c->cfg, c->count * sizeof(GameCfg), c->count))
        return c;
    return nullptr;
}

/* 2.0's list of games with the Joy-Con as a paddle, or nullptr. */
static const StoredGames *flash_joyp(void) {
    const StoredGames *g = (const StoredGames *)(a8_flash_read(A8_SETTINGS_PHYS) + GAMES_AT);
    if (g->magic == GAMES_MAGIC && g->count <= (uint32_t)MAX_GAMES && g->check == games_check(g->hash, g->count))
        return g;
    return nullptr;
}

/* The i-th saved record (of n), from either form. */
static int saved_count(void) {
    if (const StoredCfgs *c = flash_cfgs()) return (int)c->count;
    if (const StoredGames *g = flash_joyp()) return (int)g->count;   /* <= 250 = MAX_CFGS */
    return 0;
}
static GameCfg saved_cfg(int i) {
    if (const StoredCfgs *c = flash_cfgs()) return c->cfg[i];
    GameCfg r;
    memset(r.btn, A8_ACT_DEFAULT, sizeof(r.btn));
    r.ofs = 0;
    r.scale = 0;
    r.spare = 0;
    r.hash = flash_joyp()->hash[i];          /* 2.0: the Joy-Con as a paddle */
    r.flags = CFG_PADDLE;
    return r;
}

static void load_games(void) {
    if (flash_cfgs()) Serial.printf("[settings] %d games with Game Settings\n", saved_count());
    else if (flash_joyp()) {
        Serial.printf("[settings] %d games with the Joy-Con as a paddle (2.0 list)\n", saved_count());
        games_dirty = saved_count() > 0;     /* saved in the new form when a game ends */
    }
}

static bool games_dirty_set(void);

#ifdef PICO_FRUITJAM
/* Before the display and the sound start: they start with these. Button 3
 * (GPIO 5, low when pressed) held at power-on: the default screen mode,
 * for a display that doesn't take the saved one (saved when a game ends).
 * (Button 1 is also BOOT - the bootloader; button 2 is the ROM drive.) */
/* (The Duo XL PCB: Yellow, on the expander - xl_board_early() has read it.) */
static void fruitjam_apply(bool saved) {
#ifdef A8_HDMI
    if (!saved) a8_settings.screen_mode = a8_display_hdmi_mode_default();
#ifdef PICO_XL
    const bool reset_held = digitalRead(XL_EXP_PIN(XL_EXP_BIT_YELLOW)) == LOW;
#else
    const uint RESET_PIN = 5;
    gpio_init(RESET_PIN);
    gpio_set_dir(RESET_PIN, GPIO_IN);
    gpio_pull_up(RESET_PIN);
    delayMicroseconds(100);
    const bool reset_held = !gpio_get(RESET_PIN);
#endif
    if (reset_held && a8_settings.screen_mode != a8_display_hdmi_mode_default()) {
        Serial.println("[settings] button 3 (XL: Yellow) held: the default screen mode");
        a8_settings.screen_mode = a8_display_hdmi_mode_default();
        games_dirty_set();
    }
    a8_display_set_hdmi_mode(a8_settings.screen_mode);
#endif
    if (!saved) a8_settings.sound_out = pico_audio_get_sound_output();
    else pico_audio_set_sound_output(a8_settings.sound_out);
}
#endif

static void save(void);
static bool bt_multi = true;
static bool menu_music = true;                       /* Settings > Menu music */
static uint8_t list_style = A8_LIST_ROWS;            /* Settings > List style (a8_settings.h) */
int a8_settings_list_style(void) { return list_style; }
bool a8_settings_menu_music(void) { return menu_music; }                         /* Two-pad BT devices: both (a8_settings.h) */
bool a8_settings_bt_multi(void) { return bt_multi; }
void a8_settings_set_bt_multi(bool on) {
    if (on == bt_multi) return;
    bt_multi = on;
    save();
}

void a8_settings_load(void) {
    load_games();
    {
        StoredMore m;
        memcpy(&m, a8_flash_read(A8_SETTINGS_PHYS) + MORE_AT, sizeof(m));
        if (m.magic == MORE_MAGIC && m.check == more_check(m) && m.game_screen < A8_GAMESCRS)
            a8_settings.game_screen = m.game_screen;
        if (m.magic == MORE_MAGIC && m.check == more_check(m) && (m.spare[0] & 0x3F))
            a8_settings.list_tab = (m.spare[0] & 0x3F) - 1;   /* (0: none saved - All) */
        /* (List style 3 cards: spare[0]'s bit 6 - the tab + 1 is 6 at most) */
        if (m.magic == MORE_MAGIC && m.check == more_check(m))
            list_style = (m.spare[0] & 0x40) ? A8_LIST_CARDS : A8_LIST_ROWS;
        /* Settings > Players: spare[1..5], a player + 2 (1: none; 0: none
         * saved - as it comes) */
        if (m.magic == MORE_MAGIC && m.check == more_check(m))
            for (int i = 0; i < A8_SRC_BT1; i++)
                if (m.spare[1 + i] && m.spare[1 + i] <= 5) a8_settings_set_player(i, m.spare[1 + i] - 2);
        /* (the BT pads, 2026-12-19: spare[6], BT 1 in the low nibble, BT 2
         * the high one - a player + 2, 0: none saved) */
        if (m.magic == MORE_MAGIC && m.check == more_check(m))
            for (int i = 0; i < 2; i++) {
                const int v = (m.spare[6] >> (4 * i)) & 0x0F;
                if (v && v <= 5) a8_settings_set_player(A8_SRC_BT1 + i, v - 2);
            }
        /* (Two-pad BT devices off: spare[6]'s bit 3 - BT 1's nibble, whose
         * players take 0..5: an older build reads it as none saved) */
        if (m.magic == MORE_MAGIC && m.check == more_check(m)) {
            bt_multi = !(m.spare[6] & 0x08);
            /* (Menu music off: bit 7 - BT 2's nibble the same way) */
            menu_music = !(m.spare[6] & 0x80);
            pico_audio_menu_music_set(menu_music);
            const int v2 = (m.spare[6] >> 4) & 0x07;
            if (v2 && v2 <= 5) a8_settings_set_player(A8_SRC_BT2, v2 - 2);
            const int v = m.spare[6] & 0x07;
            if (v && v <= 5) a8_settings_set_player(A8_SRC_BT1, v - 2);
        }
    }
    Stored s;
    memcpy(&s, a8_flash_read(A8_SETTINGS_PHYS), sizeof(s));
    if (s.magic != MAGIC || s.check != checksum(s)) {
        Serial.println("[settings] none saved: defaults");
#ifdef PICO_FRUITJAM
        fruitjam_apply(false);
#endif
        return;
    }
    a8_settings.keyboard = s.keyboard < A8_KBD_MODES ? s.keyboard : A8_KBD_AUTO_PAUSE;
    a8_settings.fps = s.fps != 0;
    a8_settings.machine_800 = s.machine_800 != 0;
    a8_settings.pal = s.pal != 0;
    a8_settings.paddles = s.paddles < A8_PADDLES_LEVELS ? s.paddles : A8_PADDLES_MEDIUM;
    /* stored counted from this screen's default (0 = the default): 2.0 kept
     * 0 here on every device, and the 320x240 screens' default is Stretch,
     * the last mode, not the first (the 160x80 one's is Smooth, 0) */
    a8_settings.scale = s.spare[0] < A8_SCREEN_SCALES
                      ? (s.spare[0] + A8_SCREEN_SCALE_DEFAULT) % A8_SCREEN_SCALES : A8_SCREEN_SCALE_DEFAULT;
    Serial.printf("[settings] keyboard %s, fps %s, machine %s, %s, paddles %s\n",
                  KEYBOARD_NAMES[a8_settings.keyboard],
                  a8_settings.fps ? "on" : "off", a8_settings.machine_800 ? "400/800" : "800XL",
                  a8_settings.pal ? "PAL" : "NTSC", PADDLES_NAMES[a8_settings.paddles]);
#ifdef PICO_FRUITJAM
#ifdef A8_HDMI
    a8_settings.screen_mode = s.spare[1] && s.spare[1] <= a8_display_hdmi_modes()
                            ? s.spare[1] - 1 : a8_display_hdmi_mode_default();
#endif
    a8_settings.sound_out = s.spare[2] ? s.spare[2] - 1 : pico_audio_get_sound_output();
    fruitjam_apply(true);
#ifdef A8_HDMI
    Serial.printf("[settings] sound %s, screen %s%c", a8_settings_sound_name(a8_settings.sound_out),
                  a8_display_hdmi_mode_name(a8_settings.screen_mode), 10);
#else
    Serial.printf("[settings] sound %s%c", a8_settings_sound_name(a8_settings.sound_out), 10);
#endif
#endif
}

static void save(void) {
    size_t cap;
    uint8_t *sector = a8_display_scratch(&cap);   /* idle in the menu: no game yet */
    memset(sector, 0xFF, 4096);
    Stored s;
    s.magic = MAGIC;
    s.keyboard = (uint8_t)a8_settings.keyboard;
    s.fps = a8_settings.fps;
    s.machine_800 = a8_settings.machine_800;
    s.pal = a8_settings.pal;
    s.paddles = (uint8_t)a8_settings.paddles;
    memset(s.spare, 0, sizeof(s.spare));
    s.spare[0] = (uint8_t)((a8_settings.scale - A8_SCREEN_SCALE_DEFAULT + A8_SCREEN_SCALES) % A8_SCREEN_SCALES);
#ifdef PICO_FRUITJAM
#ifdef A8_HDMI
    s.spare[1] = (uint8_t)(a8_settings.screen_mode + 1);
#endif
    s.spare[2] = (uint8_t)(a8_settings.sound_out + 1);
#endif
    s.check = checksum(s);
    memcpy(sector, &s, sizeof(s));
    StoredMore m;
    memset(&m, 0, sizeof(m));
    m.magic = MORE_MAGIC;
    m.game_screen = (uint8_t)a8_settings.game_screen;
    m.spare[0] = (uint8_t)(a8_settings.list_tab + 1);  /* the game list's tab */
    if (list_style == A8_LIST_CARDS) m.spare[0] |= 0x40;   /* List style: 3 cards */
    for (int i = 0; i < A8_SRC_BT1; i++) m.spare[1 + i] = (uint8_t)(a8_settings_player(i) + 2);   /* Players */
    m.spare[6] = (uint8_t)((a8_settings_player(A8_SRC_BT1) + 2) | ((a8_settings_player(A8_SRC_BT2) + 2) << 4));
    if (!bt_multi) m.spare[6] |= 0x08;                 /* Two-pad BT devices: off */
    if (!menu_music) m.spare[6] |= 0x80;               /* Menu music: off */
    m.check = more_check(m);
    memcpy(sector + MORE_AT, &m, sizeof(m));
    /* the saved records, but the current game's as it is now (at the end:
     * the newest; left out if back on its defaults; the oldest goes when
     * the list is full) */
    StoredCfgs *g = (StoredCfgs *)(sector + GAMES_AT);
    bool add = cur_set && cur_dirty && !cur_is_default();
    int n = 0, total = saved_count();
    for (int i = 0; i < total; i++) {
        GameCfg r = saved_cfg(i);
        if (cur_set && cur_dirty && r.hash == cur.hash) continue;
        g->cfg[n++] = r;
    }
    if (add) {
        if (n == MAX_CFGS) { memmove(g->cfg, g->cfg + 1, (MAX_CFGS - 1) * sizeof(GameCfg)); n--; }
        g->cfg[n++] = cur;
    }
    g->magic = CFG_MAGIC;
    g->count = (uint32_t)n;
    g->check = cfgs_check(CFG_MAGIC, g->cfg, n * sizeof(GameCfg), g->count);
    cur_dirty = false;
    games_dirty = false;                     /* (all of it is in this write) */
    pico_audio_suspend();                    /* its DMA can't ride out a flash write */
    a8_flash_write_sector(A8_SETTINGS_PHYS, sector);
    pico_audio_resume();
    Serial.println("[settings] saved");
}

/* A setting for every game changed in Game Settings: saved when the game
 * ends (with its own, a8_settings_save_game). */
static bool games_dirty_set(void) { games_dirty = true; return true; }

/* ---- for every game, in both screens -------------------------------------- */

void a8_settings_volume_step(int dir) {
    int v = pico_audio_get_volume_pct() + dir * 10;
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    pico_audio_set_volume_pct(v);
    handoff_volume_write(v);                 /* the Quad takes it back on exit */
}

#ifdef A8_HDMI_AUDIO
static const int SOUND_OUTS = 5;
#else
static const int SOUND_OUTS = 4;
#endif
static const char *const GAMESCR_NAMES[A8_GAMESCRS] = { "Auto", "HDMI only", "Both" };

bool a8_settings_lcd_in_game(void) {
#ifdef PICO_XL
    switch (a8_settings.game_screen) {
    case A8_GAMESCR_HDMI: return false;
    case A8_GAMESCR_BOTH: return true;
    default: {
        const bool tv = xl_tv_present();
        Serial.printf("[settings] Game screen Auto: %s%c", tv ? "a TV on HDMI - the LCD off in the game"
                                                              : "no TV answers on HDMI - the LCD too", 10);
        return !tv;
    }
    }
#else
    return true;
#endif
}

/* The HDMI cable followed - a TV's DDC asked about once a second, a change
 * taken after two answers alike (a TV waking or a cable half in); the first
 * answer at once. Game screen Auto in a game: the LCD off with a TV; Sound
 * output Auto, menus and games: the speaker off with a TV
 * (pico_audio_set_tv, as Pico2Arcade). Quiet but for a change. From core 0
 * (the I2C bus's): a game's loop and the menus' (a8_input menu_sound). */
void a8_settings_game_screen_poll(void) {
#ifdef PICO_XL
    static uint32_t last = 0;
    static int seen = -1, same = 0, shown = -1;
    const uint32_t now = millis();
    if (shown >= 0 && now - last < 1000) return;
    last = now;
    const int tv = xl_tv_present() ? 1 : 0;
    same = tv == seen ? same + 1 : 1;
    seen = tv;
    if (shown < 0) {                     /* the first answer: the sound at once (the LCD: the game's start asks) */
        shown = tv;
        pico_audio_set_tv(tv);
        return;
    }
    if (same >= 2 && tv != shown) {
        shown = tv;
        pico_audio_set_tv(tv);
        if (a8_settings.game_screen == A8_GAMESCR_AUTO) {
            a8_display_set_lcd_in_game(!tv);
            Serial.printf("[settings] Game screen Auto: %s%c", tv ? "a TV on HDMI now - the LCD off"
                                                                  : "the TV gone from HDMI - the LCD on", 10);
        }
    }
#endif
}

const char *a8_settings_sound_name(int o) {
    static const char *const N[5] = { "Auto", "Headphones", "Speaker", "Both", "HDMI" };
    return o >= 0 && o < SOUND_OUTS ? N[o] : "?";
}

/* (HDMI may not take - the mode has no room for sound: then it stays) */
void a8_settings_sound_step(int dir) {
    int o = (a8_settings.sound_out + dir + SOUND_OUTS) % SOUND_OUTS;
#ifdef PICO_FRUITJAM
    pico_audio_set_sound_output(o);
    o = pico_audio_get_sound_output();
#endif
    if (o == a8_settings.sound_out) return;
    a8_settings.sound_out = o;
    games_dirty_set();
}

/* ---- per game ------------------------------------------------------------ */

static int game_index(void);

void a8_settings_set_game(const char *path) {
    uint32_t h = 2166136261u;                     /* FNV-1a, case-blind */
    for (const char *p = path; *p; p++) h = (h ^ (uint8_t)tolower((unsigned char)*p)) * 16777619u;
    this_game = h;
    int i = game_index();
    cur_set = true;
    stick_default = 0;
    cur_dirty = false;
    if (i >= 0) {
        cur = saved_cfg(i);
    } else {
        cur.hash = h;
        cur.flags = 0;
        memset(cur.btn, A8_ACT_DEFAULT, sizeof(cur.btn));
        cur.ofs = 0;
        cur.scale = 0;
        cur.spare = 0;
    }
}

/* this_game's saved record (saved_cfg), or -1 */
static int game_index(void) {
    int n = saved_count();
    for (int i = 0; i < n; i++) if (saved_cfg(i).hash == this_game) return i;
    return -1;
}

static bool cur_is_default(void) {
    if (cur.flags & CFG_SETTINGS) return false;
    if (cur.ofs != 0 || cur.scale != 0) return false;   /* centre offset, own Scale */
    if (cur.spare) return false;                        /* (Thumbstick Off) */
    for (uint8_t b : cur.btn) if (b != A8_ACT_DEFAULT) return false;
    return true;
}

/* `cur` changed: save() puts it into the list (at the end, the newest),
 * or leaves it out if it's back on its defaults. Saved when the game
 * ends / the screen closes. */
static void cur_changed(void) {
    cur_dirty = true;
    games_dirty = true;
}

bool a8_settings_game_paddle(void) { return (cur.flags & CFG_PADDLE) != 0; }

/* The Thumbstick now, as stick_default counts: 0 Joystick, 1 Paddle,
 * 2 Driving, 3 Off, 4 Trak-ball. */
static int stick_mode_now(void) {
    if (cur.spare & CFG2_STICK_OFF) return 3;
    return (cur.flags & CFG_PADDLE) ? 1 : (cur.flags & CFG_DRIVING) ? 2 : (cur.flags & CFG_TRAK) ? 4 : 0;
}
/* Picked: the player's own (CFG_STICK_SET) - unless it's the database's
 * default (2026-12-17: one of the choices, in green), which then follows
 * the database again. */
static void stick_picked(void) {
    if (stick_default && stick_mode_now() == stick_default) cur.flags &= (uint8_t)~CFG_STICK_SET;
    else cur.flags |= CFG_STICK_SET;
    cur_changed();
}

/* One of the Thumbstick's modes on (the others off) / this one off. */
static void stick_mode_set(uint8_t mode, bool on) {
    if (on == ((cur.flags & mode) != 0)) return;
    cur.flags = on ? (uint8_t)((cur.flags & ~CFG_STICK_MODES) | mode) : (uint8_t)(cur.flags & ~mode);
    if (on) cur.spare &= (uint8_t)~CFG2_STICK_OFF;
    stick_picked();
}

void a8_settings_set_game_paddle(bool on) { stick_mode_set(CFG_PADDLE, on); }

bool a8_settings_game_driving(void) { return (cur.flags & CFG_DRIVING) != 0; }
void a8_settings_set_game_driving(bool on) { stick_mode_set(CFG_DRIVING, on); }
bool a8_settings_game_stick_auto(void) { return stick_default && stick_mode_now() == stick_default; }
int  a8_settings_game_stick_default(void) { return stick_default; }

bool a8_settings_game_stick_off(void) { return (cur.spare & CFG2_STICK_OFF) != 0; }

bool a8_settings_game_fav(void) { return (cur.spare & CFG2_FAV) != 0; }
void a8_settings_set_game_fav(bool on) {
    if (on == a8_settings_game_fav()) return;
    cur.spare = on ? (uint8_t)(cur.spare | CFG2_FAV) : (uint8_t)(cur.spare & ~CFG2_FAV);
    cur_changed();
}
/* ---- Players ---------------------------------------------------------- */
static const int8_t PLAYER_DEFAULT[A8_SRCS] = { 0, 1, 0, 0, 1, 0, 1 };   /* port 1, Joy-Con, USB 1: player 1 */
static int8_t players[A8_SRCS] = { 0, 1, 0, 0, 1, 0, 1 };   /* (BT 1, 2: players 1, 2, as the USB pads) */
int a8_settings_player(int src) { return src >= 0 && src < A8_SRCS ? players[src] : -1; }
int a8_settings_player_default(int src) { return src >= 0 && src < A8_SRCS ? PLAYER_DEFAULT[src] : -1; }
void a8_settings_set_player(int src, int player) {
    if (src < 0 || src >= A8_SRCS || player < -1 || player > 3) return;
    if (src == A8_SRC_BUILTIN && player < 0) return;   /* (the Joy-Con is always someone: Thumbstick Off for none) */
    players[src] = (int8_t)player;
}
int a8_settings_game_players(void) {
    const int p = (cur.spare & CFG2_PLAYERS) >> CFG2_PLAYERS_SHIFT;
    return p < A8_PLAYER_PRESETS ? p : A8_PLAYERS_DEFAULT;
}
void a8_settings_set_game_players(int preset) {
    if (preset < 0 || preset >= A8_PLAYER_PRESETS || preset == a8_settings_game_players()) return;
    cur.spare = (uint8_t)((cur.spare & ~CFG2_PLAYERS) | (preset << CFG2_PLAYERS_SHIFT));
    cur_changed();
}
int a8_settings_player_of(int src) {
    int p = a8_settings_player(src);
    switch (a8_settings_game_players()) {
    case A8_PLAYERS_SWAP:  if (p == 0 || p == 1) p ^= 1; break;
    case A8_PLAYERS_USB34: if (src == A8_SRC_USB1) p = 2; if (src == A8_SRC_USB2) p = 3;
        if (src == A8_SRC_BT1) p = 2; if (src == A8_SRC_BT2) p = 3; break;   /* (the BT pads too) */
    default: break;
    }
    return p;
}
const char *a8_settings_players_name(int preset) {
#ifdef A8_BLE
    static const char *const N[A8_PLAYER_PRESETS] = { "Default", "Swap 1-2", "USB/BT as 3-4" };
#else
    static const char *const N[A8_PLAYER_PRESETS] = { "Default", "Swap 1-2", "USB as 3-4" };
#endif
    return preset >= 0 && preset < A8_PLAYER_PRESETS ? N[preset] : "";
}

/* The game list's icons (2026-12-19): the game's own Game Settings saved
 * (more than a favourite; a Thumbstick that is only the database's default
 * doesn't count) and the controller its Thumbstick is set to. */
uint8_t a8_settings_path_info(const char *path) {
    uint32_t h = 2166136261u;                     /* (as a8_settings_set_game) */
    for (const char *p = path; *p; p++) h = (h ^ (uint8_t)tolower((unsigned char)*p)) * 16777619u;
    GameCfg g;
    if (cur_set && h == this_game) g = cur;
    else {
        const StoredCfgs *c = flash_cfgs();
        if (!c) return 0;
        uint32_t i = 0;
        while (i < c->count && c->cfg[i].hash != h) i++;
        if (i == c->count) return 0;
        g = c->cfg[i];
    }
    const uint8_t stick = (g.flags & CFG_STICK_SET) ? 0 : CFG_STICK_MODES;   /* (a default's: not its own) */
    bool custom = (g.flags & CFG_SETTINGS & ~stick) || g.ofs || g.scale || (g.spare & ~CFG2_FAV);
    for (uint8_t b : g.btn) if (b != A8_ACT_DEFAULT) custom = true;
    const uint8_t type = (g.flags & CFG_PADDLE) ? A8_GI_PADDLE : (g.flags & CFG_DRIVING) ? A8_GI_DRIVING
                       : (g.flags & CFG_TRAK) ? A8_GI_TRAK : (g.flags & CFG_STICK_SET) ? A8_GI_STICK : A8_GI_NONE;
    return (uint8_t)((custom ? A8_GI_CUSTOM : 0) | type);
}

bool a8_settings_path_fav(const char *path) {
    uint32_t h = 2166136261u;                     /* (as a8_settings_set_game) */
    for (const char *p = path; *p; p++) h = (h ^ (uint8_t)tolower((unsigned char)*p)) * 16777619u;
    if (cur_set && h == this_game) return (cur.spare & CFG2_FAV) != 0;
    const StoredCfgs *c = flash_cfgs();          /* (once: it checks the whole record) */
    if (!c) return false;
    for (uint32_t i = 0; i < c->count; i++)
        if (c->cfg[i].hash == h) return (c->cfg[i].spare & CFG2_FAV) != 0;
    return false;
}
void a8_settings_set_game_stick_off(bool on) {
    if (on == a8_settings_game_stick_off()) return;
    if (on) cur.flags &= (uint8_t)~CFG_STICK_MODES;
    cur.spare = on ? (uint8_t)(cur.spare | CFG2_STICK_OFF) : (uint8_t)(cur.spare & ~CFG2_STICK_OFF);
    stick_picked();
}

void a8_settings_game_default_stick(bool driving) {
    stick_default = driving ? 2 : 1;             /* (for Reset, even if picked) */
    if (!cur_set || (cur.flags & CFG_STICK_SET)) return;   /* (its own choice, saved: that) */
    cur.flags = (uint8_t)((cur.flags & ~CFG_STICK_MODES) | (driving ? CFG_DRIVING : CFG_PADDLE));
    cur.spare &= (uint8_t)~CFG2_STICK_OFF;       /* (not cur_changed: not saved) */
}

bool a8_settings_game_trak(void) { return (cur.flags & CFG_TRAK) != 0; }

void a8_settings_set_game_trak(bool on) {
    stick_mode_set(CFG_TRAK, on);
}

/* A button's mapping set for the other kind of game (a zip set up from the
 * game list as an 800 game that holds a 5200 one) doesn't count. */
static bool btn_kind_ok(bool is5200) { return ((cur.flags & CFG_5200) != 0) == is5200; }

uint8_t a8_settings_game_action(int slot, bool is5200) {
    if (slot < 0 || slot >= A8_GB_COUNT) return A8_ACT_NONE;
    uint8_t a = btn_kind_ok(is5200) ? cur.btn[slot] : A8_ACT_DEFAULT;
    if (a != A8_ACT_DEFAULT) return a;
    return is5200 ? DEFAULT_5200[slot] : DEFAULT_800[slot];
}

uint8_t a8_settings_default_action(int slot, bool is5200) {
    if (slot < 0 || slot >= A8_GB_COUNT) return A8_ACT_NONE;
    return is5200 ? DEFAULT_5200[slot] : DEFAULT_800[slot];
}

void a8_settings_set_game_action(int slot, bool is5200, uint8_t act) {
    if (slot < 0 || slot >= A8_GB_COUNT) return;
    if (!btn_kind_ok(is5200)) {                  /* the other kind's mapping goes */
        memset(cur.btn, A8_ACT_DEFAULT, sizeof(cur.btn));
        cur.flags = is5200 ? (cur.flags | CFG_5200) : (cur.flags & ~CFG_5200);
    }
    cur.btn[slot] = act == a8_settings_default_action(slot, is5200) ? A8_ACT_DEFAULT : act;
    cur_changed();
}

bool a8_settings_game_buttons_custom(bool is5200) {
    if (!btn_kind_ok(is5200)) return false;
    for (uint8_t b : cur.btn) if (b != A8_ACT_DEFAULT) return true;
    return false;
}

void a8_settings_game_reset(void) {
    cur.flags = 0;
    memset(cur.btn, A8_ACT_DEFAULT, sizeof(cur.btn));
    cur.ofs = 0;
    cur.scale = 0;
    cur.spare &= CFG2_FAV;                       /* (Thumbstick Off too; a favourite stays one) */
    /* the 2600 database's Thumbstick back at once (a game running: its
     * start set stick_default) - from the game list, at its next start */
    if (stick_default) a8_settings_game_default_stick(stick_default == 2);
    cur_changed();
}

int a8_settings_game_paddle_ofs(void) {
    int o = cur.ofs;
    return o < -A8_PADDLE_OFS_MAX ? -A8_PADDLE_OFS_MAX : o > A8_PADDLE_OFS_MAX ? A8_PADDLE_OFS_MAX : o;
}

void a8_settings_set_game_paddle_ofs(int ofs) {
    if (ofs < -A8_PADDLE_OFS_MAX) ofs = -A8_PADDLE_OFS_MAX;
    if (ofs > A8_PADDLE_OFS_MAX) ofs = A8_PADDLE_OFS_MAX;
    if (ofs == a8_settings_game_paddle_ofs()) return;
    cur.ofs = (int8_t)ofs;
    cur_changed();
}

bool a8_settings_game_drive_off(void) { return (cur.flags & CFG_DRIVE_OFF) != 0; }

void a8_settings_set_game_drive_off(bool on) {
    if (on == a8_settings_game_drive_off()) return;
    cur.flags = on ? (cur.flags | CFG_DRIVE_OFF) : (cur.flags & ~CFG_DRIVE_OFF);
    cur_changed();
}

int a8_settings_game_machine(void) {
    int m = (cur.flags & CFG_MACH_MASK) >> CFG_MACH_SHIFT;
    return m < A8_MACH_COUNT ? m : A8_MACH_DEFAULT;
}

void a8_settings_set_game_machine(int m) {
    if (m < 0 || m >= A8_MACH_COUNT || m == a8_settings_game_machine()) return;
    cur.flags = (uint8_t)((cur.flags & ~CFG_MACH_MASK) | (m << CFG_MACH_SHIFT));
    cur_changed();
}

/* Scale: Settings > Scale, unless the game has its own (Game Settings). */
int a8_settings_scale_now(void) {
    int g = a8_settings_game_scale();
    return g ? g - 1 : a8_settings.scale;
}

int a8_settings_game_scale(void) { return cur.scale <= A8_SCREEN_SCALES ? cur.scale : 0; }

void a8_settings_set_game_scale(int s) {
    if (s < 0 || s > A8_SCREEN_SCALES || s == a8_settings_game_scale()) return;
    cur.scale = (uint8_t)s;
    cur_changed();
}

/* The Next scale action: the game's own Scale, the mode after the one in
 * use, at once; saved when the game ends. (It was a MENU tap, changing
 * Settings > Scale; a MENU tap is the keyboard now.) */
void a8_settings_next_scale(void) {
    a8_settings_set_game_scale((a8_settings_scale_now() + 1) % A8_SCREEN_SCALES + 1);   /* wraps */
}

/* The display must be stopped: its frame buffer is the sector buffer. */
void a8_settings_save_list_tab(int tab) {
    if (tab == a8_settings.list_tab) return;
    a8_settings.list_tab = tab;
    save();
}

void a8_settings_save_game(void) {
    if (!games_dirty) return;
    save();
    games_dirty = false;
}

/* ---- the screen -------------------------------------------------------- */

/* The rows, in the order shown; which there are depends on the device. */
enum { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_MACHINE, ROW_TV, ROW_PADDLES, ROW_SCALE, ROW_TEST, ROW_BACK,
       ROW_SOUND, ROW_SCREEN, ROW_GAMESCR, ROW_PLAYERS, ROW_CONTROLLERS, ROW_MUSIC, ROW_LISTSTYLE, ROW_COVERS };
#if defined(PICO_XL)
/* (the Fruit Jam's, and Paddle sensitivity: the XL has paddle ports) */
/* (Players, 2026-12-18: which player each controller is - its own page) */
/* (Controllers, 2026-12-19: pairing, the pads' buttons and Controller test
 * on a page of their own - Players only who plays which) */
/* (Menu music, 2026-12-19: on / off) */
static const int ROW_LIST[] = { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_MUSIC, ROW_SOUND, ROW_GAMESCR, ROW_SCREEN,
                                ROW_SCALE, ROW_MACHINE, ROW_TV, ROW_PADDLES, ROW_PLAYERS, ROW_CONTROLLERS, ROW_BACK };
#elif defined(PICO_FRUITJAM) && defined(A8_HDMI)
#ifdef A8_MENU_MUSIC
static const int ROW_LIST[] = { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_MUSIC, ROW_SOUND, ROW_SCREEN, ROW_SCALE,
                                ROW_MACHINE, ROW_TV, ROW_TEST, ROW_BACK };
#else
static const int ROW_LIST[] = { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_SOUND, ROW_SCREEN, ROW_SCALE,
                                ROW_MACHINE, ROW_TV, ROW_TEST, ROW_BACK };
#endif
#elif defined(PICO_FRUITJAM)
static const int ROW_LIST[] = { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_SOUND, ROW_MACHINE, ROW_TV, ROW_SCALE,
                                ROW_TEST, ROW_BACK };
#elif defined(PICO_TINY_SCREEN)
static const int ROW_LIST[] = { ROW_SCALE, ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_MACHINE, ROW_TV,
                                ROW_PADDLES, ROW_TEST, ROW_BACK };
#elif defined(PICO_QUAD)
static const int ROW_LIST[] = { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_MACHINE, ROW_TV, ROW_PADDLES,
                                ROW_SCALE, ROW_TEST, ROW_BACK };
#else
static const int ROW_LIST[] = { ROW_KEYBOARD, ROW_FPS, ROW_VOLUME, ROW_MACHINE, ROW_TV, ROW_SCALE,
                                ROW_TEST, ROW_BACK };
#endif
static const int ROWS = sizeof(ROW_LIST) / sizeof(ROW_LIST[0]);
#ifdef PICO_TINY_SCREEN
/* 160x80: the 6x8 font, 10 px rows, 7 at a time (the list scrolls), names
 * short enough to leave room for the value (26 characters a row). */
static const char *const NAMES[] = { "Keyboard", "FPS display", "Volume", "Machine", "TV system",
                                     "Paddles", "Scale", "Controller test", "Back", "Sound", "Screen", "Game scr.",
                                     "Players", "Controllers", "Music", "List", "Covers" };
static const int ROW_H = 10, LIST_Y = 10, SHOWN = 7, PANEL_W = 160, FONT = 1, TEXT_X = 2;
#else
static const char *const NAMES[] = { "Onscreen keyboard", "FPS display", "Volume", "Default machine", "TV system",
                                     "Paddle sensitivity", "Scale", "Controller test", "Back",
                                     "Sound output", "Screen mode", "Game screen", "Player gamepad assignment",
                                     "Controllers", "Menu music", "List style", "Process covers" };
#if defined(PICO_XL)
/* (13 rows from 28, 15 px: to 223, the footer under them; 12 of 16 px from 32 until Players) */
/* (14 rows of 14 px with Menu music: to 224, the footer to 240) */
static const int ROW_H = 14, LIST_Y = 28, SHOWN = ROWS, PANEL_W = 320, FONT = 2, TEXT_X = 16;   /* (12 rows, to 224; was 17: 11 rows) */
#elif defined(PICO_FRUITJAM) && defined(A8_HDMI)
static const int ROW_H = 17, LIST_Y = 32, SHOWN = ROWS, PANEL_W = 320, FONT = 2, TEXT_X = 16;   /* (11 rows with Menu music: to 219; 10 of 18 px) */
#else
static const int ROW_H = 20, LIST_Y = 34, SHOWN = ROWS, PANEL_W = 320, FONT = 2, TEXT_X = 16;   /* (22: 8 rows; 9 with Scale) */
#endif
#endif
static int first_shown = 0;              /* the list's top row (scrolls on the 160x80 panel) */
static const uint16_t COL_BG = TFT_BLACK, COL_TEXT = TFT_WHITE, COL_SEL_BG = 0x2A69,
                      COL_TITLE = 0xFD20, COL_HINT = TFT_DARKGREY, COL_VALUE = 0x07FF;
#ifdef A8_HDMI
static const uint16_t COL_PENDING = 0xFD20;   /* a screen mode picked, not in use yet */
static int pend_mode = 0;                     /* Screen mode: the one picked (FIRE tries it) */
#endif

#ifdef PICO_TINY_SCREEN
static const char *const SCALE_NAMES[A8_SCREEN_SCALES] = { "Smooth", "Sharp", "Drop", "Crop" };
#else
static const char *const SCALE_NAMES[A8_SCREEN_SCALES] = { "Normal", "TV", "TV sharp", "Pixel", "Stretch" };
#endif

static void value_text(int row, char *buf, size_t cap) {
    switch (row) {
    case ROW_KEYBOARD: snprintf(buf, cap, "%s", KEYBOARD_NAMES[a8_settings.keyboard]); break;
    case ROW_FPS:      snprintf(buf, cap, "%s", a8_settings.fps ? "On" : "Off"); break;
    case ROW_VOLUME:   snprintf(buf, cap, "%d%%", pico_audio_get_volume_pct()); break;
    case ROW_MACHINE:  snprintf(buf, cap, "%s", a8_settings.machine_800 ? "400/800" : "800XL"); break;
    case ROW_TV:       snprintf(buf, cap, "%s", a8_settings.pal ? "PAL" : "NTSC"); break;
    case ROW_PADDLES:  snprintf(buf, cap, "%s", PADDLES_NAMES[a8_settings.paddles]); break;
    case ROW_SCALE:    snprintf(buf, cap, "%s", SCALE_NAMES[a8_settings.scale]); break;
    case ROW_SOUND:    snprintf(buf, cap, "%s", a8_settings_sound_name(a8_settings.sound_out)); break;
    case ROW_GAMESCR:  snprintf(buf, cap, "%s", GAMESCR_NAMES[a8_settings.game_screen]); break;
    case ROW_MUSIC:    snprintf(buf, cap, "%s", menu_music ? "On" : "Off"); break;
    case ROW_LISTSTYLE: snprintf(buf, cap, "%s", list_style == A8_LIST_CARDS ? "3 cards" : "5 rows"); break;
    case ROW_COVERS:   snprintf(buf, cap, "%s", ""); break;
    case ROW_PLAYERS: {                      /* "as it comes", or "Custom" */
        bool same = true;
        for (int i = 0; i < A8_SRCS; i++) same = same && a8_settings_player(i) == a8_settings_player_default(i);
        snprintf(buf, cap, "%s", same ? "Default" : "Custom");
        break;
    }
#ifdef A8_HDMI
    case ROW_SCREEN:   snprintf(buf, cap, "%s", a8_display_hdmi_mode_name(pend_mode)); break;
#endif
    default:           buf[0] = 0; break;
    }
}

/* list position i (an index into ROW_LIST) */
static void draw_row(int i, bool sel) {
    if (i < first_shown || i >= first_shown + SHOWN) return;
    TFT_eSPI &tft = a8_tft();
    const int row = ROW_LIST[i];
    int y = LIST_Y + (i - first_shown) * ROW_H;
    uint16_t bg = sel ? COL_SEL_BG : COL_BG;
    tft.fillRect(0, y, PANEL_W, ROW_H, bg);
    tft.setTextFont(FONT);
    tft.setTextColor(COL_TEXT);   /* (no text background: the 14 px rows were shorter than font 2's 16 px cell, 2026-12-19) */
    tft.setCursor(TEXT_X, y + (FONT == 1 ? 1 : (ROW_H - 16) / 2 + 1));   /* (20 px rows: 3) */
    tft.print(NAMES[row]);
    char v[24];
    value_text(row, v, sizeof(v));
    if (v[0]) {
        uint16_t c = sel ? COL_TEXT : COL_VALUE;
#ifdef A8_HDMI
        if (row == ROW_SCREEN && pend_mode != a8_display_hdmi_mode()) c = COL_PENDING;   /* selected too */
#endif
        tft.setTextColor(c);
        tft.setCursor(PANEL_W - TEXT_X - tft.textWidth(v), y + (FONT == 1 ? 1 : (ROW_H - 16) / 2 + 1));
        tft.print(v);
    }
}

#ifdef A8_HDMI
/* The footer: what the keys do (on Screen mode: FIRE tries the one picked). */
/* (A mode picked: also, in the small font between the list and the footer,
 * the way back should a kept mode show nothing - read while it still shows.) */
static void draw_footer(int sel) {
    TFT_eSPI &tft = a8_tft();
    const int list_end = LIST_Y + ROWS * ROW_H;            /* 212: the hint's line, to 220 */
    tft.fillRect(0, list_end, PANEL_W, 240 - list_end, COL_BG);
    tft.setTextFont(FONT);
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(8, LIST_Y + ROWS * ROW_H > 222 ? LIST_Y + ROWS * ROW_H : 222);   /* (the XL's 12 rows end at 224) */
    if (ROW_LIST[sel] != ROW_SCREEN) tft.print("LEFT / RIGHT: change    MENU: back");
    else if (pend_mode == a8_display_hdmi_mode()) tft.print("LEFT / RIGHT: pick a mode    MENU: back");
    else {
        tft.setTextColor(COL_PENDING, COL_BG);
        tft.print("FIRE: try this mode    MENU: back");
        tft.setTextFont(1);
        tft.setTextColor(COL_HINT, COL_BG);
        tft.setCursor(8, list_end);
#ifdef PICO_XL
        tft.print("Black screen later? Hold Yellow while it starts.");
#else
        tft.print("Black screen later? Hold button 3 at power-on.");   /* (6 px: 276) */
#endif
    }
}

/* FIRE on Screen mode: switch to the one picked and ask (10 s) whether to
 * keep it - nothing to do on a display that shows nothing: it goes back.
 * True if kept. */
static bool try_screen_mode(void) {
    const int old = a8_display_hdmi_mode();
    if (pend_mode == old) return false;
    while (a8_input_menu() & A8M_OK) delay(10);          /* FIRE let go: the next press keeps */
    Serial.printf("[settings] trying screen mode %s%c", a8_display_hdmi_mode_name(pend_mode), 10);
    bool keep = false;
    if (a8_display_set_hdmi_mode(pend_mode)) {
        TFT_eSPI &tft = a8_tft();
        const int bx = 30, by = 80, bw = 260, bh = 70;
        int shown = -1;
        for (uint32_t t0 = millis();;) {
            int left = 10 - (int)((millis() - t0) / 1000);
            if (left <= 0) break;
            if (left != shown) {
                shown = left;
                tft.fillRect(bx, by, bw, bh, COL_SEL_BG);
                tft.drawRect(bx, by, bw, bh, COL_TITLE);
                tft.setTextFont(FONT);
                tft.setTextColor(COL_TEXT, COL_SEL_BG);
                tft.setCursor(bx + 14, by + 12);
                tft.print("Keep this screen mode?");
                char t[40];
                snprintf(t, sizeof(t), "FIRE: keep    back in %d s", left);
                tft.setTextColor(COL_TITLE, COL_SEL_BG);
                tft.setCursor(bx + 14, by + 34);
                tft.print(t);
                tft.setTextFont(1);
                tft.setTextColor(COL_TEXT, COL_SEL_BG);
                tft.setCursor(bx + 14, by + 56);
#ifdef PICO_XL
                tft.print("Later: Yellow held at start = 800x480");
#else
                tft.print("Later: button 3 at power-on = 800x480");
#endif
            }
            uint8_t b = a8_input_menu();
            if (b & A8M_OK) { keep = true; break; }
            if (b & A8M_BACK) break;
            delay(10);
        }
        while (a8_input_menu() & (A8M_OK | A8M_BACK)) delay(10);
    }
    if (keep) {
        a8_settings.screen_mode = pend_mode;
        Serial.printf("[settings] screen mode %s kept%c", a8_display_hdmi_mode_name(pend_mode), 10);
        return true;
    }
    a8_display_set_hdmi_mode(old);
    Serial.printf("[settings] screen mode back to %s%c", a8_display_hdmi_mode_name(old), 10);
    return false;
}
#endif

static void draw_screen(int sel) {
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(COL_BG);
    tft.setTextFont(FONT);
    tft.setTextWrap(false);
    tft.setTextColor(COL_TITLE, COL_BG);
#ifdef PICO_TINY_SCREEN
    tft.setCursor(TEXT_X, 0);
    tft.print("SETTINGS");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(PANEL_W - TEXT_X - tft.textWidth("v" A8_VERSION), 0);
    tft.print("v" A8_VERSION);
    tft.drawFastHLine(0, 8, PANEL_W, COL_HINT);
    for (int i = 0; i < ROWS; i++) draw_row(i, i == sel);
    /* more above / below: a mark at the right edge */
    if (first_shown > 0) tft.fillTriangle(156, LIST_Y + 1, 153, LIST_Y + 4, 159, LIST_Y + 4, COL_HINT);
    if (first_shown + SHOWN < ROWS) {
        int yb = LIST_Y + SHOWN * ROW_H - 2;
        tft.fillTriangle(156, yb, 153, yb - 3, 159, yb - 3, COL_HINT);
    }
#else
    tft.setCursor(8, 6);
    tft.print("SETTINGS");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(320 - 8 - tft.textWidth("v" A8_VERSION), 6);
    tft.print("v" A8_VERSION);
    tft.drawFastHLine(0, 25, 320, COL_HINT);
    for (int i = 0; i < ROWS; i++) draw_row(i, i == sel);
#ifdef A8_HDMI
    draw_footer(sel);
#else
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(8, LIST_Y + ROWS * ROW_H > 222 ? LIST_Y + ROWS * ROW_H : 222);   /* (the XL's 12 rows end at 224) */
    tft.print("LEFT / RIGHT: change    MENU: back");
#endif
#endif
}

/* left / right on a row (dir -1 / +1) */
static bool change(int row, int dir) {
    switch (row) {
    case ROW_KEYBOARD: a8_settings.keyboard = (a8_settings.keyboard + dir + A8_KBD_MODES) % A8_KBD_MODES; return true;
    case ROW_FPS:      a8_settings.fps = !a8_settings.fps; return true;
    case ROW_MUSIC:    menu_music = !menu_music; pico_audio_menu_music_set(menu_music); return true;
    case ROW_LISTSTYLE: list_style = list_style == A8_LIST_CARDS ? A8_LIST_ROWS : A8_LIST_CARDS; return true;
    case ROW_MACHINE:  a8_settings.machine_800 = !a8_settings.machine_800; return true;
    case ROW_TV:       a8_settings.pal = !a8_settings.pal; return true;
    case ROW_SCALE:    a8_settings.scale = (a8_settings.scale + dir + A8_SCREEN_SCALES) % A8_SCREEN_SCALES; return true;
    case ROW_GAMESCR:  a8_settings.game_screen = (a8_settings.game_screen + dir + A8_GAMESCRS) % A8_GAMESCRS; return true;
    case ROW_SOUND: {
        int before = a8_settings.sound_out;
        a8_settings_sound_step(dir);
        return a8_settings.sound_out != before;
    }
#ifdef A8_HDMI
    case ROW_SCREEN:                         /* only picked: FIRE tries it (try_screen_mode) */
        pend_mode = (pend_mode + dir + a8_display_hdmi_modes()) % a8_display_hdmi_modes();
        return false;
#endif
    case ROW_PADDLES: {                      /* stops at the ends */
        int v = a8_settings.paddles + dir;
        if (v < 0 || v >= A8_PADDLES_LEVELS) return false;
        a8_settings.paddles = v;
        return true;
    }
    case ROW_VOLUME: {
        int v = pico_audio_get_volume_pct() + dir * 10;
        v = v < 0 ? 0 : v > 100 ? 100 : v;
        pico_audio_set_volume_pct(v);
        handoff_volume_write(v);             /* the Quad takes it back on exit */
        return false;                        /* not ours to store */
    }
    default: return false;
    }
}

void a8_settings_screen(void) {
    int sel = 0;
    bool dirty = false;
    first_shown = 0;
#ifdef A8_HDMI
    pend_mode = a8_display_hdmi_mode();
#endif
    draw_screen(sel);
    for (uint32_t t0 = millis(); a8_input_menu() && millis() - t0 < 1000; ) delay(10);
    uint8_t prev = 0xFF;
    uint32_t held_since = 0, last_repeat = 0;
    for (;;) {
        uint8_t b = a8_input_menu();
        uint8_t pressed = b & ~prev;
        uint32_t now = millis();
        uint8_t dirs = b & (A8M_UP | A8M_DOWN | A8M_LEFT | A8M_RIGHT);
        if (dirs && dirs == (prev & dirs)) {
            if (!held_since) held_since = now;
            if (now - held_since > 400 && now - last_repeat > 120) { pressed |= dirs; last_repeat = now; }
        } else {
            held_since = 0;
        }
        prev = b;

        int old = sel;
        if (pressed & A8M_UP)   sel = sel > 0 ? sel - 1 : ROWS - 1;
        if (pressed & A8M_DOWN) sel = sel < ROWS - 1 ? sel + 1 : 0;
        if (sel != old) {
            int top = first_shown;
            if (sel < first_shown) first_shown = sel;
            if (sel >= first_shown + SHOWN) first_shown = sel - SHOWN + 1;
            if (first_shown != top) draw_screen(sel);
            else { draw_row(old, false); draw_row(sel, true); }
#ifdef A8_HDMI
            draw_footer(sel);
#endif
        }
        const int row = ROW_LIST[sel];
        if (pressed & (A8M_LEFT | A8M_RIGHT | A8M_OK)) {
            if (row == ROW_BACK) { if (pressed & A8M_OK) break; }
            else if (row == ROW_PLAYERS) {
                if (pressed & A8M_OK) {
                    int8_t was[A8_SRCS];
                    for (int i = 0; i < A8_SRCS; i++) was[i] = (int8_t)a8_settings_player(i);
                    while (a8_input_menu() & A8M_OK) delay(10);
                    a8_settings_players_screen();
                    for (int i = 0; i < A8_SRCS; i++) if (was[i] != a8_settings_player(i)) dirty = true;
                    draw_screen(sel);
                    prev = 0xFF;                 /* MENU still down: not a "back" */
                    continue;
                }
            }
            else if (row == ROW_TEST || row == ROW_CONTROLLERS) {
                if (pressed & A8M_OK) {
                    while (a8_input_menu() & A8M_OK) delay(10);
                    if (row == ROW_TEST) a8_ctltest_screen();
                    else a8_settings_controllers_screen();
                    draw_screen(sel);
                    prev = 0xFF;                 /* MENU still down: not a "back" */
                    continue;
                }
#ifdef A8_HDMI
            } else if (row == ROW_SCREEN && (pressed & A8M_OK)) {
                if (try_screen_mode()) dirty = true;
                draw_screen(sel);
                prev = 0xFF;
                continue;
#endif
            } else {
                int dir = (pressed & A8M_LEFT) ? -1 : 1;
                if (change(row, dir)) dirty = true;
                draw_row(sel, true);
#ifdef A8_HDMI
                draw_footer(sel);
#endif
            }
        }
        if (pressed & A8M_BACK) break;
        delay(10);
    }
    while (a8_input_menu() & (A8M_BACK | A8M_OK)) delay(10);
    if (dirty) save();
}

/* ---- Settings > Players (2026-12-18) -----------------------------------
 * A row a controller: the player it is (left / right), green on the one it
 * comes as. The Joy-Con (and the unit's buttons) always someone's; a port
 * or a USB pad may be no one's. */
void a8_settings_players_screen(void) {
    static const char *const SRC_NAMES[A8_SRCS] = { "Port 1", "Port 2", "Thumbstick + buttons", "USB pad 1", "USB pad 2",
                                                    "BT pad 1", "BT pad 2" };
    /* (the BT pads, and their Bluetooth pads page - a8_ble.h - where
     * there's the ESP32-C3: A8_BLE) */
#ifdef A8_BLE
    const int NSRC = A8_SRCS;
#else
    const int NSRC = A8_SRC_BT1;
#endif
    /* (the pads' buttons and the BT pads' pairing: Settings > Controllers
     * since 2026-12-19 - this page only who plays which) */
    const int BTPADS = -1;
    static const char *const P_NAMES[5] = { "None", "Player 1", "Player 2", "Player 3", "Player 4" };
    /* (+ Set up a USB pad - its buttons, a8_usbmap.h - where there are USB
     * ports; + Back) */
    const int SETUP = -1, BACK = NSRC;
    const int N = BACK + 1;
    TFT_eSPI &tft = a8_tft();
#ifdef PICO_TINY_SCREEN
    const int rh = 10, y0 = 10, tx = 2, font = 1, w = 160;
#elif defined(A8_BLE)
    const int rh = 20, y0 = 30, tx = 16, font = 2, w = 320;   /* (eight rows; ten of 17 px with set-up and pairing) */
#else
    const int rh = 22, y0 = 34, tx = 16, font = 2, w = 320;
#endif
    auto row = [&](int i, bool sel) {
        const int y = y0 + i * rh;
        const uint16_t bg = sel ? COL_SEL_BG : COL_BG;
        tft.fillRect(0, y, w, rh, bg);
        tft.setTextFont(font);
        tft.setTextColor(COL_TEXT);
        tft.setCursor(tx, y + (font == 1 ? 1 : (rh - 16) / 2 + 1));
        if (i == BACK) { tft.print("Back"); return; }
        if (i == SETUP) { tft.print("Set up a USB / BT pad's buttons"); return; }
        if (i == BTPADS) { tft.print("Bluetooth pads: pair / forget"); return; }
        tft.print(SRC_NAMES[i]);
        const int p = a8_settings_player(i);
        const char *v = P_NAMES[p + 1];
        tft.setTextColor(sel ? COL_TEXT : p == a8_settings_player_default(i) ? TFT_GREEN : COL_VALUE);
        tft.setCursor(w - tx - tft.textWidth(v), y + (font == 1 ? 1 : (rh - 16) / 2 + 1));
        tft.print(v);
    };
    auto screen = [&](int sel) {
        tft.fillScreen(COL_BG);
        tft.setTextWrap(false);
        tft.setTextFont(font);
        tft.setTextColor(COL_TITLE, COL_BG);
#ifdef PICO_TINY_SCREEN
        tft.setCursor(tx, 0);
        tft.print("PLAYERS");
        tft.drawFastHLine(0, 8, w, COL_HINT);
#else
        tft.setCursor(8, 6);
        tft.print("PLAYER GAMEPAD ASSIGNMENT");
        tft.drawFastHLine(0, 25, w, COL_HINT);
#endif
        for (int i = 0; i < N; i++) row(i, i == sel);
#ifndef PICO_TINY_SCREEN
        tft.setTextFont(1);
        tft.setTextColor(COL_HINT, COL_BG);
        tft.setCursor(8, y0 + N * rh + 4);
        tft.print("Players 3 and 4: 400/800 and 5200 games only.");
        tft.setCursor(8, y0 + N * rh + 14);
        tft.print("A game can change these: Game Settings > Players.");
        tft.setTextFont(2);
        tft.setCursor(8, 222);
        tft.print("LEFT / RIGHT: change    MENU: back");
#endif
    };
    int sel = 0;
    screen(sel);
    for (uint32_t t0 = millis(); a8_input_menu() && millis() - t0 < 1000; ) delay(10);
    uint8_t prev = 0xFF;
    for (;;) {
        const uint8_t b = a8_input_menu(), pressed = b & ~prev;
        prev = b;
        const int old = sel;
        if (pressed & A8M_UP)   sel = sel > 0 ? sel - 1 : N - 1;
        if (pressed & A8M_DOWN) sel = sel < N - 1 ? sel + 1 : 0;
        if (sel != old) { row(old, false); row(sel, true); }
        if (sel == BACK && (pressed & A8M_OK)) break;
#ifdef A8_USBMAP
        if (sel == SETUP && (pressed & A8M_OK)) {
            while (a8_input_menu() & A8M_OK) delay(10);
            a8_usbmap_screen();
            screen(sel);
            prev = 0xFF;
            continue;
        }
#endif
#ifdef A8_BLE
        if (sel == BTPADS && (pressed & A8M_OK)) {
            while (a8_input_menu() & A8M_OK) delay(10);
            a8_ble_screen();
            screen(sel);
            prev = 0xFF;
            continue;
        }
#endif
        if (sel < NSRC && (pressed & (A8M_LEFT | A8M_RIGHT | A8M_OK))) {
            /* None, 1 .. 4 in turn (the Joy-Con: 1 .. 4) */
            const int lo = sel == A8_SRC_BUILTIN ? 0 : -1, n = 4 - lo;
            const int dir = (pressed & A8M_LEFT) ? -1 : 1;
            const int p = a8_settings_player(sel);
            a8_settings_set_player(sel, lo + ((p - lo + dir) % n + n) % n);
            row(sel, true);
        }
        if (pressed & A8M_BACK) break;
        delay(10);
    }
    while (a8_input_menu() & (A8M_BACK | A8M_OK)) delay(10);
}

/* ---- Settings > Controllers (2026-12-19) --------------------------------
 * The controllers themselves, apart from who plays which (Player gamepad
 * assignment): pair a Bluetooth pad (then its buttons' set-up, if it has
 * no profile), the paired ones (forget), a pad's buttons (from a list:
 * USB pad 1, 2, BT pad 1, 2), Controller test. */

/* A page of rows: the title, rows (name, value on the right), the hint
 * lines; OK on a row returns it, MENU / back -1. */
static int list_page(const char *title, int n, int sel, void (*text)(int i, char *name, char *value, uint16_t *col),
                     const char *hint1, const char *hint2) {
    TFT_eSPI &tft = a8_tft();
#ifdef PICO_TINY_SCREEN
    const int rh = 10, y0 = 10, tx = 2, font = 1, w = 160;
#else
    const int rh = 22, y0 = 34, tx = 16, font = 2, w = 320;
#endif
    char last[8][72] = {};                   /* (a row drawn again only when it changed) */
    auto row = [&](int i, bool on) {
        const int y = y0 + i * rh;
        const uint16_t bg = on ? COL_SEL_BG : COL_BG;
        char nm[40] = "", v[24] = "";
        uint16_t c = COL_VALUE;
        text(i, nm, v, &c);
        if (i < 8) {
            char key[72];
            snprintf(key, sizeof(key), "%d%04x|%s|%s", on, c, nm, v);
            if (!strcmp(key, last[i])) return;
            strcpy(last[i], key);
        }
        tft.fillRect(0, y, w, rh, bg);
        tft.setTextFont(font);
        tft.setTextColor(COL_TEXT);
        tft.setCursor(tx, y + (font == 1 ? 1 : (rh - 16) / 2 + 1));
        tft.print(nm);
        if (v[0]) {
            tft.setTextColor(on ? COL_TEXT : c);
            tft.setCursor(w - tx - tft.textWidth(v), y + (font == 1 ? 1 : (rh - 16) / 2 + 1));
            tft.print(v);
        }
    };
    tft.fillScreen(COL_BG);
    tft.setTextWrap(false);
    tft.setTextFont(font);
    tft.setTextColor(COL_TITLE, COL_BG);
#ifdef PICO_TINY_SCREEN
    tft.setCursor(tx, 0);
    tft.print(title);
    tft.drawFastHLine(0, 8, w, COL_HINT);
#else
    tft.setCursor(8, 6);
    tft.print(title);
    tft.drawFastHLine(0, 25, w, COL_HINT);
#endif
    for (int i = 0; i < n; i++) row(i, i == sel);
#ifndef PICO_TINY_SCREEN
    tft.setTextFont(1);
    tft.setTextColor(COL_HINT, COL_BG);
    if (hint1) { tft.setCursor(8, y0 + n * rh + 6); tft.print(hint1); }
    if (hint2) { tft.setCursor(8, y0 + n * rh + 16); tft.print(hint2); }
    tft.setTextFont(2);
    tft.setCursor(8, 222);
    tft.print("FIRE: open    MENU: back");
#endif
    for (uint32_t t0 = millis(); a8_input_menu() && millis() - t0 < 1000; ) delay(10);
    uint8_t prev = 0xFF;
    uint32_t redraw = millis();
    for (;;) {
        const uint8_t b = a8_input_menu(), pressed = b & ~prev;
        prev = b;
        const int old = sel;
        if (pressed & A8M_UP)   sel = sel > 0 ? sel - 1 : n - 1;
        if (pressed & A8M_DOWN) sel = sel < n - 1 ? sel + 1 : 0;
        if (sel != old) { row(old, false); row(sel, true); }
        if (millis() - redraw > 500) {           /* (a pad connecting meanwhile) */
            redraw = millis();
            for (int i = 0; i < n; i++) row(i, i == sel);
        }
        if (pressed & A8M_OK) { while (a8_input_menu() & A8M_OK) delay(10); return sel; }
        if (pressed & A8M_BACK) { while (a8_input_menu() & A8M_BACK) delay(10); return -1; }
        delay(10);
    }
}

#ifdef A8_USBMAP
/* Set up a pad's buttons: which pad (usb_pads 0, 1 USB, 2, 3 BT) */
static int pads_n(void) {
#ifdef A8_BLE
    return 4;
#else
    return 2;
#endif
}
static void pads_text(int i, char *name, char *value, uint16_t *col) {
    if (i == pads_n()) { strcpy(name, "Back"); return; }
    snprintf(name, 40, "%s pad %d", i < 2 ? "USB" : "BT", i % 2 + 1);
    A8UsbDiag d;
    a8_input_usb_diag(&d);
    if (!d.pad[i]) { strcpy(value, "not connected"); *col = COL_HINT; return; }
    snprintf(value, 24, "%04x:%04x %s", d.vid[i], d.pid[i], d.mapped[i] ? "set up" : "default");
    *col = d.mapped[i] ? TFT_GREEN : COL_VALUE;
}
#endif

/* The Controllers page's rows, as there are on the device */
enum { CT_PAIR, CT_PAIRED, CT_MULTI, CT_SETUP, CT_TEST, CT_BACK };
static int ct_rows[6], ct_n = 0;
static void ct_text(int i, char *name, char *value, uint16_t *col) {
    (void)col;
    static const char *const N[6] = { "Pair a Bluetooth pad", "Paired Bluetooth pads", "Two-pad BT devices",
                                      "Set up a pad's buttons", "Controller test", "Back" };
    strcpy(name, N[ct_rows[i]]);
    /* (a BT device with two pads - the Duo XL: both as BT pad 1 and 2, or its first only) */
    if (ct_rows[i] == CT_MULTI) strcpy(value, a8_settings_bt_multi() ? "Both pads" : "First only");
}

void a8_settings_controllers_screen(void) {
    ct_n = 0;
    /* (Set up a pad's buttons first, 2026-12-19) */
#ifdef A8_USBMAP
    ct_rows[ct_n++] = CT_SETUP;
#endif
#ifdef A8_BLE
    ct_rows[ct_n++] = CT_PAIR;
    ct_rows[ct_n++] = CT_PAIRED;
    ct_rows[ct_n++] = CT_MULTI;
#endif
    ct_rows[ct_n++] = CT_TEST;
    ct_rows[ct_n++] = CT_BACK;
    int sel = 0;
    for (;;) {
        sel = list_page("CONTROLLERS", ct_n, sel, ct_text, "Who plays which player:",
                        "Settings > Player gamepad assignment.");
        if (sel < 0 || ct_rows[sel] == CT_BACK) return;
        switch (ct_rows[sel]) {
#ifdef A8_BLE
        case CT_PAIR:   a8_ble_pair_screen(); break;
        case CT_PAIRED: a8_ble_screen(); break;
        case CT_MULTI:  a8_settings_set_bt_multi(!a8_settings_bt_multi()); break;
#endif
#ifdef A8_USBMAP
        case CT_SETUP: {
            int p = 0;
            for (;;) {
                p = list_page("SET UP A PAD'S BUTTONS", pads_n() + 1, p, pads_text,
#ifdef A8_GREEN_FIRE
                              "Its buttons by where they sit: FIRE, Red, Yellow,",
#else
                              "Its buttons by where they sit: FIRE, Green, Yellow,",
#endif
                              "Blue, shoulders, SELECT, START, HOME, what steers.");
                if (p < 0 || p == pads_n()) break;
                a8_usbmap_screen_pad(p);      /* (none if it isn't connected) */
            }
            break;
        }
#endif
        case CT_TEST:   a8_ctltest_screen(); break;
        default: break;
        }
    }
}

/* ---- Settings as the game list's gear tab (2026-12-19) -------------------
 * The rows as on the Settings screen, less Back; a8_settings.h. */
static int tab_list[24], tab_n = -1;
static bool tab_dirty = false;
static void tab_init(void) {
    if (tab_n >= 0) return;
    tab_n = 0;
#ifdef A8_HDMI
    pend_mode = a8_display_hdmi_mode();      /* (Screen mode shows the one in use) */
#endif
    for (int i = 0; i < ROWS && tab_n < 24; i++) {
        if (ROW_LIST[i] != ROW_BACK) tab_list[tab_n++] = ROW_LIST[i];
#ifdef A8_UI_FONTS
        /* (List style: the gear tab's only - the Settings screen's rows fill it) */
        if (ROW_LIST[i] == ROW_MUSIC && tab_n < 24) tab_list[tab_n++] = ROW_LISTSTYLE;
#endif
#ifdef A8_COVERS
        /* (Process covers, 2026-12-19: the console folders' covers - a8_covers.h) */
        if (ROW_LIST[i] == ROW_MUSIC && tab_n < 24) tab_list[tab_n++] = ROW_COVERS;
#endif
    }
}
static bool tab_page(int row) { return row == ROW_PLAYERS || row == ROW_TEST || row == ROW_CONTROLLERS || row == ROW_COVERS; }
int a8_settings_tab_rows(void) { tab_init(); return tab_n; }

void a8_settings_tab_draw_row(int i, int x, int y, int w, int h, int font, bool sel, bool editing) {
    tab_init();
    if (i < 0 || i >= tab_n) return;
    const int row = tab_list[i];
    TFT_eSPI &tft = a8_tft();
    const uint16_t bg = sel ? COL_SEL_BG : COL_BG;
    const int ty = y + (font == 1 ? 1 : (h - 16) / 2 + 1);
    tft.setTextFont(font);
    tft.setTextColor(sel ? COL_TEXT : 0x07FF);
    tft.setCursor(x, ty);
    tft.print(NAMES[row]);
    char v[28];
    value_text(row, v, sizeof(v));
    if (!v[0]) return;
    uint16_t c = sel ? COL_TEXT : COL_VALUE;
#ifdef A8_HDMI
    if (row == ROW_SCREEN && pend_mode != a8_display_hdmi_mode()) c = COL_PENDING;
#endif
    if (editing) {                           /* being changed: lit, < > round it */
        char e[32];
        snprintf(e, sizeof(e), "< %s >", v);
        const int vw = tft.textWidth(e) + 6;
        tft.fillRect(w - x - vw + 3, y, vw, h, COL_TITLE);
        tft.setTextColor(TFT_BLACK, COL_TITLE);
        tft.setCursor(w - x - vw + 6, ty);
        tft.print(e);
        return;
    }
    tft.setTextColor(c);
    tft.setCursor(w - x - tft.textWidth(v), ty);
    tft.print(v);
}

int a8_settings_tab_ok(int i) {
    tab_init();
    if (i < 0 || i >= tab_n) return 0;
    const int row = tab_list[i];
    if (!tab_page(row)) {
#ifdef A8_HDMI
        pend_mode = a8_display_hdmi_mode();
#endif
        return 1;
    }
    while (a8_input_menu() & A8M_OK) delay(10);
    if (row == ROW_COVERS) return 3;               /* (the game list's to do: it's made again after) */
    if (row == ROW_PLAYERS) {
        int8_t was[A8_SRCS];
        bool changed = false;
        for (int k = 0; k < A8_SRCS; k++) was[k] = (int8_t)a8_settings_player(k);
        a8_settings_players_screen();
        for (int k = 0; k < A8_SRCS; k++) if (was[k] != a8_settings_player(k)) changed = true;
        if (changed) save();
    } else if (row == ROW_TEST) {
        a8_ctltest_screen();
    } else {
        a8_settings_controllers_screen();
    }
    return 2;
}

void a8_settings_tab_change(int i, int dir) {
    tab_init();
    if (i < 0 || i >= tab_n) return;
    if (change(tab_list[i], dir)) tab_dirty = true;
}

void a8_settings_tab_done(int i, bool fire) {
    tab_init();
    if (i >= 0 && i < tab_n) {
#ifdef A8_HDMI
        if (tab_list[i] == ROW_SCREEN) {
            if (fire && try_screen_mode()) tab_dirty = true;
            pend_mode = a8_display_hdmi_mode();
        }
#else
        (void)fire;
#endif
    }
    if (tab_dirty) { save(); tab_dirty = false; }
}

const char *a8_settings_tab_hint(int i, bool editing) {
    tab_init();
    const int row = i >= 0 && i < tab_n ? tab_list[i] : ROW_BACK;
#ifdef PICO_TINY_SCREEN
    if (editing) return row == ROW_SCREEN ? "<>:pick Red:try" : "<>:change Red:done";
    return tab_page(row) ? "Red:open" : "Red:change";
#else
    if (editing) {
#ifdef A8_HDMI
        if (row == ROW_SCREEN) return "LEFT / RIGHT: pick a mode    FIRE: try it";
#endif
        return "LEFT / RIGHT: change    FIRE: done";
    }
    return tab_page(row) ? "FIRE: open    < >: tab" : "FIRE: change    < >: tab";
#endif
}
