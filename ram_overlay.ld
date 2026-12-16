/* ram_overlay.ld - A8_VCS builds: the 8-bit core's RAM code and the 2600
 * core's share one stretch of SRAM (the Duo XL's is short: no PSRAM, HDMI
 * sound, the LCD mirror and the menus' canvas from the heap).
 *
 * A game runs one machine or the other, never both, so:
 *  .ovl_a8  - atari800's per-scanline code (A8_RAM: .time_critical.a8, and
 *             CPU_GO), which arduino-pico's memmap would put in .data, and
 *             the variables of its ANTIC, GTIA and POKEY (~36 KB);
 *  .ovl_vcs - the 2600 core's hot code (VCS_RAM: .time_critical.vcs) and all
 *             of its variables (~15 KB);
 * (variables' .bss as zeros in flash, copied in with the rest - nothing in
 * src/ uses these three files' variables, only the core does)
 * are linked at the same address, each with its own copy in flash. The
 * runtime copies neither: src/ram_overlay.cpp copies the one a game needs
 * before it starts (ram_overlay_load). Before that, nothing in either runs.
 *
 * Added to arduino-pico's memmap_default.ld (platformio.ini: -Wl,--script=,
 * as a -Wl,-T makes PlatformIO leave memmap_default.ld out; ld reads this
 * one first - its warnings that RAM and FLASH aren't declared yet are
 * harmless);
 * INSERT BEFORE .data puts these first, so these input sections land here,
 * not in .data's *(.time_critical*) and *(.data*). */
SECTIONS
{
    OVERLAY : NOCROSSREFS
    {
        .ovl_a8
        {
            . = ALIGN(8);
            *(.time_critical.a8)
            *(.time_critical.CPU_GO)
            *atari800/antic.c.o(.data .data.* .bss .bss.* COMMON)
            *atari800/gtia.c.o(.data .data.* .bss .bss.* COMMON)
            *atari800/pokey.c.o(.data .data.* .bss .bss.* COMMON)
            . = ALIGN(8);
        }
        .ovl_vcs
        {
            . = ALIGN(8);
            *(.time_critical.vcs)
            *vcs2600/vcs/*.o(.data .data.* .bss .bss.* COMMON)
            . = ALIGN(8);
        }
    } > RAM AT> FLASH
    __ram_overlay_start = ADDR(.ovl_a8);
}
INSERT BEFORE .data;
