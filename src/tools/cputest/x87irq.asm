; x87 exceptions that are not masked, without CR0.NE: the CPU stops at the next x87 instruction that waits until IRQ 13
; comes (INT 75h). The handler reads the status word, writes to port F0h, from where on the CPU ignores the exception,
; runs FNOP, and FNCLEX in the first pass; in the second one (number + 80h) the program does that itself. Each line has
; the number of the case, how many interrupts came, the return address of the first one (offset from the instruction that
; waits), the status word there and the status word after the case. No case has FNSTSW or another instruction that does
; not wait right after the exception: a Pentium MMX takes the interrupt before it, a Zen 4 does not.
	org 100h
	cpu 386
	bits 16
%macro T 3			; what raises it, what runs before the one that waits, the one that waits
	call	prepare
	%1
	%2
%%a:	%3
	mov	bx,%%a
	call	show
	inc	byte [num]
%endmacro

	cld
	mov	eax,cr0
	mov	[oldcr0],eax
	and	al,0D1h		; NE, TS, EM and MP off
	mov	cr0,eax
	push	es
	xor	ax,ax
	mov	es,ax
	cli
	mov	eax,[es:75h*4]
	mov	[oldint],eax
	mov	word [es:75h*4],handler
	mov	[es:75h*4+2],cs
	sti
	pop	es
	in	al,21h
	mov	[oldmask],al
	and	al,0FBh
	out	21h,al
	in	al,0A1h
	mov	[oldmask+1],al
	and	al,0DFh
	out	0A1h,al
	call	tests
	mov	byte [num],80h
	call	tests
	mov	al,[oldmask+1]
	out	0A1h,al
	mov	al,[oldmask]
	out	21h,al
	push	es
	xor	ax,ax
	mov	es,ax
	mov	eax,[oldint]
	cli
	mov	[es:75h*4],eax
	sti
	pop	es
	fninit
	mov	eax,[oldcr0]
	mov	cr0,eax
	mov	ax,4C00h
	int	21h

tests:
	T {fdiv st1,st0},nop,fwait
	T {fdiv st1,st0},nop,fnop
	T {fdiv st1,st0},nop,fld1
	T {fdiv st1,st0},nop,{fldcw [cwall]}
	T {fdiv st1,st0},nop,{fstp st1}
	T {fdivp st1,st0},nop,fwait
	T {fdivp st1,st0},{jmp short $+2},fwait
	T {fdiv dword [zero]},nop,fwait
	T {fsqrt},nop,fwait
	T {fistp word [temp]},nop,fwait
	T {fstp dword [temp]},nop,fwait
	T {fmul st1,st0},nop,fwait
	T {faddp st1,st0},nop,fwait
	T {call pend},{fldcw [cwnone]},fwait
	T {call pend},{fldcw [cwnone]},{fldcw [cwall]}
	T {call pend},{fldenv [envun]},fwait
	T {call pend},{fldenv [envun]},{fldenv [envok]}
	ret

; a zero divide that is masked, for the cases that unmask it later
pend:	fldcw	[cwall]
	fdiv	st1,st0
	ret

; ST0 = 0, ST1 = 1, or what the case needs
prepare:
	mov	word [count],0
	mov	word [first],0
	mov	word [first+2],0
	fninit
	mov	al,[num]
	and	al,7Fh
	cmp	al,8
	je	.neg
	cmp	al,9
	je	.big
	cmp	al,10
	je	.big
	cmp	al,11
	je	.max
	cmp	al,12
	je	.nan
	fld1
	fldz
	jmp	short .cw
.neg:	fld1
	fchs
	jmp	short .cw
.big:	fld	tword [huge]
	jmp	short .cw
.max:	fld	tword [huge]
	fld	st0
	jmp	short .cw
.nan:	fld	tword [snan]
	fld1
.cw:	fldcw	[cwnone]
	ret

handler:
	push	ax
	push	bp
	mov	bp,sp
	cmp	word [cs:count],0
	jne	.next
	mov	ax,[bp+4]
	mov	[cs:first],ax
	fnstsw	[cs:first+2]
.next:	inc	word [cs:count]
	out	0F0h,al
	mov	al,20h
	out	0A0h,al
	out	20h,al
	fnop			; ignored now
	test	byte [cs:num],80h
	jnz	.done
	fnclex
.done:	pop	bp
	pop	ax
	iret

show:
	fnstsw	[last]
	fnclex
	mov	al,[num]
	call	hex8
	mov	al,' '
	call	putc
	mov	ax,[count]
	call	hex16
	mov	al,' '
	call	putc
	mov	ax,[first]
	sub	ax,bx
	call	hex16
	mov	al,' '
	call	putc
	mov	ax,[first+2]
	call	hex16
	mov	al,' '
	call	putc
	mov	ax,[last]
	call	hex16
	mov	al,13
	call	putc
	mov	al,10
	jmp	short putc
hex16:	push	ax
	mov	al,ah
	call	hex8
	pop	ax
hex8:	push	ax
	shr	al,4
	call	.digit
	pop	ax
	and	al,15
.digit:	add	al,'0'
	cmp	al,'9'
	jbe	putc
	add	al,7
putc:	push	dx
	push	ax
	mov	dl,al
	mov	ah,2
	int	21h
	pop	ax
	pop	dx
	ret

	align	4
oldcr0:	dd	0
oldint:	dd	0
zero:	dd	0
envun:	dw	360h,3004h,0AFFh,0,0,0,0
envok:	dw	37Fh,3000h,0AFFh,0,0,0,0
temp:	dd	0
count:	dw	0
first:	dw	0,0
last:	dw	0
cwnone:	dw	360h
cwall:	dw	37Fh
oldmask: db	0,0
num:	db	0
huge:	dw	0,0,0,8000h,7000h
snan:	dw	1,0,0,8000h,7FFFh
