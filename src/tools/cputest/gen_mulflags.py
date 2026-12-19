#!/usr/bin/env python3
# MUL/IMUL r/m32 and IMUL r32,r/m32(,imm) (MLF.COM, real mode, 386): random operands, once with
# the flags read right after (SETC/SETO, then PUSHFD of the flags MUL/IMUL leave), once with an
# instruction that sets all flags following it (the dynamic core then drops the multiply's flags:
# the products must stay the same). Prints a checksum of the products (EAX, EDX, the IMUL
# destination) and one of the flags.
# usage: gen_mulflags.py outdir  (writes mlf.asm there; build.sh assembles it with nasm)
import os,sys
src = r'''	cpu 386
	org 100h
	mov dword [seed],2468ACE1h
	xor ebp,ebp		; products
	xor edi,edi		; flags
	mov cx,4000
lp:	call rand
	mov ebx,eax
	call rand
	mov esi,eax
	test cl,3
	jnz .big
	sar ebx,20		; small operands too: CF/OF clear
	sar esi,18
.big:
	; MUL with the flags read
	mov eax,ebx
	mul esi
	setc dl
	seto dh
	call accp
	movzx eax,dx
	call accf
	; MUL with the flags dead (ADD sets them all)
	mov eax,ebx
	mul esi
	add edx,0
	call accp
	; IMUL r/m32, flags read
	mov eax,ebx
	imul esi
	pushfd
	pop dword [fl]
	call accp
	mov eax,[fl]
	and eax,0801h		; OF, CF
	call accf
	; IMUL r/m32, flags dead
	mov eax,ebx
	imul dword [opnd_esi]
	sub eax,1
	call accp
	; IMUL r32,r/m32 and r32,r/m32,imm: flags read, then dead
	mov edx,ebx
	imul edx,esi
	setc al
	movzx eax,al
	call accf
	mov eax,edx
	xor edx,edx
	call accp
	mov edx,ebx
	imul edx,esi,-12345
	or edx,edx
	mov eax,edx
	xor edx,edx
	call accp
	mov edx,ebx
	imul edx,esi,77
	cmp edx,5
	mov eax,edx
	call accp
	dec cx
	jnz lp
	mov eax,ebp
	call hex8
	mov dl,' '
	mov ah,2
	int 21h
	mov eax,edi
	call hex8
	mov dx,msg_crlf
	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h

; ebp = ebp*31 + eax, *31 + edx
accp:	mov [opnd_esi],esi
	imul ebp,ebp,31
	add ebp,eax
	imul ebp,ebp,31
	add ebp,edx
	ret
; edi = edi*31 + eax
accf:	imul edi,edi,31
	add edi,eax
	ret
rand:	mov eax,[seed]
	imul eax,eax,1103515245
	add eax,12345
	mov [seed],eax
	push edx
	mov edx,eax
	shr edx,16
	imul eax,eax,69069
	xor eax,edx
	pop edx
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
msg_crlf:	db 13,10,"$"
	align 4
seed:	dd 0
fl:	dd 0
opnd_esi:	dd 0
'''
open(os.path.join(sys.argv[1],'mlf.asm'),'w').write(src)
