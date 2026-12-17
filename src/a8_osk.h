/* a8_osk.h - the on-screen keyboard (layout and cursor; see a8_osk.cpp). */
#ifndef A8_OSK_H
#define A8_OSK_H

#define A8_OSK_ROWS 5           /* at most (the 5200 keypad has 4) */
#define A8_OSK_COLS 10          /* grid columns; a key spans 1 or more */
#define A8_OSK_DRIVE (-100)     /* the DRV "key": disk drive 1 off / on */
#define A8_OSK_GAME  (-101)     /* the gear "key": Game Settings (DRV is there now) */
#define A8_OSK_RESET (-102)     /* RST: the Atari's RESET key (a warm start, once) */
#define A8_OSK_CTRL  (-103)     /* CTRL: held for the next key typed (a8_osk_ctrl) */
/* A 2600 game's keys (A8_VCS: a8_osk.cpp's 2600 layout, vcs_host.cpp): the
 * switches flip on a press; RESET, SELECT and the keypad's keys are typed
 * (held while fire is, as a key - a8_input.key) */
#define A8_OSK_VCS_LDIFF (-104) /* the left difficulty switch, A / B */
#define A8_OSK_VCS_RDIFF (-105) /* the right one */
#define A8_OSK_VCS_COLOR (-106) /* the TV type switch, colour / B&W */
#define A8_OSK_VCS_RESET  0x1000
#define A8_OSK_VCS_SELECT 0x1001
#define A8_OSK_VCS_PAD    0x1010 /* + 0..11: 1-9, *, 0, # (the keypad controller) */

struct A8Key {
    const char *label;
    int code;                   /* AKEY_* */
    int span;                   /* grid columns */
};

bool a8_osk_is_open(void);
void a8_osk_open(void);              /* the 5200 keypad on a 5200 */
void a8_osk_close(void);
void a8_osk_move(int dx, int dy);     /* -1 / 0 / +1, wraps round */
int  a8_osk_key(void);                /* AKEY_* under the cursor */
int  a8_osk_rows(void);               /* rows of the layout open now */
const A8Key *a8_osk_row(int r, int *count);
/* A layout whether open or not (Game Settings' key picker): the
 * keyboard, or the 5200 keypad. */
int  a8_osk_layout_rows(bool keypad);
const A8Key *a8_osk_layout_row(bool keypad, int r, int *count);
void a8_osk_cursor(int *row, int *idx);
/* CTRL: pressed, it holds for the next key typed (then lets go); pressed
 * again, or the keyboard closed, it lets go. */
bool a8_osk_ctrl(void);
void a8_osk_set_ctrl(bool on);
/* The 2600 layout's switch keys show where the switches are now (after one
 * is flipped; a8_osk_open does it too). */
void a8_osk_vcs_labels(void);

#endif
