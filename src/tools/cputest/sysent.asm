; INVD, WBINVD, RDPMC, SYSENTER and SYSEXIT. The first two lines have one character per instruction, at CPL 0
; and at CPL 3: '-' none, 'U' #UD, 'G' #GP. IA32_SYSENTER_CS is 0 there. If the CPU has SYSENTER, two more lines
; follow, with the state after the last of 50 SYSENTER and SYSEXIT: CS, SS, ESP (from the base of the program), the
; flags, and dwords read through CS and SS.
; nasm -f bin -o SYSENT.COM sysent.asm
; Plain DOS (real mode, no EMM386).
	cpu 686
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
	sub	eax,idt
	mov	[base],eax
	pushfd				; CPUID?
	pop	eax
	mov	ecx,eax
	xor	eax,200000h
	push	eax
	popfd
	pushfd
	pop	eax
	push	ecx
	popfd
	xor	eax,ecx
	test	eax,200000h
	jz	.nosep
	mov	eax,1
	cpuid
	test	dh,8			; SEP, not right on the Pentium Pro
	jz	.nosep
	and	eax,0fffh
	cmp	eax,633h
	jb	.nosep
	mov	byte [sep],1
.nosep:	cli
	in	al,21h
	mov	[pic1],al
	in	al,0a1h
	mov	[pic2],al
	mov	al,0ffh			; the flags are checked with IF set
	out	21h,al
	out	0a1h,al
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
	cmp	byte [sep],0
	je	.nosep
	xor	eax,eax
	xor	edx,edx
	mov	ecx,174h
	wrmsr
.nosep:	mov	edi,res0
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
	cmp	byte [sep],0
	jne	.sep
	int	30h
.sep:	int	31h			; sets the MSRs
	sysenter

%macro STATE 1
	mov	[%1],cs
	mov	[%1+2],ss
	mov	[%1+4],esp
	pushfd
	pop	eax
	mov	[%1+8],eax
	mov	ecx,[base]
	sub	[%1+4],ecx
	mov	eax,[cs:ecx+magic]
	mov	[%1+12],eax
	mov	eax,[ss:ecx+magic]
	mov	[%1+16],eax
%endmacro

; SYSENTER comes here, CS and SS are flat, DS and ES are still those of CPL 3
enter0:	STATE	enst
	mov	eax,cr0			; #GP if not CPL 0
	inc	dword [count]
	cmp	dword [count],25	; once from CPL 0
	je	.again
	mov	edx,[base]
	lea	ecx,[edx+stack3]
	add	edx,exit3
	test	byte [count],1
	push	dword 0AC7h		; SYSEXIT does not change the flags: OF, IF, SF, ZF, PF, CF
	jz	.o16
	popfd
	sysexit
.o16:	popfd
	o16 sysexit
.again:	sysenter
exit3:	STATE	exst
	cmp	dword [count],PASSES
	jae	.end
	test	byte [count],2
	push	dword 893h		; SYSENTER clears IF only, set by SYSEXIT (IOPL is 0, POPF does not change it)
	jz	.o16
	popfd
	sysenter
.o16:	popfd
	o16 sysenter
.end:	int	30h

; int 31h: the MSRs of SYSENTER
setmsr:	mov	eax,SEPCS
	xor	edx,edx
	mov	ecx,174h
	wrmsr
	mov	eax,[base]
	add	eax,stack0
	inc	ecx
	wrmsr
	mov	eax,[base]
	add	eax,enter0
	inc	ecx
	wrmsr
	iretd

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
i0:	invd
	ret
i1:	wbinvd
	ret
i2:	o16 wbinvd
	ret
i3:	xor	ecx,ecx
	rdpmc
	ret
i4:	mov	ecx,80h
	rdpmc
	ret
i5:	o16 rdpmc			; ECX is the address of this code
	ret
i6:	sysenter
	ret
i7:	o16 sysenter
	ret
i8:	sysexit
	ret
i9:	o16 sysexit
	ret
i10:	wrmsr				; an MSR that does not exist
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

table:	dd	i0,i1,i2,i3,i4,i5,i6,i7,i8,i9,i10,0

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
	mov	al,[pic1]
	out	21h,al
	mov	al,[pic2]
	out	0a1h,al
	sti
	mov	dx,msg
	mov	ah,9
	int	21h
	cmp	byte [sep],0
	je	.end
	mov	si,enst
	mov	bx,msg0
	call	show
	mov	si,exst
	mov	bx,msg3
	call	show
.end:
	mov	ax,4c00h
	int	21h

show:	mov	dx,bx
	mov	ah,9
	int	21h
	mov	eax,[si]		; CS and SS
	ror	eax,16
	call	hex
	mov	eax,[si+4]
	sub	eax,stack0		; 0 or 200h
	call	hex
	mov	eax,[si+8]
	call	hex
	mov	eax,[si+12]
	call	hex
	mov	eax,[si+16]
	call	hex
	mov	dx,crlf
	mov	ah,9
	int	21h
	ret
hex:	mov	cx,8
.l:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	mov	ah,2
	int	21h
	pop	eax
	loop	.l
	mov	dl,' '
	mov	ah,2
	int	21h
	ret

msg0:	db	'SYSENTER: $'
msg3:	db	'SYSEXIT:  $'
crlf:	db	13,10,'$'
msg:	db	'CPL 0: '
res0:	times 11 db '?'
	db	13,10,'CPL 3: '
res3:	times 11 db '?'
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
SEPCS	equ $-gdt			; the four of SYSENTER and SYSEXIT, flat
	dq	00cf9a000000ffffh
	dq	00cf92000000ffffh
	dq	00cffa000000ffffh
	dq	00cff2000000ffffh
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 6 dq 0
	dw	ud,8,8e00h,0
	times 6 dq 0
	dw	gp,8,8e00h,0
	times 34 dq 0
	dw	leave0,8,0ee00h,0
	dw	setmsr,8,0ee00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
zero:	dd	0
scratch: dd	0,0
oldss:	dw	0
sep:	db	0
pic1:	db	0
pic2:	db	0
	align 4
base:	dd	0
count:	dd	0
magic:	dd	4B1D600Dh
enst:	times 5 dd 0
exst:	times 5 dd 0
oldsp:	dw	0
	align 4
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
	times 128 dd 0
stack0:
	times 128 dd 0
stack3:
