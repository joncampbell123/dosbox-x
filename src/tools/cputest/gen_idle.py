#!/usr/bin/env python3
# Idle loops waiting on the BIOS tick counter (IDL.COM, real mode). The dynamic cores end the
# slice at the back edge of such a loop instead of spinning (src/cpu/dyn_idle.h); that must not
# delay the timer interrupt.
# A: 18 waits for the next tick ("l: cmp ax,[es:6Ch]; je l"); after each, PIT channel 0 is
#    latched at once: the count since the reload shows when the timer interrupt came.
#    Prints "A ok" when all are within 3000 PIT counts (mode 3 counts by 2), else the values.
# B: a counting loop ("inc ecx" per pass until the tick changes) is not an idle loop. Its four
#    counts measure speed; with idle skipping the first may move by one pass, as the interrupt
#    no longer comes the few cycles late that the slice overran.
# C: two idle loops in one: wait for the tick with "mov bx,[es:6Ch]; cmp bx,ax" (a register
#    written before it is read), then with a 32-bit address ("cmp eax,[es:esi]").
# usage: gen_idle.py outdir  (writes idl.asm there; build.sh assembles it with nasm)
import os,sys
src = r'''	cpu 386
	org 100h
	push word 40h
	pop es
	; A
	mov cx,18
	xor bp,bp
a_loop:	mov ax,[es:6Ch]
a_wait:	cmp ax,[es:6Ch]
	je a_wait
	mov al,0
	out 43h,al
	in al,40h
	mov ah,al
	in al,40h
	xchg al,ah
	neg ax			; 65536 - count: PIT counts since the reload
	cmp ax,3000
	jb a_ok
	inc bp
	call hex4
	call space
a_ok:	loop a_loop
	or bp,bp
	jnz a_end
	mov dx,msg_aok
	mov ah,9
	int 21h
a_end:	call crlf
	; B
	mov cx,4
b_loop:	push cx
	mov ax,[es:6Ch]
b_sync:	cmp ax,[es:6Ch]
	je b_sync
	mov ax,[es:6Ch]
	xor ecx,ecx
b_cnt:	inc ecx
	cmp ax,[es:6Ch]
	je b_cnt
	mov eax,ecx
	call hex8
	call space
	pop cx
	loop b_loop
	call crlf
	; C
	mov ax,[es:6Ch]
c_w1:	mov bx,[es:6Ch]
	cmp bx,ax
	je c_w1
	mov esi,6Ch
	movzx eax,word [es:6Ch]
c_w2:	cmp ax,[es:esi]
	je c_w2
	mov ax,[es:6Ch]
	sub ax,bx
	call hex4
	call crlf
	mov ax,4c00h
	int 21h

space:	push ax
	push dx
	mov dl,' '
	mov ah,2
	int 21h
	pop dx
	pop ax
	ret
crlf:	push ax
	push dx
	mov dx,msg_crlf
	mov ah,9
	int 21h
	pop dx
	pop ax
	ret
hex8:	push eax
	shr eax,16
	call hex4
	pop eax
hex4:	push cx
	push dx
	push ax
	mov cx,4
.h:	rol ax,4
	push ax
	and al,15
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop ax
	loop .h
	pop ax
	pop dx
	pop cx
	ret
msg_aok:	db "A ok$"
msg_crlf:	db 13,10,"$"
'''
open(os.path.join(sys.argv[1],'idl.asm'),'w').write(src)
