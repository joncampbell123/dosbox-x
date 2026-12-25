; x87 instruction and operand pointers (FIP, FCS, FDP, FDS, FOP) in FNSTENV, FNSAVE, FLDENV,
; FRSTOR and after FNINIT, 16-bit and 32-bit formats. Each case starts with an environment
; whose pointers have known values, then prints the environment that its last instruction stored
; (the reserved upper halves of the first three dwords are left out).
	org 100h
	cpu 586

%macro CASE 2		; name, 16 or 32 (format that the case stores in buf)
	mov	dx,%%n
	push	word %2
	jmp	%%go
%%n:	db	%1,': $'
%%go:	push	dx
	call	prepare
%endmacro
%macro SHOW 0
	pop	dx
	pop	bx
	call	show
%endmacro

	cld
	CASE "FNINIT, FNSTENV 16",16
	fninit
	fnstenv [buf]
	SHOW
	CASE "FNINIT, FNSTENV 32",32
	fninit
	o32 fnstenv [buf]
	SHOW
	CASE "FNSTENV 16",16
	fnstenv [buf]
	SHOW
	CASE "FNSTENV 32",32
	o32 fnstenv [buf]
	SHOW
	CASE "FNSAVE 16",16
	fnsave [buf]
	SHOW
	CASE "FNSAVE 32",32
	o32 fnsave [buf]
	SHOW
	CASE "FNSAVE, FNSTENV 32",32
	fnsave [tmp]
	o32 fnstenv [buf]
	SHOW
	CASE "FNSAVE, FRSTOR 16",32
	fnsave [tmp]
	fninit
	frstor [tmp]
	o32 fnstenv [buf]
	SHOW
	CASE "FNSAVE, FRSTOR 32",32
	o32 fnsave [tmp]
	fninit
	o32 frstor [tmp]
	o32 fnstenv [buf]
	SHOW
	CASE "FLDENV 16",32
	fnstenv [tmp]
	fninit
	fldenv [tmp]
	o32 fnstenv [buf]
	SHOW
	CASE "FNCLEX",32
	fnclex
	o32 fnstenv [buf]
	SHOW
	mov	ax,4c00h
	int	21h

prepare:
	mov	di,buf
	mov	cx,128
	mov	ax,0EEEEh
	rep	stosw
	fninit
	o32 fldenv [img]
	ret

show:	push	bx
	mov	ah,9
	int	21h
	pop	bx
	mov	si,buf
	mov	cx,7
.l:	cmp	bl,16
	je	.w
	lodsd
	cmp	cx,4
	jbe	.d
	movzx	eax,ax		; control, status, tag word
.d:	mov	bh,8
	jmp	.p
.w:	lodsw
	shl	eax,16
	mov	bh,4
.p:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	mov	ah,2
	int	21h
	pop	eax
	dec	bh
	jnz	.p
	mov	dl,' '
	mov	ah,2
	int	21h
	loop	.l
	mov	dx,crlf
	mov	ah,9
	int	21h
	ret

crlf:	db	13,10,'$'
	align	4
img:	dd	037Fh,0,0FFFFh,00012345h,01230678h,0009ABCDh,1357h
buf:	times 128 db 0
tmp:	times 128 db 0
