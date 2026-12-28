; VIRGEXFR.COM for virgexfer.py: image transfers to the S3 ViRGE. virgexfer.py reads the results from memory.
	org	100h
	mov	ax,4F02h
	mov	bx,101h
	int	10h
	mov	ax,0A000h
	mov	es,ax
	; unlock the S3 registers, turn on the engine
	mov	dx,3D4h
	mov	ax,4838h
	out	dx,ax
	mov	ax,0A539h
	out	dx,ax
	mov	al,40h
	call	setbit0
	mov	al,66h
	call	setbit0
	mov	al,53h
	out	dx,al
	inc	dx
	in	al,dx
	dec	dx
	mov	[cr53],al
; one image: 64x64 pixels with 256 colors, 1024 values of 32 bits
round:	mov	ah,[cr53]
	or	ah,10h
	mov	al,53h
	mov	dx,3D4h
	out	dx,ax
	xor	eax,eax
	mov	[es:0A4D4h],eax
	mov	[es:0A4D8h],eax
	mov	dword [es:0A4DCh],639
	mov	dword [es:0A4E0h],479
	mov	dword [es:0A4E4h],(640<<16)|640
	; the registers of the BitBlt, the command starts it
	mov	dword [es:0A504h],(63<<16)|64
	mov	[es:0A508h],eax
	mov	[es:0A50Ch],eax
	mov	dword [es:0A500h],(3<<25)|(0CCh<<17)|(2<<10)|80h|20h
	mov	dword [pos],0
	; 60 values, less than four lines of the image, in each timer tick
send:	mov	bp,60
.n:	call	value
	mov	[es:0],eax
	inc	dword [pos]
	cmp	dword [pos],1024
	je	check
	dec	bp
	jnz	.n
	push	ds
	push	40h
	pop	ds
	mov	al,[6Ch]
.w:	cmp	al,[6Ch]
	je	.w
	pop	ds
	jmp	send
	; turn the registers at A0000h off and compare the video memory
check:	mov	ah,[cr53]
	and	ah,0EFh
	mov	al,53h
	mov	dx,3D4h
	out	dx,ax
	mov	ax,4F05h
	xor	bx,bx
	xor	dx,dx
	int	10h
	mov	dword [pos],0
	xor	edx,edx
	xor	di,di
.r:	mov	cx,16
.c:	call	value
	cmp	eax,[es:di]
	je	.ok
	inc	dx
.ok:	add	di,4
	inc	dword [pos]
	loop	.c
	add	di,640-64
	cmp	dword [pos],1024
	jne	.r
	inc	dword [rounds]
	add	[wrong],edx
	inc	dword [seed]
	jmp	round
value:	mov	eax,[pos]
	add	eax,[seed]
	imul	eax,eax,01234567h
	add	eax,89ABCDEFh
	ret
setbit0: out	dx,al
	inc	dx
	in	al,dx
	or	al,1
	out	dx,al
	dec	dx
	ret
cr53	db	0
	align	4
seed	dd	1
	db	'VIRGEXFERRESULT:'
rounds	dd	0
wrong	dd	0
pos	dd	0
