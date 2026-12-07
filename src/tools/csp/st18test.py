#!/usr/bin/env python3
"""st18test.py <prog.csp> [file.wav | -rand SEED | -all | -rec] [-n SAMPLES]: run one of Creative's programs in
st18sim and compare the DAC output (ERAM 804h/805h) with a reference decoder chosen by the program ID:
  0200h Creative ADPCM 4-bit (WFM0200A.CSP), reference = the Windows 95 driver's software decoder (WFM0200.ACV)
  0006h A-law (WFM0006A.CSP), 0007h mu-law (WFM0007A.CSP), reference = G.711
Input is the data chunk of a .wav, random bytes (for ADPCM they drive clipping and both step limits) or, with -all,
every byte value twice. -rec tests recording instead (A-law and mu-law only): every 16-bit sample value goes in
through ERAM 806h/807h on vector 2 and the codes written to 802h (two per word, first in the low byte) are compared
with G.711 applied to |x| (the programs take the magnitude first, so a few negative values differ from Sun's g711.c).
Prints the first mismatch; exits 1 on a mismatch."""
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

def alaw(a):
    a ^= 0x55; t = (a & 15) << 4; e = (a & 0x70) >> 4
    t = t + 8 if e == 0 else (t + 0x108) << (e - 1)
    return t if a & 0x80 else -t

def ulaw(u):
    u = ~u & 0xFF; t = (((u & 15) << 3) + 0x84) << ((u & 0x70) >> 4)
    return 0x84 - t if u & 0x80 else t - 0x84

def lin2alaw(x):
    mask = 0xD5 if x >= 0 else 0x55
    m = min(abs(x), 32767) >> 3
    for e, top in enumerate((0x1F, 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF)):
        if m <= top: return ((e << 4) | ((m >> 1 if e < 2 else m >> e) & 15)) ^ mask
    return 0x7F ^ mask

def lin2ulaw(x):
    mask = 0xFF if x >= 0 else 0x7F
    m = (min(abs(x), 32767) >> 2) + 0x21
    for e, top in enumerate((0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF, 0x1FFF)):
        if m <= top: return ((e << 4) | (m >> (e + 1) & 15)) ^ mask
    return 0x7F ^ mask

class IO:
    def __init__(self, words):
        self.words = words; self.pos = 0; self.mail = 0; self.out = []; self.adc = 0; self.rec = []
    def read(self, a):
        if a == 0x808: return self.mail
        if a == 0x800:                       # DMA input word
            self.pos += 1
            return self.words[(self.pos - 1) % len(self.words)]
        if a in (0x806, 0x807): return self.adc & 0xFFFF   # ADC input (left, right)
        return 0
    def write(self, a, v):
        if a in (0x804, 0x805): self.out.append((a, st18sim.s16(v)))
        elif a == 0x802: self.rec += [v & 0xFF, v >> 8]

def main():
    args = sys.argv[1:]
    n = None
    if '-n' in args:
        i = args.index('-n'); n = int(args[i + 1]); del args[i:i + 2]
    rec = '-rec' in args
    if rec:
        args.remove('-rec'); data = b'\0\0'
    elif '-all' in args:
        args.remove('-all'); data = bytes(range(256)) * 2
    elif '-rand' in args:
        i = args.index('-rand'); rnd = random.Random(int(args[i + 1])); del args[i:i + 2]
        data = bytes(rnd.choice([0x77, 0x77, 0xFF, 0x7F, 0x00, 0x88, rnd.randrange(256)]) for _ in range(6000))
    elif len(args) > 1:
        w = open(args[1], 'rb').read()
        k = w.index(b'data'); data = w[k + 8:k + 8 + struct.unpack_from('<I', w, k + 4)[0]]
    else:
        print(__doc__); return 2
    words = [data[i] | data[i + 1] << 8 for i in range(0, len(data) - 1, 2)]
    prog, _, _, pid = st18dis.load(args[0])
    if rec and pid in (6, 7):
        xs = list(range(-32768, 32768))[:n]; n = len(xs) - len(xs) % 2
        ref = [(lin2alaw if pid == 6 else lin2ulaw)(x) for x in xs[:n]]
    elif pid == 0x0200 and not rec:
        ref = ref_decode([x for b in data for x in (b >> 4, b & 15)]); n = min(n or len(ref), len(words) * 4 - 8)
    elif pid in (6, 7) and not rec:
        ref = [(alaw if pid == 6 else ulaw)(b) for b in data]; n = min(n or len(ref), len(words) * 2 - 4)
    else:
        raise SystemExit('no reference for program ID %04x%s' % (pid, ' recording' if rec else ''))
    io = IO(words)
    c = st18sim.CSP(prog, io)
    c.ext_cond = {'BE3': lambda: True, 'BE5': lambda: True, 'BS0': lambda: False, 'BS1': lambda: False}

    idle = [None]
    def run(vec=None):                       # run until back in the idle loop (a branch to itself)
        if vec is not None: c.interrupt(vec)
        for _ in range(5000):
            c.step()
            if idle[0] is None and c.prog[c.pc] == 0x88000000 | c.pc << 6: idle[0] = c.pc
            if c.pc == idle[0] and not c.stack: return
        raise SystemExit('no return to the idle loop, pc %03x' % c.pc)

    run()
    for word in (0x8111, 0xE003, 0x00FF, 0x01FF):   # mailbox setup as sent by the Windows 95 driver
        io.mail = word; run(4)
    io.pos = 0
    if rec:
        for x in xs[:n]:
            io.adc = x; run(2)                       # one ADC interrupt per input sample
        bad = next((i for i, (x, y) in enumerate(zip(io.rec, ref)) if x != y), None)
        print('%d samples recorded, %d codes, first mismatch: %s, unknown: %s' % (n, len(io.rec), bad, c.unknown))
        if bad is not None:
            print('input %d: sim %02x ref %02x' % (xs[bad], io.rec[bad], ref[bad]))
        return 0 if bad is None and len(io.rec) == n else 1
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
