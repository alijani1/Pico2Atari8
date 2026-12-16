# vcs2600 - where this comes from

`src/vcs/` is PicoCartReader's `src/vcs/` (C:/Share/repos/PicoCartReader, branch
`dev/1.4`, commit 30069bc), itself MCUME's VCS core (Jean-Marc Harvengt) built
on Virtual VCS / x2600 (Alex Hornby, Daniel Boris; GPL, see the file headers).

Changes for Pico2Atari8 are marked `Pico2Atari8:` in the sources:
- the picture goes straight into the 8-bit core's screen (`Screen_atari`,
  384 bytes a row), each 2600 pixel twice: Pico2Atari8's scaling modes
  (HDMI / LCD) then show it as they show an 8-bit game (Raster.c, Display.c);
- `emuapi.h` is Pico2Atari8's own: only what the core calls (src/vcs_host.cpp
  in Pico2Atari8 implements it).
