#!/usr/bin/env python3
# INS/OUTS with and without REP, protected mode with paging, on the VGA palette ports (IOS.COM)
# usage: gen_iostring.py outdir  (writes the .asm there; build.sh assembles it with nasm)
#
# Test area T (64 KB, page aligned, above the program): 0-4FFFh data, 8000h page directory, 9000h page
# table. Page 2 of it can be not present or read-only; its #PF handler makes it writable and returns,
# so a byte read from the port and lost shows in the checksum. Two segments end at (or start after)
# 2FFFh; the #GP handler changes to one that does not and returns. Each case prints one checksum of
# ESI, EDI, ECX (also at the #GP), the fault counts, the test area and the palette.
import os,sys
import random
random.seed(11)
SZ={1:'b',2:'w',4:'d'}
PORT={1:0x3c9,2:0x3c8,4:0x3c6}
B=[]
def a(s): B.append('\t'+s)
N=240
for i in range(N):
    ins=i&1; size=[1,2,4][(i>>1)%3]; rep=random.random()<0.8; a32=random.random()<0.5; df=random.random()<0.3
    kind=['plain','np','up','ro','down','np'][(i//6)%6]
    if not ins and kind=='ro': kind='plain'
    count=random.choice([0,1,2,3,5,9,40,100]) if rep else 1
    sel={'up':32,'down':40}.get(kind,24)
    edge=0x3000 if kind in('up','down') else 0x2000
    off=edge+random.randrange(-count*size-4,5) if not df else edge+random.randrange(-4,count*size+4)
    other=0x1234 if ins else 0x4321
    seg='es' if ins else random.choice(['ds','fs'])
    a(f'mov cl,{random.getrandbits(8)}'); a('call setup')
    if kind=='np': a('and dword [gs:bx],~1')
    if kind=='ro': a('and dword [gs:bx],~2')
    a('mov eax,cr3'); a('mov cr3,eax')
    a(f'mov ax,{sel}'); a(f'mov {seg},ax')
    a(f'mov {"edi" if ins else "esi"},{(off|(0 if a32 else 0x5a0000)):#x}'); a(f'mov {"esi" if ins else "edi"},{other:#x}')
    a(f'mov ecx,{(count|(0 if a32 else 0x70000)):#x}'); a(f'mov dx,{PORT[size]:#x}'); a('std' if df else 'cld')
    p=('a32 ' if a32 else '')+('fs ' if seg=='fs' else '')+('rep ' if rep else '')
    a(p+('ins' if ins else 'outs')+SZ[size])
    a('call check')
# INS into this block: the immediate of the next instruction
for i in range(12):
    size=[1,2,4][i%3]; rep=(i//3)%2; a32=i//6
    n=4//size if rep else 1
    a('mov cl,%d'%random.getrandbits(8)); a('call setup'); a('mov ax,16'); a('mov es,ax'); a('cld')
    a('xor esi,esi'); a(f'mov edi,.t{i}+2'); a(f'mov ecx,{n}'); a(f'mov dx,{PORT[size]:#x}')
    a(('a32 ' if a32 else '')+('rep ' if rep else '')+'ins'+SZ[size])
    B.append(f'.t{i}:'); a('mov esi,12345678h'); a('call check')
N+=12
body='\n'.join(B)
src=r'''	cpu 586
	org 100h
	bits 16
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov edx,eax
	mov [gdt+8+2],ax
	mov [gdt+16+2],ax
	shr eax,16
	mov [gdt+8+4],al
	mov [gdt+16+4],al
	lea eax,[edx+gdt]
	mov [gdtr+2],eax
	lea eax,[edx+idt]
	mov [idtr+2],eax
	lea eax,[edx+10fffh]	; T
	and eax,0fffff000h
	mov ebp,eax
	mov [gdt+24+2],ax
	mov [gdt+32+2],ax
	mov [gdt+40+2],ax
	shr eax,16
	mov [gdt+24+4],al
	mov [gdt+32+4],al
	mov [gdt+40+4],al
	mov eax,ebp		; T as a real mode segment
	shr eax,4
	mov gs,ax
	mov eax,ebp
	add eax,9007h
	mov [gs:8000h],eax
	lea eax,[ebp+8000h]
	mov [pdlin],eax
	mov di,9000h
	mov eax,7
	mov cx,1024
.pt:	mov [gs:di],eax
	add di,4
	add eax,1000h
	loop .pt
	mov eax,ebp
	shr eax,10
	lea bx,[eax+9008h]	; gs:bx = page table entry of T+2000h
	mov di,idt
	mov cx,32
.id:	mov word [di],bad
	mov word [di+2],8
	mov word [di+4],8600h
	mov word [di+6],0
	add di,8
	loop .id
	mov word [idt+13*8],gph
	mov word [idt+14*8],pfh
	mov [rmcs],cs
	cli
	lgdt [gdtr]
	lidt [idtr]
	mov eax,[pdlin]
	mov cr3,eax
	mov eax,cr0
	or eax,80010001h
	mov cr0,eax
	jmp 8:pm1
pm1:	mov ax,16
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov ax,24
	mov gs,ax
	jmp near main
; CL = first palette entry: fill the test area and the palette, all entries present and writable
setup:	or dword [gs:bx],3
	mov eax,cr3
	mov cr3,eax
	mov ax,24
	mov es,ax
	mov fs,ax
	movzx eax,cl
	imul eax,eax,01030507h
	xor di,di
	mov bp,1400h
.f:	mov [gs:di],eax
	add eax,9e3779b1h
	add di,4
	dec bp
	jnz .f
	push cx
	mov dx,3c8h
	xor al,al
	out dx,al
	inc dx
	mov bp,768
.d:	mov al,cl
	out dx,al
	add cl,7
	dec bp
	jnz .d
	pop cx
	mov dx,3c7h
	mov al,cl
	out dx,al
	test cl,1
	jnz .r
	inc dx
	out dx,al		; write index; the test writes the palette from here
.r:	ret
check:	cld
	mov ax,16
	mov ds,ax
	mov es,ax
	mov eax,esi
	rol eax,5
	add eax,edi
	rol eax,5
	add eax,ecx
	rol eax,5
	add eax,[gpsum]
	rol eax,5
	add eax,[faults]
	mov dword [gpsum],0
	mov dword [faults],0
	xor di,di
	mov bp,1400h
.f:	rol eax,3
	add eax,[gs:di]
	add di,4
	dec bp
	jnz .f
	mov ecx,eax
	mov dx,3c7h
	xor al,al
	out dx,al
	mov dx,3c9h
	mov bp,768
	xor eax,eax
.d:	in al,dx
	rol ecx,3
	add ecx,eax
	dec bp
	jnz .d
	mov di,[resptr]
	mov [di],ecx
	add word [resptr],4
	ret
main:
''' + body + r'''
	mov dx,3c6h
	mov al,0ffh
	out dx,al
	mov eax,cr0
	and eax,7ffefffeh
	mov cr0,eax
	db 0eah
	dw rm1
rmcs:	dw 0
rm1:	mov ax,cs
	mov ds,ax
	mov es,ax
	mov ss,ax
	lidt [ridtr]
	sti
	mov si,results
	mov bp,''' + str(N) + r'''
.p:	mov eax,[si]
	add si,4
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
	dec bp
	jnz .p
	mov ax,4c00h
	int 21h
gph:	push eax
	mov ax,16
	mov ds,ax
	inc word [faults]
	lea eax,[esi+edi*4]
	xor eax,ecx
	add [gpsum],eax
	mov ax,24
	mov ds,ax
	mov es,ax
	mov fs,ax
	pop eax
	add sp,2
	iret
pfh:	push eax
	inc word [ss:faults+2]
	or dword [gs:bx],3
	mov eax,cr3
	mov cr3,eax
	pop eax
	add sp,2
	iret
bad:	hlt
	jmp bad
	align 8
gdt:	dq 0
	dw 0ffffh,0
	db 0,9ah,0,0
	dw 0ffffh,0
	db 0,92h,0,0
	dw 0ffffh,0
	db 0,92h,0,0
	dw 2fffh,0
	db 0,92h,0,0
	dw 2fffh,0
	db 0,96h,0,0
gdtr:	dw 47
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
pdlin:	dd 0
gpsum:	dd 0
faults:	dd 0
resptr:	dw results
	align 8
idt:	times 32*8 db 0
results: times ''' + str(N*4) + r''' db 0
'''
open(os.path.join(sys.argv[1],'ios.asm'),'w').write(src)
print(N)
