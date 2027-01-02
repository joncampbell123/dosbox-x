; bit loop: 1500 x 65536 x (shr/jc, shl/jnc, sar/js)
	cpu 386
	org 100h
	xor bx,bx
	mov di,1500
.o:	xor cx,cx
.l:	mov ax,cx
	shr ax,1
	jc .a
	inc bx
.a:	shl ax,1
	jnc .b
	add bx,3
.b:	sar ax,3
	js .c
	inc bx
.c:	inc cx
	jnz .l
	dec di
	jnz .o
	mov ax,bx
	mov cx,4
.h:	rol ax,4
	push ax
	push cx
	and al,0fh
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop cx
	pop ax
	loop .h
	mov ax,4c00h
	int 21h
