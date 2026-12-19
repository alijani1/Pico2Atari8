/* a8_ble.h - BLE game pads through the Duo XL's ESP32-C3 (2026-12-19).
 *
 * The C3 (the iCodeBLE bridge, v1.32+) runs in its central mode while
 * Pico2Atari8 runs: it pairs BLE HID pads (Xbox Series / One, 8BitDo in its
 * BLE mode, Stadia, generic ones - not Classic Bluetooth: no PS4 / PS5,
 * Switch Pro, Joy-Cons), keeps their bonds, and relays a connected pad's
 * HID report map and input reports over UART1 (TX GPIO 8, RX 9; protocol:
 * iCodeBLE src/iCodeBLEProtocol.h). Here they are fed to the USB pads'
 * parser as pads 3 and 4 (usb_pads_ext_*: "BT pad 1 / 2"), so they work as
 * USB pads do: players (Settings > Players: BT pad 1 / 2), button profiles
 * (/USBPADS.TXT by vendor:product - a pad's BLE IDs, its PnP ID), Controller
 * test. Settings > Players > Bluetooth pads pairs and forgets them.
 *
 * The bridge goes back to its PC-pad (peripheral) mode for the adapter on
 * its own: when the adapter talks to it, or 10 s without us. */
#pragma once

#ifdef A8_BLE
/* Settings > Players > Bluetooth pads. */
/* (Settings > Controllers > Paired Bluetooth pads, 2026-12-19: the paired
 * ones, forget; Pair a Bluetooth pad: the pairing scan, then the buttons'
 * set-up if the pad has no profile) */
void a8_ble_screen(void);
void a8_ble_pair_screen(void);
#endif
