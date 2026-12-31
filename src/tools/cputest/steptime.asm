; STEPTIME: is the time right while a program is single stepped? Reads PIT channel 0 (counting down over 55 ms) without
; the trap flag, with it, and without it again. Interrupts are off, so the three counts must come in this order.
; Prints PASS, or how many of the 3000 reads with the trap flag were too early or too late.
;
; nasm -f bin -o STEPTIME.COM steptime.asm
	org 100h
	cpu 8086
	cli
	mov al,34h		; mode 2, so that it counts by one
	out 43h,al
	xor al,al
	out 40h,al
	out 40h,al
	xor ax,ax
	mov es,ax
	push word [es:4]
	push word [es:6]
	mov word [es:4],int1
	mov [es:6],cs
	mov di,3000
again:	call pit
	mov [first],ax
	pushf			; set TF
	mov bp,sp
	or byte [bp+1],1
	popf
	nop
	xor al,al
	out 43h,al
	in al,40h
	mov ah,al
	in al,40h
	xchg al,ah
	mov [second],ax
	pushf			; clear TF
	mov bp,sp
	and byte [bp+1],0FEh
	popf
	call pit
	mov bx,[first]
	sub bx,[second]
	jns .notearly
	inc word [wrong]
.notearly:
	mov bx,[second]
	sub bx,ax
	jns .notlate
	inc word [wrong]
.notlate:
	dec di
	jnz again
	xor ax,ax
	mov es,ax
	pop word [es:6]
	pop word [es:4]
	mov al,36h
	out 43h,al
	xor al,al
	out 40h,al
	out 40h,al
	sti
	mov ax,[wrong]
	or ax,ax
	jnz fail
	mov dx,pass
	mov ah,9
	int 21h
	mov ax,4C00h
	int 21h
fail:	mov di,num+4
	mov bx,10
.digit:	xor dx,dx
	div bx
	add dl,'0'
	dec di
	mov [di],dl
	or ax,ax
	jnz .digit
	mov dx,di
	mov ah,9
	int 21h
	mov ax,4C01h
	int 21h

pit:	xor al,al		; latch and read
	out 43h,al
	in al,40h
	mov ah,al
	in al,40h
	xchg al,ah
	ret
int1:	iret

pass:	db 'PASS',13,10,'$'
num:	db '     of 3000 reads at a wrong time: FAIL',13,10,'$'
first:	dw 0
second:	dw 0
wrong:	dw 0
