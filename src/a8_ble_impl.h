/* a8_ble_impl.h - see a8_ble.h. Two halves, both compiled inside
 * a8_input.cpp (as usb_pads.cpp and a8_usbmap_impl.h are - no object file
 * of its own): the link (A8_BLE_LINK, right after the USB pads' code: it
 * feeds them), the pairing screen (A8_BLE_SCREEN, at the end: it needs the
 * menus' input). */

#if defined(A8_BLE_LINK) && !defined(A8_BLE_LINK_DONE)
#define A8_BLE_LINK_DONE 1
#include "hardware/uart.h"
#include "hardware/irq.h"
#include "hardware/clocks.h"
#include "iCodeBLEProtocol.h"              /* (iCodeBLE src/, on the include path) */

#ifndef A8_BLE_UART
#define A8_BLE_UART uart1
#define A8_BLE_UART_IRQ UART1_IRQ
#endif
#ifndef A8_BLE_TX_PIN
#define A8_BLE_TX_PIN 8
#endif
#ifndef A8_BLE_RX_PIN
#define A8_BLE_RX_PIN 9
#endif
#define A8_BLE_BAUD 460800
static const int BLE_PAD0 = USB_PADS_USB;  /* BT pad 1, 2 = usb_pads 2, 3 */

/* Received bytes: the UART's interrupt into a ring (its FIFO is 32 bytes,
 * a pad's reports ~9 KB/s: polled once a frame it would overflow), read on
 * core 0 by ble_poll (usb_pads' core). */
/* (512 bytes, not 2 KB: the Duo XL's heap is ~5 KB with HDMI and the LCD -
 * 5 KB more of BLE buffers left the game list no room and it never drew,
 * 2026-12-19. ~150 bytes come in a 60 Hz frame.) */
static volatile uint8_t ble_ring[512];
static volatile uint16_t ble_head = 0;
static uint16_t ble_tail = 0;
static volatile uint32_t ble_overflows = 0, ble_rx_errors = 0;   /* (debug counts) */
static uint32_t ble_frames_ok = 0, ble_frames_bad = 0;
static void __isr ble_uart_irq(void) {
    while (uart_is_readable(A8_BLE_UART)) {
        const uint32_t dr = uart_get_hw(A8_BLE_UART)->dr;   /* (bits 8-11: framing, parity, break, overrun) */
        if (dr & 0xF00) ble_rx_errors++;
        const uint16_t nx = (uint16_t)((ble_head + 1) & (sizeof(ble_ring) - 1));
        if (nx == ble_tail) { ble_overflows++; continue; }
        ble_ring[ble_head] = (uint8_t)dr;
        ble_head = nx;
    }
}

/* The bridge, as its frames tell. */
struct BleBond { bool on; char name[22]; int8_t slot; };   /* slot: connected as BT pad slot + 1, -1 no */
struct BleResult { bool on; uint8_t addr[6]; int8_t rssi; char name[22]; };
static struct {
    bool started;
    uint32_t peri_hz;                      /* clk_peri the UART was set up at */
    uint32_t status_ms;                    /* last POWER_STATUS (0: none yet) */
    uint8_t fw_major, fw_minor;
    uint8_t pflags, batt_pct;              /* POWER_STATUS: USB / charging / done / no battery, its % (the menus' status bar) */
    uint8_t cflags;                        /* CENTRAL_FLAG_* */
    uint32_t central_sent_ms, keepalive_ms;
    BleBond bond[InputFrame::MAX_CENTRAL_BONDS];
    int nbonds;                            /* -1: not known yet */
    int pair_result;                       /* PAIR_*, -1: none yet */
    /* a pad slot: its map being received, then mounted */
    struct {
        bool expecting;                    /* PAD_CONNECTED came: the map follows */
        bool mounted;
        uint16_t vid, pid, map_len;
        uint32_t since;
        uint8_t rep[InputFrame::PAD_REPORT_MAX];
        int8_t rep_next;                   /* the next chunk expected, -1 none */
        uint8_t batt;                      /* its battery 0-100, 0xFF not known (PAD_BATTERY, bridge 1.37) */
    } slot[InputFrame::MAX_CENTRAL_PADS];
} ble;
/* The report map being received: one buffer for both slots (only needed
 * until the pad is mounted - usb_pads keeps its layout, not the map); a
 * slot's map that comes while the other's is in it waits (RESEND later). */
/* (Borrowed, not kept - the Duo XL's heap was ~2 KB with a static 1 KB
 * here, games and saves failed, 2026-12-19: in the menus the screen
 * buffer's idle part (a8_input.h a8_menu_scratch), in a game the map's own
 * size from the heap (none to spare: it waits, RESEND later). Given back
 * once the pad is mounted.) */
static uint8_t *ble_map = nullptr;
static bool ble_map_heap = false;                           /* (malloc'd: free it) */
static uint8_t ble_map_got[InputFrame::PAD_MAP_MAX / 64];   /* chunks received (a bit each) */
static int8_t ble_map_slot = -1;                            /* whose map is in it, -1 none */
static volatile int8_t ble_mounted_last = -1;               /* the slot last mounted (the pairing screen) */
/* A device with two pads' reports (the Duo XL as a BT pad: a mouse and two
 * gamepads, report IDs 1, 2, 3) in bridge slot s: its second pad as the
 * other BT pad - usb_pads BLE_PAD0 + 1 - s - while the bridge's other slot
 * is free (Settings > Controllers > Two-pad BT devices, 2026-12-19). The
 * slot whose second pad is mounted so, -1 none. */
static int8_t ble_extra_of = -1;
/* The pairing scan's list: only while the pairing screen is up (the same
 * way: the menus' scratch, or the heap). nullptr: the results are ignored. */
static const int BLE_RES_N = 12;
static BleResult *ble_res = nullptr;

/* A buffer for now: the menus' scratch at `at`, else len bytes of the heap
 * (*heap: free it). nullptr: none. */
static uint8_t *ble_borrow(size_t at, size_t len, bool *heap) {
#ifdef PICO_XL
    uint8_t *p = a8_menu_scratch(at, len);
    if (p) { *heap = false; return p; }
#else
    (void)at;
#endif
    *heap = true;
    return (uint8_t *)malloc(len);
}
static void ble_map_release(void) {
    if (ble_map && ble_map_heap) free(ble_map);
    ble_map = nullptr;
    ble_map_slot = -1;
}

static bool ble_fw_ok(void) { return ble.fw_major > 1 || (ble.fw_major == 1 && ble.fw_minor >= 32); }
static bool ble_present(void) { return ble.status_ms && millis() - ble.status_ms < 2000; }

static void ble_send_cmd(uint8_t cmd, uint8_t arg) {
    uint8_t f[InputFrame::FRAME_SIZE];
    InputFrame::buildBleCommandPacket(f, cmd, arg);
    for (int i = 0; i < InputFrame::FRAME_SIZE; i++) uart_putc_raw(A8_BLE_UART, f[i]);
}

static void ble_uart_setup(void) {
    uart_init(A8_BLE_UART, A8_BLE_BAUD);
    gpio_set_function(A8_BLE_TX_PIN, GPIO_FUNC_UART);
    gpio_set_function(A8_BLE_RX_PIN, GPIO_FUNC_UART);
    uart_set_fifo_enabled(A8_BLE_UART, true);
    ble.peri_hz = clock_get_hz(clk_peri);
}

/* Core 0, once (the first poll: after the display has set the clocks - a
 * UART set up before clk_peri changes runs at the wrong speed). */
static void ble_start(void) {
    ble_uart_setup();
    irq_set_exclusive_handler(A8_BLE_UART_IRQ, ble_uart_irq);
    irq_set_enabled(A8_BLE_UART_IRQ, true);
    uart_set_irq_enables(A8_BLE_UART, true, false);
    ble.nbonds = -1;
    ble.pair_result = -1;
    for (auto &s : ble.slot) s.rep_next = -1;
    ble.started = true;
    Serial.printf("[ble] link on UART1 (TX %d, RX %d)%c", A8_BLE_TX_PIN, A8_BLE_RX_PIN, 10);
#ifdef PICO_XL
    xl_dbg("[ble] link on UART1 (TX %d, RX %d), heap free %d\r\n", A8_BLE_TX_PIN, A8_BLE_RX_PIN,
           rp2040.getFreeHeap());
#endif
}

static void ble_unmount(int s) {
    /* (slot s's second pad, or one in slot s's place: gone too) */
    if (ble_extra_of == s || ble_extra_of == 1 - s) {
        usb_pads_ext_umount(BLE_PAD0 + 1 - ble_extra_of);
        ble_extra_of = -1;
    }
    if (ble_map_slot == s) ble_map_release();
    if (ble.slot[s].mounted) usb_pads_ext_umount(BLE_PAD0 + s);
    ble.slot[s].mounted = false;
    ble.slot[s].batt = 0xFF;
    ble.slot[s].expecting = false;
    ble.slot[s].rep_next = -1;
}

static void ble_name_chunk(char *name, const InputFrame &f) {
    const int c = f.data3;
    if (c >= InputFrame::PAD_NAME_CHUNKS) return;
    const uint8_t *p = &f.data4;
    for (int i = 0; i < InputFrame::PAD_NAME_CHUNK; i++) name[c * InputFrame::PAD_NAME_CHUNK + i] = (char)p[i];
    name[InputFrame::PAD_NAME_CHUNK * InputFrame::PAD_NAME_CHUNKS] = 0;
}

static void ble_frame(const InputFrame &f) {
    if (f.is_power_status()) {
        const bool was = ble_present();
        /* (never 0, and never ahead of millis(): "| 1" was 1 ms ahead at
         * an even millis() - now - status_ms wrapped to ~4e9, half the
         * reports counted as 2 s old: "not answering", pads unmounted) */
        ble.status_ms = millis();
        if (!ble.status_ms) ble.status_ms = 1;
        ble.fw_major = f.get_fw_major();
        ble.fw_minor = f.get_fw_minor();
        ble.pflags = f.get_power_flags();
        ble.batt_pct = f.get_battery_pct();
        const uint8_t old = ble.cflags;
        ble.cflags = f.get_central_flags();
        if (!was) Serial.printf("[ble] bridge %u.%02u%s%c", ble.fw_major, ble.fw_minor,
                                ble_fw_ok() ? "" : " (BLE pads need 1.32)", 10);
#ifdef PICO_XL
        if (!was) xl_dbg("[ble] bridge %u.%02u answering, flags %02x\r\n", ble.fw_major, ble.fw_minor,
                         f.get_central_flags());
        if ((old ^ f.get_central_flags()) & InputFrame::CENTRAL_FLAG_ON)
            xl_dbg("[ble] central mode %s\r\n", (f.get_central_flags() & InputFrame::CENTRAL_FLAG_ON) ? "on" : "off");
#endif
        if ((old & InputFrame::CENTRAL_FLAG_ON) && !(ble.cflags & InputFrame::CENTRAL_FLAG_ON)) {
            Serial.printf("[ble] bridge left central mode%c", 10);
            for (int s = 0; s < InputFrame::MAX_CENTRAL_PADS; s++) ble_unmount(s);
            ble.nbonds = -1;
        }
        for (int s = 0; s < InputFrame::MAX_CENTRAL_PADS; s++)   /* (a lost DISCONNECTED) */
            if (ble.slot[s].mounted && !(ble.cflags & (InputFrame::CENTRAL_FLAG_SLOT0 << s))) ble_unmount(s);
        return;
    }
    if (f.is_pad_info()) {
        switch (f.data1) {
        case InputFrame::PAD_SCAN_RESULT:
            if (ble_res && f.data2 < BLE_RES_N) {
                BleResult &r = ble_res[f.data2];
                if (!r.on || memcmp(r.addr, &f.data3, 6)) { memset(&r, 0, sizeof(r)); memcpy(r.addr, &f.data3, 6); }
                r.on = true;
                r.rssi = (int8_t)f.data9;
            }
            break;
        case InputFrame::PAD_NAME:
            if (f.data2 & InputFrame::NAME_IDX_BOND) {
                const int b = f.data2 & 0x7F;
                if (b < InputFrame::MAX_CENTRAL_BONDS) ble_name_chunk(ble.bond[b].name, f);
            } else if (ble_res && f.data2 < BLE_RES_N) {
                ble_name_chunk(ble_res[f.data2].name, f);
            }
            break;
        case InputFrame::PAD_CONNECTED:
            if (f.data2 < InputFrame::MAX_CENTRAL_PADS) {
                const int s = f.data2;
                ble_unmount(s);
                auto &sl = ble.slot[s];
                sl.vid = (uint16_t)(f.data3 | (f.data4 << 8));
                sl.pid = (uint16_t)(f.data5 | (f.data6 << 8));
                sl.map_len = (uint16_t)(f.data7 | (f.data8 << 8));
                if (sl.map_len > InputFrame::PAD_MAP_MAX) sl.map_len = InputFrame::PAD_MAP_MAX;
                sl.since = millis();
                if (ble_map_slot >= 0 && ble_map_slot != s) break;   /* (the other's map is coming: later) */
                ble_map_release();
                ble_map = ble_borrow(A8_SCRATCH_BLE_MAP, sl.map_len ? sl.map_len : 1, &ble_map_heap);
                if (!ble_map) break;                                 /* (no room now: RESEND later) */
                ble_map_slot = (int8_t)s;
                memset(ble_map_got, 0, sizeof(ble_map_got));
                sl.expecting = true;
                Serial.printf("[ble] pad %d connected: %04x:%04x, map %u bytes%c", s + 1, sl.vid, sl.pid,
                              sl.map_len, 10);
            }
            break;
        case InputFrame::PAD_DISCONNECTED:
            if (f.data2 < InputFrame::MAX_CENTRAL_PADS) {
                Serial.printf("[ble] pad %d disconnected%c", f.data2 + 1, 10);
                ble_unmount(f.data2);
            }
            break;
        case InputFrame::PAD_BOND:
            if (f.data2 == 0xFF) {
                ble.nbonds = 0;
                for (auto &b : ble.bond) b.on = false;
            } else if (f.data2 < InputFrame::MAX_CENTRAL_BONDS) {
                ble.nbonds = f.data3;
                for (int b = f.data3; b < InputFrame::MAX_CENTRAL_BONDS; b++) ble.bond[b].on = false;
                BleBond &b = ble.bond[f.data2];
                b.on = true;
                b.slot = f.data10 == 0xFF ? -1 : (int8_t)f.data10;
            }
            break;
        case InputFrame::PAD_PAIR_RESULT:
            ble.pair_result = f.data2;
            Serial.printf("[ble] pair result %u%c", f.data2, 10);
#ifdef PICO_XL
            xl_dbg("[ble] pair result %u\r\n", f.data2);
#endif
            break;
#if XL_DEBUG_UART
        case InputFrame::PAD_BATTERY:        /* (bridge 1.37: a pad's Battery Service level) */
            if (f.data2 < InputFrame::MAX_CENTRAL_PADS) ble.slot[f.data2].batt = f.data3;
#ifdef PICO_XL
            if (f.data3 <= 100) xl_dbg("[ble] pad %d battery %u%%\r\n", f.data2 + 1, f.data3);
            else xl_dbg("[ble] pad %d: no battery level (no Battery Service)\r\n", f.data2 + 1);
#endif
            break;
        case InputFrame::PAD_LOG: {          /* the C3's log (bridge 1.33+), a line at a time (debug builds) */
            static char line[100];
            static int n = 0;
            const uint8_t *p = &f.data3;
            for (int i = 0; i < f.data2 && i < 8; i++) {
                const char ch = (char)p[i];
                if (ch != '\n') {
                    if (n < (int)sizeof(line) - 1) line[n++] = ch;
                    continue;
                }
                line[n] = 0;
                n = 0;
                Serial.printf("[c3] %s%c", line, 10);
#ifdef PICO_XL
                xl_dbg("[c3] %s\r\n", line);
#endif
            }
            break;
        }
#endif
        }
        return;
    }
    if (f.is_pad_map()) {
        const int s = f.data1;
        if (s >= InputFrame::MAX_CENTRAL_PADS || !ble.slot[s].expecting || ble_map_slot != s || !ble_map) return;
        auto &sl = ble.slot[s];
        const int c = f.data2, ofs = c * 8;
        if (ofs >= sl.map_len) return;
        const uint8_t *p = &f.data3;
        for (int i = 0; i < 8 && ofs + i < sl.map_len; i++) ble_map[ofs + i] = p[i];
        ble_map_got[c >> 3] |= (uint8_t)(1u << (c & 7));
        const int chunks = (sl.map_len + 7) / 8;
        for (int k = 0; k < chunks; k++) if (!(ble_map_got[k >> 3] & (1u << (k & 7)))) return;
        sl.expecting = false;
        sl.mounted = usb_pads_ext_mount(BLE_PAD0 + s, sl.vid, sl.pid, ble_map, sl.map_len);
        if (sl.mounted) ble_mounted_last = (int8_t)s;
#ifdef PICO_XL
        xl_dbg("[ble] pad %d %04x:%04x map %u bytes: %s, report ID %d\r\n", s + 1, sl.vid, sl.pid, sl.map_len,
               sl.mounted ? "mounted" : "not a pad", usb_pads_ext_report_id(BLE_PAD0 + s));
#endif
        /* its second pad, if it has one, as the other BT pad - the other
         * slot free (no pad in it, none coming) */
        const int o = 1 - s;
        if (sl.mounted && a8_settings_bt_multi() && ble_extra_of < 0 && !ble.slot[o].mounted &&
            !ble.slot[o].expecting && !(ble.cflags & (InputFrame::CENTRAL_FLAG_SLOT0 << o)) &&
            usb_pads_ext_mount_skip(BLE_PAD0 + o, sl.vid, sl.pid, ble_map, sl.map_len,
                                    usb_pads_ext_report_id(BLE_PAD0 + s))) {
            ble_extra_of = (int8_t)s;
            Serial.printf("[ble] pad %d's second pad: BT pad %d%c", s + 1, o + 1, 10);
#ifdef PICO_XL
            xl_dbg("[ble] pad %d's second pad: BT pad %d\r\n", s + 1, o + 1);
#endif
        }
        ble_map_release();
        return;
    }
    if (f.is_pad_report()) {
        const int s = f.data1 & 0x0F, c = f.data1 >> 4, len = f.data2;
        if (s >= InputFrame::MAX_CENTRAL_PADS || !ble.slot[s].mounted || !len || len > InputFrame::PAD_REPORT_MAX) return;
        auto &sl = ble.slot[s];
        if (c == 0) sl.rep_next = 0;
        if (c != sl.rep_next) { sl.rep_next = -1; return; }   /* (a lost chunk: the whole report dropped) */
        const uint8_t *p = &f.data3;
        for (int i = 0; i < 8 && c * 8 + i < len; i++) sl.rep[c * 8 + i] = p[i];
        sl.rep_next++;
        if (sl.rep_next * 8 >= len) {
            usb_pads_ext_report(BLE_PAD0 + s, sl.rep, (uint16_t)len);
            if (ble_extra_of == s) usb_pads_ext_report(BLE_PAD0 + 1 - s, sl.rep, (uint16_t)len);   /* (its own ID: the pad takes only its reports) */
            sl.rep_next = -1;
        }
    }
}

/* Core 0: from the USB pads' task (every input poll). */
static void ble_poll(void) {
    if (!ble.started) ble_start();
    if (clock_get_hz(clk_peri) != ble.peri_hz) ble_uart_setup();   /* (the clocks changed: the divisor) */
#ifdef PICO_XL
    /* a map half in the menus' scratch when a game was picked: the buffer is
     * the game's now - that map again later, from the heap */
    if (ble_map && !ble_map_heap && !a8_menu_scratch(A8_SCRATCH_BLE_MAP, 1)) {
        if (ble_map_slot >= 0) ble.slot[ble_map_slot].expecting = false;
        ble_map_release();
    }
#endif
    static uint8_t buf[InputFrame::FRAME_SIZE];
    static uint8_t pos = 0;
    while (ble_tail != ble_head) {
        const uint8_t b = ble_ring[ble_tail];
        ble_tail = (uint16_t)((ble_tail + 1) & (sizeof(ble_ring) - 1));
        if (pos == 0 && b != InputFrame::FRAME_SYNC) continue;
        buf[pos++] = b;
        if (pos < InputFrame::FRAME_SIZE) continue;
        InputFrame f;
        if (InputFrame::parse(buf, InputFrame::FRAME_SIZE, f)) {
            pos = 0;
            ble_frames_ok++;
            ble_frame(f);
            continue;
        }
        /* bad (a byte lost, or a sync byte in a frame's data): the next sync
         * in what we have is where a frame may start - not 13 bytes on */
        ble_frames_bad++;
        int k = 1;
        while (k < InputFrame::FRAME_SIZE && buf[k] != InputFrame::FRAME_SYNC) k++;
        pos = (uint8_t)(InputFrame::FRAME_SIZE - k);
        memmove(buf, buf + k, pos);
    }
    const uint32_t now = millis();
    if (ble.status_ms && now - ble.status_ms > 2000) {      /* the bridge stopped answering */
#ifdef PICO_XL
        xl_dbg("[ble] bridge stopped answering: no status for %lu ms (frames %lu ok, %lu bad; rx errors %lu, ring full %lu)\r\n",
               (unsigned long)(now - ble.status_ms), (unsigned long)ble_frames_ok, (unsigned long)ble_frames_bad,
               (unsigned long)ble_rx_errors, (unsigned long)ble_overflows);
#endif
        for (int s = 0; s < InputFrame::MAX_CENTRAL_PADS; s++) ble_unmount(s);
        ble.status_ms = 0;
        ble.cflags = 0;
        ble.nbonds = -1;
    }
    /* Two-pad BT devices switched: off - the second pad goes; on - the
     * device's pad again (its map: RESEND below), its second pad with it */
    static bool multi_was = true;
    if (a8_settings_bt_multi() != multi_was) {
        multi_was = a8_settings_bt_multi();
        if (!multi_was && ble_extra_of >= 0) {
            usb_pads_ext_umount(BLE_PAD0 + 1 - ble_extra_of);
            ble_extra_of = -1;
        }
        if (multi_was)
            for (int s = 0; s < InputFrame::MAX_CENTRAL_PADS; s++)
                if (ble.slot[s].mounted && !ble.slot[1 - s].mounted && !ble.slot[1 - s].expecting) { ble_unmount(s); break; }
    }
    if (!ble_present() || !ble_fw_ok()) return;
    /* central mode: asked for (it restarts into it, ~1 s), then kept */
    if (!(ble.cflags & InputFrame::CENTRAL_FLAG_ON)) {
        if (!ble.central_sent_ms || now - ble.central_sent_ms > 3000) {
            ble.central_sent_ms = now ? now : 1;
            Serial.printf("[ble] central mode%c", 10);
#ifdef PICO_XL
            xl_dbg("[ble] asking for central mode\r\n");
#endif
            ble_send_cmd(InputFrame::BLE_CMD_CENTRAL, 1);
        }
        return;
    }
    if (now - ble.keepalive_ms >= 500) {
        ble.keepalive_ms = now;
        ble_send_cmd(InputFrame::BLE_CMD_KEEPALIVE, 0);
        if (ble.nbonds < 0) ble_send_cmd(InputFrame::BLE_CMD_LIST, 0);
    }
    for (int s = 0; s < InputFrame::MAX_CENTRAL_PADS; s++) {    /* a map short of chunks: again */
        auto &sl = ble.slot[s];
        if (sl.expecting && now - sl.since > 500) {
            sl.since = now;
            ble_send_cmd(InputFrame::BLE_CMD_RESEND, (uint8_t)s);
        }
        /* (a pad the bridge has but we don't - we restarted: its map again) */
        if (!sl.mounted && !sl.expecting && (ble.cflags & (InputFrame::CENTRAL_FLAG_SLOT0 << s)) &&
            now - sl.since > 1000) {
            sl.since = now;
            ble_send_cmd(InputFrame::BLE_CMD_RESEND, (uint8_t)s);
        }
    }
}
#endif

#if defined(A8_BLE_SCREEN) && !defined(A8_BLE_SCREEN_DONE)
#define A8_BLE_SCREEN_DONE 1
#include "a8_display.h"

/* ---- Settings > Players > Bluetooth pads ---------------------------------
 * The pads paired (BT 1 / 2: connected as), OK on one: forget it (OK again
 * to confirm); "Pair a new pad": the pads in pairing mode nearby, OK pairs
 * one. MENU / back: back. */
static void ble_title(const char *t) {
    TFT_eSPI &tft = a8_tft();
    tft.fillScreen(TFT_BLACK);
    tft.setTextWrap(false);
    tft.setTextFont(2);
    tft.setTextColor(0xFD20, TFT_BLACK);
    tft.setCursor(8, 6);
    tft.print(t);
    tft.drawFastHLine(0, 25, 320, TFT_DARKGREY);
}

static void ble_line(int y, uint16_t fg, const char *t) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, y, 320, 16, TFT_BLACK);
    tft.setTextFont(2);
    tft.setTextColor(fg, TFT_BLACK);
    tft.setCursor(12, y);
    tft.print(t);
}

static void ble_hint(const char *a, const char *b) {
    TFT_eSPI &tft = a8_tft();
    tft.fillRect(0, 206, 320, 34, TFT_BLACK);
    tft.setTextFont(1);
    tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft.setCursor(8, 210);
    tft.print(a);
    tft.setCursor(8, 222);
    tft.print(b);
}

static const int BLE_Y0 = 54, BLE_RH = 18;

static void ble_row(int i, bool sel, const char *left, const char *right, uint16_t rcol) {
    TFT_eSPI &tft = a8_tft();
    const int y = BLE_Y0 + i * BLE_RH;
    const uint16_t bg = sel ? 0x2A69 : TFT_BLACK;
    tft.fillRect(0, y, 320, BLE_RH, bg);
    tft.setTextFont(2);
    tft.setTextColor(TFT_WHITE, bg);
    tft.setCursor(16, y + 1);
    tft.print(left);
    if (right && right[0]) {
        tft.setTextColor(sel ? TFT_WHITE : rcol, bg);
        tft.setCursor(304 - tft.textWidth(right), y + 1);
        tft.print(right);
    }
}

/* The bridge's state as a line (empty: ready). */
static const char *ble_state_text(void) {
    if (!ble_present()) return "The Bluetooth module isn't answering.";
    if (!ble_fw_ok()) return "Bluetooth bridge too old: update it (adapter).";
    if (!(ble.cflags & InputFrame::CENTRAL_FLAG_ON)) return "Starting Bluetooth...";
    if (ble.nbonds < 0) return "Reading the paired pads...";
    return "";
}

/* true: a pad paired */
static bool ble_pair_screen_run(void) {
    bool paired = false;
    ble_title("PAIR A BLUETOOTH PAD");
    ble_line(30, TFT_CYAN, "Put the pad in pairing mode:");
    ble_hint("Xbox: hold the pair button. 8BitDo: its BLE mode.",
             "OK: pair the one picked    MENU / back: back");
    ble_send_cmd(InputFrame::BLE_CMD_SCAN, 1);
    for (int i = 0; i < BLE_RES_N; i++) ble_res[i].on = false;
    int sel = 0;
    uint8_t prev = 0xFF;
    uint32_t drawn = 0;
    char last[8][40] = {};
    for (;;) {
        const uint8_t b = a8_input_menu(), pressed = b & ~prev;
        prev = b;
        int n = 0;
        int idx[8];
        for (int i = 0; i < BLE_RES_N && n < 8; i++) if (ble_res[i].on) idx[n++] = i;
        if (pressed & A8M_UP)   sel = sel > 0 ? sel - 1 : (n ? n - 1 : 0);
        if (pressed & A8M_DOWN) sel = sel < n - 1 ? sel + 1 : 0;
        if (sel >= n) sel = n ? n - 1 : 0;
        if (pressed & A8M_BACK) break;
        if (millis() - drawn > 250 || pressed) {
            drawn = millis();
            if (!n) ble_line(BLE_Y0, TFT_DARKGREY, ble_state_text()[0] ? ble_state_text() : "Looking for pads...");
            for (int i = 0; i < 8; i++) {
                char row[40];
                if (i < n) {
                    const BleResult &r = ble_res[idx[i]];
                    char nm[24];
                    if (r.name[0]) snprintf(nm, sizeof(nm), "%s", r.name);
                    else snprintf(nm, sizeof(nm), "%02X:%02X:%02X:%02X:%02X:%02X", r.addr[5], r.addr[4], r.addr[3],
                                  r.addr[2], r.addr[1], r.addr[0]);
                    snprintf(row, sizeof(row), "%c%s|%d dBm", i == sel ? '>' : ' ', nm, r.rssi);
                } else row[0] = 0;
                if (strcmp(row, last[i]) == 0 && !(i == 0 && !n)) continue;
                strcpy(last[i], row);
                if (i < n) {
                    char *bar = strchr(row, '|');
                    *bar = 0;
                    ble_row(i, i == sel, row + 1, bar + 1, TFT_DARKGREY);
                } else if (i > 0 || n) {
                    a8_tft().fillRect(0, BLE_Y0 + i * BLE_RH, 320, BLE_RH, TFT_BLACK);
                }
            }
        }
        if (n && (pressed & A8M_OK)) {
            const BleResult r = ble_res[idx[sel]];
            char t[48];
            snprintf(t, sizeof(t), "Pairing %s...", r.name[0] ? r.name : "the pad");
            ble_line(30, TFT_YELLOW, t);
            ble.pair_result = -1;
            ble_send_cmd(InputFrame::BLE_CMD_PAIR, (uint8_t)idx[sel]);
            const uint32_t t0 = millis();
            while (ble.pair_result < 0 && millis() - t0 < 30000) { a8_input_menu(); delay(10); }
            static const char *const ERR[6] = { "Paired.", "Couldn't connect.", "Pairing refused.",
                                                "Not a game pad (no HID).", "Two pads connected already.",
                                                "Busy: try again." };
            const int rc = ble.pair_result;
            ble_line(30, rc == 0 ? TFT_GREEN : TFT_RED, rc < 0 ? "No answer." : rc < 6 ? ERR[rc] : "Failed.");
            ble.nbonds = -1;                 /* (the list again) */
            for (uint32_t t1 = millis(); millis() - t1 < 1500; ) { a8_input_menu(); delay(10); }
            if (rc == 0) { paired = true; break; }
            ble_line(30, TFT_CYAN, "Put the pad in pairing mode:");
            ble_send_cmd(InputFrame::BLE_CMD_SCAN, 1);
            prev = 0xFF;
            memset(last, 0, sizeof(last));
        }
        delay(10);
    }
    ble_send_cmd(InputFrame::BLE_CMD_SCAN, 0);
    while (a8_input_menu() & (A8M_BACK | A8M_OK)) delay(10);
    return paired;
}

/* (the scan's list only while this screen is up: ble_res above) */
static_assert(12 * sizeof(BleResult) <= A8_SCRATCH_END - A8_SCRATCH_BLE_RES, "the scan's list: its scratch");
static void ble_pair_screen(void) {
    bool heap;
    BleResult *r = (BleResult *)ble_borrow(A8_SCRATCH_BLE_RES, BLE_RES_N * sizeof(BleResult), &heap);
    if (!r) {
        ble_title("PAIR A BLUETOOTH PAD");
        ble_line(30, TFT_RED, "Not enough memory free: try from the game list.");
        for (uint32_t t = millis(); millis() - t < 2500; ) { a8_input_menu(); delay(10); }
        return;
    }
    memset(r, 0, BLE_RES_N * sizeof(BleResult));
    ble_res = r;
    ble_mounted_last = -1;
    const bool paired = ble_pair_screen_run();
    ble_res = nullptr;
    if (heap) free(r);
    if (!paired) return;
    /* (no profile yet - a BT pad's own, a8_usbmap: "bt:" - its buttons now?
     * Its map comes a moment after the pairing: up to 5 s for it) */
    for (uint32_t t = millis(); ble_mounted_last < 0 && millis() - t < 5000; ) { a8_input_menu(); delay(10); }
    const int s = ble_mounted_last;
    if (s < 0 || usbmap_of(BLE_PAD0 + s)) return;
    ble_title("PAIRED");
    char t[48];
    snprintf(t, sizeof(t), "Paired as BT pad %d.", s + 1);
    ble_line(30, TFT_GREEN, t);
    ble_line(30 + BLE_RH, TFT_WHITE, "Set up its buttons now?");
    ble_hint("Without: its buttons by their HID numbers.", "OK: set up    MENU / back: later");
    while (a8_input_menu() & (A8M_BACK | A8M_OK)) delay(10);
    for (;;) {
        const uint8_t b = a8_input_menu();
        if (b & A8M_BACK) { while (a8_input_menu() & A8M_BACK) delay(10); return; }
        if (b & A8M_OK) break;
        delay(10);
    }
    while (a8_input_menu() & A8M_OK) delay(10);
    a8_usbmap_screen_pad(BLE_PAD0 + s);
}

/* Settings > Controllers > Pair a Bluetooth pad */
void a8_ble_pair_screen(void) { ble_pair_screen(); }

void a8_ble_screen(void) {
    for (;;) {
        ble_title("BLUETOOTH PADS");
        ble_hint("OK on a pad: forget it. BT 1 / 2: connected as.",
                 "Player gamepad assignment: which player each is.");
        int sel = 0, confirm = -1;
        uint8_t prev = 0xFF;
        uint32_t drawn = 0;
        char last[12][48] = {};
        bool pair = false, back = false;
        while (!pair && !back) {
            const uint8_t b = a8_input_menu(), pressed = b & ~prev;
            prev = b;
            const bool ready = !ble_state_text()[0];
            const int nb = ready ? ble.nbonds : 0;
            const int PAIR = nb, BACK = nb + 1, N = nb + 2;
            if (pressed & A8M_UP)   { sel = sel > 0 ? sel - 1 : N - 1; confirm = -1; }
            if (pressed & A8M_DOWN) { sel = sel < N - 1 ? sel + 1 : 0; confirm = -1; }
            if (sel >= N) sel = N - 1;
            if (pressed & A8M_BACK) back = true;
            if (pressed & A8M_OK) {
                if (sel == BACK) back = true;
                else if (sel == PAIR) pair = ready;
                else if (confirm == sel) {
                    ble_send_cmd(InputFrame::BLE_CMD_FORGET, (uint8_t)sel);
                    ble.nbonds = -1;
                    confirm = -1;
                } else confirm = sel;
            }
            if (millis() - drawn > 250 || pressed) {
                drawn = millis();
                ble_line(30, TFT_CYAN, ready ? (nb ? "Paired pads:" : "No pads paired yet.") : ble_state_text());
                for (int i = 0; i < 9; i++) {
                    char l[48] = "", r[16] = "";
                    uint16_t rc = TFT_GREEN;
                    if (i < nb) {
                        const BleBond &bd = ble.bond[i];
                        snprintf(l, sizeof(l), "%s", bd.name[0] ? bd.name : "(no name)");
                        if (confirm == i) { snprintf(r, sizeof(r), "OK: forget"); rc = TFT_RED; }
                        else if (bd.slot >= 0 && ble_extra_of == bd.slot) snprintf(r, sizeof(r), "BT 1 + 2");
                        else if (bd.slot >= 0) snprintf(r, sizeof(r), "BT %d", bd.slot + 1);
                    } else if (i == PAIR) snprintf(l, sizeof(l), "Pair a new pad");
                    else if (i == BACK) snprintf(l, sizeof(l), "Back");
                    char key[64];
                    snprintf(key, sizeof(key), "%d%s|%s", i == sel, l, r);
                    if (strcmp(key, last[i]) == 0) continue;
                    snprintf(last[i], sizeof(last[i]), "%s", key);
                    if (i < N) ble_row(i, i == sel, l, r, rc);
                    else a8_tft().fillRect(0, BLE_Y0 + i * BLE_RH, 320, BLE_RH, TFT_BLACK);
                }
            }
            delay(10);
        }
        while (a8_input_menu() & (A8M_BACK | A8M_OK)) delay(10);
        if (back) return;
        ble_pair_screen();
    }
}
#endif
