/* a8_menu.cpp - the game list.
 *
 * Lists the Atari files on the ARCADE ROMS drive (the root and its folders,
 * three deep): .xex .com .exe executables, .car .rom .bin cartridges, .a52
 * 5200 cartridges and .atr .xfd disk images and .zip files holding one of
 * those (a8_zip.cpp; not
 * the arcade's zips - a8z_is_game), by
 * their long names, sorted, then "Settings" (a8_settings.cpp) and
 * "ROM Drive (USB)",
 * which reboots into USB drive mode to copy games over (pico_drive.cpp).
 * Up/down scroll, fire / START picks (an 800XL), SELECT picks as a
 * 400/800 (four joysticks, OS-B), MENU goes back to the Quad. Green on a
 * game opens its Game Settings (a8_gamecfg.cpp).
 */
#include <Arduino.h>
#include <strings.h>
#include "a8_menu.h"
#include "a8_display.h"
#include "a8_input.h"
#include "pico_romfs.h"
#include "pico_handoff.h"
#include <hardware/structs/watchdog.h>       /* standalone or chain-booted (Update firmware) */
#include "pico_drive.h"
#include "a8_settings.h"
#include "a8_gamecfg.h"
#include "a8_unzip_core.h"
#include "a8_platform.h"
#include "vcs_host.h"
#include "pico_audio.h"
#include "a8_ui_font.h"
#include "a8_covers.h"
#ifdef PICO_XL
#include "xl_board.h"                    /* xl_dbg: the debug UART */
#endif
/* (Inter's fonts: unloaded after drawing - a8_ui_font.h; nothing otherwise) */
#ifdef A8_UI_FONTS
#define UF_END() a8_uf_end()
#else
#define UF_END() do {} while (0)
#endif

#ifdef PICO_XL
/* (the Duo XL: its list at the end of the Atari screen buffer, below - 300
 * of a card's 174-byte entries leave its first 39 KB to the zip's unpacking
 * and the scan's zip directories, 2026-12-16) */
static const int MAX_GAMES = 300;      /* + the Settings and ROM drive rows */
#else
static const int MAX_GAMES = 128;      /* + the Settings and ROM drive rows */
#endif
#ifdef A8_SD
/* (info: its icons - a8_settings_path_info -, db: a 2600 game's database
 * Thumbstick, 0xFF not looked up yet: both 2026-12-19) */
struct Game { char path[128]; char name[40]; bool osb; char kind[5]; bool fav; uint8_t info, db; };   /* (a card's long names) */
#else
struct Game { char path[48]; char name[40]; bool osb; char kind[5]; bool fav; uint8_t info, db; };
#endif

/* What the file is, shown at the right of its row: two files can share a
 * name ("Slime" = SLIME.BIN and SLIME.ZIP). */
/* A raw cartridge of `size` bytes ending in `tail`: a 5200 one? */
static bool raw_5200(const uint8_t *tail, size_t size) {
    int r = a8_raw_cart_is_5200(tail, (long)size);
#ifdef PICO_5200
    return r != 0;                       /* can't tell: a 5200 one here (main.cpp) */
#else
    return r > 0;
#endif
}

static const char *kind_of(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "";
    if (!strcasecmp(dot, ".zip")) return "ZIP";
    if (!strcasecmp(dot, ".atr") || !strcasecmp(dot, ".xfd")) return "DISK";
    if (!strcasecmp(dot, ".a52")) return "5200";
#ifdef A8_VCS
    if (!strcasecmp(dot, ".a26")) return "2600";
#endif
    if (!strcasecmp(dot, ".rom") || !strcasecmp(dot, ".bin")) {
        /* a 5200 cartridge by its last bytes (a8_raw_cart_is_5200) */
        /* (a peek: on the SD card, not the whole file loaded) */
        uint8_t tail[6];
        size_t size;
#ifdef A8_VCS
        /* a 2600 one by its size and vectors (vcs_host.cpp) - first: the
         * 5200 test takes a cartridge it can't tell */
        if (romfs_peek(path, -6, tail, sizeof(tail), &size) && size >= 2048 &&
            vcs_raw_cart_is_2600(tail, (long)size)) return "2600";
#endif
        if (romfs_peek(path, -6, tail, sizeof(tail), &size) && size >= 4096 && raw_5200(tail, size)) return "5200";
        return "CART";
    }
    if (!strcasecmp(dot, ".car")) {
        uint8_t head[16];
        size_t size;
        if (romfs_peek(path, 0, head, sizeof(head), &size) && a8_car_is_5200(head)) return "5200";
        return "CART";
    }
    return "XEX";
}
/* The folder says which machine (a path with "2600" / "5200" in a folder's
 * name - the card's Atari2600 / Atari5200): for a game its file can't tell
 * (a cartridge, a zip; 2026-12-17: a zipped 2600 .bin was listed as an
 * 800 one). Not a .xex or a disk. */
static const char *folder_kind(const char *path, const char *kind) {
    if (strcmp(kind, "ZIP") && strcmp(kind, "CART")) return kind;
    const char *slash = strrchr(path, '/');
    if (!slash) return kind;
    char dir[96];
    size_t n = (size_t)(slash - path);
    if (n >= sizeof(dir)) n = sizeof(dir) - 1;
    for (size_t i = 0; i < n; i++) dir[i] = (char)tolower((unsigned char)path[i]);
    dir[n] = 0;
#ifdef A8_VCS
    if (strstr(dir, "2600")) return "2600";
#endif
    if (strstr(dir, "5200")) return "5200";
    return kind;
}

static bool picked_alt = false, picked_osb = false;
static char picked_kind[8] = "";
bool a8_menu_picked_alt(void) { return picked_alt; }
const char *a8_menu_picked_kind(void) { return picked_kind; }
bool a8_menu_picked_osb(void) { return picked_osb; }
#if defined(PICO_FRUITJAM) && !defined(PICO_XL)   /* (the XL PCB has no PSRAM) */
/* (in its PSRAM: the list is only used here, never by the emulator, and the
 * Fruit Jam's SRAM is short with HDMI sound - 36 KB for its packet queue;
 * PSRAM isn't zeroed at start, but every entry is written before use) */
PSRAM static Game games[MAX_GAMES + 2];
#elif defined(PICO_XL)
/* (The Duo XL PCB: no PSRAM, and its SRAM is short with HDMI sound and the
 * LCD mirror (the menus' 75 KB canvas comes from the heap). The list lives
 * at the end of the emulator's screen buffer instead (a8_platform.c, 90 KB):
 * idle until a game starts, and the list isn't used from then on (the game
 * file's path is copied first, main.cpp; back to the list is a reboot). A
 * zip's unpacking uses the buffer's first 36 KB (a8_zip.cpp: the deflate
 * window and a sector) - below the list.) */
extern "C" uint8_t *a8_screen_scratch(size_t *size);    /* a8_platform.c */
static_assert(384 * 240 - (MAX_GAMES + 2) * sizeof(Game) - 8 >= 32768 + 4096,
              "the game list must stay clear of a8_zip.cpp's dictionary and sector");
static const size_t XL_CD_AT = 8192;     /* the scan's zip directory (16 KB + 22 at most), add_game */
static_assert(384 * 240 - (MAX_GAMES + 2) * sizeof(Game) - 8 >= XL_CD_AT + 16384 + 22,
              "the game list must stay clear of the scan's zip directory");
static Game *xl_games(void) {
    size_t cap;
    uint8_t *s = a8_screen_scratch(&cap);
    return (Game *)(s + ((cap - (MAX_GAMES + 2) * sizeof(Game)) & ~(size_t)7));
}
#define games (xl_games())
#else
static Game games[MAX_GAMES + 2];
#endif
static int found = 0;                  /* games on the drive; then Settings, then the drive */
static int game_count = 0;

/* Atari OS / BASIC ROM files (used by the emulator, not games) */
static bool system_rom(const char *path) {
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    static const char *const prefixes[] = { "ATARIOS", "ATARIXL", "ATARIBAS", "5200" };
    for (const char *p : prefixes) if (strncasecmp(name, p, strlen(p)) == 0) return true;
    return false;
}

static bool supported(const char *path) {
    if (system_rom(path)) return false;
    const char *dot = strrchr(path, '.');
    if (!dot) return false;
    static const char *const exts[] = { ".xex", ".com", ".exe", ".car", ".rom",
                                        ".bin", ".a52", ".atr", ".xfd", ".zip" };
    for (const char *e : exts) if (strcasecmp(dot, e) == 0) return true;
#ifdef A8_VCS
    if (strcasecmp(dot, ".a26") == 0) return true;        /* the 2600 (vcs_host.cpp) */
#endif
    return false;
}

/* A zip is listed only if it holds an Atari game (a8z_is_game): the drive
 * is shared with the arcade, whose game zips sit beside ours. Then its kind:
 * "5200" for a 5200 game (an .a52; a .car of a 5200 type or a .bin / .rom
 * that looks like one - unpacked here just to see its ends), else "ZIP".
 * nullptr = not an Atari game. */
static uint32_t list_files = 0, list_zips_read = 0, list_cd_only = 0;   /* (the scan's log) */
static const char *zip_kind(const char *path) {
    size_t cap;
    uint8_t *buf;
    const uint8_t *zip;
    size_t zsize;
#ifdef A8_SD
    /* From the card: first its central directory alone (the end of the zip)
     * for a8z_is_game - an arcade zip, or anything else not an Atari game,
     * is passed by without reading it whole (the Duo XL's list took a minute
     * with a full card, 2026-12-16). As a zip of its own: the directory, then
     * the end record pointing at it (offset 0). */
    if (romfs_from_card(path)) {
        uint8_t eocd[22];
        size_t fsz;
        if (!romfs_peek(path, -22, eocd, sizeof(eocd), &fsz)) return nullptr;
        const uint32_t sig = eocd[0] | eocd[1] << 8 | eocd[2] << 16 | (uint32_t)eocd[3] << 24;
        const uint32_t cds = eocd[12] | eocd[13] << 8 | eocd[14] << 16 | (uint32_t)eocd[15] << 24;
        const uint32_t cdo = eocd[16] | eocd[17] << 8 | eocd[18] << 16 | (uint32_t)eocd[19] << 24;
        /* (into the heap, not the canvas: the screen keeps showing the
         * scan - a canvas lent out shows black, a8_display.cpp) */
        if (sig == 0x06054b50u && cds <= 16384 && cdo + cds <= fsz) {   /* (no zip comment) */
#ifdef PICO_XL
            /* (the Duo XL: in the Atari screen buffer, idle until a game
             * starts - past the card's ROM paths (pico_romfs.cpp, 4 KB on),
             * below the list's entries (36 KB on at least). Not the heap:
             * ~7 KB was left there with HDMI and the LCD, and a 16 KB
             * directory taken from it, or the holes it left, froze the
             * debug build after the scan of 50 games, 2026-12-16) */
            size_t scap;
            uint8_t *cd = a8_screen_scratch(&scap) + XL_CD_AT;
#else
            uint8_t *cd = (uint8_t *)malloc(cds + 22);
#endif
            if (cd) {
                size_t s;
                const bool got = romfs_peek(path, (long)cdo, cd, cds, &s);
                memcpy(cd + cds, eocd, sizeof(eocd));
                memset(cd + cds + 16, 0, 4);
                const bool game = got && a8z_is_game(cd, cds + 22);
#ifndef PICO_XL
                free(cd);
#endif
                list_cd_only++;
                if (!game) return nullptr;
            }
        }
        list_zips_read++;
    }
#endif
    buf = a8_display_scratch(&cap);                /* idle until a game starts */
    if (romfs_map(path, &zip, &zsize)) {
        /* the whole scratch is free for unpacking */
    } else {
        if (!romfs_read(path, buf, cap, &zsize)) return nullptr;
        zip = buf;
    }
    if (!a8z_is_game(zip, zsize)) return nullptr;
    a8z_entry e;
    if (!a8z_find(zip, zsize, &e)) return "ZIP";
    const char *dot = strrchr(e.name, '.');
    if (!dot) return "ZIP";
    if (!strcasecmp(dot, ".a52")) return "5200";
#ifdef A8_VCS
    if (!strcasecmp(dot, ".a26")) return "2600";
#endif
    bool car = !strcasecmp(dot, ".car");
    if (!car && strcasecmp(dot, ".bin") && strcasecmp(dot, ".rom")) return "ZIP";
    const bool size_5200 = e.usize >= 4096 && e.usize <= 40 * 1024;   /* 5200 carts: 4-40 KB */
#ifdef A8_VCS
    /* a 2600 cartridge's sizes (2-32 KB): its vectors looked at too, as a
     * loose one's (kind_of) */
    const bool size_2600 = !car && (e.usize == 2048 || e.usize == 4096 || e.usize == 8192 ||
                                    e.usize == 12288 || e.usize == 16384 || e.usize == 32768);
#else
    const bool size_2600 = false;
#endif
    if (!car && !size_5200 && !size_2600) return "ZIP";
    /* dict + sector after the zip (if it's in the scratch too) */
    size_t used = zip == buf ? (zsize + 3) & ~(size_t)3 : 0;
    if (used + A8Z_DICT + A8Z_SECTOR > cap) return "ZIP";
    uint8_t head[16], tail[6];
    if (!a8z_ends(&e, buf + used, buf + used + A8Z_DICT, head, sizeof(head), tail)) return "ZIP";
    if (car) return a8_car_is_5200(head) ? "5200" : "ZIP";
#ifdef A8_VCS
    if (size_2600 && vcs_raw_cart_is_2600(tail, (long)e.usize)) return "2600";   /* (first: as kind_of) */
#endif
    return size_5200 && raw_5200(tail, e.usize) ? "5200" : "ZIP";
}

/* The scan's progress on the screen (a card with many files takes a while):
 * twice a second. */
static unsigned long list_shown_at = 0;
static const uint16_t COL_TITLE_PROGRESS = 0xFD20;   /* (the list's title orange) */
static void list_progress(void) {
    if (millis() - list_shown_at < 500) return;
    list_shown_at = millis();
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(TFT_BLACK);                     /* (the canvas whole again: shown) */
    /* centred, larger (2026-12-16: small, at the left) */
    char l1[40], l2[40];
    snprintf(l1, sizeof(l1), "Reading %s...", romfs_where());
    snprintf(l2, sizeof(l2), "%lu files, %d games", (unsigned long)list_files, game_count);
#ifdef PICO_TINY_SCREEN
    tft.setTextFont(1);
    tft.setTextSize(1);
    const int w = 160, y1 = 28, y2 = 44;
#else
    tft.setTextFont(2);
    tft.setTextSize(2);
    const int w = 320, y1 = 84, y2 = 124;
#endif
    tft.setTextColor(COL_TITLE_PROGRESS, TFT_BLACK);
    tft.setCursor((w - tft.textWidth(l1)) / 2, y1);
    tft.print(l1);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setCursor((w - tft.textWidth(l2)) / 2, y2);
    tft.print(l2);
    tft.setTextSize(1);
}

static bool add_game(const char *path, const char *display, uint32_t size, void *) {
    list_files++;
    list_progress();
    if (!supported(path) || size == 0) return true;
    const unsigned long t0 = millis();
    const char *kind = kind_of(path);
    if (!strcasecmp(kind, "ZIP") && !(kind = zip_kind(path))) {
        Serial.printf("[menu] %-22s skipped: no Atari game inside (%lu ms)\n", path, (unsigned long)(millis() - t0));
        return true;
    }
    kind = folder_kind(path, kind);
    /* The same game twice (the card's and the flash drive's - the card is
     * listed first): one line, the later one's path (the flash drive's,
     * which starts without a copy from the card) */
    {
        char nm[sizeof(games[0].name)];
        strncpy(nm, display, sizeof(nm) - 1);
        nm[sizeof(nm) - 1] = 0;
        char *d = strrchr(nm, '.');
        if (d && d != nm) *d = 0;
        for (int i = 0; i < game_count; i++) {
            if (strcasecmp(games[i].name, nm) || strcasecmp(games[i].kind, kind)) continue;
            Serial.printf("[menu] %-22s the same as %s: this one listed%c", path, games[i].path, 10);
            strncpy(games[i].path, path, sizeof(games[i].path) - 1);
            games[i].path[sizeof(games[i].path) - 1] = 0;
            return true;
        }
    }
    if (game_count >= MAX_GAMES) return false;
    Game &g = games[game_count++];
    strncpy(g.path, path, sizeof(g.path) - 1);
    g.path[sizeof(g.path) - 1] = 0;
    /* "-osb" / "(OS-B)" / "[400-800]" in the name: a 400/800 game */
    char low[64];
    size_t n = strlen(display);
    if (n >= sizeof(low)) n = sizeof(low) - 1;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)display[i]);
    low[n] = 0;
    g.osb = strstr(low, "osb") || strstr(low, "os-b") || strstr(low, "400-800");
    strncpy(g.kind, kind, sizeof(g.kind) - 1);
    g.kind[sizeof(g.kind) - 1] = 0;
    Serial.printf("[menu] %-22s %-5s %7lu  %s\n", path, g.kind, (unsigned long)size, display);
    /* shown without its extension */
    strncpy(g.name, display, sizeof(g.name) - 1);
    g.name[sizeof(g.name) - 1] = 0;
    char *dot = strrchr(g.name, '.');
    if (dot && dot != g.name) *dot = 0;
    return true;
}

static int by_name(const void *a, const void *b) {
    return strcasecmp(((const Game *)a)->name, ((const Game *)b)->name);
}

/* ---- drawing --------------------------------------------------------- */

#ifdef PICO_TINY_SCREEN
/* 160x80 panel: the 6x8 font, 10 px rows, a one-line hint. */
static const int ROW_H = 10, LIST_Y = 11, ROWS = 6, PANEL_W = 160, FONT = 1, TEXT_X = 2;
#else
static const int ROW_H = 18, LIST_Y = 30, ROWS = 10, PANEL_W = 320, FONT = 2, TEXT_X = 12;
/* (the hint, then the status bar under it - 2026-12-19: the hint was at 222) */
static const int HINT_Y = 211, STATUS_Y = 229;
#endif
static const uint16_t COL_BG = TFT_BLACK, COL_TEXT = TFT_WHITE, COL_SEL_BG = 0x2A69,
                      COL_TITLE = 0xFD20, COL_HINT = TFT_DARKGREY;
#ifdef A8_UI_FONTS
/* (the list styles' and Inter's colours, 2026-12-19: a tile, the picked
 * row / card and their edges, a second line's grey, the help text) */
static const uint16_t COL_TILE = 0x1107, COL_TILE_EDGE = 0x2A4F, COL_CARD = 0x0949, COL_CARD_EDGE = 0x2B57,
                      COL_DIM_EDGE = 0x2945, COL_DETAIL = 0x9D55, COL_HELP = 0xCE79;
#endif

/* ---- the tabs ---------------------------------------------------------
 * All, 800 (400/800/XL: .xex, cartridges, disks, zips of them), 5200 and
 * 2600 - by each game's kind, not its folder. Shown as chips across the
 * top when the list has games of two machines or more (a tab with none is
 * left out); Yellow steps to the next (2026-12-17: the stick's left / right
 * now). Settings and the ROM drive are at
 * the end of every tab. The tab is kept for the next start (a8_settings,
 * saved as a game is picked). (2026-12-16: the machines' games were all in
 * one list.) */
/* (FAV, 2026-12-17: the favourites - Game Settings > Favorite - of every
 * machine; last in the enum, as the saved tab counts, second on screen) */
/* (SYS, 2026-12-17: the gear - Settings and the ROM drive, last on screen;
 * they were the last rows of every tab until then. Never saved as the tab:
 * a8_settings_save_list_tab is called only as a game is picked.) */
enum { TAB_ALL, TAB_800, TAB_5200, TAB_2600, TAB_FAV, TAB_SYS, TABS };
static const char *const TAB_NAMES[TABS] = { "ALL", "800", "5200", "2600", "FAV", "" };
static const int TAB_ORDER[TABS] = { TAB_ALL, TAB_FAV, TAB_800, TAB_5200, TAB_2600, TAB_SYS };   /* as shown */
static const int SYS_ROWS = 2;                 /* Settings, ROM Drive (USB) */
/* (+ Update firmware, 2026-12-18: standalone only - not when the adapter
 * chain-booted us, its tag in scratch[0]; the boot ROM's BOOTSEL drive for
 * a new image, as MENU held at power-on does. Not in games[]: its row is
 * found + 2, its name row_name's.) */
static bool menu_standalone = false;           /* (a8_menu_pick: at its start) */
static int sys_rows(void) { return menu_standalone ? SYS_ROWS + 1 : SYS_ROWS; }
/* (2026-12-19: the gear tab is Settings' own rows - a8_settings_tab_* -
 * then the ROM drive (and Update firmware); the "Settings" row is gone.
 * A settings row's list index: SET_BASE() + its row. set_edit: its value
 * being changed - LEFT / RIGHT change it, not the tab) */
static int set_n = 0;
static bool set_edit = false;
static int SET_BASE(void) { return found + SYS_ROWS + 2; }
static const char *const UPDATE_NAME = "Update firmware";
#ifdef PICO_TINY_SCREEN
static const char *const TAB_TITLES[TABS] = { "ALL GAMES", "ATARI 800", "ATARI 5200", "ATARI 2600", "FAVORITES",
                                              "SETTINGS" };
#endif
static int tab = TAB_ALL;
static int tab_count[TABS];

static int tab_of(int i) {
    if (!strcmp(games[i].kind, "5200")) return TAB_5200;
    if (!strcmp(games[i].kind, "2600")) return TAB_2600;
    return TAB_800;
}
static bool in_tab(int i, int t) {
    if (t == TAB_SYS) return false;
    return t == TAB_ALL || (t == TAB_FAV ? games[i].fav : tab_of(i) == t);
}
static void count_tabs(void);
/* Each game's favourite as saved (a8_settings), the tabs counted again;
 * the tab kept if it still has games. (After Settings / Game Settings:
 * 2026-12-17, the FAV tab was gone after Settings.) */
static void refresh_favs(void) {
    for (int i = 0; i < found; i++) {
        games[i].fav = a8_settings_path_fav(games[i].path);
        games[i].info = a8_settings_path_info(games[i].path);
    }
    count_tabs();
}
static void count_tabs(void) {
    memset(tab_count, 0, sizeof(tab_count));
    for (int i = 0; i < found; i++) {
        tab_count[tab_of(i)]++;
        if (games[i].fav) tab_count[TAB_FAV]++;
    }
    tab_count[TAB_ALL] = found;
    tab_count[TAB_SYS] = set_n + sys_rows() - 1;   /* (Settings' rows, the drive, Update) */
}
/* A tab's chip is shown: All with games, the gear always, Favorites with
 * one, a machine's with its games when two machines or more have some
 * (one machine's alone: All has them all). */
static bool tab_shown(int t) {
    if (t == TAB_SYS) return true;
    if (t == TAB_ALL) return found > 0;
    if (t == TAB_FAV) return tab_count[TAB_FAV] > 0;
    int n = 0;
    for (int m = TAB_800; m <= TAB_2600; m++) if (tab_count[m]) n++;
    return n >= 2 && tab_count[t] > 0;
}
/* the tab kept if it's still shown, else All (no games: the gear) */
static void tab_fix(void) {
    if (tab < 0 || tab >= TABS || !tab_shown(tab)) tab = found ? TAB_ALL : TAB_SYS;
}
/* The next tab shown (dir 1) or the one before (-1). */
static int tab_step(int t, int dir) {
    int at = 0;
    for (int i = 0; i < TABS; i++) if (TAB_ORDER[i] == t) at = i;
    do {
        at = (at + (dir > 0 ? 1 : TABS - 1)) % TABS;
        t = TAB_ORDER[at];
    } while (!tab_shown(t));
    return t;
}
/* The tab's rows: its games (the gear's: Settings and the ROM drive). */
static int view_n(void) { return tab_count[tab]; }
/* The list index (games[]) of the tab's row pos (Settings, the drive:
 * found, found + 1 - kept after the games). */
static int view_at(int pos) {
    if (tab == TAB_SYS) return pos < set_n ? SET_BASE() + pos : found + 1 + (pos - set_n);
    const int n = tab_count[tab];
    if (pos >= n) return found + SYS_ROWS + 1; /* (not a row) */
    if (tab == TAB_ALL) return pos;
    for (int i = 0; i < found; i++)
        if (in_tab(i, tab) && pos-- == 0) return i;
    return found;
}
/* The tab's row showing list index idx, or -1. */
static int view_pos(int idx) {
    if (idx >= found) {
        if (tab != TAB_SYS || idx == found) return -1;     /* (the Settings row: not shown) */
        return idx >= SET_BASE() ? idx - SET_BASE() : set_n + (idx - found - 1);
    }
    if (tab == TAB_SYS) return -1;
    if (tab == TAB_ALL) return idx;
    if (!in_tab(idx, tab)) return -1;
    int pos = 0;
    for (int i = 0; i < idx; i++) if (in_tab(i, tab)) pos++;
    return pos;
}

/* The menu music's song, in the top bar where the tabs are, as it starts
 * (2026-12-17): shown 3.5 s, its last second fading, then the tabs again. */
static const uint32_t SONG_SHOWN_MS = 3500, SONG_FADE_MS = 1000;
#ifndef PICO_TINY_SCREEN
static const int TABS_W = 248;                 /* the chips' width of the top bar (the counter's after) */
static int tabs_end = TABS_W;                  /* where the chips drawn end (the counter clears from there:
                                                * 2026-12-17, it wiped the gear chip's right edge) */
#endif
static bool song_on = false;
static uint32_t song_at = 0;
static int song_level = -1;                    /* the fade's step drawn (0 full .. 8 gone) */
static uint16_t fade_to_bg(uint16_t c, int level) {   /* (COL_BG is black) */
    const int k = 8 - level;
    const int r = ((c >> 11) & 31) * k / 8, g = ((c >> 5) & 63) * k / 8, b = (c & 31) * k / 8;
    return (uint16_t)(r << 11 | g << 5 | b);
}
static void draw_song(int level) {
    TFT_eSPI &tft = a8_tft();
    const uint16_t c = fade_to_bg(COL_TITLE, level);
    const char *name = pico_audio_menu_song_name();
#ifdef PICO_TINY_SCREEN
    tft.fillRect(0, 0, 100, 9, COL_BG);
    tft.setTextFont(FONT);
    tft.setTextColor(c, COL_BG);
    tft.setCursor(TEXT_X, 1);
    char t[17];
    snprintf(t, sizeof(t), "%s", name);         /* (16 characters fit) */
    tft.print(t);
#else
    tft.fillRect(0, 0, tabs_end, 25, COL_BG);
    tft.fillCircle(11, 17, 3, c);               /* a note */
    tft.drawFastVLine(14, 5, 12, c);
    tft.drawLine(14, 5, 18, 8, c);
#ifdef A8_UI_FONTS
    a8_uf_print_fit(A8_UF_BODY, 24, 18, tabs_end - 24, name, c, COL_BG);
    UF_END();
#else
    tft.setTextFont(2);
    tft.setTextColor(c, COL_BG);
    tft.setCursor(24, 5);
    tft.print(name);
#endif
#endif
}

static void draw_tabs(void) {
    if (song_on) { draw_song(song_level < 0 ? 0 : song_level); return; }
    TFT_eSPI &tft = a8_tft();
#ifdef PICO_TINY_SCREEN
    tft.fillRect(0, 0, 100, 9, COL_BG);
    tft.setTextFont(FONT);
    tft.setTextColor(COL_TITLE, COL_BG);
    tft.setCursor(TEXT_X, 1);
    tft.print(TAB_TITLES[tab]);
    return;
#else
    tft.fillRect(0, 0, tabs_end, 25, COL_BG);
    tft.setTextFont(2);
    int x = 6;
    for (int k = 0; k < TABS; k++) {
        const int t = TAB_ORDER[k];
        if (!tab_shown(t)) continue;
#ifdef A8_UI_FONTS
        const int w = t == TAB_SYS ? 24 : a8_uf_width(A8_UF_LABEL, TAB_NAMES[t]) + 14;
#else
        const int w = t == TAB_SYS ? 24 : tft.textWidth(TAB_NAMES[t]) + 12;
#endif
        const uint16_t fg = t == tab ? COL_BG : COL_HINT, bg = t == tab ? COL_TITLE : COL_BG;
        if (t == tab) tft.fillRoundRect(x, 4, w, 18, 5, COL_TITLE);
        else tft.drawRoundRect(x, 4, w, 18, 5, COL_HINT);
        if (t == TAB_SYS) {
            /* a gear: 8 teeth round a wheel, a hole in it */
            static const int8_t TOOTH[8][2] = { {0,-6}, {4,-4}, {6,0}, {4,4}, {0,6}, {-4,4}, {-6,0}, {-4,-4} };
            const int cx = x + w / 2, cy = 13;
            for (int i = 0; i < 8; i++) tft.fillRect(cx + TOOTH[i][0] - 1, cy + TOOTH[i][1] - 1, 3, 3, fg);
            tft.fillCircle(cx, cy, 5, fg);
            tft.fillCircle(cx, cy, 2, bg);
        } else {
#ifdef A8_UI_FONTS
            a8_uf_print(A8_UF_LABEL, x + 7, 13 + a8_uf_cap(A8_UF_LABEL) / 2, TAB_NAMES[t], fg, bg);
#else
            tft.setTextColor(fg, bg);
            tft.setCursor(x + 6, 5);
            tft.print(TAB_NAMES[t]);
#endif
        }
        x += w + 5;
    }
    tabs_end = x > TABS_W ? x : TABS_W;
    UF_END();
#endif
}

/* The footer: what the buttons do on this row (SELECT's other machine: an
 * 8-bit game's only - not a 5200 or 2600 one's). Redrawn when it changes. */
static const char *hint_shown = nullptr;   /* (none: the screen was cleared) */
#if !defined(PICO_TINY_SCREEN)
/* The main list's hint (its games, the gear tab's Settings rows): t, and
 * MENU: exit at the right - leaving Atari 8 for the adapter, only MENU, a
 * pad's HOME or START + SELECT. "Exit", not "back": a pad's Red was back
 * there, and left Atari 8 (2026-12-19); the pages under it keep "MENU:
 * back". Standalone (no adapter to go back to) or exit false: t alone. */
static void hint_exit_print(const char *t, bool exit) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, HINT_Y - 1, PANEL_W, 18, COL_BG);
#ifdef A8_UI_FONTS
    {   /* (Inter: room for both) */
        const int y = HINT_Y + 11;
        const bool ex = exit && !menu_standalone;
        const int ew = ex ? a8_uf_width(A8_UF_SMALL, "MENU: exit") : 0;
        a8_uf_print_fit(A8_UF_SMALL, 8, y, PANEL_W - 16 - (ex ? ew + 12 : 0), t, COL_DETAIL, COL_BG);
        if (ex) a8_uf_print_right(A8_UF_SMALL, PANEL_W - 8, y, "MENU: exit", COL_DETAIL, COL_BG);
        UF_END();
        return;
    }
#endif
    tft.setTextFont(2);
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(8, HINT_Y);
    if (!exit || menu_standalone) { tft.print(t); return; }
    static const char *const EXIT = "MENU: exit";
    const int ew = tft.textWidth(EXIT);
    char shortt[64];
    const char *pt = t;
    if (tft.textWidth(t) + 12 + ew > PANEL_W - 16) {     /* (too long: two spaces between, not three or four) */
        int k = 0;
        for (const char *c = t; *c && k < (int)sizeof(shortt) - 1; c++)
            if (!(c[0] == ' ' && c[1] == ' ' && c[2] == ' ')) shortt[k++] = *c;
        shortt[k] = 0;
        pt = shortt;
    }
    tft.print(pt);
    if (tft.textWidth(pt) + 12 + ew <= PANEL_W - 16) {
        tft.setCursor(PANEL_W - 8 - ew, HINT_Y);
        tft.print(EXIT);
    }
}
#endif

static void draw_hint(int pos) {
    const int idx = view_at(pos);
    const bool game = idx < found, eight = game && tab_of(idx) == TAB_800;
    const char *&shown = hint_shown;
    if (tab == TAB_SYS && idx >= SET_BASE()) {     /* a Settings row: its own */
        const char *t = a8_settings_tab_hint(idx - SET_BASE(), set_edit);
        if (t == shown) return;
        shown = t;
        TFT_eSPI &tft = a8_tft();
#ifdef PICO_TINY_SCREEN
        tft.fillRect(0, 72, PANEL_W, 8, COL_BG);
        tft.setTextFont(FONT);
        tft.setTextColor(COL_HINT, COL_BG);
        tft.setCursor(TEXT_X, 72);
        tft.print(t);
#else
        (void)tft;
        hint_exit_print(t, !set_edit);           /* (editing a value: MENU ends that) */
#endif
        return;
    }
#ifdef PICO_TINY_SCREEN
    const char *t = eight ? (a8_settings.machine_800 ? "Red:play White:800XL" : "Red:play White:400/800")
                          : game ? "Red:play" : "Red:open";
    if (t == shown) return;
    shown = t;
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, 72, PANEL_W, 8, COL_BG);
    tft.setTextFont(FONT);
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(TEXT_X, 72);
    tft.print(t);
#elif defined(A8_GREEN_FIRE)
    /* (the Duo XL: Game Settings on its Red - the second slot, a8_input.h) */
    const char *t = eight ? (a8_settings.machine_800 ? "FIRE: play   SELECT: 800XL   RED: settings"
                                                     : "FIRE: play   SELECT: 400/800   RED: settings")
                  : game ? "FIRE: play   RED: settings   < >: tab"
                  : (found ? "FIRE: open   < >: tab" : "FIRE: open");
    /* (and MENU: exit at the right - leaving Atari 8 for the adapter, only
     * MENU, a pad's HOME or START + SELECT; "exit", not "back": a pad's Red
     * was back, and left it - 2026-12-19. Standalone: nothing to exit to) */
    if (t == shown) return;
    shown = t;
    hint_exit_print(t, true);
    return;
#else
    const char *t = eight ? (a8_settings.machine_800 ? "FIRE: play   SELECT: 800XL   GREEN: settings"
                                                     : "FIRE: play   SELECT: 400/800   GREEN: settings")
                  : game ? "FIRE: play   GREEN: settings   < >: tab"
                  : (found ? "FIRE: open   < >: tab" : "FIRE: open");
    if (t == shown) return;
    shown = t;
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, HINT_Y - 1, PANEL_W, 18, COL_BG);
    tft.setTextFont(2);
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(8, HINT_Y);
    tft.print(t);
#endif
}

/* The status bar (2026-12-19), under the hint: the pads connected - USB 1,
 * USB 2, BT 1, BT 2 (A8_BLE) lit green - and the unit's battery (A8_BLE:
 * the bridge's), its level, a bolt charging. Redrawn on a change only
 * (force: the screen was cleared); polled twice a second. */
#if !defined(PICO_TINY_SCREEN) && defined(A8_USB_HOST)
#define A8_STATUS_BAR 1
static void draw_status(bool force) {
    static uint8_t pads_was = 0xFF;
    static int pct_was = -2;
    static uint8_t chg_was = 0xFF;
    static int bt_was[2] = { -2, -2 };
    static uint32_t polled = 0;
    if (!force && millis() - polled < 500) return;
    polled = millis();
    const uint8_t pads = a8_input_pads_connected();
    int pct = -1;
    bool charging = false, full = false;
    if (!a8_input_battery(&pct, &charging, &full)) pct = -1;
    const uint8_t chg = (charging ? 1 : 0) | (full ? 2 : 0);
    const int bt[2] = { a8_input_pad_battery(0), a8_input_pad_battery(1) };   /* (bridge 1.37) */
    if (!force && pads == pads_was && pct == pct_was && chg == chg_was && bt[0] == bt_was[0] && bt[1] == bt_was[1]) return;
    pads_was = pads; pct_was = pct; chg_was = chg; bt_was[0] = bt[0]; bt_was[1] = bt[1];
    TFT_eSPI &tft = a8_tft();
    const int y = STATUS_Y;
    tft.fillRect(0, y - 1, PANEL_W, 240 - (y - 1), COL_BG);
    tft.drawFastHLine(0, y - 1, PANEL_W, 0x2104);
    tft.setTextFont(1);
#ifdef A8_BLE
    static const char *const NM[4] = { "USB 1", "USB 2", "BT 1", "BT 2" };
    const int chips = 4;
#else
    static const char *const NM[2] = { "USB 1", "USB 2" };
    const int chips = 2;
#endif
    int x = 6;
    for (int i = 0; i < chips; i++) {
        const bool on = pads & (1u << i);
        /* (a BT pad's own battery, where it reports one: after its name,
         * yellow at 35 % or less, red at 15 %) */
        char lv[6] = "";
        const int b = i >= 2 && on ? bt[i - 2] : -1;
        if (b >= 0) snprintf(lv, sizeof lv, " %d%%", b);
#ifdef A8_UI_FONTS
        {   /* (Inter: the chip 11 px high) */
            const int nw = a8_uf_width(A8_UF_LABEL, NM[i]), w = nw + (lv[0] ? a8_uf_width(A8_UF_LABEL, lv) : 0) + 9;
            const uint16_t cb = on ? 0x03E0 : COL_BG;
            if (on) tft.fillRoundRect(x, y - 1, w, 11, 3, cb);
            else tft.drawRoundRect(x, y - 1, w, 11, 3, 0x4208);
            const int e = a8_uf_print(A8_UF_LABEL, x + 4, y + 8, NM[i], on ? TFT_WHITE : 0x6B4D, cb);
            if (lv[0]) a8_uf_print(A8_UF_LABEL, e, y + 8, lv, b <= 15 ? TFT_RED : b <= 35 ? TFT_YELLOW : TFT_WHITE, cb);
            x += w + 5;
            continue;
        }
#endif
        const int w = tft.textWidth(NM[i]) + tft.textWidth(lv) + 8;
        if (on) tft.fillRoundRect(x, y, w, 10, 3, 0x03E0);           /* (dark green) */
        else tft.drawRoundRect(x, y, w, 10, 3, 0x4208);
        tft.setTextColor(on ? TFT_WHITE : 0x6B4D);
        tft.setCursor(x + 4, y + 1);
        tft.print(NM[i]);
        if (lv[0]) {
            tft.setTextColor(b <= 15 ? TFT_RED : b <= 35 ? TFT_YELLOW : TFT_WHITE);
            tft.print(lv);
        }
        x += w + 5;
    }
    if (pct >= 0) {                                /* the battery: the body, its tip, the level */
        char t[8];
        snprintf(t, sizeof t, "%d%%", pct);
        const int bw = 20, bx = PANEL_W - 6 - bw - 2;
        const uint16_t c = full ? TFT_GREEN : pct <= 15 ? TFT_RED : pct <= 35 ? TFT_YELLOW : TFT_GREEN;
        tft.drawRect(bx, y, bw, 10, COL_TEXT);
        tft.fillRect(bx + bw, y + 3, 2, 4, COL_TEXT);
        const int fw = (bw - 4) * pct / 100;
        if (fw > 0) tft.fillRect(bx + 2, y + 2, fw, 6, c);
        if (charging && !full) {                   /* a bolt over it */
            const int cx = bx + bw / 2;
            tft.fillTriangle(cx + 1, y + 1, cx - 3, y + 5, cx, y + 5, TFT_WHITE);
            tft.fillTriangle(cx - 1, y + 9, cx + 3, y + 4, cx, y + 4, TFT_WHITE);
        }
        const char *s = full ? "Full" : t;
#ifdef A8_UI_FONTS
        a8_uf_print_right(A8_UF_LABEL, bx - 4, y + 8, s, full ? TFT_GREEN : COL_TEXT, COL_BG);
#else
        tft.setTextColor(full ? TFT_GREEN : COL_TEXT);
        tft.setCursor(bx - 4 - tft.textWidth(s), y + 1);
        tft.print(s);
#endif
    }
    UF_END();
}
#else
static void draw_status(bool) {}
#endif
static void draw_frame(void) {
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(COL_BG);
    tft.setTextWrap(false);
#ifdef PICO_TINY_SCREEN
    tft.drawFastHLine(0, 9, PANEL_W, COL_HINT);
#else
    tft.drawFastHLine(0, 25, 320, COL_HINT);
#endif
    draw_tabs();
    hint_shown = nullptr;                          /* (drawn with the list: draw_counter) */
    draw_status(true);
}

/* (pos: the tab's row) */
#if !defined(PICO_TINY_SCREEN)
/* A game row's icons (2026-12-19), left of its kind: the controller it
 * plays with - joystick (grey), paddle (orange), driving controller (cyan),
 * trak-ball (magenta): its Thumbstick as set, else a 2600 game's database
 * (looked up the first time its row is drawn), else a joystick - and a gear
 * (green) when it has Game Settings of its own. */
static const uint16_t ICON_STICK = 0x9CF3, ICON_PADDLE = 0xFD20, ICON_DRIVING = 0x07FF,
                      ICON_TRAK = 0xF81F, ICON_GEAR = 0x07E0;
/* (k: its scale - 1 on a row, larger on the list style's card, 2026-12-19) */
static void icon_type(int cx, int cy, int type, uint16_t bg, int k = 1) {
    TFT_eSPI &tft = a8_tft();
    switch (type) {
    case A8_GI_NONE: break;                          /* (not known: none) */
    case A8_GI_PADDLE:                               /* a knob, its mark */
        tft.fillCircle(cx, cy, 5 * k, ICON_PADDLE);
        for (int i = 0; i < k; i++) tft.drawLine(cx + i - k / 2, cy, cx + i - k / 2, cy - 4 * k, bg);
        break;
    case A8_GI_DRIVING:                              /* a wheel: rim, hub, three spokes */
        for (int i = 0; i < 2 * k; i++) tft.drawCircle(cx, cy, 5 * k - i, ICON_DRIVING);
        for (int i = 0; i < k; i++) {
            tft.drawLine(cx - 4 * k, cy + i - k / 2, cx + 4 * k, cy + i - k / 2, ICON_DRIVING);
            tft.drawLine(cx + i - k / 2, cy, cx + i - k / 2, cy + 4 * k, ICON_DRIVING);
        }
        tft.fillCircle(cx, cy, k, ICON_DRIVING);
        break;
    case A8_GI_TRAK:                                 /* a ball in its housing */
        tft.fillRect(cx - 6 * k, cy + 2 * k, 13 * k, 4 * k, ICON_TRAK);
        tft.fillCircle(cx, cy, 4 * k, ICON_TRAK);
        tft.fillRect(cx - 2 * k, cy - 2 * k, k, k, bg);
        break;
    default:                                         /* a joystick: base, shaft, ball */
        tft.fillRect(cx - 5 * k, cy + 3 * k, 11 * k, 3 * k, ICON_STICK);
        tft.fillRect(cx - k, cy - 2 * k, 2 * k, 5 * k, ICON_STICK);
        tft.fillCircle(cx, cy - 3 * k, 2 * k, ICON_STICK);
        break;
    }
}
static void icon_gear(int cx, int cy, uint16_t bg) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(cx - 1, cy - 6, 3, 13, ICON_GEAR);    /* the teeth */
    tft.fillRect(cx - 6, cy - 1, 13, 3, ICON_GEAR);
    tft.fillRect(cx - 5, cy - 5, 3, 3, ICON_GEAR);
    tft.fillRect(cx + 3, cy - 5, 3, 3, ICON_GEAR);
    tft.fillRect(cx - 5, cy + 3, 3, 3, ICON_GEAR);
    tft.fillRect(cx + 3, cy + 3, 3, 3, ICON_GEAR);
    tft.fillCircle(cx, cy, 4, ICON_GEAR);
    tft.fillCircle(cx, cy, 1, bg);
}
/* (a 2600 game's database entry is looked up in the background now -
 * db_lookup_next, between key presses: reading its ROM for its MD5 stalled
 * the list as rows came into view, 2026-12-19; until then "Atari 2600" and
 * no controller) */
static bool db_pending(int idx) { return games[idx].db == 0xFF && !strcmp(games[idx].kind, "2600"); }
static int game_type(int idx) {
    Game &g = games[idx];
    const int t = g.info & A8_GI_TYPE;
    if (t != A8_GI_NONE) return t;
    if (!strcmp(g.kind, "2600")) {
        if (g.db == 0xFF) return A8_GI_NONE;                     /* (not looked up yet) */
        if (g.db == 1) return A8_GI_PADDLE;
        if (g.db == 2) return A8_GI_DRIVING;
        return A8_GI_STICK;
    }
    /* (an 800 / 5200 game's file doesn't say which controller it wants:
     * none shown until its Game Settings set one - 2026-12-19, a joystick
     * for every one was a guess) */
    return A8_GI_NONE;
}
#endif

#ifdef A8_UI_FONTS
/* ---- the game tabs' list styles (2026-12-19; Settings > List style) ----
 * In Inter (a8_ui_font.h); the gear tab keeps its one-line rows.
 *   5 rows  (the default): two lines a game - its name, and its controller
 *           (lit: what the thumbstick does) - a tile with its letter (a
 *           cover later), its icons at the right;
 *   3 cards: the game before, the one picked - large: its tile (the
 *           controller, a cover later), its machine, its controller and
 *           what the thumbstick does, its own settings - and the one after. */
// TODO: covers - a 90 x 120 RGB565 file by the ROM's MD5 (PicoCartReader's
// /covers/<md5 0..1>/<md5>.raw), streamed from the SD card into the tile.
static const int BIG_ROW_H = 36, BIG_ROWS = 5, BIG_LIST_Y = 28, LIST_END = HINT_Y - 1;
static bool big_list(void) { return tab != TAB_SYS; }
static bool cards(void) { return big_list() && a8_settings_list_style() == A8_LIST_CARDS; }
static int rows_shown(void) { return !big_list() ? ROWS : cards() ? 3 : BIG_ROWS; }

static const char *type_name(int t) {
    return t == A8_GI_PADDLE ? "Paddle" : t == A8_GI_DRIVING ? "Driving" : t == A8_GI_TRAK ? "Trak-ball" : "Joystick";
}
static uint16_t type_colour(int t) {
    return t == A8_GI_PADDLE ? ICON_PADDLE : t == A8_GI_DRIVING ? ICON_DRIVING : t == A8_GI_TRAK ? ICON_TRAK : COL_HELP;
}
/* what the thumbstick does: one line (a row), two (the card) */
static const char *type_help(int t) {
    return t == A8_GI_PADDLE ? "thumbstick left / right turns the knob"
         : t == A8_GI_DRIVING ? "thumbstick left / right, or a wheel"
         : t == A8_GI_TRAK ? "the thumbstick rolls the ball"
         : "thumbstick or D-pad";
}
static void type_help2(int t, const char **a, const char **b) {
    switch (t) {
    case A8_GI_PADDLE:  *a = "Thumbstick left / right"; *b = "turns the paddle's knob"; break;
    case A8_GI_DRIVING: *a = "Thumbstick left / right turns,"; *b = "or a driving wheel on its port"; break;
    case A8_GI_TRAK:    *a = "The thumbstick rolls the ball"; *b = "FIRE: its button"; break;
    default:            *a = "Thumbstick or D-pad: the stick"; *b = "FIRE: its button"; break;
    }
}
static const char *machine_name(int idx) {
    const int t = tab_of(idx);
    return t == TAB_2600 ? "Atari 2600" : t == TAB_5200 ? "Atari 5200" : "Atari 8-bit";
}
static void icon_star(int cx, int cy, uint16_t c) {
    /* 5 points, its tips 5 px out (the one-line row's star) */
    static const int8_t TIP[5][2] = { {0,-5}, {5,-2}, {3,4}, {-3,4}, {-5,-2} };
    static const int8_t DIP[5][2] = { {1,-2}, {2,1}, {0,2}, {-2,1}, {-1,-2} };
    TFT_eSPI &tft = a8_tft();
    for (int k = 0; k < 5; k++) {
        const int j = (k + 4) % 5;
        tft.fillTriangle(cx, cy, cx + DIP[j][0], cy + DIP[j][1], cx + TIP[k][0], cy + TIP[k][1], c);
        tft.fillTriangle(cx, cy, cx + TIP[k][0], cy + TIP[k][1], cx + DIP[k][0], cy + DIP[k][1], c);
    }
}
/* the tile: the name's first letter or digit (a cover later) */
#ifdef A8_COVERS
/* Covers to draw once nothing is pressed (read from the card: a8_covers.h),
 * by where they go - a tile drawn again replaces its own. */
static struct { int16_t id, x, y; int8_t size; } cover_wants[8];
static int cover_n = 0;
static void cover_drop(int y0, int y1) {           /* (rows y0..y1 drawn again) */
    for (int i = 0; i < cover_n; )
        if (cover_wants[i].y >= y0 && cover_wants[i].y < y1) cover_wants[i] = cover_wants[--cover_n];
        else i++;
}
/* a game's cover at x, y: now from the cache, or later - its tile drawn
 * first then, w x h if w (true: it has one) */
static bool cover_tile(int idx, int size, int x, int y, int w = 0, int h = 0) {
    const int id = a8_cover_find(games[idx].path, games[idx].name);
    if (id < 0) return false;
    if (a8_cover_draw(id, size, x, y, false)) return true;
    if (w) {
        a8_tft().fillRoundRect(x, y, w, h, 3, COL_TILE);
        a8_tft().drawRoundRect(x, y, w, h, 3, COL_TILE_EDGE);
    }
    if (cover_n < 8) cover_wants[cover_n++] = { (int16_t)id, (int16_t)x, (int16_t)y, (int8_t)size };
    return true;
}
/* One cover read and drawn (the big card's first); false: none waits */
static bool cover_next(void) {
    if (!cover_n) return false;
    int k = 0;
    for (int i = 0; i < cover_n; i++) if (cover_wants[i].size == A8_COVER_CARD) k = i;
    const auto w = cover_wants[k];
    cover_wants[k] = cover_wants[--cover_n];
    const uint32_t t0 = micros();
    a8_cover_draw(w.id, w.size, w.x, w.y, true);
    xl_dbg("[covers] drawn %d (%d) in %lu us\r\n", w.id, w.size, (unsigned long)(micros() - t0));
    return true;
}
#endif
static void draw_tile(int x, int y, int w, int h, int idx) {
    TFT_eSPI &tft = a8_tft();
#ifdef A8_COVERS
    /* (its cover: the tile without its letter until it's read) */
    if (cover_tile(idx, w == A8_COVER_W[A8_COVER_ROW] ? A8_COVER_ROW : A8_COVER_SMALL, x, y, w, h)) return;
#endif
    tft.fillRoundRect(x, y, w, h, 3, COL_TILE);
    tft.drawRoundRect(x, y, w, h, 3, COL_TILE_EDGE);
    char l[2] = { '?', 0 };
    for (const char *c = games[idx].name; *c; c++)
        if (isalnum((unsigned char)*c)) { l[0] = (char)toupper((unsigned char)*c); break; }
    a8_uf_print_centre(A8_UF_BIG, x + w / 2, y + h / 2 + a8_uf_cap(A8_UF_BIG) / 2, l, TFT_YELLOW, COL_TILE);
}
/* its icons, right-aligned on xr: the controller, its own settings, a favourite */
static void draw_icons(int xr, int cy, int idx, uint16_t bg) {
    int x = xr - 7;
    icon_type(x, cy, game_type(idx), bg);
    if (games[idx].info & A8_GI_CUSTOM) { x -= 17; icon_gear(x, cy, bg); }
    if (games[idx].fav) { x -= 15; icon_star(x, cy, TFT_YELLOW); }
}

/* 5 rows: a game's two lines */
static void draw_big_row(int pos, int top, bool sel) {
    TFT_eSPI &tft = a8_tft();
    const int y = BIG_LIST_Y + (pos - top) * BIG_ROW_H;
    const uint16_t bg = sel ? COL_CARD : COL_BG;
#ifdef A8_COVERS
    cover_drop(y, y + BIG_ROW_H);
#endif
    tft.fillRect(0, y, PANEL_W, BIG_ROW_H, bg);
    if (sel) {
        tft.drawFastHLine(0, y, PANEL_W, COL_CARD_EDGE);
        tft.drawFastHLine(0, y + BIG_ROW_H - 1, PANEL_W, COL_CARD_EDGE);
    }
    if (pos >= view_n()) return;
    const int idx = view_at(pos);
    if (idx >= found) {                            /* (not in a game tab: by its name) */
        a8_uf_print(A8_UF_BODY, 42, y + 22, idx == found + SYS_ROWS ? UPDATE_NAME : games[idx].name, 0x07FF, bg);
        return;
    }
    draw_tile(8, y + 3, 27, BIG_ROW_H - 6, idx);
    const int t = game_type(idx);
    /* line 1: its name, its kind at the right */
    const int kw = a8_uf_width(A8_UF_LABEL, games[idx].kind);
    a8_uf_print_right(A8_UF_LABEL, PANEL_W - 8, y + 15, games[idx].kind, sel ? COL_HELP : COL_HINT, bg);
    a8_uf_print_fit(sel ? A8_UF_TITLE : A8_UF_BODY, 43, y + 15, PANEL_W - 8 - kw - 10 - 43, games[idx].name,
                    COL_TEXT, bg);
    /* line 2: its controller (lit: what the thumbstick does), its icons */
    /* (ASCII only: a broken middle dot drew as a stray mark, 2026-12-19;
     * no controller known - an 800 / 5200 game with nothing set - its
     * machine instead) */
    char d[64];
    if (t == A8_GI_NONE) snprintf(d, sizeof d, "%s", machine_name(idx));
    else if (sel) snprintf(d, sizeof d, "%s: %s", type_name(t), type_help(t));
    else snprintf(d, sizeof d, "%s", type_name(t));
    a8_uf_print_fit(A8_UF_SMALL, 43, y + 30, PANEL_W - 8 - 52 - 43, d,
                    sel && t != A8_GI_NONE ? type_colour(t) : sel ? COL_HELP : COL_DETAIL, bg);
    draw_icons(PANEL_W - 8, y + 25, idx, bg);
}

/* 3 cards: the one before (dimmed, small), the one picked, the one after */
static void draw_small_card(int y, int pos) {
    TFT_eSPI &tft = a8_tft();
#ifdef A8_COVERS
    cover_drop(y, y + 36);
#endif
    tft.fillRect(0, y, PANEL_W, 36, COL_BG);
    if (pos < 0 || pos >= view_n()) return;
    const int idx = view_at(pos);
    if (idx >= found) return;
    tft.drawRoundRect(6, y + 1, PANEL_W - 12, 34, 4, COL_DIM_EDGE);
    draw_tile(11, y + 4, 23, 28, idx);
    a8_uf_print_fit(A8_UF_BODY, 41, y + 16, PANEL_W - 12 - 41 - 52, games[idx].name, 0xBDF7, COL_BG);
    char d[40];
    const int t = game_type(idx);
    if (t == A8_GI_NONE) snprintf(d, sizeof d, "%s", machine_name(idx));
    else snprintf(d, sizeof d, "%s - %s", games[idx].kind, type_name(t));
    a8_uf_print_fit(A8_UF_SMALL, 41, y + 30, PANEL_W - 12 - 41 - 52, d, COL_HINT, COL_BG);
    draw_icons(PANEL_W - 13, y + 18, idx, COL_BG);
}
static void draw_cards(int sel) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, 26, PANEL_W, BIG_LIST_Y - 26, COL_BG);
    draw_small_card(BIG_LIST_Y, sel - 1);
    /* the one picked */
    const int y = BIG_LIST_Y + 38, h = 104;
#ifdef A8_COVERS
    cover_drop(y - 2, y + h + 2);
#endif
    tft.fillRect(0, y - 2, PANEL_W, h + 4, COL_BG);
    if (sel < view_n() && view_at(sel) < found) {
        const int idx = view_at(sel), t = game_type(idx);
        tft.fillRoundRect(6, y, PANEL_W - 12, h, 5, COL_CARD);
        tft.drawRoundRect(6, y, PANEL_W - 12, h, 5, COL_CARD_EDGE);
        /* the tile: its controller, large (a cover later) */
        tft.fillRoundRect(12, y + 7, 68, h - 14, 4, COL_TILE);
        tft.drawRoundRect(12, y + 7, 68, h - 14, 4, COL_TILE_EDGE);
#ifdef A8_COVERS
        if (!cover_tile(idx, A8_COVER_CARD, 12, y + 7))   /* (its cover, 68 x 90, over the tile) */
#endif
        icon_type(46, y + h / 2, t, COL_TILE, 3);
        const int x = 90, w = PANEL_W - 12 - 8 - x;
        a8_uf_print_fit(A8_UF_TITLE, x, y + 20, w, games[idx].name, COL_TEXT, COL_CARD);
        char m[40];
        if (!strcmp(games[idx].kind, "2600") || !strcmp(games[idx].kind, "5200")) snprintf(m, sizeof m, "%s", machine_name(idx));
        else snprintf(m, sizeof m, "%s - %s", machine_name(idx), games[idx].kind);
        a8_uf_print_fit(A8_UF_SMALL, x, y + 36, w, m, COL_DETAIL, COL_CARD);
        if (t != A8_GI_NONE) {                     /* (an 800 / 5200 game with nothing set: not known) */
            icon_type(x + 7, y + 49, t, COL_CARD);
            a8_uf_print(A8_UF_LABEL, x + 18, y + 53, type_name(t), type_colour(t), COL_CARD);
            const char *h1, *h2;
            type_help2(t, &h1, &h2);
            a8_uf_print_fit(A8_UF_SMALL, x, y + 69, w, h1, COL_HELP, COL_CARD);
            a8_uf_print_fit(A8_UF_SMALL, x, y + 82, w, h2, COL_HELP, COL_CARD);
        }
        int fx = x;
        if (games[idx].info & A8_GI_CUSTOM) {
            icon_gear(fx + 6, y + 94, COL_CARD);
            fx = a8_uf_print(A8_UF_SMALL, fx + 16, y + 98, "Own Game Settings", ICON_GEAR, COL_CARD) + 10;
        }
        if (games[idx].fav) {
            icon_star(fx + 5, y + 94, TFT_YELLOW);
            a8_uf_print(A8_UF_SMALL, fx + 14, y + 98, "Favourite", TFT_YELLOW, COL_CARD);
        }
    }
    draw_small_card(y + h + 4, sel + 1);
    const int end = y + h + 4 + 36;
    if (end < LIST_END) tft.fillRect(0, end, PANEL_W, LIST_END - end, COL_BG);
}
#else
static int rows_shown(void) { return ROWS; }
#endif

static void draw_row(int pos, int top, bool sel) {
    TFT_eSPI &tft = a8_tft();
#ifdef A8_UI_FONTS
    if (big_list()) {                              /* a game tab: its list style */
        if (!cards()) draw_big_row(pos, top, sel);
        else if (sel) draw_cards(pos);             /* (the cards are round the one picked) */
        return;
    }
    UF_END();                                      /* (the built-in fonts) */
#endif
    int y = LIST_Y + (pos - top) * ROW_H;
    uint16_t bg = sel ? COL_SEL_BG : COL_BG;
    tft.fillRect(0, y, PANEL_W, ROW_H, bg);
    if (pos >= view_n()) return;
    const int idx = view_at(pos);
    if (idx >= SET_BASE()) {                       /* a Settings row */
        a8_settings_tab_draw_row(idx - SET_BASE(), TEXT_X, y, PANEL_W, ROW_H, FONT, sel, sel && set_edit);
        return;
    }
    tft.setTextFont(FONT);
    tft.setTextColor(COL_TEXT, bg);
    tft.setCursor(TEXT_X, y + 1);
    if (idx >= found) tft.setTextColor(sel ? COL_TEXT : 0x07FF, bg);   /* Settings, drive */
    if (idx < found && games[idx].fav) {           /* a favourite: a mark (the small panel: its name) */
#ifdef PICO_TINY_SCREEN
        tft.setTextColor(sel ? COL_TEXT : TFT_YELLOW, bg);
#else
        /* a star (a dot until 2026-12-17): 5 points, its tips 5 px out */
        static const int8_t TIP[5][2] = { {0,-5}, {5,-2}, {3,4}, {-3,4}, {-5,-2} };
        static const int8_t DIP[5][2] = { {1,-2}, {2,1}, {0,2}, {-2,1}, {-1,-2} };
        const int cx = TEXT_X / 2, cy = y + ROW_H / 2;
        for (int k = 0; k < 5; k++) {
            const int j = (k + 4) % 5;               /* the dip before this tip */
            tft.fillTriangle(cx, cy, cx + DIP[j][0], cy + DIP[j][1], cx + TIP[k][0], cy + TIP[k][1], TFT_YELLOW);
            tft.fillTriangle(cx, cy, cx + TIP[k][0], cy + TIP[k][1], cx + DIP[k][0], cy + DIP[k][1], TFT_YELLOW);
        }
#endif
    }
#ifdef PICO_TINY_SCREEN
    /* as much of the name as fits beside the kind (6 px a character) */
    char name[32];
    const char *row_nm = idx == found + SYS_ROWS ? UPDATE_NAME : games[idx].name;
    int fit = (PANEL_W - TEXT_X - (idx < found && games[idx].kind[0] ? 6 * 4 + 4 : 0)) / 6;
    snprintf(name, sizeof(name), "%.*s", fit < 31 ? fit : 31, row_nm);
    tft.print(name);
#else
    tft.print(idx == found + SYS_ROWS ? UPDATE_NAME : games[idx].name);
#endif
    if (idx < found && games[idx].kind[0]) {
        tft.setTextColor(sel ? COL_TEXT : COL_HINT, bg);
        const int kx = PANEL_W - (FONT == 1 ? 2 : 8) - tft.textWidth(games[idx].kind);
#if !defined(PICO_TINY_SCREEN)
        {   /* its icons, left of the kind (over a long name's end) */
            const int ix = PANEL_W - 8 - 34 - 34, cy = y + ROW_H / 2;   /* (room for the widest kind) */
            tft.fillRect(ix - 8, y, kx - (ix - 8), ROW_H, bg);
            icon_type(ix + 20, cy, game_type(idx), bg);
            if (games[idx].info & A8_GI_CUSTOM) icon_gear(ix + 4, cy, bg);
        }
#endif
        tft.setCursor(kx, y + 1);
        tft.print(games[idx].kind);
    }
}

/* "3 / 37" (the tab's games), and the footer for the row */
static void draw_counter(int sel) {
    TFT_eSPI &tft = a8_tft();
    tft.setTextFont(FONT);
    tft.setTextColor(TFT_YELLOW, COL_BG);          /* (yellow, 2026-12-17: easier to see than the hint grey) */
    const int n = tab_count[tab];
#ifdef PICO_TINY_SCREEN
    tft.fillRect(100, 0, 60, 9, COL_BG);
    if (tab != TAB_SYS && sel < n) {
        char c[12];
        snprintf(c, sizeof(c), "%d/%d", sel + 1, n);
        tft.setCursor(PANEL_W - 2 - tft.textWidth(c), 1);
        tft.print(c);
    }
#else
    tft.fillRect(tabs_end, 6, PANEL_W - tabs_end, 16, COL_BG);
    if (tab != TAB_SYS && sel < n) {               /* (right-aligned: the gear's chip before it) */
        char c[16];
        snprintf(c, sizeof(c), "%d/%d", sel + 1, n);   /* (no spaces: 2026-12-17, past 99 it reached the gear) */
#ifdef A8_UI_FONTS
        a8_uf_print_right(A8_UF_LABEL, PANEL_W - 6, 13 + a8_uf_cap(A8_UF_LABEL) / 2, c, TFT_YELLOW, COL_BG);
#else
        tft.setCursor(PANEL_W - 6 - tft.textWidth(c), 6);
        tft.print(c);
#endif
    }
#endif
    draw_hint(sel);
    UF_END();
}

static void draw_empty(void);
static void draw_list(int top, int sel) {
#ifdef A8_COVERS
    cover_n = 0;                                   /* (all drawn again: they ask again) */
#endif
#ifdef A8_UI_FONTS
    if (cards()) draw_cards(sel);
    else {
        /* (the gaps the two row heights leave: 5 x 36 from 28, 10 x 18 from 30) */
        TFT_eSPI &tft = a8_tft();
        const int y0 = big_list() ? BIG_LIST_Y : LIST_Y, y1 = y0 + rows_shown() * (big_list() ? BIG_ROW_H : ROW_H);
        tft.fillRect(0, 26, PANEL_W, y0 - 26, COL_BG);
        if (y1 < LIST_END) tft.fillRect(0, y1, PANEL_W, LIST_END - y1, COL_BG);
        for (int i = 0; i < rows_shown(); i++) draw_row(top + i, top, top + i == sel);
    }
    UF_END();
#else
    for (int i = 0; i < ROWS; i++) draw_row(top + i, top, top + i == sel);
#endif
    draw_counter(sel);
    if (found == 0 && tab != TAB_SYS) draw_empty();   /* (the gear's rows fill the list since 2026-12-19) */
}

#if !defined(PICO_TINY_SCREEN)
/* One 2600 game's database entry looked up (its controller), when nothing
 * is pressed: the rows on screen first, then the next 30 - and its row
 * drawn again if it's on screen. false: none left to look up there. */
static bool db_lookup_next(int top, int sel) {
#ifdef A8_UI_FONTS
    const int first = cards() ? sel - 1 : top;
#else
    const int first = top;
#endif
    const int shown = rows_shown(), n = view_n();
    for (int pos = first < 0 ? 0 : first; pos < first + shown + 30 && pos < n; pos++) {
        const int idx = view_at(pos);
        if (idx >= found || !db_pending(idx)) continue;
        games[idx].db = (uint8_t)vcs_db_stick(games[idx].path);   /* 0 none, 1 paddle, 2 driving */
        if (pos < first + shown) {
#ifdef A8_UI_FONTS
            if (cards()) draw_cards(sel);
            else
#endif
            draw_row(pos, top, pos == sel);
            UF_END();
        }
        return true;
    }
    return false;
}
#endif

static void draw_empty(void) {
    TFT_eSPI &tft = a8_tft();
#ifdef PICO_TINY_SCREEN
    tft.setTextFont(FONT);
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(TEXT_X, LIST_Y + 2 * ROW_H); tft.print("No Atari games found.");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(TEXT_X, LIST_Y + 3 * ROW_H); tft.print("Pick ROM Drive (USB)");
    tft.setCursor(TEXT_X, LIST_Y + 4 * ROW_H); tft.print("and copy games over.");
    return;
#endif
    tft.setTextFont(2);
    tft.setTextColor(COL_TEXT, COL_BG);
    int y = LIST_Y + 2 * ROW_H + 24;
    tft.setCursor(12, y);       tft.print("No Atari games found.");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(12, y += 24); tft.print("Pick ROM Drive (USB) and copy");
    tft.setCursor(12, y += 18); tft.print(".xex .car .rom or .atr files onto the");
    tft.setCursor(12, y += 18); tft.print("drive from your computer (root or");
    tft.setCursor(12, y += 18); tft.print("an ATARI folder).");
}

/* ROM Drive (USB): asked first - it restarts the board. FIRE: yes; MENU,
 * the stick's left: no. */
/* Update firmware: asked first too. FIRE: the BOOTSEL drive. */
static bool ask_update(void) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, LIST_Y, PANEL_W, ROWS * ROW_H, COL_BG);
    tft.setTextFont(FONT);
#ifdef PICO_TINY_SCREEN
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(TEXT_X, LIST_Y + 1 * ROW_H); tft.print("Restart to update");
    tft.setCursor(TEXT_X, LIST_Y + 2 * ROW_H); tft.print("the firmware?");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(TEXT_X, LIST_Y + 4 * ROW_H); tft.print("Red:yes  Menu:no");
#else
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(12, LIST_Y + 2 * ROW_H); tft.print("Restart to update the firmware?");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(12, LIST_Y + 3 * ROW_H + 6); tft.print("A drive shows up on your computer: copy");
    tft.setCursor(12, LIST_Y + 4 * ROW_H + 6); tft.print("the new .uf2 file onto it.");
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(12, LIST_Y + 6 * ROW_H); tft.print("FIRE: restart      MENU / <: back");
#endif
    for (uint32_t t0 = millis(); a8_input_menu() && millis() - t0 < 1000; ) delay(10);
    for (;;) {
        const uint8_t b = a8_input_menu();
        if (b & A8M_OK) return true;
        if (b & (A8M_BACK | A8M_LEFT)) {
            while (a8_input_menu()) delay(10);
            return false;
        }
        delay(10);
    }
}

static bool ask_drive(void) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, LIST_Y, PANEL_W, ROWS * ROW_H, COL_BG);
    tft.setTextFont(FONT);
#ifdef PICO_TINY_SCREEN
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(TEXT_X, LIST_Y + 1 * ROW_H); tft.print("Restart as a USB");
    tft.setCursor(TEXT_X, LIST_Y + 2 * ROW_H); tft.print("drive for games?");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(TEXT_X, LIST_Y + 4 * ROW_H); tft.print("Red:yes  Menu:no");
#else
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(12, LIST_Y + 2 * ROW_H); tft.print("Restart in USB drive mode?");
    tft.setTextColor(COL_HINT, COL_BG);
    tft.setCursor(12, LIST_Y + 3 * ROW_H + 6); tft.print("The board shows up on your computer as a");
    tft.setCursor(12, LIST_Y + 4 * ROW_H + 6); tft.print("drive to copy games onto.");
    tft.setTextColor(COL_TEXT, COL_BG);
    tft.setCursor(12, LIST_Y + 6 * ROW_H); tft.print("FIRE: restart      MENU / <: back");
#endif
    for (uint32_t t0 = millis(); a8_input_menu() && millis() - t0 < 1000; ) delay(10);
    for (;;) {
        const uint8_t b = a8_input_menu();
        if (b & A8M_OK) return true;
        if (b & (A8M_BACK | A8M_LEFT)) {
            while (a8_input_menu()) delay(10);
            return false;
        }
        delay(10);
    }
}

/* ---- the list -------------------------------------------------------- */

#ifdef A8_HEADLESS
const char *a8_menu_auto(const char *want, int *index) {
    game_count = 0;
    romfs_list(add_game, nullptr);
    qsort(games, game_count, sizeof(Game), by_name);
    found = game_count;
    Serial.printf("[menu] %d games\n", found);
    picked_alt = false;
    picked_osb = false;
    int sel = -1;
    if (want && *want) {
        for (int i = 0; i < found && sel < 0; i++)
            if (!strcasecmp(games[i].path, want)) sel = i;
        if (sel < 0 && romfs_exists(want)) {       /* not listed (e.g. its kind), but there */
            Serial.printf("[menu] auto-start %s (not in the list)\n", want);
            *index = -1;
            return want;
        }
        if (sel < 0) Serial.printf("[menu] %s not on the drive\n", want);
    }
    if (found == 0) return nullptr;
    if (sel < 0) sel = ((*index % found) + found) % found;
    *index = sel;
    picked_osb = games[sel].osb;
    Serial.printf("[menu] auto-start %d of %d: %s (%s)\n", sel + 1, found, games[sel].path, games[sel].name);
    return games[sel].path;
}
#endif

#ifdef A8_COVERS
/* The covers being converted (at start-up: a8_covers_prepare) */
/* Settings > Process covers: its progress - the cover made last, large,
 * kept on screen while the next one is made, and the next one's name
 * (2026-12-19: it was drawn once, then the empty tile again at the next one's
 * start); false: a button pressed, stop */
static bool covers_progress(int done, int total, const char *name, const uint8_t *pic) {
    TFT_eSPI &tft = a8_tft();
    static char last[64];
    if (!total) {                                  /* (the start: the screen anew) */
        tft.fillScreen(TFT_BLACK);                 /* (the canvas whole again: shown) */
        tft.fillRoundRect(91, 23, 138, 182, 4, COL_TILE);
        last[0] = 0;
    }
    char l1[48];
    tft.fillRect(0, 0, 320, 22, TFT_BLACK);
    if (total) snprintf(l1, sizeof l1, "Processing covers %d / %d", done < total ? done + 1 : total, total);
    else snprintf(l1, sizeof l1, "Finding the games...");
    a8_uf_print_centre(A8_UF_TITLE, 160, 16, l1, COL_TITLE_PROGRESS, TFT_BLACK);
    if (pic) {                                     /* (just made: shown until the next one is) */
        a8_cover_show(pic, 92, 24, 2);             /* (136 x 180) */
        snprintf(last, sizeof last, "%s", name);
        return !(a8_input_menu() & (A8M_OK | A8M_BACK | A8M_GREEN));
    }
    tft.fillRect(0, 206, 320, 34, TFT_BLACK);
    if (last[0]) a8_uf_print_fit(A8_UF_SMALL, 8, 219, 304, last, 0xBDF7, TFT_BLACK);   /* (the one shown) */
    if (name[0]) {
        char nm[80];
        snprintf(nm, sizeof nm, "Now: %s", name);
        a8_uf_print_fit(A8_UF_SMALL, 8, 234, 200, nm, COL_HINT, TFT_BLACK);
    }
    a8_uf_print_right(A8_UF_SMALL, 312, 234, "FIRE / Red: stop", COL_HINT, TFT_BLACK);
    a8_uf_end();
    return !(a8_input_menu() & (A8M_OK | A8M_BACK | A8M_GREEN));
}
#endif

#ifdef A8_COVERS
/* (Process covers: the list's games, by their paths) */
static const char *game_path(int i) { return games[i].path; }

/* Settings > Process covers, first: how many games have a cover, where
 * covers go, and Process / Back (2026-12-19) - true: Process */
static bool covers_landing(void) {
    /* (by console folder - the game path's first: games, covers, missing) */
    struct Row { char name[20]; int n, covers; bool folder; } rows[6];   /* (n: not "games" - the XL's list macro) */
    int nrows = 0, have = 0;
    for (int i = 0; i < found; i++) {
        const char *p = games[i].path[0] == '/' ? games[i].path + 1 : games[i].path, *sl = strchr(p, '/');
        char top[20];
        snprintf(top, sizeof top, "%.*s", sl ? (int)(sl - p) : 0, p);
        if (!top[0]) snprintf(top, sizeof top, "(root)");
        int r = 0;
        while (r < nrows && strcmp(rows[r].name, top)) r++;
        if (r == nrows) {
            if (nrows == 6) r = 5;                 /* (more: counted in the last) */
            else { snprintf(rows[nrows].name, sizeof rows[0].name, "%s", top); rows[nrows].n = rows[nrows].covers = 0; nrows++; }
        }
        const bool c = a8_cover_find(games[i].path, games[i].name) >= 0;
        rows[r].n++;
        rows[r].covers += c;
        have += c;
    }
    const int bad = a8_covers_unreadable();
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(TFT_BLACK);                     /* (the canvas whole again: shown) */
    a8_uf_print_centre(A8_UF_TITLE, 160, 22, "Covers", COL_TITLE_PROGRESS, TFT_BLACK);
    static const int CX[4] = { 40, 196, 240, 284 };  /* (the name; then right-aligned numbers) */
    auto line = [&](int y, const char *a, int g, int c, uint16_t fg, int f) {
        char n[12];
        a8_uf_print_fit(f, CX[0], y, CX[1] - 50 - CX[0], a, fg, TFT_BLACK);
        snprintf(n, sizeof n, "%d", g);     a8_uf_print_right(f, CX[1], y, n, fg, TFT_BLACK);
        snprintf(n, sizeof n, "%d", c);     a8_uf_print_right(f, CX[2], y, n, c ? TFT_GREEN : fg, TFT_BLACK);
        snprintf(n, sizeof n, "%d", g - c); a8_uf_print_right(f, CX[3], y, n, g - c ? TFT_ORANGE : fg, TFT_BLACK);
    };
    int y = 46;
    a8_uf_print(A8_UF_SMALL, CX[0], y, "Console folder", COL_HINT, TFT_BLACK);
    a8_uf_print_right(A8_UF_SMALL, CX[1], y, "Games", COL_HINT, TFT_BLACK);
    a8_uf_print_right(A8_UF_SMALL, CX[2], y, "Covers", COL_HINT, TFT_BLACK);
    a8_uf_print_right(A8_UF_SMALL, CX[3], y, "Missing", COL_HINT, TFT_BLACK);
    tft.drawFastHLine(CX[0], y + 4, CX[3] - CX[0], COL_DIM_EDGE);
    for (int r = 0; r < nrows; r++) {
        y += 15;
        rows[r].folder = a8_covers_folder(rows[r].name);
        if (rows[r].folder || rows[r].covers) { line(y, rows[r].name, rows[r].n, rows[r].covers, TFT_WHITE, A8_UF_BODY); continue; }
        char n[12];                                /* (nothing to look in: said so - 2026-12-19, Atari800 had none) */
        a8_uf_print_fit(A8_UF_BODY, CX[0], y, CX[1] - 50 - CX[0], rows[r].name, TFT_WHITE, TFT_BLACK);
        snprintf(n, sizeof n, "%d", rows[r].n);
        a8_uf_print_right(A8_UF_BODY, CX[1], y, n, TFT_WHITE, TFT_BLACK);
        a8_uf_print_right(A8_UF_SMALL, CX[3], y, "no images/covers folder", TFT_ORANGE, TFT_BLACK);
    }
    tft.drawFastHLine(CX[0], y + 5, CX[3] - CX[0], COL_DIM_EDGE);
    y += 17;
    line(y, "All", found, have, TFT_WHITE, A8_UF_LABEL);
    char l[64];
    if (bad) {
        snprintf(l, sizeof l, "%d covers could not be read (progressive JPEG?)", bad);
        a8_uf_print_centre(A8_UF_SMALL, 160, 150, l, TFT_ORANGE, TFT_BLACK);
    }
    a8_uf_print_centre(A8_UF_SMALL, 160, 164, "/<console>/images/covers/<game>.cover.png or .jpg", COL_HINT, TFT_BLACK);
    a8_uf_print_centre(A8_UF_SMALL, 160, 230, "< >: pick    FIRE: OK    Red / MENU: back", COL_HINT, TFT_BLACK);
    int pick = 0;                                  /* 0 Process, 1 Back */
    auto buttons = [&]() {
        const char *const label[2] = { "Process covers", "Back" };
        for (int k = 0; k < 2; k++) {
            const int x = k ? 182 : 46, w = k ? 92 : 124, y = 180, h = 26;
            const bool on = k == pick;
            tft.fillRoundRect(x, y, w, h, 5, on ? COL_CARD : TFT_BLACK);
            tft.drawRoundRect(x, y, w, h, 5, on ? COL_CARD_EDGE : COL_DIM_EDGE);
            a8_uf_print_centre(A8_UF_LABEL, x + w / 2, y + 17, label[k], on ? TFT_WHITE : COL_HINT, on ? COL_CARD : TFT_BLACK);
        }
        a8_uf_end();
    };
    buttons();
    uint8_t prev = 0xFF;                           /* (the press that opened it: not one here) */
    for (;;) {
        const uint8_t b = a8_input_menu();
        const uint8_t pressed = b & ~prev;
        prev = b;
        if (pressed & (A8M_LEFT | A8M_RIGHT)) { pick ^= 1; buttons(); }
        if (pressed & (A8M_OK | A8M_BACK | A8M_GREEN)) {   /* (Red: back too) */
            const bool go = (pressed & A8M_OK) && pick == 0;
            while (a8_input_menu() & (A8M_OK | A8M_BACK | A8M_GREEN)) delay(10);
            return go;
        }
        delay(10);
    }
}
#endif

/* The game list made (at start-up; again after Process covers, which uses
 * its place), then the Settings and ROM drive rows */
static void build_list(void) {
    game_count = 0;
    const unsigned long t0 = millis();
    romfs_list(add_game, nullptr);
    qsort(games, game_count, sizeof(Game), by_name);
    found = game_count;
    Serial.printf("[menu] %d games (%lu ms; %lu files seen, %lu zips by their directory, %lu read whole)\n", found,
                  (unsigned long)(millis() - t0), (unsigned long)list_files, (unsigned long)list_cd_only,
                  (unsigned long)list_zips_read);
#ifdef PICO_XL
    xl_dbg("[menu] %d games (%lu files), heap free %d\r\n", found, (unsigned long)list_files, rp2040.getFreeHeap());
#endif
    for (int i = 0; i < found; i++) {
        games[i].fav = a8_settings_path_fav(games[i].path);
        games[i].info = a8_settings_path_info(games[i].path);
        games[i].db = 0xFF;
    }
    Game &settings = games[game_count++];
    settings.path[0] = 0;
    settings.kind[0] = 0;
    settings.fav = false;
    strcpy(settings.name, "Settings");
    Game &drive = games[game_count++];
    drive.path[0] = 0;
    drive.kind[0] = 0;
    drive.fav = false;
    strcpy(drive.name, "ROM Drive (USB)");
}

const char *a8_menu_pick(void) {
#ifdef A8_COVERS
    a8_covers_load();                              /* (the covers made before: Settings > Process covers makes them) */
    a8_covers_forget();
#endif
    build_list();
    menu_standalone = (watchdog_hw->scratch[HANDOFF_SCRATCH_HOST] & 0xFFFF0000u) != HANDOFF_HOST_QUAD_TAG;
    int settings_row = found, drive_row = found + 1;

    set_n = a8_settings_tab_rows();
    set_edit = false;
    count_tabs();
    tab = a8_settings.list_tab;                    /* the last one (a8_settings) */
    tab_fix();                                     /* (no games: the gear's) */
    draw_frame();
    int sel = 0, top = 0;
    bool yellow_was = true;                        /* one still down from before: not a press */
    uint8_t lr_was = A8M_LEFT | A8M_RIGHT;         /* (the same for the stick) */
    uint8_t lr_released = 0;
    uint32_t lr_released_at = 0;
    draw_list(top, sel);

    /* Wait for everything to be released (the press that started us). */
    for (uint32_t t0 = millis(); a8_input_menu() && millis() - t0 < 1000; ) delay(10);

    uint8_t prev = A8M_OK | A8M_BACK | A8M_ALT | A8M_GREEN;   /* a button still down isn't a new press */
    uint32_t held_since = 0, last_repeat = 0;
    /* A self-centring stick overshoots when let go: UP released can read as
     * a short DOWN. A new press of the opposite direction within this long
     * of a release is ignored. */
    static const uint32_t OVERSHOOT_MS = 200;
    uint32_t released_at = 0;
    uint8_t released_dir = 0;
    uint32_t song_seen = pico_audio_menu_song_seq() - 1;   /* (the one playing: shown at once) */
    for (;;) {
        {   /* a new song of the menu music: its name, then the tabs again */
            const uint32_t seq = pico_audio_menu_song_seq();
            if (seq != song_seen && seq) {
                song_seen = seq;
                song_on = true;
                song_at = millis();
                song_level = 0;
                draw_song(0);
            } else if (song_on) {
                const uint32_t t = millis() - song_at;
                if (t >= SONG_SHOWN_MS) {
                    song_on = false;
                    song_level = -1;
                    draw_tabs();
                } else if (t >= SONG_SHOWN_MS - SONG_FADE_MS) {
                    const int level = (int)((t - (SONG_SHOWN_MS - SONG_FADE_MS)) * 8 / SONG_FADE_MS);
                    if (level != song_level) { song_level = level; draw_song(level); }
                }
            }
        }
        /* up / down; the side (shoulder) buttons a page up / down - not
         * the stick's left / right */
        draw_status(false);
        a8_input_menu_paging(true);
        const uint8_t raw = a8_input_menu();
        uint8_t b = raw & ~(A8M_LEFT | A8M_RIGHT);
        b |= a8_input_menu_page();
        a8_input_menu_paging(false);
        /* the stick's (Joy-Con's, D-pad's) left / right: the tab before /
         * after - a new push only, not repeated while held */
        /* (a slanted push is up / down alone: a8_input_menu - tabs changed on
         * the way up / down; 2026-12-17's firmer push, 85 % held, beeped as a
         * move without changing) */
        const uint8_t lr = raw & (A8M_LEFT | A8M_RIGHT);
        uint8_t lr_new = lr & ~lr_was;
        if (lr_was & ~lr) { lr_released = lr_was & ~lr; lr_released_at = millis(); }
        if (millis() - lr_released_at < OVERSHOOT_MS)   /* (a self-centring stick's spring back) */
            lr_new &= ~((lr_released & A8M_LEFT ? A8M_RIGHT : 0) | (lr_released & A8M_RIGHT ? A8M_LEFT : 0));
        lr_was = lr;
        uint8_t pressed = b & ~prev;
        uint32_t now = millis();
        uint8_t let_go = prev & ~b & (A8M_UP | A8M_DOWN | A8M_LEFT | A8M_RIGHT);
        if (let_go) { released_dir = let_go; released_at = now; }
        if (now - released_at < OVERSHOOT_MS) {
            uint8_t opposite = 0;
            if (released_dir & A8M_UP)    opposite |= A8M_DOWN;
            if (released_dir & A8M_DOWN)  opposite |= A8M_UP;
            if (released_dir & A8M_LEFT)  opposite |= A8M_RIGHT;
            if (released_dir & A8M_RIGHT) opposite |= A8M_LEFT;
            pressed &= ~opposite;
            b &= ~opposite;            /* nor does it count as held */
        }
        /* auto-repeat for held directions */
        uint8_t dirs = b & (A8M_UP | A8M_DOWN | A8M_LEFT | A8M_RIGHT);
        if (dirs && dirs == (prev & dirs)) {
            if (!held_since) held_since = now;
            if (now - held_since > 400 && now - last_repeat > 70) { pressed |= dirs; last_repeat = now; }
        } else {
            held_since = 0;
        }
        prev = b;
#if !defined(PICO_TINY_SCREEN)
        {   /* (nothing pressed for 150 ms: a 2600 game's controller looked up) */
            static uint32_t busy_at = 0;
            if (raw || pressed) busy_at = now;
            else if (now - busy_at > 150 && tab != TAB_SYS) {
#ifdef A8_COVERS
                if (!cover_next())                 /* (the covers on screen first) */
#endif
                db_lookup_next(top, sel);
            }
        }
#endif

        /* a Settings row's value being changed: LEFT / RIGHT change it (held:
         * repeated); FIRE, MENU, up or down end that - saved */
        if (tab == TAB_SYS && set_edit) {
            const int si = view_at(sel) - SET_BASE();
            /* (the stick's left / right: lr - b has them out for the tabs,
             * so they changed nothing until 2026-12-19; held: repeated) */
            static uint32_t lr_held_at = 0, lr_rep_at = 0;
            uint8_t step = lr_new;
            if (!lr) lr_held_at = 0;
            else if (lr_new) { lr_held_at = now; lr_rep_at = now; }
            else if (lr_held_at && now - lr_held_at > 400 && now - lr_rep_at > 120) { step = lr; lr_rep_at = now; }
            if (step & (A8M_LEFT | A8M_RIGHT)) {
                a8_settings_tab_change(si, (step & A8M_LEFT) ? -1 : 1);
                draw_row(sel, top, true);
            }
            if (pressed & (A8M_OK | A8M_BACK | A8M_UP | A8M_DOWN)) {
                const bool fire = (pressed & A8M_OK) != 0;
                while (a8_input_menu() & (A8M_OK | A8M_BACK)) delay(10);
                set_edit = false;
                a8_settings_tab_done(si, fire);
                draw_frame();                      /* (Screen mode's question box, the save's canvas) */
                draw_list(top, sel);
                prev = 0xFF;
                lr_was = A8M_LEFT | A8M_RIGHT;
                yellow_was = true;
            }
            delay(10);
            continue;
        }
        /* a pad's Red alone (back in the pages under this list): this
         * game's Game Settings, as the unit's Red - not leaving Atari 8,
         * which only MENU, HOME and START + SELECT do (2026-12-19) */
        if ((pressed & A8M_BACK) && a8_input_menu_back_soft()) {
            pressed &= (uint8_t)~A8M_BACK;
            if (view_at(sel) < found) {
                while (a8_input_menu() & A8M_BACK) delay(10);
                pressed |= A8M_GREEN;
            }
        }
        if (pressed & A8M_BACK) {
            /* MENU: back to the Quad on release */
            /* (standalone - no adapter chain-booted us - nothing to go back
             * to: MENU does nothing here; it was a restart into this same
             * list - 2026-12-18) */
            while (a8_input_menu() & A8M_BACK) delay(10);
            if (!menu_standalone) handoff_exit_to_cartreader();
        }
        /* Yellow (until 2026-12-17) / the stick's right: the next tab (one with games), left:
         * the one before; the same game kept if it's in that one too */
        /* Blue: the game a favourite / not, saved at once */
        static bool blue_was = true;
        const bool blue = a8_input_menu_blue();
        if (blue && !blue_was && view_at(sel) < found) {
            const int idx = view_at(sel);
            a8_settings_set_game(games[idx].path);
            a8_settings_set_game_fav(!a8_settings_game_fav());
            a8_settings_save_game();
            refresh_favs();
            tab_fix();                             /* (the last favourite gone) */
            const int pos = view_pos(idx), n = view_n();
            sel = pos >= 0 ? pos : (sel < n ? sel : n - 1);
            if (sel < top) top = sel;
            if (sel >= top + rows_shown()) top = sel - rows_shown() + 1;
            if (top > n - rows_shown()) top = n - rows_shown();
            if (top < 0) top = 0;
            /* (all of it: the save lent the canvas out as its sector buffer,
             * and the screens show it again only once it's filled whole -
             * a8_display_scratch; the tabs and rows alone left both frozen) */
            draw_frame();
            draw_list(top, sel);
        }
        blue_was = blue;
        /* (Yellow stepped the tabs too until 2026-12-17: the stick's left /
         * right alone now) */
        const bool yellow = a8_input_menu_yellow();
        const int tab_dir = (lr_new & A8M_RIGHT) ? 1 : (lr_new & A8M_LEFT) ? -1 : 0;
        if (tab_dir) {
            const int keep = view_at(sel);
            tab = tab_step(tab, tab_dir);
            sel = view_pos(keep);
            if (sel < 0) sel = 0;
            const int n = view_n();
            top = sel - rows_shown() / 2;
            if (top > n - rows_shown()) top = n - rows_shown();
            if (top < 0) top = 0;
            song_on = false;                       /* (a tab picked: the tabs, not the song's name) */
            draw_tabs();
            draw_list(top, sel);
        }
        yellow_was = yellow;
        const int view_rows = view_n();
        if (view_rows) {
            int old_sel = sel, old_top = top;
            if (pressed & A8M_UP)    sel = sel > 0 ? sel - 1 : view_rows - 1;
            if (pressed & A8M_DOWN)  sel = sel < view_rows - 1 ? sel + 1 : 0;
            /* the side buttons (LEFT / RIGHT here): a page up / down (no wrap) */
            if (pressed & A8M_RIGHT) {
                const int last_top = view_rows > rows_shown() ? view_rows - rows_shown() : 0;
                top = top + rows_shown() < last_top ? top + rows_shown() : last_top;
                sel = sel + rows_shown() < view_rows - 1 ? sel + rows_shown() : view_rows - 1;
            }
            if (pressed & A8M_LEFT) {
                top = top > rows_shown() ? top - rows_shown() : 0;
                sel = sel > rows_shown() ? sel - rows_shown() : 0;
            }
            if (sel < top) top = sel;
            if (sel >= top + rows_shown()) top = sel - rows_shown() + 1;
#if defined(PICO_XL) && defined(XL_DEBUG_UART)
            const uint32_t draw_t0 = micros();     /* (debug build: how long a move's redraw takes) */
#endif
            if (top != old_top) draw_list(top, sel);
            else if (sel != old_sel) {
                draw_row(old_sel, top, false);
                draw_row(sel, top, true);
                draw_counter(sel);
            }
#if defined(PICO_XL) && defined(XL_DEBUG_UART)
            if (top != old_top || sel != old_sel)
                xl_dbg("[list] %s redraw %lu us\r\n", top != old_top ? "page" : "move", (unsigned long)(micros() - draw_t0));
#endif
            if ((pressed & A8M_GREEN) && view_at(sel) < found) {
                /* Green: this game's Game Settings (saved now: no game runs) */
                const int idx = view_at(sel);
                while (a8_input_menu() & A8M_GREEN) delay(10);
                a8_settings_set_game(games[idx].path);
                /* (a 2600 game: its database Thumbstick, shown green) */
                if (!strcmp(games[idx].kind, "2600")) {
                    const int d = vcs_db_stick(games[idx].path);
                    if (d) a8_settings_game_default_stick(d == 2);
                }
                a8_gamecfg_file(games[idx].path);          /* (on the card: Delete file) */
                a8_gamecfg_screen(games[idx].name, strcmp(games[idx].kind, "5200") == 0, false,
                                  !strcmp(games[idx].kind, "DISK") || !strcmp(games[idx].kind, "ZIP"),
                                  strcmp(games[idx].kind, "2600") == 0);
                if (a8_gamecfg_deleted()) {
                    /* off the list: the rows after it (Settings, the drive too) up one */
                    a8_settings_game_reset();              /* (its record: nothing left to keep) */
                    a8_settings_set_game_fav(false);
                    memmove(&games[idx], &games[idx + 1], (size_t)(game_count - idx - 1) * sizeof(Game));
                    game_count--;
                    found--;
                    settings_row--;
                    drive_row--;
                }
                a8_settings_save_game();
                refresh_favs();
                tab_fix();                                 /* (its last one gone; the last game: the gear) */
                {   /* the same game kept in view if it's still in this tab */
                    const int pos = idx < found ? view_pos(idx) : -1;
                    const int n = view_n();
                    if (pos >= 0) sel = pos;
                    if (sel >= n) sel = n - 1;
                    if (sel < 0) sel = 0;
                    if (sel < top) top = sel;
                    if (sel >= top + rows_shown()) top = sel - rows_shown() + 1;
                    if (top > n - rows_shown()) top = n - rows_shown();
                    if (top < 0) top = 0;
                }
                draw_frame();
                draw_list(top, sel);
                prev = 0xFF;
                lr_was = A8M_LEFT | A8M_RIGHT;
                yellow_was = true;
                continue;
            }
            if (pressed & (A8M_OK | A8M_ALT)) {
                bool as_800 = (pressed & A8M_ALT) != 0;
                while (a8_input_menu() & (A8M_OK | A8M_ALT)) delay(10);
                const int idx = view_at(sel);
                if (idx >= SET_BASE()) {                   /* a Settings row: change its value, or its page */
                    const int r = a8_settings_tab_ok(idx - SET_BASE());
                    if (r == 1) {
                        set_edit = true;
                        draw_row(sel, top, true);
                        draw_hint(sel);
                    } else if (r == 2) {
                        refresh_favs();
                        draw_frame();
                        draw_list(top, sel);
                    }
#ifdef A8_COVERS
                    else if (r == 3) {                  /* Process covers: its page, until Back */
                        while (covers_landing()) {      /* (the covers made in the list's place - made again after) */
                            pico_audio_menu_music_set(0);   /* (paused: it stuttered as the covers were made) */
                            a8_covers_process(covers_progress, found, game_path);
                            pico_audio_menu_music_set(a8_settings_menu_music());
                            while (a8_input_menu() & (A8M_OK | A8M_BACK | A8M_GREEN)) delay(10);   /* (a stop's press: not the page's) */
                            a8_covers_forget();
                            build_list();
                            settings_row = found;
                            drive_row = found + 1;
                        }
                        count_tabs();
                        tab_fix();
                        draw_frame();
                        draw_list(top, sel);
                    }
#endif
                    prev = 0xFF;
                    lr_was = A8M_LEFT | A8M_RIGHT;
                    yellow_was = true;
                    continue;
                }
                if (idx == settings_row) {                  /* Settings */
                    a8_settings_screen();
                    refresh_favs();
                    {   const int was = tab; tab_fix(); if (tab != was) { sel = 0; top = 0; } }
                    draw_frame();
                    draw_list(top, sel);
                    prev = 0xFF;
                    lr_was = A8M_LEFT | A8M_RIGHT;
                    yellow_was = true;
                    continue;
                }
                if (menu_standalone && idx == found + SYS_ROWS) {   /* Update firmware: asked first */
                    if (ask_update()) {
                        /* the screen it stays on: the chip stops in the boot
                         * ROM (the LCD keeps the picture; HDMI stops) */
                        TFT_eSPI &tft = a8_tft();
                        tft.fillScreen(COL_BG);
                        tft.setTextWrap(false);
#ifdef PICO_TINY_SCREEN
                        tft.setTextFont(FONT);
                        tft.setTextColor(COL_TITLE, COL_BG);
                        tft.setCursor(TEXT_X, 4);  tft.print("SYSTEM UPDATE");
                        tft.setTextColor(COL_TEXT, COL_BG);
                        tft.setCursor(TEXT_X, 24); tft.print("A USB drive is on");
                        tft.setCursor(TEXT_X, 34); tft.print("your computer: copy");
                        tft.setCursor(TEXT_X, 44); tft.print("the .uf2 onto it.");
                        tft.setTextColor(COL_HINT, COL_BG);
                        tft.setCursor(TEXT_X, 64); tft.print("It restarts itself.");
#else
                        tft.setTextFont(2);
                        tft.setTextSize(2);                /* (fonts 1 and 2 only: 2 doubled) */
                        tft.setTextColor(COL_TITLE, COL_BG);
                        tft.setCursor(20, 36); tft.print("System Update");
                        tft.setTextSize(1);
                        tft.setTextColor(COL_TEXT, COL_BG);
                        tft.setCursor(20, 90);  tft.print("Check your computer for a new USB drive");
                        tft.setCursor(20, 110); tft.print("(RP2350) and copy your firmware update");
                        tft.setCursor(20, 130); tft.print("file (.uf2) onto it.");
                        tft.setTextColor(COL_HINT, COL_BG);
                        tft.setCursor(20, 170); tft.print("The unit restarts by itself once it's copied.");
                        tft.setCursor(20, 190); tft.print("To cancel: power it off and on.");
#endif
                        Serial.println("[menu] update firmware: BOOTSEL");
                        delay(300);                        /* (the screens show it first) */
                        rp2040.rebootToBootloader();
                    }
                    draw_frame();
                    draw_list(top, sel);
                    prev = 0xFF;
                    lr_was = A8M_LEFT | A8M_RIGHT;
                    yellow_was = true;
                    continue;
                }
                if (idx == drive_row) {                     /* asked first; yes: reboots into drive mode */
                    if (ask_drive()) pico_drive_request();
                    draw_frame();
                    draw_list(top, sel);
                    prev = 0xFF;
                    lr_was = A8M_LEFT | A8M_RIGHT;
                    yellow_was = true;
                    continue;
                }
                picked_alt = as_800;
                picked_osb = games[idx].osb;
                strncpy(picked_kind, games[idx].kind, sizeof(picked_kind) - 1);
                Serial.printf("[menu] run %s (%s)%s\n", games[idx].path, games[idx].name,
                              as_800 ? " - the other machine" : "");
                a8_settings_save_list_tab(tab);    /* (kept for the next start) */
                return games[idx].path;
            }
        }
        delay(10);
    }
}
