; Privileged and undefined forms of the opcode groups 0F 00, 0F 01, 0F BA, FE and FF, at CPL 0 and then at CPL 3 from
; the same code page: dynamic_rec ended DOSBox-X ("lgdt nonprivileged", "dyn_grp7_1", ...) where the CPU
; raises #GP or #UD, and checked the CPL only when it translated the code.
; Prints a line for each CPL with one character per instruction: '-' none, 'U' #UD, 'G' #GP.
; nasm -f bin -o PRIVOP.COM privop.asm
; Plain DOS (real mode, no EMM386).
	cpu 486
	org 100h
PASSES	equ 50
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	si,gdt+8		; base of all segments: the program
	mov	cx,6
.b:	mov	edx,eax
	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
	add	si,8
	loop	.b
	lea	edx,[eax+tss]
	mov	[gdt+38h+2],dx
	shr	edx,16
	mov	[gdt+38h+4],dl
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
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2			; DOS starts programs with NT set, IRET would switch tasks
	popfd
	mov	ax,38h
	ltr	ax
	mov	edi,res0
	call	run
	push	dword 28h|3		; to CPL 3
	push	dword stack3
	push	dword 2
	push	dword 20h|3
	push	dword user
	iretd
user:	mov	ax,28h|3
	mov	ds,ax
	mov	es,ax
	mov	edi,res3
	call	run
	int	30h

; int 30h: back to real mode
leave0:	mov	ax,10h
	mov	ds,ax
	mov	ss,ax
	mov	esp,stack0
	jmp	18h:rm16

; run each instruction PASSES times, the last result counts
run:	mov	ebp,PASSES
.p:	mov	esi,table
	mov	ebx,edi
.l:	mov	eax,[esi]
	add	esi,4
	test	eax,eax
	jz	.e
	mov	byte [ebx],'-'
	mov	ecx,eax
	xor	eax,eax
	call	ecx
	inc	ebx
	jmp	.l
.e:	dec	ebp
	jnz	.p
	ret

; the instructions
i0:	lgdt	[gdtr]
	ret
i1:	lidt	[idtr]
	ret
i2:	invlpg	[0]
	ret
i3:	invlpg	[ebx+esi*2+12345678h]
	ret
i4:	lldt	ax
	ret
i5:	lldt	[zero]
	ret
i6:	mov	al,38h
	ltr	ax			; the TSS is busy: #GP at CPL 0 too
	ret
i7:	db	0fh,01h,2dh		; 0F 01 /5, memory
	dd	zero
	ret
i8:	db	0fh,01h,0c0h		; /0, register
	ret
i9:	db	0fh,01h,0cfh		; /1, register
	ret
i10:	db	0fh,01h,0f8h		; /7, register
	ret
i11:	db	0fh,00h,0f0h		; 0F 00 /6
	ret
i12:	db	0fh,00h,0f8h		; /7
	ret
i13:	db	0feh,0d0h		; FE /2
	ret
i14:	db	0feh,2dh		; FE /5, memory
	dd	zero
	ret
i15:	smsw	ax
	ret
i16:	smsw	ax
	lmsw	ax
	ret
i17:	sgdt	[scratch]
	ret
i18:	str	ax
	ret
i19:	verr	ax
	ret
i20:	inc	byte [scratch]
	dec	byte [scratch]
	ret
i21:	clts
	ret
i22:	db	0ffh,0f8h		; FF /7
	ret
i23:	db	0fh,0bah,0c0h,1		; 0F BA /0
	ret
i24:	bt	[cs:zero],eax		; the code segment is read-only, BT only reads
	ret
i25:	bts	[cs:zero],eax
	ret
i26:	mov	ecx,10h			; RDMSR and WRMSR of the TSC: #UD on a 486
	db	0fh,32h
	ret
i27:	mov	ecx,10h
	xor	edx,edx
	db	0fh,30h
	ret

; exceptions: note the letter and leave the instruction with its RET
ud:	mov	byte [ebx],'U'
	jmp	short ret_from
gp:	add	esp,4
	mov	byte [ebx],'G'
ret_from:
	push	eax
	push	edx
	test	byte [esp+12],3
	jz	.same
	mov	edx,[esp+20]		; ESP of CPL 3: its stack has the same base
	mov	eax,[edx]
	mov	[esp+8],eax
	add	dword [esp+20],4
	pop	edx
	pop	eax
	iretd
.same:	pop	edx
	pop	eax
	add	esp,12			; EIP, CS, EFLAGS; the return address is next
	ret

table:	dd	i0,i1,i2,i3,i4,i5,i6,i7,i8,i9,i10,i11,i12,i13,i14,i15,i16,i17,i18,i19,i20
	dd	i21,i22,i23,i24,i25,i26,i27,0

	bits 16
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
	mov	dx,msg
	mov	ah,9
	int	21h
	mov	ax,4c00h
	int	21h

msg:	db	'CPL 0: '
res0:	times 28 db '?'
	db	13,10,'CPL 3: '
res3:	times 28 db '?'
	db	13,10,'$'
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code, CPL 0
	dq	004092000000ffffh	; 10 data, CPL 0
	dq	00009a000000ffffh	; 18 16-bit code
	dq	0040fa000000ffffh	; 20 32-bit code, CPL 3
	dq	0040f2000000ffffh	; 28 data, CPL 3
	dq	000092000000ffffh	; 30 data, 16-bit
	dq	0000890000000067h	; 38 TSS
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 6 dq 0
	dw	ud,8,8e00h,0
	times 6 dq 0
	dw	gp,8,8e00h,0
	times 34 dq 0
	dw	leave0,8,0ee00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
zero:	dd	0
scratch: dd	0,0
oldss:	dw	0
oldsp:	dw	0
	align 4
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
	times 128 dd 0
stack0:
	times 128 dd 0
stack3:
