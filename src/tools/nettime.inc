; "tick reg" for the network test programs: the timer tick counter (18.2 Hz) in a 16-bit register, on an IBM PC and on
; PC-98, which has no such counter in the BIOS data area. All other registers and the flags are kept.
; Include it at the start of the program, after ORG: the macro has to be defined before it is used.
%macro	tick 1
%ifidni %1,ax
	call	tick_ax
%else
	push	ax
	call	tick_ax
	mov	%1,ax
	pop	ax
%endif
%endmacro

	jmp	tick_end

tick_ax:pushf
	push	es
	push	word 0ffffh
	pop	es
	cmp	word [es:3],0fd80h	; segment of the reset vector: PC-98
	je	.pc98
	push	word 40h
	pop	es
	mov	ax,[es:6ch]
	pop	es
	popf
	ret
.pc98:	pushad				; from the time of DOS, 1/100 s * 2 / 11
	mov	ah,2ch
	int	21h
	cli				; a receive routine may change the upper half of 32-bit registers
	movzx	eax,ch
	imul	eax,60
	movzx	ebx,cl
	add	eax,ebx
	imul	eax,60
	movzx	ebx,dh
	add	eax,ebx
	imul	eax,100
	movzx	ebx,dl
	add	eax,ebx
	add	eax,eax
	xor	edx,edx
	mov	ebx,11
	div	ebx
	push	bp
	mov	bp,sp
	mov	[bp+2+28],ax		; AX of PUSHAD
	pop	bp
	popad
	pop	es
	popf
	ret
tick_end:
