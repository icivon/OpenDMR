"""Each task's stack on the radio: its size and the most it has used since the start. FreeRTOS fills a new task's stack
with 0xA5 and the stack grows down, so the bytes still 0xA5 at its low end were never used. The stacks are found in
src/build/opendmr.map (static arrays whose name has "stack" in it): that build must be the one on the radio.

  py tools/debug/stacks.py COM6

Run it after using the radio in the modes that matter (DMR, M17, APRS, ...): only what ran is measured.
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dm32dbg  # noqa: E402

MAP = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'build', 'opendmr.map')
FILL = 0xA5
CHUNK = 512


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('--map', default=MAP)
    args = ap.parse_args()

    text = open(args.map, encoding='utf-8', errors='replace').read()
    stacks = re.findall(r'\.bss\.(\w*[Ss]tack\w*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)', text)
    radio = dm32dbg.Radio(args.port)
    print('%-20s %-18s %6s %6s %6s' % ('stack', 'object', 'size', 'used', 'free'))
    for name, address, size, obj in stacks:
        address, size = int(address, 16), int(size, 16)
        if address == 0 or size < 0x100:
            continue  # not linked, or too small to be a task's stack
        data = b''
        for at in range(address, address + size, CHUNK):
            data += radio.mem_read(at, min(CHUNK, address + size - at))
        if FILL not in data[:16] and data.count(bytes([FILL])) < 16:
            print('%-20s %-18s %6d %6s %6s  (no 0xA5: the task not started)' % (name, os.path.basename(obj), size,
                                                                                  '-', '-'))
            continue
        free = len(data) - len(data.lstrip(bytes([FILL])))
        print('%-20s %-18s %6d %6d %6d' % (name, os.path.basename(obj), size, size - free, free))


if __name__ == '__main__':
    main()
