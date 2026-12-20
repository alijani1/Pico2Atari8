/* a8_covers.h - game covers for the Duo XL's game list (2026-12-19).
 *
 * People copy their covers, full size, as JPEG or PNG into their console
 * folder's images/covers, named as the game's file: "/2600/Pitfall!.a26"
 * (or in a folder of /2600) gets "/2600/images/covers/Pitfall!.cover.png"
 * (or .cover.jpg, .png, .jpg; any size, case ignored). /2600/images itself:
 * screenshots (TODO: shown). Settings > Process covers then finds each
 * game's cover by its name - "Adventure (USA).a26" gets "Adventure.cover.png"
 * too: tags in brackets, case and punctuation left out (the covers folder's
 * listing read once - each name looked up there would read it all again;
 * only the matched pictures opened) - and converts the new or changed ones
 * into the menus' 256
 * colours (RGB332, dithered) at the three sizes the list draws: 68 x 90
 * (3 cards' picked one), 27 x 30 (5 rows), 23 x 28 (3 cards' others) - kept
 * as /.a8covers/<folder and name hash>-<file size>.c8; a game without a
 * cover now (or gone), its .c8 deleted. It uses the whole Atari screen
 * buffer (a PNG's 32 KB inflate window): the game list is made again after.
 * At start-up only /.a8covers is listed. (Until 2026-12-19: one COVERS
 * folder at the root, converted at start-up.) The list reads a .c8 when
 * nothing is pressed (a8_menu.cpp), into a small cache in the screen
 * buffer's idle part - no malloc (the heap is HDMI's).
 * TJpgDec (src/tjpgd, ChaN) for JPEG: baseline only, not progressive JPEGs.
 * uzlib (src/uzlib) for PNG: not interlaced ones.
 * TODO: 2600 covers by the ROM's MD5 (PicoCartReader's /covers naming). */
#ifndef A8_COVERS_H
#define A8_COVERS_H

#if defined(PICO_XL) && defined(A8_SD) && defined(A8_HDMI) && defined(A8_UI_FONTS)
#define A8_COVERS 1
#endif

#ifdef A8_COVERS
#include <stdint.h>
#include <stddef.h>

enum { A8_COVER_CARD = 0, A8_COVER_ROW = 1, A8_COVER_SMALL = 2 };   /* 68x90, 27x30, 23x28 */
static const int A8_COVER_W[3] = { 68, 27, 23 };
static const int A8_COVER_H[3] = { 90, 30, 28 };

/* At start-up: the covers made before (/.a8covers listed, nothing else
 * looked at) made known for a8_cover_find. */
void a8_covers_load(void);
/* Settings > Process covers: each game's cover found (the covers folder's
 * listing read once, names matched in short form - case, punctuation and
 * tags in brackets left out) and converted if new or changed, the .c8 of
 * games without one now (or gone) deleted. progress: shown as it goes -
 * total 0: the games being found; pic: the cover just made (68 x 90 RGB332)
 * or nullptr; false: stop (the covers made so far kept). Uses the whole
 * screen buffer: the game list must be made again after. */
void a8_covers_process(bool (*progress)(int done, int total, const char *name, const uint8_t *pic),
                       int count, const char *(*path_of)(int i));   /* (the list's games: their paths) */
/* The cover of the game at `path` shown as `name` (its file name without
 * the extension), or -1. */
int  a8_cover_find(const char *path, const char *name);
/* Cover `id`'s picture at `size` drawn at x, y on the menus' canvas: from
 * the cache (true), else - load false - false; load true: read from the card
 * (the music fed meanwhile) and cached. */
bool a8_cover_draw(int id, int size, int x, int y, bool load);
/* A 68 x 90 picture (a8_covers_process's pic) drawn at x, y, scale times
 * as large. */
void a8_cover_show(const uint8_t *pic, int x, int y, int scale);
/* A console folder ("2600") has images/covers. */
bool a8_covers_folder(const char *top);
/* The covers made before that couldn't be read (progressive JPEGs...). */
int  a8_covers_unreadable(void);
/* The cache emptied (a new game list). */
void a8_covers_forget(void);
#endif
#endif
