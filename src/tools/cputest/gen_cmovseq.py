#!/usr/bin/env python3
"""CMOVSEQ: random sequences of CMOVcc, BSWAP, CMPXCHG, XADD, SETcc and Jcc between instructions that set the flags, in
real mode with 8-bit, 16-bit and 32-bit operands. One line for each: its number and a checksum of 16 runs over the
registers, the defined flags and memory. For the dynamic cores, which translate CMOVcc with what they know of the last instruction with flags.
usage: gen_cmovseq.py OUTDIR [seed]"""
import random, sys
COUNT = 600
rnd = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
R32 = ['eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp']
R16 = [r[1:] for r in R32]
R8 = ['al', 'ah', 'bl', 'bh', 'cl', 'ch', 'dl', 'dh']
CC = ['o', 'no', 'b', 'ae', 'e', 'ne', 'be', 'a', 's', 'ns', 'p', 'np', 'l', 'ge', 'le', 'g']

def operand(size):
    """a register or memory operand"""
    if rnd.random() < .35:
        name = {8: 'byte', 16: 'word', 32: 'dword'}[size]
        return '%s [%s]' % (name, 'buf+%d' % rnd.randrange(60) if rnd.random() < .7 else 'fs:buf+%d' % rnd.randrange(60))
    return register(size)

def register(size):
    return rnd.choice({8: R8, 16: R16, 32: R32}[size])

def flags(label):
    size = rnd.choice([8, 16, 32, 32])
    kind = rnd.randrange(10)
    op = rnd.choice(['add', 'sub', 'cmp', 'and', 'or', 'xor', 'adc', 'sbb', 'test'])
    if kind < 4 or op == 'test' and kind < 7:
        return ['%s %s, %s' % (op, operand(size), register(size))]
    if kind < 7:
        imm = rnd.choice([0, 1, -1, 127, rnd.randrange(1 << size - 1)])
        return ['%s %s, %d' % (op, operand(size), imm)]
    if kind == 7:
        return ['%s %s' % (rnd.choice(['inc', 'dec', 'neg']), operand(size))]
    if kind == 8:
        return ['%s %s, 1' % (rnd.choice(['shl', 'shr', 'sar', 'rol', 'ror', 'rcl', 'rcr']), operand(size))]
    return [rnd.choice(['stc', 'clc', 'cmc'])]

def other(label):
    size = rnd.choice([16, 32, 32])
    kind = rnd.randrange(20)
    if kind >= 14:
        size = rnd.choice([8, 16, 32])
        dst = operand(size)
        if kind < 17:
            return ['xadd %s, %s' % (dst, register(size))]
        acc = {8: 'al', 16: 'ax', 32: 'eax'}[size]
        equal = ['mov %s, %s' % (acc, dst)] if rnd.random() < .5 else []
        return equal + ['cmpxchg %s, %s' % (dst, register(size))]
    if kind < 7:
        return ['cmov%s %s, %s' % (rnd.choice(CC), register(size), operand(size))]
    if kind < 10:
        reg = rnd.randrange(8)
        reg += reg == 4         # not ESP
        reg &= 7
        return ['db %s0fh, %d' % ('66h, ' if rnd.random() < .85 else '', 0xC8 + (reg if reg != 4 else 0))]
    if kind == 10:
        return ['set%s %s' % (rnd.choice(CC), operand(8))]
    if kind == 11:
        return ['mov %s, %s' % (register(size), operand(size))]
    if kind == 12:
        return ['lea %s, [%s+%s*4+%d]' % (register(32), register(32), register(32), rnd.randrange(1000))]
    return ['j%s %s' % (rnd.choice(CC), label), 'not %s' % register(32), label + ':']

out = open(sys.argv[1] + '/cmovseq.asm', 'w')
P = lambda s: out.write(s + '\n')
P('''; made by gen_cmovseq.py
	org 100h
	cpu 686
	bits 16
	push cs
	pop fs
	mov word [ptr_], table
next:
	mov dword [hash], 0
	mov dword [seed], 2463534242
	mov word [runs], 16
run:	mov di, regs
	mov cx, 7+17
fill:	call random
	mov [di], eax
	add di, 4
	loop fill
	; now and then values that give equal operands, zero and carries
	test byte [seed+1], 3
	jnz .keep
	mov eax, [regs]
	mov [regs+4], eax
	mov [buf+8], eax
	mov dword [regs+8], 0
	mov dword [regs+12], 80000000h
.keep:	mov bx, [ptr_]
	mov ax, [bx]
	mov [code], ax
	mov [stack_], sp
	mov eax, [regs]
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
	pop eax
	and eax, 8C5h
	add eax, [hash]
	mov si, regs
	mov cx, 7+17
.h:	xor eax, [si]
	imul eax, eax, 16777619
	rol eax, 5
	add si, 4
	loop .h
	mov [hash], eax
	dec word [runs]
	jnz run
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
	jb next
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
    for i in range(rnd.randrange(5, 13)):
        code += (flags if rnd.random() < .45 else other)('.l%d' % i)
    P('s%d:' % n)
    for line in code:
        P(line if line.endswith(':') else '\t' + line)
    P('\tjmp back')
P('\talign 4')
P('table:')
for n in range(COUNT):
    P('\tdw s%d' % n)
P('''table_end:
	align 4
regs:	times 7 dd 0
buf:	times 17 dd 0
hash:	dd 0
seed:	dd 0
ptr_:	dw 0
code:	dw 0
runs:	dw 0
num:	dw 0
stack_:	dw 0''')
