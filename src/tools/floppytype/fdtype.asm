; FDTYPE.COM: what INT 13h AH=08h and the CMOS say about drive A:, as text on the standard output:
; type, maximum sector, maximum cylinder, sectors per track in the table at ES:DI, CMOS 10h (all hexadecimal)
; nasm -f bin -o fdtype.com fdtype.asm
	org	100h
	mov	ah,8
	xor	dl,dl
	int	13h
	mov	al,0FFh
	jc	show
	push	word [es:di+4]
	push	cx
	mov	al,bl
	call	show
	pop	cx
	push	cx
	mov	al,cl
	call	show
	pop	cx
	mov	al,ch
	call	show
	pop	ax
	call	show
	mov	al,10h
	out	70h,al
	in	al,71h
show:	push	ax
	shr	al,4
	call	digit
	pop	ax
	and	al,15
	call	digit
	mov	al,' '
	jmp	short char
digit:	add	al,'0'
	cmp	al,'9'
	jbe	char
	add	al,7
char:	mov	dl,al
	mov	ah,2
	int	21h
	ret
