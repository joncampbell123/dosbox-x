#!/usr/bin/env python3
# PUSHA/POPA/PUSHAD/POPAD and LEAVE, protected mode with paging (STF.COM)
# usage: gen_stackframe.py outdir  (writes the .asm there; build.sh assembles it with nasm)
#
# Test area T (64 KB, page aligned, above the program); page 2 of it can be not present or read-only. The
# #PF handler makes it writable and returns, the #SS handler goes on after the instruction. Both add
# the ESP of the fault to the checksum: the instructions must leave it unchanged. 16-bit and 32-bit
# stacks, a stack pointer that wraps around at 64 KB, expand-up and expand-down limits at 2FFFh, and
# PUSHA onto the code page, also onto the next instruction. Prints one checksum for each case: the
# registers, ESP, the faults and the test area.
import os,sys
import random
random.seed(17)
R=['eax','ebx','ecx','edx','esi','edi','ebp']
B=[]
def a(s): B.append('\t'+s)
N=0
def regs(skip=()):
    for r in R:
        if r not in skip: a(f'mov {r},{random.getrandbits(32):#x}')
T=[]
def run(op,sel,esp,pte='',ebp=None):
    global N
    T.append(f'\tdw op_{op.replace(" ","_")},{sel}\n\tdd ~{pte or 0},{esp:#x},{random.getrandbits(32) if ebp is None else ebp:#x}'); N+=1
ALL=['pusha','pushad','popa','popad']
def sz(op): return 32 if op.endswith('d') else 16
# 24: 16-bit stack, 32: 32-bit stack, 40: 16-bit, limit 2FFFh, 48/56: expand-down, 32-bit/16-bit
for op in ALL:
    for sel in (24,32):
        hi=0x5a0000 if sel==24 else 0
        for pte in ('','1','2'):
            for d in random.sample(range(10,33),5):		# the fault frame (8 bytes) and a call must fit
                e=0x2000+0x1000*(op[1]=='u')+(d if op[1]=='u' else -d)
                run(op,sel,hi|e,pte)
        run(op,sel,hi|0x2800); run(op,sel,hi|0x2801)
    # wraparound at 64 KB
    for d in (2,4,6,8,10,14,15,17,18,20,24,28,32,34): run(op,24,0x1230000|((d if op[1]=='u' else 0x10000-d)&0xffff))
    # limits
    for d in (10,12,14,16,20,24,28,31,32,33):
        if op[1]=='u':
            run(op,48,0x3000+d); run(op,56,0x770000|(0x3000+d)); run(op,40,d)
        else:
            run(op,40,0x3000-d); run(op,48,0x10000-d); run(op,56,0x10000-d)
for op in ('leave','o32_leave'):
    for sel,esp in ((24,0x991800),(32,0x1800),(40,0x1800),(48,0x5000),(56,0x885000)):
        for pte in ('','1','2'):
            for e in (0x2000,0x1ffe,0x1fff,0x1ffd,0x2ffe,0x2ffc,0x2ffd,0x3000,0xfffc,0xfffe,0xffff,0x10000,0x3001):
                if sel==32 and e>0x3001: continue
                run(op,sel,esp,pte,e|(0 if sel in(32,48) else 0x330000))
NT=N
# the stack on this code page: past a jump, and over the immediate of the next instruction
for op in ('pusha','pushad'):
    for k in range(4):
        n=sz(op); a('call setup'); a('mov eax,cr3'); a('mov cr3,eax'); regs()
        if k<2: a(f'mov esp,.h{N}+{40-k}'); a(op); a('mov [gs:save],eax'); a(f'jmp short .e{N}'); B.append(f'.h{N}:'); a('times 40 db 90h'); B.append(f'.e{N}:')
        else:
            a('mov ecx,0ba66ba66h\t; CX lands on the opcode bytes 66 BA'); a('nop\n'*20); a(f'mov esp,.h{N}+{6 if n==32 else 4}'); a(op); B.append(f'.h{N}:'); a('mov edx,12345678h'); a('mov [gs:save],eax')
        a('mov [gs:saveesp],esp'); a('mov esp,[gs:mainesp]'); a('call check'); N+=1
src=r'''	cpu 586
	org 100h
	bits 16
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov edx,eax
	mov di,gdt+8
	call setbase
	call setbase
	lea eax,[edx+gdt]
	mov [gdtr+2],eax
	lea eax,[edx+idt]
	mov [idtr+2],eax
	lea eax,[edx+10fffh]	; T
	and eax,0fffff000h
	mov ebp,eax
	mov cx,5
.sb:	call setbase
	loop .sb
	shr eax,4
	mov fs,ax
	lea eax,[ebp+0c007h]	; page directory at T+B000h, page table at T+C000h
	mov [fs:0b000h],eax
	lea eax,[ebp+0b000h]
	mov [pdlin],eax
	mov di,0c000h
	mov eax,7
	mov cx,1024
.pt:	mov [fs:di],eax
	add di,4
	add eax,1000h
	loop .pt
	mov eax,ebp
	shr eax,10
	lea eax,[eax+0c008h]
	mov [pteofs],ax
	mov di,idt
	mov cx,32
.id:	mov word [di],bad
	mov word [di+2],8
	mov word [di+4],8600h
	mov word [di+6],0
	add di,8
	loop .id
	mov word [idt+12*8],ssh
	mov word [idt+14*8],pfh
	mov [rmcs],cs
	mov [mainesp],esp
	and dword [mainesp],0ffffh
	cli
	lgdt [gdtr]
	lidt [idtr]
	mov eax,[pdlin]
	mov cr3,eax
	mov eax,cr0
	or eax,80010001h
	mov cr0,eax
	jmp 8:pm1
setbase:
	mov [di+2],ax
	ror eax,16
	mov [di+4],al
	ror eax,16
	add di,8
	ret
pm1:	mov ax,16
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov gs,ax
	mov ax,24
	mov fs,ax
	jmp near main
; fill the test area, page 2 present and writable; BX = its page table entry in the program's data
setup:	mov ax,[gs:pteofs]
	mov bx,ax
	or dword [fs:bx],3
	mov eax,cr3
	mov cr3,eax
	mov eax,[gs:seed]
	add eax,1234567h
	mov [gs:seed],eax
	mov di,1000h
	mov bp,0a00h
.f:	mov [fs:di],eax
	add eax,9e3779b1h
	add di,4
	dec bp
	jnz .f
	mov di,0
	mov bp,40h
	call .g
	mov di,0ff00h
	mov bp,40h
.g:	mov [fs:di],eax
	add eax,9e3779b1h
	add di,4
	dec bp
	jnz .g
	ret
check:	mov eax,[gs:save]
	xchg ebp,eax
	rol eax,3
	add eax,ebp
	mov ebp,ebx
	call mix
	mov ebp,ecx
	call mix
	mov ebp,edx
	call mix
	mov ebp,esi
	call mix
	mov ebp,edi
	call mix
	mov ebp,[gs:saveesp]
	call mix
	mov ebp,[gs:faults]
	call mix
	mov dword [gs:faults],0
	mov di,1000h
	mov cx,0a00h
	call sum
	xor di,di
	mov cx,40h
	call sum
	mov di,0ff00h
	mov cx,40h
	call sum
	mov di,[gs:resptr]
	mov [gs:di],eax
	add word [gs:resptr],4
	ret
sum:	mov ebp,[fs:di]
	add di,4
	call mix
	loop sum
	ret
mix:	rol eax,5
	add eax,ebp
	ret
main:	mov si,table
	mov cx,'''+str(NT)+r'''
.n:	mov [gs:tptr],si
	mov [gs:left],cx
	call setup
	mov eax,[gs:si+4]
	and [fs:bx],eax
	mov eax,cr3
	mov cr3,eax
	mov word [gs:resume],after
	mov ax,[gs:si+2]
	mov ss,ax
	mov esp,[gs:si+8]
	mov ebp,[gs:si+12]
	mov di,[gs:si]
	mov [gs:target],di
	mov eax,[gs:seed]
	imul ebx,eax,10003h
	imul ecx,eax,20007h
	imul edx,eax,3000bh
	imul esi,eax,4000dh
	imul edi,eax,50011h
	jmp word [gs:target]
'''+''.join(f'op_{o}:\t{o.replace("_"," ")}\n\tjmp near after\n' for o in ALL+['leave','o32_leave'])+r'''
after:	mov [gs:save],eax
	mov [gs:saveesp],esp
	mov ax,16
	mov ss,ax
	mov esp,[gs:mainesp]
	call check
	mov si,[gs:tptr]
	add si,16
	mov cx,[gs:left]
	dec cx
	jnz near .m
	jmp near pages
.m:	jmp near main.n
pages:
'''+'\n'.join(B)+r'''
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
	mov bp,'''+str(N)+r'''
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
; the faults: on the stack of the test, 8 bytes with the error code
fesp:	rol dword [gs:faults],7
	add [gs:faults],esp	; ESP at the fault less 10 (this return address too)
	ret
pfh:	mov [gs:pfeax],eax
	call fesp
	push bx
	mov bx,[gs:pteofs]
	or dword [fs:bx],3
	pop bx
	mov eax,cr3
	mov cr3,eax
	mov eax,[gs:pfeax]
	add sp,2
	iret
ssh:	call fesp
	mov ax,16		; the registers of a stopped POPA are not compared
	mov ss,ax
	mov esp,[gs:mainesp]
	xor eax,eax
	xor ebx,ebx
	xor ecx,ecx
	xor edx,edx
	xor esi,esi
	xor edi,edi
	xor ebp,ebp
	jmp word [gs:resume]
bad:	hlt
	jmp bad
	align 8
gdt:	dq 0
	dw 0ffffh,0
	db 0,9ah,0,0
	dw 0ffffh,0
	db 0,92h,0,0
	dw 0ffffh,0
	db 0,92h,0,0		; 24
	dw 0ffffh,0
	db 0,92h,40h,0		; 32
	dw 2fffh,0
	db 0,92h,0,0		; 40
	dw 2fffh,0
	db 0,96h,40h,0		; 48
	dw 2fffh,0
	db 0,96h,0,0		; 56
gdtr:	dw 63
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
pdlin:	dd 0
mainesp: dd 0
save:	dd 0
saveesp: dd 0
faults:	dd 0
pfeax:	dd 0
seed:	dd 0
pteofs:	dw 0
resume:	dw 0
resptr:	dw results
tptr:	dw 0
left:	dw 0
target:	dw 0
table:
'''+'\n'.join(T)+r'''
	align 8
idt:	times 32*8 db 0
results: times '''+str(N*4)+r''' db 0
'''
open(os.path.join(sys.argv[1],'stf.asm'),'w').write(src)
print(N)
