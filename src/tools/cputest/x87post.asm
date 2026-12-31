; The x87 exceptions that come after the calculation (overflow, underflow, precision) when they are not masked: a result in a
; register is stored, for overflow and underflow with another exponent, and the stack is popped. A store to memory is done
; for precision only, for the other two nothing changes. Each line has the number of the instruction, the control word, the
; status and tag words, the first three registers and the memory operand after it. CR0.NE is set, and the
; exception goes to a handler (INT 10h in real mode), so that it does not matter whether it comes at the instruction or, as on
; the CPU, at the next one that waits. LONGU has many more cases in 64-bit code.
	org 100h
	cpu 586
	bits 16
%macro T 3		; ST(1), ST(0), instruction
	mov	si,%%i
	mov	di,%1
	mov	bx,%2
	call	case
	jmp	%%e
%%i:	%3
	ret
%%e:	inc	byte [num]
%endmacro

	cld
	mov	eax,cr0
	mov	[oldcr0],eax
	or	al,20h
	mov	cr0,eax
	mov	si,words
.w:	lodsw
	test	ax,ax
	jz	.x
	mov	[cwval],ax
	push	si
	mov	byte [num],0
	call	tests
	pop	si
	jmp	.w
.x:	fninit
	mov	eax,[oldcr0]
	mov	cr0,eax
	mov	ax,4C00h
	int	21h

tests:
	T	big,big,{fmulp st1,st0}
	T	big,big,{fmul st0,st1}
	T	small,small,{fmulp st1,st0}
	T	small,third,{fmulp st1,st0}
	T	small,three,{fdivp st1,st0}
	T	big,small,{fdivp st1,st0}
	T	one,three,{fdivp st1,st0}
	T	one,third,{faddp st1,st0}
	T	big,big,{faddp st1,st0}
	T	small2,small,{fsubp st1,st0}
	T	small2,small,{fsubrp st1,st0}
	T	one,third,{fsqrt}
	T	one,third,{frndint}
	T	thous,three,{fscale}
	T	mthous,three,{fscale}
	T	huge,three,{fscale}
	T	small,third,{fprem}
	T	denorm,three,{fxch}
	T	inf,denorm,{fprem}
	T	one,third,{fsin}
	T	one,small,{fsin}
	T	one,third,{fptan}
	T	one,third,{f2xm1}
	T	one,third,{fpatan}
	T	small,three,{fyl2x}
	T	big,third,{fyl2xp1}
	T	one,big,{fst dword [mem]}
	T	one,big,{fstp dword [mem]}
	T	one,big,{fstp qword [mem]}
	T	one,small,{fstp dword [mem]}
	T	one,small,{fstp qword [mem]}
	T	one,fdenorm,{fstp dword [mem]}	; exact, but too small for a normal number
	T	one,third,{fst dword [mem]}
	T	one,third,{fstp dword [mem]}
	T	one,third,{fstp qword [mem]}
	T	one,big,{fstp tword [mem]}
	T	one,third,{fistp word [mem]}
	T	one,third,{fistp dword [mem]}
	T	one,third,{fistp qword [mem]}
	T	one,third,{fbstp [mem]}
	ret

case:
	mov	dword [mem],0AAAAAAAAh
	mov	dword [mem+4],0AAAAAAAAh
	mov	word [mem+8],0AAAAh
	fninit
	fld	tword [three]
	fld	tword [di]
	fld	tword [bx]
	fnclex
	fldcw	[cwval]
	xor	ax,ax
	mov	es,ax
	mov	eax,[es:40h]
	mov	[old10],eax
	mov	[savesp],sp
	cli
	mov	word [es:40h],handler
	mov	[es:42h],cs
	call	si
	fwait
handler:
	mov	sp,[savesp]
	o32 fnsave [state]
	mov	eax,[old10]
	mov	[es:40h],eax
	sti
	mov	al,[num]
	call	hex2
	mov	si,cwval
	mov	cx,2
	call	field
	mov	si,state+4
	mov	cx,2
	call	field
	mov	si,state+8
	mov	cx,2
	call	field
	mov	si,state+28
	mov	bx,3
.r:	mov	cx,10
	call	field
	add	si,10
	dec	bx
	jnz	.r
	mov	si,mem
	mov	cx,10
	call	field
	mov	al,13
	call	putc
	mov	al,10
	jmp	putc

field:	mov	al,' '				; CX bytes at SI
	call	putc
	push	bx
	mov	bx,cx
.b:	mov	al,[si+bx-1]
	call	hex2
	dec	bx
	jnz	.b
	pop	bx
	ret
hex2:	push	ax
	shr	al,4
	call	hex1
	pop	ax
	and	al,15
hex1:	add	al,'0'
	cmp	al,'9'
	jbe	putc
	add	al,7
putc:	push	dx
	mov	dl,al
	mov	ah,2
	int	21h
	pop	dx
	ret

words	dw	37Fh,36Fh,377h,35Fh,357h,347h,247h,0F47h,0
	align	4
big	dq	0C000000000000001h
	dw	7FFEh-20
small	dq	0D000000000000003h
	dw	5
small2	dq	0D000000000000001h
	dw	5
denorm	dq	0123456789ABCDEFh
	dw	0
fdenorm	dq	0A000000000000000h
	dw	3FFFh-140
inf	dq	8000000000000000h
	dw	7FFFh
huge	dq	8000000000000000h
	dw	3FFFh+20
thous	dq	8000000000000000h
	dw	3FFFh+14
mthous	dq	8000000000000000h
	dw	3FFFh+14+8000h
one	dq	8000000000000000h
	dw	3FFFh
three	dq	0C000000000000000h
	dw	4000h
third	dq	0AAAAAAAAAAAAAAABh
	dw	3FFDh
cwval	dw	0
num	db	0
	align	4
oldcr0	dd	0
old10	dd	0
savesp	dw	0,0
mem	times 16 db 0
state	times 112 db 0
