; PCIBIOS.COM for pcibios.py: calls INT 1Ah with the registers of each line of the table, and prints AX, BX and the carry
; flag after it.
	org	100h
	cld
	mov	si,table
next:	mov	ax,[si]
	test	ax,ax
	jz	exit
	mov	cx,[si+2]
	mov	dx,[si+4]
	push	si
	xor	bx,bx
	xor	si,si		; index of the device, 0 is the first one
	mov	di,buffer	; for AX=B10Eh
	stc
	int	1Ah
	sbb	cx,cx
	neg	cx		; carry flag
	push	cx
	push	bx
	call	hex
	pop	ax
	call	hex
	pop	ax
	call	hex
	mov	dl,13
	mov	ah,2
	int	21h
	mov	dl,10
	int	21h
	pop	si
	add	si,6
	jmp	next
exit:	int	20h

hex:	mov	cx,4		; print AX and a space
.digit:	rol	ax,4
	push	ax
	and	al,15
	add	al,90h
	daa
	adc	al,40h
	daa
	mov	dl,al
	mov	ah,2
	int	21h
	pop	ax
	loop	.digit
	mov	dl,' '
	mov	ah,2
	int	21h
	ret

;		AX	CX (device)	DX (vendor)
table	dw	0B101h,	0,		0	; installation check
	dw	0B102h,	7110h,		8086h	; the PIIX4 bridge, device 6
	dw	0B102h,	1234h,		4321h	; no such device
	dw	0B102h,	0FFFFh,		0FFFFh	; what an empty slot has
	dw	0B102h,	1234h,		0FFFFh
	dw	0B106h,	0,		0	; special cycle
	dw	0B10Eh,	0,		0	; interrupt routing
	dw	0B10Fh,	0A0Ah,		0800h
	dw	0B17Fh,	0,		0	; no such function
	dw	0
buffer	dw	0
	dw	0,0
