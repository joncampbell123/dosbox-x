#!/usr/bin/env python3
# ADC/SBB/RCL/RCR to memory on a read-only page, protected mode with paging and CR0.WP (PFW.COM)
# usage: gen_rmwpage.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
import random
random.seed(5)
SZ={8:'byte',16:'word',32:'dword'}; REG={8:'cl',16:'cx',32:'ecx'}
cases=[]
for i in range(72):
    sz=[8,16,32][i%3]
    op=['adc','sbb','rcl','rcr','adcimm','sbbimm','rclcl','rcrcl'][(i//3)%8]
    cases.append((sz,op,random.getrandbits(sz),random.getrandbits(32),random.choice(['stc','clc']),random.randrange(1,34),(i*4)%0xff0))
B=[]
def a(s): B.append('\t'+s)
n=0
for ro in (1,0):
  for (sz,op,v,w,cf,cnt,off) in cases:
    a('or dword [bx],2'); a('mov eax,cr3'); a('mov cr3,eax')
    a(f'mov {SZ[sz]} [si+{off:#x}],{v:#x}')
    if ro:
        a('and dword [bx],~2'); a('mov eax,cr3'); a('mov cr3,eax'); a(f'mov eax,[si+{off:#x}]')
    a(f'mov ecx,{w:#x}'); a(cf)
    if op in ('adc','sbb'): a(f'{op} {SZ[sz]} [si+{off:#x}],{REG[sz]}')
    elif op in ('adcimm','sbbimm'): a(f'{op[:3]} {SZ[sz]} [si+{off:#x}],{w&0x7f}')
    elif op in ('rclcl','rcrcl'): a(f'mov cl,{cnt}'); a(f'{op[:3]} {SZ[sz]} [si+{off:#x}],cl')
    else: a(f'{op} {SZ[sz]} [si+{off:#x}],{1 if cnt%3==0 else cnt}')
    a('pushfd'); a('pop eax'); a('and eax,08d5h'); a('rol ebp,5'); a('add ebp,eax')
    a(f'mov{"zx" if sz<32 else ""} eax,{SZ[sz]} [si+{off:#x}]'); a('add ebp,eax')
    a('movzx eax,word [pfcnt]'); a('add ebp,eax'); a('mov word [pfcnt],0')
    a(f'mov [results+{n*4}],ebp'); n+=1
# BTS/BTR/BTC, the bit number in CL/ECX (also past the operand) or an immediate
for i in range(48):
    sz=[16,32][i%2]; op=['bts','btr','btc'][(i//2)%3]; ro=(i//6)%2; imm=(i//12)%2; off=0x800+i*8
    v=random.getrandbits(sz); bit=random.randrange(sz) if imm else random.randrange(-64,64)
    a('or dword [bx],2'); a('mov eax,cr3'); a('mov cr3,eax')
    a(f'mov {SZ[sz]} [si+{off:#x}],{v:#x}')
    if ro:
        a('and dword [bx],~2'); a('mov eax,cr3'); a('mov cr3,eax'); a(f'mov eax,[si+{off:#x}]')
    a(f'mov ecx,{bit&0xffffffff:#x}'); a(random.choice(['stc','clc']))
    if imm: a(f'{op} {SZ[sz]} [si+{off:#x}],{bit}')
    else: a(f'{op} [si+{off-(bit//sz)*(sz//8):#x}],{REG[sz]}')
    a('pushfd'); a('pop eax'); a('and eax,08d5h'); a('rol ebp,5'); a('add ebp,eax')
    a(f'mov{"zx" if sz<32 else ""} eax,{SZ[sz]} [si+{off:#x}]'); a('add ebp,eax')
    a('movzx eax,word [pfcnt]'); a('add ebp,eax'); a('mov word [pfcnt],0')
    a(f'mov [results+{n*4}],ebp'); n+=1
body='\n'.join(B)
src=r'''	cpu 586
	org 100h
	bits 16
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov [base],eax
	; page directory at the first page boundary at or past offset 3000h
	mov edx,eax
	add edx,progend+0fffh
	and edx,0fffff000h
	mov [pdlin],edx
	sub edx,eax
	mov [pdoff],dx
	; page table: identity map 4 MB, user, RW
	mov di,dx
	add di,1000h
	mov eax,[pdlin]
	add eax,1007h
	mov [di-1000h],eax
	xor eax,eax
	mov ecx,1024
	push di
.pt:	mov edx,eax
	or edx,7
	mov [di],edx
	add di,4
	add eax,1000h
	loop .pt
	pop di
	; target page: the page after the page table
	mov ax,[pdoff]
	add ax,2000h
	mov si,ax
	movzx eax,ax
	add eax,[base]
	shr eax,12
	shl eax,2
	add ax,di
	mov bx,ax		; bx = offset of the target page's PTE
	; GDT / IDT bases
	mov eax,[base]
	add eax,gdt
	mov [gdtr+2],eax
	mov eax,[base]
	add eax,idt
	mov [idtr+2],eax
	mov eax,[base]
	mov [gdt+8+2],ax
	mov [gdt+16+2],ax
	shr eax,16
	mov [gdt+8+4],al
	mov [gdt+16+4],al
	mov [gdt+8+7],ah
	mov [gdt+16+7],ah
	; IDT: all 32 to bad, 14 to pfh
	mov di,idt
	mov cx,32
.id:	mov word [di],bad
	mov word [di+2],8
	mov word [di+4],8600h
	mov word [di+6],0
	add di,8
	loop .id
	mov word [idt+14*8],pfh
	mov [rmcs],cs
	xor ebp,ebp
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
''' + body + r'''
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
	mov bp,''' + str(n) + r'''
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
pfh:	push eax
	inc word [pfcnt]
	or dword [bx],2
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
gdtr:	dw 23
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
base:	dd 0
pdlin:	dd 0
pdoff:	dw 0
pfcnt:	dw 0
	align 8
idt:	times 32*8 db 0
results: times ''' + str(n*4) + r''' db 0
progend:
'''
open(os.path.join(sys.argv[1],'pfw.asm'),'w').write(src)
print(n)
