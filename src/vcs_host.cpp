/* vcs_host.cpp - the Atari 2600 (lib/vcs2600, PicoCartReader's VCS core) on
 * Pico2Atari8's platform: A8_VCS builds only (the Duo XL PCB for now).
 *
 * A 2600 game runs instead of the 8-bit machine, on the same parts:
 *  - picture: written by the core straight into the 8-bit core's screen
 *    (Screen_atari, 384 x 240), each 2600 pixel twice - the 160 pixels of
 *    a 2600 line are the 160 colour clocks of an 8-bit one. HDMI and the
 *    LCD then show it through the same scaling modes (Settings > Screen) as
 *    an 8-bit game; a8_display_frame() hands each finished frame over.
 *    The 2600's palette goes into atari800's Colours_table (a8_display_start
 *    builds the panel / HDMI palettes from it).
 *  - memory: the core's cartridge (32 KB), its RAM (2 KB + 4 KB) and
 *    collision buffer come out of the 8-bit machine's 64 KB RAM
 *    (MEMORY_mem): idle, since atari800 never starts for a 2600 game.
 *  - sound: the TIA's output for each frame into the audio ring, waiting
 *    for room - that holds the emulation to real time, as POKEY's does.
 *  - controls: a8_input, filled by a8_input_frame() as for an 8-bit game -
 *    ports 1 / 2 (DB9, USB pads, the device's buttons), START = the 2600's
 *    RESET switch, SELECT = its SELECT, the paddles (DB9, or the Joy-Con /
 *    a USB stick in Game Settings' paddle mode) as pots.
 */
#ifdef A8_VCS
#include <Arduino.h>
#include <string.h>
#include "vcs_host.h"
#include "vcs2600.h"
#include "a8_display.h"
#ifdef PICO_XL
#include "xl_board.h"                        /* xl_dbg */
#endif
#include "a8_platform.h"
#include "a8_zip.h"
#include "pico_audio.h"
#include "pico_romfs.h"
#include "a8_osk.h"
#include "a8_settings.h"
#include "a8_input.h"                        /* a8_input_wheel_take */
#include "md5.h"
#include "vcs_db.h"                           /* tools/build_vcs_db.py */

extern "C" {
#include "screen.h"                          /* atari800: Screen_atari */
#include "colours.h"                         /* atari800: Colours_table */
#include "memory.h"                          /* atari800: MEMORY_mem */
void Tia_process(unsigned char *buffer, unsigned short n);   /* lib/vcs2600 Tiasound.c */
extern int tv_hertz;                         /* lib/vcs2600 Vmachine.c: 60 / 50 */
extern unsigned short program_counter;
extern unsigned char *VBuf;                  /* lib/vcs2600 Display.c: where the picture goes */
extern int vcs_stride, vcs_rows;
extern uint8_t *a8_screen_scratch(size_t *size);              /* a8_platform.c */
}

static_assert(A8_SAMPLE_RATE == 22050, "the 2600 core's TIA sound runs at 22050 Hz (Vcsemu.c vcs_Init)");

static bool running_2600 = false;
bool vcs_running(void) { return running_2600; }

/* ---- which files are 2600 games ------------------------------------------ */

/* A 6502 vector's high byte into a 2600 cartridge's 4 KB window ($F000-$FFFF,
 * or its $1000-$1FFF mirror); 8-bit and 5200 cartridges point into $4000-$BFFF. */
static bool vcs_vector_hi(uint8_t hi) { return (hi & 0xF0) == 0xF0 || (hi & 0xF0) == 0x10; }

int vcs_raw_cart_is_2600(const uint8_t *tail, long size) {
    if (size != 2048 && size != 4096 && size != 8192 && size != 12288 && size != 16384 && size != 32768)
        return 0;
    /* tail = the last 6 bytes: $FFFA NMI, $FFFC RESET, $FFFE IRQ / BRK */
    const uint8_t reset_hi = tail[3], brk_hi = tail[5];
    return vcs_vector_hi(reset_hi) && (vcs_vector_hi(brk_hi) || brk_hi == 0x00);
}

int vcs_file_is_2600(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    if (!strcasecmp(dot, ".a26")) return 1;
    if (strcasecmp(dot, ".bin") && strcasecmp(dot, ".rom")) return 0;
    uint8_t tail[6];
    size_t size = 0;
    if (!strncmp(path, A8_UNZIP_PREFIX, strlen(A8_UNZIP_PREFIX))) {
        const uint8_t *p = a8_unzipped(&size);
        if (!p || size < 6) return 0;
        memcpy(tail, p + size - 6, 6);
    } else if (!romfs_peek(path, -6, tail, sizeof(tail), &size) || size < 2048) {
        return 0;
    }
    return vcs_raw_cart_is_2600(tail, (long)size);
}

/* ---- what the core asks of its host (lib/vcs2600/src/emuapi.h) ----------- */

extern "C" void emu_printf(const char *text) { Serial.printf("[2600] %s\n", text); }

/* The core's buffers, one after the other in the 8-bit machine's RAM. */
static uint32_t heap_used = 0;
extern "C" void *emu_Malloc(int size) {
    uint32_t at = (heap_used + 7) & ~7u;
    if (size < 0 || at + (uint32_t)size > sizeof(MEMORY_mem)) {
        Serial.printf("[2600] no room for %d bytes (%lu used of %u)\n", size,
                      (unsigned long)at, (unsigned)sizeof(MEMORY_mem));
        return nullptr;
    }
    heap_used = at + (uint32_t)size;
    return MEMORY_mem + at;
}

/* The game into the core's cartridge buffer: from the drive / card, or the
 * zip's game unpacked into the flash area. */
extern "C" unsigned int emu_LoadFile(const char *filepath, void *buf, int size) {
    if (!strncmp(filepath, A8_UNZIP_PREFIX, strlen(A8_UNZIP_PREFIX))) {
        size_t n = 0;
        const uint8_t *p = a8_unzipped(&n);
        if (!p) return 0;
        if (n > (size_t)size) n = (size_t)size;
        memcpy(buf, p, n);
        return (unsigned int)n;
    }
    size_t n = 0;
    if (!romfs_read(filepath, (uint8_t *)buf, (size_t)size, &n)) {
        Serial.printf("[2600] %s: can't read (over %d bytes?)\n", filepath, size);
        return 0;
    }
    return (unsigned int)n;
}

extern "C" void emu_SetPaletteEntry(unsigned char r, unsigned char g, unsigned char b, int index) {
    if (index >= 0 && index < 256) Colours_table[index] = (r << 16) | (g << 8) | b;
}

/* Where the picture goes: Screen_atari's middle 320 columns (each 2600
 * pixel twice), the 2600's lines centred in its 240 rows (NTSC 192 from
 * row 24 - where the 8-bit picture's 192 lines are, so the scaling modes
 * frame it the same; PAL 228 from row 6) - at first: then the lines the
 * game draws, centred (vcs_top, stretch_track below). */
static int vcs_top = -1;                      /* (-1: the TV type's) */
extern "C" unsigned char *emu_VideoBuffer(int *stride, int *rows) {
    const int top = vcs_top >= 0 ? vcs_top : tv_hertz == 50 ? 6 : 24;
    *stride = Screen_WIDTH;
    *rows = Screen_HEIGHT - top;
    return (unsigned char *)Screen_atari + top * Screen_WIDTH + (Screen_WIDTH - 320) / 2;
}

/* ---- each frame ----------------------------------------------------------- */

#define VCS_MAX_FRAME_SAMPLES 512
static unsigned sound_acc = 0;

/* Samples in this frame (59.92 / 49.86 frames a second, the fraction carried
 * over: as POKEY's, a8_platform.c). */
static unsigned frame_samples(void) {
    const unsigned fps1000 = tv_hertz == 50 ? 49860 : 59923;
    sound_acc += (unsigned)A8_SAMPLE_RATE * 1000u;
    unsigned n = sound_acc / fps1000;
    sound_acc -= n * fps1000;
    return n > VCS_MAX_FRAME_SAMPLES ? VCS_MAX_FRAME_SAMPLES : n;
}

/* Its buffers in the 8-bit machine's RAM (emu_Malloc, vcs_game_start), not
 * static: the Duo XL's game list has ~5 KB of heap to spare, and 1.5 KB more
 * of static RAM left it stuck at start-up. */
static uint8_t *raw;
static int16_t *pcm;
static void push_frame_sound(void) {
    const unsigned n = frame_samples();
    Tia_process(raw, (unsigned short)n);
    for (unsigned i = 0; i < n; i++) pcm[i] = (int16_t)(((int)raw[i] - 128) * 200);
    const uint8_t *p = (const uint8_t *)pcm;
    size_t left = n * 2;
    while (left) {                            /* waiting for room: real time */
        size_t done = pico_audio_push_s16(p, left);
        p += done;
        left -= done;
        if (left) tight_loop_contents();
    }
}

/* The lines the game draws (the last line rastered + 1: Raster.c
 * tv_raster, Vmachine.c tv_display - each frame's end): centred in the 240 rows (every Scale mode), and
 * Scale STRETCH fits them to the screen - not the 8-bit's fixed 192 from
 * row 24: a 2600 game draws as many as it likes (often 200+), and the
 * bottom ones were cut off (bench, 2026-12-16: in STRETCH, and past row
 * 240 - the 216th line - in the others, e.g. Star Raiders). The most in
 * half a second: a longer picture at once, a shorter one only once it's
 * lasted 2 s (no bouncing on a frame that ends early). */
extern "C" { int vcs_frame_lines = 0, vcs_line_last = -1; }
static int stretch_lines = 0, stretch_win = 0, stretch_frames = 0, stretch_lower = 0;
static void stretch_track(void) {
    int n = vcs_frame_lines;
    if (n > Screen_HEIGHT) n = Screen_HEIGHT;
    if (n > stretch_win) stretch_win = n;
    if (++stretch_frames < 30) return;
    n = stretch_win;
    stretch_win = 0;
    stretch_frames = 0;
    if (n < 160) return;                       /* (not a picture yet: a reset, a blank screen) */
    if (n < stretch_lines && ++stretch_lower < 4) return;
    stretch_lower = 0;
    if (n == stretch_lines) return;
    stretch_lines = n;
    const int top = (Screen_HEIGHT - n) / 2;   /* centred */
    if (top != vcs_top) {                      /* (between frames: VBLANK is on) */
        vcs_top = top;
        memset(Screen_atari, 0, Screen_WIDTH * Screen_HEIGHT);   /* (the old place's lines) */
        VBuf = emu_VideoBuffer(&vcs_stride, &vcs_rows);
    }
    a8_display_set_stretch(top, n);
#ifdef PICO_XL
    xl_dbg("[2600] %d lines, from row %d\r\n", n, top);
#endif
}

/* PAL or NTSC, from the game itself: a frame (VSYNC to VSYNC - the core's
 * frame ends once each) is 262 lines x 76 cycles = 19912 on NTSC, 312 x 76
 * = 23712 on PAL. The cycles per frame (pad_clk: monotonic, WSYNC's stalls
 * in) over 30 frames, from 2 s in (a start-up screen may run any length):
 * more than 287 lines' worth -> PAL, under -> NTSC (each settled after
 * three such checks alike). PAL: 50 frames a second (frame_samples: the
 * speed and the sound's pitch) and the PAL colours (Display.c). There was
 * none: a PAL game ran 20 % fast in NTSC colours (Star Raiders, bench). */
extern "C" unsigned long pad_clk;          /* (CLOCK: types.h) */
extern "C" void vcs_palette_pal(int pal);
static unsigned long tv_clk0 = 0;
static int tv_frames = 0, tv_votes = 0;
static void tv_track(void) {
    if (++tv_frames == 120) tv_clk0 = pad_clk;           /* (2 s in) */
    if (tv_frames < 150) return;
    const unsigned per = (unsigned)(pad_clk - tv_clk0) / 30;
    tv_frames = 120;
    tv_clk0 = pad_clk;
    const bool pal = per > 287u * 76u;
    if (pal == (tv_hertz == 50)) { tv_votes = 0; return; }
    if (++tv_votes < 3) return;
    tv_votes = 0;
    tv_hertz = pal ? 50 : 60;
    sound_acc = 0;
    vcs_palette_pal(pal);
    a8_display_palette_changed();
    Serial.printf("[2600] %s: %u cycles a frame (%u lines)\n", pal ? "PAL" : "NTSC", per, per / 76);
#ifdef PICO_XL
    xl_dbg("[2600] %s: %u cycles a frame (%u lines)\r\n", pal ? "PAL" : "NTSC", per, per / 76);
#endif
}

static volatile uint32_t frames_2600 = 0;
uint32_t vcs_frames(void) { return frames_2600; }

/* The core's end of a frame (Vmachine.c tv_display). */
extern "C" void emu_DrawScreenPal16(unsigned char *VBuf, int width, int height, int stride) {
    (void)VBuf; (void)width; (void)height; (void)stride;
    push_frame_sound();
    stretch_track();
    tv_track();
    a8_display_frame();
    frames_2600++;
}
extern "C" void emu_DrawVsync(void) {}

/* ---- controls ------------------------------------------------------------- */

/* A driving controller (Indy 500) from the stick: turning the wheel steps a
 * 2-bit Gray code (00 01 11 10; back the other way) on the UP / DOWN lines,
 * the game steering by which way and how fast it goes. Held left / right
 * turns it, 8 steps a second rising to 40 over a second's hold (2026-12-17
 * bench, Indy 500: 3..15 - after PicoCartReader's 2..20 by the Joy-Con's
 * tilt - was far too slow).
 * Only while the stick turns it (and half a second after): otherwise a real
 * driving controller on the port goes through as it is - it latched on for
 * the game once the stick had turned it, and the real one on port 1 did
 * nothing after (bench, 2026-12-17); the stick then takes up from where the
 * real one is, no jump. Called once a frame. */
static bool db_driving[2];                   /* the database: a driving controller on the port */
bool vcs_port_driving(int port) {
    return running_2600 && (port == 0 ? a8_settings_game_driving() || db_driving[0] : port == 1 && db_driving[1]);
}
struct Drive { int idle = 999; uint8_t phase = 0; int acc = 0, held = 0, queue = 0; bool wheel = false; };
static Drive drive[2];
/* A wheel over USB / BT (an iCode adapter's driving controller, 2026-12-19:
 * a8_input_wheel_take) - its clicks queued, played out a step a frame: the
 * game reads the lines once a frame, and two steps between reads it can't
 * tell apart from none or one back. The queue is short, so a hard spin is
 * never played out late (a real 2600 misses those clicks too). */
static const int DRIVE_QUEUE_MAX = 4;
static uint8_t drive_lines(Drive &d, uint8_t s, int clicks, bool stick = true) {
    static const uint8_t GRAY[4] = { 0, 1, 3, 2 };
    /* (left steps the code forwards, 00 01 11 10: right did, and the car
     * turned the other way - bench, Indy 500, 2026-12-17) */
    const int dir = !stick ? 0 : (s & A8_LEFT) ? 1 : (s & A8_RIGHT) ? -1 : 0;   /* (stick: left / right turn it) */
    d.queue += clicks;
    if (d.queue > DRIVE_QUEUE_MAX) d.queue = DRIVE_QUEUE_MAX;
    if (d.queue < -DRIVE_QUEUE_MAX) d.queue = -DRIVE_QUEUE_MAX;
    /* (a wheel's last step stays, as a real wheel's position: the port's own
     * lines - 00 with none there - were a jump the game reads as a turn) */
    if ((dir || d.queue) && d.idle >= 30 && !d.wheel) {   /* (taking over: from the lines as they are) */
        const uint8_t now = (uint8_t)((s & A8_UP ? 1 : 0) | (s & A8_DOWN ? 2 : 0));
        for (uint8_t i = 0; i < 4; i++) if (GRAY[i] == now) d.phase = i;
    }
    if (dir) {
        d.queue = 0;                                   /* (the stick steers: no wheel clicks after) */
        d.wheel = false;
        d.idle = 0;
        if (d.held < 60) d.held++;
        d.acc += dir * (8 + d.held * 32 / 60);         /* steps a second, a frame at a time */
        while (d.acc >= 60)  { d.phase = (d.phase + 1) & 3; d.acc -= 60; }
        while (d.acc <= -60) { d.phase = (d.phase + 3) & 3; d.acc += 60; }
    } else if (d.queue) {
        /* the wheel's X up (turned right, the adapter's default) steps the
         * code backwards, as the stick's right does */
        // TODO: confirm the wheel's direction on the bench (Indy 500); flip here if it steers the other way.
        d.held = 0;
        d.acc = 0;
        d.idle = 0;
        d.wheel = true;
        if (d.queue > 0) { d.phase = (d.phase + 3) & 3; d.queue--; }
        else             { d.phase = (d.phase + 1) & 3; d.queue++; }
    } else {
        d.held = 0;
        d.acc = 0;
        if (d.idle < 999) d.idle++;
    }
    if (d.idle >= 30 && !d.wheel) return s;            /* (half a second: the port's own) */
    const uint8_t g = GRAY[d.phase];
    return (uint8_t)((g & 1 ? A8_UP : 0) | (g & 2 ? A8_DOWN : 0));
}

/* Port 1 is the 2600's left port (P0: the core's JOY2 bits), port 2 its
 * right (P1: JOY1). A paddle's button is its port's left / right line, as
 * on the real machine: a8_input has it there already. */
extern "C" int emu_GetPad(void) {
    int k = 0;
    uint8_t s0 = a8_input.stick[0], s1 = a8_input.stick[1];
    /* (driving: Game Settings' Thumbstick on port 1 - the database's
     * default -, the database alone on port 2) */
    if (a8_settings_game_driving()) s0 = drive_lines(drive[0], s0, a8_input_wheel_take(0));
    /* (the database's driving controller on port 1, the Thumbstick not set
     * to Driving: a wheel over USB / BT turns it still, the stick doesn't -
     * Indy 500's wheel did nothing, 2026-12-19) */
    else if (db_driving[0]) s0 = drive_lines(drive[0], s0, a8_input_wheel_take(0), false);
    if (db_driving[1]) s1 = drive_lines(drive[1], s1, a8_input_wheel_take(1), true);
    /* The core's stick has left and right the other way round (Keyboard.c
     * keyjoy: MASK_*_RIGHT is the stick's left line - MCUME's quirk;
     * PicoCartReader swaps them too): a stick's left / right swapped here.
     * A paddle's buttons are those same lines, and right as they are. */
    const bool swap0 = vcs_leftController() != VCS_PADDLE;    /* port 1 (P0) */
    const bool swap1 = vcs_rightController() != VCS_PADDLE;   /* port 2 (P1) */
    if (s0 & A8_UP)    k |= MASK_JOY2_UP;
    if (s0 & A8_DOWN)  k |= MASK_JOY2_DOWN;
    if (s0 & A8_LEFT)  k |= swap0 ? MASK_JOY2_RIGHT : MASK_JOY2_LEFT;
    if (s0 & A8_RIGHT) k |= swap0 ? MASK_JOY2_LEFT : MASK_JOY2_RIGHT;
    if (a8_input.trig[0]) k |= MASK_JOY2_BTN;
    if (s1 & A8_UP)    k |= MASK_JOY1_UP;
    if (s1 & A8_DOWN)  k |= MASK_JOY1_DOWN;
    if (s1 & A8_LEFT)  k |= swap1 ? MASK_JOY1_RIGHT : MASK_JOY1_LEFT;
    if (s1 & A8_RIGHT) k |= swap1 ? MASK_JOY1_LEFT : MASK_JOY1_RIGHT;
    if (a8_input.trig[1]) k |= MASK_JOY1_BTN;
    if (a8_input.start)  k |= MASK_KEY_USER1;   /* RESET */
    if (a8_input.select) k |= MASK_KEY_USER2;   /* SELECT */
    /* (the on-screen keyboard's RESET / SELECT, held while its fire is) */
    if (a8_input.key == A8_OSK_VCS_RESET)  k |= MASK_KEY_USER1;
    if (a8_input.key == A8_OSK_VCS_SELECT) k |= MASK_KEY_USER2;
    return k;
}

/* The on-screen keyboard's keypad key (a8_input.key) to the keypad
 * controller: on each port that has one (the game's database entry), or the
 * left one. vcs_setKeypad: bit row * 3 + column = the key's index here. */
static void keypad_from_osk(void) {
    const int k = a8_input.key;
    const int bits = (k >= A8_OSK_VCS_PAD && k < A8_OSK_VCS_PAD + 12) ? 1 << (k - A8_OSK_VCS_PAD) : 0;
    const bool l = vcs_leftController() == VCS_KEYPAD, r = vcs_rightController() == VCS_KEYPAD;
    vcs_setKeypad(0, (l || !r) ? bits : 0);
    vcs_setKeypad(1, r ? bits : 0);
}

int  vcs_difficulty_b(int which) { return which ? nOptions_P2Diff : nOptions_P1Diff; }
void vcs_toggle_difficulty(int which) {
    if (which) nOptions_P2Diff = !nOptions_P2Diff;
    else nOptions_P1Diff = !nOptions_P1Diff;
}
int  vcs_color(void) { return nOptions_Color; }
void vcs_toggle_color(void) { nOptions_Color = !nOptions_Color; }

/* The core wants each paddle's RC time, 0..2000 (2000: none - the line
 * never charges). a8_input's pots are the 8-bit's 1..228, over the same
 * resistance: the same paddle, the same index (INPT0-3 = POT0-3). */
extern "C" void emu_ReadAllPaddles(int vals[4]) {
    for (int i = 0; i < 4; i++) {
        const int p = a8_input.pot[i];
        vals[i] = p == A8_POT_NONE ? 2000 : (p <= 1 ? 0 : p >= 228 ? 2000 : (p - 1) * 2000 / 227);
    }
}

extern "C" int emu_ReadI2CKeyboard(void) { return 0; }
extern "C" void emu_sndInit(void) {}                   /* (main.cpp started the sound) */
extern "C" void emu_sndPlaySound(int chan, int volume, int freq) { (void)chan; (void)volume; (void)freq; }

/* ---- the game database (src/vcs_db.h) --------------------------------------
 * The 223 games of Stella's list that need more than two joysticks, by
 * their MD5 (its first 8 bytes): paddles, the keypad (Star Raiders: on the
 * right), a driving controller (Indy 500: the Joy-Con / D-pad turns it,
 * emu_GetPad), the paddles or ports swapped. Without it they started with joysticks:
 * the keypad's keys went to the left port, which Star Raiders doesn't
 * read. Read here, before vcs_Start: the ROM whole into the screen buffer
 * (idle yet), or straight from the flash (a zip's game, a mapped file). */
/* The database's entry for an MD5, or nullptr. */
static const uint8_t *db_find(const uint8_t md5[16]) {
    int lo = 0, hi = (int)(sizeof(VCS_DB) / sizeof(VCS_DB[0]));
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        const int c = memcmp(VCS_DB[mid], md5, 8);
        if (c == 0) return VCS_DB[mid];
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return nullptr;
}

int vcs_db_stick(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot && !strcasecmp(dot, ".zip")) return 0;   /* (its game unpacked only to play it) */
    md5_ctx c;
    md5_init(&c);
    /* (2 KB a peek, 512 bytes until 2026-12-19: each opens the file again on
     * the SD card - a 32 KB game took ~50 ms, the list stalled; static: not
     * on the stack) */
    static uint8_t buf[2048];
    size_t size = 0;
    if (!romfs_peek(path, 0, buf, 1, &size) || size == 0 || size > 65536) return 0;   /* (its size) */
    for (size_t at = 0; at < size; ) {         /* (a peek at a time: the screen buffer holds the list) */
        const size_t n = size - at < sizeof(buf) ? size - at : sizeof(buf);   /* (within the file) */
        size_t sz;
        if (!romfs_peek(path, (long)at, buf, n, &sz)) return 0;
        md5_update(&c, buf, n);
        at += n;
        pico_audio_menu_poll();                /* (the menu music meanwhile) */
    }
    uint8_t md5[16];
    md5_final(&c, md5);
    const uint8_t *e = db_find(md5);
    if (!e) return 0;
    return (e[8] & 0x7F) == 4 ? 2 : ((e[8] & 0x7F) == 2 || (e[9] & 0x7F) == 2) ? 1 : 0;
}

static void db_apply(const char *path) {
    db_driving[0] = db_driving[1] = false;
    const uint8_t *rom = nullptr;
    size_t n = 0, cap = 0;
    uint8_t *scratch = a8_screen_scratch(&cap);
    if (!strncmp(path, A8_UNZIP_PREFIX, strlen(A8_UNZIP_PREFIX))) rom = a8_unzipped(&n);
    else if (!romfs_map(path, &rom, &n)) {
        if (!romfs_read(path, scratch, cap, &n)) return;
        rom = scratch;
    }
    if (!rom || n == 0 || n > 65536) return;
    uint8_t md5[16];
    md5_hash(rom, n, md5);
    {
        if (const uint8_t *e = db_find(md5)) {
            int l = e[8] & 0x7F, r = e[9] & 0x7F;
            db_driving[0] = l == 4;                  /* (driving: the joystick lines, a Gray code on two) */
            db_driving[1] = r == 4;
            if (l == 4) l = VCS_STICK;
            if (r == 4) r = VCS_STICK;
            vcs_ForceControllers(l, r);              /* (0: the core's own guess) */
            vcs_ForceSwapPaddles(e[8] & 0x80);
            vcs_ForceSwapPorts(e[9] & 0x80);
            Serial.printf("[2600] database: controllers %d / %d%s%s\n", l, r,
                          e[8] & 0x80 ? ", paddles swapped" : "", e[9] & 0x80 ? ", ports swapped" : "");
#ifdef PICO_XL
            xl_dbg("[2600] database: controllers %d / %d%s%s\r\n", l, r,
                   e[8] & 0x80 ? ", paddles swapped" : "", e[9] & 0x80 ? ", ports swapped" : "");
#endif
        }
    }
}

/* ---- start / run ---------------------------------------------------------- */

/* Core 0, on the emulator's stack (main.cpp): the 2600 with the game. */
void vcs_game_start(const char *path) {
    size_t cap;
    Screen_atari = (ULONG *)a8_screen_scratch(&cap);     /* (atari800's PLATFORM_Initialise does this) */
    memset(Screen_atari, 0, Screen_WIDTH * Screen_HEIGHT);
    heap_used = 0;
    vcs_top = -1;                              /* (the TV type's place, until it's seen the game) */
    tv_frames = tv_votes = 0;
    sound_acc = 0;
    vcs_Init();
    vcs_ClearOverrides();
    db_apply(path);                            /* (in the screen buffer: cleared again) */
    memset(Screen_atari, 0, Screen_WIDTH * Screen_HEIGHT);
    /* (the path and the sound's buffers in its RAM too: no static RAM, above) */
    const size_t len = strlen(path);
    char *file = (char *)emu_Malloc((int)len + 1);
    raw = (uint8_t *)emu_Malloc(VCS_MAX_FRAME_SAMPLES);
    pcm = (int16_t *)emu_Malloc(VCS_MAX_FRAME_SAMPLES * 2);
    if (!file || !raw || !pcm) return;         /* (emu_Malloc logged it) */
    /* The HDMI copy's ring 2048 samples (93 ms), not 512: this sound comes a
     * frame at a time (~368 samples) with the core near real time - 512 was
     * full one moment, dry the next, and the TV dropped out (Duo XL bench). */
#ifdef A8_HDMI_AUDIO
    int16_t *hring = (int16_t *)emu_Malloc(2048 * 2);
    if (hring) pico_audio_hdmi_ring(hring, 2048);
#endif
    memcpy(file, path, len + 1);
    vcs_Start(file);
    /* (vcs_Start sets the TV type again - a PAL game: its 228 lines from row
     * 6, not the 192 from row 24 vcs_Init's tv_on placed) */
    VBuf = emu_VideoBuffer(&vcs_stride, &vcs_rows);
    /* a paddle game (the database, or the core's guess by its name): the
     * Joy-Con as paddle 1, unless its Thumbstick was picked */
    if (db_driving[0]) a8_settings_game_default_stick(true);
    else if (vcs_leftController() == VCS_PADDLE || vcs_rightController() == VCS_PADDLE)
        a8_settings_game_default_stick(false);
    drive[0] = drive[1] = Drive();
    stretch_lines = tv_hertz == 50 ? 228 : 192;  /* (until it's seen what the game draws) */
    a8_display_set_stretch(tv_hertz == 50 ? 6 : 24, stretch_lines);
    Serial.printf("[2600] %s: %d Hz, controllers %d / %d, core RAM %lu bytes (of the 8-bit's %u)\n",
                  path, tv_hertz, vcs_leftController(), vcs_rightController(),
                  (unsigned long)heap_used, (unsigned)sizeof(MEMORY_mem));
    running_2600 = true;
}

/* Core 0, each frame (after a8_input_frame() has read the controls). */
void vcs_game_frame(void) {
    if (!running_2600) return;                 /* (its start found no room) */
    keypad_from_osk();
    vcs_Input(0);
    vcs_Step();
}

uint16_t vcs_pc(void) { return program_counter; }

#endif  /* A8_VCS */
