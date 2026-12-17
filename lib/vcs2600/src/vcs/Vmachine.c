/*****************************************************************************

   This file is part of x2600, the Atari 2600 Emulator
   ===================================================
   
   Copyright 1996 Alex Hornby. For contributions see the file CREDITS.

   This software is distributed under the terms of the GNU General Public
   License. This is free software with ABSOLUTELY NO WARRANTY.
   
   See the file COPYING for details.
   
   $Id: vmachine.c,v 2.22 1997/11/22 14:27:47 ahornby Exp $
******************************************************************************/
//This file was modified from its original version for use in PocketVCS
// by Stuart Russell

/* 
   The virtual machine. Contains the RIOT timer code, and hardware 
   initialisation.
 */

#include <stdio.h>
#include <string.h>
#include "types.h"
#include "address.h"
#include "options.h"
#include "display.h"
#include "raster.h"
#include "cpu.h"
#include "collision.h"
#include "sound.h"
#include "vmachine.h"
#include "tiasound.h"

#include "emuapi.h"

#define snd 1

extern void BlitScreen(void);
extern int nOptions_SoundBufSize;
extern int nOptions_SoundOn;
int Touchpadx=0;
int Touchpady=0;
//extern int Touchpadx;
//extern int Touchpady;
extern int nOptions_Landscape;
extern int nOptions_SkipFrames;



/* The Rom define might need altering for paged carts */
/* Enough for 16k carts */
int rom_size;

/* Used as a simple file buffer to store the data */
// JMH
//BYTE theCart[16384];
//BYTE theCart[4096];
BYTE * theCart=0;

/* Scratch area for those banking types that require memcpy() */
//BYTE cartScratch[4096];
BYTE * cartScratch=0;
/* Area for those carts containing RAM */
//BYTE cartRam[1024];
BYTE * cartRam=0;

/* Pointer to start of ROM data */
BYTE *theRom;

BYTE theRam[128];
BYTE tiaRead[0x0e];
BYTE tiaWrite[0x2d];

/* These don't strictly need so much space */
BYTE riotRead[0x298];
BYTE riotWrite[0x298];

/* 
   Hardware addresses not programmer accessible 
 */

/* Set if whole emulator is reset */
int reset_flag = 0;

/* The timer resolution as a shift: 0,3,6,10 = 1,8,64,1024 cycles.
   Power-on state is as on a real 6532 (and Stella): already running at
   the 1024-cycle interval. (Was 32 � a shift by 32 is undefined in C:
   x86 treats it as 0 so the timer looked expired, ARM gives 0 so INTIM
   read 0 forever and Super Football hung in its first timer wait.) */
#define TIMER_POWERON_RES   10
#define TIMER_POWERON_COUNT 0x80
int timer_res = TIMER_POWERON_RES;
int timer_count = TIMER_POWERON_COUNT << TIMER_POWERON_RES;
int timer_clks = 0;
extern CLOCK clk;
extern CLOCK pad_clk;   /* monotonic paddle clock — defined in Cpu.c;
                           see do_paddle() and the Memory.c VBLANK
                           release handler for the paddle-timing use. */
extern int beamadj;

/* Electron beam position */
int ebeamx, ebeamy, sbeamx;

/* The state of the electron beam */
#define VSYNCSTATE 1
#define VBLANKSTATE 2
#define HSYNCSTATE 4
#define DRAWSTATE 8
#define OVERSTATE 16
int vbeam_state;		/* 1 2 8 or 16 */
int hbeam_state;		/* 4 8 or 16 */

/* The tv size, varies with PAL/NTSC */
int tv_width, tv_height, tv_vsync, tv_vblank, tv_overscan, tv_frame, tv_hertz,
  tv_hsync;


PlayField pf[2];  

Paddle paddle[4];

Player pl[2];

Missile ml[3];



#define MAXLIST 80
/* The various display lists */
struct RasterChange pl_change[2][MAXLIST], pf_change[1][MAXLIST], unified[MAXLIST];

/* The display list counters */
int pl_change_count[2], pf_change_count[1], unified_count;


/***************************************************************************
                           Let the functions begin!
****************************************************************************/
void
init_machine (void)
{
  if (theCart == 0) theCart = (BYTE *)emu_Malloc(32768);
  if (cartScratch == 0) cartScratch = (BYTE *)emu_Malloc(4096);
  if (cartRam == 0) cartRam = (BYTE *)emu_Malloc(2048);
}

/* Device independent screen initialisations */
void
init_screen (void)
{
  
  /* Set the electron beam to the top left */
  ebeamx = -tv_hsync;
  ebeamy = 0;
  sbeamx = 0;
  vbeam_state = VSYNCSTATE;
  hbeam_state = OVERSTATE;

  tv_vsync = 3;
  tv_hsync = 68;
  switch (base_opts.tvtype) 
    {
    case NTSC:      
      tv_width = 160;
      tv_height = 192;
      tv_vblank = 40;
      tv_overscan = 30;
      tv_frame = 262;
      tv_hertz = 60;
    break;
    case PAL:
    case SECAM:
      tv_width = 160;
      tv_height = 228;
      tv_vblank = 48;
      tv_overscan = 36;
      tv_frame = 312;
      tv_hertz = 50;
      break;
    }

}

/* Pico2Atari8: set at the end of each frame (Cpu.c mainloop stops there) */
volatile int vcs_frame_end = 0;

/* Displays the tv screen */
void tv_display (void)
{
  /* Pico2Atari8: the lines drawn this frame (Raster.c tv_raster: the last
     one + 1), for the host's fit (vcs_host.cpp) */
  { extern int vcs_frame_lines, vcs_line_last; vcs_frame_lines = vcs_line_last + 1; vcs_line_last = -1; }
  vcs_frame_end = 1;
  /* Only display if the frame is a valid one. */
  //if ( (tv_counter % nOptions_SkipFrames) == 0)
  //{
	  emu_DrawScreenPal16(VBuf, tv_width, 240, tv_width);
    emu_DrawVsync();
  //}
  //tv_counter++;
}

/* Initialise the RIOT (also known as PIA) */
void
init_riot (void)
{
  int i;

  /* Reset the arrays */
  for(i=0; i< 0x298;i++)
    {
      riotRead[i]=0;
      riotWrite[i]=0;
    }

  /* Wipe the RAM */
  for (i = 0; i < 0x80; i++)
    theRam[i] = 0;

  /* Set the timer to zero */
  riotRead[INTIM] = 0;

  /* Set the joysticks and switches to input */
  riotWrite[SWACNT] = 0;
  riotWrite[SWBCNT] = 0;

  /* Centre the joysticks */
  riotRead[SWCHA] = 0xff;
  riotRead[SWCHB] = 0x0b;

  /* Power-on timer state (see TIMER_POWERON_RES) */
  timer_res = TIMER_POWERON_RES;
  timer_count = TIMER_POWERON_COUNT << TIMER_POWERON_RES;
  timer_clks = 0;
}

/* Initialise the television interface adaptor (TIA) */
void
init_tia (void)
{
  int i;
  for(i=0; i< 0x2d;i++)
    {
      tiaWrite[i]=0;
    }
  for(i=0; i< 0x0e;i++)
    {
      tiaRead[i]=0;
    }

  tiaWrite[CTRLPF] = 0x00;
  for (i = 0; i < 2; i++)
    {
      pl[i].hmm = 0x0;
      pl[i].x = 0x0;
      pl[i].nusize = 0;
      pl[i].grp = 0;
      pl[i].vdel = 0;
      pl[i].vdel_flag = 0;
      pl_change_count[i] = 0;
    }

  pl[0].mask = PL0_MASK;
  pl[1].mask = PL1_MASK;
  ml[0].mask = ML0_MASK;
  ml[1].mask = ML1_MASK;
  reset_collisions ();

  pf_change_count[0] = 0;
  unified_count = 0;
  for (i = 0; i < 3; i++)
    {
      ml[i].x = 0;
      ml[i].hmm = 0;
      ml[i].enabled = 0;
      ml[i].locked = 0;
      ml[i].width = 0;
      ml[i].vdel = 0;
      ml[i].vdel_flag = 0;
    }
  
  tiaWrite[VBLANK] = 0;
  tiaRead[INPT4] = 0x80;
  tiaRead[INPT5] = 0x80;

  /* Set up the colour table */
  colour_table[P0M0_COLOUR]= 0;
  colour_table[P1M1_COLOUR]= 0;
  colour_table[PFBL_COLOUR] = 0;
  colour_table[BK_COLOUR] = 0;
}

void
init_memory(void)
{
  int i;
  for(i=0;i<2048; i++)
    cartRam[i]=0;
  for(i=0; i<128;i++)
    theRam[i]=0;
}

void
init_banking (void)
{
  /* Set to the first bank */
  //dbg_message(DBG_NORMAL, "rom_size is set at %d bytes\n", rom_size);
  if (rom_size == 2048)
    theRom = &theCart[rom_size - 2048];
  else
    theRom = &theCart[rom_size - 4096];

  /* Parker Brothers E0: $1000-$1FFF is four 1K segments copied into
     cartScratch; the hotspot handlers in Memory.c swap slices into the
     first three. Without pointing theRom at it every switch was
     invisible and E0 games (Frogger II, Death Star Battle) crashed.
     Power-on slices 4,5,6 + fixed 7, as Stella's CartridgeE0::reset. */
  if (base_opts.bank == 3 && rom_size == 8192 && cartScratch)
    {
      memcpy (cartScratch, &theCart[0x1000], 4096);
      theRom = cartScratch;
    }
  //JMH
  //switch(base_opts.bank)
  //  {
  //  case 3:
  //    /* Parker Brothers 8k E0 */
  //    memcpy(&cartScratch[0xc00],&theCart[0x1c00],1024);
  //    memcpy(&cartScratch[0],&theCart[0],3072);
  //    theRom=cartScratch;
  //    break;
  //  default:
  //    break;
  //  }
}

extern void init_cpu( ADDRESS addr);

/* Main hardware startup */
void
init_hardware (void)
{
//  dbg_message(DBG_NORMAL,"Setting Up hardware\n");
  init_screen ();
  init_riot ();
  init_tia ();
  init_raster ();
  init_memory();
  init_banking();
  init_cpu (0xfffc);
  paddle_window_reset ();
}

/* Do a raster change */
VCS_RAM __inline void
do_raster_change (int i, int type, int val, struct RasterChange *rc)
{
  rc->x = ebeamx + beamadj;
  rc->type = type;
  rc->val = val;
}

/* Do a raster change on the unified list */
/* type: type of change */
/* val: value of change */
VCS_RAM __inline void
do_unified_change (int type, int val)
{
  if (unified_count < MAXLIST)
    {
      unified[unified_count].x = ebeamx + beamadj;
      unified[unified_count].type = type;
      unified[unified_count].val = val;
      unified_count++;
    }
}

/* Do a player raster change */
/* i: player to change. 0 or 1 */
/* type: type of change */
/* val: value of change */
VCS_RAM __inline void
do_plraster_change (int i, int type, int val)
{
  int plc = pl_change_count[i];
  /*printf("Raster change i=%d, x=%d, type=%d, val=%d\n", i, x, type, val); */
  if (plc < MAXLIST)
    {
      do_raster_change (i, type, val, &pl_change[i][plc]);
      if (type == 1)
	pl_change[i][plc].x -= 3;
      pl_change_count[i]++;
    }
}

/* Do a playfield raster change */
/* i: playfield to change. Depreciated, as 0 is now only one used */
/* type: type of change */
/* val: value of change */
VCS_RAM __inline void
do_pfraster_change (int i, int type, int val)
{
  int pfc = pf_change_count[i];
  /*  
     if(ebeamy>=100) {
     printf("Raster change i=%d, x=%d, type=%d, val=%d\n", 
     i, ebeamx+beamadj, type, val);
     //show();
     }
   */
  if (pfc < MAXLIST)
    {
      do_raster_change (i, type, val, &pf_change[i][pfc]);
      pf_change_count[i]++;
    }
}


/* Use a unified change */
/* rc: unified change structure to use */
VCS_RAM __inline void
use_unified_change (struct RasterChange *rc)
{
  switch (rc->type)
    {
    case 0:
      /* P0MO colour */
      colour_table[P0M0_COLOUR] = rc->val;
      break;
    case 1:
      /* POM0 colour */
      colour_table[P1M1_COLOUR] = rc->val;
      break;
    case 2:
      /* PFBL colour */
      colour_table[PFBL_COLOUR] = rc->val;
      break;
    case 3:
      /* BK colour */
      colour_table[BK_COLOUR] = rc->val;
      break;
    case 4:
      /* Priority change Normal */
      if(rc->val)
	norm_val=1;
      else
	norm_val=0;
      colour_lookup=colour_ptrs[norm_val][scores_val];
      break;
    case 5:
      /* Priority change Scores */
      if(rc->val)
	{
	  if(rc->x < 80)
	    scores_val=1;
	  else
	    scores_val=2;
	}
      else
	scores_val=0;
      colour_lookup=colour_ptrs[norm_val][scores_val];
      break;
    }
}

/* Use a playfield change */
/* pl: playfield to change */
/* rc: change to make */
VCS_RAM __inline void
use_pfraster_change (PlayField *pl, struct RasterChange *rc)
{
  switch (rc->type)
    {
    case 0:
      /* PF0 */
      pl->pf0 = rc->val;
      break;
    case 1:
      /* PF1 */
      pl->pf1 = rc->val;
      break;
    case 2:
      /* PF2 */
      pl->pf2 = rc->val;
      break;
    case 3:
      /* Reflection */
      pl->ref = rc->val;
      break;
    }
}

/* Use a player change */
/* pl: player to change */
/* rc: change to make */
VCS_RAM __inline void
use_plraster_change ( Player *pl, struct RasterChange *rc)
{
  switch (rc->type)
    {
    case 0:
      /* GRP */
      pl->grp = rc->val;
      break;
      /* Vertical delay */
    case 1:
      pl->vdel = pl->grp;
      break;
    }
}


/* Paddle read — INPT poll during frame.
   paddle[].pos = reference clk at VBLANK release (start-of-charge)
   paddle[].val = number of clks the cap needs to reach threshold
                  (scaled from emu_ReadPaddle's 0..380 range).
   INPT stays 0x80 while (clk - pos) < val, then flips to 0x00. */
/* Instrumentation: per-frame counters for what the game's INPT poll
   loop actually observes. Reset each VBLANK release (see Memory.c —
   these are cleared there too when paddle[].pos gets set). Reported
   in the [PadCycles] telemetry line so we can compare:
     - polls[]        : how many times game called do_paddle this frame
     - firstFlipAt[]  : elapsed at first return of 0x00 (0 if never)
     - flipCount[]    : polls that returned 0x00 (== "charged")
   If firstFlipAt matches val closely (±few cyc), do_paddle timing is
   accurate. If polls stays huge but firstFlipAt stays 0, game never
   saw the flip within its poll window (game-side pinned branch). */
#ifdef PADDLE_DEBUG
unsigned pad_polls[4]      = {0,0,0,0};
unsigned pad_firstFlipAt[4]= {0,0,0,0};
unsigned pad_lastFlipAt[4] = {0,0,0,0};   /* elapsed at LAST 0x00 return */
unsigned pad_flipCount[4]  = {0,0,0,0};
unsigned pad_lastPollAt[4] = {0,0,0,0};   /* elapsed at LAST do_paddle call */
unsigned pad_firstPollAt[4]= {0,0,0,0};   /* elapsed at FIRST do_paddle call */
unsigned pad_maxPollAt[4]  = {0,0,0,0};   /* MAX elapsed ever seen this frame */
unsigned pad_backwards[4]  = {0,0,0,0};   /* # times elapsed went BACKWARDS (pos moved) */
unsigned pad_posResets     = 0;           /* how many times paddle[].pos got reset in this frame */

/* Sample the first N do_paddle calls' elapsed AND flipped state so we
   can see the game's INPT-poll cadence across the frame. Dumped once
   per telemetry period; then reset. Small ring so we don't blow RAM. */
#define PAD_TRACE_LEN 16
unsigned pad_trace_elapsed[PAD_TRACE_LEN];
unsigned char pad_trace_flipped[PAD_TRACE_LEN];
unsigned pad_trace_n = 0;
#endif /* PADDLE_DEBUG */

/* Each game's paddle scan window, learned from the game itself: the
   earliest and latest INPTx poll (CPU cycles after the VBLANK dump is
   released) seen since the game started. Memory.c spreads the full knob
   range across it, so every paddle game gets its whole screen width
   without per-game constants (Breakout scans ~1086..8531, Kaboom
   ~2593..10146). pad_frame_* collect the current frame's polls. */
unsigned pad_win_lo[4], pad_win_hi[4];
unsigned pad_frame_first[4], pad_frame_last[4];

void
paddle_window_reset (void)
{
  int i;
  for (i = 0; i < 4; i++)
    pad_win_lo[i] = pad_win_hi[i] = pad_frame_first[i] = pad_frame_last[i] = 0;
}

VCS_RAM int
do_paddle (int padnum)
{
  if (tiaWrite[VBLANK] & 0x80) return 0x00;   /* grounded */
  extern CLOCK pad_clk;
  unsigned elapsed = (unsigned)pad_clk - (unsigned)paddle[padnum].pos;
  int flipped = (elapsed >= (unsigned)paddle[padnum].val);
  if (!pad_frame_first[padnum]) pad_frame_first[padnum] = elapsed | 1;
  pad_frame_last[padnum] = elapsed;
#ifdef PADDLE_DEBUG
  pad_polls[padnum]++;
  if (elapsed < pad_lastPollAt[padnum]) pad_backwards[padnum]++;
  pad_lastPollAt[padnum] = elapsed;
  if (elapsed > pad_maxPollAt[padnum]) pad_maxPollAt[padnum] = elapsed;
  if (pad_firstPollAt[padnum] == 0) pad_firstPollAt[padnum] = elapsed;
  if (flipped) {
    pad_flipCount[padnum]++;
    if (pad_firstFlipAt[padnum] == 0) pad_firstFlipAt[padnum] = elapsed;
    pad_lastFlipAt[padnum] = elapsed;
  }
  /* Sample paddle 0 only. Capture first PAD_TRACE_LEN calls of the frame. */
  if (padnum == 0 && pad_trace_n < PAD_TRACE_LEN) {
    pad_trace_elapsed[pad_trace_n] = elapsed;
    pad_trace_flipped[pad_trace_n] = (unsigned char)flipped;
    pad_trace_n++;
  }
#endif /* PADDLE_DEBUG */
  /* TIA: bit 7 reads 0 while the pot capacitor charges and 1 once it
     crosses the threshold (and 0 while dumped, above). Was inverted, so
     games saw "charged" from the first poll and Breakout's paddle could
     only sit at either edge: the whole screen in 1/100th of a turn. */
  return flipped ? 0x80 : 0x00;
}

/* Keypad controller (Video Touch Pad / Keyboard Controller) on a port:
   a 4 x 3 key matrix. The game selects rows by driving SWCHA LOW (left
   port: bits 4-7 = rows 1-4, right port: bits 0-3) and reads the columns
   on INPT0/1 (INPT2/3) and INPT4 (INPT5): a column reads 0 while a key in
   a selected row is down. Key states come from the hardware scan on core 0
   (vcs_setKeypad: 12 bits, row r column c -> bit r * 3 + c, columns in
   the pad's order: 1-4-7-* / 2-5-8-0 / 3-6-9-#). The 1-4-7-* column is
   read on INPT0 / INPT2, 2-5-8-0 on INPT1 / INPT3 and 3-6-9-# on pin 6
   (fire) -- checked in Star Raiders (1 = fore view, 2 = galactic chart). */
static volatile unsigned short keypadKeys[2];
void vcs_setKeypad(int pad, int keys) { keypadKeys[pad & 1] = (unsigned short)keys; }

VCS_RAM BYTE
do_keypad (int pad, int col)
{
  static const int kCol[3] = { 0, 1, 2 };   /* INPTx column -> pad column */
  int c = kCol[col];
  int shift = pad ? 0 : 4;
  int keys = keypadKeys[pad];
  for (int r = 0; r < 4; r++)
    if (!(riotWrite[SWCHA] & (1 << (shift + r))) && (keys & (1 << (r * 3 + c))))
      return 0x00;
  return 0x80;
}


/* 
   Called when the timer is set .
   Note that res is the bit shift, not absolute value.
   Assumes that any timer interval set will last longer than the instruction
   setting it.
 */
/* res: timer interval resolution as a bit shift value */
/* count: the number of intervals to set */
/* clkadj: the number of CPU cycles into the current instruction  */
VCS_RAM void
set_timer (int res, int count, int clkadj)
{
  timer_count = count << res;
  timer_clks = clk + clkadj;
  timer_res = res;
}

/* New timer code, now only called on a read of INTIM */
/* clkadj: the number of CPU cycles into the current instruction  */
/* returns: the current timer value */
VCS_RAM BYTE
do_timer (int clkadj)
{
  /* 6532 INTIM: after a write of N to TIMxT, the counter reads N and
     counts DOWN one step every interval (1/8/64/1024 cycles). When it
     passes 0 it wraps to $FF and then counts down every cycle.
     (The old code returned the elapsed interval count — counting UP
     from 0 — so games' "wait until INTIM == 0" loops exited at once and
     games that use the timer for real logic hung: Donkey Kong, Joust,
     Kangaroo, Dig Dug...) */
  int delta = (int)(clk - timer_clks);
  int count = timer_count >> timer_res;      /* the N that was written */
  int ticks;
  (void)clkadj;
  if (delta < 0) delta = 0;
  ticks = delta >> timer_res;
  if (ticks <= count)
    return (BYTE)(count - ticks);
  /* Expired: $FF one interval after reaching 0, then -1 per cycle. */
  delta -= (count + 1) << timer_res;
  if (delta < 0) delta = 0;
  return (BYTE)(0xFF - (delta & 0xFF));
}

/* 6532 TIMINT ($285): bit 7 = timer has expired since the last write. */
VCS_RAM BYTE
do_timint (void)
{
  int delta = (int)(clk - timer_clks);
  int count = timer_count >> timer_res;
  if (delta < 0) delta = 0;
  return ((delta >> timer_res) > count) ? 0x80 : 0x00;
}

#ifdef snd
//extern unsigned char *sounddata;
//#define SoundBufSize 256
//unsigned char sounddata[SoundBufSize];
#endif

/* Do the screen related part of a write to VBLANK */
/* b: the byte written */
VCS_RAM void
do_vblank (BYTE b)
{
	
  if (b & 0x02)
    {
      /* Start vertical blank */
      vbeam_state = VBLANKSTATE;
#ifdef snd
//	  Tia_process(sounddata, SoundBufSize);
//      CESound_play_sample(sounddata, nOptions_SoundBufSize);
#endif
      /* Also means we can update screen */
      tv_display ();
    }
  else
    {
      /* End vblank, and start first hsync drawing */
      int i;

      vbeam_state = DRAWSTATE;
      hbeam_state = HSYNCSTATE;
      /* Set up the screen */
      for (i = 0; i < unified_count; i++)
	use_unified_change (&unified[i]);
      /* Hope for a WSYNC, but just in case */
      ebeamx = -tv_hsync;
      ebeamy = 0;
    }
}


//int count = 1;

/* do a horizontal sync */
VCS_RAM void
do_hsync (void)
{
  /* Only perform heavy stuff if electron beam is in correct position */
  if (vbeam_state == DRAWSTATE && (ebeamx > -tv_hsync))
    {
//      if (!(count--))
//      {
//        count = 2;
      tv_raster (ebeamy);
        
//      }
      ebeamy++;
    }
  /* WSYNC halts the CPU until the end of the current scanline, so the
     cycles until then really elapse: ADD them to clk. (The old code
     subtracted them — `clk += (ebeamx - tv_width)/3` with ebeamx <
     tv_width — so the clock ran backwards on every WSYNC, and only in
     the visible area. The RIOT timer and everything else timed off clk
     ran at roughly a third of real speed.)
     ebeamx is still at the START of the STA WSYNC here (do_screen runs
     before each instruction) and mainloop adds the STA's own 3 cycles
     to clk afterwards, so stall only for what is left after it —
     otherwise every line is 3 cycles long and timer-paced kernels
     overrun (Berzerk missed its INTIM==0 window and never drew). */
  if (ebeamx < tv_width)
    {
      int stall = (tv_width - ebeamx) / 3 - 3;
      if (stall > 0)
        {
          extern CLOCK pad_clk;
          clk += stall;
          /* Pico2Atari8: the paddles' clock too - the pots charge on
             through a WSYNC's stall. Without it pad_clk counted only the
             cycles run, so a poll's place in the charge moved with each
             line's work: Kaboom!'s bucket bobbed once bombs fell (a pot
             value held still, bench 2026-12-16), steady before. (Its
             "no hsync fixup" was for the old fixup that ran clk
             backwards; this one runs it forwards, as time goes.) */
          pad_clk += stall;
        }
    }
  hbeam_state = HSYNCSTATE;
  ebeamx = -tv_hsync;
  sbeamx = 0;
}

/* Main screen logic */
/* clks: CPU clock length of last instruction */
VCS_RAM __inline void
do_screen (int clks)
{
  switch (vbeam_state)
    {
    case VSYNCSTATE:
    case VBLANKSTATE:
      switch (hbeam_state)
	{
	case HSYNCSTATE:
	  ebeamx += clks * 3;
	  if (ebeamx >= 0)
	    {
	      hbeam_state = DRAWSTATE;
	    }
	  break;
	case DRAWSTATE:
	  ebeamx += clks * 3;
	  if (ebeamx >= tv_width)
	    {
	      ebeamx -= (tv_hsync + tv_width);
	      /* Insert hsync stuff here */
	      sbeamx = ebeamx;
	      hbeam_state = HSYNCSTATE;
	    }
	  break;
	case OVERSTATE:
	  break;
	}
      break;
    case DRAWSTATE:
      switch (hbeam_state)
	{
	case HSYNCSTATE:
	  ebeamx += clks * 3;
	  if (ebeamx >= 0)
	    {
	      hbeam_state = DRAWSTATE;
	    }
	  break;
	case DRAWSTATE:
	  ebeamx += clks * 3;
	  if (ebeamx >= tv_width)
	    {
	      /* Insert hsync stuff here */
	      sbeamx = ebeamx;
	      ebeamx -= (tv_hsync + tv_width);
	      tv_raster (ebeamy);
	      ebeamy++;
	      hbeam_state = HSYNCSTATE;
	    }
	  if (ebeamy >= 240)
	    {
	      vbeam_state = OVERSTATE;
	      ebeamy = 0;
	    }
	  break;
	case OVERSTATE:
	  break;
	}
      break;
    case OVERSTATE:
      break;
    }
}

