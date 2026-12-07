#!/usr/bin/env python3
"""st18sim.py: model of the SGS-Thomson ST18932 DSP core in the SB16 ASP/CSP, for testing CSP programs.

Semantics come from the ST18930 data sheet plus what Creative's programs need (see TODO.md, "Sound Blaster 16
ASP/CSP"); unknown opcodes are counted in CSP.unknown and otherwise ignored."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import st18dis as dis

M32 = 0xFFFFFFFF
# ALU codes that do not use the R input: an R memory operand is then not read (matters for ERAM 800h/801h)
L_ONLY = {0b00000, 0b11011, 0b00111, 0b01011, 0b01111, 0b11001, 0b11010, 0b10111, 0b11000, 0b10100, 0b10011,
          0b11100, 0b01001}

def s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v

def s32(v):
    v &= M32
    return v - 0x100000000 if v & 0x80000000 else v

def b(w, hi, lo):
    return (w >> lo) & ((1 << (hi - lo + 1)) - 1)

class CSP:
    def __init__(self, prog, io=None):
        self.prog = prog + [0] * (512 - len(prog))
        self.io = io
        self.trace = None
        self.reset()

    def reset(self):
        self.pc = 0
        self.A = self.B = self.D = 0          # 32-bit
        self.T = self.M = self.N = 0          # 16-bit
        self.P = 0
        self.n_imm = False                    # N loaded from an OPIM immediate (multiplied unsigned)
        self.ppipe = [0]
        self.F = []
        self.X = [0] * 256; self.Y = [0] * 256; self.E = [0] * 512
        self.ptr = {k: 0 for k in ('X0', 'X1', 'Y0', 'Y1', 'E0', 'E1', 'C0', 'C1')}
        self.fl = {'SR': 0, 'SI': 0, 'CR': 0, 'CI': 0, 'Z': 0, 'OVF': 0, 'MOVF': 0}
        self.stack = []
        self.lc = None
        self.sat = False
        self.mode = 0
        self.S = 0
        self.creg = {}
        self.circ = {}; self.xlo = self.ylo = 0
        self.cycles = 0
        self.unknown = {}
        self.ext_cond = {}

    def note(self, what):
        self.unknown[what] = self.unknown.get(what, 0) + 1

    # memory: 16-bit words
    def rd(self, space, addr):
        if space == 'X': return self.X[addr & 0xFF]
        if space == 'Y': return self.Y[addr & 0xFF]
        if space == 'E':
            addr &= 0xFFF
            if addr >= 0x800: return (self.io.read(addr) if self.io else 0) & 0xFFFF
            return self.E[addr & 0x1FF]
        self.note('read %s' % space); return 0

    def wr(self, space, addr, val):
        val &= 0xFFFF
        if space == 'X': self.X[addr & 0xFF] = val
        elif space == 'Y': self.Y[addr & 0xFF] = val
        elif space == 'E':
            addr &= 0xFFF
            if addr >= 0x800:
                if self.io: self.io.write(addr, val)
            else: self.E[addr & 0x1FF] = val
        else: self.note('write %s' % space)

    def hi(self, v):
        return (v >> 16) & 0xFFFF

    def postmod(self, name, code):
        circ = self.circ.get(name[0]) if name in ('X0', 'Y0') else None
        if circ and code in (1, 3):                     # circular mode: X0 (Y0) cycles between INI X0 and X1
            lo, hi = circ[0], self.ptr[name[0] + '1']
            v = self.ptr[name]
            self.ptr[name] = (lo if v == hi else v + 1) if code == 1 else (hi if v == lo else v - 1)
        elif code == 1: self.ptr[name] = (self.ptr[name] + 1) & 0xFFF
        elif code == 3: self.ptr[name] = (self.ptr[name] - 1) & 0xFFF
        elif code == 2: self.note('post-mod code 2')

    # 32-bit ALU
    def alu(self, code, l, r):
        l &= M32; r &= M32
        fl = self.fl; c = fl['CR']
        res = None; carry = None; ovf = False
        def add(x, y, cin):
            t = x + y + cin
            return t & M32, (t >> 32) & 1, bool((x ^ t) & (y ^ t) & 0x80000000)
        if code == 0b00010: res, carry, ovf = add(l, r, 0)
        elif code == 0b00011: res, carry, ovf = add(l, r, c)
        elif code == 0b00001: res, carry, ovf = add(r, (s32(l) >> 4) & M32, 0)
        elif code == 0b00100: res, carry, ovf = add(l, (~r) & M32, 1)
        elif code == 0b00110: res, carry, ovf = add((~l) & M32, r, 1)
        elif code == 0b00101: res, carry, ovf = add(l, (~r) & M32, c)
        elif code == 0b01000: res, carry, ovf = add((~l) & M32, r, c)
        elif code == 0b11101: res, carry, ovf = add(r, (~((s32(l) >> 4) & M32)) & M32, 1)
        elif code == 0b11110:                                   # ST18932 (ours: SGN): R, or -R if SR is set
            res, carry, ovf = add(0, (~r) & M32, 1) if fl['SR'] else add(0, r, 0)
        elif code == 0b01110: res = l & r
        elif code == 0b01101: res = l | r
        elif code == 0b01100: res = l ^ r
        elif code == 0b10110: res = (~r) & M32               # programs need R here, L for 11000 (sheet: A, B)
        elif code == 0b11000: res = (~l) & M32
        elif code == 0b10100: res = l
        elif code == 0b10101: res = r
        elif code == 0b10011: res = 0
        elif code == 0b11100: res = M32
        elif code == 0b01011: res = (l << 1) & M32; carry = l >> 31; ovf = bool(((l >> 30) ^ (l >> 31)) & 1)
        elif code == 0b01111: res = (s32(l) >> 1) & M32; carry = l & 1
        elif code == 0b11011: res = (l << 1) & M32; carry = l >> 31
        elif code == 0b00111: res = l >> 1; carry = l & 1
        elif code == 0b11001: res = (l << 8) & M32; carry = (l >> 24) & 1
        elif code == 0b11010: res = l >> 8; carry = (l >> 7) & 1
        elif code == 0b10111: res = (l >> 1) | ((l & 1) << 31); carry = l & 1
        elif code == 0b11111:                                   # ST18932 (guess): normalise count of L
            v = s32(l); n = 0
            while n < 31 and ((v >> 30) & 1) == ((v >> 31) & 1): v = (v << 1) & M32; v = s32(v); n += 1
            res = min(n, 15) << 16
        elif code == 0: return None
        else:
            self.note('ALU %02x' % code); return None
        if self.sat and ovf:                                    # true sign: L for a shift, else not the wrapped sign
            neg = s32(l) < 0 if code == 0b01011 else not res >> 31
            res = 0x80000000 if neg else 0x7FFFFFFF
        if self.mode == 1: res &= 0xFFFF0000             # MODE=REAL keeps 16 bits
        fl['Z'] = int(res == 0); fl['SR'] = res >> 31
        if carry is not None: fl['CR'] = carry
        fl['OVF'] = int(ovf)
        if ovf: fl['MOVF'] = 1
        return res

    def cond(self, code):
        name = dis.COND[code]
        if name == 'ALWAYS': return True
        if name in self.fl:
            v = self.fl[name]
            if name == 'MOVF': self.fl['MOVF'] = 0
            return bool(v)
        f = self.ext_cond.get(name)
        if f is None: self.note('cond ' + name); return False
        return bool(f())

    def store(self, res, dst):
        self.D = res
        if dst == 'A': self.A = res
        elif dst == 'B': self.B = res
        elif dst == 'F':
            self.F.append(res)
            if len(self.F) > 4: self.F.pop(0)

    def fifo_pop(self):                                 # FIFO reads take the oldest entry
        return self.F.pop(0) if self.F else 0

    def fifo(self):
        return self.F[0] if self.F else 0

    def zbus(self, sel):
        if sel == 1: return self.hi(self.fifo_pop())
        return [self.hi(self.D), 0, self.hi(self.A), self.hi(self.B), self.T, self.ccr(), 0, 0][sel]

    def ccr(self):
        f = self.fl
        return f['SR'] | f['SI'] << 1 | f['CR'] << 2 | f['CI'] << 3 | f['Z'] << 4 | f['OVF'] << 5 | f['MOVF'] << 6

    def step(self):
        pc = self.pc
        w = self.prog[pc & 0x1FF]
        self.pc = (pc + 1) & 0xFFFF
        self.cycles += 1
        # ST18930 sheet: M and N load while P takes the previous product, so P = M*N two instructions after a
        # load, and it stays until M or N changes
        self.ppipe.append(s16(self.M) * (self.N if self.n_imm else s16(self.N)))
        self.P = self.ppipe.pop(0) & M32
        if w >> 30 == 0: self.op_in(w)
        elif w >> 29 == 0b010: self.op_di(w)
        elif w >> 27 == 0b01110: self.op_im(w)
        elif w >> 27 == 0b01111: self.op_shift(w)
        elif w >> 26 == 0b011000: self.op_svr(w)
        elif w >> 26 == 0b011001: self.op_svr2(w)
        elif w >> 26 == 0b011010: self.op_rini(w)
        elif w >> 29 == 0b100: self.op_bri(w)
        elif w >> 28 == 0b1010: self.op_brc(w)
        elif w >> 30 == 0b11: self.op_ini(w)
        else: self.note('opcode %08x' % w)
        lc = self.lc
        if lc and pc == lc['start'] + lc['len'] - 1:
            if lc['rep'] > 0: lc['rep'] -= 1; self.pc = lc['start']
            else: self.lc = None
        if self.trace: self.trace(self, pc, w)

    def lsrc(self, code):
        if code == 3: self.note('RIN'); return 0, None
        if code == 4: return self.T, None
        n = ['X0', 'X1', 'Y0', None, None, 'E1', 'C0', 'C1'][code]
        return self.rd(n[0], self.ptr[n]), n

    def rsrc(self, code, need=True):
        n = ['X0', 'E0', 'Y0', 'Y1'][code]
        return (self.rd(n[0], self.ptr[n]) if need else 0), n

    def op_in(self, w):
        zval = self.zbus(b(w, 14, 12))
        if w & 1: self.T = zval                       # Z->T before the ALU
        l, lptr = self.lsrc(b(w, 26, 24))
        need = bool(w >> 10 & 1) or not (w >> 22 & 1) and b(w, 21, 17) not in L_ONLY
        r, rptr = self.rsrc(b(w, 28, 27), need)
        dst = ['D', 'F', 'A', 'B'][b(w, 16, 15)]
        left = self.P if w >> 23 & 1 else l << 16
        right = ({'A': self.A, 'B': self.B}.get(dst, self.A) if w >> 22 & 1 else r << 16)
        res = self.alu(b(w, 21, 17), left, right)
        used = set()
        if lptr: used.add(lptr)
        zd = b(w, 3, 1)
        if zd == 1: self.note('ROUT')
        elif zd:
            n = [None, None, 'Y0', 'Y1', 'E0', 'E1', 'X0', 'X1'][zd]
            self.wr(n[0], self.ptr[n], zval); used.add(n)
        if w >> 29 & 1: self.T = l
        if w >> 11 & 1: self.M = l
        if w >> 10 & 1: self.N = r; self.n_imm = False
        if res is not None: self.store(res, dst)
        if not (w >> 22 & 1) or (w >> 10 & 1): used.add(rptr)
        self.postmods(w, used, True)

    def postmods(self, w, used, full):
        for acu, (h, l) in (('X', (5, 4)), ('Y', (7, 6)), ('E', (9, 8))):
            if acu != 'X' and not full: continue
            code = b(w, h, l)
            if not code: continue
            c = [p for p in used if p and (p[0] == acu or (acu == 'E' and p[0] == 'C'))]
            if not c:
                c = [acu + '0']; self.note('postmod %s unused' % acu)
            for p in sorted(set(c)): self.postmod(p, code)

    def op_di(self, w):
        sp = dis.LSRC_DI[b(w, 26, 24)]; addr = b(w, 15, 4)
        if sp in 'XYEC' and len(sp) == 1: l = self.rd(sp, addr)
        elif sp == 'T': l = self.T
        else: self.note('OPDI ' + sp); l = 0
        r, rptr = self.rsrc(b(w, 28, 27), not (w >> 22 & 1) and b(w, 21, 17) not in L_ONLY)
        zval = self.hi(self.fifo_pop()) if w >> 23 & 1 else self.hi(self.D)
        dsta = w >> 16 & 1
        right = self.A if w >> 22 & 1 else r << 16
        res = self.alu(b(w, 21, 17), l << 16, right)
        zd = dis.ZDST_DI[b(w, 3, 0)]
        if zd:
            if zd.startswith('['): n = zd[1:3]; self.wr(n[0], self.ptr[n], zval)
            elif zd in self.ptr: self.ptr[zd] = zval & 0xFFF
            else: self.note('OPDI zdst ' + zd)
        if res is not None: self.store(res, 'A' if dsta else 'F')

    def op_im(self, w):
        l, _ = self.lsrc(b(w, 26, 24))
        dsta = w >> 16 & 1
        left = self.P if w >> 23 & 1 else l << 16
        right = self.A if w >> 22 & 1 else b(w, 15, 0) << 16
        # guess: OPIM loads the multiplier with L and the (unsigned) immediate. WFM0200A's decoder needs it:
        # 717dfff0 (SGN L=[X1] R=A #fff0) then ADD(P,A) gives pred*(1-2^-12) + d, a leaky predictor; the
        # same word in its encoder is followed by ADD([X1],A), so SGN cannot add L
        self.M = l; self.N = b(w, 15, 0); self.n_imm = True
        res = self.alu(b(w, 21, 17), left, right)
        if res is not None: self.store(res, 'A' if dsta else 'F')

    def op_shift(self, w):
        sp = dis.LSRC_DI[b(w, 26, 24)]; addr = b(w, 15, 4)
        if w >> 23 & 1: v = self.P
        elif sp in ('X', 'Y', 'E', 'C'): v = self.rd(sp, addr) << 16
        elif sp == 'T': v = self.T << 16
        else: self.note('shift ' + sp); v = 0
        n = self.S if w & 8 else b(w, 20, 17); op = b(w, 22, 21)   # low bit 3: count from the shift register
        if op == 0: res = (s32(v) >> n) & M32
        elif op == 1: res = (v << n) & M32
        elif op == 2: res = v >> n
        else: res = ((v >> n) | (v << (32 - n))) & M32 if n else v
        self.fl['Z'] = int(res == 0); self.fl['SR'] = res >> 31
        self.store(res, 'A' if w >> 16 & 1 else 'F')

    def set_shift(self, val):
        val &= 0x1F
        lim = self.creg.get(1, 0)
        if lim & 0xC0 == 0xC0: val = min(val, lim >> 11 & 0x1F)   # guess: rini 1 mode 3 = shift count limit
        self.S = val

    def op_svr2(self, w):                                 # guess: SVR form with a second register bank
        src = b(w, 25, 22)
        if src == 3: val = self.S
        elif src == 8: val = self.T                   # guess: WFM0001A stores the mailbox word (in T) this way
        else: self.note('SVR2 src %d' % src); val = 0
        if b(w, 21, 16): self.note('SVR2 mid=%02x' % b(w, 21, 16))
        zd = dis.SVR_ZDST[b(w, 3, 1)]
        if zd in ('X', 'Y', 'E'): self.wr(zd, b(w, 15, 4), val)
        elif zd: self.note('SVR2 to ' + zd)
        if w & 1: self.T = val

    def op_rini(self, w):                                 # guess: second INI, writes control register bits 25-22
        r = b(w, 25, 22)
        self.creg[r] = w & 0x3FFFFF
        if r != 1: self.note('rini %d' % r)

    def op_svr(self, w):
        src = dis.SVR_ZSRC[b(w, 25, 22)]
        regs = {'A': self.hi(self.A), 'B': self.hi(self.B), 'D': self.hi(self.D), 'STA': self.ccr()}
        val = self.ptr[src] if src in self.ptr else self.hi(self.fifo_pop()) if src == 'F' else regs.get(src, 0)
        mid = b(w, 21, 16)
        if mid == 2: self.set_shift(val)
        elif mid: self.note('SVR mid=%02x' % mid)
        zd = dis.SVR_ZDST[b(w, 3, 1)]
        if zd in ('X', 'Y', 'E'): self.wr(zd, b(w, 15, 4), val)
        elif zd: self.note('SVR to ' + zd)
        if w & 1: self.T = val

    def taken(self, w):
        c = b(w, 26, 23)
        return bool(w >> 27 & 1) if c == 0 else (self.cond(c) == bool(w >> 27 & 1))

    def op_bri(self, w):
        if b(w, 5, 4): self.postmods(w, set(), False)
        if not self.taken(w): return
        if w >> 22 & 1: self.stack.append(self.pc)
        self.pc = self.stack.pop() if w >> 28 & 1 else b(w, 21, 6)

    def op_brc(self, w):
        if not self.taken(w): return
        if w >> 19 & 1:
            self.pc = self.stack.pop() if self.stack else 0; return
        src = b(w, 14, 12)
        tgt = {2: self.hi(self.A), 3: self.hi(self.B), 4: self.T}.get(src)
        if src == 1: tgt = self.hi(self.fifo_pop())
        if tgt is None: self.note('BRC src %d' % src); return
        if w >> 22 & 1: self.stack.append(self.pc)
        self.pc = tgt & 0x1FF

    def op_ini(self, w):
        jd = dis.JDST[b(w, 29, 27)]; kd = dis.KDST[b(w, 26, 24)]
        j = b(w, 19, 12); k = b(w, 11, 0)
        self.sat = bool(w >> 21 & 1)
        self.mode = b(w, 23, 22)
        if jd in ('Y0', 'Y1'):                            # J bit 7: YRAM circular mode
            self.ptr[jd] = j & 0x7F
            if jd == 'Y0': self.ylo = j & 0x7F
            self.circ['Y'] = (self.ylo,) if j & 0x80 else None
        elif jd == 'EF': self.F = []
        elif jd in ('LCD', 'AMR', 'NONE', 'EN'): pass
        else: self.note('INI J ' + jd)
        if kd in ('X0', 'X1'):                            # K bit 7: XRAM circular mode
            self.ptr[kd] = k & 0x7F if k & 0x80 else k
            if kd == 'X0': self.xlo = self.ptr['X0']
            self.circ['X'] = (self.xlo,) if k & 0x80 else None
        elif kd in self.ptr: self.ptr[kd] = k
        elif kd == 'LCI-LCR':
            d = j & 7 if jd == 'LCD' else 0
            hib = (j >> 7 & 1) << 4 if jd == 'LCD' else 0     # J bit 7 = LCI bit 4 (loops up to 32)
            self.lc = {'start': self.pc + d, 'len': (hib | (k >> 8 & 0xF)) + 1, 'rep': k & 0xFF}
        elif kd != 'NONE': self.note('INI K ' + kd)

    def interrupt(self, vector):
        self.stack.append(self.pc)
        self.pc = vector
