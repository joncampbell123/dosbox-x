; x87 stores that change the instructions right after them: the new ones have to run (the CPUs
; with an x87 on the chip do that from the Pentium on). Every line is the sum of 40 rounds, the
; instruction gets another immediate each time, and the FPU status word at the end: nothing popped
; twice or not at all. nasm -f bin -o X87SMC.COM x87smc.asm. Real mode, 386 or later.
	org 100h
	cpu 686
	bits 16
%macro T 3-4 nop		; label of the instruction to change, load, store, after it
	mov	word [lab],%1
	fninit
	xor	ebx,ebx
	mov	cx,40
%%l:	call	values
	%2
	%3
	align	16,nop
%1:	add	bx,1234h
	times 12 nop
	%4
	dec	cx
	jnz	near %%l
	call	result
%endmacro
	T a1,fld dword [val],fstp dword [a1]
	T a2,fld dword [val],fst dword [a2],fstp st0
	T a3,fld qword [val],fstp qword [a3]
	T a4,fld qword [val],fst qword [a4],fstp st0
	T a5,fld tword [val],fstp tword [a5]
	T b1,fild word [val+2],fistp word [b1+2]
	T b2,fild word [val+2],fist word [b2+2],fstp st0
	T b3,fild dword [val],fistp dword [b3]
	T b4,fild dword [val],fist dword [b4],fstp st0
	T b5,fild qword [val],fistp qword [b5]
	T c1,fldcw [cwval],fnstcw [c1+2]
	T c2,call status,fnstsw [c2+2]

	; FBSTP: 05 iw 40 40 40 40 40 40 00 C0 = add ax,iw, six times inc ax, add al,al
	fninit
	xor	ebx,ebx
	mov	cx,40
l2:	call	values
	fbld	tword [bcd]
	xor	ax,ax
	fbstp	tword [d1]
	align	16,nop
d1:	db	05h
	dw	1234h
	times 6 db 40h
	db	0,0C0h
	times 5 nop
	add	bx,ax
	dec	cx
	jnz	near l2
	call	result
	int	20h

values:	mov	ax,cx
	imul	ax,ax,77
	and	ax,1FFFh
	or	ax,2000h		; as a REAL4 a normal number
	mov	word [val],0c381h	; 81 C3 iw: add bx,iw
	mov	[val+2],ax
	mov	dword [val+4],90909090h
	mov	dword [val+8],90909090h
	mov	al,cl			; two BCD digits
	aam
	shl	ah,4
	or	al,ah
	mov	[bcd+1],al
	mov	al,cl
	and	ax,3			; precision and rounding, all exceptions masked
	shl	ax,10
	or	ax,37fh
	mov	[cwval],ax
	ret
status:	mov	al,cl			; the top of the stack and C0-C3 change
	test	al,1
	jz	.a
	fincstp
.a:	test	al,2
	jz	.b
	fdecstp
	ftst
.b:	ret
result:	fnstsw	[sw]
	mov	word [cwval],37fh
	fldcw	[cwval]
	call	hex
	mov	dl,' '
	mov	ah,2
	int	21h
	mov	bx,[sw]
	call	hex
	mov	dl,13
	int	21h
	mov	dl,10
	int	21h
	ret
hex:	mov	cx,4
.n:	rol	bx,4
	mov	al,bl
	and	al,15
	add	al,'0'
	cmp	al,'9'
	jbe	.o
	add	al,7
.o:	mov	dl,al
	mov	ah,2
	int	21h
	loop	.n
	ret
	align	16
val:	times 16 db 0
bcd:	db	05h,0,12h
	times 6 db 40h
	db	0
cwval:	dw	0
sw:	dw	0
lab:	dw	0
