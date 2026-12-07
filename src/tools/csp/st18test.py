#!/usr/bin/env python3
"""st18test.py <prog.csp> [file.wav | -rand SEED | -all | -rec] [-n SAMPLES]: run one of Creative's programs in
st18sim and compare the DAC output (ERAM 804h/805h) with a reference decoder chosen by the program ID:
  0200h Creative ADPCM 4-bit (WFM0200A.CSP), reference = the Windows 95 driver's software decoder (WFM0200.ACV)
        with the CSP's predictor leak, pred*(1-2^-12) + d
  0006h A-law (WFM0006A.CSP), 0007h mu-law (WFM0007A.CSP), reference = G.711
  IMA ADPCM (WFM0011A.CSP, format tag 0011h in the desc chunk): recording only, see -rec
  1234h PCM effects (WFM0001A.CSP): no arguments; tests PCM pass-through, the VU minimum/maximum, mailbox
        reads (D2xx X, D4xx Y, answer through vector 5) and writes (00LL then AAHH: X[AA] = HHLL)
Input is the data chunk of a .wav, random bytes (for ADPCM they drive clipping and both step limits) or, with -all,
every byte value twice. -rec tests recording instead. Creative ADPCM: a generated signal with full-scale square
waves goes in through 806h on vector 2 and the 802h words (four codes, first in the high nibble of the low byte)
are compared with the driver's encoder (WFM0200.ACV, with the CSP's overflow rule). A-law and mu-law: every
16-bit sample value goes in through ERAM 806h/807h on vector 2 and the codes written to 802h (two per word, first
in the low byte) are compared with G.711 applied to |x| (the programs take the magnitude first, so a few negative
values differ from Sun's g711.c).
IMA (-rec, optionally -mono): the init chunk runs first, mailbox 81h (data 0 stereo, 1 mono) and 80h start
recording, the program skips 100 samples and then writes Microsoft IMA ADPCM blocks; the reference encodes
generated test signals the same way (the header index is the index after coding the header sample, then the
predictor is reset to it).
Prints the first mismatch; exits 1 on a mismatch."""
import math, os, sys, struct, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import st18sim, st18dis

STEPMUL = [230, 230, 230, 230, 307, 409, 512, 614]

def ref_decode(nibbles, pred=0, step=0x1FF, leak=True):
    out = []
    for n in nibbles:
        d = 0
        if n & 4: d += step
        if n & 2: d = min(d + (step >> 1), 0x7FFF)
        if d < 0x7FFF and n & 1: d = min(d + (step >> 2), 0x7FFF)
        if d < 0x7FFF: d = min(d + (step >> 3), 0x7FFF)
        if n & 8: d = -d
        if leak: pred = max(-32768, min(32767, (pred * 0xFFF0 + (d << 16)) >> 16))   # CSP: pred*(1-2^-12) + d
        else: pred = max(-32768, min(32767, pred + d))
        p = step * STEPMUL[n & 7]
        step = 0x7FFF if p >= 0x800000 else 0x1FF if p < 0x20000 else (p >> 8) & 0xFFFF
        out.append(pred)
    return out

def ref_encode(samples, pred=0, step=0x1FF):
    """Creative ADPCM 4-bit encoder as WFM0200A runs it: the Windows 95 driver's encoder (WFM0200.ACV 2:1C18),
    except that a difference beyond 16 bits saturates and takes the normal path (the driver emits code 7/F
    and moves its predictor by 1.75 steps there, which its own decoder does not follow), and no leak."""
    out = []
    for x in samples:
        diff = max(-32767, min(32767, x - pred)); s = step; n = 0
        if diff < 0: diff = -diff; n = 8
        d = 0
        for bit in (4, 2, 1):
            if diff >= s: n |= bit; diff -= s; d += s
            s >>= 1
        d = min(d + s, 0x7FFF)
        pred = max(-32768, min(32767, pred - d if n & 8 else pred + d))
        p = step * STEPMUL[n & 7]
        step = 0x7FFF if p >= 0x800000 else 0x1FF if p < 0x20000 else (p >> 8) & 0xFFFF
        out.append(n)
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

IMA_STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88,
            97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
            724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660,
            4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
            18500, 20350, 22385, 24623, 27086, 29794, 32767]

def ima_code(x, st):
    """Encode one sample; st = [predictor, index], updated in place."""
    pred, index = st
    step = IMA_STEP[index]; diff = x - pred; code = 0
    if diff < 0: code = 8; diff = -diff
    vd = step >> 3
    for bit in (4, 2, 1):
        if diff >= step: code |= bit; diff -= step; vd += step
        step >>= 1
    pred = pred - vd if code & 8 else pred + vd
    st[0] = max(-32768, min(32767, pred))
    st[1] = max(0, min(88, index + (-1, -1, -1, -1, 2, 4, 6, 8)[code & 7]))
    return code

def ima_blocks(chans, start, align):
    """Microsoft IMA ADPCM blocks of `align` bytes from sample `start` on, as the CSP program writes them."""
    nch = len(chans); nb = (align - 4 * nch) * 2 // nch + 1
    st = [[0, 0] for _ in chans]; out = bytearray(); pos = start
    while pos + nb <= len(chans[0]):
        codes = []
        for ch, src in enumerate(chans):
            ima_code(src[pos], st[ch]); st[ch][0] = src[pos]
            out += (src[pos] & 0xFFFF).to_bytes(2, 'little') + bytes([st[ch][1], 0])
            codes.append([ima_code(x, st[ch]) for x in src[pos + 1:pos + nb]])
        for k in range(0, nb - 1, 8):
            for ch in range(nch):
                cs = codes[ch][k:k + 8]
                out += bytes(cs[j] | cs[j + 1] << 4 for j in range(0, 8, 2))
        pos += nb
    return out

class IO:
    def __init__(self, words):
        self.words = words; self.pos = 0; self.mail = 0; self.out = []; self.adc = 0; self.rec = []
        self.rec803 = False                  # IMA stereo: 803h carries the second word of each pair
        self.mout = []                       # words written to the mailbox
    def read(self, a):
        if a == 0x808: return self.mail
        if a in (0x800, 0x801):              # DMA input word (WFM0001A reads a pair through 800h, 801h)
            self.pos += 1
            return self.words[(self.pos - 1) % len(self.words)]
        if a == 0x806: return self.adc & 0xFFFF            # ADC input left
        if a == 0x807: return getattr(self, 'adc_r', self.adc) & 0xFFFF
        return 0
    def write(self, a, v):
        if a in (0x804, 0x805): self.out.append((a, st18sim.s16(v)))
        elif a == 0x808: self.mout.append(v)
        elif a == 0x802 or a == 0x803 and self.rec803: self.rec += [v & 0xFF, v >> 8]   # record output

def main():
    args = sys.argv[1:]
    n = None
    if '-n' in args:
        i = args.index('-n'); n = int(args[i + 1]); del args[i:i + 2]
    mono = '-mono' in args
    if mono: args.remove('-mono')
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
    elif args and os.path.exists(args[0]) and st18dis.load(args[0])[3] == 0x1234:
        data = b'\0\0'                       # PCM effects test needs no input
    else:
        print(__doc__); return 2
    words = [data[i] | data[i + 1] << 8 for i in range(0, len(data) - 1, 2)]
    prog, _, _, pid = st18dis.load(args[0])
    raw = open(args[0], 'rb').read()
    chunks = st18dis.riff_chunks(raw) if raw[:4] == b'RIFF' else {}
    tag = struct.unpack_from('<H', chunks['desc'], 2)[0] if 'desc' in chunks else None
    if pid == 0x1234:
        return pcm_fx(args[0], prog, chunks)
    if rec and tag == 0x11:
        return ima_rec(args[0], prog, chunks, mono, n or 12000)
    if rec and pid in (6, 7):
        xs = list(range(-32768, 32768))[:n]; n = len(xs) - len(xs) % 2
        ref = [(lin2alaw if pid == 6 else lin2ulaw)(x) for x in xs[:n]]
    elif rec and pid == 0x0200:
        rnd = random.Random(3); n = (n or 20000) & ~3
        xs = [int(12000 * math.sin(i / 9.0) + 6000 * math.sin(i / 2.3)) + rnd.randrange(-300, 300) for i in range(n)]
        for i in range(n // 3, n // 3 + 400): xs[i] = 32767 if i & 32 else -32768   # saturation, difference overflow
        nib = ref_encode(xs)
        ref = [nib[i] << 4 | nib[i + 1] for i in range(0, n, 2)]   # word = (n0 n1) (n2 n3), low byte first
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
        print('%d samples recorded, %d bytes, first mismatch: %s, unknown: %s' % (n, len(io.rec), bad, c.unknown))
        if bad is not None:
            print('input %d: sim %02x ref %02x' % (xs[bad], io.rec[bad], ref[bad]))
        return 0 if bad is None and len(io.rec) == len(ref) else 1
    for _ in range(n): run(3)                        # one sample tick per output sample

    left = [v for a, v in io.out if a == 0x804]
    right = [v for a, v in io.out if a == 0x805]
    bad = next((i for i, (x, y) in enumerate(zip(left, ref)) if x != y), None)
    print('%d samples, left == right: %s, first mismatch: %s, unknown: %s' % (len(left), left == right, bad, c.unknown))
    if bad is not None:
        print('sim', left[max(0, bad - 4):bad + 4]); print('ref', ref[max(0, bad - 4):bad + 4])
    return 0 if bad is None and left == right and len(left) == n else 1

def pcm_fx(path, prog, chunks):
    rnd = random.Random(1); n = 400
    words = [rnd.randrange(65536) for _ in range(2 * n)]
    io = IO(words)
    c = st18sim.CSP(prog, io)
    c.ext_cond = {'BE3': lambda: True, 'BE5': lambda: True, 'BS0': lambda: False, 'BS1': lambda: False}
    def run(vec=None):
        if vec is not None: c.interrupt(vec)
        for _ in range(20000):
            c.step()
            if c.prog[c.pc] == 0x88000000 | c.pc << 6 and not c.stack: return
        raise SystemExit('no return to the idle loop, pc %03x' % c.pc)
    ip, _, _, _ = st18dis.load(path, 'init')
    c.prog = ip + [0] * (512 - len(ip)); run()
    c.prog = prog + [0] * (512 - len(prog)); c.pc = 0; c.stack = []; run()
    def mail(word):                          # command on vector 4, answer word on vector 5
        io.mail = word; run(4); io.mout = []; run(5); return io.mout[-1] if io.mout else None
    io.pos = 0
    for _ in range(n): run(3)                # sample tick: two DMA words in, two DAC words out
    errs = []
    if [v for _, v in io.out] != [st18sim.s16(v) for v in words]: errs.append('pass-through')
    s16 = st18sim.s16
    for ch in (0, 1):
        xs = [s16(v) for v in words[ch::2]]
        for k, want in enumerate((xs[-1], min(xs), max(xs))):
            got = mail(0xD212 + 3 * ch + k)
            if got != want & 0xFFFF: errs.append('VU X[%02x] %s want %04x' % (0x12 + 3 * ch + k, got, want & 0xFFFF))
    if mail(0xD401) != words[2 * n - 1]: errs.append('Y[1] read')
    mail(0x0034); mail(0x0912)               # X[09] = 1234h
    if mail(0xD209) != 0x1234: errs.append('X write')
    print('PCM effects: %d samples, errors: %s, unknown: %s' % (n, errs or 'none', c.unknown))
    return 1 if errs else 0

def ima_rec(path, prog, chunks, mono, n):
    import math
    rnd = random.Random(5)
    L = [int(9000 * math.sin(i / 7.0) + rnd.randrange(-500, 500)) for i in range(n)]
    R = [int(15000 * math.sin(i / 3.1) * math.sin(i / 300.0)) for i in range(n)]
    io = IO([0]); io.rec803 = not mono
    c = st18sim.CSP(prog, io)
    c.ext_cond = {'BE3': lambda: True, 'BE5': lambda: True, 'BS0': lambda: False, 'BS1': lambda: False}
    def run(vec=None):
        if vec is not None: c.interrupt(vec)
        for _ in range(20000):
            c.step()
            if c.prog[c.pc] == 0x88000000 | c.pc << 6 and not c.stack: return c.pc
        raise SystemExit('no return to the idle loop, pc %03x' % c.pc)
    if 'init' in chunks:                     # init program first; data RAM stays for the main program
        ip, _, _, _ = st18dis.load(path, 'init')
        c.prog = ip + [0] * (512 - len(ip)); run()
        c.prog = prog + [0] * (512 - len(prog)); c.pc = 0; c.stack = []
    run()
    for word in (0x8101 if mono else 0x8100, 0x8000):   # configure (stereo/mono), start recording
        io.mail = word; run(4)
    first = None
    for i in range(n):
        io.adc = L[i]; io.adc_r = L[i] if mono else R[i]
        k = len(io.rec); run(2)
        if first is None and len(io.rec) > k: first = i
    best = None
    for align in (256, 512, 1024, 2048):
        ref = ima_blocks([L] if mono else [L, R], first, align)
        m = min(len(ref), len(io.rec))
        bad = next((k for k in range(m) if ref[k] != io.rec[k]), None)
        if '-v' in sys.argv: print('  block %d: first mismatch %s' % (align, bad))
        score = m + 1 if bad is None else bad
        if best is None or score > best[3]: best = (align, bad, m, score)
    align, bad, m, _ = best
    print('IMA %s: output from sample %s, %d bytes, block %d: compared %d, first mismatch: %s, unknown: %s'
          % ('mono' if mono else 'stereo', first, len(io.rec), align, m, bad, c.unknown))
    return 0 if bad is None and m >= 2 * align else 1

if __name__ == '__main__':
    sys.exit(main())
