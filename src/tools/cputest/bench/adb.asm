; ADC/SBB/RCL to memory loop: 1500 x 65536
	cpu 586
	org 100h
	mov di,1500
	mov dword [8000h],0
	mov dword [8004h],0
.o:	xor ecx,ecx
.l:	mov eax,ecx
	imul eax,eax,9e3779b9h
	add [8000h],eax
	adc dword [8004h],0
	sbb word [8008h],cx
	rcl byte [800ah],1
	adc [800ch],eax
	inc cx
	jnz .l
	dec di
	jnz .o
	mov eax,[8004h]
	add eax,[8008h]
	add eax,[800ch]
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
