/* a8_usbmap_impl.h — see a8_usbmap.h. Two halves, both compiled inside
 * a8_input.cpp (as usb_pads.cpp is - no object file of its own): the
 * profiles and usbmap_apply (A8_USBMAP_PROFILES, right after the USB pads'
 * code), the set-up screen (A8_USBMAP_SCREEN, at the end: it needs the
 * menus' input). */

#if defined(A8_USBMAP_PROFILES) && !defined(A8_USBMAP_PROFILES_DONE)
#define A8_USBMAP_PROFILES_DONE 1
#include "pico_romfs.h"

static const char *const USBMAP_PATH = "/USBPADS.TXT";
enum { UF_FIRE, UF_GREEN, UF_YELLOW, UF_BLUE, UF_L, UF_R, UF_SELECT, UF_START, UF_HOME, UF_COUNT };
static const char *const USBMAP_KEY[UF_COUNT] = { "fire", "green", "yellow", "blue", "l", "r",
                                                  "select", "start", "home" };
static const uint32_t USBMAP_BIT[UF_COUNT] = { A8U_B, A8U_A, A8U_X, A8U_Y, A8U_L, A8U_R,
                                               A8U_SELECT, A8U_START, A8U_MENU };
/* What steers (2026-12-18: a pad may have a D-pad, a left and a right
 * stick - the user picks): as before (D-pad and left stick), one of them,
 * or four buttons. */
enum { UD_DEFAULT, UD_DPAD, UD_LSTICK, UD_RSTICK, UD_BUTTONS, UD_MODES };
static const char *const USBMAP_DIRS[UD_MODES] = { "default", "dpad", "left", "right", "buttons" };
static const char *const USBMAP_DKEY[4] = { "up", "down", "left", "right" };
static const uint32_t USBMAP_DBIT[4] = { A8U_UP, A8U_DOWN, A8U_LEFT, A8U_RIGHT };
struct UsbProfile {
    uint16_t vid, pid;
    int8_t num[UF_COUNT];                  /* HID button 0..15 (1..16 in the file), -1: none */
    uint8_t dirs;                          /* UD_* */
    int8_t dnum[4];                        /* UD_BUTTONS: up, down, left, right's buttons */
};
static const int USBMAP_MAX = 16;
static UsbProfile usbmap[USBMAP_MAX];
static int usbmap_n = 0;

static int usbmap_find(uint16_t vid, uint16_t pid) {
    for (int i = 0; i < usbmap_n; i++)
        if (usbmap[i].vid == vid && usbmap[i].pid == pid) return i;
    return -1;
}
static const UsbProfile *usbmap_of(int pad) {
    if (!usbmap_n || !usb_pads_connected(pad)) return nullptr;
    uint16_t vid, pid;
    usb_pads_ids(pad, &vid, &pid);
    const int i = usbmap_find(vid, pid);
    return i < 0 ? nullptr : &usbmap[i];
}

/* Pad n's buttons (usb_pads_buttons: A8U_*) through its profile, if it has
 * one: the buttons by the HID numbers held; its directions from what steers
 * (the D-pad's as they are; a stick's: none here - usbmap_axis; buttons: by
 * their numbers). */
static uint32_t usbmap_apply(int pad, uint32_t b) {
    const UsbProfile *u = usbmap_of(pad);
    if (!u) return b;
    const uint16_t held = usb_pads_numbers(pad);
    uint32_t out = 0;
    if (u->dirs == UD_DEFAULT || u->dirs == UD_DPAD) out = b & (A8U_UP | A8U_DOWN | A8U_LEFT | A8U_RIGHT);
    if (u->dirs == UD_BUTTONS)
        for (int d = 0; d < 4; d++)
            if (u->dnum[d] >= 0 && (held >> u->dnum[d]) & 1) out |= USBMAP_DBIT[d];
    for (int f = 0; f < UF_COUNT; f++) {
        const int k = u->num[f];
        if (k >= 0 && (held >> k) & 1) out |= USBMAP_BIT[f];
    }
    return out;
}
/* its analog stick (the left, or the right one if it steers; none if the
 * D-pad or buttons do) */
static bool usbmap_analog(int pad) {
    const UsbProfile *u = usbmap_of(pad);
    if (u && u->dirs == UD_RSTICK) return usb_pads_analog2(pad);
    if (u && (u->dirs == UD_DPAD || u->dirs == UD_BUTTONS)) return false;
    return usb_pads_analog(pad);
}
static int usbmap_axis(int pad, int axis) {
    const UsbProfile *u = usbmap_of(pad);
    if (u && u->dirs == UD_RSTICK) return usb_pads_axis(pad, axis + 2);
    if (u && (u->dirs == UD_DPAD || u->dirs == UD_BUTTONS)) return 0;
    return usb_pads_axis(pad, axis);
}
/* the stick's directions (the menus: past half a side) */
static uint32_t usbmap_stick_dirs(int pad) {
    const UsbProfile *u = usbmap_of(pad);
    if (!u || u->dirs == UD_DEFAULT || u->dirs == UD_LSTICK) return usb_pads_stick_dirs(pad);
    if (u->dirs != UD_RSTICK) return 0;
    const int x = usb_pads_axis(pad, 2), y = usb_pads_axis(pad, 3);
    return (x < -500 ? A8U_LEFT : 0) | (x > 500 ? A8U_RIGHT : 0) | (y < -500 ? A8U_UP : 0) | (y > 500 ? A8U_DOWN : 0);
}

static int usbmap_key_num(const char *line, const char *k) {
    char key[12];
    snprintf(key, sizeof(key), " %s=", k);
    const char *at = strstr(line, key);
    if (!at) return -1;
    const int v = atoi(at + strlen(key));
    return v >= 1 && v <= 16 ? v - 1 : -1;
}

/* "1c59:0026 fire=1 green=2 ... dirs=dpad" a line a pad (dirs=buttons:
 * up= down= left= right= too) */
void a8_usbmap_load(void) {
    char *buf = (char *)malloc(2048);
    if (!buf) return;
    const int len = romfs_card_read_text(USBMAP_PATH, buf, 2047);
    if (len <= 0) { free(buf); return; }
    buf[len] = 0;
    usbmap_n = 0;
    for (char *line = buf; line && *line && usbmap_n < USBMAP_MAX;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        unsigned v, p;
        if (sscanf(line, "%x:%x", &v, &p) == 2) {
            UsbProfile &u = usbmap[usbmap_n];
            u.vid = (uint16_t)v;
            u.pid = (uint16_t)p;
            for (int f = 0; f < UF_COUNT; f++) u.num[f] = (int8_t)usbmap_key_num(line, USBMAP_KEY[f]);
            u.dirs = UD_DEFAULT;
            const char *d = strstr(line, " dirs=");
            if (d)
                for (int m = 0; m < UD_MODES; m++)
                    if (!strncmp(d + 6, USBMAP_DIRS[m], strlen(USBMAP_DIRS[m]))) u.dirs = (uint8_t)m;
            for (int k = 0; k < 4; k++) u.dnum[k] = (int8_t)usbmap_key_num(line, USBMAP_DKEY[k]);
            usbmap_n++;
        }
        line = next;
    }
    free(buf);
    Serial.printf("[usb] %d pad profile(s) from %s%c", usbmap_n, USBMAP_PATH, 10);
}

/* every profile onto the card (false: no card - kept until power-off) */
static bool usbmap_save(void) {
    char *buf = (char *)malloc(2048);
    if (!buf) return false;
    int len = 0;
    for (int i = 0; i < usbmap_n && len < 1800; i++) {
        const UsbProfile &u = usbmap[i];
        len += snprintf(buf + len, 2048 - len, "%04x:%04x", u.vid, u.pid);
        for (int f = 0; f < UF_COUNT; f++) len += snprintf(buf + len, 2048 - len, " %s=%d", USBMAP_KEY[f], u.num[f] + 1);
        len += snprintf(buf + len, 2048 - len, " dirs=%s", USBMAP_DIRS[u.dirs < UD_MODES ? u.dirs : 0]);
        if (u.dirs == UD_BUTTONS)
            for (int k = 0; k < 4; k++) len += snprintf(buf + len, 2048 - len, " %s=%d", USBMAP_DKEY[k], u.dnum[k] + 1);
        len += snprintf(buf + len, 2048 - len, "\r\n");
    }
    const bool ok = romfs_card_write_text(USBMAP_PATH, buf, len);
    free(buf);
    return ok;
}
#endif

#if defined(A8_USBMAP_SCREEN) && !defined(A8_USBMAP_SCREEN_DONE)
#define A8_USBMAP_SCREEN_DONE 1
#include "a8_display.h"

/* The unit's own buttons alone (a pad's presses are the answers here):
 * Red / the click skip a step (a pad with fewer buttons), Green finishes -
 * the steps left: none, the profile saved -, MENU goes back (nothing
 * kept). */
/* (2026-12-18, one page: the Joy-Con / side buttons up and down pick a row
 * to set again) */
static uint8_t usbmap_unit(void) {
    uint8_t b = 0;
    if (hw_low(PIN_RED) || hw_low(PIN_CLICK)) b |= A8M_OK;
    if (hw_low(PIN_GREEN)) b |= A8M_GREEN;
    if (hw_low(PIN_MENU)) b |= A8M_BACK;
    const uint8_t jc = joycon_read(nullptr, nullptr, 70, 50);
    if ((jc & A8_UP) || hw_low(PIN_SIDE_UP)) b |= A8M_UP;
    if ((jc & A8_DOWN) || hw_low(PIN_SIDE_DOWN)) b |= A8M_DOWN;
    return b;
}

/* everything the pad holds: its numbered buttons, its D-pad, its sticks
 * pushed past 60 % */
struct PadNow { uint16_t num; uint32_t hat; bool lstick, rstick; };
static PadNow usbmap_pad_now(int pad) {
    PadNow p;
    p.num = usb_pads_numbers(pad);
    p.hat = usb_pads_buttons(pad) & (A8U_UP | A8U_DOWN | A8U_LEFT | A8U_RIGHT);
    const int x = usb_pads_axis(pad, 0), y = usb_pads_axis(pad, 1);
    p.lstick = usb_pads_analog(pad) && (x < -600 || x > 600 || y < -600 || y > 600);
    const int rx = usb_pads_axis(pad, 2), ry = usb_pads_axis(pad, 3);
    p.rstick = usb_pads_analog2(pad) && (rx < -600 || rx > 600 || ry < -600 || ry > 600);
    return p;
}
static bool usbmap_pad_idle(const PadNow &p) { return !p.num && !p.hat && !p.lstick && !p.rstick; }

/* the page: row 0 what steers, then the nine buttons */
static const int UM_ROWS = 1 + UF_COUNT;
static const int UM_Y0 = 58, UM_RH = 16;

static void usbmap_value(const UsbProfile &u, int row, char *t, size_t cap) {
    if (row == 0) {
        static const char *const D[UD_MODES] = { "D-pad + left stick", "D-pad", "Left stick", "Right stick", "" };
        if (u.dirs != UD_BUTTONS) { snprintf(t, cap, "%s", D[u.dirs]); return; }
        char n[4][4];
        for (int k = 0; k < 4; k++) {
            if (u.dnum[k] >= 0) snprintf(n[k], sizeof(n[k]), "%d", u.dnum[k] + 1);
            else snprintf(n[k], sizeof(n[k]), "-");
        }
        snprintf(t, cap, "Buttons U%s D%s L%s R%s", n[0], n[1], n[2], n[3]);
        return;
    }
    const int k = u.num[row - 1];
    if (k >= 0) snprintf(t, cap, "Button %d", k + 1);
    else snprintf(t, cap, "-");
}

static void usbmap_row(const UsbProfile &u, int row, bool cur, bool flash_on) {
    static const char *const LABEL[UM_ROWS] = { "Directions", "FIRE", "Green", "Yellow", "Blue", "Left shoulder",
                                                "Right shoulder", "SELECT", "START", "HOME (menu)" };
    TFT_eSPI &tft = a8_tft();
    const int y = UM_Y0 + row * UM_RH;
    const uint16_t bg = cur ? 0x2A69 : TFT_BLACK;
    tft.fillRect(0, y, 320, UM_RH, bg);
    tft.setTextFont(2);
    tft.setTextColor(TFT_WHITE, bg);
    tft.setCursor(16, y);
    tft.print(LABEL[row]);
    char t[32];
    usbmap_value(u, row, t, sizeof(t));
    if (flash_on) snprintf(t, sizeof(t), "used again: set it");   /* (a duplicate cleared it) */
    tft.setTextColor(flash_on ? TFT_RED : t[0] == '-' ? TFT_DARKGREY : 0x07FF, bg);
    tft.setCursor(304 - tft.textWidth(t), y);
    tft.print(t);
}

static void usbmap_prompt(const char *t) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, 30, 320, 24, TFT_BLACK);
    tft.setTextFont(2);
    tft.setTextColor(TFT_CYAN, TFT_BLACK);
    tft.setCursor(12, 34);
    tft.print(t);
}

static void usbmap_frame(int pad, uint16_t vid, uint16_t pid) {
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(TFT_BLACK);
    tft.setTextWrap(false);
    tft.setTextFont(2);
    tft.setTextColor(0xFD20, TFT_BLACK);
    tft.setCursor(8, 6);
    tft.print("USB PAD BUTTONS");
    if (pad >= 0) {
        char t[32];
        snprintf(t, sizeof(t), "pad %d  %04x:%04x", pad + 1, vid, pid);
        tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
        tft.setCursor(312 - tft.textWidth(t), 6);
        tft.print(t);
    }
    tft.drawFastHLine(0, 25, 320, TFT_DARKGREY);
    tft.setTextFont(1);
    tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft.setCursor(8, 222);
    tft.print("Unit: Red skip  Green save  MENU cancel  Up/Down: a row");
}

void a8_usbmap_screen(void) {
    usbmap_frame(-1, 0, 0);
    usbmap_prompt("Press any button on the USB pad to set up.");
    for (uint32_t t0 = millis(); usbmap_unit() && millis() - t0 < 1000; ) delay(10);
    int pad = -1;
    while (pad < 0) {
        a8_input_menu();
        if (usbmap_unit() & A8M_BACK) { while (usbmap_unit()) delay(10); return; }
        for (int n = 0; n < 2 && pad < 0; n++)
            if (usb_pads_connected(n) && !usbmap_pad_idle(usbmap_pad_now(n))) pad = n;
        delay(10);
    }
    uint16_t vid, pid;
    usb_pads_ids(pad, &vid, &pid);

    /* its profile so far (to change a row of it), else none set */
    UsbProfile u;
    const int had = usbmap_find(vid, pid);
    if (had >= 0) u = usbmap[had];
    else {
        u.vid = vid;
        u.pid = pid;
        for (int f = 0; f < UF_COUNT; f++) u.num[f] = -1;
        u.dirs = UD_DEFAULT;
        for (int k = 0; k < 4; k++) u.dnum[k] = -1;
    }
    bool flash[UM_ROWS] = {};
    int row = 0, sub = 0;                    /* sub: Directions by buttons - 1 down, 2 left, 3 right */
    bool done = false;                       /* past the last row: Green saves */
    usbmap_frame(pad, vid, pid);
    auto rows = [&](bool flash_on) {
        for (int r = 0; r < UM_ROWS; r++) usbmap_row(u, r, !done && r == row, flash[r] && flash_on);
    };
    auto prompt = [&]() {
        static const char *const P[UM_ROWS] = { nullptr, "FIRE (the main button)", "Green", "Yellow", "Blue",
                                                "the left shoulder", "the right shoulder", "SELECT", "START",
                                                "HOME (back to the menu)" };
        static const char *const D[4] = { "UP", "DOWN", "LEFT", "RIGHT" };
        char t[64];
        if (done) snprintf(t, sizeof(t), "All set? Green: save. Up/Down: change a row.");
        else if (row == 0 && sub == 0) snprintf(t, sizeof(t), "Push UP on the D-pad or stick to steer with");
        else if (row == 0) snprintf(t, sizeof(t), "Press the button for %s", D[sub]);
        else snprintf(t, sizeof(t), "Press %s", P[row]);
        usbmap_prompt(t);
    };
    /* a button number: off every other row first (picked twice: the other
     * row cleared, flashing until set again) */
    auto take = [&](int k, int keep_row, int keep_sub) {
        for (int f = 0; f < UF_COUNT; f++)
            if (u.num[f] == k && !(keep_row == f + 1)) { u.num[f] = -1; flash[f + 1] = true; }
        if (u.dirs == UD_BUTTONS)
            for (int d = 0; d < 4; d++)
                if (u.dnum[d] == k && !(keep_row == 0 && keep_sub == d)) { u.dnum[d] = -1; flash[0] = true; }
    };
    auto next_row = [&]() {
        sub = 0;
        if (row < UM_ROWS - 1) row++;
        else done = true;
    };
    rows(true);
    prompt();
    bool armed = false;                      /* the pad let go since the last answer */
    uint8_t unit_was = 0xFF;
    uint32_t blink_at = millis();
    bool blink = true;
    for (;;) {
        a8_input_menu();                     /* (the USB host's task; its beeps) */
        if (!usb_pads_connected(pad)) return;
        const uint8_t unit = usbmap_unit(), press = unit & ~unit_was;
        unit_was = unit;
        bool changed = false;
        if (press & A8M_BACK) { while (usbmap_unit()) delay(10); return; }   /* (nothing kept) */
        if (press & A8M_GREEN) break;                                        /* save */
        if (press & (A8M_UP | A8M_DOWN)) {                                   /* another row */
            if (done) { done = false; }
            else row = (row + ((press & A8M_UP) ? UM_ROWS - 1 : 1)) % UM_ROWS;
            sub = 0;
            changed = true;
        }
        if ((press & A8M_OK) && !done) {                                     /* skip: none */
            if (row == 0) {
                if (sub == 0) { u.dirs = UD_DEFAULT; next_row(); }
                else { u.dnum[sub] = -1; if (++sub > 3) next_row(); }
            } else {
                u.num[row - 1] = -1;
                flash[row] = false;
                next_row();
            }
            changed = true;
        }
        const PadNow p = usbmap_pad_now(pad);
        if (usbmap_pad_idle(p)) armed = true;
        else if (armed && !done) {
            armed = false;
            int k = -1;
            if (p.num) { k = 0; while (!((p.num >> k) & 1)) k++; }          /* the lowest one held */
            if (row == 0 && sub == 0) {
                if (p.hat) { u.dirs = UD_DPAD; flash[0] = false; next_row(); }
                else if (p.lstick) { u.dirs = UD_LSTICK; flash[0] = false; next_row(); }
                else if (p.rstick) { u.dirs = UD_RSTICK; flash[0] = false; next_row(); }
                else if (k >= 0) {                                           /* buttons steer */
                    u.dirs = UD_BUTTONS;
                    for (int d = 1; d < 4; d++) u.dnum[d] = -1;
                    take(k, 0, 0);
                    u.dnum[0] = (int8_t)k;
                    flash[0] = false;
                    sub = 1;
                }
            } else if (row == 0 && k >= 0) {
                take(k, 0, sub);
                u.dnum[sub] = (int8_t)k;
                if (++sub > 3) next_row();
            } else if (row > 0 && k >= 0) {
                take(k, row, 0);
                u.num[row - 1] = (int8_t)k;
                flash[row] = false;
                next_row();
            }
            if (k >= 0 || p.hat || p.lstick || p.rstick) { pico_audio_beep(); changed = true; }
        }
        bool any_flash = false;
        for (bool f : flash) any_flash = any_flash || f;
        if (any_flash && millis() - blink_at >= 300) { blink_at = millis(); blink = !blink; changed = true; }
        if (changed) { rows(blink); prompt(); }
        delay(10);
    }
    int i = usbmap_find(vid, pid);
    if (i < 0 && usbmap_n < USBMAP_MAX) i = usbmap_n++;
    if (i < 0) i = USBMAP_MAX - 1;                       /* (full: the last one goes) */
    usbmap[i] = u;
    const bool saved = usbmap_save();
    usbmap_prompt(saved ? "Saved on the SD card: /USBPADS.TXT" : "No SD card: kept until power-off.");
    for (uint32_t t0 = millis(); millis() - t0 < 1500; ) { a8_input_menu(); delay(10); }
    while (usbmap_unit()) delay(10);
}
#endif
