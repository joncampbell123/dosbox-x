; The I/O permission bitmap and the limit of the TSS, at CPL 3 and in virtual 8086 mode with IOPL 0.
; One line for each access, one column for each limit (in the header line): '-' allowed, 'G' #GP(0), '?' after it if
; the error code is not 0, other letters for other exceptions. "b", "w", "d" and the port, "@" and the offset of the
; bitmap if it is not 68h. Bit 2B3h of the bitmap is set, the others are 0. "int" is INT 61h in virtual 8086 mode
; with CR4.VME=1 and the interrupt redirection bitmap below the I/O permission bitmap (only if the CPU has VME).
; nasm -f bin -o IOLIM.COM iolim.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 586
	org 100h
	bits 16
	pushfd				; VME?
	pop	eax
	mov	ebx,eax
	xor	eax,200000h
	push	eax
	popfd
	pushfd
	pop	eax
	push	ebx
	popfd
	xor	eax,ebx
	test	eax,200000h
	jz	.novme
	mov	eax,1
	cpuid
	test	dl,2
	jz	.novme
	mov	byte [vme],1
.novme:	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	mov	[v86cs],ax
	push	es
	push	word 0
	pop	es
	mov	ebx,[es:61h*4]
	mov	[old61],ebx
	mov	word [es:61h*4],v_hlt
	mov	[es:61h*4+2],ax
	pop	es
	shl	eax,4
	mov	si,gdt+8		; add the base of the program
	mov	cx,(gdtend-gdt)/8-1
.b:	mov	edx,eax
	add	dx,[si+2]
	jnc	.c
	add	edx,10000h
.c:	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
	add	si,8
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
	cmp	byte [vme],0
	je	nextop
	mov	eax,cr4
	or	al,1
	mov	cr4,eax
nextop:	mov	dword [col],limits
next:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	mov	esi,[op]
	cmp	dword [esi],0
	je	near pmend
	mov	ebx,[col]
	movzx	ecx,byte [ebx]
	push	dword 2
	popfd				; NT may be set
	jecxz	.eol
	inc	dword [col]
	test	byte [esi+7],2
	jz	.run
	cmp	byte [vme],0
	jne	.run
.eol:	add	dword [op],20
	jmp	nextop
.run:	mov	al,89h
	test	byte [esi+7],4
	mov	dword [tss+4],stack0
	jz	.t
	mov	al,81h
	mov	word [tss+2],stack0	; SS0:SP0 of a 16-bit TSS
	mov	word [tss+4],10h
.t:	mov	[gdt+38h+5],al
	mov	[gdt+38h],cl
	movzx	eax,word [esi+4]
	mov	[tss+66h],ax
	mov	ax,38h
	ltr	ax
	movzx	eax,word [esi+8]
	mov	edx,eax
	mov	edi,buf
	mov	ebx,[esi]
	mov	[expect],ebx
	mov	ch,[esi+7]
	cmp	ebx,i_r2
	jne	.x
	mov	dword [expect],i_r2i
.x:	mov	esi,buf
	test	ch,1
	mov	ecx,0
	jnz	.v86
	push	dword 6bh
	push	dword stack3
	push	dword 2
	push	dword 23h
	push	ebx
	mov	ax,6bh
	mov	es,ax
	mov	ds,ax
	iretd
.v86:	xor	eax,eax
	push	eax
	push	eax
	push	dword [v86cs]
	push	dword [v86cs]
	push	dword [v86cs]
	push	dword stack3
	push	dword 20002h
	push	dword [v86cs]
	push	ebx
	iretd
pmend:	cmp	byte [vme],0
	je	.n
	mov	eax,cr4
	and	al,0feh
	mov	cr4,eax
.n:	jmp	18h:rm16

; an access that is allowed goes on to HLT, which is #GP(0) at another EIP
i_b:	in	al,dx
	hlt
i_w:	in	ax,dx
	hlt
i_d:	in	eax,dx
	hlt
i_ob:	out	dx,al
	hlt
i_sb:	insb
	hlt
i_sd:	insd
	hlt
i_os:	outsb
	hlt
i_r0:	rep insb			; ECX is 0
	hlt
i_r2:	mov	cl,2
i_r2i:	rep outsb
	hlt
	bits 16
v_b:	in	al,dx
	hlt
v_w:	in	ax,dx
	hlt
v_int:	int	61h
v_hlt:	hlt
	bits 32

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
	mov	bh,' '
	cmp	dword [esp+4],0
	je	.e
	mov	bh,'?'
.e:	cmp	bl,'G'
	jne	.s
	mov	edx,[esp+8]
	cmp	edx,[expect]
	je	.s
	mov	bl,'-'
.s:	mov	edi,[res]
	mov	[edi],bx
	add	dword [res],2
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
	lidt	[rmidt]
	mov	ss,[oldss]
	mov	sp,[oldsp]
	xor	ax,ax
	mov	es,ax
	mov	fs,ax
	mov	gs,ax
	mov	eax,[old61]
	mov	[es:61h*4],eax
	sti
	mov	cx,10
.sp:	mov	dl,' '
	call	chr
	loop	.sp
	mov	bx,limits
.h:	mov	ah,[bx]
	or	ah,ah
	jz	.he
	inc	bx
	mov	cx,2
	call	hex
	mov	dl,' '
	call	chr
	jmp	.h
.he:	call	crlf
	mov	di,results
	mov	si,ops
.l:	cmp	dword [si],0
	je	.end
	test	byte [si+7],2
	jz	.p
	cmp	byte [vme],0
	je	.nx
.p:	lea	bx,[si+10]
	mov	cx,10
.t:	mov	dl,[bx]
	inc	bx
	call	chr
	loop	.t
	mov	cx,NLIM
.r:	mov	dl,[di]
	call	chr
	mov	dl,[di+1]
	call	chr
	mov	dl,' '
	call	chr
	add	di,2
	loop	.r
	call	crlf
.nx:	add	si,20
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

limits:	db	63h,64h,65h,66h,67h,68h,0bbh,0bch,0bdh,0beh,0bfh,0cbh,0cch,0cdh,0dfh,0ffh
NLIM	equ $-limits
	db	0
	align 4
; code, offset of the bitmap, flags (1 virtual 8086 mode, 2 needs VME, 4 16-bit TSS), port, name
%macro O 5
%%a:	dd	%1
	dw	%2
	db	0,%3
	dw	%4
	db	%5
	times 20-($-%%a) db ' '
%endmacro
ops:	O	i_b,68h,0,2a0h,'b 2A0'		; byte BCh of the TSS
	O	i_b,68h,0,2a7h,'b 2A7'
	O	i_b,68h,0,2a8h,'b 2A8'
	O	i_b,68h,0,2b3h,'b 2B3'
	O	i_w,68h,0,2a6h,'w 2A6'
	O	i_w,68h,0,2a7h,'w 2A7'
	O	i_w,68h,0,2b2h,'w 2B2'
	O	i_w,68h,0,2b4h,'w 2B4'
	O	i_d,68h,0,2a4h,'d 2A4'
	O	i_d,68h,0,2a5h,'d 2A5'
	O	i_d,68h,0,2b0h,'d 2B0'
	O	i_ob,68h,0,2a0h,'out b 2A0'
	O	i_sb,68h,0,2a0h,'insb 2A0'
	O	i_sd,68h,0,2a5h,'insd 2A5'
	O	i_os,68h,0,2a0h,'outsb 2A0'
	O	i_r0,68h,0,2a0h,'rep 0 2A0'
	O	i_r2,68h,0,2a0h,'rep 2 2A0'
	O	v_b,68h,1,2a0h,'V86 b 2A0'
	O	v_w,68h,1,2a7h,'V86 w 2A7'
	O	i_b,10h,0,2a0h,'b @10'		; byte 64h
	O	i_b,12h,0,2a0h,'b @12'		; byte 66h, the offset of the bitmap
	O	i_b,0,0,2a0h,'b @0'
	O	i_b,0ffffh,0,2a0h,'b @FFFF'
	O	i_b,68h,4,2a0h,'b 286 TSS'
	O	v_int,68h,3,0,'int @68'		; byte 54h
	O	v_int,0e0h,3,0,'int @E0'	; byte CCh
	O	v_int,1fh,3,0,'int @1F'
	dd	0
	align 8
gdt:	dq	0
	dq	00409b000000ffffh	; 08 32-bit code
	dq	00c093000000ffffh	; 10 data
	dq	00009b000000ffffh	; 18 16-bit code
	dq	0040fb000000ffffh	; 20 code, DPL 3
	dq	004093000000ffffh	; 28
	dq	000093000000ffffh	; 30 data, 16-bit
	dw	67h,tss,8900h,0		; 38 TSS
	times 5 dq 004093000000ffffh	; 40-60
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
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
	align 4
v86cs:	dd	0
old61:	dd	0
op:	dd	ops
col:	dd	0
res:	dd	results
expect:	dd	0
buf:	dd	0
vme:	db	0
	align 4
tss:	dd	0,stack0,10h
	times 0beh-($-tss) db 0
	db	8			; port 2B3h
	times 140h-($-tss) db 0
	times 128 dd 0
stack0:	times 64 dd 0
stack3:	dd 0
results: times 27*NLIM*2 db 0
