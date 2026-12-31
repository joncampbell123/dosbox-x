#!/usr/bin/env python3
# Generates OUTDIR/weitek.asm: random instructions for the Weitek 3167 and 4167 ("weitek=true" in [dosbox], cputype=386 or
# 486). The expected results come from the model below, with exact fractions, written after Weitek's data sheets.
# usage: gen_weitek.py OUTDIR [seed]
import random, sys
from fractions import Fraction as Fr
from math import isqrt

rnd = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)

F = {4: (24, 127, 255), 8: (53, 1023, 2047)}		# significand bits, bias, largest exponent field
QNAN = {4: 0x7FFFFFFF, 8: 0x7FFFFFFFFFFFFFFF}
IE, EE, ZE, OE, UE, PE, UOE = 1, 2, 4, 8, 16, 32, 64
ADD, LOAD, MUL, STORE, SUBR, DIVR, MULN, FLOAT, CMPT, TSTT, NEG, ABS, CMP, TST, AMUL, FIX = range(16)
CVTS, CVTD, MAC, SQRT, MACDD, SUB = range(16, 22)
LDCTX, STCTX, MACD, LOADD = 0x30, 0x31, 0x32, 0x34

def unpack(v, n):
    """sign and one of: 'nan', 'inf', a fraction (denormals are zero)"""
    p, bias, top = F[n]
    s, e, m = v >> (8 * n - 1), (v >> (p - 1)) & top, v & ((1 << (p - 1)) - 1)
    if e == top: return s, 'nan' if m else 'inf'
    if e == 0: return s, Fr(0)
    return s, Fr(m | 1 << (p - 1)) * Fr(2) ** (e - bias - p + 1)

def pack(s, x, n):
    p, bias, top = F[n]
    if x == 'nan': return QNAN[n]
    if x == 'inf': return s << (8 * n - 1) | top << (p - 1)
    assert x == 0
    return s << (8 * n - 1)

def to_integral(x, s, mode):
    """x >= 0 to an integer"""
    q, r = divmod(x.numerator, x.denominator)
    r = Fr(r, x.denominator)
    if mode == 0: up = r > Fr(1, 2) or (r == Fr(1, 2) and q & 1)
    elif mode == 1: up = False
    else: up = r != 0 and (s == 1) == (mode == 3)
    return q + up, r != 0

class Chip:
    def __init__(self):
        self.r, self.ctx = [0] * 32, 0x03FF0000

    def flag(self, f): self.set_ctx(self.ctx | f)
    def set_ctx(self, v):
        v &= ~EE
        self.ctx = v | (EE if v & 0xFD & ~(v >> 16) else 0)

    def rounded(self, s, x, n, sticky=False):
        """|value| = x, a little more if sticky"""
        p, bias, top = F[n]
        mode = (self.ctx >> 26) & 3
        e = x.numerator.bit_length() - x.denominator.bit_length()
        if Fr(2) ** e > x: e -= 1
        q, inx = to_integral(x / Fr(2) ** (e - p + 1) + (Fr(1, 1 << 80) if sticky else 0), s, mode)
        if q == 1 << p: q, e = q >> 1, e + 1
        if e + bias >= top:
            self.flag(OE | PE)
            if mode == 1 or (mode == 2 and s) or (mode == 3 and not s): return s << (8 * n - 1) | (top << (p - 1)) - 1
            return pack(s, 'inf', n)
        if e + bias <= 0:
            self.flag(UE | PE)
            return pack(s, Fr(0), n)
        if inx: self.flag(PE)
        return s << (8 * n - 1) | (e + bias) << (p - 1) | q & ((1 << (p - 1)) - 1)

    def invalid(self, n):
        self.flag(IE)
        return QNAN[n]

    def add(self, a, b, n, sub=False):
        (sa, x), (sb, y) = unpack(a, n), unpack(b, n)
        if 'nan' in (x, y): return self.invalid(n)
        sb ^= sub
        if x == 'inf' or y == 'inf':
            if x == y and sa != sb: return self.invalid(n)
            return pack(sa if x == 'inf' else sb, 'inf', n)
        t = (-x if sa else x) + (-y if sb else y)
        if t == 0:
            if x == 0 and y == 0 and sa == sb: return pack(sa, Fr(0), n)
            return pack(int((self.ctx >> 26) & 3 == 3), Fr(0), n)
        return self.rounded(int(t < 0), abs(t), n)

    def mul(self, a, b, n):
        (sa, x), (sb, y) = unpack(a, n), unpack(b, n)
        if 'nan' in (x, y): return self.invalid(n)
        if 'inf' in (x, y): return self.invalid(n) if 0 in (x, y) else pack(sa ^ sb, 'inf', n)
        return self.rounded(sa ^ sb, x * y, n) if x * y else pack(sa ^ sb, Fr(0), n)

    def div(self, a, b, n):
        (sa, x), (sb, y) = unpack(a, n), unpack(b, n)
        if 'nan' in (x, y) or (x == y and x in ('inf', 0)): return self.invalid(n)
        if x == 'inf' or y == 0:
            if x != 'inf': self.flag(ZE)
            return pack(sa ^ sb, 'inf', n)
        if x == 0 or y == 'inf': return pack(sa ^ sb, Fr(0), n)
        return self.rounded(sa ^ sb, x / y, n)

    def sqrt(self, a, n):
        s, x = unpack(a, n)
        if x == 'nan' or (s and x != 0): return self.invalid(n)
        if x == 'inf' or x == 0: return pack(s, x, n)
        v = x * Fr(4) ** 1200						# an integer
        assert v.denominator == 1
        v = v.numerator << 400
        q = isqrt(v)
        return self.rounded(0, Fr(q, 1 << 1400), n, q * q != v)

    def abs(self, a, n):
        s, x = unpack(a, n)
        if x == 'nan': return self.invalid(n)
        return pack(0, Fr(0), n) if x == 0 else a & ~(1 << (8 * n - 1))

    def cvt(self, a, n, to):
        s, x = unpack(a, n)
        if x == 'nan': return self.invalid(to)
        return pack(s, x, to) if x == 'inf' or x == 0 else self.rounded(s, x, to)

    def fix(self, a, n):
        s, x = unpack(a, n)
        if x == 'nan': return self.invalid(4)
        if x != 'inf':
            q, inx = to_integral(x, s, 1 if self.ctx & 0x02000000 else (self.ctx >> 26) & 3)
            if q <= 0x7FFFFFFF + s:
                if inx: self.flag(PE)
                return -q & 0xFFFFFFFF if s else q
        self.flag(OE | PE)
        return 0x80000000 if s else 0x7FFFFFFF

    def compare(self, a, b, n, trap):
        (sa, x), (sb, y) = unpack(a, n), unpack(b, n)
        if 'nan' in (x, y):
            cc = 0x4500
            if trap: self.flag(IE)
        else:
            x, y = [(Fr(2) ** 5000 if v == 'inf' else v) * (-1 if s else 1) for s, v in ((sa, x), (sb, y))]
            cc = 0x4000 if x == y else 0x0100 if x < y else 0
        self.ctx = self.ctx & ~0xFF00 | cc

    def get(self, i, n): return self.r[i] if n == 4 else self.r[i & 30] << 32 | self.r[i | 1]
    def put(self, i, v, n):
        if n == 4: self.r[i] = v
        else: self.r[i & 30], self.r[i | 1] = v >> 32, v & 0xFFFFFFFF
    def src(self, i, data, n):
        if i: return self.get(i, n)
        return data if n == 4 else data << 32 | self.r[1]

    def write(self, off, data):
        op, t, f = off >> 10 & 63, off >> 2 & 31, off >> 5 & 28 | off & 3
        n, o = (8, op & 31) if op & 32 else (4, op)
        if op == LDCTX: self.set_ctx(data)
        elif o == LOAD: self.r[t] = self.src(f, data, 4)
        elif op == LOADD: self.put(t, self.src(f, data, 4 if t & 1 else 8), 4 if t & 1 else 8)
        elif op == CVTS: self.put(t, self.cvt(self.src(f, data, 8), 8, 4), 4)
        elif op == CVTD: self.put(t, self.cvt(self.src(f, data, 4), 4, 8), 8)
        elif op == MAC: self.put(2, self.add(self.r[2], self.mul(self.r[t], self.src(f, data, 4), 4), 4), 4)
        elif op == MACD:
            a, b = self.cvt(self.r[t], 4, 8), self.cvt(self.src(f, data, 4), 4, 8)
            self.put(2, self.add(self.get(2, 8), self.mul(a, b, 8), 8), 8)
        elif op == MACDD: self.put(2, self.add(self.get(2, 8), self.mul(self.get(t, 8), self.src(f, data, 8), 8), 8), 8)
        elif o == FLOAT:
            v = self.src(f, data, 4)
            s = v >> 31
            v = (1 << 32) - v if s else v
            self.put(t, self.rounded(s, Fr(v), n) if v else 0, n)
        elif o == FIX: self.put(t, self.fix(self.src(f, data, n), n), 4)
        elif o in (STORE, STCTX & 31) or o > SUB: raise ValueError(op)
        else:
            a, b = self.get(t, n), self.src(f, data, n)
            if o in (CMP, CMPT): self.compare(b, a, n, o == CMPT)
            elif o in (TST, TSTT): self.compare(b, 0, n, o == TSTT)
            else:
                sign = 1 << (8 * n - 1)
                self.put(t, {ADD: lambda: self.add(a, b, n), SUB: lambda: self.add(a, b, n, True), SUBR: lambda: self.add(b, a, n, True),
                    MUL: lambda: self.mul(a, b, n), MULN: lambda: self.mul(a ^ sign, b, n), AMUL: lambda: self.abs(self.mul(a, b, n), n),
                    DIVR: lambda: self.div(b, a, n), SQRT: lambda: self.sqrt(b, n), NEG: lambda: self.add(0, b, n, True),
                    ABS: lambda: self.abs(b, n)}[o](), n)

chip, rec = Chip(), []

def w(off, data, size=4):
    """a write; misaligned: two instructions"""
    data &= (1 << 8 * size) - 1
    rec.append((size, off, data))
    k = off & 3
    chip.write(off, data << 8 * k & 0xFFFFFFFF)
    if k + size > 4: chip.write((off & ~3) + 4, data >> 8 * (4 - k))

def rd(off, value): rec.append((0x80, off, value))
def check(i): rd(rnd.choice([STORE, STORE | 32, LOADD]) << 10 | i << 2, chip.r[i])
def check_ctx(): rd(STCTX << 10, chip.ctx)
def operands(t, f): return t << 2 | (f >> 2) << 7 | f & 3

def number(n):
    p, bias, top = F[n]
    k = rnd.random()
    if k < .12: e = rnd.choice([0, 1, top - 1, top])
    elif k < .25: e = rnd.randrange(top + 1)
    elif k < .4: e = bias + rnd.randrange(28, 34)			# around the largest integers
    else: e = bias + rnd.randrange(-4, 5)
    m = rnd.choice([0, 0, 1, (1 << (p - 1)) - 1, rnd.getrandbits(p - 1), rnd.getrandbits(p - 1), rnd.getrandbits(8) << (p - 9)])
    return rnd.getrandbits(1) << (8 * n - 1) | e << (p - 1) | m

def fill(i, n):
    v = number(n)
    if n == 4: w(LOAD << 10 | i << 2, v)
    else:
        w(LOAD + 32 << 10 | (i | 1) << 2, v & 0xFFFFFFFF)
        w(LOAD + 32 << 10 | (i & 30) << 2, v >> 32)

w(LDCTX << 10, 0x03FF0000)
for i in range(32): w(LOAD << 10 | i << 2, number(4))
OPS = [ADD, MUL, SUBR, DIVR, MULN, CMPT, TSTT, NEG, ABS, CMP, TST, AMUL, SQRT, SUB, FLOAT, FIX]
while len(rec) < 5200:
    k = rnd.random()
    if k < .08:
        w(LDCTX << 10, rnd.choice([0, 0, 0xC]) << 28 | rnd.randrange(8) << 25 | 0x01FF0000 | rnd.choice([0, 0, 0x4000, 0x7D]))
        check_ctx()
        continue
    op = rnd.choice(OPS)
    n = rnd.choice([4, 8])
    if k < .25: op, n = rnd.choice([(CVTS, 8), (CVTD, 4), (MAC, 4), (MACD, 4), (MACDD, 8), (LOADD, 8), (LOAD, 4)])
    t, f = rnd.randrange(32), rnd.randrange(32)
    if n == 8 or op in (CVTS, CVTD, MACD): t, f = t & 30, f & 30 if n == 8 else f
    if rnd.random() < .7: fill(t, 4 if op in (CVTS, CVTD) else n)
    if f and rnd.random() < .7: fill(f, n)
    if op == FLOAT and f: w(LOAD << 10 | f << 2, rnd.choice([rnd.getrandbits(32), rnd.getrandbits(12), 0, 0x80000000, 0x7FFFFFC0]))
    data = rnd.getrandbits(32) if op == FLOAT else number(n) >> (32 if n == 8 else 0)
    code = (op | 32 if n == 8 and op < 32 and op not in (CVTS, MACDD) else op) << 10
    w(code | operands(t, f), data, 1 if f else 4)
    if op in (MAC, MACD, MACDD): t = 2
    check(t)
    if op not in (MAC,): check(t | 1)
    if rnd.random() < .5: check_ctx()
    if rnd.random() < .03:						# a misaligned access: two instructions, with the parts of the data
        i = rnd.randrange(1, 30)
        w(LOAD << 10 | i << 2 | 2, 0x11223344)
        check(i); check(i + 1)
def directed(op, a, b):						# both rounding to nearest and up, with the flags
    for mode in 0x03FF0000, 0x0BFF0000:
        w(LDCTX << 10, mode)
        w(LOAD << 10 | 5 << 2, a)
        w(op << 10 | 5 << 2, b)
        check(5)
        check_ctx()
directed(MUL, 0x00800000, 0x3F000000)					# an exact result that is too small: UE and PE
directed(MUL, 0x7F000000, 0xC0000000)					# an exact one that is too large
directed(ABS, 0, 0x80000001)						# a denormal
directed(FIX, 0, 0x4F000000)						# 2^31
directed(FIX, 0, 0xCF000000)
directed(FIX, 0, 0x7FC00000)
directed(NEG, 0, 0)
directed(MULN, 0, 0x3F800000)
for i in range(32): check(i)
check_ctx()

with open(sys.argv[1] + '/weitek.asm', 'w') as out:
    out.write('''; generated by gen_weitek.py
	cpu 486
	org 100h
start:	xor eax, eax
	int 11h
	test eax, 1000000h
	jnz present
	mov dx, nochip
	mov ah, 9
	int 21h
	mov ax, 4C01h
	int 21h
present:
	xor eax, eax					; FS and ES with a limit of 4 GB
	mov ax, ds
	shl eax, 4
	add eax, gdt
	mov [gdtr+2], eax
	cli
	lgdt [gdtr]
	mov eax, cr0
	or al, 1
	mov cr0, eax
	jmp short $+2
	mov bx, 8
	mov fs, bx
	mov es, bx
	and al, 0FEh
	mov cr0, eax
	jmp short $+2
	xor ax, ax
	mov fs, ax
	mov ax, ds
	mov es, ax
	sti

	mov si, table
.next:	cmp si, table_end
	jae .done
	inc dword [count]
	mov edi, 0C0000000h
	mov di, [si+1]
	mov eax, [si+3]
	mov cl, [si]
	add si, 7
	cmp cl, 4
	je .w4
	ja .read
	mov [fs:edi], al
	jmp .next
.w4:	mov [fs:edi], eax
	jmp .next
.read:	mov ebx, [fs:edi]
	cmp ebx, eax
	je .next
	inc dword [errors]
	cmp dword [errors], 8
	ja .next
	push eax					; the first ones: number, offset, result, expected
	mov eax, [count]
	call hex
	movzx eax, di
	call hex
	mov eax, ebx
	call hex
	pop eax
	call hex
	call newline
	jmp .next
.done:
	; block access: the registers are neighbours. ws8 to ws11 times 2, 3, 4, 5
	mov eax, 3FF0000h
	mov [fs:dword 0C000C000h], eax
	mov eax, 3F800000h
	mov edi, 0C0000420h
	mov ecx, 4
	push es
	push fs
	pop es
	cld
	a32 rep stosd
	push es
	mov esi, floats
	mov edi, 0C0000820h
	mov ecx, 4
	a32 rep movsd
	pop es
	pop es
	mov esi, 0C0000C20h
	mov edi, buffer
	mov ecx, 4
	a32 fs rep movsd
	mov si, floats
	mov di, buffer
	mov cx, 8
	repe cmpsw
	je .block
	inc dword [errors]
	mov dx, tblock
	mov ah, 9
	int 21h
.block:
	; IRQ 13 for a division by zero, once
	push es
	mov ax, 3575h
	int 21h
	mov [old75], bx
	mov [old75+2], es
	pop es
	mov dx, irq
	mov ax, 2575h
	int 21h
	in al, 0A1h
	mov [mask+1], al
	and al, 0DFh
	out 0A1h, al
	in al, 21h
	mov [mask], al
	and al, 0FBh
	out 21h, al
	mov dword [fs:dword 0C000C000h], 3FB0000h		; ZE is not masked
	mov dword [fs:dword 0C0000404h], 0
	mov dword [fs:dword 0C0001404h], 3F800000h		; 1 / ws1
	mov ebp, [fs:dword 0C000C400h]
	mov dword [fs:dword 0C0001404h], 3F800000h		; no second one, the line is up
	mov cx, 2000
.wait:	in al, 61h
	loop .wait
	mov eax, [fs:dword 0C000C400h]
	mov dword [fs:dword 0C000C000h], 3FF0000h
	mov ebx, [fs:dword 0C000C400h]
	push eax
	mov al, [mask]
	out 21h, al
	mov al, [mask+1]
	out 0A1h, al
	push ds
	lds dx, [old75]
	mov ax, 2575h
	int 21h
	pop ds
	pop eax
	cmp eax, 3FB0006h
	jne .bad
	cmp ebp, eax
	jne .bad
	cmp ebx, 3FF0000h
	jne .bad
	cmp word [irqs], 1
	je .good
.bad:	inc dword [errors]
	push ebx
	call hex
	pop eax
	call hex
	movzx eax, word [irqs]
	call hex
	mov dx, tirq
	mov ah, 9
	int 21h
.good:	mov eax, [count]
	call hex
	mov eax, [errors]
	call hex
	call newline
	mov ax, 4C00h
	cmp dword [errors], 0
	je .exit
	inc ax
.exit:	int 21h

irq:	push ax
	inc word [cs:irqs]
	xor al, al
	out 0F0h, al
	mov al, 20h
	out 0A0h, al
	out 20h, al
	pop ax
	iret

hex:	pushad
	mov cx, 8
.h:	rol eax, 4
	push eax
	and al, 15
	cmp al, 10
	sbb al, 69h
	das
	mov dl, al
	mov ah, 2
	int 21h
	pop eax
	loop .h
	mov dl, 32
	mov ah, 2
	int 21h
	popad
	ret
newline: pusha
	mov dx, crlf
	mov ah, 9
	int 21h
	popa
	ret

crlf	db 13, 10, 36
nochip	db 'no Weitek coprocessor', 13, 10, 36
tblock	db 'block access is wrong', 13, 10, 36
tirq	db 'IRQ 13 is wrong', 13, 10, 36
	align 4
count	dd 0
errors	dd 0
floats	dd 40000000h, 40400000h, 40800000h, 40A00000h
buffer	times 4 dd 0
old75	dw 0, 0
irqs	dw 0
mask	dw 0
	align 8
gdt	dq 0
	dw 0FFFFh, 0, 9200h, 0CFh
gdtr	dw 15
	dd 0
table:
''')
    for size, off, data in rec: out.write('\tdb %d\n\tdw %d\n\tdd %d\n' % (size, off, data))
    out.write('table_end:\n')
