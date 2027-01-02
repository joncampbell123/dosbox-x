; What the Opteron has besides the tests K6SYS, P4SYS, PAE, NX and 3DNOW: which MSRs there are and which bits of them, EFER,
; the bases of FS and GS as MSRs, the counters of RDPMC, and the memory sizes in TOP_MEM.
; nasm -f bin -o K8SYS.COM k8sys.asm
; Plain DOS (real mode, no EMM386), cputype=opteron.
	cpu p4
	org 100h
	bits 16
	mov	eax,80000000h
	cpuid
	cmp	ecx,444d4163h			; "cAMD"
	jne	.no
	cmp	eax,80000008h
	jae	.yes
.no:	mov	dx,m_no
	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h
.yes:	mov	eax,80000007h			; the leaves that K6SYS does not show
	call	leaf
	mov	eax,80000008h
	call	leaf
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

; RDPMC: the counters that exist, and that they are those of the MSRs
	mov	ecx,0c0010006h
	mov	eax,89abcdefh
	mov	edx,4567h
	call	wr
	mov	ecx,2
	rdpmc
	call	hex16
	xor	eax,eax
	xor	edx,edx
	mov	ecx,0c0010006h
	call	wr
	mov	ecx,4
	mov	word [cont],.p
	mov	[savesp],sp
	mov	byte [exc],'-'
	rdpmc
.p:	mov	al,[exc]
	call	putc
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
	xor	ecx,ecx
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

m_no:	db "no AMD CPU with 80000008h",13,10,"$"
	align 4
; not the time stamp counter
ranges:	dd 0,0fh,11h,3ffh,400h,4ffh,0c0000081h,0c00000ffh,0c0000102h,0c0000110h
	dd 0c0010000h,0c0010200h,0c0011000h,0c0011100h,-1
data:	dd 11223344h,55667788h
last:	dd 0
save:	dq 0
old6:	dd 0
old13:	dd 0
cont:	dw 0
savesp:	dw 0
exc:	db 0
