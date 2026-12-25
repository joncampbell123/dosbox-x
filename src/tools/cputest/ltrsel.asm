; LLDT and LTR with null, wrong, not present, busy and valid selectors, with and without RPL bits.
; Prints for each: '-' no exception, 'U' #UD, 'G' #GP, 'N' #NP, the error code, the task register, the LDT
; register, and the access byte of the descriptor (LTR sets the busy bit).
; nasm -f bin -o LTRSEL.COM ltrsel.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 386
	org 100h
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	si,gdt+8		; base of all descriptors: the program
	mov	cx,(gdtend-gdt)/8-1
.b:	mov	edx,eax
	cmp	si,gdt+38h
	jb	.c
	add	edx,tss
.c:	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
	add	si,8
	loop	.b
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	add	eax,idt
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
pm32:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2			; DOS starts programs with NT set
	popfd
	xor	eax,eax
	lldt	ax
	mov	esi,table
	mov	edi,res
.l:	mov	ecx,[esi]		; selector, 10000h: LTR
	add	esi,4
	cmp	ecx,-1
	je	.end
	mov	word [edi],'-'
	mov	word [edi+2],0
	test	ecx,10000h
	jnz	.tr
	lldt	cx
	jmp	short .done
.tr:	ltr	cx
.done:	str	[edi+4]
	sldt	[edi+6]
	mov	eax,ecx
	and	eax,0fff8h
	mov	al,[gdt+eax+5]
	mov	[edi+8],al
	add	edi,12
	jmp	.l
.end:	jmp	18h:rm16

ud:	mov	byte [edi],'U'
	jmp	short cont
np:	mov	byte [edi],'N'
	jmp	short ec
gp:	mov	byte [edi],'G'
ec:	pop	eax
	mov	[edi+2],ax
cont:	add	esp,12
	jmp	pm32.done

	bits 16
rm16:	mov	ax,30h			; real mode limits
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
	mov	si,table
	mov	di,res
.l:	mov	eax,[si]
	add	si,4
	cmp	eax,-1
	je	.end
	mov	dx,mlldt
	test	eax,10000h
	jz	.p
	mov	dx,mltr
.p:	push	ax
	mov	ah,9
	int	21h
	pop	ax
	call	hex4
	mov	dl,[di]
	call	chr
	mov	dl,' '
	call	chr
	mov	ax,[di+2]
	call	hex4
	mov	ax,[di+4]
	call	hex4
	mov	ax,[di+6]
	call	hex4
	mov	ah,[di+8]
	mov	cx,2
	call	hex
	mov	dl,13
	call	chr
	mov	dl,10
	call	chr
	add	di,12
	jmp	.l
.end:	mov	ax,4c00h
	int	21h

hex4:	mov	cx,4
	call	hex
	mov	dl,' '
chr:	push	ax
	mov	ah,2
	int	21h
	pop	ax
	ret
hex:	rol	ax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	call	chr
	pop	ax
	loop	hex
	ret

mlldt:	db	'LLDT $'
mltr:	db	'LTR  $'

	align 4
%define T 10000h+
table:	dd	0,58h,3,5Bh,1,38h,3Bh,5Ch,10h,60h,63h,70h,80h,83h,0fff8h,59h
	dd	T 38h			; valid, then the task register must stay as it is
	dd	T 0,T 1,T 3,T 4,T 7,T 38h,T 3Bh,T 3Ch,T 3Fh,T 10h,T 13h,T 40h,T 43h,T 48h,T 4Ah,T 58h,T 70h,T 80h,T 82h,T 0fff8h
	dd	T 53h,T 0,T 53h,T 68h,T 2,T 6Bh,0,-1
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code
	dq	00c092000000ffffh	; 10 data, 4 GB (reads the "descriptor" of FFF8h)
	dq	00009a000000ffffh	; 18 16-bit code
	dq	004092000000ffffh	; 20
	dq	004092000000ffffh	; 28
	dq	000092000000ffffh	; 30 data, 16-bit
	dq	0000890000000067h	; 38 TSS
	dq	0000090000000067h	; 40 TSS, not present
	dq	00008b0000000067h	; 48 TSS, busy
	dq	0000890000000067h	; 50 TSS
	dq	000082000000000fh	; 58 LDT
	dq	000002000000000fh	; 60 LDT, not present
	dq	000081000000002bh	; 68 286 TSS
	dq	0000840000000000h	; 70 286 call gate
gdtend:
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 6 dq 0
	dw	ud,8,8e00h,0
	times 4 dq 0
	dw	np,8,8e00h,0
	dq	0
	dw	gp,8,8e00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
	align 4
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
	times 128 dd 0
stack0:
res:
