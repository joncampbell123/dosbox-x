#!/usr/bin/env python3
# Flags left architecturally undefined, raw (UDF1.COM .. UDF4.COM, real mode, 386+). Each case
# runs twice, from all six arithmetic flags clear and from all of them set (so "unchanged" and
# "cleared" can be told apart), and prints the flags after it masked to OF SF ZF AF PF CF (08D5h)
# as "cccc/ssss" (c: from clear, s: from set). One line per operation, size and value, with one
# pair per count or operand. Compare real CPUs with the DOSBox-X cputype settings line by line.
# UDF1: MUL/IMUL (1, 2 and 3 operand forms), BT/BTS/BTR/BTC, BSF/BSR
# UDF2: SHL/SHR/SAR by CL 0-33 (8, 16, 32 bits)
# UDF3: ROL/ROR/RCL/RCR by CL 0-33 (8, 16, 32 bits); SHLD/SHRD by CL
# UDF4: DAA/DAS/AAA/AAS (AL 00-FF in lines of 16), AAM/AAD
# usage: gen_undef.py outdir  (writes udf1.asm .. udf4.asm there; build.sh assembles them)
import os,sys

HEAD = r'''	cpu 586
	org 100h
	jmp start
; run the case at [cur] with EAX/EBX/ECX/EDX from [va]/[vb]/[vc]/[vd], from flags clear and set
; and print "cccc/ssss "
pair:	push word 0
	call one
	mov [fc],ax
	push word 08D5h
	call one
	mov [fs_],ax
	mov ax,[fc]
	call hex4
	mov dl,'/'
	mov ah,2
	int 21h
	mov ax,[fs_]
	call hex4
	mov dl,' '
	mov ah,2
	int 21h
	ret
one:	pop si			; return address
	pop ax			; initial flags
	push si
	or ax,0002h
	mov [fl0],ax
	mov eax,[va]
	mov ebx,[vb]
	mov ecx,[vc]
	mov edx,[vd]
	push word [fl0]
	popf
	call word [cur]
	pushf
	pop ax
	and ax,08D5h
	ret
newline:	push dx
	push ax
	mov dx,m_crlf
	mov ah,9
	int 21h
	pop ax
	pop dx
	ret
puts:	push ax
	mov ah,9
	int 21h
	pop ax
	ret
hex4:	push cx
	push dx
	push ax
	mov cx,4
.h:	rol ax,4
	push ax
	and al,15
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop ax
	loop .h
	pop ax
	pop dx
	pop cx
	ret
hex8:	push eax
	shr eax,16
	call hex4
	pop eax
	jmp hex4
fl0:	dw 0
fc:	dw 0
fs_:	dw 0
cur:	dw 0
va:	dd 0
vb:	dd 0
vc:	dd 0
vd:	dd 0
m_crlf:	db 13,10,"$"
start:
'''

VALS = [0x00000000,0x00000001,0x0000007F,0x00000080,0x000000FF,0x00007FFF,0x00008000,0x0000FFFF,
        0x7FFFFFFF,0x80000000,0xFFFFFFFF,0x12345678,0xEDCBA987,0x40000001,0x00000003,0x8000FFFF]

def prog(cases):
    # cases: list of (label text, stub lines, list of (va,vb,vc,vd) per column)
    L=[HEAD]
    body=[]; stubs=[]; msgs=[]
    for i,(name,stub,cols) in enumerate(cases):
        msgs.append(f'nm{i}:\tdb "{name}: $"')
        stubs.append(f'stub{i}:')
        stubs += ['\t'+x for x in stub]
        stubs.append('\tret')
        body.append(f'\tmov dx,nm{i}')
        body.append('\tcall puts')
        body.append(f'\tmov word [cur],stub{i}')
        body.append(f'\tmov si,tb{i}')
        body.append(f'\tmov cx,{len(cols)}')
        body.append(f'lp{i}:\tpush cx')
        body.append('\tpush si')
        body.append('\tmov eax,[si]')
        body.append('\tmov [va],eax')
        body.append('\tmov eax,[si+4]')
        body.append('\tmov [vb],eax')
        body.append('\tmov eax,[si+8]')
        body.append('\tmov [vc],eax')
        body.append('\tmov eax,[si+12]')
        body.append('\tmov [vd],eax')
        body.append('\tcall pair')
        body.append('\tpop si')
        body.append('\tadd si,16')
        body.append('\tpop cx')
        body.append(f'\tdec cx')
        body.append(f'\tjnz lp{i}')
        body.append('\tcall newline')
        msgs.append(f'tb{i}:')
        for c in cols: msgs.append('\tdd '+','.join('0x%08x' % (x & 0xffffffff) for x in c))
    L += body
    L += ['\tmov ax,4c00h','\tint 21h']
    L += stubs
    L += msgs
    return '\n'.join(L)+'\n'

def udf1():
    cases=[]
    pairs=[(a,b) for a in (0,1,0x7f,0x80,0xff,0x7fff,0x8000,0xffff,0x7fffffff,0x80000000,0xffffffff,0x12345678) for b in (0,1,0xff,0xffff,0xffffffff,0x80000000,0x1234)]
    # 1-operand MUL/IMUL: EAX=a, EBX=b
    for op in ('mul','imul'):
        for r in ('bl','bx','ebx'):
            cases.append((f'{op} {r}',[f'{op} {r}'],[(a,b,0,0) for a,b in pairs[:42]]))
            cases.append((f'{op} {r} b',[f'{op} {r}'],[(a,b,0,0) for a,b in pairs[42:]]))
    for r1,r2 in (('ax','bx'),('eax','ebx')):
        cases.append((f'imul {r1},{r2}',[f'imul {r1},{r2}'],[(a,b,0,0) for a,b in pairs[:42]]))
        cases.append((f'imul {r1},{r2},5',[f'imul {r1},{r2},5'],[(a,b,0,0) for a,b in pairs[:42]]))
    # BT family: EAX=value, ECX=bit number
    for op in ('bt','bts','btr','btc'):
        for r,a in (('ax','cx'),('eax','ecx')):
            cases.append((f'{op} {r},{a}',[f'{op} {r},{a}'],[(v,0,b,0) for v in (0,0xffffffff,0x12345678,0x80000001) for b in (0,1,7,15,16,31)]))
    for op in ('bsf','bsr'):
        for r1,r2 in (('dx','bx'),('edx','ebx')):
            cases.append((f'{op} {r1},{r2}',[f'{op} {r1},{r2}'],[(0,v,0,0x5555aaaa) for v in VALS]))
    return cases

COUNTS=[0,1,2,3,4,7,8,9,15,16,17,24,31,32,33]
def shiftcases(ops):
    cases=[]
    for op in ops:
        for r in ('dl','dx','edx'):
            for v in (0x00000000,0x00000001,0x00000081,0x0000C001,0x80000001,0xFFFFFFFF,0x12345678,0x7FFF7F7F):
                cases.append((f'{op} {r} {v:08X}',[f'{op} {r},cl'],[(0,0,c,v) for c in COUNTS]))
    return cases

def udf2(): return shiftcases(('shl','shr','sar'))
def udf3():
    c=shiftcases(('rol','ror','rcl','rcr'))
    for op in ('shld','shrd'):
        for r1,r2 in (('dx','bx'),('edx','ebx')):
            for v in (0x00000001,0x80000001,0xFFFFFFFF,0x12345678):
                c.append((f'{op} {r1},{r2} {v:08X}',[f'{op} {r1},{r2},cl'],[(0,0x9ABCDEF0,cc,v) for cc in COUNTS]))
    return c
def udf4():
    cases=[]
    for op in ('daa','das','aaa','aas'):
        for hi in range(16):
            cases.append((f'{op} {hi:X}x',[op],[((hi<<4)|lo,0,0,0) for lo in range(16)]))
    for op in ('aam','aad'):
        for hi in range(16):
            cases.append((f'{op} {hi:X}x',[op],[((hi<<4)|lo | 0x0300,0,0,0) for lo in range(16)]))
    return cases

out=sys.argv[1]
for n,f in ((1,udf1),(2,udf2),(3,udf3),(4,udf4)):
    open(os.path.join(out,f'udf{n}.asm'),'w').write(prog(f()))
