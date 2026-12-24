; pictest.asm: the interrupt mask register of the PIC (port 21h), with the timer interrupt (IRQ 0).
; nasm -f bin -o pictest.com pictest.asm          needs a Pentium (RDTSC). See README.md.
	org	100h
	bits	16
	cpu	586
start:	cld
	mov	ax,3508h
	int	21h
	mov	[old],bx
	mov	[old+2],es
	push	cs
	pop	es
	mov	dx,isr
	mov	ax,2508h
	int	21h
	in	al,21h
	mov	[imr],al
; time stamp counter ticks per timer interrupt (54925 us)
	call	tick
	mov	esi,eax
	mov	cx,8
.c:	call	tick
	loop	.c
	sub	eax,esi
	shr	eax,3
	mov	[pertick],eax
; 1. masked: no interrupt for 4 timer periods, without any port access meanwhile
	cli
	call	maskit
	sti
	mov	eax,[count]
	mov	[tmp],eax
	mov	ecx,4
	call	spin
	mov	eax,[count]
	sub	eax,[tmp]
	mov	dx,m1
	call	line
; 2. port 21h reads back what was written
	in	al,21h
	movzx	eax,al
	mov	bl,[imr]
	or	bl,1
	movzx	ebx,bl
	sub	eax,ebx
	mov	dx,m2
	call	line
; 3. the time from unmasking a waiting IRQ 0 to its handler: 40 times, the longest
	call	unmaskit
	xor	edi,edi		; longest
	xor	ebp,ebp		; sum
	mov	word [n],40
.l:	call	tick
	call	maskit
	mov	ecx,1
	call	spin		; a period: IRQ 0 is requested and waits
	mov	eax,[count]
	mov	[tmp],eax
	rdtsc
	mov	esi,eax
	call	unmaskit
.w:	mov	eax,[count]	; no port access until the handler has run
	cmp	eax,[tmp]
	je	.w
	mov	eax,[when]
	sub	eax,esi
	add	ebp,eax
	cmp	eax,edi
	jbe	.s
	mov	edi,eax
.s:	dec	word [n]
	jnz	.l
	mov	eax,edi
	call	tous
	mov	dx,m3
	call	line
	mov	eax,ebp
	xor	edx,edx
	mov	ebx,40
	div	ebx
	call	tous
	mov	dx,m4
	call	line
; 4. as 3, but the IRQ is requested only shortly before the mask is cleared
	xor	edi,edi
	mov	word [n],40
.l2:	call	tick
	call	maskit
	mov	al,0Ah		; OCW3: port 20h reads the request register
	out	20h,al
.r:	in	al,20h
	test	al,1
	jz	.r
	mov	eax,[count]
	mov	[tmp],eax
	rdtsc
	mov	esi,eax
	call	unmaskit
.w2:	mov	eax,[count]
	cmp	eax,[tmp]
	je	.w2
	mov	eax,[when]
	sub	eax,esi
	cmp	eax,edi
	jbe	.s2
	mov	edi,eax
.s2:	dec	word [n]
	jnz	.l2
	mov	eax,edi
	call	tous
	mov	dx,m5
	call	line
; 5. mask register writes in 4 timer periods
	call	tick
	mov	ebx,eax
	mov	eax,[pertick]
	shl	eax,2
	add	ebx,eax
	xor	edi,edi
	mov	ah,[imr]
.o:	mov	al,ah
	or	al,80h
	out	21h,al
	mov	al,ah
	out	21h,al
	add	edi,2
	push	ax
	rdtsc
	sub	eax,ebx
	pop	ax
	js	.o
	mov	eax,edi
	mov	dx,m6
	call	line
; 6. work done in 8 timer periods with IRQ 0 let through, and masked and waiting all the time
	call	tick
	call	work
	mov	dx,m7
	call	line
	call	maskit
	call	work
	mov	dx,m8
	call	line
	call	unmaskit
	lds	dx,[old]
	mov	ax,2508h
	int	21h
	mov	ax,4C00h
	int	21h

isr:	push	eax
	push	edx
	rdtsc
	mov	[cs:when],eax
	inc	dword [cs:count]
	pop	edx
	pop	eax
	jmp	far [cs:old]
maskit:	mov	al,[imr]
	or	al,1
	out	21h,al
	ret
unmaskit:
	mov	al,[imr]
	out	21h,al
	ret
tick:	mov	eax,[count]	; wait for the next timer interrupt, EAX = its time
.t:	cmp	eax,[count]
	je	.t
	mov	eax,[when]
	ret
spin:	rdtsc			; ECX timer periods without port access
	mov	ebx,eax
	mov	eax,[pertick]
	mul	ecx
	add	ebx,eax
.p:	rdtsc
	sub	eax,ebx
	js	.p
	ret
work:	rdtsc			; EAX = loops / 1000 in 8 timer periods
	mov	ebx,eax
	mov	eax,[pertick]
	shl	eax,3
	add	ebx,eax
	xor	edi,edi
.k:	mov	ecx,1000
.i:	dec	ecx
	jnz	.i
	inc	edi
	rdtsc
	sub	eax,ebx
	js	.k
	mov	eax,edi
	ret
tous:	mov	ecx,54925	; EAX ticks to microseconds
	mul	ecx
	div	dword [pertick]
	ret
line:	push	eax		; print DX text, EAX decimal
	mov	ah,9
	int	21h
	pop	eax
	mov	ebx,10
	xor	cx,cx
.d:	xor	edx,edx
	div	ebx
	push	dx
	inc	cx
	test	eax,eax
	jnz	.d
.q:	pop	dx
	add	dl,'0'
	mov	ah,2
	int	21h
	loop	.q
	mov	dx,crlf
	mov	ah,9
	int	21h
	ret
m1	db	'interrupts while masked (0):            $'
m2	db	'mask read back, difference (0):         $'
m3	db	'unmasked after a period, longest, us:   $'
m4	db	'unmasked after a period, average, us:   $'
m5	db	'unmasked right after request, max, us:  $'
m6	db	'mask writes in 220 ms:                  $'
m7	db	'work in 440 ms, IRQ 0 let through:      $'
m8	db	'work in 440 ms, IRQ 0 masked, waiting:  $'
crlf	db	13,10,'$'
	align	4
count	dd	0
when	dd	0
old	dd	0
pertick	dd	1
tmp	dd	0
n	dw	0
imr	db	0
