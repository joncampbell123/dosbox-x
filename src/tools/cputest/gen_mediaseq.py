#!/usr/bin/env python3
"""MEDIASEQ: random sequences of MMX, SSE, SSE2, x87 and integer instructions with SETcc, CMOVcc and Jcc, in real mode.
One line for each: its number and a checksum of 16 runs over the general, MMX and XMM registers, MXCSR, the defined flags
and memory. For the dynamic cores, which keep registers and flags in the host CPU between the calls of the C++ code.
Needs a CPU with SSE2.
MEDIAMOV (third argument "moves"): the same with mostly moves, shuffles, logic and shifts of MMX and XMM registers, which
the ARMv8 back end of dynamic_rec translates (core_dynrec/dyn_media_neon.h).
MEDIAFP (third argument "arith"): mostly SSE and SSE2 floating point arithmetic and conversions with ordinary numbers and some special ones
(zeros, denormals, limits, infinities, NaN), with several values of MXCSR: PE set or not, rounding, flush to zero.
MEDIARCP (third argument "rcp"): MEDIAFP with RCPPS, RSQRTPS and the SS forms. Real CPUs differ in their results.
MEDIASS3 (third argument "sse3"): MEDIAFP with HADDPS, HSUBPS, ADDSUBPS, ROUNDPS, DPPS and the PD, SS and SD forms: needs SSE4.1.
usage: gen_mediaseq.py OUTDIR [seed [moves|arith|rcp|sse3]]"""
import random, sys
COUNT = 500
rnd = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
R32 = ['eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp']
CC = ['o', 'no', 'b', 'ae', 'e', 'ne', 'be', 'a', 's', 'ns', 'p', 'np', 'l', 'ge', 'le', 'g']
MMX = '''punpcklbw punpcklwd punpckldq packsswb pcmpgtb pcmpgtw pcmpgtd packuswb punpckhbw punpckhwd punpckhdq packssdw pcmpeqb
pcmpeqw pcmpeqd psrlw psrld psrlq pmullw psubusb psubusw pand paddusb paddusw pandn psraw psrad pmulhw psubsb psubsw por
paddsb paddsw pxor psllw pslld psllq pmaddwd psubb psubw psubd paddb paddw paddd'''.split()
MMXEXT = 'pminub pmaxub pavgb pavgw pmulhuw pminsw pmaxsw psadbw'.split()
BOTH = MMX + MMXEXT + 'paddq psubq pmuludq'.split()     # with MMX and with XMM registers
PS = 'addps subps mulps divps minps maxps sqrtps andps andnps orps xorps unpcklps unpckhps cvtdq2ps cvtps2dq cvttps2dq addpd subpd mulpd minpd maxpd'.split()
SS = 'addss subss mulss divss minss maxss sqrtss'.split()
SD = 'addsd subsd mulsd divsd minsd maxsd sqrtsd'.split()

r32 = lambda: rnd.choice(R32)
mm = lambda: 'mm%d' % rnd.randrange(8)
xmm = lambda: 'xmm%d' % rnd.randrange(8)
cc = lambda: rnd.choice(CC)
imm = lambda: rnd.randrange(256)
def mem(size, align=1):
    a = rnd.randrange(0, 129 - size, align)
    return '[%sbuf+%d]' % (rnd.choice(['', '', 'fs:']), a)
def rm(reg, size, align=1, name=''): return reg() if rnd.random() < .6 else name + ' ' + mem(size, align)

def integer(label):
    k = rnd.randrange(9)
    if k < 4: return ['%s %s, %s' % (rnd.choice(['add', 'sub', 'cmp', 'and', 'or', 'xor', 'adc', 'sbb', 'test']), rm(r32, 4, 1, 'dword'), r32())]
    if k == 4: return ['set%s %s' % (cc(), rnd.choice(['al', 'bl', 'ch', 'dh', 'byte ' + mem(1)]))]
    if k == 5: return ['cmov%s %s, %s' % (cc(), r32(), rm(r32, 4, 1, 'dword'))]
    if k == 6: return ['j%s %s' % (cc(), label), 'not %s' % r32(), label + ':']
    if k == 7: return ['mov %s, %s' % (r32(), rm(r32, 4, 1, 'dword'))]
    return ['%s %s' % (rnd.choice(['inc', 'dec', 'neg', 'bswap']), r32())]

def mmx(label):
    k = rnd.randrange(16)
    if k < 6: return ['%s %s, %s' % (rnd.choice(BOTH), mm(), rm(mm, 8))]
    if k == 6: return ['movd %s, %s' % (mm(), rm(r32, 4, 1, 'dword'))]
    if k == 7: return ['movd %s, %s' % (rm(r32, 4, 1, 'dword'), mm())]
    if k == 8: return ['movq %s, %s' % ((mm(), rm(mm, 8)) if rnd.random() < .5 else (rm(mm, 8), mm()))]
    if k == 9: return ['pshufw %s, %s, %d' % (mm(), rm(mm, 8), imm())]
    if k == 10: return ['pinsrw %s, %s, %d' % (mm(), rm(r32, 2, 1, 'word'), imm())]
    if k == 11: return ['pextrw %s, %s, %d' % (r32(), mm(), imm())]
    if k == 12: return ['pmovmskb %s, %s' % (r32(), mm())]
    if k == 13: return ['movntq qword %s, %s' % (mem(8), mm())]
    if k == 14: return [rnd.choice(['cvtpi2ps %s, %s' % (xmm(), rm(mm, 8)), 'cvtps2pi %s, %s' % (mm(), rm(xmm, 8, 1, 'qword')),
        'cvttps2pi %s, %s' % (mm(), rm(xmm, 8, 1, 'qword')), 'movq2dq %s, %s' % (xmm(), mm()), 'movdq2q %s, %s' % (mm(), xmm())])]
    return ['%s %s, %d' % (rnd.choice(['psrlw', 'psrad', 'psllq', 'psraw', 'pslld']), mm(), rnd.randrange(70))]

def sse(label):
    k = rnd.randrange(17)
    if k < 2: return ['%s %s, %s' % (rnd.choice(PS), xmm(), rm(xmm, 16, 16))]
    if k == 2: return ['%s %s, %s' % (rnd.choice(SS), xmm(), rm(xmm, 4, 1, 'dword'))]
    if k == 3: return ['%s %s, %s' % (rnd.choice(SD), xmm(), rm(xmm, 8, 1, 'qword'))]
    if k == 4: return ['%s %s, %s' % (rnd.choice(BOTH), xmm(), rm(xmm, 16, 16))]
    if k == 5: return ['%s %s, %s' % ((rnd.choice(['movups', 'movdqu', 'movupd']),) + ((xmm(), rm(xmm, 16)) if rnd.random() < .5 else (rm(xmm, 16), xmm())))]
    if k == 6: return ['%s %s, %s' % ((rnd.choice(['movaps', 'movdqa']),) + ((xmm(), rm(xmm, 16, 16)) if rnd.random() < .5 else (rm(xmm, 16, 16), xmm())))]
    if k == 7: return ['%s %s, %s' % (rnd.choice(['cvtsi2ss', 'cvtsi2sd']), xmm(), rm(r32, 4, 1, 'dword'))]
    if k == 8: return ['%s %s, %s' % (rnd.choice(['cvtss2si', 'cvttss2si']), r32(), rm(xmm, 4, 1, 'dword'))]
    if k == 9: return ['%s %s, %s' % (rnd.choice(['cvtsd2si', 'cvttsd2si']), r32(), rm(xmm, 8, 1, 'qword'))]
    if k < 12: return ['%s %s, %s' % (rnd.choice(['comiss', 'ucomiss']), xmm(), rm(xmm, 4, 1, 'dword'))] + integer(label)
    if k == 12: return ['%s %s, %s, %d' % (rnd.choice(['shufps', 'pshufd', 'pshuflw', 'pshufhw', 'shufpd']), xmm(), rm(xmm, 16, 16), imm())]
    if k == 13: return [rnd.choice(['movmskps %s, %s', 'movmskpd %s, %s', 'pmovmskb %s, %s', 'movd %s, %s']) % (r32(), xmm())]
    if k == 14: return [rnd.choice(['movd %s, %s' % (xmm(), r32()), 'movnti dword %s, %s' % (mem(4), r32()), 'pinsrw %s, %s, %d' % (xmm(), r32(), imm()), 'pextrw %s, %s, %d' % (r32(), xmm(), imm())])]
    if k == 15: return ['%s %s, %s' % (('movss',) + ((xmm(), rm(xmm, 4, 1, 'dword')) if rnd.random() < .5 else (rm(xmm, 4, 1, 'dword'), xmm())))]
    return ['%s %s, %s, %d' % (rnd.choice(['cmpps', 'cmppd']), xmm(), rm(xmm, 16, 16), rnd.randrange(8))]

def media(label):
    k = rnd.randrange(13)
    if k == 0: return ['%s %s, %s' % (rnd.choice(['movlps', 'movhps', 'movlpd', 'movhpd']), xmm(), 'qword ' + mem(8))]
    if k == 1: return ['%s %s, %s' % (rnd.choice(['movlps', 'movhps', 'movlpd', 'movhpd']), 'qword ' + mem(8), xmm())]
    if k == 2: return ['%s %s, %s' % (rnd.choice(['movhlps', 'movlhps', 'movss', 'movsd', 'movapd', 'movupd']), xmm(), xmm())]
    if k == 3: return ['movq %s, %s' % ((xmm(), rm(xmm, 8, 1, 'qword')) if rnd.random() < .5 else (rm(xmm, 8, 1, 'qword'), xmm()))]
    if k == 4: return ['movsd %s, %s' % ((xmm(), 'qword ' + mem(8)) if rnd.random() < .5 else ('qword ' + mem(8), xmm()))]
    if k == 5: return ['%s %s, %s' % (rnd.choice(['unpcklps', 'unpckhps', 'unpcklpd', 'unpckhpd', 'punpcklqdq', 'punpckhqdq', 'andpd', 'andnpd', 'orpd', 'xorpd', 'andnps', 'pandn']), xmm(), rm(xmm, 16, 16))]
    if k < 8: return ['%s %s, %d' % (rnd.choice(['psrlw', 'psrld', 'psrlq', 'psraw', 'psrad', 'psllw', 'pslld', 'psllq', 'psrldq', 'pslldq']), xmm(), rnd.choice([0, 1, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65, 255, rnd.randrange(16), rnd.randrange(16)]))]
    if k == 8: return ['%s %s, %d' % (rnd.choice(['psrlw', 'psrld', 'psrlq', 'psraw', 'psrad', 'psllw', 'pslld', 'psllq']), mm(), rnd.choice([0, 1, 8, 15, 16, 31, 32, 63, 64, 255, rnd.randrange(16)]))]
    if k == 9: return ['%s %s, %s' % (rnd.choice(['movntps', 'movntpd', 'movntdq', 'movaps', 'movapd', 'movdqa']), 'oword ' + mem(16, 16), xmm())]
    if k == 10: return ['movd %s, %s' % ((xmm(), rm(r32, 4, 1, 'dword')) if rnd.random() < .5 else (rm(r32, 4, 1, 'dword'), xmm()))]
    return ['%s %s, %s' % ((rnd.choice(BOTH),) + ((xmm(), rm(xmm, 16, 16)) if rnd.random() < .5 else (mm(), rm(mm, 8))))]

def convert(label):
    x, y = ['xmm%d' % rnd.randrange(4), 'xmm%d' % rnd.randrange(4, 8)][::rnd.choice([1, -1])]
    f, d = sorted([x, y])
    k = rnd.randrange(12)
    fm = lambda size: '[buf+%d]' % rnd.randrange(0, 64, size)
    dm = lambda size: '[buf+%d]' % rnd.randrange(64, 128, size)
    # new flags of MXCSR and a number near a limit in the source, in one of three
    code = []
    if rnd.random() < .3:
        code = [rnd.choice(['ldmxcsr [modes]', 'ldmxcsr [modes+4]']),
            rnd.choice(['movss %s, [fedges+%d]' % (f, 4 * rnd.randrange(8)), 'shufps %s, %s, %d' % (f, f, imm())]) if rnd.random() < .5 else
            'movaps %s, [fedges+%d]' % (f, rnd.choice([0, 16])), 'mov%s, [dedges+%d]' % (rnd.choice(['sd ' + d, 'apd ' + d]), 16 * rnd.randrange(8))]
    if k == 0: code += ['%s %s, %s' % (rnd.choice(['cvtsi2ss', 'cvtsi2sd']), xmm(), rm(r32, 4, 1, 'dword'))]
    if k == 1: code += ['%s %s, %s' % (rnd.choice(['cvtss2si', 'cvttss2si']), r32(), rnd.choice([f, f, 'dword ' + fm(4)]))]
    if k == 2: code += ['%s %s, %s' % (rnd.choice(['cvtsd2si', 'cvttsd2si']), r32(), rnd.choice([d, d, 'qword ' + dm(8)]))]
    if k == 3: code += ['%s %s, %s' % (rnd.choice(['cvtps2dq', 'cvttps2dq', 'cvtps2dq', 'cvttps2dq', 'cvtdq2ps']), xmm(), rnd.choice([f, f, 'oword ' + fm(16)]))]
    if k == 4: code += ['%s %s, %s' % (rnd.choice(['cvtpd2dq', 'cvttpd2dq', 'cvtpd2ps', 'cvtpd2ps']), xmm(), rnd.choice([d, d, 'oword ' + dm(16)]))]
    if k == 5: code += ['%s %s, %s' % (rnd.choice(['cvtdq2pd', 'cvtps2pd', 'cvtps2pd']), xmm(), rnd.choice([f, f, 'qword ' + fm(4)]))]
    if k == 6: code += rnd.choice([['cvtss2sd %s, %s' % (xmm(), rnd.choice([f, 'dword ' + fm(4)]))], ['cvtsd2ss %s, %s' % (xmm(), rnd.choice([d, 'qword ' + dm(8)]))]])
    if k > 8:
        # with an MMX register: also the change to MMX state (TOP, and FLD1 finds a used register), and that CVTPI2xx with memory does not
        code += rnd.choice([[], [], ['emms'], ['fninit', 'fld1'], ['fninit', 'fldz', 'fld1']])
        code += [rnd.choice(['cvtpi2ps %s, %s' % (xmm(), rm(mm, 8)), 'cvtpi2pd %s, %s' % (xmm(), rm(mm, 8)),
            '%s %s, %s' % (rnd.choice(['cvtps2pi', 'cvttps2pi']), mm(), rnd.choice([f, f, 'qword ' + fm(4)])),
            '%s %s, %s' % (rnd.choice(['cvtpd2pi', 'cvttpd2pi']), mm(), rnd.choice([d, d, 'oword ' + dm(16)]))])]
        code += rnd.choice([[], ['%s %s, %s' % (rnd.choice(MMX), mm(), mm())], ['fld1', 'fnstsw [buf+%d]' % rnd.randrange(0, 128, 4), 'fnclex']])
    elif k > 6:
        op, a, b = rnd.choice([('ss', 'xmm%d' % rnd.randrange(4), rnd.choice([f, 'dword ' + fm(4)])), ('sd', 'xmm%d' % rnd.randrange(4, 8), rnd.choice([d, 'qword ' + dm(8)]))])
        code += rnd.choice([[], ['add eax, ebx'], ['inc ecx'], ['sahf']]) + ['%scomi%s %s, %s' % (rnd.choice(['', 'u']), op, a, b)] + integer(label)
    if rnd.random() < .5: code += ['stmxcsr [buf+%d]' % rnd.randrange(0, 128, 4)]
    return code

def reciprocal(label):
    a, b = 'xmm%d' % rnd.randrange(4), 'xmm%d' % rnd.randrange(4)
    if rnd.random() < .5: return ['%s %s, %s' % (rnd.choice(['rcpps', 'rsqrtps']), a, rnd.choice([b, 'oword [buf+%d]' % rnd.randrange(0, 64, 16)]))]
    return ['%s %s, %s' % (rnd.choice(['rcpss', 'rsqrtss']), a, rnd.choice([b, 'dword [%sbuf+%d]' % (rnd.choice(['', 'fs:']), rnd.randrange(0, 64, 4))]))]

def sse3(label):
    d = rnd.random() < .5
    x = lambda: 'xmm%d' % (rnd.randrange(4) + 4 * d)
    m = lambda size: '%s [%sbuf+%d]' % ({4: 'dword', 8: 'qword', 16: 'oword'}[size], rnd.choice(['', 'fs:']), rnd.randrange(0, 64, size) + 64 * d)
    size = rnd.choice([16, 8 if d else 4])
    code = ['ldmxcsr [modes+%d]' % (4 * rnd.randrange(8))] if rnd.random() < .3 else []
    k = rnd.random()
    if k < .1:
        # sums that are too large or denormal, in the first or the second step
        a, b = rnd.sample(['xmm%d' % (i + 4 * d) for i in range(4)], 2)
        code = ['ldmxcsr [modes]', 'movaps %s, [%s+%d]' % (a, ['fsums', 'dsums'][d], 16 * rnd.randrange([6, 4][d])), 'movaps %s, [%s]' % (b, ['fones', 'dones'][d]),
            'dpp%s %s, %s, %d' % ('sd'[d], *rnd.choice([(a, b), (b, a)]), rnd.choice([255, 255, 0x7F, 0x31, imm()]))]
    elif k < .3: code += ['dpp%s %s, %s, %d' % ('sd'[d], x(), rnd.choice([x(), m(16)]), rnd.choice([255, 0x71, 0x7F, 0x31, 0xF1, imm(), imm(), imm()]))]
    elif k < .65: code += ['%s%s %s, %s' % (rnd.choice(['haddp', 'hsubp', 'addsubp']), 'sd'[d], x(), rnd.choice([x(), m(16)]))]
    else: code += ['round%s%s %s, %s, %d' % ('p' if size == 16 else 's', 'sd'[d], x(), rnd.choice([x(), m(size)]), rnd.randrange(16))]
    if rnd.random() < .5: code += ['stmxcsr [buf+%d]' % rnd.randrange(0, 128, 4)]
    return code

def arith(label):
    # floats are in xmm0-3 and the first half of buf, doubles in xmm4-7 and the second half
    d = rnd.random() < .5
    x = lambda: 'xmm%d' % (rnd.randrange(4) + 4 * d)
    m = lambda size: '[%sbuf+%d]' % (rnd.choice(['', '', 'fs:']), rnd.randrange(0, 64, size) + 64 * d)
    if RCP and rnd.random() < .4: return reciprocal(label)
    if SSE3 and rnd.random() < .5: return sse3(label)
    if rnd.random() < .3: return convert(label)
    if rnd.random() < .15:
        # two numbers of the list with a new MXCSR: results near the smallest normal number, and the flags after it
        a, b = rnd.sample(['xmm%d' % (i + 4 * d) for i in range(4)], 2)
        i, j = (rnd.choice([4, 5, 6, 7, 8]) for i in range(2)) if rnd.random() < .7 else (rnd.randrange(16) for i in range(2))
        lst, size, mov = [('floats', 4, 'movss'), ('doubles', 8, 'movsd')][d]
        packed = rnd.random() < .5
        code = ['ldmxcsr [modes]', '%s %s, [%s+%d]' % (mov, a, lst, i * size), '%s %s, [%s+%d]' % (mov, b, lst, j * size)]
        if packed: code += ['%s %s, %s, 0' % (['shufps', 'shufpd'][d], r, r) for r in (a, b)]
        return code + ['%s%s%s %s, %s' % (rnd.choice(['mul', 'div', 'mul', 'div', 'add', 'sub']), 'sp'[packed], 'sd'[d], a, b), 'stmxcsr [buf+%d]' % rnd.randrange(0, 128, 4)]
    k = rnd.randrange(12)
    t, size = 'sp'[k & 1], [8 if d else 4, 16][k & 1]
    src = lambda: x() if rnd.random() < .5 else ['dword ', 'qword ', 'oword '][[4, 8, 16].index(size)] + m(size)
    t += 'sd'[d]
    if k < 8: return ['%s%s %s, %s' % (rnd.choice(['add', 'sub', 'mul', 'div', 'add', 'sub', 'mul', 'min', 'max', 'sqrt']), t, x(), src())]
    if k < 10: return ['cmp%s %s, %s, %d' % (t, x(), src().replace('qword ', ''), rnd.randrange(8))] if rnd.random() < .5 else ['%s %s, %s' % (['movaps', 'movapd'][d], x(), 'oword ' + m(16))]
    # new ordinary numbers, so that the results do not all end as infinity
    return ['%s %s, %s' % (['movaps', 'movapd'][d], x(), 'oword ' + m(16))]

def x87(label):
    # the MMX registers are x87 registers: empty before and after
    return ['emms', 'fild dword %s' % mem(4), 'fiadd dword %s' % mem(4), 'fistp %s' % rnd.choice(['dword ' + mem(4), 'qword ' + mem(8)])]

MOVES = sys.argv[3:4] == ['moves']
RCP = sys.argv[3:4] == ['rcp']
SSE3 = sys.argv[3:4] == ['sse3']
ARITH = RCP or SSE3 or sys.argv[3:4] == ['arith']
out = open(sys.argv[1] + ('/mediamov.asm' if MOVES else '/mediarcp.asm' if RCP else '/mediass3.asm' if SSE3 else '/mediafp.asm' if ARITH else '/mediaseq.asm'), 'w')
P = lambda s: out.write(s + '\n')
P('''; made by gen_mediaseq.py
	org 100h
''' + ('' if SSE3 else '	cpu p4\n') + '''	bits 16
	push cs
	pop fs
	mov eax, cr4
	or eax, 600h
	mov cr4, eax
	mov word [ptr_], table
next:
	mov dword [hash], 0
	mov dword [seed], 2463534242
	mov word [runs], 16
run:	mov di, regs
	mov cx, 8+32+16+32
fill:	call random
	mov [di], eax
	add di, 4
	loop fill
	; small numbers in some of the XMM registers and in memory, so that not all results are extreme
	mov cx, 4
	mov di, xmms
.sm:	call random
	and eax, 807FFFFFh
	or eax, 40000000h
	mov [di], eax
	mov [di+20], eax
	mov [buf+di-xmms+32], eax
	add di, 4
	loop .sm
	mov dword [mxcsr], 1F80h''')
if ARITH: P('''	mov bx, [runs]
	and bx, 7
	shl bx, 2
	mov eax, [modes+bx]
	mov [mxcsr], eax
	call numbers''')
P('''	ldmxcsr [mxcsr]
	fninit
	mov bx, [ptr_]
	mov ax, [bx]
	mov [code], ax''')
for i in range(8): P('\tmovups xmm%d, [xmms+%d]\n\tmovq mm%d, [mms+%d]' % (i, i*16, i, i*8))
P('''	mov eax, [regs]
	mov ebx, [regs+4]
	mov ecx, [regs+8]
	mov edx, [regs+12]
	mov esi, [regs+16]
	mov edi, [regs+20]
	mov ebp, [regs+24]
	cmp eax, ecx
	jmp [code]
back:	pushfd
	mov [regs], eax
	mov [regs+4], ebx
	mov [regs+8], ecx
	mov [regs+12], edx
	mov [regs+16], esi
	mov [regs+20], edi
	mov [regs+24], ebp
	stmxcsr [regs+28]''')
for i in range(8): P('\tmovups [xmms+%d], xmm%d\n\tmovq [mms+%d], mm%d' % (i*16, i, i*8, i))
P('''	emms
	pop eax
	and eax, 8C5h
	add eax, [hash]
	mov si, regs
	mov cx, 8+32+16+32
.h:	xor eax, [si]
	imul eax, eax, 16777619
	rol eax, 5
	add si, 4
	loop .h
	mov [hash], eax
	dec word [runs]
	jnz near run
	mov ax, [num]
	inc word [num]
	shl eax, 16
	mov cx, 4
	call hex
	mov dl, ' '
	mov ah, 2
	int 21h
	mov eax, [hash]
	mov cx, 8
	call hex
	mov dl, 13
	mov ah, 2
	int 21h
	mov dl, 10
	mov ah, 2
	int 21h
	add word [ptr_], 2
	cmp word [ptr_], table_end
	jb near next
	mov ax, 4C00h
	int 21h

hex:	rol eax, 4
	push eax
	and al, 15
	cmp al, 10
	sbb al, 69h
	das
	mov dl, al
	mov ah, 2
	int 21h
	pop eax
	loop hex
	ret

random:	mov eax, [seed]
	mov edx, eax
	shl edx, 13
	xor eax, edx
	mov edx, eax
	shr edx, 17
	xor eax, edx
	mov edx, eax
	shl edx, 5
	xor eax, edx
	mov [seed], eax
	ret
''')
if ARITH: P('''
	; floats to the first half of the XMM registers and of buf, doubles to the second: exponents near that of 1.0 and
	; random or short significands, one of 16 from the list
numbers:	mov di, xmms
	call .both
	mov di, buf
.both:	mov cx, 16
.f:	call random
	mov ebx, eax
	call random
	test bl, 15
	jz .fs
	and eax, 83FFFFFFh
	add eax, 3E000000h
	test bl, 16
	jz .fw
	and eax, 0FFF80000h
	jmp .fw
.fs:	shr ebx, 8
	and bx, 15
	shl bx, 2
	mov eax, [floats+bx]
.fw:	mov [di], eax
	add di, 4
	loop .f
	mov cx, 8
.d:	call random
	mov ebx, eax
	call random
	mov [di], eax
	call random
	test bl, 15
	jz .ds
	and eax, 807FFFFFh
	add eax, 3FC00000h
	test bl, 16
	jz .dw
	mov dword [di], 0
	jmp .dw
.ds:	shr ebx, 8
	and bx, 15
	shl bx, 3
	mov eax, [doubles+bx]
	mov [di], eax
	mov eax, [doubles+bx+4]
.dw:	mov [di+4], eax
	add di, 8
	loop .d
	ret
	align 16
fedges:	dd 4EFFFFFFh, 0CF000000h, 3F000000h, 0C0200000h, 4F000000h, 0CF000001h, 3FC00000h, 7FC00000h
dedges:	dq 41DFFFFFFFC00000h, 0C1E0000000000000h, 41DFFFFFFFE00000h, 3FE0000000000000h, 41DFFFFFFFDFFFFFh, 0C004000000000000h
	dq 0C1E0000000100000h, 3FF8000000000000h, 0C1E0000000200000h, 41E0000000000000h, 3810000000000000h, 380FFFFFF0000000h
	dq 47EFFFFFE0000000h, 380FFFFFEFFFFFFFh, 47EFFFFFF0000000h, 36A0000000000000h
''' + ('''fones:	dd 3F800000h, 3F800000h, 3F800000h, 3F800000h
fsums:	dd 7F7FFFFFh, 7F7FFFFFh, 0, 0, 7F7FFFFFh, 0, 7F7FFFFFh, 3F800000h, 0FF7FFFFFh, 0FF7FFFFFh, 7F7FFFFFh, 7F7FFFFFh
	dd 00800001h, 80800000h, 0, 0, 00800003h, 0, 80800001h, 0, 0, 0, 00800001h, 80800000h
dones:	dq 3FF0000000000000h, 3FF0000000000000h
dsums:	dq 7FEFFFFFFFFFFFFFh, 7FEFFFFFFFFFFFFFh, 0FFEFFFFFFFFFFFFFh, 0FFEFFFFFFFFFFFFFh
	dq 0010000000000001h, 8010000000000000h, 7FEFFFFFFFFFFFFFh, 0FFEFFFFFFFFFFFFFh
''' if SSE3 else '') + '''modes:	dd 1FA0h, 1F80h, 1FA0h, 3FA0h, 1FA0h, 9FA0h, 7FA0h, 5FA0h
floats:	dd 0, 80000000h, 1, 807FFFFFh, 00800000h, 80800001h, 00FFFFFFh, 3F7FFFFFh
	dd 3F800000h, 20000000h, 1F800001h, 7F7FFFFFh, 7F800000h, 0FF800000h, 7FC00001h, 7F800001h
doubles:	dq 0, 8000000000000000h, 1, 800FFFFFFFFFFFFFh, 0010000000000000h, 8010000000000001h, 001FFFFFFFFFFFFFh, 3FEFFFFFFFFFFFFFh
	dq 3FF0000000000000h, 2000000000000000h, 1FF0000000000001h, 7FEFFFFFFFFFFFFFh, 7FF0000000000000h, 0FFF0000000000000h, 7FF8000000000001h, 7FF0000000000001h
''')
for n in range(COUNT):
    code = []
    # some with MMX, some without, some with x87 in between
    kinds = rnd.choice([[integer, mmx], [integer, sse], [integer, mmx, sse], [mmx, sse], [integer, mmx, sse, x87], [integer, sse, sse, x87]])
    if MOVES: kinds = kinds + [media] * 4
    if ARITH: kinds = [arith] * 12 + [integer]
    for i in range(rnd.randrange(5, 14)):
        code += rnd.choice(kinds)('.l%d' % i)
    if x87 in kinds: code.append('emms')
    P('s%d:' % n)
    for line in code:
        P(line if line.endswith(':') else '\t' + line)
    P('\tjmp back')
P('table:')
for n in range(COUNT):
    P('\tdw s%d' % n)
P('''table_end:
hash:	dd 0
seed:	dd 0
mxcsr:	dd 0
ptr_:	dw 0
code:	dw 0
runs:	dw 0
num:	dw 0
	align 16
regs:	times 8 dd 0
xmms:	times 32 dd 0
mms:	times 16 dd 0
buf:	times 32 dd 0''')
