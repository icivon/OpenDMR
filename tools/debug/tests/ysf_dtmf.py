"""Host-side check for the YSF room command: the C4FM frames our firmware builds must be read as DTMF by
YSFGateway's CDTMF::decodeVDMode2Slice() (g4klx/YSFClients, DTMF.cpp), which is what Pi-Star and WPSD run.

    python3 tools/debug/tests/ysf_dtmf.py

No radio needed. Replicates the symbol tables in src/services/ysf_core.c, the framing/timing in ysf_radio.c and the
gateway decoder (five voice slices per frame, three equal slices to accept a digit, a digit-free frame to release it).
"""
import sys

# ysf_core.c: DTMF_VD2_SIG / DTMF_VD2_MASK / DTMF_VD2_SYM_MASK / DTMF_VD2_SYM
SIG = [0x08, 0x80, 0xC9, 0x10, 0x26, 0xA0, 0xE3, 0x31, 0xE2, 0xE6, 0xD5, 0x08, 0x88]
MASK = [0xCC, 0xCC, 0xDD, 0xDD, 0xEE, 0xEE, 0xFF, 0xFF, 0xEE, 0xEE, 0xDD, 0x99, 0x98]
SYM_MASK = [0x33, 0x33, 0x22, 0x22, 0x11, 0x11, 0x11, 0x11, 0x22, 0x66, 0x66]
SYM = {
    '0': [0x33, 0x11, 0x22, 0x02, 0x00, 0x00, 0x01, 0x11, 0x00, 0x04, 0x62],
    '1': [0x33, 0x10, 0x20, 0x20, 0x00, 0x01, 0x01, 0x10, 0x00, 0x04, 0x62],
    '2': [0x22, 0x23, 0x02, 0x02, 0x00, 0x10, 0x01, 0x01, 0x00, 0x04, 0x62],
    '3': [0x22, 0x22, 0x00, 0x20, 0x00, 0x11, 0x01, 0x00, 0x00, 0x04, 0x62],
    '4': [0x11, 0x11, 0x22, 0x02, 0x01, 0x00, 0x00, 0x11, 0x00, 0x06, 0x44],
    '5': [0x11, 0x10, 0x20, 0x20, 0x01, 0x01, 0x00, 0x10, 0x00, 0x06, 0x44],
    '6': [0x00, 0x23, 0x02, 0x02, 0x01, 0x10, 0x00, 0x01, 0x00, 0x06, 0x44],
    '7': [0x00, 0x22, 0x00, 0x20, 0x01, 0x11, 0x00, 0x00, 0x00, 0x06, 0x44],
    '8': [0x33, 0x11, 0x22, 0x02, 0x10, 0x00, 0x11, 0x11, 0x22, 0x60, 0x22],
    '9': [0x33, 0x10, 0x20, 0x20, 0x10, 0x01, 0x11, 0x10, 0x22, 0x60, 0x22],
    '#': [0x00, 0x22, 0x00, 0x20, 0x11, 0x11, 0x10, 0x00, 0x22, 0x62, 0x04],
}

FRAMES_PER_DIGIT = 4  # ysf_radio.c: DTMF_FRAMES_PER_DIGIT / DTMF_GAP_FRAMES / DTMF_LEAD_FRAMES
GAP_FRAMES = 1
LEAD_FRAMES = 10

def symbol_bytes(char):
    """The raw 13 bytes written by dtmf_vd2_symbol() into each voice channel."""
    out = [sig & mask for sig, mask in zip(SIG, MASK)]
    for i in range(11):
        k = i if i < 6 else i + 2  # bytes 6, 7 carry no symbol bits
        out[k] = (out[k] & ~SYM_MASK[i] & 0xFF) | (SYM[char][i] & SYM_MASK[i])
    return bytes(out)


def decode_symbol(ambe):
    if any((ambe[k] & MASK[k]) != SIG[k] for k in range(13)):
        return ' '
    got = [ambe[0] & SYM_MASK[0], ambe[1] & SYM_MASK[1], ambe[2] & SYM_MASK[2],
           ambe[3] & SYM_MASK[3], ambe[4] & SYM_MASK[4], ambe[5] & SYM_MASK[5],
           ambe[8] & SYM_MASK[6], ambe[9] & SYM_MASK[7], ambe[10] & SYM_MASK[8],
           ambe[11] & SYM_MASK[9], ambe[12] & SYM_MASK[10]]
    for char, value in SYM.items():
        if got == value:
            return char
    return '?'


def command_status(command):
    if command == '#':
        return 'DISCONNECT'
    if len(command) == 6 and command[0] == '#' and command[1:].isdigit():
        return 'CONNECT_YSF' if command != '#99999' else 'DISCONNECT'
    return 'NONE'


class GatewayDTMF:
    """A faithful port of CDTMF::decodeVDMode2Slice()'s state machine."""

    def __init__(self):
        self.data = ''
        self.command = ''
        self.pressed = False
        self.release_count = 0
        self.press_count = 0
        self.last_char = ' '

    def frame(self, slices, end=False):
        for ambe in slices:
            char = decode_symbol(ambe)
            if char != ' ' and not end:
                if char == self.last_char:
                    self.press_count += 1
                else:
                    self.last_char = char
                    self.press_count = 0
                if not self.pressed and self.press_count >= 3:
                    self.data += char
                    self.release_count = 0
                    self.pressed = True
            else:
                if (end or self.release_count >= 100) and self.data:
                    self.command = self.data
                    self.data = ''
                    self.release_count = 0
                self.pressed = False
                self.release_count += 1
                self.press_count = 0
                self.last_char = ' '
            status = command_status(self.command)
            if status != 'NONE':
                return status
        return 'NONE'


def frames_for(command):
    """The VD2 frames ysf_radio.c's dtmf_data() queues, as the five slices the gateway sees."""
    silence = bytes([0] * 13)
    frames = [[silence] * 5] * LEAD_FRAMES  # silence after the header, before the first digit
    for i, char in enumerate(command):
        slices = [symbol_bytes(char)] * 5
        frames += [slices] * FRAMES_PER_DIGIT
        if i + 1 < len(command):
            frames += [[silence] * 5] * GAP_FRAMES
    frames.append([silence] * 5)  # the terminator framed as VD2: end of transmission
    return frames


def run(command, expected):
    dtmf = GatewayDTMF()
    status = 'NONE'
    for i, frame in enumerate(frames_for(command)):
        status = dtmf.frame(frame, end=(i == len(frames_for(command)) - 1))
    assert status == expected, f'{command}: got {status}, expected {expected}'
    assert dtmf.command == command, f'{command}: gateway read {dtmf.command}'
    print(f'{command}: {status} ({len(frames_for(command))} frames, {len(frames_for(command)) * 100} ms)')


if __name__ == '__main__':
    for char in '0123456789#':
        assert decode_symbol(symbol_bytes(char)) == char, f'bad symbol: {char}'
    run('#12345', 'CONNECT_YSF')
    run('#99999', 'DISCONNECT')
    run('#', 'DISCONNECT')
    print('OK')
    sys.exit(0)
