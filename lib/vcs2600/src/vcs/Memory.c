/*****************************************************************************

   This file is part of x2600, the Atari 2600 Emulator
   ===================================================
   
   Copyright 1996 Alex Hornby. For contributions see the file CREDITS.

   This software is distributed under the terms of the GNU General Public
   License. This is free software with ABSOLUTELY NO WARRANTY.
   
   See the file COPYING for Details.
   
   $Id: memory.c,v 2.23 1997/04/06 02:19:12 ahornby Exp $
******************************************************************************/
//This file was modified from its original version for use in PocketVCS
// by Stuart Russell

/* 
 * Holds the memory access routines to both memory and memory mapped
 * i/o, hence memory.c
 *
 * Uses GNU C extensions.
 */

#include <stdio.h>
#include "types.h"
#include "address.h"
#include "vmachine.h"
#include "display.h"
#include "raster.h"
#include "tiasound.h"
#include "collision.h"
#include "col_mask.h"
#include "options.h"
#include "keyboard.h"
#include "sound.h"
#include "resource.h"
extern int vcs_portsSwapped(void);   /* Vcsemu.c: DB SwapPorts */


extern CLOCK clkcount;
extern CLOCK clk;
extern int beamadj;
extern void pl_resp_strobe (int num, int x);
extern void pl_nusize_strobe (int num, int nusize);
//extern keyboard_keypad();
extern keytrig();
extern keyjoy();
extern keycons();
extern int nOptions_Landscape;
extern int nOptions_SoundOn;

/* Forward decl — undecRead may need to route split-window banks through here */
BYTE bank_switch_read (ADDRESS a);


/* Undecoded Read, for executable code etc. */
/* a: address to read */
/* returns: byte at address a */
VCS_RAM BYTE
undecRead (ADDRESS a)
{
  if (a & 0x1000) {
    /* E7 and 3F split $1000-$1FFF; theRom is only a 4K contiguous window,
       so opcode fetch must go through the bank handler. Everything else
       lives inside theRom. */
    if (base_opts.bank == 6 || base_opts.bank == 9)
      return bank_switch_read(a);
    return theRom[a & 0xfff];
  }
  else
    return theRam[a & 0x7f];
}


/* ================== E7 (M-Network 16K + 2K RAM) helpers ================== */
/* Window layout:
 *   $1000-$13FF (1K):   ROM bank (banks 0-6) OR RAM read (bank 7)
 *   $1400-$17FF (1K):   ROM bank OR RAM write mirror
 *   $1800-$18FF (256B): 256B RAM write (of 4 selectable RAM pages)
 *   $1900-$19FF (256B): 256B RAM read (mirror of $1800)
 *   $1A00-$1FFF (1.5K): fixed to last 1.5K of bank 7
 * Hotspots (read or write):
 *   $1FE0-$1FE6: lower window = ROM bank 0..6
 *   $1FE7:       lower window = 1K RAM
 *   $1FE8-$1FEB: upper 256B RAM page = 0..3
 * cartRam layout for E7:
 *   [0x000..0x3FF] = 1K "lower" RAM
 *   [0x400..0x7FF] = 4 x 256B RAM pages
 */
static int e7_lowerBank = 0;       /* 0..6 = ROM banks, 7 = RAM */
static int e7_upperRamBank = 0;    /* 0..3 */

VCS_RAM __inline static void e7_hotspot(ADDRESS a) {
  if (a >= 0xfe0 && a <= 0xfe6)      e7_lowerBank = a & 0x07;
  else if (a == 0xfe7)               e7_lowerBank = 7;
  else if (a >= 0xfe8 && a <= 0xfeb) e7_upperRamBank = a & 0x03;
}

__inline static void e7_write(ADDRESS a, BYTE b) {
  e7_hotspot(a);
  /* $1400-$17FF: RAM write (only meaningful when lower=RAM) */
  if (a >= 0x400 && a < 0x800 && e7_lowerBank == 7) {
    cartRam[a & 0x3ff] = b;
  }
  /* $1800-$18FF: 256B RAM write to selected page */
  else if (a >= 0x800 && a < 0x900) {
    cartRam[0x400 + (e7_upperRamBank << 8) + (a & 0xff)] = b;
  }
}

__inline static BYTE e7_read(ADDRESS a) {
  BYTE res;
  e7_hotspot(a);
  if (a < 0x400) {
    /* $1000-$13FF: ROM bank OR RAM read */
    if (e7_lowerBank == 7) res = cartRam[a & 0x3ff];
    else                   res = theCart[(e7_lowerBank << 11) + a];
  }
  else if (a < 0x800) {
    /* $1400-$17FF: ROM bank OR RAM (mirror) */
    if (e7_lowerBank == 7) res = cartRam[a & 0x3ff];
    else                   res = theCart[(e7_lowerBank << 11) + a];
  }
  else if (a < 0x900) {
    /* $1800-$18FF: 256B RAM write region — reads generally undefined,
       return same page for safety */
    res = cartRam[0x400 + (e7_upperRamBank << 8) + (a & 0xff)];
  }
  else if (a < 0xa00) {
    /* $1900-$19FF: 256B RAM read (mirror of selected page) */
    res = cartRam[0x400 + (e7_upperRamBank << 8) + (a & 0xff)];
  }
  else {
    /* $1A00-$1FFF: fixed to last bank (bank 7, offset 0x3800).
       a is 0xA00-0xFFF; offset within the 2K bank = a & 0x7FF. */
    res = theCart[(7 << 11) + (a & 0x7ff)];
  }
  return res;
}

/* ================== 3F (Tigervision) state ================== */
static int tv_bank = 0;   /* which 2K bank is at $1000-$17FF */

/* Called from decWrite when a TIA-range write also hits $003F. */
VCS_RAM __inline void tv3f_bank_write(BYTE b) {
  int nbanks = rom_size >> 11;   /* 2K per bank */
  if (nbanks > 0) tv_bank = b & (nbanks - 1);
}

VCS_RAM __inline void
bank_switch_write (ADDRESS a, BYTE b)
{
  a&=0xfff;
  switch (base_opts.bank)
    {

    case 1:
      /* Atari 8k F8 */
      switch (a)
	{
	case 0xff8:
	  theRom = &theCart[0];
	  break;
	case 0xff9:
	  theRom = &theCart[4096];
	  break;
	}
      break;

    case 11:
      /* Atari 8k + SuperChip RAM F8SC: F8 banking, 128 B RAM written at
         $1000-$107F and read at $1080-$10FF (Joust, Kangaroo, ...). */
      if (a < 0x80)
	cartRam[a & 0x7f] = b;
      else if (a == 0xff8)
	theRom = &theCart[0];
      else if (a == 0xff9)
	theRom = &theCart[4096];
      break;

    case 2:
      /* Atari 16k F6 */
      switch (a)
	{
	case 0xff6:
	  theRom = &theCart[0];
	  break;
	case 0xff7:
	  theRom = &theCart[4096];
	  break;
	case 0xff8:
	  theRom = &theCart[8192];
	  break;
	case 0xff9:
	  theRom = &theCart[12288];
	  break;
	}
      break;

    case 3:
      /* Parker Brothers 8k E0 */
      {
	ADDRESS a1;
	if (a > 0xfdf && a < 0xfe8) 
	  {
	    a1=(a&0x07)<<10;
	    memcpy(&cartScratch[0],&theCart[a1],0x400);
	  }
	else if (a > 0xfe7 && a < 0xff0) 
	  {
	    a1=(a&0x07)<<10;
	    memcpy(&cartScratch[0x400],&theCart[a1],0x400);
	  } 
	else if (a > 0xfef && a < 0xff8) 
	  {
	    a1=(a&0x07)<<10;
	    memcpy(&cartScratch[0x800],&theCart[a1],0x400);
	  }
      }
      break;

    case 4:
      /* CBS Ram Plus FA */
      if (a < 0x100) 
	cartRam[a & 0xff]=b;
      else
	{	  
	  switch (a)
	    {
	    case 0xff8:
	      theRom = &theCart[0];
	      break;
	    case 0xff9:
	      theRom = &theCart[4096];
	      break;
	    case 0xffa:
	      theRom = &theCart[8192];
	      break;
	    }
	}
      break;

    case 5:
      /* Atari 16k + super chip ram F6SC */
      if (a < 0x80)
	cartRam[a & 0x7f] = b;
      else
	{
	  switch (a)
	    {
	    case 0xff6:
	      theRom = &theCart[0];
	      break;
	    case 0xff7:
	      theRom = &theCart[4096];
	      break;
	    case 0xff8:
	      theRom = &theCart[8192];
	      break;
	    case 0xff9:
	      theRom = &theCart[12288];
	      break;
	    }
	}
      break;

    case 6:
      /* M-Network E7 - handled below via e7_write() */
      e7_write(a, b);
      break;

    case 7:
      /* Atari 32k F4 - 8 banks x 4K at $1FF4-$1FFB */
      if (a >= 0xff4 && a <= 0xffb)
        theRom = &theCart[(a - 0xff4) << 12];
      break;

    case 8:
      /* Atari 32k F4SC - F4 + 128B SuperChip RAM at $1000-$107F/$1080-$10FF */
      if (a < 0x80)
        cartRam[a & 0x7f] = b;
      else if (a >= 0xff4 && a <= 0xffb)
        theRom = &theCart[(a - 0xff4) << 12];
      break;

    case 9:
      /* Tigervision 3F - bank sel comes via decWrite hooking $003F,
         not via ROM-space write. Nothing to do here. */
      break;
    }
}

VCS_RAM __inline BYTE
bank_switch_read (ADDRESS a)
{
  BYTE res;

  a&=0xfff;
  switch (base_opts.bank)
    {
    case 1:
      /* Atari 8k F8 */
      switch (a)
	{
	case 0xff8:
	  theRom = &theCart[0];
	  break;
	case 0xff9:
	  theRom = &theCart[4096];
	  break;
	}
      res=theRom[a];
      break;

    case 11:
      /* Atari 8k + SuperChip RAM F8SC — see bank_switch_write */
      if (a > 0x7f && a < 0x100)
	res = cartRam[a & 0x7f];
      else
	{
	  if (a == 0xff8)      theRom = &theCart[0];
	  else if (a == 0xff9) theRom = &theCart[4096];
	  res = theRom[a];
	}
      break;

    case 2:
      /* Atari 16k F6 */
      switch (a)
	{
	case 0xff6:
	  theRom = &theCart[0];
	  break;
	case 0xff7:
	  theRom = &theCart[4096];
	  break;
	case 0xff8:
	  theRom = &theCart[8192];
	  break;
	case 0xff9:
	  theRom = &theCart[12288];
	  break;
	}
      res=theRom[a];
      break;

    case 3:
      /* Parker Brothers 8k E0 */
      /* Parker Brothers 8k E0 */
      {
	ADDRESS a1;
	if (a > 0xfdf && a < 0xfe8) 
	  {
	    a1=(a&0x07)<<10;
	    memcpy(&cartScratch[0],&theCart[a1],0x400);
	  }
	else if (a > 0xfe7 && a < 0xff0) 
	  {
	    a1=(a&0x07)<<10;
	    memcpy(&cartScratch[0x400],&theCart[a1],0x400);
	  } 
	else if (a > 0xfef && a < 0xff8) 
	  {
	    a1=(a&0x07)<<10;
	    memcpy(&cartScratch[0x800],&theCart[a1],0x400);
	  }
      }
      res=theRom[a];
      break;

    case 4:
      /* CBS Ram Plus FA */
      if (a > 0xff && a < 0x200) 
	  res=cartRam[a & 0xff];
      else
	{	  
	  switch (a)
	    {
	    case 0xff8:
	      theRom = &theCart[0];
	      break;
	    case 0xff9:
	      theRom = &theCart[4096];
	      break;
	    case 0xffa:
	      theRom = &theCart[8192];
	      break;
	    }
	  res=theRom[a];
	}
      break;

    case 5:
      /* Atari 16k + super chip ram F6SC */
      if (a > 0x7f && a < 0x100)
	res=cartRam[a & 0x7f];
      else
	{
	  switch (a)
	    {
	    case 0xff6:
	      theRom = &theCart[0];
	      break;
	    case 0xff7:
	      theRom = &theCart[4096];
	      break;
	    case 0xff8:
	      theRom = &theCart[8192];
	      break;
	    case 0xff9:
	      theRom = &theCart[12288];
	      break;
	    }
	  res=theRom[a];
	}
      break;

    case 6:
      /* M-Network E7 */
      res = e7_read(a);
      break;

    case 7:
      /* Atari 32k F4 */
      if (a >= 0xff4 && a <= 0xffb)
        theRom = &theCart[(a - 0xff4) << 12];
      res = theRom[a];
      break;

    case 8:
      /* Atari 32k F4SC: SC RAM read at $1080-$10FF (cartRam 0..0x7F) */
      if (a >= 0x80 && a < 0x100) {
        res = cartRam[a & 0x7f];
      } else {
        if (a >= 0xff4 && a <= 0xffb)
          theRom = &theCart[(a - 0xff4) << 12];
        res = theRom[a];
      }
      break;

    case 9:
      /* Tigervision 3F: $1000-$17FF = tv_bank (2K), $1800-$1FFF = last 2K.
         For 8K rom_size, last-2K offset = 6144. */
      if (a < 0x800)
        res = theCart[(tv_bank << 11) + a];
      else
        res = theCart[(rom_size - 2048) + (a - 0x800)];
      break;

    default:
      res=theRom[a];
      break;
    }
  return res;
}


/* Decoded write to memory */
/* a: address written to */
/* b: byte value written */
VCS_RAM void
decWrite (ADDRESS a, BYTE b)
{
  int i;

  /* Tigervision 3F: a write to $00-$3F selects a bank. This write also
     hits TIA (address is in TIA-mirror range), so we fall through. */
  if (base_opts.bank == 9 && (a & 0x1fff) <= 0x3f)
    tv3f_bank_write(b);   /* $00-$3F all select a bank (as in Stella) */

  /* A Write to the ROM area */
  if (a & 0x1000)
    {
      bank_switch_write (a,b);
    }
  /* A Write to the RAM area in Page 0 and 1 */
  else if ((a & 0x280) == 0x80)
    {
      theRam[a & 0x7f] = b;
    }
  /* TIA */
  else if (!(a & 0x80))
    {
      /* TIA decodes only A0-A5, so $40-$7F mirror $00-$3F. Tigervision
         3F games (Miner 2049er) write the TIA through $40-$7F because
         their cart treats any write to $00-$3F as a bank switch. */
      switch (a & 0x3f)
	{
	case VSYNC:
	  if (b & 0x02)
	    {
	      /* Start vertical sync */
	      vbeam_state = VSYNCSTATE;
	    }
	  break;
	case VBLANK:
	  do_vblank (b);
	  /* Ground paddle pots */
	  if (b & 0x80)
	    {
	      /* All four paddle inputs grounded → INPT0..3 = 0 */
	      tiaRead[INPT0] = 0x00;
	      tiaRead[INPT1] = 0x00;
	      tiaRead[INPT2] = 0x00;
	      tiaRead[INPT3] = 0x00;
	    }
	  else
	    {
	      /* Reverted to the original behavior: reset paddle[].pos on
	         EVERY VBLANK write where bit 7 = 0, not just on the true
	         ground→release transition. The transition guard was hiding
	         a legitimate resync signal on Breakout — user was seeing
	         the jump because sprite polls after the missed reset ran
	         against a stale pos and val comparison. */
	      tiaRead[INPT0] = 0x80;
	      tiaRead[INPT1] = 0x80;
	      tiaRead[INPT2] = 0x80;
	      tiaRead[INPT3] = 0x80;
	      /* Read all four paddles in one parallel pass; emu_ReadAllPaddles
	         always returns 0..1000 regardless of internal hardware tuning.
	         Map into the game's paddle poll window — measured on Breakout:
	         sprite hits left edge at ~1800 CPU cycles, right edge at
	         ~2750 cycles — ~950-cycle window. Axis inverted so clockwise
	         physical rotation → sprite RIGHT (real Atari convention). */
	      /* Pico2Atari8: the pots' charge (paddle[].pos) restarts only where
	         the dump is let go - bit 7 from 1 to 0, as on the TIA, where a
	         write that leaves it 0 changes nothing. Restarted at every such
	         write, a game writing VBLANK again in a frame (Kaboom! in play)
	         moved its paddles with the cycles its game and sound code took
	         before that write: a paddle held still bobbed with the sound
	         (bench 2026-12-16; the 5200 core's Kaboom! still). A game that
	         never dumps: restarted once two frames have gone by, as before.
	         (The comment below: the guard was tried and reverted for
	         Breakout - TODO: check Breakout's paddle with this one.) */
	      extern CLOCK pad_clk;
	      extern unsigned vcs_pad_rewrites;
	      static CLOCK pad_released_at;
	      const int pad_release = (tiaWrite[VBLANK] & 0x80) || (CLOCK)(pad_clk - pad_released_at) > 2 * 19912;
	      if (!pad_release) vcs_pad_rewrites++;
	      else pad_released_at = pad_clk;
	      if (pad_release && (base_opts.lcon == PADDLE || base_opts.rcon == PADDLE)) {
	        int pvals[4];
	        emu_ReadAllPaddles(pvals);
	        if (vcs_portsSwapped()) {     /* DB SwapPorts: exchange the port pairs */
	          int t;
	          t = pvals[0]; pvals[0] = pvals[2]; pvals[2] = t;
	          t = pvals[1]; pvals[1] = pvals[3]; pvals[3] = t;
	        }
	        /* Wide range covering multiple games' poll windows.
	           MIN is set well before any game's first polling sample so
	           the fast-charge end of paddle rotation registers as "at
	           the very start" for every game — otherwise the first N %
	           of rotation is inside our MIN offset and games with
	           earlier windows (Kaboom) never see it.
	           MAX kept high so slow-charge extreme still reaches the
	           far end of Breakout's window. */
	        // No single MIN/MAX fits every paddle game (each has its own
	        // TIA poll window). Wide range so Kaboom works; per-game
	        // tuning would need a per-cart preset — TODO.
	        /* Breakout-tuned to the REAL poll window we see now that
	             paddle timing uses monotonic pad_clk (no hsync fixup):
	             game polls INPT from elapsed 1086 to elapsed 8548 (span
	             7462 cycles, 88 iterations). Our val range must cover
	             that whole span to get full sprite range. Before the
	             pad_clk fix, hsync fixup was moving clk backwards ~66
	             times per frame during the poll, compressing the
	             apparent window to just 1734..2691. That's why the
	             sprite only reached ~80%.
	           TODO: per-game tuning — Kaboom's window is different. */
	        /* Kaboom-tuned from live [PadTrace] telemetry:
	             game does 122 polls per frame, ~46 cyc apart, spanning
	             elapsed 2593..10146. Setting MIN/MAX to that range maps
	             full paddle rotation to iter 1..122 = 0%..100% sprite.
	           TODO: Breakout uses different poll count/spacing. */
	        const int PADDLE_MIN_CYCLES = 2593;
	        const int PADDLE_MAX_CYCLES = 10146;
	        const int PADDLE_SPAN       = PADDLE_MAX_CYCLES - PADDLE_MIN_CYCLES;
	        const int VAL_NUM = 10;
	        const int VAL_DEN = 10;
#ifdef PADDLE_DEBUG
	        /* Snapshot instrumentation counters from the PREVIOUS frame
	           BEFORE we reset them below, so the telemetry block sees
	           what the game actually did last frame. */
	        extern unsigned pad_polls[4];
	        extern unsigned pad_firstFlipAt[4];
	        extern unsigned pad_lastFlipAt[4];
	        extern unsigned pad_flipCount[4];
	        extern unsigned pad_lastPollAt[4];
	        extern unsigned pad_firstPollAt[4];
	        extern unsigned pad_maxPollAt[4];
	        extern unsigned pad_backwards[4];
	        extern unsigned pad_trace_elapsed[16];
	        extern unsigned char pad_trace_flipped[16];
	        extern unsigned pad_trace_n;
	        static unsigned last_polls[4], last_firstFlipAt[4], last_lastFlipAt[4], last_flipCount[4];
	        static unsigned last_lastPollAt[4], last_firstPollAt[4];
	        static unsigned last_maxPollAt[4], last_backwards[4];
	        static unsigned last_trace_elapsed[16];
	        static unsigned char last_trace_flipped[16];
	        static unsigned last_trace_n;
	        for (int p = 0; p < 4; p++) {
	          last_polls[p]        = pad_polls[p];
	          last_firstFlipAt[p]  = pad_firstFlipAt[p];
	          last_lastFlipAt[p]   = pad_lastFlipAt[p];
	          last_flipCount[p]    = pad_flipCount[p];
	          last_lastPollAt[p]   = pad_lastPollAt[p];
	          last_firstPollAt[p]  = pad_firstPollAt[p];
	          last_maxPollAt[p]    = pad_maxPollAt[p];
	          last_backwards[p]    = pad_backwards[p];
	          pad_polls[p]         = 0;
	          pad_firstFlipAt[p]   = 0;
	          pad_lastFlipAt[p]    = 0;
	          pad_flipCount[p]     = 0;
	          pad_lastPollAt[p]    = 0;
	          pad_firstPollAt[p]   = 0;
	          pad_maxPollAt[p]     = 0;
	          pad_backwards[p]     = 0;
	        }
	        last_trace_n = pad_trace_n;
	        for (unsigned i = 0; i < pad_trace_n && i < 16; i++) {
	          last_trace_elapsed[i] = pad_trace_elapsed[i];
	          last_trace_flipped[i] = pad_trace_flipped[i];
	        }
	        pad_trace_n = 0;
	        /* Instrument: count pos-resets per frame. Should be 1 for a
	           clean single-poll game; >1 means VBLANK cycles multiple
	           times per frame, which would sabotage the poll timing. */
	        {
	          extern unsigned pad_posResets;
	          pad_posResets++;
	        }
#endif /* PADDLE_DEBUG */
	        {
	          extern CLOCK pad_clk;
	          for (int p = 0; p < 4; p++) {
	            /* No inversion: with INPTx polarity fixed (Vmachine.c do_paddle),
	               clockwise = longer RC = later "charged" = sprite RIGHT. */
	            int raw = pvals[p];
	            if (raw < 0) raw = 0;
	            if (raw > 2000) raw = 2000;
	            /* Learn this game's scan window from the polls it made last
	               frame (see pad_win_* in Vmachine.c); expand-only. */
	            if (pad_frame_first[p]) {
	              unsigned f = pad_frame_first[p], l = pad_frame_last[p];
	              if (!pad_win_lo[p] || f < pad_win_lo[p]) pad_win_lo[p] = f;
	              if (l > pad_win_hi[p]) pad_win_hi[p] = l;
	            }
	            pad_frame_first[p] = pad_frame_last[p] = 0;
	            paddle[p].pos = (int)pad_clk;   /* monotonic: no hsync fixup */
	            if (pad_win_hi[p] > pad_win_lo[p] + 500) {
	              /* Full knob range across the game's own window. */
	              unsigned span = pad_win_hi[p] - pad_win_lo[p];
	              paddle[p].val = (int)(pad_win_lo[p] + ((unsigned)raw * span) / 2000);
	            } else {
	              /* Until the game has polled: fixed default window. */
	              int scaledSpan = (raw * PADDLE_SPAN * VAL_NUM) / (2000 * VAL_DEN);
	              paddle[p].val = PADDLE_MIN_CYCLES + scaledSpan;
	            }
	          }
	        }
#ifdef PADDLE_DEBUG
	        /* Cycle-value telemetry every ~2s: shows what the emulator
	           is actually feeding the game (paddle[].val = target CPU
	           cycles for INPT to flip). User can correlate with sprite
	           position to diagnose paddle mapping. */
	        {
	          extern unsigned long millis(void);
	          extern void emu_debugPaddleCycles(int, int, int, int);
	          extern void emu_debugPaddlePolls(unsigned polls, unsigned firstFlipAt, unsigned flipCount);
	          static unsigned long lastCyclesMs = 0;
	          unsigned long now = millis();
	          if (now - lastCyclesMs >= 2000) {
	            unsigned long deltaMs = now - lastCyclesMs;
	            lastCyclesMs = now;
	            emu_debugPaddleCycles(pvals[0], paddle[0].val,
	                                  pvals[1], paddle[1].val);
	            emu_debugPaddlePolls(last_polls[0], last_firstFlipAt[0], last_flipCount[0]);
	            {
	              extern void emu_debugPaddleFlipRange(unsigned firstFlipAt, unsigned lastFlipAt, unsigned flipCount);
	              extern void emu_debugPaddleTrace(const unsigned *el, const unsigned char *fl, unsigned n);
	              emu_debugPaddleFlipRange(last_firstFlipAt[0], last_lastFlipAt[0], last_flipCount[0]);
	              emu_debugPaddleTrace(last_trace_elapsed, last_trace_flipped, last_trace_n);
	            }
	            {
	              extern void emu_debugPaddleWindow(unsigned firstPollAt, unsigned lastPollAt, unsigned maxPollAt, unsigned backwards);
	              extern void emu_debugPaddleFrames(unsigned resets, unsigned deltaMs);
	              extern unsigned pad_posResets;
	              emu_debugPaddleWindow(last_firstPollAt[0], last_lastPollAt[0],
	                                    last_maxPollAt[0], last_backwards[0]);
	              emu_debugPaddleFrames(pad_posResets, (unsigned)deltaMs);
	              pad_posResets = 0;
	              {
	                extern CLOCK pad_clk;
	                extern void emu_debugPadClk(unsigned padclk, unsigned clkv);
	                emu_debugPadClk((unsigned)pad_clk, (unsigned)clk);
	              }
	            }
	          }
	        }
#endif /* PADDLE_DEBUG */
	      }
	    }
	  /* Fire-button latch: turning it ON (bit 6 0->1) resets INPT4/5 to
	     "not pressed"; keytrig() then latches a press low until it is
	     turned off. (Was inverted: only reset when already on.) */
	  if ((b & 0x40) && !(tiaWrite[VBLANK] & 0x40))
	    {
	      tiaRead[INPT4] = 0x80;
	      tiaRead[INPT5] = 0x80;
	    }
	  tiaWrite[VBLANK] = b;
	  break;
	case WSYNC:
	  /* Skip to HSYNC pulse */
	  do_hsync ();
	  break;
	case RSYNC:
	  /* used in chip testing */
	  //dbg_message(DBG_LOTS,"ARGHH an undocumented RSYNC!\n");
	  break;
	case NUSIZ0:
	  /*
	     printf("P0 nusize: ebeamx=%d, ebeamy=%d, nusize=%02x\n",
	     ebeamx, ebeamy, (int)b);
	   */
	  pl[0].nusize = b & 0x07;
	  pl_nusize_strobe (0, b & 0x07);
	  ml[0].width = (b & 0x30) >> 4;
	  break;
	case NUSIZ1:
	  /*
	     printf("P1 nusize: ebeamx=%d, ebeamy=%d, nusize=%02x\n",
	     ebeamx, ebeamy, (int)b);
	   */
	  pl[1].nusize = b & 0x07;
	  pl_nusize_strobe (1, b & 0x07);
	  ml[1].width = (b & 0x30) >> 4;
	  break;
	case COLUP0:
	  do_unified_change (0, b);
	  break;
	case COLUP1:
	  do_unified_change (1, b);
	  break;
	case COLUPF:
	  do_unified_change (2, b);
	  break;
	case COLUBK:
	  /*printf("BKcolour = %d, line=%d\n", (int)(b>>1), ebeamy); */
	  do_unified_change (3, b);
	  break;
	case CTRLPF:
	  tiaWrite[CTRLPF] = b & 0x37;	/* Bitmask 00110111 */
	  do_pfraster_change (0, 3, b & 0x01);	/* Reflection */
	  
	  /* Normal/Alternate priority */
	  do_unified_change(4, (b & 0x04));
	  
	  /* Scores/Not scores */
	  do_unified_change(5, (b & 0x02));

	  break;
	case REFP0:
	  pl[0].reflect = (b & 0x08) >> 3;
	  break;
	case REFP1:
	  pl[1].reflect = (b & 0x08) >> 3;
	  break;
	case PF0:
	  do_pfraster_change (0, 0, b & 0xf0);
	  break;
	case PF1:
	  do_pfraster_change (0, 1, b);
	  break;
	case PF2:
	  do_pfraster_change (0, 2, b);
	  break;
	case RESP0:
	  /* Ghost in pacman!
	     if(beamadj == 0) {
	     printf("RESP0: ebeamx=%d, ebeamy=%d\n",
	     ebeamx, ebeamy); 
	     show();
	     } */
	  pl_resp_strobe (0, ebeamx + beamadj);   /* mid-line multi-RESP copies */
	  pl[0].x = ebeamx + beamadj;
	  /* As per page 20 Stella Programmers Guide */
	  if (pl[0].x < 0)
	    pl[0].x = 0;
	  break;
	case RESP1:
	  /*if(beamadj == 0) {
	     printf("RESP1: ebeamx=%d, ebeamy=%d\n",
	     ebeamx, ebeamy);
	     show(); 
	     } */
	  pl_resp_strobe (1, ebeamx + beamadj);   /* mid-line multi-RESP copies */
	  pl[1].x = ebeamx + beamadj;
	  /* As per page 20 Stella Programmers Guide */
	  if (pl[1].x < 0)
	    pl[1].x = 0;
	  break;
	case RESM0:
	  ml[0].x = ebeamx + beamadj;
	  /* As per page 20 Stella Programmers Guide */
	  if (ml[0].x < 0)
	    ml[0].x = 0;
	  break;
	case RESM1:
	  ml[1].x = ebeamx + beamadj;
	  /* As per page 20 Stella Programmers Guide */
	  if (ml[1].x < 0)
	    ml[1].x = 0;
	  break;
	case RESBL:
	  ml[2].x = ebeamx + beamadj;
	  /* As per page 20 Stella Programmers Guide */
	  if (ml[2].x < 0)
	    ml[2].x = 0;
	  break;
	case AUDC0:
  	  if (nOptions_SoundOn)		  Update_tia_sound(AUDC0,b & 0x0f);
	  break;
	case AUDC1:
  	  if (nOptions_SoundOn) 	  Update_tia_sound(AUDC1,b & 0x0f);
	  break;
	case AUDF0:
  	  if (nOptions_SoundOn) 	  Update_tia_sound(AUDF0,b & 0x1f);
	  break;
	case AUDF1:
  	  if (nOptions_SoundOn) 	  Update_tia_sound(AUDF1,b & 0x1f);
	  break;
	case AUDV0:
  	  if (nOptions_SoundOn) 	  Update_tia_sound(AUDV0 ,  b & 0x0f);
	  break;
	case AUDV1:
  	  if (nOptions_SoundOn) 	  Update_tia_sound(AUDV1 ,  b & 0x0f);
	  break;
	case GRP0:
	  do_plraster_change (0, 0, b);
	  do_plraster_change (1, 1, b);
	  break;
	case GRP1:
	  do_plraster_change (1, 0, b);
	  do_plraster_change (0, 1, b);
	  ml[2].vdel = ml[2].enabled;
	  break;
	case ENAM0:
	  ml[0].enabled = b & 0x02;
	  if (tiaWrite[RESMP0])
	    ml[0].enabled = 0;
	  break;
	case ENAM1:
	  ml[1].enabled = b & 0x02;
	  if (tiaWrite[RESMP1])
	    ml[1].enabled = 0;
	  break;
	case ENABL:
	  ml[2].enabled = b & 0x02;
	  break;
	case HMP0:
	  pl[0].hmm = (b >> 4);
	  break;
	case HMP1:
	  pl[1].hmm = (b >> 4);
	  break;
	case HMM0:
	  ml[0].hmm = (b >> 4);
	  break;
	case HMM1:
	  ml[1].hmm = (b >> 4);
	  break;
	case HMBL:
	  ml[2].hmm = (b >> 4);
	  break;
	case VDELP0:
	  pl[0].vdel_flag = b & 0x01;
	  break;
	case VDELP1:
	  pl[1].vdel_flag = b & 0x01;
	  break;
	case VDELBL:
	  ml[2].vdel_flag = b & 0x01;
	  break;
	case RESMP0:
	  tiaWrite[RESMP0] = b & 0x02;
	  if (b & 0x02)
	    {
	      ml[0].x = pl[0].x + 4;
	      ml[0].enabled = 0;
	    }
	  break;
	case RESMP1:
	  tiaWrite[RESMP1] = b & 0x02;
	  if (b & 0x02)
	    {
	      ml[1].x = pl[1].x + 4;
	      ml[1].enabled = 0;
	    }
	  break;
	case HMOVE:
	  /* Player 0 */
	  if (pl[0].hmm & 0x08)
	    pl[0].x += ((pl[0].hmm ^ 0x0f) + 1);
	  else
	    pl[0].x -= pl[0].hmm;
	  if (pl[0].x > 160)
	    pl[0].x = -68;
	  else if (pl[0].x < -68)
	    pl[0].x = 160;

	  /* Player 2 */
	  if (pl[1].hmm & 0x08)
	    pl[1].x += ((pl[1].hmm ^ 0x0f) + 1);
	  else
	    pl[1].x -= pl[1].hmm;
	  if (pl[1].x > 160)
	    pl[1].x = -68;
	  else if (pl[1].x < -68)
	    pl[1].x = 160;

	  /* Missiles */
	  for (i = 0; i < 3; i++)
	    {
	      if (ml[i].hmm & 0x08)
		ml[i].x += ((ml[i].hmm ^ 0x0f) + 1);
	      else
		ml[i].x -= ml[i].hmm;
	      if (ml[i].x > 160)
		ml[i].x = -68;
	      else if (ml[i].x < -68)
		ml[i].x = 160;
	    }
	  break;
	case HMCLR:
	  pl[0].hmm = 0;
	  pl[1].hmm = 0;
	  for (i = 0; i < 3; i++)
	    ml[i].hmm = 0;
	  break;
	case CXCLR:
	  col_state=0;
	  break;
	}
    }
  else
    {
      /* 6532 RIOT address decode, as on real hardware (and Stella's
         M6532): only A0-A2 and A4 select a register, so every register
         also answers at mirror addresses (e.g. SWCHA at $288/$290/$2A0,
         timer writes at $29C). Several games use those mirrors (Threshold,
         Jawbreaker, Vanguard...); without this they hit `default` and the
         joystick / timer never respond. Normalize to the canonical
         address before the switch:
           A2=0        -> I/O port register  $280 + (A1,A0)
           A2=1, A4=1  -> timer write        $294 + (A1,A0)
           A2=1, A4=0  -> edge-detect control (unchanged; not emulated) */
      if (!(a & 0x04))      a = SWCHA | (a & 0x03);
      else if (a & 0x10)    a = TIM1T | (a & 0x03);
      switch (a & 0x2ff)
	{
	  /* RIOT I/O ports */
	case SWCHA:
	  riotWrite[SWCHA] = b;
	  break;
	case SWACNT:
	  riotWrite[SWACNT] = b;
	  break;
	case SWCHB:
	case SWBCNT:
	  /* Do nothing */
	  break;

	  /* Timer ports */
	case TIM1T:
	  set_timer (0, b, clkcount);
	  break;
	case TIM8T:
	  set_timer (3, b, clkcount);
	  break;
	case TIM64T:
	  set_timer (6, b, clkcount);
	  break;
	case T1024T:
	  set_timer (10, b, clkcount);
	  break;
	default:
	  //printf ("Unknown write %x\n", a);
	  //show ();
	  break;
	}
    }
}


/* Decoded read from memory */
/* a: address to read */
/* returns: byte value from address a */
VCS_RAM BYTE
decRead (ADDRESS a)
{
  BYTE res = 65;

  if (a & 0x1000)
    {
      a = a & 0xfff;
      if (base_opts.bank != 0)
	res= bank_switch_read (a);
      else
	res = theRom[a];
    }
  else if ((a & 0x280) == 0x80)
    {
      res = theRam[a & 0x7f];
    }
  else if (!(a & 0x80))
    {
      switch (a & 0x0f)
	{
	  /* TIA */
	case CXM0P:
	  res = (col_state & CXM0P_MASK) << 6;
	  break;
	case CXM1P:
	  res = (col_state & CXM1P_MASK) << 4;
	  break;
	case CXP0FB:
	  res = (col_state & CXP0FB_MASK) << 2;
	  break;
	case CXP1FB:
	  res = (col_state & CXP1FB_MASK);
	  break;
	case CXM0FB:
	  res = (col_state & CXM0FB_MASK) >> 2;
	  break;
	case CXM1FB:
	  res = (col_state & CXM1FB_MASK) >> 4;
	  break;
	case CXBLPF:
	  res = (col_state & CXBLPF_MASK) >> 5;
	  break;
	case CXPPMM:
	  res = (col_state & CXPPMM_MASK) >> 7;
	  break;
	case INPT0:
	  if (base_opts.lcon== PADDLE)
	    {
	      tiaRead[INPT0] = do_paddle (0);
	    }
	  else if (base_opts.lcon== KEYPAD)
	    tiaRead[INPT0] = do_keypad (0, 0);
	  res = tiaRead[INPT0];
	  break;
	case INPT1:
	  if (base_opts.lcon== PADDLE)
	    {
	      tiaRead[INPT1] = do_paddle (1);
	    }
	  if (base_opts.lcon== KEYPAD)
	    tiaRead[INPT1]=do_keypad (0, 1);
	  res = tiaRead[INPT1];
	  break;
	case INPT2:
	  if (base_opts.rcon == PADDLE)
	    tiaRead[INPT2] = do_paddle(2);
	  else if (base_opts.rcon == KEYPAD)
	    tiaRead[INPT2] = do_keypad(1, 0);
	  res = tiaRead[INPT2];
	  break;
	case INPT3:
	  if (base_opts.rcon == PADDLE)
	    tiaRead[INPT3] = do_paddle(3);
	  else if (base_opts.rcon == KEYPAD)
	    tiaRead[INPT3] = do_keypad(1, 1);
	  res = tiaRead[INPT3];
	  break;
	case INPT4:
	  switch (base_opts.lcon)
	    {
	    case KEYPAD:
	      tiaRead[INPT4]=do_keypad ( 0, 2);
	      break;
	    case STICK:
		case PADDLE:
			keytrig();
			res=tiaRead[INPT4];
	      break;
	    }
	  res =tiaRead[INPT4];
	  break;
	case INPT5:
	  switch (base_opts.rcon)
	    {
	    case KEYPAD:
	      tiaRead[INPT5]=do_keypad (1, 2);
	      break;
	    case STICK:
		case PADDLE:
			keytrig();
			res=tiaRead[INPT5];
	      break;
	    }
	  res = tiaRead[INPT5];
	  break;
	case 0x0e:
	case 0x0f:
	  res = 0x0f;
	  /* RAM, mapped to page 0 and 1 */
	}
      /* The TIA drives only the top bits of a read (D7-D6 for the
         collision latches, D7 for INPT0-5, none for $0E/$0F); the rest
         float and read back as the last value on the data bus, i.e. the
         instruction's last address byte (operand for zero page, high byte
         for absolute). Stella does the same by default. Warlords relies on
         it: LDA $13 (CXP1FB) / STA CTRLPF gives CTRLPF=$13, reflected
         playfield; with 0 there the right-hand castles were not mirrored. */
      {
        BYTE bus = (a < 0x100) ? (BYTE)a : (BYTE)(a >> 8);
        int r = a & 0x0f;
        BYTE driven = (r < 8) ? 0xC0 : (r < 14) ? 0x80 : 0x00;
#ifdef HOST_HARNESS
        static int nobus = -1; if (nobus < 0) nobus = getenv ("NO_TIABUS") != 0;
        if (!nobus)
#endif
        res = (res & driven) | (bus & ~driven);
      }
    }
  else
    {
      /* 6532 RIOT address decode — see decWrite. For reads:
           A2=0 -> I/O port register $280 + (A1,A0)
           A2=1 -> timer: A0=0 INTIM ($284), A0=1 interrupt flag ($285) */
      if (!(a & 0x04))      a = SWCHA | (a & 0x03);
      else                  a = (a & 0x01) ? 0x285 : INTIM;
      switch (a & 0x2ff)
	{
	  /* Timer output */
	case 0x285:
	  /* TIMINT: timer-expired flag (bit 7) */
	  res = do_timint ();
	  break;
	case INTIM:
	case 0x286:
	case TIM1T:
	case TIM8T:
	case TIM64T:
	case T1024T:
	  res = do_timer (clkcount);
	  /*printf("Timer is %d res is %d\n", res, timer_res); */
	  break;
	case SWCHA:
	  /* Always populate riotRead[SWCHA] from current inputs. In real
	     Atari, paddle FIRE buttons are wired to the joystick LEFT/RIGHT
	     lines (SWCHA bits 6/7 for P0, bits 2/3 for P1) — so the same
	     keyjoy() plumbing serves both stick games and paddle-fire reads.
	     Original MCUME code had a paddle branch that returned INPT4
	     instead — that's the JOYSTICK fire pin (DB-9 #6) and is unused
	     by paddles. Left as a bug. */
	  keyjoy();
	  res = riotRead[SWCHA];
	  break;
	  /* Switch B is hardwired to input */
	case SWCHB:
	case SWCHB + 0x100:
	  keycons ();
	  res = riotRead[SWCHB];
	  break;
	default:
	  //printf ("Unknown read 0x%x\n", a & 0x2ff);
	  //show ();
	  res = 65;
	  break;
	}
    }
  return res;
}

