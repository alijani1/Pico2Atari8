/* vcs2600.h - the Atari 2600 core (lib/vcs2600) as Pico2Atari8 uses it.
 * The host side is src/vcs_host.cpp. */
#ifndef VCS2600_H
#define VCS2600_H

/* What the host's emu_GetPad returns: port 1 (the 2600's left, P0) is
 * JOY2, port 2 JOY1. */
#define MASK_JOY2_RIGHT 0x0001
#define MASK_JOY2_LEFT  0x0002
#define MASK_JOY2_UP    0x0004
#define MASK_JOY2_DOWN  0x0008
#define MASK_JOY2_BTN   0x0010
#define MASK_KEY_USER1  0x0020          /* console RESET */
#define MASK_KEY_USER2  0x0040          /* console SELECT */
#define MASK_KEY_USER3  0x0080          /* COLOR / B&W toggle */
#define MASK_JOY1_RIGHT 0x0100
#define MASK_JOY1_LEFT  0x0200
#define MASK_JOY1_UP    0x0400
#define MASK_JOY1_DOWN  0x0800
#define MASK_JOY1_BTN   0x1000
#define MASK_KEY_USER4  0x2000
#define MASK_OSKB       0x8000

#ifdef __cplusplus
extern "C" {
#endif

void vcs_Init(void);
void vcs_Start(char *filename);
void vcs_Step(void);                    /* one frame */
void vcs_Input(int key);                /* read the pad (emu_GetPad) for the next frame */

int  detect_bank_type(unsigned char *rom, int size);
const char *bank_type_name(int bank);
int  bank_type_code(const char *name);  /* "F8", "F6SC", ...; -1 = none */

void vcs_ClearOverrides(void);
void vcs_ForceBank(int bank_code);
void vcs_ForceControllers(int lcon, int rcon);   /* VCS_STICK / VCS_PADDLE / VCS_KEYPAD, 0 = auto */
void vcs_ForceSwapPaddles(int swap);
void vcs_ForceSwapPorts(int swap);
int  vcs_leftController(void);
int  vcs_rightController(void);
int  vcs_paddlesSwapped(void);
int  vcs_portsSwapped(void);
void vcs_setKeypad(int pad, int keys);

/* (resource.h's values) */
#define VCS_STICK  1
#define VCS_PADDLE 2
#define VCS_KEYPAD 3

/* Options.c: the difficulty switches (1 = B / amateur, 0 = A / pro) and the
 * TV type switch (1 = colour). */
extern int nOptions_P1Diff, nOptions_P2Diff, nOptions_Color;

#ifdef __cplusplus
}
#endif

#endif
