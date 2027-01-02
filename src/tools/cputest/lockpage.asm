; An instruction with a LOCK prefix across a page boundary, with the second page not present, for the
; dynamic cores. dynamic_x86 checked what follows the prefix while it translated the block; that page fault
; left a half translated block behind, which crashed DOSBox-X when it ran later (Windows XP Setup did it).
; The program splits the instruction at each of its bytes. The handler maps the page, each pass takes it away
; again. Counts the faults, checks EIP and CR2 at each, and the sum the instruction adds up.
; nasm -f bin -o LOCKPAGE.COM lockpage.asm
; Plain DOS (real mode, no EMM386), 4 MB. Prints PASS, or FAIL with errorlevel 1.
	cpu 486
	org 100h
EDGE	equ 200000h		; the page that comes and goes
PDIR	equ 300000h
PTAB	equ 301000h
SUM	equ 302000h
PASSES	equ 1000
	bits 16
	in	al,92h			; A20
	or	al,2
	and	al,0feh
	out	92h,al
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[base],eax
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
	mov	eax,PDIR
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80000000h
	mov	cr0,eax
	jmp	$+2

	mov	dl,0			; errors
	mov	ebp,1			; bytes of the instruction before the boundary
split:	lea	esi,[ebx+code]
	mov	edi,EDGE-(lockop-code)
	sub	edi,ebp
	mov	[ebx+start],edi
	mov	ecx,codeend-code
	rep	movsb
	mov	eax,EDGE
	sub	eax,ebp
	mov	[ebx+expect],eax
	mov	dword [SUM],0
	mov	dword [ebx+faults],0
	mov	ecx,PASSES
pass:	and	dword [PTAB+EDGE/1024],~1
	invlpg	[EDGE]
	mov	esi,SUM
	jmp	far [ebx+start]
back:	dec	ecx
	jnz	pass
	cmp	dword [SUM],PASSES
	je	.s
	or	dl,1
.s:	cmp	dword [ebx+faults],PASSES
	je	.f
	or	dl,2
.f:	inc	ebp
	cmp	ebp,lockend-lockop
	jb	split

finish:	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax
	jmp	18h:rm16

; page fault: only the expected one, any other ends the test
pf:	push	eax
	mov	eax,cr2
	cmp	eax,EDGE
	jne	.bad
	mov	eax,[esp+8]
	cmp	eax,[ebx+expect]
	je	.ok
.bad:	or	dl,4			; going on could loop for ever
	jmp	finish
.ok:	or	dword [PTAB+EDGE/1024],1
	inc	dword [ebx+faults]
	pop	eax
	add	esp,4
	iretd

; copied to the end of the page
code:	inc	eax
	xor	eax,eax
	lea	edi,[eax+4]
lockop:	lock add dword [esi+edi-4],1	; F0 83 44 3E FC 01
lockend:
	jmp	8:back
codeend:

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
	mov	bl,dl
	mov	dx,m_pass
	test	bl,bl
	jz	.p
	add	[m_code],bl
	mov	dx,m_fail
.p:	mov	ah,9
	int	21h
	mov	al,bl
	mov	ah,4ch
	int	21h

m_pass:	db	'PASS$'
m_fail:	db	'FAIL '
m_code:	db	'0 (1: sum, 2: number of faults, 4: EIP or CR2 of a fault)$'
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
base:	dd	0
expect:	dd	0
faults:	dd	0
oldss:	dw	0
oldsp:	dw	0
