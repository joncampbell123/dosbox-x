#!/usr/bin/env python3
"""MMX, SSE and SSE2: every opcode of src/cpu/core_normal/prefix_0f_mmx.h without a prefix and with
66h, F2h and F3h, with a register and with a memory operand (three addressing modes), on edge values
and random values. One line per opcode with a checksum for each of the 8 forms, made from the
registers (MMX, XMM, EAX, EDX), the memory operand, the flags and the FPU tag word, or from the
exception number if the instruction faults. SSE4.COM has the same for SSE3, SSSE3, SSE4.1, SSE4.2, CRC32, POPCNT and FISTTP
(cputype=core_i7). Everything runs normally, with CR0.TS
and with CR0.EM set, and with SSE for some more MXCSR values (rounding, FTZ, unmasked exceptions)."""
import os, random, sys
random.seed(1542)

OPS = ([0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f] +
       list(range(0x50,0x80)) + [0xc2,0xc3,0xc4,0xc5,0xc6] + list(range(0xd0,0x100)))
OPS = [o for o in OPS if o not in (0x71,0x72,0x73,0x77,0x78,0x79,0x7a,0x7b,0x7c,0x7d)]
IMM8 = (0x70,0xc2,0xc4,0xc5,0xc6)
PFX = ([],[0x66],[0xf2],[0xf3])

out = []
def db(b): return "\tdb " + ",".join("0%02xh" % x for x in b)

def mem(mode, reg):
    """address size prefix, ModR/M bytes for the operand at buf (None: disp16 of buf)"""
    if mode == 0: return [], [0x06|(reg<<3)], True
    if mode == 1: return [], [0x40|(reg<<3),8], False          # [bx+si+8]
    return [0x67], [0x44|(reg<<3),0x33,8], False               # [ebx+esi+8]

tests = []      # (label, name, [routines])
n = 0
def routine(lines):
    global n
    out.append("t%d:" % n); out.extend(lines); out.append("\tret"); n += 1
    return "t%d" % (n-1)

def forms(name, op, reg, rmreg, imm, k):
    r = []
    for p in PFX:
        im = [imm] if imm is not None else []
        r.append(routine([db(p+[0x0f,op,0xc0|(reg<<3)|rmreg]+im)]))
        a, m, d = mem(k % 3, reg); k += 1
        l = [db(a+p+[0x0f,op]+m)]
        if d: l.append("\tdw buf")
        if im: l.append(db(im))
        r.append(routine(l))
    tests.append((name, r))

for i, op in enumerate(OPS):
    forms("%02X" % op, op, 0, 1, 0x1b if op != 0xc2 else 1, i) if op in IMM8 else forms("%02X" % op, op, 0, 1, None, i)
for op in (0x71,0x72,0x73):
    for reg in range(8):
        for c in (3,33):
            forms("%02X /%d,%d" % (op,reg,c), op, reg, 0, c, reg)
for c in (0,2,4,6,7,12):
    forms("C2 ,%d" % c, 0xc2, 0, 1, c, c)
# registers other than 0 and 1
for op in (0x6e,0x7e,0x6f,0x7f,0xfc,0xd6,0xd7):
    forms("%02X r" % op, op, 5, 2, None, 0)
def one(name, lines): tests.append((name, [routine(l) for l in lines]))
one("EMMS", [[db(p+[0x0f,0x77])] for p in PFX])
one("AE", [["\tfxsave [buf]"],["\tfxrstor [buf]"],["\tstmxcsr [buf]"],["\tldmxcsr [mxcsr]"],["\tldmxcsr [buf]"],
           [db([0x0f,0xae,0xf8])],["\tfxsave [buf+8]"]])
one("prefix", [[db(p+[0x0f,0x6f,0x06]),"\tdw buf"] for p in ([0x26],[0x66,0xf3],[0xf3,0x66],[0xf2,0xf3],[0x26,0x66],[0xf0],[0x66,0x3e])
    ]+[[db(p+[0x0f,0x6f,0x44,0x33,8])] for p in ([0x66,0x67],[0xf3,0x67],[0x67,0x66])]+[[db([0x66,0x0f,0xae,m]),"\tdw buf"] for m in (0x06,0x0e,0x16,0x1e)])
one("limit", [[db(p+[0x0f,o,0x06]),"\tdw 0%04xh" % a] for p,o,a in (([],0x6f,0xfffc),([],0x7f,0xfffc),([],0x6e,0xfffc),
    ([],0x6e,0xfffd),([],0xfc,0xfff9),([0xf3],0x6f,0xfff4),([],0x10,0xfff8),([],0x60,0xfffa),([],0x60,0xfffc),([],0x61,0xfffc),([],0x62,0xfffc),([],0x62,0xfffd))
    ]+[[db(p+[0x0f,0xc4,0x06]),"\tdw 0%04xh" % a,"\tdb 1"] for p in ([],[0x66]) for a in (0xfffe,0xffff)])
one("align", [[db(p+[0x0f,o,0x06]),"\tdw buf+4"] for p,o in (([],0x6f),([],0x28),([],0x10),([0x66],0x6f),([0xf3],0x6f),([],0x58),([0xf3],0x58),([0x66],0xfc))
    ]+[[db([0x66,0x0f,o,0x06]),"\tdw buf+4"] for o in range(0xd1,0xff) if o not in (0xd6,0xd7,0xe7,0xf0,0xf7)])

edge = [0,0x7fffffffffffffff,0x8000000000000000,0xffffffffffffffff,0x8000800080008000,0x7fff7fff7fff7fff,
        0x0001000100010001,0x80808080807f7f7f,0x3f8000003f800000,0xbf800000c0000000,0x7f8000007fc00001,0x0000000000000005,
        0x3ff0000000000000,0x4008000000000000]
def q(): return random.choice(edge) if random.random() < .5 else random.getrandbits(64)
pats = [[q() for _ in range(4)] for _ in range(20)]
# doubles: around the limits of double, float and int32, denormals, SNaN, and values with few and many bits
dbl = [0x7fefffffffffffff,0x0010000000000000,0x000fffffffffffff,1,0x7ff0000000000001,0x7ff8000012345678,0x7ff0000000000000,
       0x47efffffefffffff,0x47effffff0000000,0x380fffffffffffff,0x36a0000000000000,0x3690000000000001,0x41dfffffffc00000,
       0x41e0000000000000,0x41dfffffffe00000,0x3fe0000000000000,0x4004000000000000,0x3ff0000000000000,0x3ca0000000000000,0,
       0x2000000000000001,0x5fefffffffffffff,0x3ff5555555555555]
def dq(): return random.choice(dbl) ^ (random.getrandbits(1) << 63)
pats += [[dq() for _ in range(4)] for _ in range(40)]

mmx = (tests, out, pats)

# SSE4.COM
tests = []; out = []
def forms4(name, code, reg, rmreg, imm, k, pfx=PFX, before=(), after=()):
    """code: the bytes after 0F"""
    r = []
    im = [imm] if imm is not None else []
    for p in pfx:
        r.append(routine(list(before) + [db(p+[0x0f]+code+[0xc0|(reg<<3)|rmreg]+im)] + list(after)))
        a, m, d = mem(k % 3, reg); k += 1
        r.append(routine(list(before) + [db(a+p+[0x0f]+code+m)] + (["\tdw buf"] if d else []) + ([db(im)] if im else []) + list(after)))
    tests.append((name, r))
for i, op in enumerate((0x12,0x16,0x7c,0x7d,0xb8,0xd0,0xf0)): forms4("%02X" % op, [op], 0, 1, None, i)
for op in list(range(0x00,0x43)) + [0x90,0xff]: forms4("38 %02X" % op, [0x38,op], 2, 1, None, op)
for op in (0xf0,0xf1): forms4("38 %02X" % op, [0x38,op], 2, 1, None, op, ([0xf2],[0xf3])) # the others are MOVBE
for op in list(range(0x08,0x18)) + [0x20,0x21,0x22,0x40,0x41,0x42]:
    for im in ((0,1,2,3,4,8,12) if 8 <= op < 12 else (0,3,5,9,14,16,31,40) if op == 0x0f else (0xff,0x31,0xc5,0x7e,0x9a) if op in (0x21,0x40,0x41) else (0,1,2,7,0x5a,0xff)):
        forms4("3A %02X,%02X" % (op,im), [0x3a,op], 2, 1, im, op + im, ([],[0x66]) if op == 0x0f else ([0x66],))
for op in (0x00,0x07,0x18,0x23,0x43,0x5f,0x64): forms4("3A %02X" % op, [0x3a,op], 2, 1, 0, op)
# the lengths in EAX and EDX, the index into EDX
ends = (0,1,3,7,8,9,15,16,17,-4,-16,-100,0x7fffffff,-0x80000000)
for op in (0x60,0x61,0x62,0x63):
    for im in range(op & 3,128,4) if "--all" not in sys.argv else range(128):
        forms4("3A %02X,%02X" % (op,im), [0x3a,op], 1, 2, im, im, ([0x66],),
            ["\tmov eax,%d" % random.choice(ends),"\tmov edx,%d" % random.choice(ends)] if op < 0x62 else [], ["\tmov edx,ecx"])
    forms4("3A %02X p" % op, [0x3a,op], 1, 2, 0, op)
# prefixes in any order, one operand size more for CRC32 and POPCNT
one("prefix", [[db(p+[0x0f]+c+[0xc1])] for p in ([0x66,0xf2],[0xf2,0x66],[0x66,0xf3],[0xf3,0x66],[0xf2,0xf3],[0xf3,0xf2]) for c in ([0x38,0xf1],[0x38,0xf0],[0xb8],[0x7c],[0x12],[0x38,0x00])])
one("limit", [[db(p+[0x0f]+c+[0x06]),"\tdw 0%04xh" % a] for p,c,a in (([0x66],[0x38,0x20],0xfff8),([0x66],[0x38,0x20],0xfff9),([0x66],[0x38,0x21],0xfffc),([0x66],[0x38,0x21],0xfffd),([0x66],[0x38,0x22],0xfffe),
    ([0x66],[0x38,0x22],0xffff),([],[0x38,0x00],0xfff8),([],[0x38,0x00],0xfff9),([0xf2],[0xf0],0xfff0),([0xf2],[0xf0],0xfff1),([0xf2],[0x12],0xfff8),([0xf2],[0x12],0xfff9))])
one("align", [[db(p+[0x0f]+c+[0x06]),"\tdw buf+4"] for p,c in [([0x66],[0x38,o]) for o in range(0x42)] + [([0xf2],[0xf0]),([0xf2],[0x12]),([0xf3],[0x12]),([0xf3],[0x16]),([0xf2],[0x7c]),([0x66],[0xd0]),([],[0x38,0x01])]])
def fisttp(esc, m): return ["\temms",db([0xd9,0x06]),"\tdw buf","\tdb 0d9h,0c0h",db([esc,0x0e]),"\tdw buf+%d" % m,"\tfnstsw ax","\tand ax,3f7fh"]
one("FISTTP", [fisttp(0xdb,8),fisttp(0xdd,16),fisttp(0xdf,9),["\temms","\tdb 0d9h,0ebh,0d9h,0e0h",db([0xdf,0x0e]),"\tdw buf+2","\tfnstsw ax","\tand ax,3f7fh"],["\temms",db([0xdd,0x06]),"\tdw buf",db([0xdd,0x0e]),"\tdw buf+8","\tfnstsw ax","\tand ax,3f7fh"],
    [db([0xdb,0x0e]),"\tdw 0fffdh"],[db([0xdd,0x0e]),"\tdw 0fff9h"],[db([0xdf,0x0e]),"\tdw 0ffffh"]])
# short strings with few different characters
def text():
    n = random.choice((3,7,8,12,15,16)); w = random.randrange(2); t = [random.choice((0x61,0x62,0x63,0x7a,0xe1)) for _ in range(n)]
    v = b"".join(bytes((c,0)) if w else bytes((c,)) for c in t)[:16].ljust(16,b"\0")
    return [int.from_bytes(v[k:k+8],"little") for k in (0,8)]
sse4 = (tests, out, mmx[2][::3] + [text()+text() for _ in range(40)])

def emit(s): out_asm.append(s)
def write(name, tests, out, pats):
    global out_asm
    out_asm = []
    emit(MAIN)
    emit("\n".join(out))
    emit("pats:")
    for p in pats: emit("\tdq " + ",".join("0%016xh" % x for x in p))
    emit("patend:")
    for i, (label, r) in enumerate(tests): emit('n%d:\tdb "%s: $"' % (i, label))
    emit("tests:")
    for i, (label, r) in enumerate(tests): emit("\tdw n%d,%d,%s" % (i, len(r), ",".join(r)))
    emit("\tdw 0")
    emit("\talign 16\nbuf\tequ $")
    open(os.path.join(sys.argv[1],name),'w').write("\n".join(out_asm)+"\n")
MAIN = """; generated by gen_mmx.py
	org 100h
	cpu p4
	cli
	mov	ax,cs
	mov	ss,ax
	mov	sp,0fff0h
	sti
	xor	ax,ax
	mov	es,ax
	mov	word [es:6*4],e6
	mov	[es:6*4+2],cs
	mov	word [es:7*4],e7
	mov	[es:7*4+2],cs
	mov	word [es:13*4],e13
	mov	[es:13*4+2],cs
	push	cs
	pop	es
	mov	eax,cr0
	mov	[oldcr0],eax
	pushfd				; CPUID and CR4 need a CPUID instruction with SSE
	mov	eax,1
	cpuid
	test	edx,2000000h
	jz	nosse
	mov	byte [sse],1
	mov	eax,cr4
	or	eax,200h
	mov	cr4,eax
nosse:	popfd
	test	edx,800000h
	jnz	havemmx
	mov	dx,nommx
	mov	ah,9
	int	21h
	jmp	done
havemmx:
	mov	eax,[oldcr0]		; all three times: CR0 as it is, with TS, with EM
	mov	[newcr0],eax
	call	all
	or	byte [newcr0],8
	mov	dx,tsname
	call	all0
	xor	byte [newcr0],0ch
	mov	dx,emname
	call	all0
	mov	eax,[oldcr0]
	mov	[newcr0],eax
	cmp	byte [sse],0
	je	done
	xor	ax,ax			; #XM is INT 19 (13h is the BIOS disk interrupt, put back at the end)
	mov	es,ax
	mov	eax,[es:19*4]
	mov	[old13],eax
	mov	word [es:19*4],e19
	mov	[es:19*4+2],cs
	push	cs
	pop	es
	mov	eax,cr4
	or	eax,400h
	mov	cr4,eax
	mov	si,modes		; other MXCSR values
.m:	lodsd
	or	eax,eax
	jz	.x
	mov	[mxcsr],eax
	push	si
	call	hexout
	call	all
	pop	si
	jmp	.m
.x:	xor	ax,ax
	mov	es,ax
	mov	eax,[old13]
	mov	[es:19*4],eax
	jmp	done
hexout:	push	eax
	mov	dx,mxname
	mov	ah,9
	int	21h
	pop	eax
	call	hex
	mov	dx,crlf
	mov	ah,9
	int	21h
	ret
all0:	mov	ah,9
	int	21h
all:	mov	bp,tests
nextt:	mov	dx,[bp]			; name
	or	dx,dx
	jz	allret
	mov	ah,9
	int	21h
	mov	cx,[bp+2]
	add	bp,4
nextr:	push	cx
	mov	dword [sum],0
	mov	word [pat],pats
nextp:	call	run
	add	word [pat],32
	cmp	word [pat],patend
	jb	nextp
	mov	eax,[sum]
	call	hex
	add	bp,2
	pop	cx
	loop	nextr
	mov	dx,crlf
	mov	ah,9
	int	21h
	jmp	nextt
allret:	ret
done:	mov	ax,4c00h
	int	21h

; one routine [bp] on one pattern [pat]
run:	mov	di,buf			; memory operand: second value, then a fixed fill
	mov	si,[pat]
	add	si,16
	mov	cx,8
	rep	movsw
	mov	cx,136
	mov	eax,01020304h
	rep	stosd
	mov	dword [buf+18h],1f80h	; MXCSR for FXRSTOR
	mov	dword [buf],037fh
	mov	di,[pat]
	mov	ax,[di+16]
	mov	[buf+4],ax
	mov	[savesp],sp
	mov	[savebp],bp
	emms
	cmp	byte [sse],0
	je	.n
	ldmxcsr	[mxcsr]
	movups	xmm0,[di]
	movups	xmm1,[di+16]
	movups	xmm2,[di+8]
	movaps	xmm5,xmm0
.n:	fninit
	movq	mm0,[di]
	movq	mm1,[di+16]
	movq	mm2,[di+8]
	movq	mm5,mm0
	mov	eax,[di+4]
	mov	ecx,[di+20]
	mov	edx,[di+12]
	movzx	ebp,bp
	xor	ebx,ebx
	mov	bx,buf-24
	mov	esi,16
	mov	edi,buf
	push	word 0202h
	popf
	push	eax
	mov	eax,[newcr0]
	mov	cr0,eax
	pop	eax
	call	[bp]
	pushf
	pop	word [flg]
	mov	[r],eax
	mov	[r+4],edx
	mov	[r+8],ebp		; destination of PMOVMSKB with register 5
	mov	bp,[savebp]
	mov	eax,[oldcr0]
	mov	cr0,eax
	fnstenv	[env]
	fldenv	[env]
	and	word [flg],0cd5h
	mov	ax,[env+4]		; tag word
	mov	[flg+2],ax
	movq	[r+16],mm0
	movq	[r+24],mm1
	movq	[r+32],mm2
	movq	[r+40],mm5
	cmp	byte [sse],0
	je	.f
	movups	[r+48],xmm0
	movups	[r+64],xmm1
	movups	[r+80],xmm2
	movups	[r+96],xmm5
	stmxcsr	[r+12]
.f:	mov	si,flg
	mov	cx,30
	call	fold
	mov	si,buf
	mov	cx,72
	call	fold
	ret
e6:	mov	eax,6
	jmp	fault
e7:	mov	eax,7
	jmp	fault
e13:	mov	eax,13
	jmp	fault
e19:	mov	eax,19
fault:	mov	sp,[cs:savesp]
	mov	bp,[cs:savebp]
	push	word 0202h
	popf
	mov	[flt],eax
	mov	eax,[oldcr0]
	mov	cr0,eax
	mov	si,flt
	mov	cx,1
fold:	mov	edx,[sum]
	cld
.l:	lodsd
	rol	edx,5
	add	edx,eax
	xor	edx,9e3779b9h
	loop	.l
	mov	[sum],edx
	ret
hex:	mov	cx,8
	mov	di,num
.l:	rol	eax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	[di],al
	inc	di
	pop	ax
	loop	.l
	mov	dx,num
	mov	ah,9
	int	21h
	ret
num:	db "00000000 $"
crlf:	db 13,10,"$"
tsname:	db "CR0.TS",13,10,"$"
emname:	db "CR0.EM",13,10,"$"
mxname:	db "MXCSR ",36
nommx:	db "no MMX",13,10,"$"
sse:	db 0
	align 4
mxcsr:	dd 1f80h
oldcr0:	dd 0
newcr0:	dd 0
old13:	dd 0
modes:	dd 3f80h,5f80h,0ff80h,9f80h	; round down, up, to zero with FTZ, nearest with FTZ
	dd 0f80h,1700h,1b80h,1d80h,1e80h,1e00h,8700h,0	; PE, UE, OE, ZE, IE DE unmasked in turn, some with others
savesp:	dw 0
savebp:	dw 0
pat:	dw 0
sum:	dd 0
flt:	dd 0
flg:	dd 0
r:	times 112 db 0
	times 16 db 0
env:	times 28 db 0"""
write('mmx.asm', *mmx)
write('sse4.asm', *sse4)
