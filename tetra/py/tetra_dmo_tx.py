"""A TETRA direct mode (DMO) group call, from ETSI EN 300 396-2 / -3 and tetra_l1.py, to test the receiver: its set-up
in synchronization bursts, then the speech (TCH/S) in timeslot 1 of frames 1 .. 17 with the call's occupation in
synchronization bursts (timeslot 3 of frames 6, 12 and 18, timeslot 1 of frame 18), DM-TX CEASED at its end; the
carrier off between the bursts.

  py tetra/py/tetra_dmo_tx.py disc OUT.raw [--snr DB]      (an FM discriminator model at 38.4 kHz, as the radio's
                                                             recording)
  py tetra/py/tetra_dmo_tx.py pluto --freq HZ [--atten DB] (an ADALM-Pluto, the call over and over until Ctrl-C;
                                                             needs pyadi-iio)
  ... [--speech FILE] [--call-frames N] [--e2e] [--aie] [--late] [--data] [--frames-out FILE] [--pause S]

Transmit only where you are licensed to: the Pluto's frequency is kept to 430 - 440 MHz. By cable put 30 dB or more
between the Pluto and the radio."""
import argparse
import signal as signals
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tetra_l1 as L  # noqa: E402

SYM_RATE = 18000
MCC, MNC = 302, 1
GSSI, SOURCE = 1001, 2620001
SLOT_SYMS = 255
DELAY = 17  # a burst's symbol SN1 is symbol 18 of its slot (table 14: d = 17)

P1 = [0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1]  # 9.4.3.3.3: the preambles
P2 = [1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1]
P3 = [0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1]

DM_SETUP, DM_OCCUPIED, DM_TX_CEASED = 8, 13, 15


def dcc(mni, ssi):
    """EN 300 396-3 8.2.4: the MNI's last 6 bits, then the source address"""
    return L.bits_of(mni & 0x3F, 6) + L.bits_of(ssi, 24)


def sch_s(tn, fn, aie):
    """table 21: DMAC-SYNC in SCH/S, direct MS-MS, channel A normal mode"""
    b = L.bits_of(13, 4) + L.bits_of(0, 2) + L.bits_of(0, 2) + [0, 0] + L.bits_of(0, 2)
    b += L.bits_of(tn, 2) + L.bits_of(fn, 5) + L.bits_of(2 if aie else 0, 2)
    b += [0] * (60 - len(b))
    return b


def addresses(message, dependent, sdu):
    """from the destination address type on: the same in DMAC-SYNC's SCH/H and DMAC-DATA"""
    mni = (MCC << 14) | MNC
    b = L.bits_of(0, 2) + L.bits_of(GSSI, 24) + L.bits_of(0, 2) + L.bits_of(SOURCE, 24) + L.bits_of(mni, 24)
    return b + L.bits_of(message, 5) + dependent + sdu


def pad(b, n):
    """fill bits (a 1, then 0s) to n bits: (the block, the fill bit indication)"""
    assert len(b) <= n, len(b)
    return b + ([1] + [0] * (n - len(b) - 1) if len(b) < n else [])


def sch_h(message, countdown, e2e, circuit=0):
    """table 22, then DM-SETUP / DM-OCCUPIED (tables 31, 36; circuit: the circuit mode type, 0 speech) or
    DM-TX CEASED (table 38)"""
    if message == DM_TX_CEASED:
        dependent = L.bits_of(10, 6) + [0, 0, 0, 0, 0] + L.bits_of(0, 2)
        sdu = L.bits_of(0, 4)
    else:
        dependent = [1, 0, 0] + L.bits_of(1, 3) + [0, 0, 0] + [0, 0] + L.bits_of(circuit, 4) + [0] * 4
        dependent += L.bits_of(0, 2)
        sdu = [e2e, 1, 0, 0, 0]
    b = [0] * 10 + [1, 0] + L.bits_of(countdown, 2) + addresses(message, dependent, sdu)
    return pad(b, 124)


def stch(message, countdown, stolen_second):
    """table 23: DMAC-DATA on a stolen half slot"""
    dependent = L.bits_of(10, 6) + [0, 0, 0, 0, 0] + L.bits_of(0, 2)
    b = L.bits_of(0, 2) + [1, int(stolen_second), 0, 0] + L.bits_of(countdown, 2) + L.bits_of(0, 2)
    b += addresses(message, dependent, L.bits_of(0, 4))
    return pad(b, 124)


def dsb(tn, fn, message, countdown, e2e=0, aie=0, circuit=0):
    """table 16: the synchronization burst, 470 bits; SCH/S and SCH/H not scrambled"""
    zero = [0] * 30
    b = P3 + [0, 0] + L.F_CORR + L.bsch_block(sch_s(tn, fn, aie)) + L.Y_TRAIN
    b += L.schhd_block(sch_h(message, countdown, e2e, circuit), zero) + [0, 0]
    assert len(b) == 470
    L.phase_adjust(b, 7, 8, 126)
    return b


def dnb(bkn1, bkn2, two=False):
    """table 15: the normal burst, 470 bits (two: training sequence 2, two half slot blocks)"""
    b = (P2 if two else P1) + [0, 0] + bkn1 + (L.P_TRAIN if two else L.N_TRAIN) + bkn2 + [0, 0]
    assert len(b) == 470
    L.phase_adjust(b, 7, 8, 126)
    return b


def call(frames, e2e=0, aie=0, late=False, log_frames=None, circuit=0):
    """the call's slots in order (None: nothing sent): the set-up over 2 frames (none: late), the speech while frames
    last, DM-TX CEASED in 2 frames"""
    key = dcc((MCC << 14) | MNC, SOURCE)
    slots = []
    if not late:
        for f, countdown in ((16, 1), (17, 0)):
            slots += [dsb(tn, f, DM_SETUP, countdown, e2e, aie, circuit) for tn in range(4)]
    fn = 18
    fi = 0
    ceased = 0
    while ceased < 2:
        frame = [None] * 4
        if fn == 18:
            msg = DM_OCCUPIED if fi < len(frames) else DM_TX_CEASED
            frame[0] = dsb(0, fn, msg, 0, e2e, aie, circuit)
            frame[2] = dsb(2, fn, msg, 0, e2e, aie, circuit)
        elif fi < len(frames):
            a, b = frames[fi], frames[fi + 1] if fi + 1 < len(frames) else [0] * 137
            if log_frames is not None:
                log_frames.append((a, b))
            fi += 2
            blk = L.tch_s_block(a, b, key)
            frame[0] = dnb(blk[:216], blk[216:])
            if fn in (6, 12):
                frame[2] = dsb(2, fn, DM_OCCUPIED, 0, e2e, aie, circuit)
        else:
            frame[0] = dnb(L.schhd_block(stch(DM_TX_CEASED, 1 - ceased, True), key),
                           L.schhd_block(stch(DM_TX_CEASED, 1 - ceased, False), key), two=True)
            ceased += 1
        slots += frame
        fn = fn % 18 + 1
    return slots


def baseband(slots, fs, lead=0, tail=0):
    """complex baseband at fs (a multiple of 18 kHz): pi/4-DQPSK, root raised cosine 0.35, each burst from its phase
    reference SN0, the carrier off elsewhere; lead and tail: silent slots before and after"""
    from tetra_tx import rrc
    sps = fs // SYM_RATE
    up = np.zeros((lead + len(slots) + tail) * SLOT_SYMS * sps, complex)
    for i, bits in enumerate(slots):
        if bits is None:
            continue
        sn0 = (lead + i) * SLOT_SYMS + DELAY
        ph = 0
        up[sn0 * sps] = 1
        for k, d in enumerate(L.dphi_of(bits)):
            ph = (ph + d) % 8
            up[(sn0 + 1 + k) * sps] = np.exp(1j * np.pi / 4 * ph)
    h = rrc(0.35, sps, 8)
    n = len(up) + len(h) - 1
    size = 1 << int(np.ceil(np.log2(n)))
    y = np.fft.ifft(np.fft.fft(up, size) * np.fft.fft(h, size))
    return y[len(h) // 2:][:len(up)]


def speech_frames(path, count):
    from tetra_tx import speech_frames as from_file
    return from_file(path, 5)[:count]


def pluto(z, a):
    import adi
    if not (430e6 <= a.freq - 225e3 and a.freq + 20e3 <= 440e6):
        raise SystemExit('%.4f MHz is outside the 430 - 440 MHz kept to' % (a.freq / 1e6))
    rate = 32 * SYM_RATE
    offset = round(200000 * len(z) / rate) * rate / len(z)  # the LO's leak away; whole turns a cycle
    x = z / np.max(abs(z)) * np.exp(2j * np.pi * offset * np.arange(len(z)) / rate)
    sdr = adi.Pluto(a.uri)
    sdr.sample_rate = rate
    sdr.tx_rf_bandwidth = 1000000
    sdr.tx_lo = int(round(a.freq - offset))
    sdr.tx_hardwaregain_chan0 = a.atten
    sdr.tx_cyclic_buffer = True
    signals.signal(signals.SIGTERM, signals.default_int_handler)  # killed: the Pluto muted all the same
    try:
        sdr.tx((x * 0.7 * 2 ** 14).astype(np.complex64))
        print('transmitting on %.4f MHz, TX gain %g dB, the call every %.1f s' %
              (a.freq / 1e6, a.atten, len(z) / rate), flush=True)
        time.sleep(a.seconds) if a.seconds else signals.pause()
    except KeyboardInterrupt:
        pass
    finally:
        sdr.tx_destroy_buffer()
        sdr.tx_hardwaregain_chan0 = -89
        print('stopped')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('kind', choices=['disc', 'pluto'])
    ap.add_argument('out', nargs='?')
    ap.add_argument('--snr', type=float, default=40)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--speech', default=None, help='a codec serial file (else random frames)')
    ap.add_argument('--call-frames', type=int, default=160)
    ap.add_argument('--e2e', action='store_true', help='end-to-end encrypted, as the call says')
    ap.add_argument('--aie', action='store_true', help='air interface encryption, as the synchronization bursts say')
    ap.add_argument('--data', action='store_true', help='signalled as a data call (TCH/7.2), its slots all the same')
    ap.add_argument('--late', action='store_true', help='no set-up: the call found by its occupation')
    ap.add_argument('--frames-out', default=None, help='the speech frames sent (as tetra_tx.py)')
    ap.add_argument('--pause', type=float, default=2.0, help='silence before and after the call, seconds')
    ap.add_argument('--freq', type=float)
    ap.add_argument('--atten', type=float, default=-60)
    ap.add_argument('--seconds', type=float)
    ap.add_argument('--uri', default='usb:')
    a = ap.parse_args()
    sent = []
    slots = call(speech_frames(a.speech, a.call_frames), int(a.e2e), int(a.aie), a.late, sent, int(a.data))
    if a.frames_out:
        np.array([fa + fb for fa, fb in sent], np.uint8).tofile(a.frames_out)
    pause = int(a.pause * SYM_RATE / SLOT_SYMS)
    if a.kind == 'disc':
        from tetra_tx import disc
        fs = 1152000
        z = baseband(slots, fs, pause, pause)
        # disc() sets the noise by the mean power: the burst's, not the silence's
        power = np.mean(abs(z[abs(z) > 0.5 * np.max(abs(z))]) ** 2)
        snr = a.snr - 10 * np.log10(power / np.mean(abs(z) ** 2))
        disc(z, fs, snr, np.random.default_rng(a.seed)).tofile(a.out)
    else:
        if a.freq is None or not -89 <= a.atten <= 0:
            ap.error('pluto needs --freq, and --atten from -89 to 0')
        pluto(baseband(slots, 32 * SYM_RATE, pause, 0), a)


if __name__ == '__main__':
    main()
