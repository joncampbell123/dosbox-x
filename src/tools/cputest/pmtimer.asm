; Reads the ACPI timer (port 830h, needs acpi= other than off) for 364 BIOS timer ticks (20 s). Its 24-bit count must
; not go backwards, and the status bit TMR_STS (port 820h) must not be set before the top bit of the count changes:
; Windows would add a whole wrap, 4.7 seconds, to its clock. Prints the number of steps back, the number of early status
; bits, then "rate ok" if it ran at 3.579545 MHz within 1%, otherwise the counts per BIOS timer tick (196608).
	cpu 386
	org 100h
	xor ax,ax
	mov es,ax
	mov dx,830h
	mov al,0A1h		; switch ACPI on (SMI_CMD), TMR_STS works from then on
	mov dx,828h
	out dx,al
	mov ax,1		; clear TMR_STS
	mov dx,820h
	out dx,ax
	mov dx,830h
	mov ax,[es:46Ch]
.t:	cmp ax,[es:46Ch]
	je .t
	in eax,dx
	mov ebx,eax		; last
	xor edi,edi		; steps back
	xor ebp,ebp		; counts
	mov si,[es:46Ch]
	add si,364
.l:	in eax,dx
	mov ecx,eax
	sub ecx,ebx
	and ecx,0FFFFFFh
	test ecx,800000h
	jz .f
	inc edi
	jmp .n
.f:	add ebp,ecx
	mov ebx,eax
.n:	mov dx,820h
	in ax,dx
	test al,1
	mov dx,830h
	jz .m
	in eax,dx		; the top bit must differ from the last time
	and eax,800000h
	cmp byte [seen],0
	je .g
	cmp eax,[top]
	jne .g
	inc word [early]
	xor eax,800000h
.g:	mov [top],eax
	inc word [nsts]
	mov byte [seen],1
	mov dx,820h
	mov ax,1
	out dx,ax
	mov dx,830h
.m:	mov ax,[es:46Ch]
	cmp ax,si
	jne .l
	push ebp
	mov eax,edi
	call num
	mov dx,back
	mov ah,9
	int 21h
	movzx eax,word [early]
	call num
	mov dx,of
	mov ah,9
	int 21h
	movzx eax,word [nsts]
	call num
	mov dx,erl
	mov ah,9
	int 21h
	pop eax
	xor edx,edx
	mov ebx,364
	div ebx
	mov ecx,eax
	sub ecx,196608
	jns .p
	neg ecx
.p:	mov dx,ok
	cmp ecx,1966
	jbe .s
	call num
	mov dx,nl
.s:	mov ah,9
	int 21h
	mov al,0A0h		; and off again
	mov dx,828h
	out dx,al
	mov ax,4C00h
	int 21h
num:	mov ebx,10
	xor cx,cx
.d:	xor edx,edx
	div ebx
	push dx
	inc cx
	or eax,eax
	jnz .d
.o:	pop dx
	add dl,'0'
	mov ah,2
	int 21h
	loop .o
	ret
back	db ' steps back',13,10,'$'
of	db ' early of $'
erl	db ' status bits',13,10,'$'
top	dd 0
early	dw 0
nsts	dw 0
seen	db 0
ok	db 'rate ok'
nl	db 13,10,'$'
