#!/usr/bin/env python3
# Edge values for the conditions after ADC/SBB (ADS8/16/32.COM), SHL/SHR/SAR by CL 1-31
# (SHS8/16/32.COM) and INC/DEC/NEG (IDN8/16/32.COM): all 16 SETcc right after the
# instruction, folded into one checksum per program.
# usage: gen_flagedge.py outdir
import os,random,sys
CC=["o","no","b","nb","z","nz","be","nbe","s","ns","p","np","l","nl","le","nle"]
TAIL='''	mov eax,ebp
	mov cx,8
.h:	rol eax,4
	push eax
	push cx
	and al,0fh
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop cx
	pop eax
	loop .h
	mov ax,4c00h
	int 21h
acc:	push si
	xor si,si
.a:	rol ebp,1
	movzx eax,byte [res+si]
	add ebp,eax
	inc si
	cmp si,16
	jb .a
	add ebp,edx
	pop si
	ret
res:	times 16 db 0
'''
def setcc(L):
    for i,c in enumerate(CC): L.append(f'\tset{c} [res+{i}]')
    L.append('\tcall acc')
def write(name,L):
    open(os.path.join(sys.argv[1],name),'w').write('\n'.join(L)+'\n'+TAIL)
for sz in (8,16,32):
    R,R2={8:('dl','bl'),16:('dx','bx'),32:('edx','ebx')}[sz]
    m=(1<<sz)-1; h=1<<(sz-1)
    # ADC/SBB
    random.seed(11)
    E=[0,1,m,m-1,h,h-1,h+1,2,0x55&m,0xaa&m]
    pairs=[(x,y) for x in E for y in E]+[(random.getrandbits(sz),random.getrandbits(sz)) for _ in range(20)]
    L=['\tcpu 386','\torg 100h','\txor ebp,ebp']
    for op in ('adc','sbb'):
        for (x,y) in pairs:
            for cf in ('clc','stc'):
                L+= [f'\tmov edx,{x:#x}',f'\tmov ebx,{y:#x}','\t'+cf,f'\t{op} {R},{R2}']; setcc(L)
    write(f'ads{sz}.asm',L)
    E=[0,1,2,3,m,m-1,h,h-1,h+1,0x55555555&m,0xaaaaaaaa&m,h|1]
    # SHL/SHR/SAR by CL
    L=['\tcpu 386','\torg 100h','\txor ebp,ebp']
    for op in ('shl','shr','sar'):
        for c in (1,2,7,8,9,15,16,17,24,31):
            for v in E:
                L+= [f'\tmov edx,{v:#x}','\tstc' if (v+c)&1 else '\tclc',f'\tmov cl,{c}',f'\t{op} {R},cl']; setcc(L)
    write(f'shs{sz}.asm',L)
    # INC/DEC/NEG
    L=['\tcpu 386','\torg 100h','\txor ebp,ebp']
    for op in ('inc','dec','neg'):
        for cf in ('clc','stc'):
            for v in E:
                L+= [f'\tmov edx,{v:#x}','\t'+cf,f'\t{op} {R}']; setcc(L)
    write(f'idn{sz}.asm',L)
