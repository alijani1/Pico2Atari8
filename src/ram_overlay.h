/* ram_overlay.h - which machine's RAM code is in SRAM (ram_overlay.ld:
 * A8_VCS builds; elsewhere the runtime copied it at boot, and these do
 * nothing). */
#ifndef RAM_OVERLAY_H
#define RAM_OVERLAY_H

enum ram_overlay_t { RAM_OVERLAY_A8, RAM_OVERLAY_VCS };

#ifdef __cplusplus
extern "C" {
#endif

/* Copy that machine's code (and its variables) into place: before its first
 * instruction runs. Once a game: going back to the list is a reboot. (The
 * 8-bit's is also copied at boot, ram_overlay.cpp.) */
void ram_overlay_load(enum ram_overlay_t which);

#ifdef __cplusplus
}
#endif

#endif
