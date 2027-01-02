; NX (no execute): EFER.NXE, bit 63 of the entries of PAE page tables, and the page faults of instruction fetches: pages
; of 4 KB and 2 MB at CPL 0 and 3, instructions that go into the next page, jumps from code that ran often, code that is
; changed through a second address that is NX. Each result is the EAX of the code that ran, or the error code of the page
; fault (vector 0Eh in the high word), CR2 and EIP.
; nasm -f bin -o NX.COM nx.asm
; Plain DOS (real mode, no EMM386). Uses 60000h-68FFFh.
	cpu p4
	org 100h
	bits 16
%define PDPT 60000h
%define PD0 61000h
%define PDA 62000h
%define PTA 64000h
%define PAGE0 67000h
%define PAGE1 68000h
%define LIN 40000000h
	mov	ax,6000h
	mov	es,ax
	xor	di,di
	mov	cx,2400h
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
	mov	ax,20h
	ltr	ax

	; linear 0-2 MB: identity. LIN: PAGE0, PAGE1, PAGE0 again. LIN + 2 MB: 0-2 MB as a 2 MB page
	mov	dword [fs:PDPT],PD0+1
	mov	dword [fs:PDPT+8],PDA+1
	mov	dword [fs:PD0],87h
	mov	dword [fs:PDA],PTA+7
	mov	dword [fs:PDA+8],87h
	mov	dword [fs:PTA],PAGE0+7
	mov	dword [fs:PTA+8],PAGE1+7
	mov	dword [fs:PTA+16],PAGE0+7

	mov	esi,m_cpuid
	call	puts
	mov	eax,80000000h
	cpuid
	xor	edx,edx
	cmp	eax,80000001h
	jb	.nox
	mov	eax,80000001h
	cpuid
.nox:	mov	eax,edx
	shr	eax,20
	and	eax,1
	mov	[has],eax
	call	hex
	cmp	dword [has],0
	je	near quit

	mov	esi,m_efer
	call	puts
	mov	ecx,0c0000080h
	rdmsr
	call	hex
	mov	eax,edx
	call	hex
	mov	dword [cont],.e1		; a bit that does not exist
	mov	eax,802h
	xor	edx,edx
	wrmsr
	call	ok
.e1:	call	fault
	mov	dword [cont],.e2
	mov	eax,800h
	mov	edx,1
	wrmsr
	call	ok
.e2:	call	fault
	rdmsr
	call	hex
	call	crlf

	mov	eax,20h
	mov	cr4,eax
	mov	eax,PDPT
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80010000h
	mov	cr0,eax

	; the code: MOV EAX,11h / INT 30h in both pages
	mov	eax,LIN+100h
	mov	edx,11h
	call	poke
	mov	eax,LIN+1100h
	mov	edx,22h
	call	poke

	; NXE clear: bit 63 is a reserved bit
	mov	esi,m_off
	call	puts
	mov	ebx,LIN+100h
	call	run0
	call	run3
	call	nx0
	call	read
	call	run0
	call	run3
	call	x0
	call	run0
	call	crlf

	mov	ecx,0c0000080h
	mov	eax,800h
	xor	edx,edx
	wrmsr
	rdmsr
	call	hex
	call	crlf

	; NX in the page table entry: data accesses work, a fetch faults and sets no accessed bit
	mov	esi,m_pte
	call	puts
	call	run0
	call	run3
	call	nx0
	call	run0
	call	run3
	call	entry
	call	read
	call	run0
	call	run3
	call	entry
	mov	dword [fs:LIN+800h],12345678h
	add	dword [fs:LIN+800h],1
	call	entry
	call	run0
	call	x0
	call	run0
	call	run3
	call	crlf

	; NX in the page directory entry
	mov	esi,m_pde
	call	puts
	mov	dword [fs:PDA+4],80000000h
	call	flush
	call	run0
	call	run3
	call	read
	call	run0
	mov	eax,[fs:PDA]
	call	hex
	mov	dword [fs:PDA+4],0
	call	flush
	call	run0
	call	crlf

	; a 2 MB page
	mov	esi,m_2mb
	call	puts
	mov	ebx,LIN+200000h+PAGE0+100h
	call	run0
	call	run3
	mov	dword [fs:PDA+12],80000000h
	mov	dword [fs:PDA+8],87h
	call	flush
	call	run0
	call	run3
	mov	eax,[fs:PDA+8]
	call	hex
	call	read
	call	run3
	mov	eax,[fs:PDA+8]
	call	hex
	mov	dword [fs:PDA+12],0
	call	flush
	call	run0
	call	crlf

	; other faults of a fetch: not present, supervisor page, reserved bit, then those of a read
	mov	esi,m_other
	call	puts
	mov	ebx,LIN+100h
	mov	dword [fs:PTA],PAGE0+6
	call	flush
	call	run0
	call	run3
	call	read
	mov	dword [fs:PTA],PAGE0+3
	call	flush
	call	run0
	call	run3
	mov	dword [fs:PTA+4],80000000h
	call	flush
	call	read
	call	run0
	call	run3
	mov	dword [fs:PTA],PAGE0+7
	mov	dword [fs:PTA+4],80080000h
	call	flush
	call	run0
	call	run3
	call	read
	mov	dword [fs:PTA+4],0
	call	flush
	mov	ebx,LIN+3FF100h			; no page directory entry's table entry
	call	run0
	mov	ebx,LIN+800100h			; no page directory entry
	call	run3
	call	crlf

	; instructions that go into the next page, which is NX: 1 to 5 bytes of a MOV EAX,33h are in the first
	mov	esi,m_cross
	call	puts
	mov	ebp,5
.c:	mov	ebx,LIN+1000h
	sub	ebx,ebp
	mov	eax,ebx
	mov	edx,33h
	call	poke
	call	run0
	mov	dword [fs:PTA+12],80000000h
	call	flush
	call	run0
	mov	eax,[fs:LIN+1000h]		; now it is mapped, but NX
	call	run3
	mov	dword [fs:PTA+12],0
	call	flush
	call	run3
	dec	ebp
	jnz	.c
	call	crlf

	; from code that ran often into a page that becomes NX: JMP, RET, falling through
	mov	esi,m_hot
	call	puts
	mov	eax,LIN+1100h
	mov	edx,44h
	call	poke
	mov	byte [fs:LIN+200h],0e9h
	mov	dword [fs:LIN+201h],0f00h-5
	mov	ebx,LIN+200h
	call	hot
	mov	byte [fs:LIN+300h],68h		; PUSH, RET
	mov	dword [fs:LIN+301h],LIN+1100h
	mov	byte [fs:LIN+305h],0c3h
	mov	ebx,LIN+300h
	call	hot
	mov	eax,LIN+1000h
	mov	edx,55h
	call	poke
	mov	dword [fs:LIN+0ffch],90909090h
	mov	ebx,LIN+0ffch
	call	hot
	call	crlf

	; code written through the third address, which is NX, and run at the first
	mov	esi,m_alias
	call	puts
	mov	dword [fs:PTA+20],80000000h
	call	flush
	xor	ebp,ebp
	mov	ecx,2000
	mov	dword [quiet],1
	mov	ebx,LIN+100h
.a:	call	run0
	add	ebp,[got]
	inc	dword [fs:LIN+2101h]
	loop	.a
	mov	dword [quiet],0
	mov	eax,ebp
	call	hex
	mov	ebx,LIN+2100h
	call	run0
	call	crlf

	; NXE clear again: reserved
	mov	ecx,0c0000080h
	xor	eax,eax
	xor	edx,edx
	wrmsr
	call	flush
	call	read

quit:	call	crlf
	mov	byte [edi],'$'
	mov	eax,cr0
	and	eax,7ffeffffh
	mov	cr0,eax
	xor	eax,eax
	mov	cr3,eax
	mov	cr4,eax
	jmp	30h:rm16

; MOV EAX,EDX / INT 30h at EAX
poke:	mov	byte [fs:eax],0b8h
	mov	[fs:eax+1],edx
	mov	word [fs:eax+5],30cdh
	ret
nx0:	mov	dword [fs:PTA+4],80000000h
	mov	dword [fs:PTA],PAGE0+7
	jmp	short flush
x0:	mov	dword [fs:PTA+4],0
flush:	mov	eax,cr3
	mov	cr3,eax
	ret
entry:	mov	eax,[fs:PTA]
	jmp	hex
; runs EBX 2000 times, then with NX in the second page before and after a read of it, then without
hot:	mov	dword [quiet],1
	mov	ecx,2000
	xor	ebp,ebp
.l:	call	run0
	add	ebp,[got]
	loop	.l
	mov	dword [quiet],0
	mov	eax,ebp
	call	hex
	mov	dword [fs:PTA+12],80000000h
	invlpg	[fs:LIN+1000h]
	call	run0
	mov	eax,[fs:LIN+1000h]
	call	run0
	call	run3
	mov	dword [fs:PTA+12],0
	invlpg	[fs:LIN+1000h]
	call	run0
	jmp	run3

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
; reads a doubleword there, with a fault as above
read:	pushad
	mov	[savesp],esp
	mov	dword [cont],run0.f
	mov	eax,[fs:ebx]
	mov	[got],eax
	mov	dword [vec],0
	jmp	run0.f

ok:	mov	dword [vec],0
	mov	dword [err],0
	ret
fault:	mov	eax,[vec]
	shl	eax,16
	mov	ax,[err]
	jmp	hex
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

m_cpuid: db "CPUID ",0
m_efer:	db "EFER ",0
m_off:	db "NXE=0: ",0
m_pte:	db "PTE: ",0
m_pde:	db "PDE: ",0
m_2mb:	db "2 MB: ",0
m_other: db "others: ",0
m_cross: db "crossing: ",0
m_hot:	db "often: ",0
m_alias: db "alias: ",0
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
stackt	equ res+2800h
stack3	equ stackt+400h
stack0	equ stack3+400h
