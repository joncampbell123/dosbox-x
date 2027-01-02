; Test of edge and level triggered interrupts for DOS: the edge/level control registers (ELCR, ports 4D0h/4D1h) and
; the interrupt of a PCI card that holds its line. Needs [audiopci] type=es1371, irq=10 or 11 (8-15 only).
; nasm -f bin -o ELCRTEST.COM elcrtest.asm
; Prints a line for each check, errorlevel 1 if one fails.
	cpu 386
	org 100h

	mov	ax,0b102h		; PCI BIOS: find the ES1371
	mov	cx,1371h
	mov	dx,1274h
	xor	si,si
	int	1ah
	mov	dx,m_nocard
	jc	fatal
	mov	ax,0b109h		; BAR 0
	mov	di,10h
	int	1ah
	and	cx,0fff0h
	mov	[iobase],cx
	mov	ax,0b108h		; interrupt line
	mov	di,3ch
	int	1ah
	mov	[irq],cl
	sub	cl,8
	mov	dx,m_irq
	jc	fatal
	mov	al,1
	shl	al,cl
	mov	[bit],al

	mov	dx,4d1h			; the BIOS sets PCI interrupts to level
	in	al,dx
	mov	[bios],al
	test	al,[bit]
	setnz	al
	mov	si,m_bios
	call	report

	mov	dx,4d0h			; IRQ 0, 1, 2, 8 and 13 are always edge triggered
	in	al,dx
	push	ax
	mov	al,0ffh
	out	dx,al
	in	al,dx
	cmp	al,0f8h
	sete	bl
	pop	ax
	out	dx,al
	inc	dx
	mov	al,0ffh
	cli
	out	dx,al
	in	al,dx
	cmp	al,0deh
	mov	al,[bios]
	out	dx,al
	sti
	sete	al
	and	al,bl
	mov	si,m_fixed
	call	report

	mov	bl,[irq]		; hook the interrupt
	add	bl,70h-8
	mov	al,bl
	mov	ah,35h
	int	21h
	mov	[old],bx
	mov	[old+2],es
	push	ds
	pop	es
	mov	al,[irq]
	add	al,70h-8
	mov	ah,25h
	mov	dx,isr
	int	21h
	in	al,0a1h
	mov	[mask],al
	mov	ah,[bit]
	not	ah
	and	al,ah
	out	0a1h,al

	mov	dx,[iobase]		; UART on, its transmitter interrupt is on until port 9 turns it off
	in	al,dx
	mov	[ctrl],al
	or	al,8
	out	dx,al

	mov	al,[bit]		; level: the held line interrupts again after each EOI
	mov	cx,4
	call	run
	cmp	word [count],4
	sete	al
	mov	si,m_level
	call	report

	mov	al,0			; edge: once
	mov	cx,4
	call	run
	cmp	word [count],1
	sete	al
	mov	si,m_edge
	call	report

	mov	al,[bit]		; level, line released before the EOI: once
	mov	cx,1
	call	run
	cmp	word [count],1
	sete	al
	mov	si,m_once
	call	report

	mov	byte [defer],1		; the handler masks the interrupt and leaves the line held, as Windows NT does
	mov	word [count],0		; with one that comes too early. It has to come again when unmasked.
	mov	word [left],1
	call	uarton
	call	pause
	mov	ax,[count]
	mov	[first],ax
	mov	byte [defer],0
	in	al,0a1h
	mov	ah,[bit]
	not	ah
	and	al,ah
	out	0a1h,al
	call	pause
	cmp	word [first],1
	sete	bl
	cmp	word [count],2
	sete	al
	and	al,bl
	mov	si,m_defer
	call	report

	cli				; restore
	mov	al,[mask]
	out	0a1h,al
	mov	dx,[iobase]
	mov	al,[ctrl]
	out	dx,al
	mov	dx,4d1h
	mov	al,[bios]
	out	dx,al
	sti
	mov	al,[irq]
	add	al,70h-8
	mov	ah,25h
	push	ds
	lds	dx,[old]
	int	21h
	pop	ds
	mov	al,[failed]
	mov	ah,4ch
	int	21h

fatal:	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h

; interrupts with the ELCR bit AL, the handler releases the line at the CXth
run:	cli
	mov	ah,[bit]
	not	ah
	and	ah,[bios]
	or	al,ah
	mov	dx,4d1h
	out	dx,al
	mov	word [count],0
	mov	[left],cx
	call	uarton
	call	pause
	cli
	call	uartoff
	sti
	ret

pause:	sti
	push	es
	push	40h
	pop	es
	mov	bx,[es:6ch]
	add	bx,3
.w:	cmp	bx,[es:6ch]
	jns	.w
	pop	es
	ret

uarton:	mov	al,20h
	jmp	short uart
uartoff:
	mov	al,0
uart:	mov	dx,[iobase]
	add	dx,9
	out	dx,al
	ret

isr:	push	ax
	push	dx
	push	ds
	push	cs
	pop	ds
	inc	word [count]
	cmp	byte [defer],0
	je	.now
	in	al,0a1h
	or	al,[bit]
	out	0a1h,al
	jmp	.eoi
.now:	dec	word [left]
	jg	.eoi
	call	uartoff
.eoi:	mov	al,20h
	out	0a0h,al
	out	20h,al
	pop	ds
	pop	dx
	pop	ax
	iret

; AL=1 pass, SI=text
report:	mov	dx,m_pass
	test	al,al
	jnz	.p
	mov	dx,m_fail
	mov	byte [failed],1
.p:	mov	ah,9
	int	21h
	mov	dx,si
	mov	ah,9
	int	21h
	ret

m_nocard: db	'No ES1371',13,10,'$'
m_irq:	db	'IRQ below 8',13,10,'$'
m_pass:	db	'PASS $'
m_fail:	db	'FAIL $'
m_bios:	db	'PCI interrupt set to level by the BIOS',13,10,'$'
m_fixed: db	'IRQ 0, 1, 2, 8, 13 always edge',13,10,'$'
m_level: db	'level: again after the EOI while the line is held',13,10,'$'
m_edge:	db	'edge: once',13,10,'$'
m_once:	db	'level: once if released before the EOI',13,10,'$'
m_defer: db	'level: masked by the handler, again when unmasked',13,10,'$'
failed:	db	0
defer:	db	0
bios:	db	0
irq:	db	0
bit:	db	0
mask:	db	0
ctrl:	db	0
	align	2
iobase:	dw	0
old:	dw	0,0
count:	dw	0
left:	dw	0
first:	dw	0
