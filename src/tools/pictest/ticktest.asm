; TICKTEST: does the program get time to run between two timer interrupts? The timer runs at 1000 Hz for 10 seconds
; (10000 ticks). The interrupt handler only counts, the main loop looks at the counter all the time and must see
; every value of it. Games measure the speed of the CPU like this (Cosmo waits for one certain value).
;
; nasm -f bin -o TICKTEST.COM ticktest.asm
	org 100h
	cpu 386
	mov ax,3508h
	int 21h
	mov [old],bx
	mov [old+2],es
	push ds
	pop es
	cli
	mov ax,2508h
	mov dx,handler
	int 21h
	mov al,34h
	out 43h,al
	mov al,1193 & 255
	out 40h,al
	mov al,1193 >> 8
	out 40h,al
	sti
	mov bx,[count]
loop1:	mov ax,[count]
	mov cx,ax
	sub cx,bx
	mov bx,ax
	cmp cx,1
	jbe .fine
	inc word [missed]
	cmp cx,[most]
	jbe .fine
	mov [most],cx
.fine:	cmp ax,10000
	jb loop1
	cli
	mov al,34h
	out 43h,al
	xor al,al
	out 40h,al
	out 40h,al
	lds dx,[old]
	mov ax,2508h
	int 21h
	push cs
	pop ds
	sti
	mov dx,m1
	mov ax,[missed]
	call print
	mov dx,m2
	mov ax,[most]
	call print
	mov dx,crlf
	mov ah,9
	int 21h
	mov ax,4C00h
	int 21h

handler:	push ax
	inc word [cs:count]
	mov al,20h
	out 20h,al
	pop ax
	iret

print:	push ax
	mov ah,9
	int 21h
	pop ax
	mov di,num+5
.d:	xor dx,dx
	mov si,10
	div si
	add dl,'0'
	dec di
	mov [di],dl
	test ax,ax
	jnz .d
	mov dx,di
	mov ah,9
	int 21h
	ret

m1	db 'ticks seen late: $'
m2	db ', most at once: $'
crlf	db 13,10,'$'
num	db '00000$'
count	dw 0
missed	dw 0
most	dw 1
old	dd 0
