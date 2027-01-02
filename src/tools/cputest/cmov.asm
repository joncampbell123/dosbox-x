; CMOVcc and CMPXCHG8B. CMOVcc: each condition with all 32 combinations of CF, PF, ZF, SF and OF,
; 16-bit and 32-bit, register and memory operand (one checksum per condition), directly after an
; instruction that sets the flags, and past the segment limit (#GP even if the condition is false).
; CMPXCHG8B: equal, low half differs, high half differs, from all flags clear and all set, 16-bit and
; 32-bit operand size and address, LOCK, the register form and other /n (#UD), past the segment limit.
; nasm -f bin -o CMOV.COM cmov.asm. Plain DOS, 486 or later. "UD" for a missing instruction.
	org 100h
	cpu 686
	cld
	xor	ax,ax
	mov	es,ax
	cli
	mov	word [es:6*4],h6
	mov	[es:6*4+2],cs
	mov	eax,[es:13*4]
	mov	[old13],eax
	mov	word [es:13*4],h13
	mov	[es:13*4+2],cs
	sti
	push	cs
	pop	es

; the conditions
	xor	bp,bp			; condition
cond:	mov	al,40h
	add	ax,bp
	mov	[c1+1],al
	mov	[c2+2],al
	mov	[c3+1],al
	mov	[c4+2],al
	mov	[c5+1],al
	mov	[c6+2],al
	mov	byte [vec],0
	mov	word [resume],bad1
	xor	edi,edi			; checksum
	xor	si,si			; flags, 5 bits
fl:	mov	bx,si			; to CF 0, PF 2, ZF 6, SF 7, OF 11
	mov	ax,2
	shr	bx,1
	jnc	$+5
	or	ax,1
	shr	bx,1
	jnc	$+5
	or	ax,4
	shr	bx,1
	jnc	$+5
	or	ax,40h
	shr	bx,1
	jnc	$+5
	or	ax,80h
	shr	bx,1
	jnc	$+5
	or	ax,800h
	mov	[flg],ax
	mov	eax,11112222h
	mov	ecx,0AAAABBBBh
	push	word [flg]
	popf
c1:	db	0Fh,40h,0C1h		; cmovcc ax,cx
	call	fold
	push	word [flg]
	popf
c2:	db	66h,0Fh,40h,0C1h	; cmovcc eax,ecx
	call	fold
	mov	eax,33334444h
	push	word [flg]
	popf
c3:	db	0Fh,40h,06h		; cmovcc ax,[val]
	dw	val
	call	fold
	push	word [flg]
	popf
c4:	db	66h,0Fh,40h,06h		; cmovcc eax,[val]
	dw	val
	call	fold
	mov	eax,55556666h		; after CMP, INC and SHL
	mov	bx,si
	cmp	bl,10h
c5:	db	0Fh,40h,0C1h
	call	fold
	mov	eax,77778888h
	shl	bl,4
c6:	db	66h,0Fh,40h,0C1h
	call	fold
	inc	si
	cmp	si,32
	jb	fl
bad1:	mov	eax,edi
	call	result
	inc	bp
	cmp	bp,16
	jb	cond

; past the limit, condition true and false
	mov	eax,11112222h
	mov	bx,0FFFFh
	mov	word [resume],.r1
	xor	cx,cx			; ZF
	cmovz	ax,[bx]
.r1:	call	result
	mov	eax,11112222h
	mov	word [resume],.r2
	xor	cx,cx
	cmovnz	ax,[bx]
.r2:	call	result
	mov	bx,0FFFDh
	mov	word [resume],.r3
	xor	cx,cx
	cmovnz	eax,[bx]
.r3:	call	result

; CMPXCHG8B
	mov	bp,0			; bit 0: flags, bits 1-2: comparison, bits 3-4: form
cx8:	mov	dword [m64],89ABCDEFh
	mov	dword [m64+4],01234567h
	mov	eax,89ABCDEFh
	mov	edx,01234567h
	test	bp,2
	jz	.e1
	xor	eax,00010000h
.e1:	test	bp,4
	jz	.e2
	xor	edx,80000000h
.e2:	mov	ebx,0BBBBBBBBh
	mov	ecx,0CCCCCCCCh
	mov	word [resume],.done
	push	word 0002h
	popf
	test	bp,1
	jz	.f
	push	word 08D7h
	popf
.f:	jmp	near .sel
.go0:	cmpxchg8b [m64]
	jmp	near .done
.go1:	db	66h
	cmpxchg8b [m64]
	jmp	near .done
.go2:	mov	esi,m64
	lock cmpxchg8b [esi]
	jmp	near .done
.go3:	cmpxchg8b [cs:m64]
	jmp	near .done
.sel:	pushf				; keep the flags
	mov	si,bp
	shr	si,3
	shl	si,1
	mov	si,[.tab+si]
	mov	[.to],si
	popf
	jmp	[.to]
.tab:	dw	.go0,.go1,.go2,.go3
.to:	dw	0
.done:	pushf
	pop	word [flg]
	and	word [flg],08D5h
	call	hex
	mov	eax,edx
	call	hex
	mov	eax,[m64]
	call	hex
	mov	eax,[m64+4]
	call	hex
	movzx	eax,word [flg]
	call	result
	inc	bp
	cmp	bp,32
	jb	cx8

; invalid forms and the limit
	mov	word [resume],.u1
	db	0Fh,0C7h,0C9h		; cmpxchg8b ecx
	xor	eax,eax
.u1:	call	result
	mov	word [resume],.u2
	db	0Fh,0C7h,06h		; /0
	dw	m64
.u2:	call	result
	mov	word [resume],.u3
	db	0Fh,0C7h,16h		; /2
	dw	m64
.u3:	call	result
	xor	eax,eax
	xor	edx,edx
	mov	bx,0FFF9h
	mov	word [resume],.u4
	cmpxchg8b [bx]
.u4:	xor	eax,eax
	call	result

	xor	ax,ax
	mov	es,ax
	mov	eax,[old13]
	mov	[es:13*4],eax
	mov	ax,4c00h
	int	21h

fold:	pushfd				; the flags must not change
	rol	edi,5
	add	edi,eax
	pop	edx
	and	edx,8D5h
	rol	edi,3
	xor	edi,edx
	ret

; EAX, or the exception if there was one, and a line feed
result:	cmp	byte [vec],0
	je	.n
	mov	dx,ud
	cmp	byte [vec],6
	je	.p
	mov	dx,gp
.p:	mov	ah,9
	int	21h
	mov	byte [vec],0
	jmp	.nl
.n:	call	hex
.nl:	mov	dx,crlf
	mov	ah,9
	int	21h
	ret

hex:	pushad
	mov	cx,8
.d:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	mov	ah,2
	int	21h
	pop	eax
	loop	.d
	mov	dl,' '
	mov	ah,2
	int	21h
	popad
	ret

h6:	mov	byte [cs:vec],6
	jmp	h
h13:	mov	byte [cs:vec],13
h:	push	bp
	mov	bp,sp
	push	word [cs:resume]
	pop	word [bp+2]
	pop	bp
	iret

ud:	db	'UD$'
gp:	db	'GP$'
crlf:	db	13,10,'$'
vec:	db	0
	align	4
old13:	dd	0
resume:	dw	0
flg:	dw	0
val:	dd	0DEADBEEFh
	align	8
m64:	dq	0
