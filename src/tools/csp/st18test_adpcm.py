#!/usr/bin/env python3
"""st18test_adpcm.py <WFM0200A.CSP> [file.wav | -rand SEED] [-n SAMPLES]: run Creative's Creative ADPCM 4-bit
playback program in st18sim and compare the DAC output (ERAM 804h/805h) with the software decoder of the Windows 95
driver (WFM0200.ACV). Input is the data chunk of a Creative ADPCM .wav or random bytes that drive clipping and both
step limits. Prints the first mismatch; exits 1 on a mismatch."""
import os, sys, struct, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import st18sim, st18dis

STEPMUL = [230, 230, 230, 230, 307, 409, 512, 614]

def ref_decode(nibbles, pred=0, step=0x1FF):
    out = []
    for n in nibbles:
        d = 0
        if n & 4: d += step
        if n & 2: d = min(d + (step >> 1), 0x7FFF)
        if d < 0x7FFF and n & 1: d = min(d + (step >> 2), 0x7FFF)
        if d < 0x7FFF: d = min(d + (step >> 3), 0x7FFF)
        if n & 8: d = -d
        pred = max(-32768, min(32767, pred + d))
        p = step * STEPMUL[n & 7]
        step = 0x7FFF if p >= 0x800000 else 0x1FF if p < 0x20000 else (p >> 8) & 0xFFFF
        out.append(pred)
    return out

class IO:
    def __init__(self, words):
        self.words = words; self.pos = 0; self.last = 0; self.mail = 0; self.out = []
    def read(self, a):
        if a == 0x808: return self.mail
        if a == 0x800:                       # DMA input word
            self.last = self.words[self.pos % len(self.words)]; self.pos += 1
            return self.last
        if a == 0x801: return self.last      # read after each 800h read; must not consume input
        return 0
    def write(self, a, v):
        if a in (0x804, 0x805): self.out.append((a, st18sim.s16(v)))

def main():
    args = sys.argv[1:]
    n = None
    if '-n' in args:
        i = args.index('-n'); n = int(args[i + 1]); del args[i:i + 2]
    if '-rand' in args:
        i = args.index('-rand'); rnd = random.Random(int(args[i + 1])); del args[i:i + 2]
        data = bytes(rnd.choice([0x77, 0x77, 0xFF, 0x7F, 0x00, 0x88, rnd.randrange(256)]) for _ in range(6000))
    elif len(args) > 1:
        w = open(args[1], 'rb').read()
        k = w.index(b'data'); data = w[k + 8:k + 8 + struct.unpack_from('<I', w, k + 4)[0]]
    else:
        print(__doc__); return 2
    words = [data[i] | data[i + 1] << 8 for i in range(0, len(data) - 1, 2)]
    ref = ref_decode([x for b in data for x in (b >> 4, b & 15)])
    n = min(n or len(ref), len(words) * 4 - 8)

    prog, _, _, _ = st18dis.load(args[0])
    io = IO(words)
    c = st18sim.CSP(prog, io)
    c.ext_cond = {'BE3': lambda: True, 'BE5': lambda: True, 'BS0': lambda: False, 'BS1': lambda: False}

    def run(vec=None):                       # run until back in the idle loop at 038h
        if vec is not None: c.interrupt(vec)
        for _ in range(5000):
            c.step()
            if c.pc == 0x38 and not c.stack: return
        raise SystemExit('no return to the idle loop, pc %03x' % c.pc)

    run()
    for word in (0x8111, 0xE003, 0x00FF, 0x01FF):   # mailbox setup as sent by the Windows 95 driver
        io.mail = word; run(4)
    io.pos = 0
    for _ in range(n): run(3)                        # one sample tick per output sample

    left = [v for a, v in io.out if a == 0x804]
    right = [v for a, v in io.out if a == 0x805]
    bad = next((i for i, (x, y) in enumerate(zip(left, ref)) if x != y), None)
    print('%d samples, left == right: %s, first mismatch: %s, unknown: %s' % (len(left), left == right, bad, c.unknown))
    if bad is not None:
        print('sim', left[max(0, bad - 4):bad + 4]); print('ref', ref[max(0, bad - 4):bad + 4])
    return 0 if bad is None and left == right and len(left) == n else 1

if __name__ == '__main__':
    sys.exit(main())
