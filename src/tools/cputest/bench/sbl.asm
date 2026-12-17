; 32-bit compare/add in 16-bit registers: 1500 x 65536
	cpu 386
	org 100h
	xor bx,bx
	xor si,si
	mov di,1500
.o:	xor cx,cx
.l:	mov ax,cx
	mov dx,di
	cmp ax,1234h
	mov ax,dx
	sbb ax,600
	jl .a
	inc bx
.a:	add si,cx
	adc dx,0
	jc .b
	inc bx
.b:	inc cx
	jnz .l
	dec di
	jnz .o
	mov ax,bx
	add ax,si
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
