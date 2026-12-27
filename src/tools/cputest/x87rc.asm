; FADD, FSUB, FSUBR, FMUL, FDIV, FDIVR and FSQRT of random doubles with a precision of 53 bits, in all four rounding
; directions: a line with the control word, the instruction, and a checksum of 4000 results and their exception flags.
; A host that calculates with doubles can do this exactly.
	org 100h
	cpu 386
	bits 16
%define N 4000
	mov bp,cws
cwloop:
	mov si,ops
oploop:
	mov dword [seed],2463534242
	mov dword [hash],0
	mov cx,N
one:
	mov di,a
	call random
	mov di,b
	call random
	and byte [a+7],7Fh		; positive, for FSQRT
	fninit
	fldcw [bp]
	fld qword [a]
	call [si]
	fnstsw [w]
	fstp qword [r]
	mov eax,[hash]
	add eax,[r]
	imul eax,eax,16777619
	xor eax,[r+4]
	rol eax,7
	mov bx,[w]
	and bx,3Dh			; not DE
	add ax,bx
	mov [hash],eax
	loop one
	movzx eax,word [bp]
	call hex
	movzx eax,word [si+2]
	call hex
	mov eax,[hash]
	call hex
	mov dl,13
	call putc
	mov dl,10
	call putc
	add si,4
	cmp si,ops_end
	jb oploop
	add bp,2
	cmp bp,cws_end
	jb cwloop
	mov ax,4C00h
	int 21h

; a double at DI, 2^-16 to 2^16
random:
	call next
	mov [di],eax
	call next
	mov ebx,eax
	and eax,800FFFFFh
	shr ebx,8
	and ebx,1Fh
	add ebx,1023-16
	shl ebx,20
	or eax,ebx
	mov [di+4],eax
	ret
next:
	mov eax,[seed]
	mov edx,eax
	shl edx,13
	xor eax,edx
	mov edx,eax
	shr edx,17
	xor eax,edx
	mov edx,eax
	shl edx,5
	xor eax,edx
	mov [seed],eax
	ret

hex:	; EAX and a space
	mov cx,8
.l:	rol eax,4
	push eax
	and al,15
	cmp al,10
	sbb al,69h
	das
	mov dl,al
	call putc
	pop eax
	loop .l
	mov dl,' '
putc:	push eax
	mov ah,2
	int 21h
	pop eax
	ret

i0:	fadd qword [b]
	ret
i1:	fsub qword [b]
	ret
i2:	fsubr qword [b]
	ret
i3:	fmul qword [b]
	ret
i4:	fdiv qword [b]
	ret
i5:	fdivr qword [b]
	ret
i6:	fsqrt
	ret

	align 4
ops:	dw i0,0, i1,1, i2,2, i3,3, i4,4, i5,5, i6,6
ops_end:
cws:	dw 27Fh,67Fh,0A7Fh,0E7Fh
cws_end:
	align 4
a:	dq 0
b:	dq 0
r:	dq 0
seed:	dd 0
hash:	dd 0
w:	dw 0
