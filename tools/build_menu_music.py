"""build_menu_music.py - the menus' music (tools/medieval_music.bin, an "MMUS"
file: songs of tone voices) -> src/menu_music.h, a C array pico_audio.cpp
plays (A8_MENU_MUSIC).

    python tools/build_menu_music.py [tools/medieval_music.bin]

The file (little-endian): "MMUS", version 1, song count, 2 spare; a uint32
offset per song; at each, tick_ms (u16), total_ticks (u16), voice count
(u8), flags, 2 spare; then each voice: waveform (0 triangle, 1 25 % pulse),
volume (0..255), event count (u16), and its events: freq_hz (u16, 0 a rest)
and ticks (u8). Every voice's ticks add up to total_ticks (checked here).
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "medieval_music.bin")
OUT = os.path.join(HERE, "..", "src", "menu_music.h")

d = open(SRC, "rb").read()
assert d[:4] == b"MMUS" and d[4] == 1, "not an MMUS version 1 file"
n = d[5]
offs = struct.unpack_from("<%dI" % n, d, 8)
for i, o in enumerate(offs):
    tick, total, vc, _flags, _r = struct.unpack_from("<HHBBH", d, o)
    p = o + 8
    for v in range(vc):
        wf, vol, ec = struct.unpack_from("<BBH", d, p)
        p += 4
        ticks = sum(d[p + 3 * k + 2] for k in range(ec))
        assert wf in (0, 1), "song %d voice %d: waveform %d" % (i, v, wf)
        assert ticks == total, "song %d voice %d: %d ticks of %d" % (i, v, ticks, total)
        p += 3 * ec
    print("song %d: %d voices, %d ticks of %d ms (%.2f s)" % (i, vc, total, tick, total * tick / 1000))

with open(OUT, "w", newline="\n") as f:
    f.write("/* menu_music.h - made by tools/build_menu_music.py from %s: don't edit.\n"
            " * The menus' music (pico_audio.cpp): %d songs, %d bytes. */\n" % (os.path.basename(SRC), n, len(d)))
    f.write("#pragma once\n#include <stdint.h>\n\n")
    f.write("static const uint8_t MENU_MUSIC[%d] = {\n" % len(d))
    for i in range(0, len(d), 16):
        f.write("    " + ", ".join("0x%02X" % b for b in d[i:i + 16]) + ",\n")
    f.write("};\n")
print("wrote", os.path.normpath(OUT))
