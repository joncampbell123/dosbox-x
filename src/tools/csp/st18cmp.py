#!/usr/bin/env python3
"""st18cmp.py [-n TICKS] <prog.csp>...: run Creative's CSP programs on both ST18932 models, the Python one
(st18sim.py) and the C++ one in DOSBox-X (src/hardware/sb16_csp.cpp, built here with st18run.cpp in a temporary
directory), and compare the machine state after every instruction and every I/O write.

The scenario per program: the init chunk if there is one, the main program up to its idle loop, mailbox commands
(the Windows driver's setup words, IMA's start, WFM0001A's QSound/volume writes), then TICKS sample ticks with
random DMA and ADC words (vector 3, then vector 2, mailbox reads in between). Exits 1 on the first difference."""
import os, random, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import st18sim, st18dis

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
COND_CODE = {name: code for code, name in st18dis.COND.items()}

def scenario(path, ticks, seed):
    raw = open(path, 'rb').read()
    chunks = st18dis.riff_chunks(raw) if raw[:4] == b'RIFF' else {}
    main, _, _, pid = st18dis.load(path)
    tag = int.from_bytes(chunks['desc'][2:4], 'little') if 'desc' in chunks else None
    rnd = random.Random(seed)
    sc = ['trace 1', 'cond 4 1', 'cond 3 1', 'cond 1 1', 'cond c 0', 'cond d 0']   # BE3 BE5 BE6 set, BS0 BS1 clear
    sc.append('dma ' + ' '.join('%x' % rnd.randrange(65536) for _ in range(997)))
    if 'init' in chunks:
        init, _, _, _ = st18dis.load(path, 'init')
        sc += ['prog ' + ' '.join('%x' % w for w in init), 'run']
    sc += ['prog ' + ' '.join('%x' % w for w in main), 'run']
    if tag == 0x11: mails = [0x8100, 0x8000]
    elif pid == 0x1234: mails = [0x0000, 0x0180, 0x0000, 0x0680, 0x00ff, 0x077f, 0x0000, 0x0840, 0x0000, 0x1880]
    else: mails = [0x8111, 0xE003, 0x00FF, 0x01FF]
    for m in mails: sc += ['mail %x' % m, 'irq 4', 'run']
    for t in range(ticks):
        sc += ['adc %x %x' % (rnd.randrange(65536), rnd.randrange(65536)), 'irq 3', 'run', 'irq 2', 'run']
        if t % 50 == 49:
            sc += ['mail %x' % (0xD200 | rnd.randrange(0x20)), 'irq 4', 'run', 'irq 5', 'run']
    return sc

def run_python(sc):
    out = []
    class IO:
        dma = []; pos = 0; adc = (0, 0); mail = 0
        def read(self, a):
            if a in (0x800, 0x801):
                if not self.dma: return 0
                v = self.dma[self.pos % len(self.dma)]; self.pos += 1; return v
            if a == 0x806: return self.adc[0]
            if a == 0x807: return self.adc[1]
            if a == 0x808: return self.mail
            return 0
        def write(self, a, v): out.append('W %03x %04x' % (a, v))
    io = IO(); c = st18sim.CSP([], io); conds = {}
    c.ext_cond = {name: (lambda name=name: conds.get(COND_CODE[name], False))
                  for name in ('BE3', 'BE4', 'BE5', 'BE6', 'BS0', 'BS1', 'BS2', 'RDYOIN')}
    trace = False
    def state():
        f = c.fl
        s = 'S %03x %08x %08x %08x %08x %04x %04x %04x' % (c.pc, c.A, c.B, c.D, c.P, c.T, c.M & 0xFFFF, c.N & 0xFFFF)
        s += ''.join(' %03x' % (c.ptr[k] & 0xFFFF) for k in ('X0', 'X1', 'Y0', 'Y1', 'E0', 'E1', 'C0', 'C1'))
        s += ' ' + ''.join(str(f[k]) for k in ('SR', 'SI', 'CR', 'CI', 'Z', 'OVF', 'MOVF'))
        s += ' %02x %d' % (c.S, len(c.F)) + ''.join(' %08x' % v for v in c.F)
        s += ' %d' % len(c.stack) + ''.join(' %03x' % v for v in c.stack)
        if c.lc: s += ' L%03x/%x/%x' % (c.lc['start'], c.lc['len'], c.lc['rep'])
        return s
    for line in sc:
        op, *v = line.split(); v = [int(x, 16) for x in v]
        if op == 'prog': c.prog = v + [0] * (512 - len(v)); c.pc = 0; c.stack = []
        elif op == 'cond': conds[v[0]] = bool(v[1])
        elif op == 'dma': io.dma = v; io.pos = 0
        elif op == 'adc': io.adc = (v[0], v[1])
        elif op == 'mail': io.mail = v[0]
        elif op == 'irq': c.interrupt(v[0])
        elif op == 'trace': trace = bool(v[0])
        elif op == 'run':
            n = 0
            while True:
                c.step()
                if trace: out.append(state())
                if not c.stack and c.prog[c.pc & 0x1FF] == 0x88000000 | c.pc << 6: break
                n += 1
                if n > 1000000: out.append('X stuck at %03x' % c.pc); return out
            out.append('I %03x %d' % (c.pc, sum(n for k, n in c.unknown.items() if not k.startswith('cond'))))
    return out

def main():
    args = sys.argv[1:]; ticks = 300
    if '-n' in args:
        i = args.index('-n'); ticks = int(args[i + 1]); del args[i:i + 2]
    if not args: print(__doc__); return 2
    with tempfile.TemporaryDirectory() as tmp:
        exe = os.path.join(tmp, 'st18run')
        subprocess.run(['g++', '-O2', '-Wall', '-Wextra', '-I' + os.path.join(ROOT, 'include'), '-o', exe,
                        os.path.join(HERE, 'st18run.cpp'), os.path.join(ROOT, 'src', 'hardware', 'sb16_csp.cpp')],
                       check=True)
        bad = 0
        for path in args:
            sc = scenario(path, ticks, 1)
            py = run_python(sc)
            cc = subprocess.run([exe], input='\n'.join(sc) + '\n', capture_output=True, text=True).stdout.splitlines()
            diff = next((i for i in range(max(len(py), len(cc)))
                         if i >= len(py) or i >= len(cc) or py[i] != cc[i]), None)
            print('%s: %d lines, %d instructions, first difference: %s'
                  % (os.path.basename(path), len(py), sum(l.startswith('S') for l in py), diff))
            if diff is not None:
                bad = 1
                for i in range(max(0, diff - 3), diff + 1):
                    print('  py %s\n  cc %s' % (py[i] if i < len(py) else '-', cc[i] if i < len(cc) else '-'))
    return bad

if __name__ == '__main__':
    sys.exit(main())
