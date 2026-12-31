; The Core i7: the leaves of CPUID, which MSRs there are and which bits of them, EFER, the bases of FS and GS as MSRs.
; nasm -f bin -o I7SYS.COM i7sys.asm
; Plain DOS (real mode, no EMM386), cputype=core_i7.
	cpu p4
	org 100h
	bits 16
	xor	eax,eax
	cpuid
	cmp	ecx,6c65746eh			; "ntel"
	jne	.no
	cmp	eax,0bh
	jae	.yes
.no:	mov	dx,m_no
	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h
.yes:	xor	ebx,ebx				; the leaves 0 to 0Ch and 80000000h to 80000009h, 4 and 0Bh with ECX 0 to 4
.b:	mov	[sub],ebx
	xor	edi,edi
.s:	mov	eax,[sub]
	mov	ecx,edi
	call	leaf
	inc	di
	mov	eax,[sub]
	cmp	eax,4
	je	.x
	cmp	eax,0bh
	jne	.xx
.x:	cmp	di,5
	jb	.s
.xx:	mov	ebx,[sub]
	inc	ebx
	test	ebx,ebx
	js	.h
	cmp	ebx,0dh
	jb	.b
	mov	ebx,80000000h
	jmp	.b
.h:	cmp	bl,10
	jb	.b
	mov	ax,3506h
	int	21h
	mov	[old6],bx
	mov	[old6+2],es
	mov	ax,350dh
	int	21h
	mov	[old13],bx
	mov	[old13+2],es
	push	cs
	pop	es
	mov	ax,2506h
	mov	dx,ud
	int	21h
	mov	ax,250dh
	mov	dx,gp
	int	21h

; the MSRs: address, value, value after all ones and after all zeros were written, or the exception
	mov	si,ranges
.r:	lodsd
	cmp	eax,-1
	je	efer
	mov	ebx,eax
	lodsd
	mov	[last],eax
	push	si
.m:	mov	ecx,ebx
	call	rd
	cmp	byte [exc],'-'
	jne	.gone
	mov	[save],eax
	mov	[save+4],edx
	mov	eax,ebx
	call	hex8
	mov	eax,[save]
	mov	edx,[save+4]
	call	hex16
	or	eax,-1
	call	wrsame
	xor	eax,eax
	call	wrsame
	mov	eax,[save]
	mov	edx,[save+4]
	mov	ecx,ebx
	call	wr
	call	crlf
.gone:	inc	ebx
	cmp	ebx,[last]
	jbe	.m
	pop	si
	jmp	.r

; EFER: which bits can be set
efer:	xor	ebx,ebx
.b:	xor	eax,eax
	xor	edx,edx
	bts	eax,ebx
	mov	ecx,0c0000080h
	call	wr
	mov	al,[exc]
	call	putc
	inc	bx
	cmp	bx,16
	jb	.b
	xor	eax,eax
	xor	edx,edx
	mov	ecx,0c0000080h
	call	wr
	call	crlf

; FS and GS: the segment register gives the base, the MSR changes it without the selector
	mov	ax,1234h
	mov	fs,ax
	mov	ax,4321h
	mov	gs,ax
	mov	ecx,0c0000100h
	call	rd
	call	hex16
	mov	ecx,0c0000101h
	call	rd
	call	hex16
	xor	eax,eax
	mov	ax,cs
	shl	eax,4
	add	eax,data
	xor	edx,edx
	mov	ecx,0c0000100h
	call	wr
	add	eax,4
	mov	ecx,0c0000101h
	call	wr
	mov	eax,[fs:0]
	call	hex8
	mov	eax,[gs:0]
	call	hex8
	mov	ax,fs
	mov	dx,gs
	shl	eax,16
	mov	ax,dx
	call	hex8
	mov	ax,cs
	mov	fs,ax
	mov	gs,ax
	call	crlf

; RDTSCP with and without 66h: TSC_AUX in ECX, and a counter that is not before the one of RDTSC (the last two digits 00)
	mov	eax,5a5a1234h
	xor	edx,edx
	mov	ecx,0c0000103h
	call	wr
	mov	bp,2
.p:	rdtsc
	mov	esi,eax
	mov	edi,edx
	or	ecx,-1
	cmp	bp,2
	jne	.p6
	db	0fh,01h,0f9h
	jmp	.pd
.p6:	db	66h,0fh,01h,0f9h
.pd:	cmp	eax,esi
	sbb	edx,edi
	sbb	bl,bl
	mov	eax,ecx
	mov	al,bl
	push	bp
	call	hex8
	pop	bp
	dec	bp
	jnz	.p
	xor	eax,eax
	xor	edx,edx
	mov	ecx,0c0000103h
	call	wr
	call	crlf

	lds	dx,[old6]
	mov	ax,2506h
	int	21h
	push	cs
	pop	ds
	lds	dx,[old13]
	mov	ax,250dh
	int	21h
	mov	ax,4c00h
	int	21h

leaf:	push	eax
	call	hex8
	pop	eax
	mov	ecx,edi
	cpuid
	call	hex8
	mov	eax,ebx
	call	hex8
	mov	eax,ecx
	call	hex8
	mov	eax,edx
	call	hex8
	jmp	crlf
; write EAX to both halves of the MSR EBX and show it, but not to those that would do something with it
wrsame:	mov	edx,eax
	mov	ecx,ebx
	call	wr
	cmp	byte [exc],'-'
	jne	.e
	mov	ecx,ebx
	call	rd
	jmp	hex16
.e:	mov	al,[exc]
	call	putc
	mov	al,' '
	jmp	putc
rd:	mov	word [cont],.f
	mov	[savesp],sp
	mov	byte [exc],'-'
	rdmsr
.f:	mov	sp,[savesp]
	ret
wr:	mov	word [cont],.f
	mov	[savesp],sp
	mov	byte [exc],'-'
	wrmsr
.f:	mov	sp,[savesp]
	ret
ud:	mov	byte [cs:exc],'U'
	jmp	short f
gp:	mov	byte [cs:exc],'G'
f:	push	bp
	mov	bp,sp
	push	ax
	mov	ax,[cs:cont]
	mov	[bp+2],ax
	pop	ax
	pop	bp
	iret
hex16:	xchg	eax,edx
	call	hx
	xchg	eax,edx
hex8:	call	hx
	push	ax
	mov	al,' '
	call	putc
	pop	ax
	ret
hx:	pushad
	mov	cx,8
.l:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	call	putc
	pop	eax
	loop	.l
	popad
	ret
putc:	pushad
	mov	dl,al
	mov	ah,2
	int	21h
	popad
	ret
crlf:	mov	al,13
	call	putc
	mov	al,10
	jmp	putc

sub:	dd 0
m_no:	db "no Intel CPU with leaf 0Bh",13,10,"$"
	align 4
; not the time stamp counter
ranges:	dd 0,0fh,11h,7ffh,0c0000081h,0c00000ffh,0c0000102h,0c0000110h,0c0010000h,0c0010100h,-1
data:	dd 11223344h,55667788h
last:	dd 0
save:	dq 0
old6:	dd 0
old13:	dd 0
cont:	dw 0
savesp:	dw 0
exc:	db 0
