#!/usr/bin/env python3
# ADC/SBB/RCL/RCR to memory: data page, across 4 KB, code page (RMW.COM)
# usage: gen_rmw.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
import random
random.seed(99)
L=['\tcpu 586','\torg 100h','\tjmp start',
'acc:\tpushfd\n\tpop eax\n\tand eax,08d5h\n\trol ebp,5\n\tadd ebp,eax\n\tret',
'''prn:	pushad
	mov eax,ebp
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
	mov ah,2
	mov dl,13
	int 21h
	mov dl,10
	int 21h
	popad
	ret''',
'start:\txor ebp,ebp',
'\tmov ax,cs\n\tmovzx eax,ax\n\tshl eax,4\n\tmov edx,eax\n\tadd edx,9000h\n\tand edx,0fffff000h\n\tsub edx,eax\n\tsub edx,2\n\tmov [xoff],dx']
SZ={8:'byte',16:'word',32:'dword'}
REG={8:'cl',16:'cx',32:'ecx'}
n=0
for loc in ('data','cross','code'):
    for i in range(140):
        sz=random.choice([8,16,32])
        op=random.choice(['adc','sbb','rcl','rcr','adcimm','sbbimm','rclcl'])
        v=random.getrandbits(sz); w=random.getrandbits(sz)
        if loc=='data': L.append('\tmov bx,8000h')
        elif loc=='cross': L.append('\tmov bx,[xoff]')
        else: L.append('\tmov bx,codebuf')
        L.append(f'\tmov {SZ[sz]} [bx],{v:#x}')
        L.append(f'\tmov ecx,{w:#x}')
        L.append('\t'+random.choice(['stc','clc']))
        if op in('adc','sbb'): L.append(f'\t{op} {SZ[sz]} [bx],{REG[sz]}')
        elif op in('adcimm','sbbimm'): L.append(f'\t{op[:3]} {SZ[sz]} [bx],{random.getrandbits(8 if sz==8 else 7)}')
        elif op=='rclcl':
            L.append(f'\tmov cl,{random.randrange(0,40)}'); L.append(f'\t{random.choice(["rcl","rcr"])} {SZ[sz]} [bx],cl')
        else:
            c=random.choice([1,1,2,5,9,17]); L.append(f'\t{op} {SZ[sz]} [bx],{c}' if c>1 else f'\t{op} {SZ[sz]} [bx],1')
        L.append('\tcall acc')
        L.append(f'\tmov{"zx" if sz<32 else ""} eax,{SZ[sz]} [bx]' if sz<32 else f'\tmov eax,[bx]')
        L.append('\tadd ebp,eax')
        L.append('\tcall prn'); n+=1
L.append('\tmov ax,4c00h\n\tint 21h\nxoff:\tdw 0\ncodebuf:\tdd 0,0')
open(os.path.join(sys.argv[1],'rmw.asm'),'w').write('\n'.join(L)+'\n'); print(n)
