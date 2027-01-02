; Code that continues on another page, for the dynamic cores: an instruction across the boundary, falling
; through, JMP, CALL, Jcc and LOOP. The program maps one of two pages there, or none, and expects the
; code of the page that is mapped, or a page fault with the right CR2 and EIP. The dynamic cores trusted the
; translated block (or the link to the next one) and ran the page that was there before. dynamic_rec also
; lost the flags of the last instruction on the first page when the next page was not present.
; Last, the same first page at two linear addresses with a different page behind each.
; nasm -f bin -o PAGELINK.COM pagelink.asm
; Plain DOS (real mode, no EMM386), 4 MB. Prints PASS, or FAIL and one digit for each case:
; 1 wrong page, 2 wrong number of faults, 4 unexpected fault.
	cpu 486
	org 100h
PAGE1	equ 200000h		; linear, the page behind it changes
PAGE2	equ 201000h
ALIAS1	equ 210000h		; linear, PAGE1 again, with PHYSB behind it
ALIAS2	equ 211000h
PHYSA	equ 220000h
PHYSB	equ 221000h
PDIR	equ 300000h
PTAB	equ 301000h
IDA	equ 0A1A2A3A4h		; the low word is the same: case 0 has it on page 1
IDB	equ 0B1B2A3A4h
PASSES	equ 400
CASES	equ 12
	bits 16
	in	al,92h			; A20
	or	al,2
	and	al,0feh
	out	92h,al
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[gdt+8+2],eax
	mov	byte [gdt+8+5],9ah
	mov	[gdt+18h+2],eax
	mov	byte [gdt+18h+5],9ah
	mov	ebx,eax
	add	eax,gdt
	mov	[gdtr+2],eax
	lea	eax,[ebx+idt]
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
pm32:	mov	ax,10h			; flat data
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,310000h
	push	dword 2			; no NT
	popfd
	cld
	mov	edi,PDIR
	xor	eax,eax
	mov	ecx,1024
	rep	stosd
	mov	dword [PDIR],PTAB+3
	mov	edi,PTAB		; the first 4 MB, 1:1
	mov	eax,3
	mov	ecx,1024
.pt:	stosd
	add	eax,1000h
	loop	.pt
	mov	dword [PTAB+ALIAS1/1024],PAGE1+3
	mov	dword [PTAB+ALIAS2/1024],PHYSB+3
	mov	eax,PDIR
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80000000h
	mov	cr0,eax
	jmp	$+2

	xor	ebp,ebp			; case
case:	mov	edi,PAGE1		; fill page 1 with NOPs, its end is the code
	mov	ecx,1024
	mov	eax,90909090h
	rep	stosd
	imul	edx,ebp,20
	add	edx,ebx
	mov	ecx,[edx+cases+4]	; length
	mov	esi,[edx+cases]
	add	esi,ebx
	mov	edi,PAGE1+1000h
	sub	edi,ecx
	mov	[ebx+entry],edi
	rep	movsb
	mov	eax,[edx+cases+16]	; bytes of the last instruction on page 1
	mov	ecx,PAGE2
	sub	ecx,eax
	mov	[ebx+expect],ecx
	mov	esi,[edx+cases+8]	; page 2, with the first and the second number
	add	esi,ebx
	mov	edi,PHYSA
	mov	ecx,32
	rep	movsb
	mov	esi,[edx+cases+12]
	add	esi,ebx
	mov	edi,PHYSB
	mov	ecx,32
	rep	movsb
	mov	dword [ebx+faults],0
	mov	byte [ebx+errors],0

	mov	edi,PASSES
pass:	mov	eax,PHYSA+3
	call	setmap
	call	docode
	cmp	eax,IDA
	je	.a
	or	byte [ebx+errors],1
.a:	mov	eax,PHYSB+3
	call	setmap
	call	docode
	cmp	eax,IDB
	je	.b
	or	byte [ebx+errors],1
.b:	xor	eax,eax			; not present, the handler maps A
	call	setmap
	call	docode
	cmp	eax,IDA
	je	.c
	or	byte [ebx+errors],1
.c:	cmp	ebp,CASES-1		; the same physical page elsewhere, nothing flushed
	jne	.d
	mov	eax,[ebx+entry]
	add	eax,ALIAS1-PAGE1
	call	docode2
	cmp	eax,IDB
	je	.e
	or	byte [ebx+errors],1
.e:	call	docode
	cmp	eax,IDA
	je	.d
	or	byte [ebx+errors],1
.d:	dec	edi
	jnz	pass
	cmp	dword [ebx+faults],PASSES
	je	.f
	or	byte [ebx+errors],2
.f:	mov	al,[ebx+errors]
	or	[ebx+anyerr],al
	add	[ebx+ebp+m_code],al
	inc	ebp
	cmp	ebp,CASES
	jb	case

finish:	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax
	jmp	18h:rm16

; map EAX at PAGE2, flush it with INVLPG or all with CR3
setmap:	mov	[PTAB+PAGE2/1024],eax
	test	edi,1
	jz	.cr3
	invlpg	[PAGE2]
	ret
.cr3:	mov	eax,cr3
	mov	cr3,eax
	ret

; run the code, EAX: the number of the page it ended on. Twice, blocks are linked when the TLB is filled.
docode:	mov	eax,[ebx+entry]
	call	docode2
	mov	eax,[ebx+entry]
docode2:
	mov	[ebx+start],eax
	xor	eax,eax
	mov	ecx,2
	test	ecx,ecx			; not zero, the flag cases set ZF
	call	far [ebx+start]
	ret

; page fault: only the expected one, any other ends the test
pf:	push	eax
	mov	eax,cr2
	cmp	eax,PAGE2
	jne	.bad
	mov	eax,[esp+8]
	cmp	eax,[ebx+expect]
	je	.ok
.bad:	or	byte [ebx+anyerr],4	; going on could loop for ever
	add	byte [ebx+ebp+m_code],4
	jmp	finish
.ok:	mov	dword [PTAB+PAGE2/1024],PHYSA+3
	inc	dword [ebx+faults]
	pop	eax
	add	esp,4
	iretd

; the ends of page 1
s0:	inc	ecx			; MOV EAX,imm32 with 3 bytes on page 1
	db	0b8h,0a4h,0a3h
s0e:
s1:	inc	ecx			; falls through to an instruction at the start of page 2
	dec	ecx
s1e:
s2:	inc	ecx
	db	0e9h			; JMP near
	dd	0
s2e:
s3:	inc	ecx
	db	0e8h			; CALL near
	dd	0
s3e:
s4:	test	ecx,ecx
	db	0fh,85h			; JNZ near
	dd	0
s4e:
s5:	nop
	db	0e2h,0			; LOOP short
s5e:
s6:	times	32 nop			; 32 instructions, the most in a block, and into the next
s6e:
	%macro	touch 0			; all registers changed: long code before the exit
	inc	eax
	dec	eax
	inc	ecx
	dec	ecx
	inc	edx
	dec	edx
	inc	ebx
	dec	ebx
	inc	ebp
	dec	ebp
	inc	esi
	dec	esi
	inc	esp
	dec	esp
	inc	edi
	dec	edi
	%endmacro
s7:	touch
	db	0e0h,0			; LOOPNE short
s7e:
s8:	touch
	db	75h,0			; JNZ short
s8e:
s9:	cmp	ecx,2			; flags that only the code on page 2 uses
s9e:
s10:	cmp	ecx,2			; NOT EDX with the ModRM byte on page 2: leaves the flags as they are
	db	0f7h
s10e:
s11:	cmp	ecx,2			; JZ near with the displacement on page 2
	db	0fh,84h
s11e:
; the starts of page 2
a0:	db	0a2h,0a1h
	retf
b0:	db	0b2h,0b1h
	retf
a1:	mov	eax,IDA
	retf
b1:	mov	eax,IDB
	retf
a3:	mov	eax,IDA			; after the CALL: drop its return address
	add	esp,4
	retf
b3:	mov	eax,IDB
	add	esp,4
	retf
	%macro	flagend 1
	jz	short %%z
	xor	eax,eax
	retf
%%z:	mov	eax,%1
	retf
	%endmacro
a9:	flagend IDA
b9:	flagend IDB
a10:	db	0d2h
	flagend IDA
b10:	db	0d2h
	flagend IDB
a11:	dd	3			; over the next two instructions
	xor	eax,eax
	retf
	mov	eax,IDA
	retf
b11:	dd	3
	xor	eax,eax
	retf
	mov	eax,IDB
	retf
	align 4
; code, length, page 2 A, page 2 B, bytes of the faulting instruction on page 1
cases:	dd	s0,s0e-s0,a0,b0,3
	dd	s1,s1e-s1,a1,b1,0
	dd	s2,s2e-s2,a1,b1,0
	dd	s3,s3e-s3,a3,b3,0
	dd	s4,s4e-s4,a1,b1,0
	dd	s5,s5e-s5,a1,b1,0
	dd	s7,s7e-s7,a1,b1,0
	dd	s8,s8e-s8,a1,b1,0
	dd	s9,s9e-s9,a9,b9,0
	dd	s10,s10e-s10,a10,b10,1
	dd	s11,s11e-s11,a11,b11,2
	dd	s6,s6e-s6,a1,b1,0

	bits 16
rm16:	mov	ax,28h			; real mode limits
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
	mov	bl,[anyerr]
	mov	dx,m_pass
	test	bl,bl
	jz	.p
	mov	dx,m_fail
.p:	mov	ah,9
	int	21h
	mov	al,bl
	mov	ah,4ch
	int	21h

m_pass:	db	'PASS$'
m_fail:	db	'FAIL '
m_code:	times CASES db '0'
	db	' (1: wrong page, 2: number of faults, 4: unexpected fault)$'
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code, base of the program
	dq	00cf92000000ffffh	; 10 flat data
	dq	00009a000000ffffh	; 18 16-bit code, base of the program
	dq	00cf9a000000ffffh	; 20 flat 32-bit code
	dq	000092000000ffffh	; 28 64 KB data
gdtr:	dw	$-gdt-1
	dd	0
idt:	times 14 dq 0
	dw	pf,8,8e00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
start:	dd	0
	dw	20h
entry:	dd	0
expect:	dd	0
faults:	dd	0
errors:	db	0
anyerr:	db	0
oldss:	dw	0
oldsp:	dw	0
