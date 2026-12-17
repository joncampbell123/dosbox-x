; BSF/BSR loop: 600 x 65536 x (BSF reg, BSR reg, BSF mem)
	cpu 586
	org 100h
	xor ebx,ebx
	mov di,600
.o:	xor ecx,ecx
.l:	mov eax,ecx
	shl eax,7
	bsf edx,eax
	add ebx,edx
	bsr edx,eax
	add ebx,edx
	mov [3000h],eax
	bsf dx,[3000h]
	add bx,dx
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
