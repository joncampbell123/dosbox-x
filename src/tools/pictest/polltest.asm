; POLLTEST: does the emulated PC keep up with the host while a program does nothing but poll? Polls for 36 ticks of the BIOS
; timer (2 seconds) and prints the number of turns. The time it takes on the host's clock is the result: 2 seconds.
; The first letter of the command line says what: P port 40h, V port 3DAh, K the keyboard with INT 16h, N nothing.
; nasm -f bin -o POLLTEST.COM polltest.asm
	org 100h
	cpu 386
	mov al,[82h]
	mov [m],al
	xor ax,ax
	mov es,ax
	mov ebx,[es:46Ch]
.w:	cmp ebx,[es:46Ch]
	je .w
	mov ebx,[es:46Ch]
	add ebx,36
	xor edi,edi
.l:	inc edi
	cmp byte [m],'P'
	jne .k
	in al,40h
	jmp .n
.k:	cmp byte [m],'V'
	jne .b
	mov dx,3DAh
	in al,dx
	jmp .n
.b:	cmp byte [m],'K'
	jne .n
	mov ah,1
	int 16h
.n:	cmp [es:46Ch],ebx
	jb .l
	mov eax,edi
	mov si,buf+11
	mov ecx,10
.d:	xor edx,edx
	div ecx
	add dl,'0'
	dec si
	mov [si],dl
	test eax,eax
	jnz .d
	mov dx,si
	mov ah,9
	int 21h
	ret
m	db 0
buf	db 0,0,0,0,0,0,0,0,0,0,0,13,10,'$'
