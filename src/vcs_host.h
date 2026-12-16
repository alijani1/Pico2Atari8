/* vcs_host.h - the Atari 2600 in Pico2Atari8 (A8_VCS builds: src/vcs_host.cpp). */
#ifndef VCS_HOST_H
#define VCS_HOST_H

#include <stdint.h>

#ifdef A8_VCS
/* A raw cartridge (.bin / .rom) of `size` bytes ending in `tail` (its last 6
 * bytes) is a 2600 one: a 2600 size, its RESET / BRK vectors into $F000-$FFFF
 * (or $1000-$1FFF). */
int  vcs_raw_cart_is_2600(const uint8_t *tail, long size);
/* The file (a drive path, or the unpacked zip's A8_UNZIP_PREFIX one) is a
 * 2600 game: .a26, or a .bin / .rom that looks like one. */
int  vcs_file_is_2600(const char *path);

void vcs_game_start(const char *path);   /* core 0, the emulator's stack */
void vcs_game_frame(void);               /* one frame (controls read first) */
bool vcs_running(void);
uint32_t vcs_frames(void);
uint16_t vcs_pc(void);
#endif

#endif
