/* emuapi.h - Pico2Atari8: what the 2600 core calls on its host (MCUME's
 * emuapi, cut down to the calls this core makes). Implemented by
 * Pico2Atari8's src/vcs_host.cpp. (Was PicoCartReader's src/emuapi.h.) */
#ifndef EMUAPI_H
#define EMUAPI_H

#include "emucfg.h"

#include "vcs2600.h"                    /* (the emu_GetPad bits) */

#define RGBVAL16(r,g,b)  ( (((r>>3)&0x1f)<<11) | (((g>>2)&0x3f)<<5) | (((b>>3)&0x1f)<<0) )
#define RGB888(r, g, b)  ((r<<16) | (g << 8 ) | b )

#ifdef __cplusplus
extern "C" {
#endif

void  emu_printf(const char *text);
void *emu_Malloc(int size);
unsigned int emu_LoadFile(const char *filepath, void *buf, int size);

void  emu_SetPaletteEntry(unsigned char r, unsigned char g, unsigned char b, int index);
void  emu_DrawScreenPal16(unsigned char *VBuf, int width, int height, int stride);
void  emu_DrawVsync(void);

int   emu_GetPad(void);
void  emu_ReadAllPaddles(int vals[4]);     /* 0..2000 each: the RC time (2000 = none) */
int   emu_ReadI2CKeyboard(void);
void  emu_KeyboardOnUp(int keymodifer, int key);
void  emu_KeyboardOnDown(int keymodifer, int key);

void  emu_sndInit(void);
void  emu_sndPlaySound(int chan, int volume, int freq);

/* Pico2Atari8: where the picture goes (Display.c, Raster.c): row 0's first
 * pixel, the bytes from one row to the next, and the rows there are. */
unsigned char *emu_VideoBuffer(int *stride, int *rows);

#ifdef __cplusplus
}
#endif

#endif
