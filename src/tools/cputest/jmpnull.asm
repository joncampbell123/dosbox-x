; jmpnull.asm - code at linear address 0
;
; Jumps, calls and returns to 0000:0000 many times through targets that are only known at run time, the way
; a program does that calls a null pointer. The code there counts and comes back. The dynamic cores look such
; targets up in a table, where an empty slot must not be taken for linear address 0.
;
; nasm -f bin -o JMPNULL.COM jmpnull.asm
	org 100h
	cpu 8086
start:	cli
	xor ax,ax
	mov es,ax
	xor di,di
	mov ax,[es:di]
	mov [save],ax
	mov ax,[es:di+2]
	mov [save+2],ax
	mov word [es:di],0CB43h		; inc bx / retf
	mov [target+2],es
	xor bx,bx
	mov cx,2000
.call:	call far [target]
	loop .call
	mov cx,2000
.ret:	push cs				; a far return to 0000:0000, which returns to .back
	mov ax,.back
	push ax
	push es
	xor ax,ax
	push ax
	retf
.back:	loop .ret
	mov ax,[save]
	mov [es:di],ax
	mov ax,[save+2]
	mov [es:di+2],ax
	sti
	mov dx,ok
	cmp bx,4000
	je .show
	mov dx,bad
.show:	mov ah,9
	int 21h
	mov ax,4C00h
	int 21h
ok	db 'JMPNULL: PASSED',13,10,'$'
bad	db 'JMPNULL: FAILED',13,10,'$'
target	dw 0,0
save	dw 0,0
