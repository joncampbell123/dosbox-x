; DRIVEGON.COM for drivegone.py: reads a file of drive E: through a handle that stays open, and opens it again by a name in
; the current directory of that drive, in a loop. Counts what is right and wrong, drivegone.py reads the counters from memory.
	org	100h
	call	open
	jc	exit
	mov	[handle],ax
next:	mov	bx,[handle]
	call	check
	call	open
	jc	wrong
	mov	bx,ax
	call	check
	mov	ah,3Eh
	int	21h
	jmp	next
wrong:	inc	dword [bad]
	jmp	next
exit:	int	20h

open:	mov	ax,3D00h
	mov	dx,name
	int	21h
	ret

check:	mov	ax,4200h
	xor	cx,cx
	xor	dx,dx
	int	21h
	mov	dword [buffer],0
	mov	ah,3Fh
	mov	cx,4
	mov	dx,buffer
	int	21h
	jc	.bad
	cmp	dword [buffer],'GOOD'
	jne	.bad
	inc	dword [good]
	ret
.bad:	inc	dword [bad]
	ret

name	db	'E:DATA.BIN',0
handle	dw	0
buffer	dd	0
	db	'DRIVEGONERESULT:'
good	dd	0
bad	dd	0
