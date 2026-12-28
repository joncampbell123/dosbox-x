; Which of XADD, CMPXCHG, BSWAP and CMOVcc raise #UD: a dot or a U for each, in the order below.
; nasm -f bin -o NEWOPS.COM newops.asm. 386 or later, real mode.
	org 100h
	cpu 686
	bits 16
%macro T 1+
	mov word [resume],%%e
	mov dl,'.'
	mov eax,5
	mov ebx,6
	%1
%%e:	mov ah,2
	int 21h
%endmacro
	push ds
	mov ax,2506h
	mov dx,h
	int 21h
	pop ds
	T xadd al,bl
	T xadd ax,bx
	T xadd eax,ebx
	T xadd [m],bl
	T xadd [m],bx
	T xadd [m],ebx
	T cmpxchg al,bl
	T cmpxchg ax,bx
	T cmpxchg eax,ebx
	T cmpxchg [m],bl
	T cmpxchg [m],bx
	T cmpxchg [m],ebx
	T bswap ebx
	T cmovc eax,ebx
	mov ah,2
	mov dl,10
	int 21h
	int 20h
h:	push bp
	mov bp,sp
	push word [cs:resume]
	pop word [bp+2]
	pop bp
	mov dl,'U'
	iret
resume:	dw 0
m:	dd 0
