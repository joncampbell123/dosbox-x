#!/usr/bin/env python3
# Self-modifying displacements (SMD.COM, real mode): a loop rewrites the displacement of memory
# operands in its own block before running them, as a sample player rewrites its pointer. The
# dynamic cores read an operand that was modified before from the code page at run time instead
# of translating the block again (DRC_SMC_DISP for dynrec), so the first passes take the
# retranslation path and the later ones the run-time read.
# Forms: [disp16] read and write, [bx+disp16], [bp+disp16] (through SS), a32 [disp32].
# Prints the checksum of the values read and the checksum of the bytes written.
# usage: gen_smcdisp.py outdir  (writes smd.asm there; build.sh assembles it with nasm)
import os,sys
src = r'''	cpu 386
	org 100h
	; tab[i] = i*37+11
	mov di,tab
	xor cx,cx
fill:	mov al,cl
	mov bl,37
	mul bl
	add al,11
	stosb
	inc cx
	cmp cx,600
	jb fill
	xor si,si
	xor di,di
mainl:	lea ax,[si+tab]
	mov [pa+2],ax
	mov [pb+2],ax
	mov [pc+3],ax
	mov [pe+2],ax
	lea dx,[si+obuf]
	mov [pd+2],dx
	mov bx,1
	mov bp,3
pa:	mov bl,[tab]
pb:	mov dl,[bx+tab]
pc:	a32 mov cl,[dword tab]
pd:	mov [obuf],bl
pe:	mov ch,[bp+tab]
	movzx ax,bl
	movzx dx,dl
	add ax,dx
	add ax,dx
	add ax,dx
	movzx dx,cl
	shl dx,2
	add ax,dx
	movzx dx,ch
	shl dx,3
	add ax,dx
	imul di,di,31
	add di,ax
	inc si
	cmp si,300
	jb mainl
	mov ax,di
	call hex4
	mov dl,' '
	mov ah,2
	int 21h
	xor ax,ax
	xor bx,bx
	mov si,obuf
	mov cx,300
sumo:	lodsb
	imul bx,bx,31
	add bx,ax
	loop sumo
	mov ax,bx
	call hex4
	mov dx,msg_crlf
	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h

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
msg_crlf:	db 13,10,"$"
	align 16
tab:	times 600 db 0
obuf:	times 300 db 0
'''
open(os.path.join(sys.argv[1],'smd.asm'),'w').write(src)
