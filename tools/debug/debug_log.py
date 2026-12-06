"""The radio's debug log (src/services/debug_log.h): the lines the firmware printed into the data flash where something
failed, oldest first. Plain cable reads ('R' area 11): any build, no ELF needed.

  py tools/debug/debug_log.py COM6                  printed
  py tools/debug/debug_log.py COM6 --save log.txt   also saved (to attach to an issue)
"""
import argparse
import struct
import sys
import time

import serial

BASE = 0x68C000
SECTORS = 80
SECTOR = 4096
HEAD = 16
AREA = 11
CHUNK = 1024


def read(port, address, length):
    out = b''
    while len(out) < length:
        n = min(CHUNK, length - len(out))
        for _ in range(3):
            port.reset_input_buffer()
            port.write(b'R' + bytes([AREA]) + struct.pack('>IH', address + len(out), n))
            got, end = b'', time.time() + 2.0
            while time.time() < end and len(got) < 3 + n and got[:1] != b'-':
                got += port.read(max(1, port.in_waiting))
            if got[:1] == b'R' and len(got) >= 3 + n:
                out += got[3:3 + n]
                break
            time.sleep(0.1)
        else:
            sys.exit('no answer at 0x%X (a firmware without the debug log, or the radio busy)' % (address + len(out)))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('port')
    ap.add_argument('--save')
    args = ap.parse_args()
    port = serial.Serial(args.port, 115200, timeout=0.2)

    texts = []
    for s in range(SECTORS):
        head = read(port, BASE + s * SECTOR, HEAD)
        if head[:4] == b'ODLG' and head[8:9] == b'T':
            texts.append((struct.unpack('<I', head[4:8])[0], s))
    lines = []
    for number, s in sorted(texts):
        data = read(port, BASE + s * SECTOR + HEAD, SECTOR - HEAD)
        end = data.find(b'\xff')
        lines.append(data[:end if end >= 0 else len(data)].decode('utf-8', 'replace'))
    text = ''.join(lines)
    print(text if text else '(the debug log is empty)', end='' if text.endswith('\n') else '\n')
    if args.save:
        with open(args.save, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        print('saved to %s' % args.save)


if __name__ == '__main__':
    main()
