; JP/JNP loop: 1500 x 65536 x (ADD+JP, XOR+JNP, CMP+SETP)
	cpu 586
	org 100h
	xor ebx,ebx
	mov di,1500
.o:	xor ecx,ecx
.l:	mov eax,ecx
	add eax,12345h
	jp .a
	inc ebx
.a:	xor eax,ebx
	jnp .b
	add ebx,3
.b:	cmp ax,cx
	setp dl
	add bl,dl
	inc cx
	jnz .l
	dec di
	jnz .o
	mov eax,ebx
	mov cx,8
.h:	rol eax,4
	push eax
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
	pop eax
	loop .h
	mov ax,4c00h
	int 21h
