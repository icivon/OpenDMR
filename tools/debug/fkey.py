#!/usr/bin/env python3
"""Key events for our firmware over the cable: the command line's "key" and "knob" (docs/cli.md); no ELF needed.

  py tools/debug/fkey.py down down green          a press and a release each (UP / DOWN / LEFT / RIGHT / GREEN / RED /
                                                  0 - 9 / STAR / HASH / SK1 / SK2 / PTT)
  py tools/debug/fkey.py long:green               press, long, release (long)
  py tools/debug/fkey.py sk2+down                 with SK2 held (modifiers)
  py tools/debug/fkey.py rot:3 rot:-1             the knob
The port: DM32_PORT (default COM6).
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from radio import Radio  # noqa: E402


def main():
    sym = {}
    for line in subprocess.run([dm32dbg.NM, ELF], capture_output=True, text=True).stdout.splitlines():
        p = line.split()
        if len(p) == 3:
            sym[p[2]] = int(p[0], 16)
    radio = dm32dbg.Radio(os.environ.get('DM32_PORT', '/dev/ttyUSB0'))
    scratch = sym['rx_frames']

    def post(kind, key=0, modifiers=0, long_press=False, steps=0):
        radio.mem_write_bytes(scratch, struct.pack('<IBBBxhH', kind, key, modifiers, int(long_press), steps, 0))
        radio.call(sym['ui_post'], [scratch])
        time.sleep(0.15)

    for arg in sys.argv[1:]:
        arg = arg.lower()
        if arg.startswith('rot:'):
            radio.knob(int(arg[4:]))
            continue
        long_press = arg.startswith('long:')
        name = arg[5:] if long_press else arg
        mod = None
        if '+' in name:
            mod, name = name.split('+', 1)
        radio.key(name, long=long_press, mod=mod)
        time.sleep(0.05)


if __name__ == '__main__':
    main()
