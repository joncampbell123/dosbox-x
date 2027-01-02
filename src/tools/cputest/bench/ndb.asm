	cpu 386
	org 100h
	xor bx,bx
	mov di,1500
.o:	xor cx,cx
.l:	mov ax,cx
	neg ax
	js .a
	inc bx
.a:	neg ax
	jc .b
	add bx,3
.b:	dec ax
	jbe .c
	add bx,5
.c:	inc cx
	jnz .l
	dec di
	jnz .o
	mov ax,bx
	add ax,di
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
