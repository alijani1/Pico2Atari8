#!/usr/bin/env python3
"""build_vcs_db.py - the 2600 game database for Pico2Atari8 (src/vcs_db.h).

From PicoCartReader's data/vcs.bin (its tools/build_vcs_db.py builds that
from Stella's stella.pro): only the games that need more than two
joysticks - paddles, the keypad, a driving controller, swapped ports or
paddles - and of each only the first 8 bytes of its MD5 and the two
controller bytes. ~2.5 KB in the firmware instead of 350 KB (the Duo XL's
slot has no room for it; the core finds the bank type itself).

Usage:  python tools/build_vcs_db.py ../PicoCartReader/data/vcs.bin src/vcs_db.h
"""
import struct
import sys

def main(src, dst):
    d = open(src, 'rb').read()
    assert d[:4] == b'VCS1', 'not a vcs.bin'
    n = struct.unpack_from('<I', d, 8)[0]
    recs = {}
    for i in range(n):
        r = d[16 + i * 96:16 + (i + 1) * 96]
        l, rr = r[94], r[95]
        if (l & 0x7F) in (0, 1) and (rr & 0x7F) in (0, 1) and not (l | rr) & 0x80:
            continue                      # two joysticks: the default
        name = r[16:64].split(b'\0')[0].decode('latin-1')
        recs[r[:8]] = (l, rr, name)       # (the first 8 bytes: no two alike)
    with open(dst, 'w', newline='\n') as f:
        f.write('/* vcs_db.h - made by tools/build_vcs_db.py from PicoCartReader\'s\n'
                ' * data/vcs.bin (Stella\'s stella.pro): the 2600 games that need more\n'
                ' * than two joysticks. Each: the first 8 bytes of the game\'s MD5, then\n'
                ' * its left and right controller (0 unknown, 1 joystick, 2 paddle,\n'
                ' * 3 keypad, 4 driving; bit 7 of the left: the paddles swapped, of the\n'
                ' * right: the ports swapped). Sorted by the MD5 bytes. Do not edit. */\n')
        f.write('#pragma once\n#include <stdint.h>\n\n')
        f.write('static const uint8_t VCS_DB[][10] = {\n')
        for k in sorted(recs):
            l, rr, name = recs[k]
            f.write('    { %s, 0x%02x, 0x%02x },   /* %s */\n' % (
                ', '.join('0x%02x' % b for b in k), l, rr, name.replace('*/', '* /')))
        f.write('};\n')
    print('%d games of %d' % (len(recs), n))

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
