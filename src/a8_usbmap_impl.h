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
struct UsbProfile {
    uint16_t vid, pid;
    int8_t num[UF_COUNT];                  /* HID button 0..15 (1..16 in the file), -1: none */
};
static const int USBMAP_MAX = 16;
static UsbProfile usbmap[USBMAP_MAX];
static int usbmap_n = 0;

static int usbmap_find(uint16_t vid, uint16_t pid) {
    for (int i = 0; i < usbmap_n; i++)
        if (usbmap[i].vid == vid && usbmap[i].pid == pid) return i;
    return -1;
}

/* Pad n's buttons (usb_pads_buttons: A8U_*) through its profile, if it has
 * one: its directions (D-pad / hat) as they are, the buttons by the HID
 * numbers held. */
static uint32_t usbmap_apply(int pad, uint32_t b) {
    if (!usbmap_n || !usb_pads_connected(pad)) return b;
    uint16_t vid, pid;
    usb_pads_ids(pad, &vid, &pid);
    const int i = usbmap_find(vid, pid);
    if (i < 0) return b;
    const uint16_t held = usb_pads_numbers(pad);
    uint32_t out = b & (A8U_UP | A8U_DOWN | A8U_LEFT | A8U_RIGHT);
    for (int f = 0; f < UF_COUNT; f++) {
        const int k = usbmap[i].num[f];
        if (k >= 0 && (held >> k) & 1) out |= USBMAP_BIT[f];
    }
    return out;
}

/* "1c59:0026 fire=1 green=2 ..." a line a pad */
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
            for (int f = 0; f < UF_COUNT; f++) {
                u.num[f] = -1;
                char key[12];
                snprintf(key, sizeof(key), " %s=", USBMAP_KEY[f]);
                const char *at = strstr(line, key);
                if (at) {
                    const int k = atoi(at + strlen(key));
                    if (k >= 1 && k <= 16) u.num[f] = (int8_t)(k - 1);
                }
            }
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
    for (int i = 0; i < usbmap_n && len < 1900; i++) {
        len += snprintf(buf + len, 2048 - len, "%04x:%04x", usbmap[i].vid, usbmap[i].pid);
        for (int f = 0; f < UF_COUNT; f++)
            len += snprintf(buf + len, 2048 - len, " %s=%d", USBMAP_KEY[f], usbmap[i].num[f] + 1);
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
static uint8_t usbmap_unit(void) {
    uint8_t b = 0;
    if (hw_low(PIN_RED) || hw_low(PIN_CLICK)) b |= A8M_OK;
    if (hw_low(PIN_GREEN)) b |= A8M_GREEN;
    if (hw_low(PIN_MENU)) b |= A8M_BACK;
    return b;
}

static void usbmap_draw(const char *line1, const char *line2, const char *line3, uint16_t c1) {
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(TFT_BLACK);
    tft.setTextWrap(false);
    tft.setTextFont(2);
    tft.setTextColor(0xFD20, TFT_BLACK);
    tft.setCursor(8, 6);
    tft.print("USB PAD BUTTONS");
    tft.drawFastHLine(0, 25, 320, TFT_DARKGREY);
    tft.setTextColor(c1, TFT_BLACK);
    tft.setCursor(12, 70);
    if (line1) tft.print(line1);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setCursor(12, 100);
    if (line2) tft.print(line2);
    tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft.setCursor(12, 130);
    if (line3) tft.print(line3);
    tft.setCursor(8, 222);
    tft.print("Unit: Red skip   Green finish   MENU cancel");
}

/* wait until the pad lets go (and the unit), pumping the host */
static void usbmap_release(int pad) {
    for (uint32_t t0 = millis(); millis() - t0 < 3000; ) {
        a8_input_menu();
        if (!usb_pads_numbers(pad) && !usbmap_unit()) return;
        delay(10);
    }
}

void a8_usbmap_screen(void) {
    static const char *const LABEL[UF_COUNT] = { "FIRE (the main button)", "Green (button 2)", "Yellow (button 3)",
                                                 "Blue (button 4)", "Left shoulder", "Right shoulder",
                                                 "SELECT", "START", "HOME (back to the menu)" };
    usbmap_draw("Press any button on the USB pad", "you want to set up.", nullptr, TFT_WHITE);
    for (uint32_t t0 = millis(); usbmap_unit() && millis() - t0 < 1000; ) delay(10);
    int pad = -1;
    while (pad < 0) {
        a8_input_menu();
        if (usbmap_unit() & A8M_BACK) { while (usbmap_unit()) delay(10); return; }
        for (int n = 0; n < 2 && pad < 0; n++)
            if (usb_pads_connected(n) && usb_pads_numbers(n)) pad = n;
        delay(10);
    }
    uint16_t vid, pid;
    usb_pads_ids(pad, &vid, &pid);
    usbmap_release(pad);
    UsbProfile u;
    u.vid = vid;
    u.pid = pid;
    for (int f = 0; f < UF_COUNT; f++) u.num[f] = -1;
    bool finish = false;
    for (int f = 0; f < UF_COUNT && !finish; f++) {
        char t[40], s[40];
        snprintf(t, sizeof(t), "Press:  %s", LABEL[f]);
        snprintf(s, sizeof(s), "pad %d (%04x:%04x), step %d of %d", pad + 1, vid, pid, f + 1, UF_COUNT);
        usbmap_draw(t, s, "No such button: Red skips, Green finishes", TFT_CYAN);
        for (;;) {
            a8_input_menu();
            const uint8_t unit = usbmap_unit();
            if (unit & A8M_BACK) { while (usbmap_unit()) delay(10); return; }   /* (nothing kept) */
            if (unit & A8M_OK) break;                                            /* skipped */
            if (unit & A8M_GREEN) { finish = true; break; }                      /* the rest: none */
            const uint16_t held = usb_pads_numbers(pad);
            if (held) {
                int k = 0;
                while (!((held >> k) & 1)) k++;                                  /* the lowest one held */
                u.num[f] = (int8_t)k;
                break;
            }
            if (!usb_pads_connected(pad)) return;
            delay(10);
        }
        pico_audio_beep();
        usbmap_release(pad);
    }
    int i = usbmap_find(vid, pid);
    if (i < 0 && usbmap_n < USBMAP_MAX) i = usbmap_n++;
    if (i < 0) i = USBMAP_MAX - 1;                       /* (full: the last one goes) */
    usbmap[i] = u;
    const bool saved = usbmap_save();
    usbmap_draw(saved ? "Saved." : "No SD card: kept until power-off.",
                saved ? "On the SD card: /USBPADS.TXT" : nullptr, nullptr, saved ? TFT_GREEN : 0xFD20);
    for (uint32_t t0 = millis(); millis() - t0 < 1500; ) { a8_input_menu(); delay(10); }
    while (usbmap_unit()) delay(10);
}
#endif
