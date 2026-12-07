#!/usr/bin/env python3
"""st18asm.py: assembler for SB16 ASP/CSP (SGS-Thomson ST18932) programs, the inverse of st18dis.py.

  st18asm.py [-id N] [-o out.csp] [-l] <source.s>
      Assembles a program and writes the byte stream DSP command 01h takes, which is also the DOS WOxxxx/WIxxxx.CSP
      file format: the program words, little-endian, with Creative's byte permutation, then the 16-bit sum of
      those bytes and the 16-bit program ID. -l prints a listing in st18dis.py's format.
  st18asm.py -t <file.csp>...
      Round trip: disassembles every chunk of each file and assembles it again; the bytes must match.

Source syntax: one instruction per line as st18dis.py prints it (a "nnn: xxxxxxxx  " address/word prefix is
ignored, so a disassembly assembles as it is). Numbers are hex, as the disassembler prints them, except the shift
count and the r register number, which are decimal; 0x and a trailing h are accepted. Also:
  ; comment
  name:            label (the current address)
  name = value     constant
  .org N           continue at word address N
  .word N          a raw 32-bit word
  .id N            program ID (default 0)
Labels and constants can stand wherever the disassembler prints a number: branch targets, [addr], #immediates.
EXTRA=N, which the disassembler adds when the text does not describe every bit of a word, is XORed into the word.

Shorthands (lowercase, operands separated by commas), each one instruction in the syntax above:
  ld A|F, X[a]          OPDI TRAA(L,R)->A|F L=X[a] R=[X0] Z=D        (X, Y or E; also sets Z and SR)
  ldi A|F, #v           OPIM TRAB(L,R)->A|F L=T R=#v                 (also loads M = T, N = v)
  st R, X[a]            SVR R [a] mid=0 ->X                          (R: A B D F STA X0 X1 Y0 Y1 E0 E1 C0 C1)
  add|sub|and|or|xor A|F, X[a]
                        OPDI op(L,A)->A|F L=X[a] R=[X0] Z=D          (A op memory; sub is A - memory)
  ptr P, #v             INI P=#v MODE=REAL SAT                       (X0 X1 E0 E1 C0 C1 Y0 Y1)
  jmp t / call t / ret  B ALWAYS t / BSR ALWAYS t / B ALWAYS 0000 via RAS
  jif C, t / jifnot C, t
                        B C t / B NOT C t                            (C: SR CR Z OVF MOVF SI CI BE3-BE6 BS0-BS2 RDYOIN)
  rti                   BC ALWAYS NONE RTI
  idle                  B ALWAYS <its own address> (the idle loop; also a handler's "wait here")
  nop                   .word 0

Writing a program for the DOSBox-X emulation (src/hardware/sb16_csp.cpp, sblaster.cpp): words 0-5 are the reset
and interrupt vectors (2 ADC sample tick, 3 playback sample tick, 4 mailbox command, 5 host read of the mailbox),
normally branches; the start-up code must write AAAAh to ERAM 808h (SVR ... [808]) or the DSP rejects the
download, then end in a branch to itself (the idle loop), as must every interrupt handler (RTI). See TODO.md
("Sound Blaster 16 ASP/CSP") for the I/O map and what is known of the instruction set."""
import os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import st18dis as D

class AsmError(Exception):
    pass

def inv(table):
    if isinstance(table, dict):
        return {v: k for k, v in table.items()}
    return {v: i for i, v in enumerate(table)}

ALU_I = inv(D.ALU)
COND_I = inv(D.COND)
RSRC_I = inv(D.RSRC); LSRC_IN_I = inv(D.LSRC_IN); LSRC_DI_I = inv(D.LSRC_DI); DST4_I = inv(D.DST4)
ZSRC_IN_I = inv(D.ZSRC_IN); PINC_I = inv(D.PINC); ZDST_IN_I = inv(D.ZDST_IN); ZDST_DI_I = inv(D.ZDST_DI)
ZDST_BR_I = inv(D.ZDST_BR); SVR_ZSRC_I = inv(D.SVR_ZSRC); SVR_ZDST_I = inv(D.SVR_ZDST)
JDST_I = inv(D.JDST); KDST_I = inv(D.KDST); MODE_I = inv(D.MODE)
BRC_SEL_I = inv(['NONE', 'F', 'A', 'B', 'T', 'S5', 'S6', 'S7'])
SHIFT_I = inv(['ASR', 'LSL', 'LSR', 'ROR'])

def look(table, key, what):
    if key not in table:
        raise AsmError('unknown %s %r' % (what, key))
    return table[key]

def num(s, syms, dec=False):
    s = s.strip()
    if s in syms:
        return syms[s]
    try:
        if s.lower().startswith('0x'): return int(s, 16)
        if s.lower().endswith('h'): return int(s[:-1], 16)
        return int(s, 10 if dec else 16)
    except ValueError:
        raise AsmError('bad number %r' % s)

def field(v, hi, lo, what='field'):
    width = hi - lo + 1
    if v < 0 or v >> width:
        raise AsmError('%s %x does not fit in %d bits' % (what, v, width))
    return v << lo

def split_alu(tok):
    m = re.match(r'^([A-Z?0-9]+)\(([^,]*),([^)]*)\)->(\w+)$', tok)
    if not m:
        raise AsmError('bad ALU operation %r' % tok)
    name, l, r, dst = m.groups()
    code = int(name[4:], 16) if name.startswith('ALU?') else look(ALU_I, name, 'ALU operation')
    return code, l, r, dst

def ptr_mods(toks, full):
    w = 0
    for t in toks:
        m = re.match(r'^(CE|Y|X)(\+1|\+K\?|-1)$', t)
        if not m or (not full and m.group(1) != 'X'):
            raise AsmError('unexpected %r' % t)
        shift = {'CE': 8, 'Y': 6, 'X': 4}[m.group(1)]
        w |= PINC_I[m.group(2)] << shift
    return w

def zdst(toks, table):
    """Z->dest and Z->T; returns (bits 3-0, remaining tokens)"""
    w = 0; rest = []
    for t in toks:
        if t == 'Z->T': w |= 1
        elif t.startswith('Z->'): w |= look(table, t[3:], 'Z destination') << 1
        else: rest.append(t)
    return w, rest

def mem(tok, table, syms):
    m = re.match(r'^([A-Z?0-9]+)\[([^\]]+)\]$', tok)
    if not m:
        raise AsmError('bad memory operand %r' % tok)
    return look(table, m.group(1), 'address space'), num(m.group(2), syms)

SH_ALU = {'add': 'ADD', 'sub': 'SUBR', 'and': 'AND', 'or': 'OR', 'xor': 'XOR'}

def shorthand(op, rest, pc):
    """translate a lowercase shorthand to the canonical syntax, or return None"""
    a = [x.strip() for x in rest.split(',')] if rest.strip() else []
    def nargs(n):
        if len(a) != n: raise AsmError('%s takes %d operand%s' % (op, n, 's' if n != 1 else ''))
    def acc(x):
        if x not in ('A', 'F'): raise AsmError('%s: destination must be A or F' % op)
        return x
    def memop(x):
        m = re.match(r'^([XYE])\[([^\]]+)\]$', x)
        if not m: raise AsmError('%s: memory operand must be X[a], Y[a] or E[a]' % op)
        return m.group(1), m.group(2)
    if op in ('ld',) or op in SH_ALU:
        nargs(2); d = acc(a[0]); sp, ad = memop(a[1])
        alu = 'TRAA(L,R)' if op == 'ld' else '%s(L,A)' % SH_ALU[op]
        return 'OPDI %s->%s L=%s[%s] R=[X0] Z=D' % (alu, d, sp, ad)
    if op == 'ldi':
        nargs(2); d = acc(a[0])
        if not a[1].startswith('#'): raise AsmError('ldi needs #value')
        return 'OPIM TRAB(L,R)->%s L=T R=%s' % (d, a[1])
    if op == 'st':
        nargs(2); sp, ad = memop(a[1])
        return 'SVR %s [%s] mid=0 ->%s' % (a[0], ad, sp)
    if op == 'ptr':
        nargs(2)
        if not a[1].startswith('#'): raise AsmError('ptr needs #value')
        return 'INI %s=%s MODE=REAL SAT' % (a[0], a[1])
    if op in ('jmp', 'call'):
        nargs(1); return '%s ALWAYS %s' % ('B' if op == 'jmp' else 'BSR', a[0])
    if op in ('jif', 'jifnot'):
        nargs(2); return 'B %s%s %s' % ('NOT ' if op == 'jifnot' else '', a[0].upper(), a[1])
    if op == 'ret': nargs(0); return 'B ALWAYS 0000 via RAS'
    if op == 'rti': nargs(0); return 'BC ALWAYS NONE RTI'
    if op == 'idle': nargs(0); return 'B ALWAYS %x' % pc
    return None

def encode(text, syms=None, pc=0):
    syms = syms or {}
    op, _, rest = text.strip().partition(' ')
    if op == 'nop':
        if rest.strip(): raise AsmError('nop takes no operands')
        return 0
    if op.islower():
        canon = shorthand(op, rest, pc)
        if canon is None: raise AsmError('unknown instruction %r' % op)
        text = canon
    toks = text.split()
    extra = 0
    if toks and toks[-1].startswith('EXTRA='):
        extra = num(toks.pop()[6:], syms)
    if not toks:
        raise AsmError('empty instruction')
    op, a = toks[0], toks[1:]
    kv = {}
    def take(prefix):
        for t in a:
            if t.startswith(prefix):
                a.remove(t); return t[len(prefix):]
        raise AsmError('%s: missing %s' % (op, prefix))
    def flag(name):
        if name in a:
            a.remove(name); return 1
        return 0
    if op == 'OPIN':
        code, l, r, dst = split_alu(a.pop(0))
        w = field(code, 21, 17) | (l == 'P') << 23 | (r == 'A/B') << 22 | DST4_I[dst] << 15
        w |= look(LSRC_IN_I, take('L='), 'L source') << 24 | look(RSRC_I, take('R='), 'R source') << 27
        w |= flag('L->T') << 29 | flag('L->M') << 11 | flag('R->N') << 10
        w |= look(ZSRC_IN_I, take('Z='), 'Z source') << 12
        z, a = zdst(a, ZDST_IN_I)
        w |= z | ptr_mods(a, True)
    elif op == 'OPDI':
        code, l, r, dst = split_alu(a.pop(0))
        w = 0b010 << 29 | field(code, 21, 17) | (r == 'A') << 22 | (dst == 'A') << 16
        sp, addr = mem(take('L='), LSRC_DI_I, syms)
        w |= sp << 24 | field(addr, 15, 4, 'address') | look(RSRC_I, take('R='), 'R source') << 27
        w |= (take('Z=') == 'F') << 23
        for t in list(a):
            if t.startswith('Z->'):
                a.remove(t); w |= look(ZDST_DI_I, t[3:], 'Z destination')
        if a: raise AsmError('unexpected %r' % a)
    elif op == 'OPIM':
        code, l, r, dst = split_alu(a.pop(0))
        w = 0b01110 << 27 | field(code, 21, 17) | (l == 'P') << 23 | (r == 'A') << 22 | (dst == 'A') << 16
        w |= look(LSRC_IN_I, take('L='), 'L source') << 24
        imm = take('R=')
        if not imm.startswith('#'): raise AsmError('OPIM needs R=#value')
        w |= field(num(imm[1:], syms), 15, 0, 'immediate')
        if a: raise AsmError('unexpected %r' % a)
    elif op in SHIFT_I:
        w = 0b01111 << 27 | SHIFT_I[op] << 21 | field(num(a.pop(0), syms, dec=True), 20, 17, 'shift count')
        l = take('L=')
        if l == 'P': w |= 1 << 23
        else:
            sp, addr = mem(l, LSRC_DI_I, syms); w |= sp << 24 | field(addr, 15, 4, 'address')
        w |= (take('->') == 'A') << 16
        w |= field(num(take('low4='), syms), 3, 0)
        if a: raise AsmError('unexpected %r' % a)
    elif op in ('SVR', 'SVR2'):
        src = a.pop(0)
        if op == 'SVR': w = 0b011000 << 26 | look(SVR_ZSRC_I, src, 'SVR source') << 22
        else:
            if not src.startswith('r'): raise AsmError('SVR2 needs rN')
            w = 0b011001 << 26 | field(num(src[1:], syms, dec=True), 25, 22)
        m = re.match(r'^\[([^\]]+)\]$', a.pop(0))
        if not m: raise AsmError('SVR needs [addr]')
        w |= field(num(m.group(1), syms), 15, 4, 'address') | field(num(take('mid='), syms), 21, 16, 'mid')
        if 'Z->T' in a: a.remove('Z->T'); w |= 1
        for t in list(a):
            if t.startswith('->'):
                a.remove(t); w |= look(SVR_ZDST_I, t[2:], 'SVR destination') << 1
        if a: raise AsmError('unexpected %r' % a)
    elif op in ('B', 'BSR', 'BC', 'BCSR'):
        pos = 0 if a and a[0] == 'NOT' else 1
        if not pos: a.pop(0)
        w = pos << 27 | look(COND_I, a.pop(0), 'condition') << 23 | (op.endswith('SR')) << 22
        if op in ('B', 'BSR'):
            w |= 0b100 << 29 | field(num(a.pop(0), syms), 21, 6, 'branch target')
            if 'via' in a:
                i = a.index('via'); del a[i:i + 2]; w |= 1 << 28
            z, a = zdst(a, ZDST_BR_I)
        else:
            w |= 0b1010 << 28 | look(BRC_SEL_I, a.pop(0), 'BC operand') << 12 | flag('RTI') << 19
            z, a = zdst(a, ZDST_BR_I)
        w |= z | ptr_mods(a, False)
    elif op == 'INI':
        w = 0b11 << 30 | 7 << 27 | 3 << 24
        for t in a:
            k, _, v = t.partition('=')
            if k in JDST_I and v.startswith('#'):
                w = w & ~(7 << 27) | JDST_I[k] << 27 | field(num(v[1:], syms), 19, 12, 'J value')
            elif k in KDST_I and v.startswith('#'):
                w = w & ~(7 << 24) | KDST_I[k] << 24 | field(num(v[1:], syms), 11, 0, 'K value')
            elif k == 'MODE': w |= look(MODE_I, v, 'mode') << 22
            elif t == 'SAT': w |= 1 << 21
            elif t == 'ADOF': w |= 1 << 20
            else: raise AsmError('INI: unexpected %r' % t)
    elif op == 'RINI':
        m = re.match(r'^r(\d+)=#(\S+)$', a[0]) if len(a) == 1 else None
        if not m: raise AsmError('RINI needs rN=#value')
        w = 0b011010 << 26 | field(int(m.group(1)), 25, 22) | field(num(m.group(2), syms), 21, 0, 'value')
    elif op == 'UNKNOWN':
        w = 0
    else:
        raise AsmError('unknown instruction %r' % op)
    return w ^ extra

PREFIX = re.compile(r'^[0-9a-fA-F]{3}: [0-9a-fA-F]{8}\s+')

def assemble(lines):
    """two passes; returns (words, program ID)"""
    def parse():
        out = []
        for n, raw in enumerate(lines, 1):
            line = PREFIX.sub('', raw.split(';', 1)[0]).strip()
            while True:
                m = re.match(r'^([A-Za-z_.][\w.]*):\s*(.*)$', line)
                if not m: break
                out.append((n, 'label', m.group(1))); line = m.group(2)
            if not line: continue
            m = re.match(r'^([A-Za-z_][\w.]*)\s*=\s*(\S+)$', line)
            if m: out.append((n, 'equ', m.groups())); continue
            out.append((n, 'ins', line))
        return out
    items = parse()
    syms = {}; pid = 0
    for final in (False, True):
        pc = 0; words = {}
        for n, kind, val in items:
            try:
                if kind == 'label':
                    if not final and val in syms: raise AsmError('label %s defined twice' % val)
                    syms[val] = pc
                elif kind == 'equ':
                    syms[val[0]] = num(val[1], syms)
                else:
                    d, _, rest = val.partition(' ')
                    if d == '.org': pc = num(rest, syms)
                    elif d == '.id': pid = num(rest, syms)
                    elif d == '.word':
                        words[pc] = num(rest, syms) if final else 0; pc += 1
                    else:
                        words[pc] = encode(val, syms, pc) if final else 0; pc += 1
            except AsmError as e:
                if final or kind != 'ins':
                    raise AsmError('line %d: %s' % (n, e))
                pc += 1
        if pc > 512 or any(a >= 512 for a in words):
            raise AsmError('program longer than 512 words')
    size = max(words) + 1 if words else 0
    return [words.get(i, 0) for i in range(size)], pid

def to_stream(words, pid):
    body = bytes(D.deob(b) for w in words for b in struct.pack('<I', w & 0xFFFFFFFF))
    return body + struct.pack('<HH', sum(body) & 0xFFFF, pid & 0xFFFF)

def roundtrip(path):
    raw = open(path, 'rb').read()
    chunks = D.riff_chunks(raw) if raw[:4] == b'RIFF' else {'main': raw}
    bad = 0
    for name in [c for c in ('init', 'main') if c in chunks]:
        words, _, _, pid = D.load(path, name)
        src = ['.id %x' % pid] + ['%03x: %08x  %s' % (i, w, D.dis(w)) for i, w in enumerate(words)]
        try:
            got, gpid = assemble(src)
            ok = to_stream(got, gpid) == chunks[name][:len(words) * 4 + 4]
        except AsmError as e:
            print('  %s' % e); ok = False
        extras = sum('EXTRA=' in s for s in src)
        print('%s %s: %d words, %d with EXTRA, %s' % (os.path.basename(path), name, len(words), extras,
                                                     'identical' if ok else 'DIFFERENT'))
        bad |= not ok
    return bad

def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__); return 2
    if args[0] == '-t':
        return 1 if sum(roundtrip(p) for p in args[1:]) else 0
    out = None; pid = None; listing = False
    while len(args) > 1:
        if args[0] == '-o': out = args[1]; del args[:2]
        elif args[0] == '-id': pid = int(args[1], 0); del args[:2]
        elif args[0] == '-l': listing = True; del args[0]
        else: break
    try:
        words, spid = assemble(open(args[0]).read().splitlines())
    except AsmError as e:
        sys.exit('%s: %s' % (args[0], e))
    if pid is None: pid = spid
    if listing:
        for i, w in enumerate(words): print('%03x: %08x  %s' % (i, w, D.dis(w)))
    if out:
        open(out, 'wb').write(to_stream(words, pid))
    print('%d words, program ID %04x' % (len(words), pid), file=sys.stderr)
    return 0

if __name__ == '__main__':
    sys.exit(main())
