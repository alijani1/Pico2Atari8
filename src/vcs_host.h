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

/* The game database's Thumbstick for the file (the game list's Game
 * Settings): 0 none, 1 Paddle, 2 Driving - a zip's game: 0. */
int  vcs_db_stick(const char *path);

void vcs_game_start(const char *path);   /* core 0, the emulator's stack */
void vcs_game_frame(void);               /* one frame (controls read first) */
bool vcs_running(void);
/* a 2600 game running, and its port (0 left, 1 right) a driving controller:
 * the database's, or (the left) Game Settings > Thumbstick: Driving */
bool vcs_port_driving(int port);
uint32_t vcs_frames(void);
uint16_t vcs_pc(void);
/* The console's switches (the on-screen keyboard's 2600 keys): a difficulty
 * switch (0 left, 1 right) at B, the TV type at colour; flipped. */
int  vcs_difficulty_b(int which);
void vcs_toggle_difficulty(int which);
int  vcs_color(void);
void vcs_toggle_color(void);
#else
static inline bool vcs_running(void) { return false; }
static inline bool vcs_port_driving(int port) { (void)port; return false; }
static inline int  vcs_db_stick(const char *path) { (void)path; return 0; }
static inline int  vcs_difficulty_b(int which) { (void)which; return 1; }
static inline int  vcs_color(void) { return 1; }
#endif

#endif
