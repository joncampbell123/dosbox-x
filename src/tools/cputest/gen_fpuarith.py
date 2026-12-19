#!/usr/bin/env python3
# x87 FADD/FSUB/FSUBR/FMUL/FDIV/FDIVR on special operands (FPA.COM, real mode, needs an FPU),
# all exceptions masked: every pair of a table of doubles (normal, zero and -0, infinities,
# QNaN and SNaN, huge, tiny, subnormal) through the register form (FxxxP ST1,ST), and every
# double with a table of floats (normal, -0, infinity, subnormal, huge, tiny, QNaN) through
# the memory form (Fxxx dword). The result bits (FSTP qword) and the status word (C1, the
# exception flags) after each, from FCLEX, go into one checksum per operation and form.
# Then FLD ST(i) of each double: from a valid register, onto a full stack, from an empty one.
# usage: gen_fpuarith.py outdir  (writes fpa.asm there; build.sh assembles it with nasm)
import os,sys
ops=['fadd','fsub','fsubr','fmul','fdiv','fdivr']
# NASM's FxxxP ST1,ST0 are the 0xDE forms
body=[]
for k,op in enumerate(ops):
    body.append(r'''	xor si,si
r%(k)d_i:	xor di,di
r%(k)d_j:	fclex
	fld qword [dv+si]
	fld qword [dv+di]
	%(op)sp st1,st0
	call acc
	add di,8
	cmp di,DVN*8
	jb r%(k)d_j
	add si,8
	cmp si,DVN*8
	jb r%(k)d_i
	call outsum
	xor si,si
m%(k)d_i:	xor di,di
m%(k)d_j:	fclex
	fld qword [dv+si]
	%(op)s dword [fv+di]
	call acc
	add di,4
	cmp di,FVN*4
	jb m%(k)d_j
	add si,8
	cmp si,DVN*8
	jb m%(k)d_i
	call outsum
''' % {'k':k,'op':op})
src = r'''	cpu 386
	org 100h
	fninit
	xor ebp,ebp
''' + ''.join(body) + r'''	; FLD ST(i): every value copied from ST(1) and ST(2), and with a full stack (overflow) and
	; from an empty register; the stored copies and status words
	xor si,si
s_i:	fninit
	fclex
	fld qword [dv+si]
	fld1
	fld st1
	call acc
	fld st1
	call acc
	fstp st0
	fstp st0
	fld st0
	call acc
	fninit
	mov cx,8
s_full:	fld qword [dv+si]
	loop s_full
	fclex
	fld st3
	call acc
	fninit
	fld qword [dv+si]
	ffree st1
	fclex
	fld st1
	call acc
	add si,8
	cmp si,DVN*8
	jb s_i
	call outsum
	mov ax,4c00h
	int 21h

; result and status word of the operation into ebp
acc:	fstp qword [out]
	fnstsw ax
	and ax,027Fh
	imul ebp,ebp,31
	add ebp,[out]
	imul ebp,ebp,31
	add ebp,[out+4]
	imul ebp,ebp,31
	movzx eax,ax
	add ebp,eax
	ret
; print ebp, a space (a line break after every second), start again
outsum:	mov eax,ebp
	call hex8
	inc byte [cnt]
	test byte [cnt],1
	jnz .sp
	mov dx,msg_crlf
	mov ah,9
	int 21h
	jmp .z
.sp:	mov dl,' '
	mov ah,2
	int 21h
.z:	xor ebp,ebp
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
cnt:	db 0
	align 8
out:	dq 0
dv:	dq 1.5, -2.25, 0.0, -0.0, __Infinity__, -__Infinity__, __QNaN__
	dq 0x7FF4000000000000	; SNaN
	dq 1.0e300, -1.0e-300, 4.9e-324, 3.0e-310, 123456789.0, 0.1, 7.0
DVN	equ ($-dv)/8
fv:	dd 1.5, -0.0, 0.0, __Infinity__, 1.0e-40, 3.4e38, -1.0e-30, __QNaN__, 7.0
FVN	equ ($-fv)/4
'''
open(os.path.join(sys.argv[1],'fpa.asm'),'w').write(src)
