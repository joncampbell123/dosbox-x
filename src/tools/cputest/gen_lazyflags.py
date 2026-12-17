#!/usr/bin/env python3
# all 16 conditions read right after an instruction vs. after PUSHFD/POPFD (LZG.COM)
# usage: gen_lazyflags.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
import random
random.seed(7)
CC=["o","no","b","nb","z","nz","be","nbe","s","ns","p","np","l","nl","le","nle"]
ops=[]
for sz,R,S2 in ((8,'dl','bl'),(16,'dx','bx'),(32,'edx','ebx')):
    for o in ['shl','shr','sar','rol','ror','rcl','rcr']:
        for c in [1,2,7,8,9,16,17,31]:
            ops.append((f'{o} {R},{c}',f'{o}{sz} {c}'))
        ops.append((f'{o} {R},cl',f'{o}{sz} cl'))
    for o in ['add','sub','adc','sbb','and','or','xor','cmp','test']:
        ops.append((f'{o} {R},{S2}',f'{o}{sz}'))
    for o in ['inc','dec','neg']:
        ops.append((f'{o} {R}',f'{o}{sz}'))
    if sz>8:
        ops.append((f'imul {R},{S2}',f'imul{sz}'))
        ops.append((f'shld {R},{S2},cl',f'shld{sz} cl'))
        ops.append((f'shrd {R},{S2},cl',f'shrd{sz} cl'))
    ops.append((f'mul {S2}',f'mul{sz}'))
    ops.append((f'imul {S2}',f'imul1op{sz}'))
L=['\tcpu 586','\torg 100h']
L.append('''	mov si,optab
.op:	mov ax,[si]
	or ax,ax
	jz .end
	mov [cur],ax
	mov word [vp],vals
	mov word [repc],16
.v:	mov di,[vp]
	mov edx,[di]
	mov ebx,[di+4]
	mov ecx,[di+8]
	mov eax,[di+12]
	push si
	mov bx,ebx  ; keep ebx high bits: reload below
	mov ebx,[di+4]
	bt eax,0	; CF from the table
	push word res
	jmp [cur]
.back:	pop si
	call cmpb
	add word [vp],16
	dec word [repc]
	jnz .v
	add si,2
	jmp .op
.end:	mov ax,4c00h
	int 21h''')
names=[]
for idx,(ins,name) in enumerate(ops):
    names.append(name)
    L.append(f'op{idx}:\t{ins}')
    L.append('\tpop di')
    for i,c in enumerate(CC): L.append(f'\tset{c} [di+{i}]')
    L.append('\tpushfd'); L.append('\tpopfd')
    for i,c in enumerate(CC): L.append(f'\tset{c} [di+{16+i}]')
    L.append(f'\tmov word [curi],{idx}')
    L.append('\tjmp main.back' if False else '\tjmp back_')
L.append('back_:\tjmp ..@back')
src='\n'.join(L)
# label fix: use a global label for .back
src=src.replace('.back:\tpop si','back_main:\tpop si').replace('jmp ..@back','jmp back_main').replace('\tjmp [cur]','\tjmp word [cur]').replace('jz .end','jz the_end').replace('.end:\tmov ax','the_end:\tmov ax')
src=src.replace('\tmov si,optab\n.op:','\tmov si,optab\nop_loop:').replace('\tjmp .op','\tjmp op_loop').replace('.v:\tmov di','v_loop:\tmov di').replace('\tjnz .v','\tjnz v_loop')
src=src.replace('\tmov bx,ebx  ; keep ebx high bits: reload below\n','')
src+='''
cmpb:	pushad
	xor bx,bx
.c:	mov al,[res+bx]
	cmp al,[res+16+bx]
	je .n
	mov ax,[curi]
	call hex4
	mov dl,':'
	mov ah,2
	int 21h
	mov ax,bx
	call hex4
	mov dl,13
	mov ah,2
	int 21h
	mov dl,10
	int 21h
.n:	inc bx
	cmp bx,16
	jb .c
	popad
	ret
hex4:	mov cx,4
.h:	rol ax,4
	push ax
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
	pop ax
	loop .h
	ret
	align 4
cur:	dw 0
curi:	dw 0
vp:	dw 0
repc:	dw 0
res:	times 32 db 0
optab:	dw '''+','.join(f'op{i}' for i in range(len(ops)))+''',0
vals:
'''
for r in range(16):
    src+='\tdd %#x,%#x,%#x,%#x\n'%(random.getrandbits(32),random.getrandbits(32),random.choice([0,1,2,7,8,9,15,16,17,31,32,33,random.randrange(256)]),random.getrandbits(32))
open(os.path.join(sys.argv[1],'lzg.asm'),'w').write(src+'\n')
open(os.path.join(sys.argv[1],'lzg-names.txt'),'w').write('\n'.join(names)+'\n')
print(len(ops))
