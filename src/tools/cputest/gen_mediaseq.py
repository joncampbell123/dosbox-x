#!/usr/bin/env python3
"""MEDIASEQ: random sequences of MMX, SSE, SSE2, x87 and integer instructions with SETcc, CMOVcc and Jcc, in real mode.
One line for each: its number and a checksum of 16 runs over the general, MMX and XMM registers, MXCSR, the defined flags
and memory. For the dynamic cores, which keep registers and flags in the host CPU between the calls of the C++ code.
Needs a CPU with SSE2.
MEDIAMOV (third argument "moves"): the same with mostly moves, shuffles, logic and shifts of MMX and XMM registers, which
the ARMv8 back end of dynamic_rec translates (core_dynrec/dyn_media_neon.h).
usage: gen_mediaseq.py OUTDIR [seed [moves]]"""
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

def x87(label):
    # the MMX registers are x87 registers: empty before and after
    return ['emms', 'fild dword %s' % mem(4), 'fiadd dword %s' % mem(4), 'fistp %s' % rnd.choice(['dword ' + mem(4), 'qword ' + mem(8)])]

MOVES = sys.argv[3:4] == ['moves']
out = open(sys.argv[1] + ('/mediamov.asm' if MOVES else '/mediaseq.asm'), 'w')
P = lambda s: out.write(s + '\n')
P('''; made by gen_mediaseq.py
	org 100h
	cpu p4
	bits 16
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
	mov dword [mxcsr], 1F80h
	ldmxcsr [mxcsr]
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
for n in range(COUNT):
    code = []
    # some with MMX, some without, some with x87 in between
    kinds = rnd.choice([[integer, mmx], [integer, sse], [integer, mmx, sse], [mmx, sse], [integer, mmx, sse, x87], [integer, sse, sse, x87]])
    if MOVES: kinds = kinds + [media] * 4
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
