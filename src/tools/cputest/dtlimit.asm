; Descriptors at the end of the GDT, IDT and LDT: all 8 bytes must be within the limit. Each line is one
; instruction that reads the descriptor at 78h (vector 31h for INT), with a table limit of 77h, 78h, 7Bh, 7Eh
; and 7Fh (187h to 18Fh for the IDT): 'Z' / 'z' ZF set / clear, 'G' #GP, 'T' #TS, 'N' #NP, 'U' #UD, and the error code.
; Then the LDT register after task switches: in the new task, whether it can load ES from the LDT, and after
; the return to the first task.
; nasm -f bin -o DTLIMIT.COM dtlimit.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 386
	org 100h
SEL	equ 78h
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	mov	[realcs],ax
	shl	eax,4
	mov	[base],eax
	mov	si,gdt+8		; add the base of the program to all descriptors
	mov	cx,(gdtend-gdt)/8-1
.b:	cmp	si,gate70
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
	mov	[gdtt+2],edx
	add	eax,idt
	mov	[idtr+2],eax
	mov	[idtt+2],eax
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
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2			; DOS starts programs with NT set
	popfd
	mov	ax,38h
	ltr	ax
	xor	eax,eax
	lldt	ax
	mov	edi,res
	mov	esi,ops
.op:	cmp	dword [esi],0
	je	near .opend
	mov	ebp,limits
.lim:	mov	al,[esi+4]		; type of the descriptor
	mov	[gdt+SEL+5],al
	movzx	eax,byte [ebp]
	mov	[gdt+58h],ax		; the limit of the LDT, which is the GDT
	add	eax,110h
	mov	[idtt],ax
	cmp	byte [esi+5],0		; which table: 0 GDT, 1 IDT, 2 LDT
	jne	.no0
	mov	al,[ebp]
	mov	ah,0
	mov	[gdtt],ax
	lgdt	[gdtt]
.no0:	cmp	byte [esi+5],1
	jne	.no1
	lidt	[idtt]
.no1:	cmp	byte [esi+5],2
	jne	.no2
	mov	ax,58h
	lldt	ax
.no2:	mov	word [edi],'-'
	mov	word [edi+2],0
	mov	dword [cont],.done
	mov	edx,SEL
	call	near [esi]
.done:	mov	esp,stack0
	mov	ax,10h
	mov	es,ax
	mov	ss,ax
	lgdt	[gdtr]
	lidt	[idtr]
	xor	eax,eax
	lldt	ax
	add	edi,4
	inc	ebp
	cmp	ebp,limits+5
	jb	near .lim
	add	esi,16
	jmp	.op
.opend:	mov	word [gdt+58h],7fh
	mov	byte [gdt+38h+5],89h	; not the task register of the LTR line
	mov	ax,38h
	ltr	ax

	; task switches: LDT of the first task, LDT of the new task, EFLAGS, back with IRET
	mov	esi,tasks
	mov	edi,tres
.t:	cmp	word [esi],-1
	je	near .tend
	mov	byte [gdt+48h+5],89h
	mov	eax,[esi]
	mov	[tss+60h],ax
	lldt	ax
	shr	eax,16
	mov	[tss2+60h],ax
	movzx	eax,word [esi+4]
	mov	ecx,10h
	mov	ebx,8
	mov	dword [tss2+20h],task
	test	word [esi+6],1
	jz	.pm
	movzx	ebx,word [realcs]
	mov	ecx,ebx
	or	eax,20000h		; VM
	mov	dword [tss2+20h],vmtask
.pm:	mov	[tss2+24h],eax
	mov	dword [tss2+38h],stack2-64
	mov	[tss2+40h],esi
	mov	[tss2+44h],edi
	mov	[tss2+4ch],ebx
	mov	[tss2+48h],ecx
	mov	[tss2+50h],ecx
	mov	[tss2+54h],ecx
	mov	dword [tss2+58h],0
	mov	dword [tss2+5ch],0
	mov	word [edi],'-'
	mov	dword [edi+2],0
	mov	dword [cont],task.done
	test	word [esi+6],2
	jnz	.call
	jmp	48h:0
	jmp	short .back
.call:	call	48h:0
.back:	push	dword 2
	popfd
	sldt	[edi+6]
	add	esi,8
	add	edi,8
	jmp	.t
.tend:	jmp	18h:rm16

vmint:	mov	ax,10h			; INT 30h of the virtual 8086 task
	mov	ds,ax
	mov	ss,ax
task:	sldt	[edi+4]
	mov	ax,14h			; descriptor 10h of the LDT
	mov	es,ax
.done:	mov	esp,stack2
	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	test	word [esi+6],2
	jnz	.iret
	jmp	38h:0
.iret:	push	dword 4002h
	popfd
	iretd

; the instructions, EDX is the selector
o_mov:	mov	es,dx
	ret
o_lar:	lar	eax,edx
	jmp	short zflag
o_lsl:	lsl	eax,edx
	jmp	short zflag
o_verr:	verr	dx
	jmp	short zflag
o_verw:	verw	dx
zflag:	mov	al,'Z'
	jz	.z
	mov	al,'z'
.z:	mov	[edi],al
	ret
o_lldt:	lldt	dx
	ret
o_ltr:	ltr	dx
	ret
o_ss:	mov	ss,dx
	ret
o_call:	call	SEL:farret
	ret
farret:	retf
o_jmp:	jmp	SEL:.j
.j:	jmp	8:.k
.k:	ret
o_retf:	push	edx
	push	dword o_jmp.j
	retf
o_iret:	pushfd
	push	edx
	push	dword o_jmp.j
	iretd
o_gate:	call	70h:0			; call gate to SEL
	ret
o_int:	int	31h
	ret
o_ldt:	mov	dx,SEL+4
	mov	es,dx
	ret
o_llar:	mov	dx,SEL+4
	jmp	o_lar

ud:	mov	byte [edi],'U'
	jmp	near [cont]
ts:	mov	byte [edi],'T'
	jmp	short ec
np:	mov	byte [edi],'N'
	jmp	short ec
gp:	mov	byte [edi],'G'
ec:	pop	eax
	mov	[edi+2],ax
	jmp	near [cont]
int31:	iretd

	bits 16
vmtask:	mov	byte [cs:edi],'V'
	int	30h

rm16:	mov	ax,30h			; real mode limits
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0feh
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
	mov	si,ops
	mov	di,res
.l:	cmp	dword [si],0
	je	.end
	lea	bx,[si+6]
	mov	cx,10
	call	text
	mov	cx,5
.r:	push	cx
	mov	dl,[di]
	call	chr
	mov	ax,[di+2]
	call	hex4
	pop	cx
	add	di,4
	loop	.r
	call	nl
	add	si,16
	jmp	.l
.end:	mov	si,tasks
	mov	di,tres
.t:	cmp	word [si],-1
	je	.tend
	mov	bx,mtask
	mov	cx,5
	call	text
	mov	ax,[si]
	call	hex4
	mov	ax,[si+2]
	call	hex4
	mov	ax,[si+6]
	call	hex4
	mov	bx,marrow
	mov	cx,3
	call	text
	mov	dl,[di]
	call	chr
	mov	ax,[di+2]
	call	hex4
	mov	ax,[di+4]
	call	hex4
	mov	ax,[di+6]
	call	hex4
	call	nl
	add	si,8
	add	di,8
	jmp	.t
.tend:	mov	ax,4c00h
	int	21h

text:	mov	dl,[bx]
	inc	bx
	call	chr
	loop	text
	ret
nl:	mov	dl,13
	call	chr
	mov	dl,10
	jmp	short chr
hex4:	mov	cx,4
	call	hex
	mov	dl,' '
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

mtask:	db	'task '
marrow:	db	'-> '
limits:	db	77h,78h,7bh,7eh,7fh
	align 4
ops:
%macro OPS 4
%%a:	dd	%1
	db	%2,%3,%4
	times 16-($-%%a) db ' '
%endmacro
	OPS	o_mov,93h,0,'mov es'
	OPS	o_lar,93h,0,'lar'
	OPS	o_lsl,93h,0,'lsl'
	OPS	o_verr,93h,0,'verr'
	OPS	o_verw,93h,0,'verw'
	OPS	o_ss,93h,0,'mov ss'
	OPS	o_lldt,82h,0,'lldt'
	OPS	o_ltr,89h,0,'ltr'
	OPS	o_call,9bh,0,'call far'
	OPS	o_jmp,9bh,0,'jmp far'
	OPS	o_retf,9bh,0,'retf'
	OPS	o_iret,9bh,0,'iret'
	OPS	o_gate,9bh,0,'call gate'
	OPS	o_int,93h,1,'int 31h'
	OPS	o_ldt,93h,2,'mov es ldt'
	OPS	o_llar,93h,2,'lar ldt'
	dd	0
tasks:	dw	58h,58h,2,0		; LDT of the first task, of the new task, EFLAGS, 1 virtual 8086 mode 2 CALL and IRET
	dw	58h,0,2,0
	dw	58h,3,2,0
	dw	0,58h,2,0
	dw	0,0,2,0
	dw	58h,0,2,2
	dw	0,58h,2,2
	dw	58h,0,3002h,1
	dw	0,58h,3002h,1
	dw	-1
	align 8
gdt:	dq	0
	dq	00409b000000ffffh	; 08 32-bit code
	dq	00c093000000ffffh	; 10 data, 4 GB
	dq	00009b000000ffffh	; 18 16-bit code
	dq	004093000000ffffh	; 20
	dq	004093000000ffffh	; 28
	dq	000093000000ffffh	; 30 data, 16-bit
	dw	67h,tss,8900h,0		; 38 the first task
	dq	004093000000ffffh	; 40
	dw	67h,tss2,8900h,0	; 48 the other task
	dq	004093000000ffffh	; 50
	dw	7fh,gdt,8200h,0		; 58 LDT, the same table as the GDT
	dq	004093000000ffffh	; 60
	dq	004093000000ffffh	; 68
gate70:	dw	farret,SEL,8c00h,0	; 70 call gate
	dq	004093000000ffffh	; 78
gdtend:
gdtr:	dw	$-gdt-1
	dd	0
gdtt:	dw	0
	dd	0
	align 8
idt:	times 6 dq 0
	dw	ud,8,8e00h,0
	times 3 dq 0
	dw	ts,8,8e00h,0
	dw	np,8,8e00h,0
	dq	0
	dw	gp,8,8e00h,0
	times 34 dq 0
	dw	vmint,8,0ee00h,0
	dw	int31,8,0ee00h,0
idtr:	dw	$-idt-1
	dd	0
idtt:	dw	0
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
realcs:	dw	0
	align 4
base:	dd	0
cont:	dd	0
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
tss2:	dd	0,stack2,10h
	times 22 dd 0
	dd	680000h
	times 128 dd 0
stack0:	times 128 dd 0
stack2:
res	equ $
tres	equ $+16*5*4
