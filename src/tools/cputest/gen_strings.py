#!/usr/bin/env python3
# REP MOVS/STOS: sizes, a16/a32, DF, overlaps, page crossings, 16-bit wrap, code page, small counts (STR.COM)
# usage: gen_strings.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
import random
random.seed(21)
L=['\tcpu 586','\torg 100h','\tjmp start',
r'''hex:	push eax
	push cx
	push dx
	mov cx,8
.h:	rol eax,4
	push eax
	and al,0fh
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop eax
	loop .h
	pop dx
	pop cx
	pop eax
	ret
; checksum of the 64 KB buffer at segment [bufseg] + regs, print
report:	pushad
	push ds
	mov ebx,esi
	xor ebx,edi
	rol ebx,7
	xor ebx,ecx
	mov ds,[cs:bufseg]
	xor si,si
	xor eax,eax
	mov cx,8000h
.c:	rol eax,3
	add ax,[si]
	add si,2
	loop .c
	pop ds
	xor si,si
.k:	rol eax,5
	add ax,[cs:codebuf+si]
	add si,2
	cmp si,64
	jb .k
	xor eax,ebx
	call hex
	mov ah,2
	mov dl,13
	int 21h
	mov dl,10
	int 21h
	popad
	ret
; fill the buffer with a pattern
fill:	pushad
	push es
	mov es,[cs:bufseg]
	xor di,di
	mov cx,8000h
	mov ax,1357h
.f:	stosw
	add ax,0b3c5h
	rol ax,1
	loop .f
	pop es
	popad
	ret
bufseg:	dw 0
codebuf: times 64 db 0
start:	mov ax,cs
	add ax,1000h
	mov [bufseg],ax''']
n=0
SZ=[('b',1),('w',2),('d',4)]
def case(op,sz,a32,df,si,di,cnt,dst='buf'):
    global n
    L.append('\tcall fill')
    L.append('\tpush ds\n\tpush es')
    L.append('\tmov ax,[bufseg]\n\tmov ds,ax')
    if dst=='buf': L.append('\tmov es,ax')
    else: L.append('\tmov ax,cs\n\tmov es,ax')
    L.append(f'\tmov esi,{si:#x}\n\tmov edi,{di if isinstance(di,str) else hex(di)}\n\tmov ecx,{cnt:#x}\n\tmov eax,0a5c3e1f7h')
    L.append('\tstd' if df else '\tcld')
    L.append(f'\t{"a32 " if a32 else ""}rep {op}{sz}')
    L.append('\tcld\n\tpop es\n\tpop ds')
    L.append('\tcall report'); n+=1
for op in ('movs','stos'):
    for sz,b in SZ:
        for a32 in (0,1):
            for df in (0,1):
                for _ in range(5):
                    cnt=random.choice([0,1,2,3,7,100,1000,4096//b,5000,20000//b])
                    span=cnt*b
                    if df: si=random.randrange(span,0x10000-b) if span<0x10000-b else 0xfffc; di=random.randrange(span,0x10000-b) if span<0x10000-b else 0xfffc
                    else: si=random.randrange(0,max(1,0x10000-span-b)); di=random.randrange(0,max(1,0x10000-span-b))
                    case(op,sz,a32,df,si&~0 ,di,cnt)
                # overlaps: dst = src +/- small
                for d in (1,2,3,4,b*3+1):
                    s0=0x4000
                    case(op,sz,a32,df,s0,s0+d if not df else s0-d,300)
                    case(op,sz,a32,df,s0+d,s0,300)
                # page crossings / odd alignment
                for s0 in (0xffd,0xffe,0xfff,0x1ffe,0x7ff9):
                    o=0x6000 if df else 0
                    case(op,sz,a32,df,s0+o,s0+0x2001+o,700)
            # 16-bit index wrap (only without a32)
            for st in (0xfff0,0x8):
                case(op,sz,0,0,st,st^0x8000,40)
                case(op,sz,0,1,st,st^0x8000,40)
                case(op,sz,0,0,st^0x8000,st,40)
                case(op,sz,0,1,st^0x8000,st,40)
    # destination: our own code page (codebuf), small stos/movs
    for sz,b in SZ:
        for df in (0,1):
            L.append('\tmov di,codebuf\n\tmov cx,32\n\txor ax,ax\n\trep stosw')
            case(op,sz,0,df,0x123,'codebuf' if not df else 'codebuf+64-%d'%b,64//b,dst='code')
# counts around the one where dynamic_x86 changes from its loop to a call, and a16 with the upper half of ECX in use
for op in ('movs','stos'):
    for sz,b in SZ:
        for df in (0,1):
            for a32 in (0,1):
                for cnt in (4,6,7,8,9,14,15,16,17): case(op,sz,a32,df,0x2ffd,0x5003,cnt)
            for cnt in (0x50000,0x50003,0x7000a,0x70020): case(op,sz,0,df,0x2ffd,0x5003,cnt)
L.append('\tmov ax,4c00h\n\tint 21h')
src='\n'.join(L)+'\n'
open(os.path.join(sys.argv[1],'str.asm'),'w').write(src); print(n)
