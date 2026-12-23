; REP string instruction interrupted by the end of a time slice, in 32-bit code just past a 64 KB boundary,
; for the dynamic cores. The translated block starts before the boundary and ends with an instruction with a
; 66h prefix; the EIP to continue at was added with the operand size of that last instruction, 16 bits, and
; lost the carry: it went on 64 KB too low. Windows XP then stopped with 7Eh in Mup.sys at some starts (64 KB
; below a REP MOVSD in ndis.sys).
; nasm -f bin -o EIPCARRY.COM eipcarry.asm
; Plain DOS (real mode, no EMM386), 4 MB. Prints PASS, or FAIL with errorlevel 1.
	cpu 386
	org 100h
EDGE	equ 200000h
	bits 16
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
	add	eax,gdt
	mov	[gdtr+2],eax
	cli
	lgdt	[gdtr]
	mov	ebx,[base]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm32

	bits 32
pm32:	mov	ax,10h			; flat data
	mov	ds,ax
	mov	es,ax
	cld
	lea	esi,[ebx+good]
	mov	edi,EDGE-16
	mov	ecx,goodend-good
	rep	movsb
	mov	edi,EDGE-10000h	; where the wrong EIP leads
	mov	al,90h
	mov	ecx,256
	rep	stosb
	lea	esi,[ebx+bad]
	mov	ecx,badend-bad
	rep	movsb
	mov	ebp,20000		; passes
	mov	dl,0
	mov	eax,EDGE-16
	jmp	20h:EDGE-16		; flat code
back:	jmp	18h:rm16

; at 1FFFF0h
good:	mov	ecx,300
	mov	edi,EDGE+10000h
	times 7	nop
	rep	stosd			; at 200001h
	times 40 inc ax			; 66h prefix: the block ends in here
	dec	ebp
	jnz	good
	jmp	8:back
goodend:
bad:	mov	dl,1
	jmp	8:back
badend:

	bits 16
rm16:	mov	ax,28h			; real mode limits
	mov	ds,ax
	mov	es,ax
	mov	eax,cr0
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	real
retcs:	dw	0
real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	sti
	mov	bl,dl
	mov	dx,m_pass
	test	bl,bl
	jz	.p
	mov	dx,m_fail
.p:	mov	ah,9
	int	21h
	mov	al,bl
	mov	ah,4ch
	int	21h

m_pass:	db	'PASS$'
m_fail:	db	'FAIL: went on 64 KB too low$'
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code, base of the program
	dq	00cf92000000ffffh	; 10 flat data
	dq	00009a000000ffffh	; 18 16-bit code, base of the program
	dq	00cf9a000000ffffh	; 20 flat 32-bit code
	dq	000092000000ffffh	; 28 64 KB data
gdtr:	dw	$-gdt-1
	dd	0
base:	dd	0
