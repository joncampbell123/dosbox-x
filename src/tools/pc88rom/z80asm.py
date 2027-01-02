#!/usr/bin/env python3
"""Small two pass Z80 assembler for the PC-88 ROMs of DOSBox-X.

usage: z80asm.py source.asm output.bin [-l listing]

  label:      name of an address; names that begin with "." belong to the label before them
  name equ x  org x  ds n[,fill]  db/dw list (db also "text")  include "file"
  at x        like org, but the code before it must not run into the gap
Numbers: 12, 0x1F, 1Fh, 0b101, 'c', $ (this address). Expressions as in Python with integers (// is a division)."""
import re, sys, os

R8 = {n: i for i, n in enumerate(['b', 'c', 'd', 'e', 'h', 'l', '(hl)', 'a'])}
RP = {'bc': 0, 'de': 1, 'hl': 2, 'sp': 3}
CC = {n: i for i, n in enumerate(['nz', 'z', 'nc', 'c', 'po', 'pe', 'p', 'm'])}
ALU = {n: i for i, n in enumerate(['add', 'adc', 'sub', 'sbc', 'and', 'xor', 'or', 'cp'])}
ROT = {n: i for i, n in enumerate(['rlc', 'rrc', 'rl', 'rr', 'sla', 'sra', 'sll', 'srl'])}
PLAIN = {'nop': [0], 'rlca': [7], 'rrca': [15], 'rla': [0x17], 'rra': [0x1F], 'daa': [0x27], 'cpl': [0x2F], 'scf': [0x37],
         'ccf': [0x3F], 'halt': [0x76], 'exx': [0xD9], 'di': [0xF3], 'ei': [0xFB], 'neg': [0xED, 0x44], 'retn': [0xED, 0x45],
         'reti': [0xED, 0x4D], 'rrd': [0xED, 0x67], 'rld': [0xED, 0x6F], 'ldi': [0xED, 0xA0], 'cpi': [0xED, 0xA1],
         'ini': [0xED, 0xA2], 'outi': [0xED, 0xA3], 'ldd': [0xED, 0xA8], 'cpd': [0xED, 0xA9], 'ind': [0xED, 0xAA],
         'outd': [0xED, 0xAB], 'ldir': [0xED, 0xB0], 'cpir': [0xED, 0xB1], 'inir': [0xED, 0xB2], 'otir': [0xED, 0xB3],
         'lddr': [0xED, 0xB8], 'cpdr': [0xED, 0xB9], 'indr': [0xED, 0xBA], 'otdr': [0xED, 0xBB]}


class Error(Exception):
    pass


def split(s, sep=','):
    out, depth, quote, cur = [], 0, None, ''
    for c in s:
        if quote:
            cur += c
            if c == quote: quote = None
            continue
        if c in '"\'': quote = c
        elif c == '(': depth += 1
        elif c == ')': depth -= 1
        if c == sep and depth == 0:
            out.append(cur.strip()); cur = ''
        else: cur += c
    if cur.strip() or out: out.append(cur.strip())
    return out


def strip_comment(s):
    quote = None
    for i, c in enumerate(s):
        if quote:
            if c == quote: quote = None
        elif c == '"' or (c == "'" and not re.search(r'\baf$', s[:i], re.I)): quote = c
        elif c == ';': return s[:i]
    return s


class Asm:
    def __init__(self):
        self.sym, self.last, self.mem, self.where, self.listing = {}, '', {}, {}, []

    def value(self, s):
        def token(m):
            t = m.group(0)
            if t[0] == "'": return str(ord(t[1]))
            if t == '$': return str(self.here)
            if re.fullmatch(r'0x[0-9a-fA-F]+|0b[01]+|\d+', t): return str(int(t, 0) if not re.fullmatch(r'\d+', t) else int(t))
            if re.fullmatch(r'\d[0-9a-fA-F]*[hH]', t): return str(int(t[:-1], 16))
            if t[0].isdigit(): raise Error('number: ' + t)
            k = (self.last + t if t[0] == '.' else t).lower()
            if k in self.sym: return str(self.sym[k])
            if self.passno == 2: raise Error('unknown name: ' + t)
            self.unknown = True
            return str(self.here)
        e = re.sub(r"'[^']'|0x[0-9a-fA-F]+|[.A-Za-z_0-9]+|\$", token, s)
        if not re.fullmatch(r'[-+*/%&|^~<>()\d\s]+', e): raise Error('expression: ' + s)
        try: return int(eval(e, {'__builtins__': {}}))
        except (SyntaxError, ZeroDivisionError): raise Error('expression: ' + s)

    def b(self, s, signed=True):
        v = self.value(s)
        if self.passno == 2 and not -128 <= v <= 255: raise Error('does not fit in 8 bits: ' + s)
        return v & 255

    def w(self, s):
        v = self.value(s)
        if self.passno == 2 and not -32768 <= v <= 65535: raise Error('does not fit in 16 bits: ' + s)
        return [v & 255, (v >> 8) & 255]

    def rel(self, s):
        d = self.value(s) - (self.here + 2)
        if self.passno == 2 and not -128 <= d <= 127: raise Error('too far for a relative jump: ' + s)
        return d & 255

    @staticmethod
    def mem_ref(o):
        return o[1:-1].strip() if o.startswith('(') and o.endswith(')') and Asm.closed(o) else None

    @staticmethod
    def closed(o):
        d = 0
        for i, c in enumerate(o):
            d += (c == '(') - (c == ')')
            if d == 0: return i == len(o) - 1
        return False

    def reg(self, o):
        """register code, prefix bytes, displacement bytes. None: not an 8 bit operand"""
        l = o.lower().replace(' ', '')
        if l in R8: return R8[l], [], []
        m = re.fullmatch(r'\((ix|iy)([-+].*)?\)', o.strip(), re.I | re.S)
        if m: return 6, [0xDD if m[1].lower() == 'ix' else 0xFD], [self.b(m[2] or '0')]
        if l in ('ixh', 'ixl', 'iyh', 'iyl'): return 4 + (l[2] == 'l'), [0xDD if l[1] == 'x' else 0xFD], []
        return None

    def pair(self, o):
        l = o.lower()
        if l in ('ix', 'iy'): return 2, [0xDD if l == 'ix' else 0xFD]
        return (RP[l], []) if l in RP else None

    def ins(self, op, a):
        l = [x.lower().replace(' ', '') for x in a]
        n = len(a)
        if op in PLAIN and n == 0: return PLAIN[op]
        if op in ALU:
            if n == 2 and op in ('add', 'adc', 'sbc') and l[0] in ('hl', 'ix', 'iy'):
                p, s = self.pair(l[0]), self.pair(l[1])
                if s and (s[0] != 2 or s[1] == p[1]):
                    if op == 'add': return p[1] + [9 | s[0] << 4]
                    if not p[1]: return [0xED, (0x4A if op == 'adc' else 0x42) | s[0] << 4]
            if n == 2 and l[0] == 'a': a, l, n = a[1:], l[1:], 1
            if n == 1:
                r = self.reg(a[0])
                return r[1] + [0x80 | ALU[op] << 3 | r[0]] + r[2] if r else [0xC6 | ALU[op] << 3, self.b(a[0])]
        if op in ROT and n == 1:
            r = self.reg(a[0])
            if r: return r[1] + [0xCB] + r[2] + [ROT[op] << 3 | r[0]]
        if op in ('bit', 'res', 'set') and n == 2:
            r = self.reg(a[1])
            if r: return r[1] + [0xCB] + r[2] + [(['bit', 'res', 'set'].index(op) + 1) << 6 | (self.value(a[0]) & 7) << 3 | r[0]]
        if op in ('inc', 'dec') and n == 1:
            r, p = self.reg(a[0]), self.pair(a[0])
            if r: return r[1] + [(4 if op == 'inc' else 5) | r[0] << 3] + r[2]
            if p: return p[1] + [(3 if op == 'inc' else 11) | p[0] << 4]
        if op in ('push', 'pop') and n == 1:
            base = 0xC5 if op == 'push' else 0xC1
            if l[0] == 'af': return [base | 0x30]
            p = self.pair(l[0])
            if p and l[0] != 'sp': return p[1] + [base | p[0] << 4]
        if op in ('jp', 'call', 'ret', 'jr'):
            if op == 'jp' and n == 1 and l[0] in ('(hl)', '(ix)', '(iy)'): return {'h': [], 'x': [0xDD], 'y': [0xFD]}[l[0][1] if l[0][1] == 'h' else l[0][2]] + [0xE9]
            c = None
            if n and l[0] in CC and n == (1 if op == 'ret' else 2): c, a = CC[l[0]], a[1:]
            if op == 'ret' and not a: return [0xC9] if c is None else [0xC0 | c << 3]
            if len(a) == 1:
                if op == 'jr':
                    if c is None: return [0x18, self.rel(a[0])]
                    if c < 4: return [0x20 | c << 3, self.rel(a[0])]
                elif op == 'jp': return [0xC3 if c is None else 0xC2 | c << 3] + self.w(a[0])
                elif op == 'call': return [0xCD if c is None else 0xC4 | c << 3] + self.w(a[0])
        if op == 'djnz' and n == 1: return [0x10, self.rel(a[0])]
        if op == 'rst' and n == 1:
            v = self.value(a[0])
            if v & ~0x38 == 0: return [0xC7 | v]
        if op == 'im' and n == 1: return [0xED, {0: 0x46, 1: 0x56, 2: 0x5E}[self.value(a[0])]]
        if op == 'ex' and n == 2:
            if l == ['de', 'hl']: return [0xEB]
            if l == ['af', "af'"]: return [0x08]
            if l[0] == '(sp)' and l[1] in ('hl', 'ix', 'iy'): return self.pair(l[1])[1] + [0xE3]
        if op == 'in' and n == 2:
            if l[1] == '(c)' and l[0] in R8 and l[0] != '(hl)': return [0xED, 0x40 | R8[l[0]] << 3]
            if l[0] == 'a' and self.mem_ref(a[1]): return [0xDB, self.b(self.mem_ref(a[1]))]
        if op == 'out' and n == 2:
            if l[0] == '(c)' and l[1] in R8 and l[1] != '(hl)': return [0xED, 0x41 | R8[l[1]] << 3]
            if l[1] == 'a' and self.mem_ref(a[0]): return [0xD3, self.b(self.mem_ref(a[0]))]
        if op == 'ld' and n == 2:
            s = {('a', 'i'): 0x57, ('a', 'r'): 0x5F, ('i', 'a'): 0x47, ('r', 'a'): 0x4F}.get(tuple(l))
            if s: return [0xED, s]
            s = {('a', '(bc)'): 10, ('a', '(de)'): 26, ('(bc)', 'a'): 2, ('(de)', 'a'): 18}.get(tuple(l))
            if s is not None: return [s]
            if l[0] == 'sp' and l[1] in ('hl', 'ix', 'iy'): return self.pair(l[1])[1] + [0xF9]
            d, r = self.reg(a[0]), self.reg(a[1])
            if d and r and not (d[0] == 6 and r[0] == 6) and (not d[1] or not r[1] or d[1] == r[1]):
                return (d[1] or r[1]) + [0x40 | d[0] << 3 | r[0]] + d[2] + r[2]
            m0, m1, p0, p1 = self.mem_ref(a[0]), self.mem_ref(a[1]), self.pair(a[0]), self.pair(a[1])
            if l[0] == 'a' and m1 is not None: return [0x3A] + self.w(m1)
            if l[1] == 'a' and m0 is not None and not d: return [0x32] + self.w(m0)
            if d and m1 is None: return d[1] + [6 | d[0] << 3] + d[2] + [self.b(a[1])]
            if p0 and m1 is not None: return p0[1] + ([0x2A] if p0[0] == 2 else [0xED, 0x4B | p0[0] << 4]) + self.w(m1)
            if p1 and m0 is not None: return p1[1] + ([0x22] if p1[0] == 2 else [0xED, 0x43 | p1[0] << 4]) + self.w(m0)
            if p0: return p0[1] + [1 | p0[0] << 4] + self.w(a[1])
        raise Error('unknown instruction: %s %s' % (op, ','.join(a)))

    def put(self, data, line):
        start = self.here
        for v in data:
            if self.passno == 2:
                if self.here in self.mem: raise Error('%04Xh is used by %s' % (self.here, self.where[self.here]))
                self.mem[self.here], self.where[self.here] = v, line
            self.here += 1
        if self.passno == 2: self.listing.append('%04X %-24s' % (start, bytes(data[:8]).hex()))

    def define(self, name, v):
        k = name.lower()
        if self.passno == 1 and k in self.sym: raise Error('defined twice: ' + name)
        if self.passno == 2 and self.sym[k] != v: raise Error('changes between the passes: ' + name)
        self.sym[k] = v

    def file(self, name):
        for no, text in enumerate(open(name), 1):
            line = '%s:%d' % (os.path.basename(name), no)
            try:
                count = len(self.listing)
                s = strip_comment(text).strip()
                m = re.match(r'([.\w]+)\s+equ\s+(.*)$', s, re.I)
                if m:
                    self.define(m[1], self.value(m[2]))
                    continue
                m = re.match(r'([.\w]+):\s*', s)
                if m:
                    n = m[1]
                    if n[0] == '.': n = self.last + n
                    else: self.last = n
                    self.define(n, self.here)
                    s = s[m.end():]
                if not s: continue
                m = re.match(r'(\w+)\s*(.*)$', s, re.S)
                op, rest = m[1].lower(), m[2]
                if op == 'include': self.file(os.path.join(os.path.dirname(name), rest.strip('"')))
                elif op in ('org', 'at'):
                    v = self.value(rest)
                    if op == 'at' and self.open and v != self.here and self.passno == 2:
                        raise Error('the code before %04Xh ends at %04Xh without a jump' % (v, self.here))
                    self.here, self.open = v, False
                elif op == 'ds':
                    a = split(rest)
                    self.put([self.b(a[1]) if len(a) > 1 else 0] * self.value(a[0]), line)
                elif op == 'db':
                    d = []
                    for x in split(rest):
                        if x.startswith('"'): d += x[1:-1].encode('ascii')
                        else: d.append(self.b(x))
                    self.put(d, line)
                elif op == 'dw': self.put([y for x in split(rest) for y in self.w(x)], line)
                else: self.put(self.ins(op, split(rest)), line)
                if op not in ('org', 'at', 'ds', 'db', 'dw', 'include'):
                    self.open = not (op in ('jp', 'jr', 'ret') and len(split(rest)) == (0 if op == 'ret' else 1))
                for i in range(count, len(self.listing)): self.listing[i] += text.rstrip()
            except (Error, KeyError) as e:
                raise SystemExit('%s: %s' % (line, e))

    def run(self, name):
        for self.passno in (1, 2):
            self.here, self.last, self.open = 0, '', False
            self.file(name)
        return self


def code(a):
    return bytes(a.mem.get(i, 0xFF) for i in range(max(a.mem) + 1))


def assemble_file(name):
    return code(Asm().run(name))


if __name__ == '__main__':
    if len(sys.argv) not in (3, 5): sys.exit(__doc__)
    a = Asm().run(sys.argv[1])
    open(sys.argv[2], 'wb').write(code(a))
    if len(sys.argv) == 5: open(sys.argv[4], 'w').write('\n'.join(a.listing) + '\n')
    print('%s: %d bytes used up to %04Xh' % (os.path.basename(sys.argv[1]), len(a.mem), max(a.mem)))
