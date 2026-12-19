#!/usr/bin/env python3
# x87 conversions between the register format and memory (FPC.COM, real mode, needs an FPU).
# A: quotients of random 32-bit integers scaled by 2^-160..2^160 (FILD, FIDIV, FSCALE) stored
#    with FST dword in each rounding mode: the stored bits and the status word (C1, PE, OE, UE)
#    after each, from FCLEX. Covers rounding, overflow, underflow (tiny and subnormal results)
#    and exact zero.
# B: random dword bit patterns (normal, zero, subnormal, infinity, NaN) loaded with FLD dword
#    and FILD dword/word, stored with FSTP qword: the bits and the status word.
# Prints one checksum line for A and one for B.
# usage: gen_fpuconv.py outdir  (writes fpc.asm there; build.sh assembles it with nasm)
import os,sys
src = r'''	cpu 386
	org 100h
	fninit
	xor ebp,ebp		; checksum A
	mov dword [seed],12345678h
	mov word [rc],0
a_rc:	mov ax,[rc]
	shl ax,10
	or ax,037Fh		; all exceptions masked
	mov [cw],ax
	fldcw [cw]
	mov cx,600
a_loop:	call rand
	mov [ia],eax
	call rand
	or eax,1
	mov [ib],eax
	call rand
	xor edx,edx
	mov ebx,321
	div ebx
	sub dx,160
	mov [ie],dx
	fild word [ie]
	fild dword [ia]
	fidiv dword [ib]
	fscale
	fstp st1
	fclex
	fst dword [out]
	fnstsw ax
	fstp st0
	and ax,0233h		; C1, PE, UE, OE, IE
	imul ebp,ebp,31
	add ebp,[out]
	imul ebp,ebp,31
	movzx eax,ax
	add ebp,eax
	loop a_loop
	inc word [rc]
	cmp word [rc],4
	jb a_rc
	mov eax,ebp
	call hex8
	call crlf
	; B
	fninit
	xor ebp,ebp
	mov cx,1500
b_loop:	call rand
	mov [ia],eax
	test cl,1
	jz b_f32
	test cl,2
	jz b_i16
	fild dword [ia]
	jmp b_st
b_i16:	fild word [ia]
	jmp b_st
b_f32:	test cl,4
	jz b_raw
	and eax,0807FFFFFh	; vary the exponent widely: 0, FF and the ones around 127
	mov ebx,[seed]
	shr ebx,9
	and ebx,0FFh
	shl ebx,23
	or eax,ebx
	mov [ia],eax
b_raw:	fclex
	fld dword [ia]
b_st:	fstp qword [out]
	fnstsw ax
	and ax,0233h
	imul ebp,ebp,31
	add ebp,[out]
	imul ebp,ebp,31
	add ebp,[out+4]
	imul ebp,ebp,31
	movzx eax,ax
	add ebp,eax
	loop b_loop
	mov eax,ebp
	call hex8
	call crlf
	mov ax,4c00h
	int 21h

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
msg_crlf:	db 13,10,"$"
	align 4
seed:	dd 0
ia:	dd 0
ib:	dd 0
ie:	dw 0
rc:	dw 0
cw:	dw 0
	align 8
out:	dq 0
'''
open(os.path.join(sys.argv[1],'fpc.asm'),'w').write(src)
