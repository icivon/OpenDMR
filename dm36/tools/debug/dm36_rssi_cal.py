#!/usr/bin/env python3
"""DM-36 RSSI calibration against a signal generator.

Put a signal generator on the radio's antenna jack (coax, no antenna), FM unmodulated carrier or 1 kHz tone.
The script tunes the radio (RAM only, restored at the end) with the squelch open and asks for the generator's
output level at each step. It averages the raw reading (0x67 bits 8:0 halved, 1 dB counts) and prints the offset
raw - generator_dbm, i.e. the number K in dBm = raw - K.

  .venv/bin/python dm36/tools/debug/dm36_rssi_cal.py --freq 439.85 --band uhf --out cal_uhf.csv
  .venv/bin/python dm36/tools/debug/dm36_rssi_cal.py --freq 145.000 --band vhf --out cal_vhf.csv

At each level type the signal generator's output in dBm and press Enter (empty line skips, q ends).
Readings within a couple of dB of the noise floor are noise-limited: their offset will look too small.
"""

import argparse
import csv
import os
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
sys.path.insert(0, os.path.join(REPO, 'tools', 'debug'))

from dm32dbg import Radio, Symbols

FIELDS = ("signal_shown", "signal_raw", "noise_raw")


def parse_kv(text):
    return dict(line.split('=', 1) for line in text.decode(errors='replace').splitlines() if '=' in line)


def parse_words(text):
    out = {}
    for word in text.split():
        if '=' in word:
            k, v = word.split('=', 1)
            out[k] = v
    return out


class ChannelRestore:
    """Remember the current FM channel's settings and put them back when the script ends."""

    def __init__(self, radio):
        ch = parse_kv(radio.cli('state channel'))
        use = parse_words(ch.get('use', ''))
        on_mode = ch.get('on_mode', '')
        self.on_rx = ch.get('on_rx')
        self.on_tx = ch.get('on_tx')
        self.mode = ch.get('mode')
        self.sql = use.get('sql', '0')
        self.bw = use.get('bw', '12.5')
        self.power = use.get('power', '0')
        self.ts = use.get('ts', '1')
        self.tg = use.get('tg', '0')
        mode_head, _, rest = on_mode.partition(' ')
        self.tones = parse_words(rest)
        self.radio = radio
        if self.mode != 'FM':
            raise SystemExit('this calibration needs an FM channel on the screen (the current channel is %s)' % self.mode)

    def restore(self):
        keys = ['rx=%s' % self.on_rx, 'tx=%s' % self.on_tx, 'mode=%s' % self.mode,
                'sql=%s' % self.sql, 'bw=%s' % self.bw,
                'rx_tone=%s' % self.tones.get('rx_tone', 'none'),
                'tx_tone=%s' % self.tones.get('tx_tone', 'none')]
        try:
            self.radio.cli('set ' + ' '.join(keys))
        except Exception as e:  # a test may be cut short; the channel is back on its next load anyway
            print('could not restore the channel (%s); reload it or reboot the radio' % e)

    def tune(self, mhz, bw):
        rx = int(round(mhz * 100000))  # 10 Hz units
        self.radio.cli('set rx=%d tx=%d mode=FM sql=1 bw=%s rx_tone=none tx_tone=none' % (rx, rx, bw))
        time.sleep(0.4)


def sample(radio, addresses, n, interval):
    shown, raw, noise = [], [], []
    for _ in range(n):
        shown.append(radio.mem_read(addresses['signal_shown'], 1)[0])
        raw.append(radio.mem_read(addresses['signal_raw'], 1)[0])
        noise.append(radio.mem_read(addresses['noise_raw'], 1)[0])
        time.sleep(interval)
    return {
        'shown_mean': statistics.mean(shown),
        'shown_min': min(shown),
        'shown_max': max(shown),
        'raw_mean': statistics.mean(raw),
        'raw_min': min(raw),
        'raw_max': max(raw),
        'noise_mean': statistics.mean(noise),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default='/dev/ttyUSB0')
    ap.add_argument('--elf', default=os.path.join(REPO, 'src', 'build', 'opendmr_dm36.elf'))
    ap.add_argument('--freq', type=float, required=True, help='generator frequency in MHz, e.g. 439.85')
    ap.add_argument('--band', choices=('vhf', 'uhf'), required=True)
    ap.add_argument('--bw', default='12.5', choices=('12.5', '25'))
    ap.add_argument('--samples', type=int, default=25)
    ap.add_argument('--interval', type=float, default=0.04)
    ap.add_argument('--levels', default='-110,-100,-90,-80,-70,-60,-50,-40,-30,-20')
    ap.add_argument('--out', default=None, help='CSV file to append the readings to')
    args = ap.parse_args()

    symbols = Symbols(args.elf)
    addresses = {name: symbols.resolve(name) for name in FIELDS}
    radio = Radio(args.port)
    restore = ChannelRestore(radio)
    out_path = args.out or os.path.join(REPO, 'dm36', 'rssi_cal_%s.csv' % args.band)

    print('Tuning the radio to %.3f MHz FM %s kHz, squelch open (RAM only).' % (args.freq, args.bw))
    restore.tune(args.freq, args.bw)
    try:
        base = sample(radio, addresses, max(5, args.samples // 2), args.interval)
        print('Noise floor right now: shown %.1f (raw %.1f), noise %.1f'
              % (base['shown_mean'], base['raw_mean'], base['noise_mean']))
        print('Set the generator to %.3f MHz, FM unmodulated carrier (or 1 kHz tone), coax straight to the antenna jack.' % args.freq)
        print('Type each output level in dBm when it is settled; empty line skips, q ends.\n')

        new_file = not os.path.exists(out_path) or os.path.getsize(out_path) == 0
        f = open(out_path, 'a', newline='')
        writer = csv.writer(f)
        if new_file:
            writer.writerow(['band', 'freq_mhz', 'gen_dbm', 'shown_mean', 'shown_min', 'shown_max',
                             'raw_mean', 'raw_min', 'raw_max', 'noise_mean', 'offset_raw_minus_dbm'])
        rows = []
        for level_text in args.levels.split(','):
            level_text = level_text.strip()
            if not level_text:
                continue
            try:
                gen = float(level_text)
            except ValueError:
                continue
            while True:
                answer = input('Generator set to %s dBm? [Enter to sample / s to skip / q to end] ' % level_text).strip().lower()
                if answer == 'q':
                    raise EOFError
                if answer == 's':
                    break
                if answer == '':
                    s = sample(radio, addresses, args.samples, args.interval)
                    offset = s['shown_mean'] - gen
                    note = '  (noise-limited)' if (s['shown_mean'] - base['shown_mean']) < 2.5 else ''
                    print('  gen %6.1f dBm -> shown %5.1f (%d..%d), raw %5.1f, noise %4.1f  => dBm = raw - %.1f%s'
                          % (gen, s['shown_mean'], s['shown_min'], s['shown_max'], s['raw_mean'],
                             s['noise_mean'], offset, note))
                    writer.writerow([args.band, '%.3f' % args.freq, gen, '%.2f' % s['shown_mean'],
                                     s['shown_min'], s['shown_max'], '%.2f' % s['raw_mean'],
                                     s['raw_min'], s['raw_max'], '%.1f' % s['noise_mean'], '%.2f' % offset])
                    f.flush()
                    rows.append((gen, s['shown_mean'], note))
                    break
                print('  enter a number, Enter, s or q')
            if answer == 'q':
                break
    except (EOFError, KeyboardInterrupt):
        pass
    finally:
        try:
            f.close()
        except Exception:
            pass
        restore.restore()
        print('\nChannel restored; readings saved to %s' % out_path)

    valid = [(g, sh) for g, sh, note in rows if not note]
    if valid:
        offsets = sorted(sh - g for g, sh in valid)
        print('Offset raw - gen (valid points): %s' % ', '.join('%.1f' % o for o in offsets))
        print('Median offset: %.1f dB (%d points sent to %s)'
              % (statistics.median(offsets), len(valid), out_path))
    elif rows:
        print('No valid points above the noise floor (raise the generator level).')
    else:
        print('No samples recorded.')


if __name__ == '__main__':
    main()