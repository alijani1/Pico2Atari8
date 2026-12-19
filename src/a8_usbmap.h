/* a8_usbmap.h — the USB pads' button profiles (2026-12-18).
 *
 * Every USB pad numbers its buttons its own way (HID buttons 1-16), so the
 * default order (usb_pads.cpp: 1 fire, 2 A, 3 X ...) is right for some
 * pads only - fire, Start and Select landed elsewhere on others, and Home
 * nowhere. Settings > Players > Set up a USB pad asks for each function in
 * turn (press it on the pad) and keeps the answers as a profile for that
 * pad (its USB vendor / product ID), in /USBPADS.TXT on the SD card - a
 * line a pad, editable on a computer:
 *
 *   1c59:0026 fire=1 green=2 yellow=3 blue=4 l=5 r=6 select=9 start=10 home=13
 *
 * (button numbers from 1; 0 or left out: none). A pad with a profile is read
 * through it everywhere (games, menus); one without, as before. No card: the
 * profile lasts until the power goes off. */
#pragma once
#include <stdint.h>

#ifdef A8_USB_HOST
#define A8_USBMAP 1
/* The profiles from the card (at start, after romfs_init). */
void a8_usbmap_load(void);
/* Settings > Players > Set up a USB pad. */
void a8_usbmap_screen(void);
/* the set-up for pad n (usb_pads: 0, 1 USB, 2, 3 BT) - none if it isn't
 * connected; -1: the one a button is pressed on */
void a8_usbmap_screen_pad(int pad);
#else
static inline void a8_usbmap_load(void) {}
#endif
