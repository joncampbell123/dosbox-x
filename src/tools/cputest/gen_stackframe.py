#!/usr/bin/env python3
# PUSHA/POPA/PUSHAD/POPAD, LEAVE and PUSHF/POPF, protected mode with paging (STF.COM)
# usage: gen_stackframe.py outdir  (writes the .asm there; build.sh assembles it with nasm)
#
# Test area T (64 KB, page aligned, above the program); page 2 of it can be not present or read-only. The
# #PF handler makes it writable and returns, the #SS handler goes on after the instruction. Both add
# the ESP of the fault to the checksum: the instructions must leave it unchanged. 16-bit and 32-bit
# stacks, a stack pointer that wraps around at 64 KB, expand-up and expand-down limits at 2FFFh, and
# PUSHA onto the code page, also onto the next instruction. Prints one checksum for each case: the
# registers, ESP, the arithmetic flags, the faults and the test area. The data for POPF
# has TF, IF and ID clear. The last part runs the pushes and pops in ring 3, where the fault frame goes
# to the ring 0 stack: pushes that stop at the limit or on a page that is not present or read-only.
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
for op in ('pushf','pushfd','popf','popfd'):
    up=op[1]=='u'
    for sel in (24,32):
        hi=0x5a0000 if sel==24 else 0
        for pte in ('',) if up else ('','1','2'):
            for d in range(-3,6):
                if pte and d>0: continue	# the fault frame must fit below page 2
                run(op,sel,hi|((0x3000 if up else 0x2000)+d),pte)
        run(op,sel,hi|0x2800); run(op,sel,hi|0x2801)
    for e in ((0,4,5,0xfffe,0xfffd,0xfffc,0xfffb) if op=='pushfd' else (0,2,3,4,5,0xfffe,0xfffd,0xfffc,0xfffb)) if up else (0xfffa,0xfffb,0xfffc,0xfffd,0xfffe,0xffff): run(op,24,0x1230000|e)
    if not up:
        for e in (0x2ffa,0x2ffb,0x2ffc,0x2ffd,0x2ffe,0x2fff,0x3000): run(op,40,e)
        for e in (0xfffa,0xfffb,0xfffc,0xfffd,0xfffe,0xffff,0x10000): run(op,48,e); run(op,56,0x770000|(e&0xffff) if e<0x10000 else 0x77fff0)
NT=N
# the stack on this code page: past a jump, and over the immediate of the next instruction
for op in ('pusha','pushad'):
    for k in range(4):
        n=sz(op); a('call setup'); a('mov eax,cr3'); a('mov cr3,eax'); regs()
        if k<2: a(f'mov esp,.h{N}+{40-k}'); a(op); a('mov [gs:save],eax'); a(f'jmp short .e{N}'); B.append(f'.h{N}:'); a('times 40 db 90h'); B.append(f'.e{N}:')
        else:
            a('mov ecx,0ba66ba66h\t; CX lands on the opcode bytes 66 BA'); a('nop\n'*20); a(f'mov esp,.h{N}+{6 if n==32 else 4}'); a(op); B.append(f'.h{N}:'); a('mov edx,12345678h'); a('mov [gs:save],eax')
        a('mov [gs:saveesp],esp'); a('mov esp,[gs:mainesp]'); a('call check'); N+=1
# PUSHF over the immediate of the next instruction
for op in ('pushf','pushfd'):
    n=sz(op); a('call setup'); a('mov eax,cr3'); a('mov cr3,eax'); regs(); a('add eax,ebx'); a(f'mov esp,.h{N}+{6 if n==32 else 4}'); a(op); B.append(f'.h{N}:'); a('mov edx,12345678h'); a('mov [gs:save],eax')
    a('mov [gs:saveesp],esp'); a('mov esp,[gs:mainesp]'); a('call check'); N+=1
# ring 3: 83: 64 KB, 91: limit 2FFFh, 99: 32-bit stack
T3=[]
for op in ALL+['pushf','pushfd','popf','popfd']:
    up=op[1]=='u'; n=sz(op)//8*(1 if op[-1]=='f' or op.endswith('fd') else 8)
    for sel in (83,99):
        for pte in ('','1','2'):
            for e in sorted({0x2000,0x2001,0x2002,0x3000,0x3001,0x3002,0x3003,0x3004,0x3000+n-1,0x3000+n,0x3000+n+1} if up else {0x2000,0x1fff,0x1ffe,0x1ffd,0x1ffc,0x2000-n-1,0x2000-n,0x2000-n+1,0x2ffc}):
                T3.append((op,sel,e,pte))
    for e in (0,1,2,3,4,5,n-1,n,n+1) if up else (0xffff,0xfffe,0xfffd,0xfffc,0x10000-n-1,0x10000-n,0x10001-n): T3.append((op,83,e,''))
    for e in (0x2fff,0x3000,0x3001,0x3002,0x3003,0x3004,0x3000+n-1,0x3000+n,0x3000+n+1,0) if up else (0x3000,0x2fff,0x2ffe,0x2ffd,0x2ffc,0x3000-n-1,0x3000-n,0x3001-n): T3.append((op,91,e,''))
N3=N; N+=len(T3)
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
	mov ecx,eax
	mov eax,edx
	call setbase		; 64
	add eax,tss
	call setbase		; 72
	mov eax,ecx
	call setbase
	call setbase
	call setbase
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
.f:	mov edx,eax
	and edx,[gs:fmask]
	mov [fs:di],edx
	add eax,9e3779b1h
	add di,4
	dec bp
	jnz .f
	mov di,0
	mov bp,40h
	call .g
	mov di,0ff00h
	mov bp,40h
.g:	mov edx,eax
	and edx,[gs:fmask]
	mov [fs:di],edx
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
	cmp word [gs:si],op_popf	; the last two
	jb .nm
	mov dword [gs:fmask],0dcdcdcdch
.nm:	call setup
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
	add ebx,ecx		; defined flags
	jmp word [gs:target]
'''+''.join(f'op_{o}:\t{o.replace("_"," ")}\n\tjmp near after\n' for o in ALL+['leave','o32_leave','pushf','pushfd','popf','popfd'])+r'''
after:	mov [gs:save],eax
	mov [gs:saveesp],esp
	mov ax,16
	mov ss,ax
	mov esp,[gs:mainesp]
	pushfd
	pop ebp
	and ebp,8d5h
	rol ebp,9
	xor [gs:faults],ebp
	cld
	call check
	mov si,[gs:tptr]
	add si,16
	mov cx,[gs:left]
	dec cx
	jnz near .m
	jmp near pages
.m:	jmp near main.n
pages:	mov dword [gs:fmask],-1
'''+'\n'.join(B)+r'''
; ring 3
	mov word [gs:idt+12*8],ss3
	mov word [gs:idt+13*8],gp3
	mov word [gs:idt+14*8],pf3
	mov dword [gs:fmask],0dcdcdcdch
	mov eax,[gs:mainesp]
	mov [gs:tss+4],eax
	mov word [gs:tss+8],16
	mov ax,72
	ltr ax
	mov si,table3
	mov cx,'''+str(len(T3))+r'''
r3n:	mov [gs:tptr],si
	mov [gs:left],cx
	call setup
	mov eax,[gs:si+4]
	and [fs:bx],eax
	mov eax,cr3
	mov cr3,eax
	movzx eax,word [gs:si+2]
	push eax
	push dword [gs:si+8]
	push dword 8d7h		; the arithmetic flags
	push dword 67
	movzx eax,word [gs:si]
	push eax
	mov eax,[gs:seed]
	imul ebx,eax,10003h
	imul ecx,eax,20007h
	imul edx,eax,3000bh
	imul esi,eax,4000dh
	imul edi,eax,50011h
	imul ebp,eax,60017h
	iretd
; the frame after PUSHAD: 32 error code, 34 IP, 36 CS, 38 flags, 40 SP, 42 SS
rec3:	mov ax,16
	mov gs,ax
	mov ax,24
	mov fs,ax
	mov eax,[gs:faults]
	add ax,[bp+32]
	rol eax,5
	add ax,[bp+34]
	rol eax,5
	add ax,[bp+38]
	rol eax,5
	add ax,[bp+40]
	mov [gs:faults],eax
	ret
pf3:	pushad
	mov bp,sp
	call rec3
	mov eax,cr2
	and eax,0fffh
	xor [gs:faults],eax
	mov bx,[gs:pteofs]
	or dword [fs:bx],3
	mov eax,cr3
	mov cr3,eax
	popad
	add sp,2
	iret
ss3:	pushad			; the registers of a stopped POPA are not compared
	mov bp,sp
	call rec3
	xor dword [gs:faults],5a5a5a5ah
	xor eax,eax
	xor ebx,ebx
	xor ecx,ecx
	xor edx,edx
	xor esi,esi
	xor edi,edi
	xor ebp,ebp
	jmp short r3d
gp3:	pushad			; the HLT after the instruction
	mov bp,sp
	call rec3
	popad
r3d:	mov [gs:save],eax
	mov dword [gs:saveesp],0
	mov esp,[gs:mainesp]
	call check
	mov si,[gs:tptr]
	add si,12
	mov cx,[gs:left]
	dec cx
	jnz near r3n
	mov ax,16		; IRETD to ring 3 cleared them, real mode needs the 64 KB limits
	mov ds,ax
	mov es,ax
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
	cmp eax,eax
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
	dw 0ffffh,0
	db 0,0fah,0,0		; 64
	dw 67h,0
	db 0,89h,0,0		; 72
	dw 0ffffh,0
	db 0,0f2h,0,0		; 80
	dw 2fffh,0
	db 0,0f2h,0,0		; 88
	dw 0ffffh,0
	db 0,0f2h,40h,0		; 96
gdtr:	dw 103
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
fmask:	dd -1
pteofs:	dw 0
resume:	dw 0
resptr:	dw results
tptr:	dw 0
left:	dw 0
target:	dw 0
'''+''.join(f'op3_{o}:\t{o}\n\thlt\n' for o in ALL+['pushf','pushfd','popf','popfd'])+r'''
table3:
'''+'\n'.join(f'\tdw op3_{o},{s}\n\tdd ~{p or 0},{e:#x}' for o,s,e,p in T3)+r'''
table:
'''+'\n'.join(T)+r'''
	align 8
tss:	times 68h db 0
	align 8
idt:	times 32*8 db 0
results: times '''+str(N*4)+r''' db 0
'''
open(os.path.join(sys.argv[1],'stf.asm'),'w').write(src)
print(N)
