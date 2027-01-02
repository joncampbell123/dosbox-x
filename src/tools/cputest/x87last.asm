; The x87 pointers to the last instruction and memory operand (FIP, FCS, FDP, FDS) and FOP: which
; instructions update them. Each case loads an environment with known pointers, runs an instruction or
; a few, and stores the environment. Each line has the offsets of the (first) instruction and of its
; operand (0: none), then the last four dwords of the environment. First in real mode, then in 16-bit
; protected mode with two cases in a 32-bit code segment; each with all exceptions masked and then with
; the zero divide exception unmasked, for which the dynamic cores do not use the host FPU.
	org 100h
	cpu 586
	bits 16
NOMEM	equ 0
CODE32	equ 32
%macro T 3+		; name, operand offset (0: none), instruction
	call	prepare
%%i:	%3
	o32 fnstenv [buf]
	mov	ax,%%i
	mov	bx,%2
	mov	dx,%%n
	call	show
	jmp	%%e
%%n:	db	%1,'$'
%%e:
%endmacro

%define ENV32 o32 fnstenv [buf]
%macro S 3		; first instruction, operand offset, name
	ENV32
	mov	ax,%1
	mov	bx,%2
	mov	dx,%%n
	call	show
	jmp	%%e
%%n:	db	%3,'$'
%%e:
%endmacro

	cld
	mov	ax,cs
	add	ax,1000h
	mov	es,ax		; another segment for the ES cases
	mov	[esval],ax
	mov	[farp+2],ax
	call	tests
	mov	word [cwval],037Bh
	call	tests
	mov	word [cwval],037Fh
	; the same in 16-bit protected mode
	xor	eax,eax
	mov	ax,cs
	shl	eax,4
	mov	[gdt+8+2],ax
	mov	[gdt+16+2],ax
	mov	[gdt+CODE32+2],ax
	mov	ebx,eax
	shr	ebx,16
	mov	[gdt+8+4],bl
	mov	[gdt+16+4],bl
	mov	[gdt+CODE32+4],bl
	add	eax,10000h
	mov	[gdt+24+2],ax
	mov	ebx,eax
	shr	ebx,16
	mov	[gdt+24+4],bl
	sub	eax,10000h
	add	eax,gdt
	mov	[gdtr+2],eax
	mov	[rjmp+3],cs
	cli
	lgdt	[gdtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:.pm
.pm:	mov	ax,16
	mov	ds,ax
	mov	ss,ax
	mov	ax,24
	mov	es,ax
	mov	word [esval],24
	mov	word [farp+2],24
	call	tests
	call	tests32
	mov	word [cwval],037Bh
	call	tests
	call	tests32
	mov	eax,cr0
	and	al,0FEh
	mov	cr0,eax
rjmp:	jmp	0:.rm
.rm:	mov	ax,cs
	mov	ds,ax
	mov	ss,ax
	mov	es,ax
	sti
	mov	di,[outq]
	mov	byte [di],'$'
	mov	dx,outbuf
	mov	ah,9
	int	21h
	mov	ax,4c00h
	int	21h

tests:
	T "none           ",NOMEM,nop
	T "fld1           ",NOMEM,fld1
	T "fnop           ",NOMEM,fnop
	T "fxch           ",NOMEM,fxch st1
	T "fadd st,st1    ",NOMEM,fadd st0,st1
	T "faddp          ",NOMEM,faddp st1,st0
	T "fchs           ",NOMEM,fchs
	T "ffree          ",NOMEM,ffree st7
	T "fincstp        ",NOMEM,fincstp
	T "fcompp         ",NOMEM,fcompp
	T "fnstsw ax      ",NOMEM,fnstsw ax
	T "fnclex         ",NOMEM,fnclex
	T "wait           ",NOMEM,wait
	T "fnstcw m       ",mem,fnstcw [mem]
	T "fnstsw m       ",mem,fnstsw [mem]
	T "fldcw m        ",cwv,fldcw [cwv]
	T "fld m32        ",mem,fld dword [mem]
	T "fld m64        ",mem,fld qword [mem]
	T "fld m80        ",mem,fld tword [mem]
	T "fild m16       ",mem,fild word [mem]
	T "fild m64       ",mem,fild qword [mem]
	T "fst m32        ",tmp,fst dword [tmp]
	T "fstp m80       ",tmp,fstp tword [tmp]
	T "fistp m32      ",tmp,fistp dword [tmp]
	T "fbstp          ",tmp,fbstp [tmp]
	T "fadd m32       ",mem,fadd dword [mem]
	T "fcom m64       ",mem,fcom qword [mem]
	mov	bx,mem-4
	mov	si,4
	T "fld [bx+si]    ",mem,fld dword [bx+si]
	mov	bp,mem-3
	T "fld [bp+3]     ",mem,fld dword [bp+3]
	mov	bp,mem
	T "fld ds:[bp]    ",mem,fld dword [ds:bp]
	T "fld es:[]      ",mem,fld dword [es:mem]
	mov	edi,(mem-$$+100h)/4
	T "fld [edi*4]    ",mem,fld dword [edi*4]
	T "fld cs:[]      ",mem,fld dword [cs:mem]
	; an instruction without operand after one with an operand, seen from the first one
	; several instructions, the pointers are those of the last one that changes them
	call	prepare
.s1:	fld	dword [mem]
	fchs
	S .s1,mem,"fld m, fchs    "
	call	prepare
.s2:	fld	dword [mem]
	fnstsw	[tmp]
	S .s2,mem,"fld m, fnstsw  "
	call	prepare
.s3:	fld	dword [mem]
	o32 fnstenv [img]
	fld	qword [mem+8]
	S .s3,mem,"fnstenv, fld m "
	call	prepare
.s4:	fld	dword [mem]
	o32 fnstenv [img]
	fchs
	S .s4,mem,"fnstenv, fchs  "
	call	prepare
.s5:	fld	dword [mem]
	fldcw	[cwval]
	fnstcw	[tmp]
	fnclex
	wait
	fchs
	S .s5,mem,"fldcw, .., fchs"
	; a segment register that changes between two operands
	call	prepare
	mov	ax,ds
.s6:	fld	dword [es:mem]
	mov	es,ax
	fst	dword [es:tmp]
	mov	es,[esval]
	S .s6,tmp,"mov es         "
	call	prepare
.s7:	fld	dword [es:mem]
	push	ds
	pop	es
	fst	dword [es:tmp]
	mov	es,[esval]
	S .s7,tmp,"pop es         "
	call	prepare
.s8:	fld	dword [es:mem]
	les	di,[farp]
	fst	dword [es:di]
	S .s8,tmp,"les            "
	call	prepare
	mov	ax,ds
.s9:	fst	dword [es:tmp]
	mov	es,ax
	mov	es,[esval]
	S .s9,tmp,"mov es after it"
	; stack operands
	mov	bp,sp
	sub	sp,16
	call	prepare
.sa:	fst	dword [bp-8]
	S .sa,NOMEM,"fst [bp-8]     "
	mov	ebp,esp
	call	prepare
.sb:	fst	dword [ebp+4]
	S .sb,NOMEM,"fst [ebp+4]    "
	call	prepare
.sc:	fst	dword [esp+4]
	S .sc,NOMEM,"fst [esp+4]    "
	call	prepare
	mov	eax,4
.sd:	fst	dword [esp+eax*2]
	S .sd,NOMEM,"fst [esp+eax*2]"
	add	sp,16
	; an exception: the zero divide (unmasked in the second round). A PC raises IRQ 13 for it, so
	; interrupts are off until FNCLEX has taken that back
	pushf
	cli
	call	prepare
.se:	fdiv	dword [zero]
	fnstsw	[tmp]
	S .se,zero,"fdiv 0, fnstsw "
	fnclex
	popf
	call	prepare
.sf:	fnsave	[big]
	fld1
	S .sf,NOMEM,"fnsave, fld1   "
	; the loop runs the same block again, the last time it ends elsewhere
	call	prepare
	mov	cx,3
.sg:	fld	dword [mem]
	fstp	dword [tmp]
	loop	.sg
	S .sg,tmp,"loop           "
	ret

%define ENV32
tests32:
	call	prepare
	call	CODE32:c32a
	S c32a,mem,"32-bit, fld m  "
	call	prepare
	call	CODE32:c32b
	S c32b,tmp,"32-bit, 2 instr"
	ret
	bits 32
c32a:	fld	dword [mem]
	fnstenv	[buf]
	o16 retf
c32b:	fld	dword [mem]
	a16 fst	dword [es:tmp]
	fchs
	fnstenv	[buf]
	o16 retf
	bits 16
prepare:
	fninit
	fld1
	fld1
	fldpi
	o32 fnstenv [img]
	mov	ax,[cwval]
	mov	[img],ax
	mov	dword [img+12],00004321h
	mov	dword [img+16],01230678h
	mov	dword [img+20],00005432h
	mov	dword [img+24],1357h
	o32 fldenv [img]
	ret

; ax = offset of the instruction, bx = of the operand, dx = name
show:	mov	[exp],ax
	mov	[exp+4],bx
	push	es
	push	di
	push	ds
	pop	es
	mov	di,[outq]
	push	si
	mov	si,dx
.n:	lodsb
	cmp	al,'$'
	je	.ne
	stosb
	jmp	.n
.ne:	pop	si
	push	si
	mov	cx,2
	mov	si,exp
.x:	lodsd
	call	hex8
	mov	al,' '
	stosb
	loop	.x
	mov	cx,4
	mov	si,buf+12
.f:	lodsd
	call	hex8
	mov	al,' '
	stosb
	loop	.f
	pop	si
	mov	ax,0A0Dh
	stosw
	mov	[outq],di
	pop	di
	pop	es
	ret
hex8:	mov	bp,8
.l:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	stosb
	pop	eax
	dec	bp
	jnz	.l
	ret

cwval:	dw	037Fh
exp:	dd	0,0
esval:	dw	0
gdtr:	dw	39
	dd	0
	align	8
gdt:	dq	0
	dw	0FFFFh,0
	db	0,9Bh,0,0
	dw	0FFFFh,0
	db	0,93h,0,0
	dw	0FFFFh,0
	db	0,93h,0,0
	dw	0FFFFh,0		; 32-bit code
	db	0,9Bh,40h,0
	align	16
mem:	dq	3FF0000000000000h
	dw	3FFFh,0,0,0
cwv:	dw	037Fh
tmp:	times 16 db 0
zero:	dd	0
farp:	dw	tmp,0
big:	times 108 db 0
img:	times 32 db 0
buf:	times 32 db 0
outq:	dw	outbuf
outbuf:
