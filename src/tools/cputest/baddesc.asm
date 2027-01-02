; Invalid descriptors in interrupt and call gates, far JMP, CALL, RET and IRET. One line for each way to use the
; descriptor, one column for each access rights byte (in the header line): '-' accepted, with the CPL after it (for
; virtual 8086 mode the size of the frame), 'T' #TS, 'N' #NP, 'S' #SS, 'G' #GP, 'D' #DF, then the error code. '?'
; after it: the saved CS:EIP or SS:ESP is not that of the instruction, or the frame is wrong.
; Selector 48h is the code segment, the stack segment or the invalid descriptor. r0, r3: from CPL 0, 3.
; nasm -f bin -o BADDESC.COM baddesc.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 386
	org 100h
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	mov	[v86cs],ax
	shl	eax,4
	mov	[base],eax
	mov	si,gdt+8		; add the base of the program
	mov	cx,(gdtend-gdt)/8-1
.b:	cmp	si,gdt+50h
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
pm32:	mov	ax,38h
	mov	bx,10h
	mov	ds,bx
	ltr	ax
nextop:	mov	ax,10h
	mov	ds,ax
	mov	esi,[op]
	cmp	dword [esi],0
	je	near pmend
	mov	eax,[esi+4]
	mov	[col],eax
next:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2
	popfd
	mov	esi,[op]
	mov	ebx,[col]
	movzx	ecx,byte [ebx]
	cmp	cl,0ffh
	jne	.c
	add	dword [op],24
	jmp	nextop
.c:	inc	dword [col]
	xor	cl,[esi+8]
	; defaults: the gates are good
	mov	word [idt+32h*8],okr
	mov	word [idt+32h*8+2],48h
	mov	word [idt+32h*8+4],0ee00h
	mov	word [idt+6*8],okr
	mov	word [idt+6*8+2],48h
	mov	word [idt+6*8+4],8e00h
	mov	word [gdt+50h],okr
	mov	word [gdt+50h+2],48h
	mov	word [gdt+50h+4],0ec00h
	cmp	byte [esi+9],2
	je	.gate
	; descriptor 48h
	xor	eax,eax
	mov	edx,0cf0000h
	mov	dh,cl
	mov	ax,0ffffh
	test	cl,10h
	jz	.sys			; system descriptors: base 0
	mov	ebx,[base]
	shl	ebx,16
	or	eax,ebx
	mov	dl,[base+2]
	mov	bl,cl
	and	bl,1ch
	cmp	bl,14h
	jne	.sys
	mov	ax,0			; expand down
	and	edx,0f0ffffh
.sys:	mov	[gdt+48h],eax
	mov	[gdt+4ch],edx
	jmp	short .go
.gate:	mov	[idt+32h*8+5],cl	; the descriptor is a gate
	mov	[idt+6*8+5],cl
	mov	word [idt+32h*8+2],8
	mov	word [idt+6*8+2],8
.go:	jmp	near [esi]
pmend:	jmp	18h:rm16

%macro EXPECT 0
	mov	dword [expect],%%i
	mov	[expesp],esp
	%%i:
%endmacro
%macro RING3 0
	mov	dword [expect],%%i
	mov	dword [expesp],stack3
	push	dword 6bh
	push	dword stack3
	push	dword 2
	push	dword 23h
	push	dword %%i
	iretd
	%%i:
%endmacro
%macro V86 1
	mov	dword [expect],%1
	mov	dword [expesp],stackv
	push	dword 4444h		; GS
	push	dword 3333h		; FS
	push	dword 2222h		; DS
	push	dword 1111h		; ES
	push	dword [v86cs]
	push	dword stackv
	push	dword 23002h		; VM, IOPL 3
	push	dword [v86cs]
	push	dword %1
	iretd
%endmacro
o_int0:	EXPECT
	int	32h
o_int3:	RING3
	int	32h
o_ud0:	EXPECT
	db	0fh,0bh
o_ud3:	RING3
	db	0fh,0bh
o_v16:	mov	byte [idt+32h*8+5],0e6h
	mov	word [idt+32h*8],okv16
	V86	v_int
o_v32:	mov	word [idt+32h*8],okv32
	V86	v_int
o_vud:	mov	word [idt+6*8],okv32
	V86	v_ud
v_int:	int	32h
v_ud:	db	0fh,0bh
o_jmp:	EXPECT
	jmp	48h:okr
o_call:	EXPECT
	call	48h:okr
o_gjmp:	EXPECT
	jmp	50h:0
o_gc0:	EXPECT
	call	50h:0
o_gc3:	RING3
	call	50h:0
o_ret0:	push	dword 48h
	push	dword okr
	EXPECT
	retf
o_ret3:	push	dword 6bh
	push	dword stack3
	push	dword 4bh
	push	dword okr
	EXPECT
	retf
o_ire0:	push	dword 2
	push	dword 48h
	push	dword okr
	EXPECT
	iretd
o_ire3:	push	dword 6bh
	push	dword stack3
	push	dword 2
	push	dword 4bh
	push	dword okr
	EXPECT
	iretd
; the stack segment: ring 1 for the gates, SS1 is 49h
o_sint:	mov	word [idt+32h*8+2],28h
	RING3
	int	32h
o_sud:	mov	word [idt+6*8+2],28h
	RING3
	db	0fh,0bh
o_scal:	mov	word [gdt+50h+2],28h
	RING3
	call	50h:0
o_sret:	push	dword 4bh
	push	dword stack3
	push	dword 23h
	push	dword okr
	EXPECT
	retf
o_sre8:	push	dword 4bh
	push	dword stack3-8
	push	dword 0
	push	dword 0
	push	dword 23h
	push	dword okr
	EXPECT
	retf	8
o_sire:	push	dword 4bh
	push	dword stack3
	push	dword 2
	push	dword 23h
	push	dword okr
	EXPECT
	iretd

okr:	int	40h			; accepted
okv16:	mov	ebx,2
	jmp	short okv
okv32:	mov	ebx,4
okv:	mov	cx,ds			; must be null
	mov	ax,10h
	mov	ds,ax
	mov	eax,stack0
	sub	eax,esp
	mov	edx,esp
	mov	esi,vframe
	mov	edi,stack0
	mov	bh,' '
	or	cx,cx
	jz	.l
	mov	bh,'?'
.l:	movzx	ecx,bl
	sub	edi,ecx
	mov	cx,[esi]
	cmp	cx,[edi]
	je	.n
	mov	bh,'?'
.n:	add	esi,2
	cmp	esi,vfend
	jb	.l
	mov	bl,'-'
	jmp	short store

h40:	mov	ax,10h
	mov	ds,ax
	mov	eax,[esp+4]
	and	eax,3
	mov	ebx,' -'		; '-' and a space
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
hand:	mov	ax,10h
	mov	ds,ax
	mov	bl,[esp]
	mov	bh,'?'
	mov	eax,[esp+4]
	mov	edx,[esp+8]
	cmp	edx,[expect]
	jne	store
	lea	edx,[esp+20]
	test	byte [esp+12],3
	jnz	.o
	test	byte [esp+18],2
	jz	.s
.o:	mov	edx,[esp+20]
.s:	cmp	edx,[expesp]
	jne	store
	mov	bh,' '
store:	mov	edi,[res]
	mov	[edi],bx
	mov	[edi+2],ax
	add	dword [res],4
	jmp	next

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
	mov	fs,ax
	mov	gs,ax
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
	mov	bp,[si+4]		; header: the access rights
	mov	cx,14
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
	mov	cx,4
.hs:	mov	dl,' '
	call	chr
	loop	.hs
	jmp	.h
.he:	call	crlf
.same:	lea	bx,[si+10]
	mov	cx,14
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
	mov	ax,[di+2]
	shl	ax,4
	mov	cx,3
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

; access rights: code segments, stack segments, gates
cols_c:	db	9ah,0fah,9eh,0feh,1ah,7ah,12h,0,80h,82h,8bh,8eh,90h,92h,0f2h,0ffh
cols_s:	db	92h,96h,90h,9ah,9eh,12h,10h,1ah,0,80h,82h,8bh,0f2h,0ffh
cols_g:	db	8eh,8fh,86h,87h,0eh,06h,05h,0,80h,81h,82h,83h,84h,89h,8bh,8ch,8dh,9eh,0ffh
	align 4
%macro O 5
%%a:	dd	%1,%2
	db	%3,%4,%5
	times 24-($-%%a) db ' '
%endmacro
ops:	O	o_int0,cols_c,0,0,'int r0'
	O	o_int3,cols_c,0,0,'int r3'
	O	o_ud3,cols_c,0,0,'#UD r3'
	O	o_v32,cols_c,0,0,'int V86'
	O	o_v16,cols_c,0,0,'int V86 286'
	O	o_vud,cols_c,0,0,'#UD V86'
	O	o_jmp,cols_c,0,0,'jmp r0'
	O	o_call,cols_c,0,0,'call r0'
	O	o_gjmp,cols_c,0,0,'jmp gate r0'
	O	o_gc0,cols_c,0,0,'call gate r0'
	O	o_gc3,cols_c,0,0,'call gate r3'
	O	o_ret0,cols_c,0,0,'retf r0'
	O	o_ret3,cols_c,0,0,'retf to r3'
	O	o_ire0,cols_c,0,0,'iret r0'
	O	o_ire3,cols_c,0,0,'iret to r3'
	O	o_sint,cols_s,20h,1,'SS int'
	O	o_sud,cols_s,20h,1,'SS #UD'
	O	o_scal,cols_s,20h,1,'SS call gate'
	O	o_sret,cols_s,60h,1,'SS retf'
	O	o_sre8,cols_s,60h,1,'SS retf 8'
	O	o_sire,cols_s,60h,1,'SS iret'
	O	o_int0,cols_g,0,2,'gate int r0'
	O	o_int3,cols_g,60h,2,'gate int r3'
	O	o_ud0,cols_g,0,2,'gate #UD'
	dd	0
vframe:	dw	4444h,3333h,2222h,1111h
v86cs:	dw	0
	dw	stackv
vfend:	dw	0
	align 8
gdt:	dq	0
	dq	00409b000000ffffh	; 08 32-bit code
	dq	00c093000000ffffh	; 10 data
	dq	00009b000000ffffh	; 18 16-bit code
	dq	0040fb000000ffffh	; 20 code, DPL 3
	dq	0040bb000000ffffh	; 28 code, DPL 1
	dq	000093000000ffffh	; 30 data, 16-bit
	dw	67h,tss,8900h,0		; 38 TSS
	dq	004093000000ffffh	; 40
	dq	004093000000ffffh	; 48 the descriptor of the test
	dw	0,48h,0ec00h,0		; 50 call gate
	dq	004093000000ffffh	; 58
	dq	004093000000ffffh	; 60
	dq	0040f3000000ffffh	; 68 data, DPL 3
gdtend:
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 8 dq 0
	dw	df,8,8e00h,0
	dq	0
	dw	ts,8,8e00h,0
	dw	np,8,8e00h,0
	dw	st,8,8e00h,0
	dw	gp,8,8e00h,0
	times 50 dq 0
	dw	h40,8,0ee00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
	align 4
base:	dd	0
op:	dd	ops
col:	dd	0
res:	dd	results
expect:	dd	0
expesp:	dd	0
tss:	dd	0,stack0,10h,stack1,49h
	times 20 dd 0
	dd	680000h
	align 4
	times 128 dd 0
stack0:	times 64 dd 0
stack1:	times 64 dd 0
stack3:	times 64 dd 0
stackv:	dd 0
results: times 24*18*4 db 0
