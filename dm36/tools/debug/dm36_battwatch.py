#!/usr/bin/env python3
"""Watch the DM-36's battery ADC: the raw count behind the displayed voltage.

services/battery.c turns ADC channel 2's count into volts with ADC_PER_VOLT_X100 = 82, the DM-32's
figure, which has never been measured on the DM-36. The register is read here instead of the
firmware's adc_read_battery(): ADC_DATA_CD (0x140D0034, channel 2 in bits 9:0) is rewritten by the
firmware's own sample once a second, so no symbol of the flashed ELF is needed and a firmware that
does not match build/opendmr_dm36.elf is safe to read.

Put a meter on the battery (or on the pack's terminals, the radio on) and pass its reading as --ref:
the counts per volt follows, and so does the error of the present constant.

  py dm36/tools/debug/dm36_battwatch.py                         20 s of readings
  py dm36/tools/debug/dm36_battwatch.py --ref 7.95               with the meter's reading
  py dm36/tools/debug/dm36_battwatch.py --secs 60 --interval 1   a minute, once a second
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(REPO, 'tools', 'debug'))
from dm32dbg import Radio  # noqa: E402

REG_DATA_CD = 0x140D0034  # ADC_DATA_CD: channel 2 (battery) in bits 9:0
PER_VOLT = 82            # ADC_PER_VOLT_X100 (services/battery.c): counts per volt


def volts(raw, per_volt=PER_VOLT):
    return raw / float(per_volt)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default='/dev/ttyUSB0')
    ap.add_argument('--secs', type=float, default=20)
    ap.add_argument('--interval', type=float, default=1)
    ap.add_argument('--ref', type=float, help='the meter\'s reading, V (for the counts per volt)')
    args = ap.parse_args()

    radio = Radio(args.port)
    print('ADC_DATA_CD at %08x, %.0f s: raw, then the volts %d counts/V gives' % (REG_DATA_CD, args.secs, PER_VOLT))
    readings = []
    end = time.time() + args.secs
    while time.time() < end:
        raw = radio.value_read(REG_DATA_CD, 2) & 0x3FF
        readings.append(raw)
        print('%s raw=%4d  %.2f V%s' % (time.strftime('%H:%M:%S'), raw, volts(raw),
                                       ('  (%.2f V at the meter: %+.1f %%)' % (args.ref, 100 * (volts(raw) / args.ref - 1)))
                                       if args.ref else ''), flush=True)
        time.sleep(args.interval)

    if not readings:
        raise SystemExit('no readings')
    raw = sum(readings) / float(len(readings))
    print('--- %d readings: mean raw %.1f, spread %d..%d, %.2f V at %d counts/V'
          % (len(readings), raw, min(readings), max(readings), volts(raw), PER_VOLT))
    if args.ref:
        ppv = raw / args.ref
        print('    %.3f V at the meter -> %.1f counts per volt (the DM-36 figure for ADC_PER_VOLT_X100),'
              % (args.ref, ppv))
        print('    and %.0f counts per volt differ from %d by %+.1f %%, i.e. %+.0f mV at this charge'
              % (ppv, PER_VOLT, 100 * (PER_VOLT / ppv - 1), 1000 * (volts(raw) - args.ref)))


if __name__ == '__main__':
    main()
