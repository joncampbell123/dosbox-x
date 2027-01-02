; Page table entries that give more rights than before, without INVLPG: read-only to writable, supervisor to user page. The
; TLB still has the old entry, but before the CPU reports a page fault it reads the page tables again, so no access may
; fault. 4 KB and large pages, with and without PAE, CPL 0 and 3, a byte, word, doubleword, unaligned doubleword, ADD, a
; read. The first line of each part does not change the entry: these must fault. Each result is the error code of the page
; fault (vector 0Eh in the high word) or 0, and the doubleword in memory after that.
; nasm -f bin -o TLBUP.COM tlbup.asm
; Plain DOS (real mode, no EMM386). Uses 60000h-67FFFh.
	cpu p4
	org 100h
	bits 16
%define TOP 60000h				; page directory, with PAE the PDPT
%define PD0 61000h				; with PAE: linear 0-1 GB
%define PDA 62000h				; with PAE: linear 1-2 GB
%define PTA 63000h
%define PAGE0 66000h
%define LIN 40000000h
	mov	ax,6000h
	mov	es,ax
	xor	di,di
	mov	cx,2000h
	xor	eax,eax
	rep stosd
	push	cs
	pop	es
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[base],eax
	or	[gdt+08h+2],eax
	or	[gdt+10h+2],eax
	or	[gdt+30h+2],eax
	or	[gdt+38h+2],eax
	lea	edx,[eax+tss]
	or	[gdt+20h+2],edx
	mov	di,idt
	mov	cx,49
	mov	bx,other
.i:	mov	[di],bx
	mov	dword [di+2],8e000008h
	mov	word [di+4],0ee00h
	mov	word [di+6],0
	add	di,8
	loop	.i
	mov	word [idt+13*8],gp
	mov	word [idt+14*8],pf
	mov	word [idt+48*8],done
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	lea	edx,[eax+idt]
	mov	[idtr+2],edx
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm

	bits 32
pm:	mov	ax,38h
	mov	ss,ax
	mov	esp,stack0
	mov	ax,13h				; DPL 3, so that they stay loaded at CPL 3
	mov	ds,ax
	mov	es,ax
	mov	ax,1bh				; FS: flat
	mov	fs,ax
	mov	edi,res
	push	dword 2				; NT may be set
	popfd
	mov	ax,20h
	ltr	ax


	; two levels
	mov	dword [fs:TOP],87h		; 0-4 MB: identity
	mov	dword [fs:TOP+400h],PTA+7	; LIN: PAGE0
	mov	eax,10h
	mov	cr4,eax
	mov	eax,TOP
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80010000h
	mov	cr0,eax
	mov	esi,m_4k
	call	puts
	mov	dword [entry],PTA
	mov	dword [frame],PAGE0
	mov	dword [target],LIN
	call	part
	mov	esi,m_4m
	call	puts
	mov	dword [entry],TOP+400h
	mov	dword [frame],80h
	mov	dword [target],LIN+PAGE0
	call	part

	mov	eax,1
	cpuid
	test	dl,40h				; PAE?
	jz	near quit

	; PAE
	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax
	mov	dword [fs:TOP],PD0+1
	mov	dword [fs:TOP+4],0
	mov	dword [fs:TOP+8],PDA+1
	mov	dword [fs:TOP+12],0
	mov	dword [fs:TOP+400h],0
	mov	dword [fs:PD0],87h
	mov	dword [fs:PDA],PTA+7
	mov	eax,20h
	mov	cr4,eax
	mov	eax,TOP
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80010000h
	mov	cr0,eax
	mov	esi,m_p4k
	call	puts
	mov	dword [entry],PTA
	mov	dword [frame],PAGE0
	mov	dword [target],LIN
	call	part
	mov	esi,m_p2m
	call	puts
	mov	dword [entry],PDA
	mov	dword [frame],80h
	mov	dword [target],LIN+PAGE0
	call	part

quit:	mov	byte [edi],'$'
	mov	eax,cr0
	and	eax,7ffeffffh
	mov	cr0,eax
	xor	eax,eax
	mov	cr3,eax
	mov	cr4,eax
	jmp	30h:rm16

; old and new rights of the entry, CPL
part:	mov	esi,cases
.c:	lodsd
	cmp	eax,-1
	je	crlf
	mov	[old],eax
	lodsd
	mov	[new],eax
	lodsd
	mov	[ring],eax
	push	esi
	mov	esi,opers
.o:	lodsd
	or	eax,eax
	jz	near .e
	mov	ebx,eax
	mov	dword [fs:PAGE0+800h],11111111h
	mov	dword [fs:PAGE0+804h],22222222h
	mov	edx,[entry]
	mov	eax,[frame]
	or	eax,[old]
	mov	[fs:edx],eax
	mov	eax,cr3
	mov	cr3,eax
	mov	ebp,[target]
	mov	eax,[fs:ebp+800h]		; into the TLB
	mov	eax,[frame]
	or	eax,[new]
	mov	[fs:edx],eax			; no INVLPG
	add	ebx,[base]
	push	esi
	cmp	dword [ring],3
	je	.r3
	call	run0
	jmp	short .s
.r3:	call	run3
.s:	pop	esi
	mov	eax,[fs:PAGE0+800h]
	call	hex
	mov	eax,[fs:PAGE0+804h]
	call	hex
	mov	byte [edi-1],';'
	jmp	.o
.e:	pop	esi
	call	crlf
	jmp	.c

; the accesses, at CPL 0 or 3
o_b:	mov	byte [fs:ebp+801h],0aah
	jmp	short o_end
o_w:	mov	word [fs:ebp+802h],0bbbbh
	jmp	short o_end
o_d:	mov	dword [fs:ebp+800h],0cccccccch
	jmp	short o_end
o_u:	mov	dword [fs:ebp+802h],0ddddddddh
	jmp	short o_end
o_a:	add	dword [fs:ebp+800h],1
	jmp	short o_end
o_r:	movzx	eax,byte [fs:ebp+803h]
	add	ax,[fs:ebp+802h]
	add	eax,[fs:ebp+804h]
o_end:	xor	eax,eax
	int	30h

; runs the code at the linear address EBX, prints EAX or the fault
run0:	pushad
	mov	[savesp],esp
	mov	dword [cont],.f
	pushfd
	push	dword 28h
	push	ebx
	iretd
run3:	pushad
	mov	[savesp],esp
	mov	dword [cont],run0.f
	push	dword 1bh
	push	dword [base]
	add	dword [esp],stack3
	pushfd
	push	dword 43h
	push	ebx
	iretd
run0.f:	popad
	cmp	dword [quiet],0
	jne	.q
	push	eax
	mov	eax,[got]
	call	hex
	cmp	dword [vec],0
	je	.n
	mov	eax,[cr2v]
	call	hex
	mov	eax,[eipv]
	call	hex
.n:	mov	byte [edi-1],','
	pop	eax
.q:	ret
done:	mov	[got],eax			; INT 30h
	mov	dword [vec],0
	mov	esp,[savesp]
	jmp	run0.f
gp:	mov	dword [vec],13
	jmp	short got1
pf:	mov	dword [vec],14
	jmp	short got1
other:	mov	dword [vec],0ffh
	push	eax
got1:	pop	dword [err]
	push	eax
	mov	eax,[esp+4]
	mov	[eipv],eax
	mov	eax,cr2
	mov	[cr2v],eax
	mov	eax,[vec]
	shl	eax,16
	mov	ax,[err]
	mov	[got],eax
	pop	eax
	mov	esp,stack0
	cmp	dword [vec],14
	jne	.g
	mov	esp,[savesp]
.g:	jmp	dword [cont]

hex:	push	ecx
	mov	ecx,8
.l:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	stosb
	pop	eax
	loop	.l
	mov	al,' '
	stosb
	pop	ecx
	ret
puts:	lodsb
	or	al,al
	jz	.x
	stosb
	jmp	puts
.x:	ret
crlf:	mov	ax,0a0dh
	stosw
	ret

	bits 16
rm16:	mov	ax,48h				; back to real mode, with 64 KB segments
	mov	ds,ax
	mov	es,ax
	mov	fs,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	rm
retcs:	dw	0
rm:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	ss,[oldss]
	mov	sp,[oldsp]
	xor	ax,ax
	mov	fs,ax
	lidt	[rmidt]
	sti
	mov	dx,res
	mov	ah,9
	int	21h
	mov	ax,4c00h
	int	21h

m_4k:	db "4 KB",13,10,0
m_4m:	db "4 MB",13,10,0
m_p4k:	db "PAE, 4 KB",13,10,0
m_p2m:	db "PAE, 2 MB",13,10,0
	align 4
cases:	dd 5,5,0, 5,5,3, 3,3,3, 5,7,0, 1,3,0, 5,7,3, 3,7,3, 1,5,3, 1,7,3, -1
opers:	dd o_b,o_w,o_d,o_u,o_a,o_r,0
entry:	dd 0
frame:	dd 0
target:	dd 0
old:	dd 0
new:	dd 0
ring:	dd 0
	align 8
gdt:	dq 0
	dq 00cf9a000000ffffh	; 08 code
	dq 00cff2000000ffffh	; 10 data, DPL 3
	dq 00cff2000000ffffh	; 18 flat data, DPL 3
	dq 0000890000000067h	; 20 TSS
	dq 00cf9a000000ffffh	; 28 flat code
	dq 00009a000000ffffh	; 30 code, 16 bits
	dq 00cf92000000ffffh	; 38 stack
	dq 00cffa000000ffffh	; 40 flat code, DPL 3
	dq 000092000000ffffh	; 48 data, 16 bits
gdtend:
gdtr:	dw gdtend-gdt-1
	dd 0
idtr:	dw 49*8-1
	dd 0
rmidt:	dw 3ffh
	dd 0
	align 4
tss:	dd 0,stackt,38h
	times 23 dd 0
base:	dd 0
has:	dd 0
cont:	dd 0
vec:	dd 0
err:	dd 0
got:	dd 0
quiet:	dd 0
cr2v:	dd 0
eipv:	dd 0
savesp:	dd 0
oldss:	dw 0
oldsp:	dw 0
	align 8
idt	equ $
res	equ idt+49*8
stackt	equ res+6000h
stack3	equ stackt+400h
stack0	equ stack3+400h
