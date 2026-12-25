; CMPXCHG8B and CMPXCHG r/m32 on read-only and not present pages (CR0.WP set), and across the boundary of
; two pages. The CPU writes the operand in any case, so a read-only page faults even if the values
; differ, and nothing may have changed at the fault. The handler makes the page writable, the instruction
; restarts. nasm -f bin -o CX8PAGE.COM cx8page.asm
; Plain DOS (real mode, no EMM386), 4 MB, Pentium or later (it stops with "no CMPXCHG8B").
; One line per case: instruction (8 or 4 bytes) and equal or not equal, bytes of the operand before the
; boundary, state of the two pages (W writable, R read-only, N not present); then faults, error code and
; CR2 of the first one, the two dwords in memory at that time, and at the end EAX, EDX, the dwords in
; memory, ZF, and the dirty bits of the two pages.
	cpu 586
	org 100h
EDGE	equ 201000h		; the boundary
P1	equ PTAB+200h*4		; page table entries
P2	equ PTAB+201h*4
ALIAS	equ 10000h		; the same two pages again, always writable
PDIR	equ 300000h
PTAB	equ 301000h
	bits 16
	pushfd			; CPUID?
	pop	eax
	mov	ecx,eax
	xor	eax,200000h
	push	eax
	popfd
	pushfd
	pop	eax
	xor	eax,ecx
	jz	.no
	mov	eax,1
	cpuid
	test	dh,1
	jnz	.ok
.no:	mov	dx,m_no
	mov	ah,9
	int	21h
	ret
.ok:
	in	al,92h			; A20
	or	al,2
	and	al,0feh
	out	92h,al
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[base],eax
	mov	[gdt+8+2],eax
	mov	byte [gdt+8+5],9ah
	mov	[gdt+18h+2],eax
	mov	byte [gdt+18h+5],9ah
	mov	ebx,eax
	add	eax,gdt
	mov	[gdtr+2],eax
	lea	eax,[ebx+idt]
	mov	[idtr+2],eax
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm32

	bits 32
pm32:	mov	ax,10h			; flat data
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,310000h
	cld
	mov	edi,PDIR
	xor	eax,eax
	mov	ecx,1024
	rep	stosd
	mov	dword [PDIR],PTAB+3
	mov	edi,PTAB		; the first 4 MB, 1:1
	mov	eax,3
	mov	ecx,1024
.pt:	stosd
	add	eax,1000h
	loop	.pt
	mov	eax,PDIR
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80010000h		; PG, WP
	mov	cr0,eax
	jmp	$+2

	mov	dword [PTAB+210h*4],200003h
	mov	dword [PTAB+211h*4],201003h
	lea	esi,[ebx+cases]
	lea	edi,[ebx+results]
next:	mov	al,[esi]
	test	al,al
	jz	near finish
	movzx	eax,byte [esi+2]
	mov	ebp,EDGE
	sub	ebp,eax			; the operand
	mov	dword [ebp+ALIAS],11111111h
	mov	dword [ebp+ALIAS+4],22222222h
	xor	eax,eax
	mov	[edi],eax
	mov	[edi+4],eax
	mov	[edi+8],eax
	mov	[edi+12],eax
	mov	[edi+16],eax
	mov	al,[esi+3]
	or	eax,200000h
	mov	[P1],eax
	movzx	eax,byte [esi+4]
	or	eax,201000h
	mov	[P2],eax
	mov	eax,cr3
	mov	cr3,eax
	mov	eax,11111111h
	mov	edx,22222222h
	cmp	byte [esi+1],0
	je	.e
	inc	eax
.e:	push	ebx
	mov	ebx,0BBBBBBBBh
	mov	ecx,0CCCCCCCCh
	cmp	byte [esi],4
	je	.c4
	cmpxchg8b [ebp]
	jmp	.r
.c4:	cmpxchg [ebp],ebx
.r:	pop	ebx
	mov	[edi+20],eax
	mov	[edi+24],edx
	setz	al
	movzx	eax,al
	mov	[edi+36],eax
	mov	eax,[ebp+ALIAS]
	mov	[edi+28],eax
	mov	eax,[ebp+ALIAS+4]
	mov	[edi+32],eax
	mov	eax,[P1]
	shr	eax,6
	and	eax,1
	shl	eax,4
	mov	edx,[P2]
	shr	edx,6
	and	edx,1
	or	eax,edx
	mov	[edi+40],eax
	add	esi,5
	add	edi,44
	jmp	next

finish:	mov	eax,cr0
	and	eax,7ffeffffh
	mov	cr0,eax
	jmp	18h:rm16

; page fault: EDI and EBP as above; the page becomes present and writable
pf:	push	eax
	push	edx
	cmp	dword [edi],0
	jne	.n
	mov	eax,[esp+8]
	mov	[edi+4],eax
	mov	eax,cr2
	mov	[edi+8],eax
	mov	eax,[ebp+ALIAS]
	mov	[edi+12],eax
	mov	eax,[ebp+ALIAS+4]
	mov	[edi+16],eax
.n:	inc	dword [edi]
	mov	edx,cr2
	shr	edx,12
	or	byte [PTAB+edx*4],3
	invlpg	[ebp]
	invlpg	[ebp+7]
	pop	edx
	pop	eax
	add	esp,4
	iretd

	bits 16
rm16:	mov	ax,28h			; real mode limits
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	real
retcs:	dw	0
real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	lidt	[rmidt]
	mov	ss,[oldss]
	mov	sp,[oldsp]
	sti
	mov	si,cases
	mov	di,results
	cld
.line:	cmp	byte [si],0
	je	near .end
	mov	al,[si]			; description
	or	al,30h
	call	chr
	mov	al,'='
	cmp	byte [si+1],0
	je	.eq
	mov	al,'#'
.eq:	call	chr
	mov	al,' '
	call	chr
	mov	al,[si+2]
	or	al,30h
	call	chr
	mov	al,' '
	call	chr
	mov	al,[si+3]
	call	state
	mov	al,[si+4]
	call	state
	mov	al,':'
	call	chr
	mov	cx,11
.v:	mov	al,' '
	call	chr
	mov	eax,[di]
	add	di,4
	mov	bx,cx
	mov	bl,[digits+bx-1]
	call	hex
	loop	.v
	mov	al,13
	call	chr
	mov	al,10
	call	chr
	add	si,5
	jmp	.line
.end:	mov	ax,4c00h
	int	21h

state:	mov	ah,'N'
	test	al,1
	jz	.s
	mov	ah,'R'
	test	al,2
	jz	.s
	mov	ah,'W'
.s:	mov	al,ah
chr:	mov	dl,al
	mov	ah,2
	int	21h
	ret
hex:	push	cx			; EAX, the last BL digits
	mov	cl,8
	sub	cl,bl
	shl	cl,2
	shl	eax,cl
	movzx	cx,bl
.d:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	call	chr
	pop	eax
	loop	.d
	pop	cx
	ret

digits:	db	2,1,8,8,8,8,8,8,8,1,1	; from the last column to the first
m_no:	db	'no CMPXCHG8B',13,10,'$'
cases:				; instruction, not equal, bytes before the boundary, the two page states
	db	8,0,0,3,3
	db	8,0,0,3,1
	db	8,0,0,3,0
	db	8,0,4,3,3
	db	8,0,4,1,3
	db	8,0,4,3,1
	db	8,0,4,0,3
	db	8,0,4,3,0
	db	8,0,4,1,1
	db	8,0,2,3,3
	db	8,0,2,1,3
	db	8,0,2,3,1
	db	8,0,2,0,3
	db	8,0,2,3,0
	db	8,0,2,1,1
	db	8,0,6,3,3
	db	8,0,6,1,3
	db	8,0,6,3,1
	db	8,0,6,0,3
	db	8,0,6,3,0
	db	8,0,6,1,1
	db	8,1,0,3,3
	db	8,1,0,3,1
	db	8,1,0,3,0
	db	8,1,4,3,3
	db	8,1,4,1,3
	db	8,1,4,3,1
	db	8,1,4,0,3
	db	8,1,4,3,0
	db	8,1,4,1,1
	db	8,1,2,3,3
	db	8,1,2,1,3
	db	8,1,2,3,1
	db	8,1,2,0,3
	db	8,1,2,3,0
	db	8,1,2,1,1
	db	8,1,6,3,3
	db	8,1,6,1,3
	db	8,1,6,3,1
	db	8,1,6,0,3
	db	8,1,6,3,0
	db	8,1,6,1,1
	db	4,0,0,3,3
	db	4,0,0,3,1
	db	4,0,0,3,0
	db	4,0,2,3,3
	db	4,0,2,1,3
	db	4,0,2,3,1
	db	4,0,2,0,3
	db	4,0,2,3,0
	db	4,0,2,1,1
	db	4,1,0,3,3
	db	4,1,0,3,1
	db	4,1,0,3,0
	db	4,1,2,3,3
	db	4,1,2,1,3
	db	4,1,2,3,1
	db	4,1,2,0,3
	db	4,1,2,3,0
	db	4,1,2,1,1
	db	0
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code, base of the program
	dq	00cf92000000ffffh	; 10 flat data
	dq	00009a000000ffffh	; 18 16-bit code, base of the program
	dq	00cf9a000000ffffh	; 20 flat 32-bit code
	dq	000092000000ffffh	; 28 64 KB data
gdtr:	dw	$-gdt-1
	dd	0
idt:	times 14 dq 0
	dw	pf,8,8e00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
base:	dd	0
results:			; 11 dwords for each case
