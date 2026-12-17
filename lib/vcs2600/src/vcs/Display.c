/*****************************************************************************

   This file is part of Virtual VCS, the Atari 2600 Emulator
   ===================================================

   Copyright 1996 Alex Hornby. For contributions see the file CREDITS.
   Modified 1996 by Daniel Boris
   Modified 2001 by Stuart Russell

   This software is distributed under the terms of the GNU General Public
   License. This is free software with ABSOLUTELY NO WARRANTY.

   See the file COPYING for Details.

   $Id: display.c,v 1.23 1996/03/21 15:52:38 alex Exp $
******************************************************************************/
//This file was modified from its original version for use in PocketVCS
// by Stuart Russell

/*
   Display handling code.
*/

#include <stdio.h>
#include <stdlib.h>
#include "types.h"
#include "btypes.h"
#include "vmachine.h"
#include "address.h"
#include "colours.h"
#include "resource.h"
#include "display.h"
#include "emuapi.h"


int vwidth,vheight,theight;
uint8 * VBuf=0; //[(160)*192+8];
/* Pico2Atari8: VBuf's row-to-row step (bytes) and the rows it has */
int vcs_stride = 320, vcs_rows = 240;
char coltable[256];

/* The refresh skipping counter */
int tv_counter=0;

/* Set up the colormap - original is 24bit!
//------------------------------------------------------------------------------------
// we use a 16 bit color palette (rrrrrggggggbbbbb). This should change based
// on the PDA device (E-125).
//------------------------------------------------------------------------------------*/
static void create_cmap(void)
{
	int i;
	unsigned char red,green,blue;

	/* Initialise parts of the colors array */
	for(i=0; i< 256; i++)
	{
		red  = (unsigned char)((colortable[i] & 0xff0000) >> 16);
		green = (unsigned char)((colortable[i] & 0x00ff00) >> 8);
		blue = (unsigned char)(colortable[i] & 0x0000ff);
    emu_SetPaletteEntry(red,green,blue,i);
	}
}


/* Pico2Atari8: the palette for a PAL game (vcs_host.cpp finds it: 312 lines
   a frame) or back to NTSC. PAL's 16 hues aren't NTSC's: each PAL hue row
   takes the NTSC row nearest its colour (its 8 brightnesses as they are) -
   0, 1, 14, 15 grey; 2 gold, 3 yellow-green, 4 orange, 5 green, 6 red,
   7 cyan-green, 8 magenta, 9 light blue, 10 purple, 11 blue, 12 / 13
   violet-blue. TODO: a measured PAL palette (this is close, not exact). */
void vcs_palette_pal(int pal)
{
	static const unsigned char FROM_NTSC[16] = { 0, 0, 1, 13, 2, 12, 4, 11, 5, 9, 6, 8, 7, 7, 0, 0 };
	int i;
	for (i = 0; i < 256; i++)
	{
		long c = colortable[pal ? (FROM_NTSC[i >> 4] << 4) | (i & 15) : i];
		emu_SetPaletteEntry((unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, i);
	}
}

/* Create the main application shell */
static void create_window()
{
	int i;

	theight = tv_height;
	vheight = tv_height;
	vwidth  = tv_width;
	create_cmap();
	for(i=0; i<256; i++) coltable[i]=1;
	coltable[0]=coltable[1]=coltable[2]=coltable[4]=0;
	coltable[8]=coltable[16]=coltable[32]=coltable[64]=0;
	coltable[128]=0;
}


/* The main initialiser for the X stuff */
int tv_on()
{
   /* Get the basic colors */
	unsigned long m;

  /* Pico2Atari8: no buffer of its own - the host's screen (emu_VideoBuffer:
     the 8-bit core's Screen_atari), each pixel written twice (Raster.c) */
  (void)m;
  VBuf = emu_VideoBuffer(&vcs_stride, &vcs_rows);

	create_window();
	return(1);
}







