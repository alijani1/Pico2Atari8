/* main.cpp - Pico2Atari8: Atari 8-bit computer emulation (atari800) on the
 * Quad Ultimate CX.
 *
 * Core 0: the game list, then the emulator (atari800, paced by the audio
 * ring). Core 1: pushes each finished frame to the TFT (a8_display.cpp).
 *
 * The emulator runs on its own 32 KB stack (emu_stack): setup()/loop() get
 * core 0's 4 KB scratch bank, and atari800 goes far deeper than that - it
 * keeps FILENAME_MAX (1 KB) path buffers on the stack, several calls deep,
 * when it starts a machine (tools/host measured ~29 KB on the PC, where
 * FILENAME_MAX is 4 KB). Overflowing it froze the Quad when a game started.
 *
 * Chain-booted by the Quad firmware (see platformio.ini): MENU in the game
 * list returns to the Quad; MENU held in a game reboots into the game list
 * (pico_handoff), which also starts each game from a clean machine.
 */
#include <Arduino.h>
#include "a8_display.h"
#include "a8_input.h"
#include "a8_menu.h"
#include "a8_platform.h"
#include "pico_audio.h"
#include "pico_board.h"
#include "pico_drive.h"
#include "pico_handoff.h"
#include "pico_romfs.h"
#include "a8_zip.h"
#include "a8_flash.h"
#include "a8_settings.h"
#include "a8_gamecfg.h"
#include "a8_version.h"
#include "vcs_host.h"
#include "a8_usbmap.h"
#include "ram_overlay.h"
#ifdef A8_HEADLESS
#include <hardware/structs/watchdog.h>
#include <hardware/watchdog.h>
#endif
#ifdef PICO_XL
/* The Duo Ultimate XL PCB's own parts (expander, flash clock, LCD clock,
 * DB9 pins 7 / 8, debug UART): compiled here, see xl_board.h. */
#include "xl_board_impl.h"
#define XL_STEP(...) xl_dbg(__VA_ARGS__)
#else
#define XL_STEP(...) do { } while (0)
#endif

extern "C" {
#include "atari.h"
#include "cpu.h"
#include "platform.h"
}

static volatile bool g_emulating = false;
static volatile bool g_heartbeat = false;
static volatile uint32_t g_frames = 0;
volatile const char *a8_stage = "menu";

#ifdef PICO_XL
extern "C" uint8_t *a8_screen_scratch(size_t *size);    /* a8_platform.c */
/* a8_input.h: the screen buffer's idle part, while the menus are up */
static volatile bool menu_scratch_ok = false;
uint8_t *a8_menu_scratch(size_t at, size_t len) {
    static_assert(A8_SCRATCH_END <= 36864, "the menus' scratch must stay below the game list");
    if (!menu_scratch_ok || at < A8_SCRATCH_USBMAP || at + len > A8_SCRATCH_END) return nullptr;
    size_t cap;
    return a8_screen_scratch(&cap) + at;
}
#else
static bool menu_scratch_ok = false;    /* (unused) */
#endif

/* atari800's Log_print and our own debug lines. */
extern "C" void a8_log_write(const char *line) {
    Serial.printf("[a8] %s\n", line);
    XL_STEP("[a8] %s\r\n", line);
}

extern volatile uint32_t a8_fault_pc, a8_fault_lr, a8_fault_cfsr;
void a8_debug_init(void);

extern "C" uint64_t a8_time_us(void) { return time_us_64(); }
extern "C" void a8_idle(void) { tight_loop_contents(); }

/* ---- the emulator's stack ------------------------------------------- */

#if defined(PICO_XL)
/* 12 KB on the Duo XL: its heap is short with HDMI sound, the LCD and the
 * menus' canvas - the debug build had ~200 bytes left in the card's walk and
 * froze there (2026-12-16). The most seen: 7336 bytes (an 8-bit game), ~2 KB
 * (the 2600) - the log's "emulator stack N bytes used" / "stack N".
 * TODO: confirm no 8-bit game comes near 12 KB (a disk game's SIO, a zip). */
static const uint32_t EMU_STACK_WORDS = 3072;
#elif defined(PICO_FRUITJAM) && defined(A8_USB_HOST)
/* 16 KB: the USB host's buffers took the RAM (a game was seen using 7 KB;
 * the start-up log reports the use - "emulator stack N bytes used") */
static const uint32_t EMU_STACK_WORDS = 4096;
#else
static const uint32_t EMU_STACK_WORDS = 8192;           /* 32 KB */
#endif
static const uint32_t STACK_FILL = 0xA8A8A8A8u;
static uint32_t emu_stack[EMU_STACK_WORDS] __attribute__((aligned(8)));

/* Run fn() with the stack pointer on emu_stack, then switch back. r4 keeps
 * the old SP (callee-saved, so fn leaves it alone). */
static void __attribute__((noinline)) on_emu_stack(void (*fn)(void)) {
    void *top = emu_stack + EMU_STACK_WORDS;
    asm volatile(
        "mov r4, sp\n"
        "mov sp, %1\n"
        "blx %0\n"
        "mov sp, r4\n"
        :
        : "r"(fn), "r"(top)
        : "r0", "r1", "r2", "r3", "r4", "r12", "lr", "memory", "cc");
}

/* Bytes of emu_stack ever used (the fill pattern still intact below). */
static uint32_t emu_stack_used(void) {
    uint32_t i = 0;
    while (i < EMU_STACK_WORDS && emu_stack[i] == STACK_FILL) i++;
    return (EMU_STACK_WORDS - i) * 4;
}

/* ---- start-up --------------------------------------------------------- */

#ifdef A8_SD
static char game_file[160];                /* (a card's long names, or the unzip prefix + one) */
#else
static char game_file[96];
#endif
static bool start_as_800 = false;
static bool start_as_5200 = false;
#ifdef A8_VCS
static bool start_as_2600 = false;      /* an Atari 2600 game (vcs_host.cpp) */
static void vcs_start_frame_stack(void) { vcs_game_start(game_file); }
static void vcs_frame_stack(void) {
    if (g_frames == 0) a8_stage = "2600 first frame";
    vcs_game_frame();
    a8_stage = "2600 running";
    g_frames++;
}
#endif

/* An 800XL with 64 KB (or an 800 with 48 KB for OS-B games), NTSC, BASIC
 * off (as if OPTION were held at power-on), running the chosen file.
 * AltirraOS is built in; real Atari ROM files on the drive (ATARIXL.ROM,
 * ATARIOSB.ROM - any folder, pico_romfs.cpp) are used instead when present: some
 * early games jump into the original OS and crash on AltirraOS.
 * A 5200 game runs on a 5200 (16 KB, NTSC only): its BIOS from 5200.ROM if
 * the drive has it, else the built-in Altirra 5200 OS. (A .car names its
 * type, and the core switches to the 5200 for a 5200 one by itself.) */
static void emu_start(void) {
    static char arg0[] = "atari800", xl[] = "-xl", atari[] = "-atari", a5200[] = "-5200",
                ntsc[] = "-ntsc", pal[] = "-pal",
                nobasic[] = "-nobasic", colors[] = "-colors-preset", vibrant[] = "vibrant",
                osb_opt[] = "-osb_rom", osb_file[] = "/ATARIOSB.ROM",
                xl_opt[] = "-xlxe_rom", xl_file[] = "/ATARIXL.ROM",
                bios_opt[] = "-5200_rom", bios_file[] = "/5200.ROM";
    char *argv[16];
    int argc = 0;
    argv[argc++] = arg0;
    argv[argc++] = start_as_5200 ? a5200 : start_as_800 ? atari : xl;
    argv[argc++] = a8_settings.pal && !start_as_5200 ? pal : ntsc;
    argv[argc++] = nobasic;
    argv[argc++] = colors;          /* atari800's vibrant palette: its stock one */
    argv[argc++] = vibrant;         /* looked dull on the panel (brownish reds) */
    if (romfs_exists(osb_file)) { argv[argc++] = osb_opt; argv[argc++] = osb_file; }
    if (romfs_exists(xl_file))  { argv[argc++] = xl_opt;  argv[argc++] = xl_file; }
    if (romfs_exists(bios_file)) { argv[argc++] = bios_opt; argv[argc++] = bios_file; }
    argv[argc++] = game_file;
    argv[argc] = nullptr;
    Serial.printf("[a8] %s %s, OS-B ROM file %s, XL ROM file %s, 5200 BIOS file %s\n",
                  start_as_5200 ? "5200" : start_as_800 ? "800" : "800XL", argv[2] == pal ? "PAL" : "NTSC",
                  romfs_exists(osb_file) ? "yes" : "no",
                  romfs_exists(xl_file) ? "yes" : "no",
                  romfs_exists(bios_file) ? "yes" : "no");
    a8_stage = "Atari800_Initialise";
    if (!Atari800_Initialise(&argc, argv))
        Serial.println("[a8] Atari800_Initialise failed");
    a8_stage = "initialised";
}

static volatile bool g_gave_up = false;

/* A message in the middle of the panel: a line and a grey second line
 * (320x240: font 2 in a box; 160x80: the 6x8 font). */
static void show_message(const char *line1, const char *line2, bool box) {
#ifdef A8_HEADLESS
    (void)box;                           /* no display: the serial monitor */
    Serial.printf("[a8] %s %s%c", line1, line2 ? line2 : "", 10);
    return;
#endif
    TFT_eSPI &tft = a8_tft();
#ifdef PICO_TINY_SCREEN
    (void)box;
    tft.fillScreen(TFT_BLACK);
    tft.setTextFont(1);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setCursor(2, 28); tft.print(line1);
    tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    if (line2) { tft.setCursor(2, 42); tft.print(line2); }
#else
    if (box) {
        tft.fillRect(20, 90, 280, 60, TFT_BLACK);
        tft.drawRect(20, 90, 280, 60, TFT_RED);
    } else {
        tft.fillScreen(TFT_BLACK);
    }
    tft.setTextFont(2);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setCursor(box ? 32 : 40, 100); tft.print(line1);
    tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    if (line2) { tft.setCursor(box ? 32 : 40, 122); tft.print(line2); }
#endif
}


static void emu_frame(void) {
    if (g_frames == 0) a8_stage = "first frame";
    a8_frame();
    if (a8_crashed && !a8_handle_crash(game_file)) g_gave_up = true;
    g_frames++;
}

/* What the drive gives for the file (rules out a wrong drive offset). */
static void log_file(const char *path) {
    const uint8_t *p;
    size_t size;
    if (romfs_map(path, &p, &size)) {
        Serial.printf("[a8] %s: %u bytes in place, starts %02x %02x %02x %02x %02x %02x %02x %02x\n",
                      path, (unsigned)size, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
    } else {
        Serial.printf("[a8] %s: fragmented (copied to RAM on open)\n", path);
    }
}

#ifdef A8_HEADLESS
/* No display, so no game list: the game is A8_AUTOSTART (a drive path, e.g.
 * -DA8_AUTOSTART=\"/ATARI/GAME.XEX\") on the first start, else the first in
 * the list; later starts take the game number kept in a watchdog scratch
 * register (the Fruit Jam's button 3 moves on to the next). No games on the
 * drive: USB ROM drive mode, to copy some on. */
static int game_index = 0;

static const char *headless_pick(void) {
    uint32_t s = watchdog_hw->scratch[HANDOFF_SCRATCH_GAME];
    const char *want = nullptr;
    if ((s & 0xFFFF0000u) == HANDOFF_GAME_TAG) {
        game_index = (int)(s & 0xFFFFu);
    } else {
        game_index = 0;
#ifdef A8_AUTOSTART
        want = A8_AUTOSTART;
#endif
    }
    const char *path = a8_menu_auto(want, &game_index);
    if (!path) {
        Serial.println("[a8] no games on the drive: USB ROM drive mode");
        pico_drive_run();                /* never returns */
    }
    if (game_index >= 0)
        watchdog_hw->scratch[HANDOFF_SCRATCH_GAME] = HANDOFF_GAME_TAG | (uint32_t)game_index;
    return path;
}

/* Restart with the next game on the drive. */
static void __attribute__((noreturn)) next_game(void) {
    Serial.printf("[a8] next game (%d)%c", game_index + 1, 10);
    watchdog_hw->scratch[HANDOFF_SCRATCH_GAME] = HANDOFF_GAME_TAG | (uint32_t)((game_index + 1) & 0xFFFF);
    handoff_relaunch_arcade();
    for (;;) {}
}
#endif

void setup() {
    Serial.begin(115200);
    Serial.println("[a8] Pico2Atari8 " A8_VERSION);
#ifdef PICO_XL
    xl_board_early();                  /* clk_peri, expander (buttons, USB-A 5 V), DB9 pins 7 / 8 */
    /* MENU held 1 s as the board powers on (or after its RUN reset): the
     * boot ROM's USB drive (BOOTSEL), for a new image without the pinhole
     * - standalone only (2026-12-18: in its case now). Not after a restart
     * of our own (a game left with MENU held: the watchdog's), nor when the
     * adapter chain-booted us (its tag in scratch[0]). */
    if (!watchdog_caused_reboot() &&
        (watchdog_hw->scratch[HANDOFF_SCRATCH_HOST] & 0xFFFF0000u) != HANDOFF_HOST_QUAD_TAG &&
        digitalRead(XL_EXP_PIN(XL_EXP_BIT_MENU)) == LOW) {
        const uint32_t t0 = millis();
        while (millis() - t0 < 1000 && digitalRead(XL_EXP_PIN(XL_EXP_BIT_MENU)) == LOW) delay(10);
        if (digitalRead(XL_EXP_PIN(XL_EXP_BIT_MENU)) == LOW) {
            Serial.println("[boot] MENU held: BOOTSEL");
            delay(20);
            rp2040.rebootToBootloader();
        }
    }
#endif
    a8_debug_init();
    a8_flash_init();
    XL_STEP("[boot] %lu ms  settings\r\n", (unsigned long)millis());
    a8_settings_load();
    int vol = handoff_volume_read();
    pico_audio_set_volume_pct(vol >= 0 ? vol : 50);
    board_pins_load();                 /* audio / amp pins (Quad profile) */
    romfs_init();
    a8_usbmap_load();                  /* the USB pads' button profiles (the SD card's /USBPADS.TXT) */
    XL_STEP("[boot] %lu ms  input (USB host)\r\n", (unsigned long)millis());
    a8_input_init();
    XL_STEP("[boot] %lu ms  display\r\n", (unsigned long)millis());
    a8_display_init();
    XL_STEP("[boot] %lu ms  menu\r\n", (unsigned long)millis());
    if (pico_drive_requested()) pico_drive_run();      /* never returns */

#ifdef A8_HEADLESS
    const char *path = headless_pick();
#else
    pico_audio_menu_sound(A8_SAMPLE_RATE, 1);   /* the menus' sound: beeps, music (pico_audio.cpp) */
    menu_scratch_ok = true;
    const char *path = a8_menu_pick();
    menu_scratch_ok = false;            /* (a8_input.h a8_menu_scratch: the game's from here) */
    pico_audio_menu_sound(0, 0);
    romfs_cache_reset();               /* (the SD card: the list's zips out of PSRAM) */
#endif
#ifdef A8_SD_FLASH_MAP
    /* The Duo XL: a game from the card copied into flash first, and the card
     * shut for any game - it then starts as one from the flash drive (pico_romfs.cpp
     * romfs_card_to_flash). */
    if (romfs_from_card(path)) show_message("Loading from the card...", nullptr, false);
    {
        if (!romfs_card_to_flash(path)) {   /* (and the card shut, wherever the game is) */
            show_message("Can't read this game from the card.", "MENU: the game list", false);
            while (a8_input_menu() & A8M_BACK) delay(10);
            while (!(a8_input_menu() & A8M_BACK)) delay(10);
            handoff_relaunch_arcade();
        }
    }
#endif
    strncpy(game_file, path, sizeof(game_file) - 1);
    a8_settings_set_game(path);        /* its own settings (the zip's path for a zip) */
    /* the default machine, or the other one if picked with SELECT; a
     * 400/800 game by its name always on the 800 */
    /* (the game's own Game Settings > Machine first) */
    int gm = a8_settings_game_machine();
    bool base_800 = gm == A8_MACH_DEFAULT ? a8_settings.machine_800 : gm == A8_MACH_800;
    start_as_800 = (base_800 != a8_menu_picked_alt()) || a8_menu_picked_osb();
    log_file(game_file);

    /* A zip: unpack its game into the flash area first (before the audio
     * starts: flash writes stop interrupts) and run it from there. */
    const char *dot = strrchr(path, '.');
    if (dot && strcasecmp(dot, ".zip") == 0) {
        show_message("Unpacking...", nullptr, false);
        char inner[64];
        if (!a8_unzip(path, inner, sizeof(inner))) {
            show_message("Can't unpack this zip.", "MENU: the game list", false);
#if defined(PICO_FRUITJAM) && defined(A8_HEADLESS)
            Serial.println("[a8] button 3: the next game");
            for (;;) { if (a8_input_next_game()) next_game(); delay(10); }
#endif
            while (a8_input_menu() & A8M_BACK) delay(10);
            while (!(a8_input_menu() & A8M_BACK)) delay(10);
            handoff_relaunch_arcade();
        }
        snprintf(game_file, sizeof(game_file), "%s%s", A8_UNZIP_PREFIX, inner);
        char low[64];
        size_t n = strlen(inner);
        for (size_t i = 0; i <= n; i++) low[i] = (char)tolower((unsigned char)inner[i]);
        if (strstr(low, "osb") || strstr(low, "os-b") || strstr(low, "400-800")) start_as_800 = true;
    }
#ifdef A8_SD_FLASH_MAP
    /* A cartridge from the card (no PSRAM): into the flash area now, before
     * the audio starts, as a zip's game - the core then maps it there
     * (a8_files.cpp A8_MapFile; the same file again writes nothing). */
    else if (dot && romfs_from_card(path) && (!strcasecmp(dot, ".car") || !strcasecmp(dot, ".rom") ||
                                              !strcasecmp(dot, ".bin") || !strcasecmp(dot, ".a52"))) {
        size_t sz;
        if (!a8_unzip_area_copy(path, &sz)) Serial.printf("[a8] %s: not copied (bigger than the flash area?)\n", path);
    }
#endif
    /* a 5200 game: .a52, or a raw cartridge that looks like one (one that
     * can't be told is a 5200 one on the Duo 5200) */
#ifdef A8_VCS
    /* an Atari 2600 game: .a26, or a .bin / .rom that looks like one
     * (vcs_host.cpp) - before the 5200 test, which takes unknown carts */
    /* (or the list says so: a cartridge / zip in a 2600 folder, a8_menu.cpp folder_kind) */
    start_as_2600 = vcs_file_is_2600(game_file) || !strcmp(a8_menu_picked_kind(), "2600");
    if (start_as_2600) start_as_5200 = false; else
#endif
#ifdef PICO_5200
    start_as_5200 = a8_file_is_5200(game_file, 1);
#else
    start_as_5200 = a8_file_is_5200(game_file, 0);
#endif
    {   /* (the list's kind: a cartridge / zip in a 5200 folder, a8_menu.cpp folder_kind) */
#ifdef A8_VCS
        if (!start_as_2600)
#endif
        if (!strcmp(a8_menu_picked_kind(), "5200")) start_as_5200 = true;
    }

    Serial.println("[a8] starting audio");
    pico_audio_init(A8_SAMPLE_RATE);
    Serial.println("[a8] audio running");
#ifdef PICO_XL
    /* Settings > Game screen: the LCD beside HDMI in this game or not (its
     * SPI traffic made the TV drop out: a8_display.cpp lcd_in_game) */
    a8_display_set_lcd_in_game(a8_settings_lcd_in_game());
#endif

    for (uint32_t i = 0; i < EMU_STACK_WORDS; i++) emu_stack[i] = STACK_FILL;
    Serial.printf("[a8] heap free %d bytes before start\n", rp2040.getFreeHeap());
    XL_STEP("[a8] heap free %d bytes before start\r\n", rp2040.getFreeHeap());
    g_heartbeat = true;
#ifdef A8_VCS
    if (start_as_2600) {
        a8_stage = "2600 start";
        ram_overlay_load(RAM_OVERLAY_VCS);   /* its code and variables (ram_overlay.ld) */
        on_emu_stack(vcs_start_frame_stack);
    } else
#endif
    {
        ram_overlay_load(RAM_OVERLAY_A8);    /* atari800's per-scanline code (ram_overlay.ld) */
        on_emu_stack(emu_start);
    }
    Serial.printf("[a8] started, emulator stack %lu bytes used, heap free %d bytes\n",
                  (unsigned long)emu_stack_used(), rp2040.getFreeHeap());
    XL_STEP("[a8] started, heap free %d bytes\r\n", rp2040.getFreeHeap());
    a8_display_set_fps(a8_settings.fps);
    a8_display_start();
    pico_audio_amp_on();
    g_emulating = true;
}

/* The game's name for Game Settings: its file name without the folder or
 * the extension. */
static const char *game_title(void) {
    static char t[48];
    const char *b = strrchr(game_file, '/');
    b = b ? b + 1 : game_file;
    strncpy(t, b, sizeof(t) - 1);
    t[sizeof(t) - 1] = 0;
    char *dot = strrchr(t, '.');
    if (dot && dot != t) *dot = 0;
    return t;
}

/* The game is a disk image (a zip's game: the unpacked file). */
static bool game_is_disk(void) {
    const char *dot = strrchr(game_file, '.');
    return dot && (!strcasecmp(dot, ".atr") || !strcasecmp(dot, ".xfd"));
}

#ifdef A8_VCS
/* An Atari 2600 game: the controls, then one frame (its sound waits for
 * room in the ring: real time). MENU held: back to the game list. */
static void loop_2600(void) {
    if (a8_input_frame()) {
        pico_audio_amp_off();
        a8_display_stop();
#ifdef PICO_XL
        xl_dbg("[exit] display stopped, saving the game's settings\r\n");
#endif
        a8_settings_save_game();
        handoff_volume_write(pico_audio_get_volume_pct());
        handoff_relaunch_arcade();
    }
    if (a8_input_take_game_settings()) {
        /* the keyboard's gear key: Game Settings over the paused game, as
         * an 8-bit game's (loop, below) */
        pico_audio_amp_off();
        a8_display_stop();
        pico_audio_menu_sound(A8_SAMPLE_RATE, 0);
        a8_gamecfg_screen(game_title(), false, true, false, true);
        pico_audio_menu_sound(0, 0);
        a8_display_start();
        pico_audio_amp_on();
        return;
    }
    if (a8_input_osk_paused()) {
        /* keyboard open: the game holds still (Settings > Keyboard), as an
         * 8-bit game's - it runs while a key is typed */
        a8_display_refresh();
        a8_silent_frame();
        return;
    }
    uint32_t t0 = time_us_32();
    on_emu_stack(vcs_frame_stack);
    static uint32_t busy = 0, frames = 0, last = 0;
    busy += time_us_32() - t0;
    frames++;
    uint32_t now = millis();
    if (now - last >= 5000) {
        uint32_t shown, skipped;
        a8_display_stats(&shown, &skipped);
        static uint32_t last_shown = 0;
        float secs = (now - last) / 1000.0f;
        Serial.printf("[2600] %.1f fps, screen %.1f fps, frame %.2f ms (incl. waiting for the sound ring), stack %lu\n",
                      frames / secs, (shown - last_shown) / secs, busy / 1000.0f / (frames ? frames : 1),
                      (unsigned long)emu_stack_used());
        last_shown = shown;
#if defined(PICO_FRUITJAM) || defined(PICO_XL)
        pico_audio_report();       /* (the XL: its HDMI copy's ring, gaps and dry feeds - a TV drop-out) */
#endif
        busy = frames = 0;
        last = now;
    }
}
#endif

void loop() {
#ifdef PICO_XL
    a8_settings_game_screen_poll();      /* Game screen Auto: the LCD as the HDMI cable comes and goes */
#endif
#ifdef A8_VCS
    if (start_as_2600) {
#ifdef PICO_FRUITJAM
        pico_audio_poll();               /* the headphone jack */
#endif
        loop_2600();
        return;
    }
#endif
#ifdef PICO_FRUITJAM
#ifdef A8_HEADLESS
    if (a8_input_next_game()) {
        pico_audio_amp_off();
        a8_settings_save_game();
        next_game();
    }
#endif
    pico_audio_poll();                   /* the headphone jack */
#endif
    static bool first = true;
    if (first) {
        first = false;
        /* not on its defaults: say so (the toast has 11 characters) */
        if (!a8_is_5200() && a8_settings_game_paddle() && a8_input_has_joycon())
            a8_display_toast("PADDLE MODE");
        else if (!a8_is_5200() && a8_settings_game_trak())
            a8_display_toast("TRAK-BALL");
        else if (a8_settings_game_buttons_custom(a8_is_5200()))
            a8_display_toast("CUSTOM KEYS");
    }
    if (a8_input_frame()) {
        /* MENU held: back to the game list */
        pico_audio_amp_off();
        a8_display_stop();
#ifdef PICO_XL
        xl_dbg("[exit] display stopped, saving the game's settings\r\n");
#endif
        a8_settings_save_game();       /* Joy-Con mode / Game Settings changed: after the display stops */
        handoff_volume_write(pico_audio_get_volume_pct());
        handoff_relaunch_arcade();
    }
    if (g_gave_up) {
        /* crashed on both machines: say so, MENU returns to the list */
        static bool shown = false;
        if (!shown) {
            shown = true;
            a8_display_stop();
            show_message("This game crashed.", "Hold MENU for the list.", true);
        }
        delay(20);
        return;
    }
    if (a8_input_take_game_settings()) {
        /* the keyboard's gear key: Game Settings over the paused game;
         * saved when the game ends (the display's buffer is the sector's) */
        pico_audio_amp_off();
        a8_display_stop();
        /* (the sound was suspended here - nothing fed it, and an empty PWM
         * ring clicks; the menus' sound feeds it now: silence, and the beeps
         * - no music in a game) */
        pico_audio_menu_sound(A8_SAMPLE_RATE, 0);
        a8_gamecfg_screen(game_title(), a8_is_5200(), true, game_is_disk());
        pico_audio_menu_sound(0, 0);
        a8_display_start();
        pico_audio_amp_on();
        return;
    }
    if (a8_input_osk_paused()) {
        /* keyboard open: the game holds still, the keyboard is redrawn */
        a8_display_refresh();
        a8_silent_frame();
        return;
    }
    uint32_t t0 = time_us_32();
    on_emu_stack(emu_frame);
    /* Game Settings > Disk drive 1: Off after load */
    if (a8_drive1_auto_off_poll(!a8_is_5200() && a8_settings_game_drive_off()))
        a8_display_toast("DRIVE OFF");
    static uint32_t busy = 0, frames = 0, last = 0;
    busy += time_us_32() - t0;
    frames++;
    uint32_t now = millis();
    if (now - last >= 5000) {
        uint32_t shown, skipped;
        a8_display_stats(&shown, &skipped);
        uint32_t rows;
        uint32_t push_us = a8_display_push_us(&rows);
        static uint32_t last_shown = 0;
        float secs = (now - last) / 1000.0f;
        Serial.printf("[a8] emulator %.1f fps, screen %.1f fps (%lu dropped total), "
                      "push %.2f ms (%lu rows), stack %lu\n",
                      frames / secs, (shown - last_shown) / secs, (unsigned long)skipped,
                      push_us / 1000.0f, (unsigned long)rows, (unsigned long)emu_stack_used());
        last_shown = shown;
#ifdef PICO_FRUITJAM
        pico_audio_report();
#endif
        busy = frames = 0;
        last = now;
    }
}

/* Core 1: the display, and once a second a heartbeat with core 0's
 * progress - it keeps coming if core 0 hangs or faults. */
void setup1() {}
void loop1() {
#ifdef A8_HDMI
    a8_display_core1_loop();             /* starts the HDMI output, then the overlays */
#ifdef PICO_XL
    a8_display_xl_watch();
#endif
#else
    if (g_emulating) a8_display_core1_loop();
#endif
    static uint32_t last = 0;
    uint32_t now = millis();
    if (g_heartbeat && now - last >= 1000) {
        last = now;
        uint32_t shown, skipped;
        a8_display_stats(&shown, &skipped);
        /* No Serial.printf here: a line over 63 characters makes it take
         * heap (new[]), and arduino-pico's malloc / free run from flash with
         * interrupts off - on this core, the HDMI line interrupt's: with the
         * emulator on core 0 missing the XIP cache that held the interrupt
         * off long enough to restart the stream once in a while, a moment's
         * loss of sync in games only (Duo XL bench 2026-12-11). snprintf into
         * the stack, then write. */
        char line[160];
        int n;
        if (a8_fault_pc) {
            n = snprintf(line, sizeof(line), "[hb] CRASH on core 0: pc %08lx lr %08lx cfsr %08lx\n",
                         (unsigned long)a8_fault_pc, (unsigned long)a8_fault_lr,
                         (unsigned long)a8_fault_cfsr);
            if (n > 0) Serial.write((const uint8_t *)line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
        }
#ifdef A8_HDMI
        uint32_t restarts, gap;
        a8_display_hdmi_health(&restarts, &gap);
        n = snprintf(line, sizeof(line), "[hb] %s: frames %lu, 6502 PC %04x, shown %lu, stack %lu, "
                     "HDMI restarts %lu, line gap max %lu us\n",
                     (const char *)a8_stage, (unsigned long)g_frames, CPU_regPC, (unsigned long)shown,
                     (unsigned long)emu_stack_used(), (unsigned long)restarts, (unsigned long)gap);
#else
        n = snprintf(line, sizeof(line), "[hb] %s: frames %lu, 6502 PC %04x, shown %lu, stack %lu\n",
                     (const char *)a8_stage, (unsigned long)g_frames, CPU_regPC,
                     (unsigned long)shown, (unsigned long)emu_stack_used());
#endif
        if (n > 0) Serial.write((const uint8_t *)line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
#if defined(PICO_XL) && XL_DEBUG_UART
        static uint32_t hb_n = 0, gap5 = 0;
        if (gap > gap5) gap5 = gap;              /* (the longest of the 5 s) */
        if (++hb_n % 5 == 0 || a8_fault_pc) {    /* (every 5 s on the UART; a crash at once) */
            /* (stack: the emulator's deepest so far, of EMU_STACK_WORDS * 4 -
             * the XL's 12 KB, main.cpp's TODO above) */
            xl_dbg("[hb] %s: frames %lu, pc %04x, fault %08lx, stack %lu of %lu, HDMI restarts %lu, gap max %lu us\r\n",
                   (const char *)a8_stage, (unsigned long)g_frames, CPU_regPC,
                   (unsigned long)a8_fault_pc, (unsigned long)emu_stack_used(), (unsigned long)(EMU_STACK_WORDS * 4),
                   (unsigned long)restarts, (unsigned long)gap5);
            gap5 = 0;
        }
#endif
    }
}
