#!/usr/bin/env python3
# Rotates and shifts to memory whose count changes nothing, on a read-only page (ROTNOP.COM).
# Question for real CPUs: does the instruction still do its write cycle (and take #PF on a
# read-only page) when the masked count is 0 (CL=32) or the rotate comes back to the start
# (RCL/RCR byte by 9/18/27, word by 17; ROL/ROR byte by 8/16/24, word by 16)? Count 1 is the
# control that must fault.
#
# Each case runs with the page read-only (CR0.WP=1, a #PF handler counts the fault, makes the
# page writable and restarts the instruction) and with it writable. One line per case:
#   op size count page: pf=<faults> val=<result> fl=<flags before>-><flags after>
# The flags shown are OF SF ZF AF PF CF (mask 08D5h); the instruction starts with 0851h.
# Needs a 486 or later in real mode (no EMM386 or other V86 monitor), protected mode with
# paging is entered with interrupts off and left again before printing.
# usage: gen_rotnop.py outdir
import os,sys

OPS=['rcl','rcr','rol','ror','shl','shr','sar']
SZ=[('b',8,'byte'),('w',16,'word'),('d',32,'dword')]
START={8:0x81,16:0x8001,32:0x80000001}
FLAGS_IN=0x0851		# OF ZF AF CF set, SF PF clear

def counts(op,bits):
	c=[1,0,32]
	if op in ('rcl','rcr'):
		c+= {8:[9,18,27],16:[17],32:[]}[bits]
	elif op in ('rol','ror'):
		c+= {8:[8,16,24],16:[16],32:[]}[bits]
	return c

cases=[]
for op in OPS:
	for sfx,bits,kw in SZ:
		for c in counts(op,bits):
			for ro in (1,0):
				cases.append((op,sfx,bits,kw,c,ro))

B=[]
def a(s): B.append('\t'+s)
for i,(op,sfx,bits,kw,c,ro) in enumerate(cases):
	a('or dword [bx],2'); a('mov eax,cr3'); a('mov cr3,eax')
	a(f'mov {kw} [si],{START[bits]:#x}')
	if ro:
		a('and dword [bx],~2'); a('mov eax,cr3'); a('mov cr3,eax'); a('mov eax,[si]')
	a(f'mov cl,{c}')
	a(f'push dword {FLAGS_IN:#x}'); a('popfd')
	a(f'{op} {kw} [si],cl')
	a('pushfd'); a('pop eax')
	a(f'mov [res+{i*12}],eax')
	a(f'mov{"zx" if bits<32 else ""} eax,{kw} [si]' if bits<32 else 'mov eax,[si]')
	a(f'mov [res+{i*12+4}],eax')
	a('movzx eax,word [pfcnt]'); a('mov word [pfcnt],0')
	a(f'mov [res+{i*12+8}],eax')

names=[]
for (op,sfx,bits,kw,c,ro) in cases:
	names.append(f"{op} {sfx} {c:2d} {'ro' if ro else 'rw'}: $")
body='\n'.join(B)
namedata='\n'.join(f"n{i}:\tdb '{s}'" for i,s in enumerate(names))
nametab='\tdw '+','.join(f'n{i}' for i in range(len(names)))

src=r'''	cpu 486
	org 100h
	bits 16
	smsw ax
	test al,1
	jz .real
	mov dx,msg_v86
	mov ah,9
	int 21h
	mov ax,4c01h
	int 21h
.real:	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov [base],eax
	; page directory at the first page boundary past the program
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
	; the test page: the page after the page table
	mov ax,[pdoff]
	add ax,2000h
	mov si,ax
	movzx eax,ax
	add eax,[base]
	shr eax,12
	shl eax,2
	add ax,di
	mov bx,ax		; bx = offset of the test page's PTE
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
	cli
	lgdt [gdtr]
	lidt [idtr]
	mov eax,[pdlin]
	mov cr3,eax
	mov eax,cr0
	or eax,80010001h	; PG, WP, PE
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
	xor eax,eax
	mov cr3,eax
	lidt [ridtr]
	sti
	xor bp,bp
.p:	mov si,bp
	shl si,1
	mov dx,[nametab+si]
	mov ah,9
	int 21h
	mov ax,bp
	mov cx,12
	mul cx
	mov si,ax
	mov dx,s_pf
	mov ah,9
	int 21h
	mov eax,[res+si+8]
	mov cx,1
	call hex
	mov dx,s_val
	mov ah,9
	int 21h
	mov eax,[res+si+4]
	mov cx,8
	call hex
	mov dx,s_fl
	mov ah,9
	int 21h
	mov eax,''' + f'{FLAGS_IN:#x}' + r'''
	mov cx,4
	call hex
	mov dl,'-'
	mov ah,2
	int 21h
	mov dl,'>'
	int 21h
	mov eax,[res+si]
	and eax,08d5h
	mov cx,4
	call hex
	mov dx,crlf
	mov ah,9
	int 21h
	inc bp
	cmp bp,''' + str(len(cases)) + r'''
	jb .p
	mov ax,4c00h
	int 21h
; print the low cx (1-8) hex digits of eax
hex:	push cx
	mov dx,8
	sub dx,cx
	shl dx,2
	mov cl,dl
	rol eax,cl
	pop cx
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
	ret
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
msg_v86: db 'ROTNOP needs real mode (no EMM386 or other V86 monitor)',13,10,'$'
s_pf:	db 'pf=$'
s_val:	db ' val=$'
s_fl:	db ' fl=$'
crlf:	db 13,10,'$'
''' + namedata + r'''
nametab:
''' + nametab + r'''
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
res:	times ''' + str(len(cases)*12) + r''' db 0
progend:
'''
open(os.path.join(sys.argv[1],'rotnop.asm'),'w').write(src)
