; NOFPU: a PC without a coprocessor, run with fpu=false (issue 6988)
;   - the x87 instructions do nothing: FNSTCW, FNSTSW and FISTP leave the memory alone. 200 times, so that the dynamic
;     cores have translated them
;   - WAIT waits for the BUSY line of the 8087. Nobody pulls it down in an 8086 PC without one, so WAIT never ends, but
;     interrupts still come and return to it. The timer interrupt goes on behind the WAIT after 5 ticks. From the
;     80186 on (and with the V20) DOSBox-X goes on at once, as with the 80286 and later in a PC without a coprocessor.
; Must print "x87 none" and "wait hangs" (cputype=8086 or 8086_prefetch) or "wait goes on" (all others).
	org 100h
	cpu 8086
start:
	mov cx,200
again:
	mov word [cword],5A5Ah
	mov word [sword],5A5Ah
	mov word [result],5A5Ah
	fninit
	fnstcw [cword]
	fnstsw [sword]
	fld1
	fadd st0,st0
	fistp word [result]
	nop
	loop again
	mov ax,5A5Ah
	mov dx,none
	cmp [cword],ax
	jne there
	cmp [sword],ax
	jne there
	cmp [result],ax
	je print1
there:	mov dx,works
print1:	mov ah,9
	int 21h

	mov ax,3508h
	int 21h
	mov [old],bx
	mov [old+2],es
	mov ax,2508h
	mov dx,timer
	int 21h
	sti
here:	wait
	push ds
	lds dx,[old]
	mov ax,2508h
	int 21h
	pop ds
	mov dx,goeson
	cmp byte [ticks],0
	jne print2
	mov dx,hangs
print2:	mov ah,9
	int 21h
	ret

timer:	push bp
	mov bp,sp
	cmp word [bp+2],here
	jne chain
	push ax
	mov ax,cs
	cmp [bp+4],ax
	pop ax
	jne chain
	dec byte [cs:ticks]
	jnz chain
	inc word [bp+2]
chain:	pop bp
	jmp far [cs:old]

none	db 'x87 none',13,10,'$'
works	db 'x87 WORKS',13,10,'$'
hangs	db 'wait hangs',13,10,'$'
goeson	db 'wait goes on',13,10,'$'
ticks	db 5
old	dw 0,0
cword	dw 0
sword	dw 0
result	dw 0
