#!/usr/bin/env python3
# STI delays interrupts until after the next instruction (when IF was 0). Writes stidelay.asm: with
# IRQ 0 at about 20 kHz, sequences of CLI, filler, STI, an instruction and more run with an interrupt
# already waiting and with interrupts coming at any time. The IRQ handler looks its return address up
# in a table: an interrupt right after a STI is an error. Also: the flags survive STI, no interrupt
# gets lost, and STI at each of the last bytes of a page.
import sys
X = [	# (instruction after STI, lines; may an interrupt follow it?)
	('inc ax', True), ('cli', False), ('jmp short $+2', True), ('push ax\n\tpop ax', True),
	('mov [mem],ax', True), ('mov ax,[mem]', True), ('hlt', True), ('in al,61h', True), ('sti', True),
	('cmp ax,ax', True), ('jz $+2', True), ('call near retn1', True), ('rep stosb', True),
	('pushf\n\tpop dx\n\ttest dx,200h\n\tjz near errif', True), ('db 66h,0fh,0a3h,0c8h', True),
	('mov dx,ds\n\tmov es,dx', True), ('popf_if', True),
]
out = []; forbid = []
n = 0
for fill in list(range(0,36)) + [60, 120]:
	for x, can in X:
		b = [f's{n}:']
		if x == 'popf_if': b += ['\tpushf', '\tcli']
		else: b += ['\tcli']
		b += ['\tcall near [cs:waitp]', '\tmov cx,0']
		b += ['\tinc bx'] * fill
		b += ['\tsti', f'f{n}:\t' + ('popf' if x == 'popf_if' else x)]
		forbid.append(f'f{n}')
		if not can:
			b.append(f'g{n}:'); forbid.append(f'g{n}')
		b += ['\tnop', '\tnop', '\tcli', '\tsti', '\tnop', '\tnop']
		out.append('\n'.join(b)); n += 1
src = r'''	cpu 386
	org 100h
start:	mov ax,cs
	add ax,1000h
	mov es,ax
	xor di,di
	mov cx,8000h
	xor ax,ax
	cld
	rep stosw
	mov si,forbid
.f:	lodsw
	test ax,ax
	jz .fe
	mov di,ax
	mov byte [es:di],1
	jmp .f
.fe:	mov [tabseg],es
	push cs
	pop es
	cli
	xor ax,ax
	mov ds,ax
	mov eax,[8*4]
	mov [cs:old8],eax
	mov word [8*4],irq
	mov [8*4+2],cs
	push cs
	pop ds
	mov al,34h
	out 43h,al
	mov al,60
	out 40h,al
	mov al,0
	out 40h,al
	sti
	mov word [waitp],wait1
	mov bp,4
.p1:	call pass
	call pages
	dec bp
	jnz .p1
	mov word [waitp],retn1
	mov dword [total],0
.p2:	call pass
	call pages
	cmp dword [total],20000
	jb .p2
; the flags survive STI
	mov cx,2000
.fl:	cli
	xor ax,ax
	sti
	jnz .fbad
	cli
	cmp ax,1
	sti
	jnc .fbad
	cli
	add ax,5
	sti
	jbe .fbad
	loop .fl
	jmp short .fok
.fbad:	inc word [nflag]
.fok:	cli
	mov al,34h
	out 43h,al
	xor al,al
	out 40h,al
	out 40h,al
	xor ax,ax
	mov ds,ax
	mov eax,[cs:old8]
	mov [8*4],eax
	push cs
	pop ds
	sti
	mov ax,[nbad]
	call hex
	mov ax,[nflag]
	call hex
	mov ax,[nlost]
	call hex
	mov ax,[nif]
	call hex
	mov dx,mok
	mov ax,[nbad]
	or ax,[nflag]
	or ax,[nlost]
	or ax,[nif]
	jz .pr
	mov dx,mbad
.pr:	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h

errif:	inc word [nif]
	ret
retn1:	ret
; wait (IF=0) until IRQ 0 is requested
wait1:	push ax
	push cx
	mov cx,0
.w:	mov al,0ah
	out 20h,al
	in al,20h
	test al,1
	jnz .ok
	loop .w
	inc word [nlost]
.ok:	pop cx
	pop ax
	ret

irq:	push bp
	mov bp,sp
	push ax
	push bx
	push ds
	mov ax,[bp+4]
	mov bx,cs
	cmp ax,bx
	jne .o
	mov bx,[bp+2]
	mov ds,[cs:tabseg]
	cmp byte [bx],0
	je .o
	inc word [cs:nbad]
.o:	inc dword [cs:total]
	mov al,20h
	out 20h,al
	pop ds
	pop bx
	pop ax
	pop bp
	iret

; STI at each of the last bytes of a page, the next instruction on this page, across or on the next
pages:	pusha
	mov ax,cs
	shl ax,4		; page offset of the segment
	neg ax
	and ax,0fffh
	add ax,(buf+0fffh+32) & 0f000h	; offset of a page start above buf (or the one before)
	cmp ax,buf+32
	ja .b
	add ax,1000h
.b:	mov bp,ax
	mov cx,22
.l:	mov di,bp
	sub di,cx		; CLI here
	push cx
	mov dx,di
	mov si,tmpl
	mov cx,tmple-tmpl
	rep movsb
	mov ds,[tabseg]
	mov bx,dx
	mov byte [bx+tmplf-tmpl],1
	push cs
	pop ds
	call near [waitp0]
	mov cx,3
.r:	push cx
	push dx
	cli
	call near [waitp]
	call dx
	pop dx
	pop cx
	loop .r
	cli
	mov ds,[tabseg]
	mov bx,dx
	mov byte [bx+tmplf-tmpl],0
	push cs
	pop ds
	sti
	pop cx
	loop .l
	popa
	ret
tmpl:	cli
	inc bx
	inc bx
	sti
tmplf:	mov word [mem],1234h
	nop
	ret
tmple:

hex:	mov cx,4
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
	mov dl,' '
	mov ah,2
	int 21h
	ret
mok:	db 'PASS',13,10,'$'
mbad:	db 'FAIL (interrupts after STI, flags, lost, IF clear)',13,10,'$'
	align 4
old8:	dd 0
total:	dd 0
tabseg:	dw 0
waitp:	dw retn1
waitp0:	dw retn1
nbad:	dw 0
nflag:	dw 0
nlost:	dw 0
nif:	dw 0
mem:	dw 0
forbid:	dw ''' + ',0\n'.join([',\\\n\t'.join(forbid)]) + r''',0
pass:	pusha
	mov di,buf
''' + '\n'.join(out) + r'''
	popa
	ret
buf	equ 0d000h
'''
open(sys.argv[1], 'w').write(src)
