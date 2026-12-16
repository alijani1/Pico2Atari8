#include <string.h>
#include <stdio.h>
#include "options.h"
#include "vcsemu.h"
#include "types.h"
#include "vmachine.h"
#include "tiasound.h"
#include "resource.h"    /* STICK / PADDLE / KEYPAD constants */

#include "emuapi.h"

/* Filename substrings for known paddle games — case-insensitive lookup
   drives lcon/rcon = PADDLE at ROM load time. Not exhaustive; add as
   needed. Substrings must NOT appear in joystick-game titles. */
static const char *paddle_game_hints[] = {
  "kaboom", "warlord", "breakout", "night driver",
  "circus atari", "video olympic", "backgammon",
  "steeplechase", "gangster alley", "casino",
  "arkyology", "canyon bomber",
  0
};

static int rom_uses_paddle(const char *filename) {
  if (!filename) return 0;
  /* toupper-agnostic strstr: lowercase compare 32-bit */
  const char *p;
  for (p = filename; *p; p++);
  int flen = p - filename;
  for (int i = 0; paddle_game_hints[i]; i++) {
    const char *hint = paddle_game_hints[i];
    int hlen; for (hlen = 0; hint[hlen]; hlen++);
    for (int j = 0; j <= flen - hlen; j++) {
      int match = 1;
      for (int k = 0; k < hlen; k++) {
        char c1 = filename[j+k]; char c2 = hint[k];
        if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
        if (c1 != c2) { match = 0; break; }
      }
      if (match) return 1;
    }
  }
  return 0;
}

/****************************************************************************
* Local macros / typedefs
****************************************************************************/

/****************************************************************************
* Global data
****************************************************************************/

/****************************************************************************
* Imported procedures
****************************************************************************/
extern void mainloop(void);

/****************************************************************************
* Local procedures
****************************************************************************/

/****************************************************************************
* Exported procedures
****************************************************************************/
void vcs_Init(void)
{
  init_machine();
  init_hardware();
  tv_on();
  Tia_sound_init(31400, 22050);  /* TIA clock ~31.4kHz, playback at 22050Hz */
}


/* Search ROM for a 3-byte sequence */
static int searchForBytes(BYTE *rom, int size, BYTE b0, BYTE b1, BYTE b2)
{
  int i;
  for (i = 0; i < size - 2; i++) {
    if (rom[i] == b0 && rom[i+1] == b1 && rom[i+2] == b2)
      return 1;
  }
  return 0;
}

/* Count 2-byte opcode occurrences (e.g. STA zp, which has no third byte
   to match on). */
static int countBytes2(const BYTE *rom, int size, BYTE b0, BYTE b1)
{
  int i, n = 0;
  for (i = 0; i < size - 1; i++)
    if (rom[i] == b0 && rom[i+1] == b1) n++;
  return n;
}

/* Bank-scheme name table. Kept next to detect_bank_type so they stay
   in sync. Returns "unknown" for out-of-range indices. */
static const char *bank_names[] = {
  "none(4K)","F8(8K)","F6(16K)","E0(PB8K)","FA(CBS12K)","F6SC(16K+RAM)",
  "E7(MNet16K)","F4(32K)","F4SC(32K+RAM)","3F(TV8K)","FE(Act8K)",
  "F8SC(8K+RAM)"
};
const char *bank_type_name(int bank) {
  const int n = (int)(sizeof(bank_names)/sizeof(bank_names[0]));
  return (bank >= 0 && bank < n) ? bank_names[bank] : "unknown";
}

/* Map Stella-style Cart.Type strings → internal bank index. Add rows
   as our detection grows; keep in sync with detect_bank_type()'s
   return values (0..11 currently). Returns -1 for unmapped/unsupported. */
int bank_type_code(const char *name) {
  if (!name || !*name) return -1;
  if (!strcmp(name, "2K"))   return 0;
  if (!strcmp(name, "4K"))   return 0;
  if (!strcmp(name, "F8"))   return 1;
  if (!strcmp(name, "F6"))   return 2;
  if (!strcmp(name, "E0"))   return 3;
  if (!strcmp(name, "FA"))   return 4;
  if (!strcmp(name, "F6SC")) return 5;
  if (!strcmp(name, "F8SC")) return 11;
  if (!strcmp(name, "E7"))   return 6;
  if (!strcmp(name, "F4"))   return 7;
  if (!strcmp(name, "F4SC")) return 8;
  if (!strcmp(name, "3F"))   return 9;
  if (!strcmp(name, "FE"))   return 10;
  return -1;
}

/* Override state consumed on next vcs_Start(). */
static int forced_bank = -1;
static int forced_lcon = 0;
static int forced_rcon = 0;
static int forced_swap = 0;
static int paddles_swapped = 0;   /* latched from forced_swap by vcs_Start */
static int forced_swap_ports = 0;
static int ports_swapped = 0;     /* latched from forced_swap_ports by vcs_Start */

void vcs_ClearOverrides(void) {
  extern int nOptions_P1Diff, nOptions_P2Diff;
  nOptions_P1Diff = nOptions_P2Diff = 1;   /* each game starts on B (amateur) */
  forced_bank = -1;
  forced_lcon = 0;
  forced_rcon = 0;
  forced_swap = 0;
  forced_swap_ports = 0;
}
void vcs_ForceBank(int bank_code) { forced_bank = bank_code; }
void vcs_ForceControllers(int lcon, int rcon) {
  forced_lcon = lcon;
  forced_rcon = rcon;
}
void vcs_ForceSwapPaddles(int swap) { forced_swap = swap ? 1 : 0; }
int vcs_paddlesSwapped(void) { return paddles_swapped; }
/* Stella SwapPorts: the game's player 1 is on the right port (one-player
   Basketball, Home Run...). The joysticks / paddles plugged into the two
   ports, and the built-in controls, are exchanged in vcs_Input / Memory.c. */
void vcs_ForceSwapPorts(int swap) { forced_swap_ports = swap ? 1 : 0; }
int vcs_portsSwapped(void) { return ports_swapped; }

/* Effective-controller getters — read the current base_opts. Used by
   emuapi to route BTN_A → paddle fire when a paddle game is running. */
int vcs_leftController(void)  { return base_opts.lcon; }
int vcs_rightController(void) { return base_opts.rcon; }

/* SuperChip carts (F8SC / F6SC / F4SC) have 128 bytes of RAM mapped over
   the first 256 bytes of every 4K bank (write port $x000-$x07F, read
   port $x080-$x0FF). A dump of such a cart therefore has bytes 0-127 of
   each bank equal to bytes 128-255 (filler, or the RAM read back through
   both ports � Dig Dug). Same test as Stella's CartDetector::isProbablySC.
   Without the RAM these games boot, then freeze once they rely on it. */
static int isProbablySC(const BYTE *rom, int size)
{
  int bank;
  for (bank = 0; bank + 4096 <= size; bank += 4096)
    if (memcmp(&rom[bank], &rom[bank + 128], 128) != 0) return 0;
  return 1;
}

/* Detect banking scheme by scanning ROM contents */
int detect_bank_type(BYTE *rom, int size)
{
  /* 2K/4K: no banking */
  if (size <= 4096) return 0;

  /* SuperChip variants first — their filler pattern is unambiguous, and
     the opcode-signature checks below can misfire on them. */
  if (isProbablySC(rom, size)) {
    if (size == 8192)  return 11;  /* F8SC */
    if (size == 16384) return 5;   /* F6SC */
    if (size == 32768) return 8;   /* F4SC */
  }

  /* 8K: F8 / E0 (Parker Brothers) / 3F (Tigervision) / FE (Activision) */
  if (size == 8192) {
    /* E0 Parker Brothers: absolute LDA/STA/BIT/NOP to the segment
       hotspots $1FE0-$1FEF, at any mirror ($1FEx, $FFEx, ...: Frogger II
       and Death Star Battle use $FFEx). F8 games don't touch these, so
       two different hotspots is a safe signature. */
    {
      static const BYTE ops[] = { 0xAD, 0x8D, 0x2C, 0x0C };
      unsigned seen = 0;
      int i, j, n = 0;
      for (i = 0; i < size - 2; i++)
        for (j = 0; j < (int)sizeof(ops); j++)
          if (rom[i] == ops[j] && (rom[i+2] & 0x1F) == 0x1F &&
              (rom[i+1] & 0xF0) == 0xE0)
            seen |= 1u << (rom[i+1] & 0x0F);
      for (i = 0; i < 16; i++) n += (seen >> i) & 1;
      if (n >= 2) return 3;  /* E0 Parker Brothers */
    }
    /* 3F Tigervision: STA $3F (bank select at zero-page 0x3F). STA zp is
       2 bytes, so count "85 3F" pairs � 2+ like Stella's isProbably3F
       (the old 3-byte "85 3F 00" match missed Miner 2049er). */
    if (countBytes2(rom, size, 0x85, 0x3F) >= 2 ||       /* STA zp $3F */
        searchForBytes(rom, size, 0x8D, 0x3F, 0x00)) {   /* STA $003F */
      return 9;  /* 3F Tigervision */
    }
    /* FE Activision: JSR to $1Fxx followed by specific sequence.
       Heuristic: signatures RTS + LDA #$Fx + STA $01FE-type pattern.
       Simpler: LDA $01FE / $01FF markers found in FE games. */
    if (searchForBytes(rom, size, 0xAD, 0xFE, 0x01) ||  /* LDA $01FE */
        searchForBytes(rom, size, 0xAD, 0xFF, 0x01) ||  /* LDA $01FF */
        searchForBytes(rom, size, 0x20, 0x00, 0x40)) {  /* JSR $4000 - into bank */
      return 10; /* FE Activision */
    }
    return 1;  /* F8 default for 8K */
  }

  /* 12K: CBS RAM Plus (FA) */
  if (size == 12288) return 4;

  /* 16K: F6 / F6SC / E7 (M-Network) */
  if (size == 16384) {
    /* E7 M-Network: hotspots $1FE0-$1FEB AND unique 256B RAM window
       at $1800 (write) / $1900 (read).
       Detection: any absolute access to those ranges + common opcodes. */
    {
      /* Common absolute 3-byte opcodes: LDA,STA,BIT,LDX,LDY,LDA,X LDA,Y STA,X STA,Y */
      static const BYTE ops[] = { 0xAD, 0x8D, 0x2C, 0xAE, 0xAC, 0xBD, 0xB9, 0x9D, 0x99 };
      int j, k;
      /* Bank-select hotspots $1FE0-$1FEB */
      for (j = 0; j < (int)sizeof(ops); j++)
        for (k = 0xE0; k <= 0xEB; k++)
          if (searchForBytes(rom, size, ops[j], (BYTE)k, 0x1F))
            return 6;
      /* WRITE-only patterns to $1800-$18FF ARE distinctive for E7 (that's
         its 256B RAM write window; F6 games can't write to ROM here). */
      static const BYTE stores[] = { 0x8D, 0x9D, 0x99, 0x8E, 0x8C };
      for (j = 0; j < (int)sizeof(stores); j++)
        for (k = 0x00; k <= 0xFF; k += 0x10)
          if (searchForBytes(rom, size, stores[j], (BYTE)k, 0x18))
            return 6;
    }
    /* F6SC: SuperChip RAM at $1000-$107F (write) / $1080-$10FF (read) */
    if (searchForBytes(rom, size, 0xAD, 0x80, 0x10) ||  /* LDA $1080 */
        searchForBytes(rom, size, 0xAD, 0x90, 0x10) ||  /* LDA $1090 */
        searchForBytes(rom, size, 0x8D, 0x00, 0x10) ||  /* STA $1000 */
        searchForBytes(rom, size, 0x8D, 0x40, 0x10)) {  /* STA $1040 */
      return 5;  /* F6SC */
    }
    return 2;  /* F6 default for 16K */
  }

  /* 32K: F4 / F4SC */
  if (size == 32768) {
    /* F4SC: SuperChip RAM at $1000-$107F / $1080-$10FF */
    if (searchForBytes(rom, size, 0xAD, 0x80, 0x10) ||
        searchForBytes(rom, size, 0xAD, 0x90, 0x10) ||
        searchForBytes(rom, size, 0x8D, 0x00, 0x10) ||
        searchForBytes(rom, size, 0x8D, 0x40, 0x10)) {
      return 8;  /* F4SC */
    }
    return 7;  /* F4 */
  }

  return 0;  /* unknown size, no banking */
}

void vcs_Start(char * filename)
{
  int size = emu_LoadFile(filename, (char *)theCart, 32768);

  if (size > 32768)
    size = 32768;

  rom_size = size;
  if (size == 2048)
  {
    memcpy (&theCart[2048], &theCart[0], 2048);
    rom_size = 4096;
  }
  else if (size < 2048)
  {
    theCart[0x0ffc] = 0x00;
    theCart[0x0ffd] = 0xf0;
    rom_size = 4096;
  }

  /* Bank scheme: prefer the caller-supplied override (from DB lookup);
     fall back to ROM-byte-scan auto-detect. */
  if (forced_bank >= 0) {
    base_opts.bank = forced_bank;
    emu_printf("  Bank source: DB override");
  } else {
    base_opts.bank = detect_bank_type(theCart, rom_size);
    emu_printf("  Bank source: auto-detect");
  }

  /* Controllers: prefer DB override, else filename-hint auto, else STICK. */
  if (forced_lcon > 0) {
    base_opts.lcon = forced_lcon;
    emu_printf("  L-controller: DB override");
  } else if (rom_uses_paddle(filename)) {
    base_opts.lcon = PADDLE;
    emu_printf("  L-controller: PADDLE (filename)");
  } else {
    base_opts.lcon = STICK;
    emu_printf("  L-controller: STICK (default)");
  }
  if (forced_rcon > 0) {
    base_opts.rcon = forced_rcon;
    emu_printf("  R-controller: DB override");
  } else if (rom_uses_paddle(filename)) {
    base_opts.rcon = PADDLE;
    emu_printf("  R-controller: PADDLE (filename)");
  } else {
    base_opts.rcon = STICK;
    emu_printf("  R-controller: STICK (default)");
  }

  paddles_swapped = forced_swap;
  if (paddles_swapped)
    emu_printf("  Paddles: swapped (human on paddle 1, DB)");
  ports_swapped = forced_swap_ports;
  if (ports_swapped)
    emu_printf("  Ports: swapped (player 1 on the right port, DB)");

  /* Overrides are one-shot: clear so the next launch doesn't inherit. */
  forced_bank = -1;
  forced_lcon = 0;
  forced_rcon = 0;
  forced_swap = 0;
  forced_swap_ports = 0;

  init_hardware();
  init_banking();

  /* One summary line (was a byte-per-line dump of the ROM's first and
     last 32 bytes; the reset vector still flags a bad load or bank). */
  {
    extern BYTE *theRom;
    unsigned int reset = (theRom[0xffc & 0xfff]) | (theRom[0xffd & 0xfff] << 8);
    char line[96];
    snprintf(line, sizeof(line), "  ROM: %d bytes (as %d), bank %s, reset $%04X",
             size, rom_size, bank_type_name(base_opts.bank), reset);
    emu_printf(line);
  }
}


void vcs_Step(void)
{
  //emu_printf("s");
  mainloop();
}
