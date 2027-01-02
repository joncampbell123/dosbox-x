; Task switches to an invalid TSS. The exception is raised in the old task, at the instruction. One line for each
; way to switch, one column for each kind of TSS: '-' the switch was done, 'T' #TS, 'N' #NP, 'G' #GP, 'U' #UD, 'D' #DF,
; then the error code, and '=' if the saved EIP is that of the instruction and the old task is still active and busy.
; IRET needs a busy TSS, the others one that is not busy. "gate" is through a task gate, "gate 3" from CPL 3 with
; a gate of DPL 3 and a TSS of DPL 0, "call gate" is a call gate that points to the TSS, which is invalid.
; core=kvm does not finish: KVM stays in a loop at the TSS that is too short. The other results of JMP, CALL,
; IRET and the call gate are the same there.
; nasm -f bin -o TSSBAD.COM tssbad.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 386
	org 100h
COLS	equ 9
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	si,gdt+8		; add the base of the program to all descriptors but the gates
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
pm32:	mov	ax,10h
	mov	ds,ax
	mov	ss,ax
	mov	esp,stack0
	mov	esi,ops
	mov	edi,res
.op:	mov	eax,[esi]
	test	eax,eax
	jz	near pmend
	mov	[op],eax
	mov	ebp,targets
next:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2
	popfd
	clts
	mov	byte [gdt+38h+5],89h
	mov	ax,38h
	ltr	ax
	; the TSS of the other task
	push	edi
	mov	edi,tss2
	mov	ecx,26
	xor	eax,eax
	cld
	rep	stosd
	pop	edi
	mov	dword [tss2+20h],task
	mov	dword [tss2+24h],2
	mov	dword [tss2+38h],stack2
	mov	[tss2+3ch],ebp
	mov	[tss2+40h],esi
	mov	[tss2+44h],edi
	mov	eax,10h
	mov	[tss2+48h],eax
	mov	[tss2+50h],eax
	mov	[tss2+54h],eax
	mov	dword [tss2+4ch],8
	mov	dword [tss2+64h],680000h
	mov	al,[ebp+2]		; type
	mov	[gdt+48h+5],al
	mov	al,[ebp+3]		; limit
	mov	[gdt+48h],al
	mov	ax,[ebp]		; selector
	mov	[fptr+4],ax
	mov	[tss],ax		; back link
	mov	[gdt+50h+2],ax
	mov	[idt+32h*8+2],ax
	mov	[idt+6*8+2],ax
	mov	word [gdt+50h+4],0e500h	; task gate, DPL 3
	mov	word [idt+6*8+4],8e00h	; #UD: an interrupt gate, or a task gate for the line #UD
	mov	word [idt+6*8+2],8
	mov	word [idt+6*8],ud
	jmp	near [op]
pmend:	jmp	18h:rm16

%macro EXPECT 0
	mov	dword [expect],%%i
	%%i:
%endmacro
o_jmp:	EXPECT
	jmp	far [fptr]
	jmp	near back
o_call:	EXPECT
	call	far [fptr]
o_gjmp:	EXPECT
	jmp	50h:0
o_gcall: EXPECT
	call	50h:0
o_int:	EXPECT
	int	32h
o_ud:	mov	word [idt+6*8+4],8500h
	mov	ax,[ebp]
	mov	[idt+6*8+2],ax
	EXPECT
	db	0fh,0bh
o_iret:	push	dword 4002h
	popfd
	EXPECT
	iretd
o_cg:	mov	word [gdt+50h+4],0ec00h	; call gate
	EXPECT
	call	50h:0
o_cgj:	mov	word [gdt+50h+4],0ec00h
	EXPECT
	jmp	50h:0
o_g3:	mov	dword [expect],.i
	push	dword 6bh
	push	dword stack3
	push	dword 2
	push	dword 23h
	push	dword .i
	iretd
.i:	jmp	50h:0

back:	jmp	back			; not reached

; the other task
task:	mov	byte [edi],'-'
	mov	word [edi+2],0
	mov	byte [edi+1],' '
	jmp	short done

%macro H 2
%1:	push	byte %2
	jmp	short hand
%endmacro
ud:	push	byte 0
	push	byte 'U'
	jmp	short hand
	H	ts,'T'
	H	np,'N'
	H	gp,'G'
	H	df,'D'
hand:	mov	ax,10h
	mov	ds,ax
	mov	eax,[esp]
	mov	[edi],al
	mov	eax,[esp+4]
	mov	[edi+2],ax
	mov	byte [edi+1],'?'
	mov	eax,[esp+8]
	cmp	eax,[expect]
	jne	done
	str	ax
	cmp	ax,38h
	jne	done
	cmp	byte [gdt+38h+5],8bh
	jne	done
	mov	eax,cr0
	test	al,8
	jnz	done
	mov	byte [edi+1],'='
done:	add	edi,4
	add	ebp,4
	cmp	ebp,targets+COLS*4
	jb	near next
	add	esi,16
	mov	ax,10h
	mov	ds,ax
	mov	ss,ax
	mov	esp,stack0
	jmp	pm32.op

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
	mov	bx,head
	mov	cx,headend-head
	call	text
	mov	si,ops
	mov	di,res
.l:	cmp	dword [si],0
	je	.end
	lea	bx,[si+4]
	mov	cx,10
	call	text
	mov	cx,COLS
.r:	push	cx
	mov	dl,[di]
	call	chr
	mov	ax,[di+2]
	mov	cx,4
	call	hex
	mov	dl,[di+1]
	call	chr
	mov	dl,' '
	call	chr
	pop	cx
	add	di,4
	loop	.r
	mov	dl,13
	call	chr
	mov	dl,10
	call	chr
	add	si,16
	jmp	.l
.end:	mov	ax,4c00h
	int	21h

text:	mov	dl,[bx]
	inc	bx
	call	chr
	loop	text
	ret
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

head:	db	'          free    busy    null    limit   in LDT  data    np      np+busy short',13,10
headend:
	align 4
targets:				; selector, type and limit of the TSS descriptor 48h
	dw	48h
	db	89h,67h
	dw	4bh
	db	8bh,67h
	dw	0
	db	89h,67h
	dw	0c8h
	db	89h,67h
	dw	4ch
	db	89h,67h
	dw	10h
	db	89h,67h
	dw	48h
	db	09h,67h
	dw	48h
	db	0bh,67h
	dw	48h
	db	89h,66h
%macro O 2
%%a:	dd	%1
	db	%2
	times 16-($-%%a) db ' '
%endmacro
ops:	O	o_jmp,'jmp'
	O	o_call,'call'
	O	o_gjmp,'jmp gate'
	O	o_gcall,'call gate'
	O	o_g3,'gate 3'
	O	o_int,'int'
	O	o_ud,'#UD'
	O	o_iret,'iret'
	O	o_cg,'c call gt'
	O	o_cgj,'j call gt'
	dd	0
	align 8
gdt:	dq	0
	dq	00409b000000ffffh	; 08 32-bit code
	dq	00c093000000ffffh	; 10 data
	dq	00009b000000ffffh	; 18 16-bit code
	dq	0040fb000000ffffh	; 20 code, DPL 3
	dq	004093000000ffffh	; 28
	dq	000093000000ffffh	; 30 data, 16-bit
	dw	67h,tss,8900h,0		; 38 the first task
	dq	004093000000ffffh	; 40
	dw	67h,tss2,8900h,0	; 48 the other task
	dw	0,48h,0e500h,0		; 50 gate
	dq	004093000000ffffh	; 58
	dq	004093000000ffffh	; 60
	dq	0040f3000000ffffh	; 68 data, DPL 3
gdtend:
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 6 dq 0
	dw	ud,8,8e00h,0
	dq	0
	dw	df,8,8e00h,0
	dq	0
	dw	ts,8,8e00h,0
	dw	np,8,8e00h,0
	dq	0
	dw	gp,8,8e00h,0
	times 36 dq 0
	dw	0,48h,8500h,0		; 32h task gate
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
	align 4
op:	dd	0
expect:	dd	0
fptr:	dd	0
	dw	0,0
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
tss2:	times 26 dd 0
	times 128 dd 0
stack0:	times 128 dd 0
stack2:	times 64 dd 0
stack3:
res:	times 10*COLS*4 db 0
