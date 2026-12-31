; The x87 registers when the core changes: the dynamic core has them in the host's FPU, and the normal
; core runs what it does not translate. A value has to be the same on both sides (FPUSWTCH.COM)
	cpu 586
	org 100h
	bits 16
	fninit
	; 1: values made by translated code, used by instructions of the normal core (single step)
	mov byte [n],'1'
	fld dword [two]
	fld dword [three]
	call trap		; the normal core runs FADD, FSTP
	call expect5
	; 2: a value made by the normal core, used by translated code
	mov byte [n],'2'
	fninit
	fld dword [two]
	fstp qword [res]	; an old double in the register
	call trap2
	jmp $+2
	fstp qword [res]
	call expect5
	; 3: 200 times back and forth: a sum
	mov byte [n],'3'
	fninit
	fldz
	mov cx,200
.l:	fadd dword [two]
	call one
	fadd dword [three]
	loop .l
	fsub dword [r995]
	fstp qword [res]
	call expect5
	mov dx,ok
	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h

trap:	pushf
	pop ax
	or ax,100h
	call hook
	push ax
	popf
	faddp st1,st0
	fstp qword [res]
	pushf
	pop ax
	and ax,0feffh
	push ax
	popf
	ret
trap2:	pushf
	pop ax
	or ax,100h
	push ax
	popf
	fld dword [two]
	fadd dword [three]
	pushf
	pop ax
	and ax,0feffh
	push ax
	popf
	ret
one:	pushf
	pop ax
	or ax,100h
	push ax
	popf
	fadd dword [zero]
	pushf
	pop ax
	and ax,0feffh
	push ax
	popf
	ret
hook:	push ax
	push es
	xor ax,ax
	mov es,ax
	mov word [es:4],int1
	mov [es:6],cs
	pop es
	pop ax
	ret
int1:	iret

expect5:
	cmp dword [res],0
	jne .bad
	cmp dword [res+4],40140000h
	jne .bad
	ret
.bad:	mov dx,bad
	mov ah,9
	int 21h
	mov ax,4c01h
	int 21h

bad:	db 'FAIL in step '
n:	db '0',13,10,'$'
ok:	db 'PASSED',13,10,'$'
	align 4
zero:	dd 0.0
two:	dd 2.0
three:	dd 3.0
r995:	dd 995.0
res:	dq 0
