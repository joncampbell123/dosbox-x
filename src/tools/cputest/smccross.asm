; smccross.asm - a write to an instruction of the same translated block, across a page boundary
;
; Writes the constants of instructions that follow a few lines later, as the decompressor of Martian Memorandum does.
; The code is copied so that a 4 KB page boundary lies between the writes and the first of these instructions. A dynamic
; core that does not notice that the write changes the block it is running uses the old constant (1234h).
; Prints the three constants: FFEFFFEFFFEF.
;
; nasm -f bin -o SMCCROSS.COM smccross.asm
	org 100h
	cpu 8086
	mov cx,cs			; the offset where the linear address is at a page boundary
	shl cx,1
	shl cx,1
	shl cx,1
	shl cx,1
	add cx,i1-3
	neg cx
	and cx,0FFFh
	add cx,i1-3
	mov si,a			; copy the code so that i1-3 is there
	mov di,cx
	sub di,i1-3-a
	mov dx,di
	push ds
	pop es
	mov cx,endc-a
	cld
	rep movsb
	mov bp,dx
	sub bp,a
	mov ax,0FFF0h
	mov bx,0FFEFh
	jmp dx

a:	mov [cs:bp+i1+5],bx
	mov [cs:bp+i2+1],bx
	mov [cs:bp+i3+1],bx
	mov [cs:bp+i4+1],ax
	xor ax,ax
	mov [v],ax
	mov [v+2],ax
	mov [v+4],ax
	mov [v+6],ax
	cld
i1:	mov word [cs:t],1234h
	mov byte [cs:t2],0
	call f
	mov ax,[t]
	call hex
	mov ax,[r2]
	call hex
	mov ax,[r3]
	call hex
	mov ax,4C00h
	int 21h
f:
i2:	mov si,1234h
	mov [r2],si
i3:	mov di,1234h
	mov [r3],di
i4:	mov ax,1234h
	ret
hex:	mov cx,4
.n:	rol ax,1
	rol ax,1
	rol ax,1
	rol ax,1
	push ax
	and al,15
	add al,90h
	daa
	adc al,40h
	daa
	mov dl,al
	mov ah,2
	int 21h
	pop ax
	loop .n
	ret
endc:
t	dw 0
t2	dw 0
r2	dw 0
r3	dw 0
v	times 4 dw 0
