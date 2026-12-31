; An x87 exception that is not masked comes at the next x87 or MMX instruction that waits for it, not at the instruction
; that has it: FNINIT, FNCLEX, FNSTSW, FNSTCW, FNSTENV and FNSAVE run before it. Each case makes a zero divide exception
; pending, runs an instruction and then FWAIT, in one block and then with a jump in between; the third time the exception
; becomes pending by FLDCW. Each line has the number of the case, where the exception came (offset from the instruction, FFFF:
; not at all), AX, the memory operand, the control, status and tag words, the offset of the last x87 instruction from the
; tested one and the opcode. First in real mode with
; CR0.NE set, so INT 10h, then in 16-bit protected mode (number + 80h, the last column is CS). The MMX cases are only there
; if the CPU has MMX.
	org 100h
	cpu 586
	bits 16
%macro PENDING 0
	call	prepare
	fldcw	[cwzero]
	fdiv	st1,st0
%endmacro
%macro T 1
	PENDING
%%a:	%1
	fwait
	mov	bx,%%a
	call	show
	PENDING
	jmp	short %%b
%%b:	%1
	fwait
	mov	bx,%%b
	call	show
	call	prepare
	fdiv	st1,st0
	fldcw	[cwzero]
%%c:	%1
	fwait
	mov	bx,%%c
	call	show
	inc	byte [num]
%endmacro

	cld
	mov	eax,cr0
	mov	[oldcr0],eax
	or	al,20h
	mov	cr0,eax
	xor	eax,eax
	mov	ax,cs
	shl	eax,4
	or	[gdt+8+2],eax
	or	[gdt+16+2],eax
	add	[gdtr+2],eax
	add	[idtr+2],eax
	mov	word [idt+16*8],handler
	call	tests
	mov	byte [num],80h
	cli
	mov	ax,cs
	mov	[back+3],ax
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:.pm
.pm:	mov	ax,16
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	call	tests
	mov	eax,cr0
	and	al,0FEh
	mov	cr0,eax
back:	jmp	0:.real
.real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	lidt	[realidtr]
	mov	eax,[oldcr0]
	mov	cr0,eax
	sti
	mov	si,buffer
.o:	cmp	si,[bufpos]
	jae	.x
	lodsb
	mov	dl,al
	mov	ah,2
	int	21h
	jmp	.o
.x:	mov	ax,4C00h
	int	21h

tests:
	T	nop
	T	fwait
	T	{fld1}
	T	{fld dword [mem]}
	T	{fstp dword [mem]}
	T	{fstp tword [mem]}
	T	{fistp word [mem]}
	T	{faddp st1,st0}
	T	{fmul qword [mem]}
	T	{fiadd word [mem]}
	T	{fxch}
	T	{fnop}
	T	{fincstp}
	T	{ffree st0}
	T	{fcom st1}
	T	{fsqrt}
	T	{fbstp [mem]}
	T	{fldcw [cwzero]}
	T	{fldcw [cwall]}
	T	{fldenv [env0]}
	T	{frstor [env0]}
	T	{fnstcw [mem]}
	T	{fnstsw [mem]}
	T	{fnstsw ax}
	T	{fnstenv [scratch]}
	T	{fnsave [scratch]}
	T	{fnclex}
	T	{fninit}
	T	{db 0DBh,0E0h}		; FNENI
	T	{db 0DBh,0E1h}		; FNDISI
	pushfd				; CPUID and MMX?
	pop	eax
	mov	ebx,eax
	xor	eax,200000h
	push	eax
	popfd
	pushfd
	pop	eax
	xor	eax,ebx
	test	eax,200000h
	jz	near .end
	mov	eax,1
	cpuid
	test	edx,800000h
	jz	near .end
	T	{movd mm0,[mem]}
	T	{movq mm0,[mem]}
	T	{movq [mem],mm1}
	T	{movd [mem],mm1}
	T	{movq mm1,mm0}
	T	{paddb mm0,mm1}
	T	{punpcklbw mm0,mm1}
	T	{psllw mm0,1}
	T	{pmaddwd mm0,mm1}
	T	{pcmpeqb mm0,mm1}
	T	{pxor mm0,[mem]}
	T	{emms}
.end:	fninit
	ret

prepare:
	test	byte [num],80h
	jnz	.pm
	xor	ax,ax
	mov	es,ax
	cli
	mov	eax,[es:40h]
	mov	[old10],eax
	mov	word [es:40h],handler
	mov	[es:42h],cs
.pm:
	mov	dword [mem],3F800000h
	mov	dword [mem+4],3FF00000h
	mov	word [mem+8],3FFFh
	mov	word [ipval],0FFFFh
	fninit
	fnsave	[env0]
	fld1
	fldz
	mov	ax,5555h
	ret

handler:					; runs the rest of the case with what it waits for masked
	mov	[axval],ax
	pop	word [ipval]
	add	sp,4
	call	restore
	mov	ax,[axval]
	fnstenv	[env]
	jmp	short show.out

restore:
	test	byte [num],80h
	jnz	.pm
	push	eax
	xor	ax,ax
	mov	es,ax
	mov	eax,[old10]
	mov	[es:40h],eax
	pop	eax
	sti
.pm:	ret

show:	mov	[axval],ax
	mov	[bxval],bx
	call	restore
	fnstenv	[env]
	mov	word [retval],0
	jmp	short .line
.out:	mov	word [retval],1			; from the handler: find the case, it is before the address of the exception
	mov	bx,[ipval]
	dec	bx
.f:	inc	bx				; the MOV BX,imm and CALL show after the FWAIT
	cmp	byte [bx],0BBh
	jne	.f
	cmp	byte [bx+3],0E8h
	jne	.f
	mov	ax,[bx+4]
	add	ax,bx
	add	ax,6
	cmp	ax,show
	jne	.f
	lea	ax,[bx+6]
	mov	[retval],ax
	mov	ax,[bx+1]
	mov	[bxval],ax
.line:
	mov	al,[num]
	call	hex2
	mov	ax,[ipval]
	cmp	ax,0FFFFh
	je	.none
	sub	ax,[bxval]
.none:	call	hex4
	mov	ax,[axval]
	call	hex4
	mov	ax,[mem+2]
	call	hex4
	mov	ax,[mem]
	call	hex4
	mov	ax,[env]
	call	hex4
	mov	ax,[env+2]
	call	hex4
	mov	ax,[env+4]
	call	hex4
	mov	ax,[env+6]			; linear address in real mode
	test	ax,ax
	jz	.no
	sub	ax,[bxval]
	test	byte [num],80h			; an offset in protected mode
	jnz	.no
	mov	dx,cs
	shl	dx,4
	sub	ax,dx
.no:	call	hex4
	mov	ax,[env+8]
	and	ax,7FFh
	call	hex4
	mov	al,13
	call	putc
	mov	al,10
	call	putc
	fninit
	cmp	word [retval],0
	je	.ret
	jmp	word [retval]
.ret:	ret

hex4:	push	ax
	mov	al,' '
	call	putc
	pop	ax
	push	ax
	mov	al,ah
	call	hex2
	pop	ax
hex2:	push	ax
	shr	al,4
	call	hex1
	pop	ax
	and	al,15
hex1:	add	al,'0'
	cmp	al,'9'
	jbe	putc
	add	al,7
putc:	push	bx
	mov	bx,[bufpos]
	mov	[bx],al
	inc	word [bufpos]
	pop	bx
	ret

	align	8
gdt	dq	0
	dq	00009A000000FFFFh
	dq	000092000000FFFFh
gdtr	dw	23
	dd	gdt
idtr	dw	17*8-1
	dd	idt
realidtr dw	3FFh
	dd	0
idt	times 16 dq 0
	dw	0,8,8600h,0			; 16-bit interrupt gate
bufpos	dw	buffer
	align	4
oldcr0	dd	0
old10	dd	0
cwzero	dw	37Bh
cwall	dw	37Fh
num	db	0
	align	4
axval	dw	0
bxval	dw	0
ipval	dw	0
retval	dw	0
mem	times 16 db 0
env	times 28 db 0
env0	times 112 db 0
scratch	times 112 db 0
buffer:
