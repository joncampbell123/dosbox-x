; Waits of the BIOS, one per program: assembled by waittest.py with -DWAIT=n.
; Prints how long the wait took, in milliseconds.
	org 100h
	cpu 386

	; PIT channel 0 in mode 2, so that its count goes through once per tick
	cli
	mov al,34h
	out 43h,al
	xor al,al
	out 40h,al
	out 40h,al
	sti
	hlt
	hlt

%if WAIT == 4
	; the first read of a new disk reports the disk change
	call read
%endif
	call time
	push eax

%if WAIT == 1			; a key, typed by AUTOTYPE
	mov ah,0
	int 16h
%elif WAIT == 2			; INT 15h AH=86h, 3 seconds
	mov cx,3000000 >> 16
	mov dx,3000000 & 0FFFFh
	mov ah,86h
	int 15h
%elif WAIT == 3			; INT 14h AH=02h, nothing comes, timeout of 3 seconds
	mov ax,00E3h
	xor dx,dx
	int 14h
	xor ax,ax
	mov es,ax
	mov byte [es:47Ch],3
	mov ah,2
	xor dx,dx
	int 14h
%elif WAIT == 4			; INT 13h, one sector of a floppy disk image mounted under DOS
	call read
	jc bad
%elif WAIT == 5			; INT 18h AH=00h of the PC-98, a key
	mov ah,0
	int 18h
%endif

	call time
	pop ebx
	sub eax,ebx
	xor edx,edx
	mov ebx,1193
	div ebx
	mov ebx,10
	xor cx,cx
.div:	xor edx,edx
	div ebx
	push dx
	inc cx
	test eax,eax
	jnz .div
.print:	pop dx
	add dl,'0'
	mov ah,2
	int 21h
	loop .print
bad:	mov ax,4C00h
	int 21h

read:	push cs
	pop es
	mov ax,0201h
	mov cx,1
	xor dx,dx
	mov bx,buffer
	int 13h
	ret

; EAX = time in PIT clocks (1.19 MHz)
time:
%if WAIT == 5
	; no tick count in the BIOS data area of a PC-98: seconds of INT 21h AH=2Ch
	mov ah,2Ch
	int 21h
	movzx eax,cl
	imul eax,60
	movzx ecx,dh
	add eax,ecx
	imul eax,1193000
	ret
%else
	push es
	xor ax,ax
	mov es,ax
	cli
	mov al,0
	out 43h,al
	in al,40h
	mov ah,al
	in al,40h
	xchg al,ah
	neg ax
	movzx ecx,ax
	mov al,0Ah		; a tick that has not been counted yet?
	out 20h,al
	in al,20h
	mov bl,al
	mov eax,[es:46Ch]
	sti
	test bl,1
	jz .counted
	cmp cx,8000h
	ja .counted
	inc eax
.counted:
	shl eax,16
	add eax,ecx
	pop es
	ret
%endif

	align 16
buffer:
