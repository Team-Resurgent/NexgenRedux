#!/usr/bin/env python3
"""Writes Lantern Night's music: a ProTracker MOD whose samples and notes are all made here, so that the tune is the
engine's own to give away. Four channels: a lead that sings the tune, chords played as quick arpeggios, a bass that
walks, and drums. A short intro, then A, A', B, A, A', B and B', round again from A.

    python engine/tools/make_lantern_music.py engine/tools/cook/templates/lantern/shared/music/night.mod
"""
import math
import random
import struct
import sys

# Every looped wave joins up with itself (a whole number of cycles), and every one-shot ends at nothing, so nothing
# clicks where a loop goes round or a sound ends.


def clip(v):
    return max(-127, min(127, int(round(v))))


def lead():
    # 16 samples a cycle: an octave above the rest. A soft pulse with a little sine, warm rather than buzzy.
    n = 16 * 128
    return [clip((0.55 * (1 if (i % 16) < 7 else -1) + 0.45 * math.sin(2 * math.pi * i / 16)) * 70) for i in range(n)], 0, n


def arp():
    # A thin pulse, a quarter on: the classic chord-arpeggio sound.
    n = 16 * 128
    return [clip((1 if (i % 16) < 4 else -0.35) * 55) for i in range(n)], 0, n


def bass():
    # A saw, its corners rounded off: 64 samples a cycle, an octave below the rest, so its notes are in range.
    n = 64 * 32
    out = []
    for i in range(n):
        f = (i % 64) / 64.0
        v = sum(math.sin(2 * math.pi * k * f) / k for k in range(1, 7)) * 0.6
        out.append(clip(v * 100))
    return out, 0, n


def kick():
    n = 2400
    out, phase = [], 0.0
    for i in range(n):
        hz = 55 + 130 * math.exp(-i / 180.0)
        phase += hz / 8363.0
        fade = (1 - i / n) * math.exp(-i / 900.0)
        out.append(clip(math.sin(2 * math.pi * phase) * 120 * fade))
    return out, 0, 0


def snare():
    rnd = random.Random(3)
    n = 2200
    out = []
    for i in range(n):
        fade = (1 - i / n) * math.exp(-i / 500.0)
        tone = math.sin(2 * math.pi * i * 190 / 8363.0) * math.exp(-i / 250.0)
        out.append(clip((rnd.uniform(-1, 1) * 0.8 + tone * 0.5) * 110 * fade))
    return out, 0, 0


def hat():
    rnd = random.Random(7)
    n = 700
    out, last = [], 0.0
    for i in range(n):
        x = rnd.uniform(-1, 1)
        hp = x - last   # brighter: what changes, not what stays
        last = x
        out.append(clip(hp * 45 * (1 - i / n) * math.exp(-i / 150.0)))
    return out, 0, 0


SAMPLES = [('lead', lead(), 44), ('arp', arp(), 30), ('bass', bass(), 52), ('kick', kick(), 64), ('snare', snare(), 50), ('hat', hat(), 30)]
LEAD, ARP, BASS, KICK, SNARE, HAT = 1, 2, 3, 4, 5, 6

NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B']


def period(note):
    """'A-2', 'G#3': octave 3's C is 428, ProTracker's own C-2, the middle of what it plays."""
    name, octave = note[:-1].rstrip('-'), int(note[-1])
    k = NAMES.index(name) + (octave - 3) * 12
    return int(round(428 * 2 ** (-k / 12.0)))


def cell(note=None, sample=0, effect=0, param=0):
    p = period(note) if note else 0
    return bytes([(sample & 0xF0) | (p >> 8), p & 0xFF, ((sample & 0x0F) << 4) | effect, param])


def empty_rows():
    return [[cell(), cell(), cell(), cell()] for _ in range(64)]


# Chords a bar each: the root for the bass, and the arpeggio's steps up from it (minor 3 and 7, major 4 and 7).
A_CHORDS = [('A', 0x37), ('F', 0x47), ('C', 0x47), ('G', 0x47)]
B_CHORDS = [('D', 0x37), ('A', 0x37), ('F', 0x47), ('E', 0x47)]

# The tune: (row in the bar, note, rows held), four bars of 16 rows. The lead's notes, an octave up as it plays them.
A_TUNE = [
    [(0, 'E-3', 4), (4, 'D-3', 2), (6, 'C-3', 2), (8, 'A-2', 6), (14, 'G-2', 2)],
    [(0, 'A-2', 4), (4, 'C-3', 4), (8, 'F-3', 4), (12, 'E-3', 2), (14, 'D-3', 2)],
    [(0, 'E-3', 6), (6, 'G-3', 2), (8, 'E-3', 4), (12, 'C-3', 4)],
    [(0, 'D-3', 4), (4, 'B-2', 4), (8, 'G-2', 4), (12, 'B-2', 2), (14, 'D-3', 2)],
]
A2_TUNE = A_TUNE[:3] + [[(0, 'D-3', 2), (2, 'E-3', 2), (4, 'D-3', 2), (6, 'B-2', 2), (8, 'A-2', 8)]]
B_TUNE = [
    [(0, 'F-3', 4), (4, 'E-3', 2), (6, 'D-3', 2), (8, 'A-2', 4), (12, 'D-3', 4)],
    [(0, 'C-3', 4), (4, 'B-2', 2), (6, 'A-2', 2), (8, 'E-2', 8)],
    [(0, 'F-2', 2), (2, 'A-2', 2), (4, 'C-3', 4), (8, 'F-3', 4), (12, 'E-3', 4)],
    [(0, 'E-3', 8), (8, 'G#2', 4), (12, 'B-2', 4)],
]
B2_TUNE = B_TUNE[:3] + [[(0, 'E-3', 4), (4, 'D-3', 4), (8, 'B-2', 4), (12, 'G#2', 4)]]


def pattern(chords, tune, drums=True, lead_on=True, fill=False):
    rows = empty_rows()
    for bar in range(4):
        base = bar * 16
        root, steps = chords[bar]
        # The lead: each note, a vibrato as it is held, and a quick fade before the next.
        if lead_on and tune:
            for at, note, held in tune[bar]:
                rows[base + at][0] = cell(note, LEAD, 0xC, 44)
                for k in range(2, held):
                    rows[base + at + k][0] = cell(None, 0, 0x4, 0x34)
                if held >= 4:
                    rows[base + at + held - 1][0] = cell(None, 0, 0xA, 0x04)
        # Chords: the arpeggio on every 8th row, then running on.
        for r in range(16):
            if r % 8 == 0:
                rows[base + r][1] = cell(root + '-2', ARP, 0x0, steps)
            else:
                rows[base + r][1] = cell(None, 0, 0x0, steps)
        # The bass: root, its octave, root, and the fifth, a little pushed.
        fifth = NAMES[(NAMES.index(root) + 7) % 12]
        for r, note in [(0, root + '-2'), (3, root + '-2'), (6, root + '-3'), (8, root + '-2'), (11, fifth + ('-2' if len(fifth) == 1 else '2')), (14, root + '-3')]:
            rows[base + r][2] = cell(note, BASS, 0xC, 52 if r in (0, 8) else 40)
        # Drums: kick, hat, snare, hat; a fill at the end of the last bar if asked.
        if drums:
            for r in range(16):
                if r in (0, 7, 10):
                    rows[base + r][3] = cell('C-3', KICK, 0xC, 64)
                elif r in (4, 12):
                    rows[base + r][3] = cell('C-3', SNARE, 0xC, 52)
                elif r % 2 == 0:
                    rows[base + r][3] = cell('C-3', HAT, 0xC, 26 if r % 4 else 34)
            if fill and bar == 3:
                for r in (13, 14, 15):
                    rows[base + r][3] = cell('C-3', SNARE, 0xC, 30 + r * 2)
        else:
            for r in range(0, 16, 4):
                rows[base + r][3] = cell('C-3', HAT, 0xC, 20)
    return rows


def main(to):
    patterns = [
        pattern(A_CHORDS, None, drums=False, lead_on=False),   # 0 intro: chords, bass and a hat
        pattern(A_CHORDS, A_TUNE),                             # 1 A
        pattern(A_CHORDS, A2_TUNE, fill=True),                 # 2 A'
        pattern(B_CHORDS, B_TUNE),                             # 3 B
        pattern(B_CHORDS, B2_TUNE, fill=True),                 # 4 B'
    ]
    order = [0, 1, 2, 3, 1, 2, 3, 4]
    # Speed and tempo on the first row of the intro: 6 ticks a row at 140.
    patterns[0][0][3] = bytes([0, 0, 0x0F, 140])
    patterns[0][1][3] = bytes([0, 0, 0x0F, 6])
    head = b'lantern night'.ljust(20, b'\0')
    data = b''
    for name, (smp, loop_start, loop_len), volume in SAMPLES:
        if len(smp) % 2:
            smp.append(0)
        head += name.encode().ljust(22, b'\0') + struct.pack('>HBBHH', len(smp) // 2, 0, volume, loop_start // 2, max(1, loop_len // 2))
        data += bytes(v & 0xFF for v in smp)
    for _ in range(31 - len(SAMPLES)):
        head += b'\0' * 22 + struct.pack('>HBBHH', 0, 0, 0, 0, 1)
    head += bytes([len(order), 1]) + bytes(order).ljust(128, b'\0') + b'M.K.'
    body = b''.join(b''.join(b''.join(row) for row in p) for p in patterns)
    song = head + body + data
    open(to, 'wb').write(song)
    print(to, len(song), 'bytes')


if __name__ == '__main__':
    main(sys.argv[1])
