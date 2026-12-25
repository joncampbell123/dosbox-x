; The limit of the TSS when an interrupt or a call gate reads SS:ESP of the inner level from it, at CPL 3.
; One line for each way and level, one column for each limit (in the header line): '-' accepted, with the new CPL,
; 'T' #TS, 'G' #GP, 'D' #DF and the error code. '?' after it: the saved EIP or ESP is not that of the instruction.
; The exceptions go through gates to a conforming segment, which stay at CPL 3 and need no stack of the TSS.
; nasm -f bin -o TSSLIM.COM tsslim.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 386
	org 100h
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	si,gdt+8		; add the base of the program
	mov	cx,(gdtend-gdt)/8-1
.b:	cmp	si,gdt+50h
	je	.g
	cmp	si,gdt+58h
	je	.g
	mov	edx,eax
	add	dx,[si+2]
	jnc	.c
	add	edx,10000h
.c:	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
.g:	add	si,8
	loop	.b
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	add	eax,idt
	mov	[idtr+2],eax
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm32

	bits 32
pm32:	mov	ax,10h
	mov	ds,ax
nextop:	mov	esi,[op]
	cmp	dword [esi],0
	je	near pmend
	mov	eax,[esi+4]
	mov	[col],eax
next:	mov	ax,10h			; also the entry of the second task
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2
	popfd
	clts
	mov	esi,[op]
	mov	ebx,[col]
	movzx	ecx,byte [ebx]
	cmp	cl,0ffh
	jne	.c
	add	dword [op],24
	jmp	nextop
.c:	inc	dword [col]
	mov	ax,[esi+8]		; the code segment of the level
	mov	[idt+32h*8+2],ax
	mov	[idt+6*8+2],ax
	mov	[gdt+50h+2],ax
	; TR
	mov	byte [gdt+48h+5],89h
	mov	al,[esi+10]
	mov	[gdt+38h+5],al
	mov	[gdt+38h],cl
	mov	esi,tss32
	cmp	al,89h
	je	.t
	mov	esi,tss16
.t:	mov	edi,tss
	mov	ecx,26
	cld
	rep	movsd
	mov	ax,38h
	ltr	ax
	mov	esi,[op]
	mov	eax,[esi]
	mov	dword [expect],eax
	push	dword 6bh
	push	dword stack3
	push	dword 2
	push	dword 23h
	push	eax
	iretd
pmend:	jmp	18h:rm16

o_int:	int	32h
o_ud:	db	0fh,0bh
o_call:	call	50h:0

; accepted, at the new level
okr:	mov	ax,6bh
	mov	ds,ax
	mov	ax,cs
	and	eax,3
	mov	bx,' -'
	xchg	bl,bh
	jmp	short store

%macro H 2
%1:	push	byte %2
	jmp	short hand
%endmacro
	H	ts,'T'
	H	np,'N'
	H	st,'S'
	H	gp,'G'
	H	df,'D'
hand:	mov	ax,6bh			; at CPL 3
	mov	ds,ax
	mov	bl,[esp]
	mov	bh,'?'
	mov	eax,[esp+4]
	mov	edx,[esp+8]
	cmp	edx,[expect]
	jne	store
	lea	edx,[esp+20]
	cmp	edx,stack3
	jne	store
	mov	bh,' '
store:	mov	edi,[res]
	mov	[edi],bx
	mov	[edi+2],ax
	add	dword [res],4
	jmp	58h:0			; task gate, back to CPL 0

	bits 16
rm16:	mov	ax,30h			; real mode limits
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0f6h
	mov	cr0,eax
	db	0eah
	dw	real
retcs:	dw	0
real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	lidt	[rmidt]
	mov	ss,[oldss]
	mov	sp,[oldsp]
	sti
	xor	ebp,ebp
	mov	di,results
	mov	si,ops
.l:	cmp	dword [si],0
	je	.end
	cmp	bp,[si+4]
	je	.same
	mov	bp,[si+4]		; header: the limits
	mov	cx,10
.sp:	mov	dl,' '
	call	chr
	loop	.sp
	mov	bx,bp
.h:	mov	ah,[bx]
	cmp	ah,0ffh
	je	.he
	inc	bx
	mov	cx,2
	call	hex
	mov	cx,3
.hs:	mov	dl,' '
	call	chr
	loop	.hs
	jmp	.h
.he:	call	crlf
.same:	lea	bx,[si+11]
	mov	cx,10
.t:	mov	dl,[bx]
	inc	bx
	call	chr
	loop	.t
	mov	bx,bp
.r:	cmp	byte [bx],0ffh
	je	.re
	inc	bx
	mov	dl,[di]
	call	chr
	mov	ah,[di+2]
	mov	cx,2
	call	hex
	mov	dl,[di+1]
	call	chr
	mov	dl,' '
	call	chr
	add	di,4
	jmp	.r
.re:	call	crlf
	add	si,24
	jmp	.l
.end:	mov	ax,4c00h
	int	21h

crlf:	mov	dl,13
	call	chr
	mov	dl,10
chr:	push	ax
	mov	ah,2
	int	21h
	pop	ax
	ret
hex:	rol	ax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	call	chr
	pop	ax
	loop	hex
	ret

lim32:	db	0,3,4,7,8,9,0ah,0bh,0ch,0fh,10h,11h,12h,13h,14h,17h,18h,19h,1ah,1bh,1ch,67h,0ffh
lim16:	db	0,1,2,3,4,5,6,7,8,9,0ah,0bh,0ch,0dh,0eh,0fh,2bh,0ffh
	align 4
%macro O 5
%%a:	dd	%1,%2
	dw	%3
	db	%4,%5
	times 24-($-%%a) db ' '
%endmacro
ops:	O	o_int,lim32,8,89h,'int 0'
	O	o_int,lim32,28h,89h,'int 1'
	O	o_int,lim32,60h,89h,'int 2'
	O	o_ud,lim32,8,89h,'#UD 0'
	O	o_ud,lim32,60h,89h,'#UD 2'
	O	o_call,lim32,8,89h,'call 0'
	O	o_call,lim32,28h,89h,'call 1'
	O	o_call,lim32,60h,89h,'call 2'
	O	o_int,lim16,8,81h,'286 int 0'
	O	o_int,lim16,28h,81h,'286 int 1'
	O	o_int,lim16,60h,81h,'286 int 2'
	O	o_call,lim16,8,81h,'286 cal 0'
	O	o_call,lim16,28h,81h,'286 cal 1'
	O	o_call,lim16,60h,81h,'286 cal 2'
	dd	0
	align 8
gdt:	dq	0
	dq	00409b000000ffffh	; 08 32-bit code
	dq	00c093000000ffffh	; 10 data
	dq	00009b000000ffffh	; 18 16-bit code
	dq	0040fb000000ffffh	; 20 code, DPL 3
	dq	0040bb000000ffffh	; 28 code, DPL 1
	dq	000093000000ffffh	; 30 data, 16-bit
	dw	67h,tss,8900h,0		; 38 TSS of the test
	dq	00409f000000ffffh	; 40 conforming code
	dw	67h,tss2,8900h,0	; 48 TSS to come back
	dw	okr,8,0ec00h,0		; 50 call gate
	dw	0,48h,0e500h,0		; 58 task gate
	dq	0040db000000ffffh	; 60 code, DPL 2
	dq	0040f3000000ffffh	; 68 data, DPL 3
	dq	0040b3000000ffffh	; 70 data, DPL 1
	dq	0040d3000000ffffh	; 78 data, DPL 2
gdtend:
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 6 dq 0
	dw	okr,8,8e00h,0
	dq	0
	dw	df,40h,8e00h,0
	dq	0
	dw	ts,40h,8e00h,0
	dw	np,40h,8e00h,0
	dw	st,40h,8e00h,0
	dw	gp,40h,8e00h,0
	times 36 dq 0
	dw	okr,8,0ee00h,0		; 32h
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
	align 4
op:	dd	ops
col:	dd	0
res:	dd	results
expect:	dd	0
tss32:	dd	0,stack0,10h,stack1,71h,stack2,7ah
	times 18 dd 0
	dd	680000h
tss16:	dw	0,stack0,10h,stack1,71h,stack2,7ah
	times 52-7 dw 0
tss:	times 26 dd 0
tss2:	dd	0,stack0,10h
	times 5 dd 0
	dd	next,2,0,0,0,0,stack0,0,0,0
	dd	10h,8,10h,10h,0,0,0
	dd	680000h
	times 128 dd 0
stack0:	times 64 dd 0
stack1:	times 64 dd 0
stack2:	times 64 dd 0
stack3:	dd 0
results: times 14*22*4 db 0
