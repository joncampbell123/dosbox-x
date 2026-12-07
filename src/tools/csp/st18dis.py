#!/usr/bin/env python3
"""st18dis.py <file> [chunk]: disassembler for SB16 ASP/CSP (SGS-Thomson ST18932) programs.

Encoding from the ST18930/31 data sheet (Dec 1988, 1989 SGS Modem Databook, section 5). Creative's program bytes
are obfuscated by a bit permutation per byte (mkarcher, VOGONS t=86739); a program is little-endian 32-bit words,
then a 16-bit checksum (sum of the obfuscated bytes) and a 16-bit program ID.
Input: a DOS WOxxxx/WIxxxx.CSP program, or a Windows RIFF CSP file (chunk = main or init, default main).
Field names follow the data sheet; operands marked ? are not described there (or are ST18932 extensions)."""
import struct, sys

def deob(x):
    return ((x & 0xA0) >> 5) | ((x & 0x50) >> 3) | ((x & 0x0A) << 3) | ((x & 0x05) << 5)

def riff_chunks(d):
    out = {}
    def walk(p, end):
        while p + 8 <= end:
            cid = d[p:p + 4]; ln = struct.unpack_from('<I', d, p + 4)[0]
            if cid in (b'RIFF', b'LIST'):
                walk(p + 12, p + 8 + ln)
            else:
                out.setdefault(cid.decode('latin1'), d[p + 8:p + 8 + ln])
            p += 8 + ln + (ln & 1)
    walk(0, len(d))
    return out

def load(path, chunk='main'):
    d = open(path, 'rb').read()
    if d[:4] == b'RIFF':
        d = riff_chunks(d)[chunk]
    n = (len(d) - 4) // 4
    chk = sum(d[:n * 4]) & 0xFFFF
    tail_chk, pid = struct.unpack_from('<HH', d, n * 4)
    dc = bytes(deob(b) for b in d[:n * 4])
    return [int.from_bytes(dc[i * 4:i * 4 + 4], 'little') for i in range(n)], chk, tail_chk, pid

RSRC = ['[X0]', '[E0]', '[Y0]', '[Y1]']
LSRC_IN = ['[X0]', '[X1]', '[Y0]', 'RIN', 'T', '[E1]', '[C0]', '[C1]']
LSRC_DI = ['X', '?1', 'Y', 'RIN', 'T', 'E', '?6', 'C']
ALU = {0b00010: 'ADD', 0b00011: 'ADDC', 0b00001: 'ADDS', 0b01010: 'ADDX', 0b01110: 'AND', 0b01011: 'ASL',
       0b01111: 'ASR', 0b10011: 'CLR', 0b10110: 'COMR', 0b11000: 'COML', 0b01001: 'LCCR', 0b11011: 'LSL',
       0b11001: 'LSLB', 0b00111: 'LSR', 0b11010: 'LSRB', 0b00000: 'NOP', 0b01101: 'OR', 0b10001: 'RCE',
       0b10000: 'RCER', 0b10010: 'RCR', 0b10111: 'ROR', 0b00101: 'SBC', 0b01000: 'SBCR', 0b11100: 'SET',
       0b00100: 'SUB', 0b00110: 'SUBR', 0b10100: 'TRAA', 0b10101: 'TRAB', 0b01100: 'XOR', 0b11101: 'SUBS',
       0b11110: 'SGN', 0b11111: 'NORM'}   # ST18932 codes, names ours: SGN = R negated if SR
DST4 = ['D', 'F', 'A', 'B']
ZSRC_IN = ['D', 'F', 'A', 'B', 'T', 'CCR', 'Z?6', 'Z?7']
PINC = ['', '+1', '+K?', '-1']
ZDST_IN = ['', 'ROUT', '[Y0]', '[Y1]', '[E0]', '[E1]', '[X0]', '[X1]']
ZDST_DI = ['', 'X0', 'ROUT', 'X1', '[Y0]', 'Y0', '[Y1]', 'Y1', '[E0]', 'E0', '[E1]', 'E1', '[X0]', 'C0', 'LCR', 'C1']
ZDST_BR = ['', 'Z?1', '[Y0]', '[Y1]', 'Z?4', 'Z?5', '[X0]', '[X1]']
SVR_ZSRC = ['X0', 'X1', 'Y0', 'Y1', 'E0', 'E1', 'C0', 'C1', 'AMR', 'LC', 'A', 'F', 'D', 'STA', 'B', 'S?15']
SVR_ZDST = ['', 'ROUT', 'Y', 'AMR', 'E', 'STR', 'X', 'D?7']
COND = {0b0100: 'BE3', 0b0010: 'BE4', 0b0011: 'BE5', 0b0001: 'BE6', 0b0000: 'ALWAYS', 0b1100: 'BS0', 0b1101: 'BS1',
        0b1110: 'BS2', 0b1010: 'CI', 0b0110: 'CR', 0b1011: 'MOVF', 0b0111: 'OVF', 0b1111: 'RDYOIN', 0b1001: 'SI',
        0b0101: 'SR', 0b1000: 'Z'}
JDST = ['AMR', 'LCD', 'Y0', 'Y1', 'CRR', 'EN', 'EF', 'NONE']
KDST = ['X0', 'X1', 'LCI-LCR', 'NONE', 'E0', 'E1', 'C0', 'C1']
MODE = ['', 'REAL', 'DBPR', 'CPLX']

def b(w, hi, lo):
    return (w >> lo) & ((1 << (hi - lo + 1)) - 1)

def zpart(w, table):
    zd = table[b(w, 3, 1)]
    s = []
    if zd: s.append('Z->' + zd)
    if w & 1: s.append('Z->T')
    return s

def ptrs(w, full=True):
    """post-modification fields: CE (bits 9-8), Y (7-6), X (5-4); branches only have X"""
    s = []
    if full and b(w, 9, 8): s.append('CE' + PINC[b(w, 9, 8)])
    if full and b(w, 7, 6): s.append('Y' + PINC[b(w, 7, 6)])
    if b(w, 5, 4): s.append('X' + PINC[b(w, 5, 4)])
    return s

def alu(w, l, r, dst):
    code = b(w, 21, 17)
    return '%s(%s,%s)->%s' % (ALU.get(code, 'ALU?%02x' % code), l, r, dst)

def dis_text(w):
    if w >> 30 == 0:  # OPIN
        l = LSRC_IN[b(w, 26, 24)]; r = RSRC[b(w, 28, 27)]
        dst = DST4[b(w, 16, 15)]
        s = ['OPIN', alu(w, 'P' if w >> 23 & 1 else 'L', ('A/B' if w >> 22 & 1 else 'R'), dst), 'L=' + l, 'R=' + r]
        if w >> 29 & 1: s.append('L->T')
        if w >> 11 & 1: s.append('L->M')
        if w >> 10 & 1: s.append('R->N')
        s.append('Z=' + ZSRC_IN[b(w, 14, 12)])
        return ' '.join(s + ptrs(w) + zpart(w, ZDST_IN))
    if w >> 29 == 0b010:  # OPDI
        l = '%s[%03x]' % (LSRC_DI[b(w, 26, 24)], b(w, 15, 4)); r = RSRC[b(w, 28, 27)]
        s = ['OPDI', alu(w, 'L', ('A' if w >> 22 & 1 else 'R'), 'A' if w >> 16 & 1 else 'F'), 'L=' + l, 'R=' + r,
             'Z=' + ('F' if w >> 23 & 1 else 'D')]
        zd = ZDST_DI[b(w, 3, 0)]
        if zd: s.append('Z->' + zd)
        return ' '.join(s)
    if w >> 27 == 0b01110:  # OPIM
        l = LSRC_IN[b(w, 26, 24)]
        return 'OPIM %s L=%s R=#%04x' % (alu(w, 'P' if w >> 23 & 1 else 'L', 'A' if w >> 22 & 1 else 'R',
                                               'A' if w >> 16 & 1 else 'F'), l, b(w, 15, 0))
    if w >> 27 == 0b01111:  # shifts
        l = '%s[%03x]' % (LSRC_DI[b(w, 26, 24)], b(w, 15, 4))
        return '%s %d L=%s%s ->%s low4=%x' % (['ASR', 'LSL', 'LSR', 'ROR'][b(w, 22, 21)], b(w, 20, 17),
                                              'P' if w >> 23 & 1 else l, '', 'A' if w >> 16 & 1 else 'F', b(w, 3, 0))
    if w >> 26 == 0b011000:  # SVR
        s = ['SVR', SVR_ZSRC[b(w, 25, 22)], '[%03x]' % b(w, 15, 4), 'mid=%x' % b(w, 21, 16)]
        zd = SVR_ZDST[b(w, 3, 1)]
        if zd: s.append('->' + zd)
        if w & 1: s.append('Z->T')
        return ' '.join(s)
    if w >> 29 == 0b100:  # BRI
        c = b(w, 26, 23)
        s = ['B%s' % ('SR' if w >> 22 & 1 else ''), ('' if w >> 27 & 1 else 'NOT ') + COND[c], '%04x' % b(w, 21, 6)]
        if w >> 28 & 1: s.append('via RAS')
        return ' '.join(s + ptrs(w, False) + zpart(w, ZDST_BR))
    if w >> 28 == 0b1010:  # BRC
        c = b(w, 26, 23)
        s = ['BC%s' % ('SR' if w >> 22 & 1 else ''), ('' if w >> 27 & 1 else 'NOT ') + COND[c],
             ['NONE', 'F', 'A', 'B', 'T', 'S5', 'S6', 'S7'][b(w, 14, 12)]]
        if w >> 19 & 1: s.append('RTI')
        return ' '.join(s + ptrs(w, False) + zpart(w, ZDST_BR))
    if w >> 30 == 0b11:  # INI
        s = ['INI']
        if b(w, 29, 27) != 7 or b(w, 19, 12): s.append('%s=#%02x' % (JDST[b(w, 29, 27)], b(w, 19, 12)))
        if b(w, 26, 24) != 3: s.append('%s=#%03x' % (KDST[b(w, 26, 24)], b(w, 11, 0)))
        if b(w, 23, 22): s.append('MODE=' + MODE[b(w, 23, 22)])
        if w >> 21 & 1: s.append('SAT')
        if w >> 20 & 1: s.append('ADOF')
        return ' '.join(s)
    if w >> 26 == 0b011001:  # ST18932: SVR-like transfer from a second register bank (layout guessed)
        s = ['SVR2', 'r%d' % b(w, 25, 22), '[%03x]' % b(w, 15, 4), 'mid=%x' % b(w, 21, 16)]
        zd = SVR_ZDST[b(w, 3, 1)]
        if zd: s.append('->' + zd)
        if w & 1: s.append('Z->T')
        return ' '.join(s)
    if w >> 26 == 0b011010:  # ST18932: second INI ("rini"), writes control register bits 25-22 (guessed)
        return 'RINI r%d=#%06x' % (b(w, 25, 22), w & 0x3FFFFF)
    return 'UNKNOWN top6=%02x' % (w >> 26)

def dis(w):
    """dis_text(), plus EXTRA=bits where the text does not describe every bit (st18asm.py XORs them back in),
    so that any disassembly assembles to the same words"""
    t = dis_text(w)
    import st18asm
    try:
        r = st18asm.encode(t) ^ w
    except st18asm.AsmError:
        return '.word %08x ; %s' % (w, t)
    return t + (' EXTRA=%x' % r if r else '')

if __name__ == '__main__':
    args = sys.argv[1:]
    if not args:
        sys.exit('usage: st18dis.py <file.csp> [main|init]')
    ws, chk, tchk, pid = load(args[0], args[1] if len(args) > 1 else 'main')
    print('; %d words, checksum %04x (stored %04x), program ID %04x' % (len(ws), chk, tchk, pid))
    for i, w in enumerate(ws):
        print('%03x: %08x  %s' % (i, w, dis(w)))
