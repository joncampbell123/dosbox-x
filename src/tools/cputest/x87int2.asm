; The INT 75h handler of the PC/AT BIOS: an x87 exception that is not masked, without CR0.NE, raises IRQ 13, and the BIOS
; writes to port F0h, ends the interrupt at both PICs and calls INT 2. The program hooks only INT 2. Each line has the
; number of the case, how many times INT 2 came, the return address of INT 75h (offset from the x87 instruction that
; waits), the status word in INT 2 and after the case, AX and the interrupts in service (slave PIC, master PIC) in INT 2,
; and AX after the case. In case 2 INT 2 leaves the exception pending. Case 3 does not hook INT 2, the exception is ignored.
	org 100h
	cpu 386
	bits 16
%macro T 0
	fninit
	mov	word [count],0
	mov	dword [first],0
	mov	dword [first+4],0
	fldcw	[cwnone]
	fld1
	fldz
	mov	ax,1234h
	fdiv	st1,st0
	nop
%%a:	fwait
	fnstsw	[last]
	mov	[lastax],ax
	fnclex
	mov	bx,%%a
	call	show
	inc	byte [num]
%endmacro

	cld
	mov	eax,cr0
	mov	[oldcr0],eax
	and	al,0D1h		; NE, TS, EM and MP off
	mov	cr0,eax
	call	hook
	T
	T
	T
	call	unhook
	T
	call	hook
	T
	call	unhook
	fninit
	mov	eax,[oldcr0]
	mov	cr0,eax
	mov	ax,4C00h
	int	21h

hook:	push	es
	push	0
	pop	es
	mov	eax,[es:2*4]
	mov	[oldint],eax
	mov	word [es:2*4],int2
	mov	[es:2*4+2],cs
	pop	es
	ret
unhook:	push	es
	push	0
	pop	es
	mov	eax,[oldint]
	mov	[es:2*4],eax
	pop	es
	ret

int2:	push	ax
	push	bp
	mov	bp,sp
	inc	word [cs:count]
	cmp	word [cs:count],1
	jne	.next
	mov	[cs:first+4],ax
	mov	ax,[bp+10]		; past the frame of INT 2
	mov	[cs:first],ax
	fnstsw	[cs:first+2]
	mov	al,0Bh
	out	0A0h,al
	in	al,0A0h
	and	al,20h
	mov	ah,al
	mov	al,0Bh
	out	20h,al
	in	al,20h
	and	al,4
	mov	[cs:first+6],ax
.next:	cmp	byte [cs:num],2
	je	.done
	fnclex
.done:	pop	bp
	pop	ax
	iret

show:	mov	al,[num]
	call	hex8
	mov	dx,[count]
	call	word16
	mov	dx,[first]
	test	dx,dx
	jz	.none
	sub	dx,bx
.none:	call	word16
	mov	dx,[first+2]
	call	word16
	mov	dx,[last]
	call	word16
	mov	dx,[first+4]
	call	word16
	mov	dx,[first+6]
	call	word16
	mov	dx,[lastax]
	call	word16
	mov	al,13
	call	putc
	mov	al,10
	jmp	short putc
word16:	mov	al,' '
	call	putc
	mov	al,dh
	call	hex8
	mov	al,dl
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
first:	dw	0,0,0,0
count:	dw	0
last:	dw	0
lastax:	dw	0
cwnone:	dw	360h
num:	db	0
