/* ram_overlay.cpp - the 8-bit or the 2600 core's RAM code into SRAM
 * (ram_overlay.ld: A8_VCS builds). */
#include <Arduino.h>
#include <string.h>
#include "ram_overlay.h"

#ifdef A8_VCS
/* ram_overlay.ld (OVERLAY): each section's copy in flash; both run at
 * __ram_overlay_start. */
extern "C" {
extern uint8_t __ram_overlay_start[];
extern uint8_t __load_start_ovl_a8[], __load_stop_ovl_a8[];
extern uint8_t __load_start_ovl_vcs[], __load_stop_ovl_vcs[];
}

void ram_overlay_load(enum ram_overlay_t which) {
    const uint8_t *from = which == RAM_OVERLAY_VCS ? __load_start_ovl_vcs : __load_start_ovl_a8;
    const uint8_t *to   = which == RAM_OVERLAY_VCS ? __load_stop_ovl_vcs : __load_stop_ovl_a8;
    memcpy(__ram_overlay_start, from, (size_t)(to - from));
    /* (code: the M33 has no instruction cache over SRAM to clean - the
     * barriers make the copy complete before the first jump into it) */
    __dsb();
    __isb();
    Serial.printf("[ram] %s code into SRAM at %p: %u bytes\n",
                  which == RAM_OVERLAY_VCS ? "2600" : "8-bit", __ram_overlay_start, (unsigned)(to - from));
}

/* At boot, before setup() and either core's code: the 8-bit's in place, as
 * the runtime had it before the overlay (its ANTIC / GTIA / POKEY variables
 * zeroed and set, its code there) - so nothing that runs before a game
 * meets SRAM the copy hasn't reached. A 2600 game copies its own over it. */
__attribute__((constructor(101))) static void ram_overlay_boot(void) {
    memcpy(__ram_overlay_start, __load_start_ovl_a8, (size_t)(__load_stop_ovl_a8 - __load_start_ovl_a8));
    __dsb();
    __isb();
}
#else
void ram_overlay_load(enum ram_overlay_t which) { (void)which; }
#endif
