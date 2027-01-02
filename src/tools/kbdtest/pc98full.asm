; PC98FULL.COM: the PC-98 key buffer with all 16 keys in use. Assemble with: nasm -f bin -o PC98FULL.COM pc98full.asm
; Puts 16 keys into the buffer the way the BIOS does and reads them with INT 18h, for every place where the
; buffer can start, then empties a full buffer with INT 21h AX=0C00h and reads one with AH=08h.
; No key has to be pressed. A wait for a key is a failure as well.
	org	100h
	cpu	8086
	mov	ah,9
	mov	dx,m_int18
	int	21h
	mov	word [start],502h
each:	call	fill
	xor	si,si
.key:	mov	ah,1			; is a key waiting?
	int	18h
	cmp	bh,1
	jne	fail
	call	expect
	jne	fail
	xor	ah,ah			; read it
	int	18h
	call	expect
	jne	fail
	inc	si
	cmp	si,16
	jb	.key
	mov	ah,1
	xor	bh,bh
	int	18h
	or	bh,bh			; none left
	jnz	fail
	call	empty
	jne	fail
	add	word [start],2
	cmp	word [start],522h
	jb	each
	mov	ah,9
	mov	dx,m_read
	int	21h
	mov	word [start],508h
	call	fill
	xor	si,si
.dos:	mov	ah,8			; read the keys with DOS
	int	21h
	mov	bx,si
	add	bl,'a'
	cmp	al,bl
	jne	fail
	inc	si
	cmp	si,16
	jb	.dos
	call	empty
	jne	fail
	mov	ah,9
	mov	dx,m_flush
	int	21h
	call	fill
	mov	ax,0C00h		; empty the buffer
	int	21h
	call	empty
	jne	fail
	mov	dx,m_pass
	mov	al,0
	jmp	short done
fail:	mov	dx,m_fail
	mov	al,1
done:	push	ax
	mov	ah,9
	int	21h
	pop	ax
	mov	ah,4Ch
	int	21h

; 16 keys 'a' to 'p' from [start] on
fill:	push	es
	xor	ax,ax
	mov	es,ax
	cld
	cli
	mov	di,[start]
	mov	[es:524h],di
	mov	[es:526h],di
	mov	byte [es:528h],16
	mov	ax,1D61h
	mov	cx,16
.next:	stosw
	inc	ax
	cmp	di,522h
	jb	.more
	mov	di,502h
.more:	loop	.next
	sti
	pop	es
	ret

; ZF=1 if AX is key SI
expect:	mov	dx,1D61h
	add	dx,si
	cmp	ax,dx
	ret

; ZF=1 if the key count is 0
empty:	push	es
	xor	ax,ax
	mov	es,ax
	cmp	byte [es:528h],0
	pop	es
	ret

m_int18	db	'INT 18h with a full buffer',13,10,'$'
m_read	db	'DOS reads a full buffer',13,10,'$'
m_flush	db	'DOS empties a full buffer',13,10,'$'
m_pass	db	'PASS',13,10,'$'
m_fail	db	'FAIL',13,10,'$'
start	dw	0
