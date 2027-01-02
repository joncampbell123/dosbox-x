; The system side of the Pentium 4: page tables with PAE (4 KB and 2 MB pages, read and write, level 0 and 3, CR0.WP
; clear and set: the page fault error code, CR2 and the accessed and dirty bits), the control registers, MTRRs, PAT and
; other MSRs, RDPMC, RDTSC with CR4.TSD, DR4/DR5 and I/O breakpoints with CR4.DE.
; nasm -f bin -o P4SYS.COM p4sys.asm
; Plain DOS (real mode, no EMM386), CPU with PAE. Uses 60000h-72FFFh.
	cpu p4
	org 100h
	bits 16
%define PDPT 60000h
%define PDPTBAD 60020h
%define PD0 61000h
%define PD1 62000h
%define PT1 63000h
	mov	eax,1
	cpuid
	test	dl,40h
	jnz	.pae
	mov	dx,nopae
	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h
.pae:	mov	ax,6000h			; clear the tables
	mov	es,ax
	xor	di,di
	mov	cx,4000h
	xor	eax,eax
	rep stosd
	mov	ax,7000h
	mov	es,ax
	xor	di,di
	mov	cx,0c00h
	rep stosd
	push	cs
	pop	es
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[base],eax
	mov	si,gdt+8
	mov	cx,7
.b:	mov	edx,eax
	cmp	si,gdt+28h
	jne	.c
	add	edx,tss
.c:	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
	add	si,8
	loop	.b
	mov	si,idt			; all vectors: e0, e1...
	mov	di,e0
	mov	cx,31h
.i:	mov	[si],di
	mov	dword [si+2],8e000008h
	mov	word [si+4],0ee00h
	mov	word [si+6],0
	add	di,e1-e0
	add	si,8
	loop	.i
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	add	eax,idt
	mov	[idtr+2],eax
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	mov	eax,cr4
	mov	[oldcr4],eax
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	mov	[oldcr0],eax
	or	al,1
	and	eax,0fffeffffh
	mov	cr0,eax
	jmp	8:pm32

	bits 32
pm32:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	ax,40h				; FS: flat
	mov	fs,ax
	mov	esp,stack0
	push	dword 2
	popfd
	mov	ax,28h
	ltr	ax
	mov	edi,res
	; the tables. Bits: 1 present, 2 write, 4 user, 80h large
	mov	dword [fs:PDPT],PD0+1
	mov	dword [fs:PDPT+8],PD1+1
	mov	dword [fs:PDPT+24],PD1+1
	mov	dword [fs:PDPTBAD],PD0+1
	mov	dword [fs:PDPTBAD+8],PD1+3	; bit 1 is reserved in a PDPTE
	mov	dword [fs:PD0],87h		; 0-2 MB
	mov	dword [fs:PD1],PT1+7
	mov	dword [fs:PD1+8],87h
	mov	dword [fs:PD1+16],2087h		; reserved bit 13
	mov	dword [fs:PD1+32],85h		; read only
	mov	dword [fs:PD1+40],83h		; supervisor
	mov	dword [fs:PD1+48],PT1+7
	mov	dword [fs:PD1+52],80000000h	; reserved bit 63
	mov	dword [fs:PD1+56],PT1+5		; read only table
	mov	dword [fs:PT1],70007h
	mov	dword [fs:PT1+8],71005h		; read only
	mov	dword [fs:PT1+24],70007h
	mov	dword [fs:PT1+28],80000000h	; reserved bit 63
	mov	dword [fs:PT1+32],72003h	; supervisor
	mov	dword [fs:70010h],12345678h
	mov	dword [fs:71010h],9abcdef0h
	mov	dword [fs:72010h],0fedcba9h

	; control registers, no paging yet
	mov	esi,m_cr
	call	puts
	mov	esi,crtab
	call	docr
	; paging with PAE
	mov	eax,PDPT
	mov	cr3,eax
	mov	eax,20h
	mov	cr4,eax
	mov	eax,cr0
	or	eax,80000000h
	mov	cr0,eax
	jmp	short $+2
	mov	esi,m_crp
	call	puts
	mov	esi,crtabp
	call	docr

	mov	esi,m_page
	call	puts
	mov	ebx,ptab
.p:	mov	edx,[ebx]
	cmp	edx,-1
	je	.pend
	mov	eax,edx
	call	hex8
	mov	dword [lastcr2],0
	xor	ecx,ecx			; bit 0 write, bit 1 level 3, bit 2 WP
.q:	mov	eax,cr0
	and	eax,0fffeffffh
	test	cl,4
	jz	.nowp
	or	eax,10000h
.nowp:	mov	cr0,eax
	and	dword [fs:PD1],~60h		; accessed, dirty
	and	dword [fs:PD1+8],~60h
	and	dword [fs:PD1+32],~60h
	and	dword [fs:PD1+40],~60h
	and	dword [fs:PD1+56],~60h
	and	dword [fs:PT1],~60h
	and	dword [fs:PT1+8],~60h
	and	dword [fs:PT1+32],~60h
	mov	eax,cr3
	mov	cr3,eax
	mov	dword [cont],.ret
	mov	dword [vec],-1
	mov	[savesp],esp
	test	cl,2
	jnz	.user
	call	access
	jmp	short .ret
.user:	push	dword 23h			; SS:ESP, EFLAGS, CS:EIP of level 3
	push	dword stack3
	push	dword 2
	push	dword 1bh
	push	dword access3
	iretd
.ret:	mov	esp,[savesp]
	mov	ax,40h
	mov	fs,ax
	mov	eax,[vec]
	cmp	eax,-1
	je	.ok
	cmp	eax,30h				; level 3 came back
	je	.ok
	cmp	eax,14
	jne	.other
	mov	eax,[err]
	call	hex1
	mov	eax,cr2
	mov	[lastcr2],eax
	jmp	short .next
.other:	mov	al,'!'
	call	putc
	call	hex2v
	jmp	short .next
.ok:	mov	al,'-'
	call	putc
	mov	eax,[ebx+4]			; accessed, dirty of the entries used
	mov	al,[fs:eax]
	and	al,60h
	mov	ah,al
	mov	esi,[ebx+8]
	mov	al,[fs:esi]
	and	al,60h
	shr	al,2
	or	al,ah
	shr	al,3
	call	hex1b
.next:	mov	al,' '
	call	putc
	inc	ecx
	cmp	ecx,8
	jb	.q
	mov	eax,[lastcr2]
	call	hex8
	; what is there
	mov	dword [cont],.rd
	mov	[savesp],esp
	mov	eax,cr0
	and	eax,0fffeffffh
	mov	cr0,eax
	mov	dword [vec],-1
	mov	edx,[ebx]
	mov	eax,[fs:edx]
	call	hex8
.rd:	mov	esp,[savesp]
	call	crlf
	add	ebx,12
	jmp	.p
.pend:
	; the same entry from the TLB after a change without INVLPG is undefined, after INVLPG and with PGE it must be new
	mov	esi,m_pge
	call	puts
	mov	eax,cr4
	or	al,80h
	mov	cr4,eax
	or	dword [fs:PT1],100h		; global
	mov	eax,cr3
	mov	cr3,eax
	mov	eax,[fs:40000010h]
	call	hex8
	mov	dword [fs:PT1],72107h
	invlpg	[fs:40000010h]
	mov	eax,[fs:40000010h]
	call	hex8
	mov	dword [fs:PT1],71107h
	mov	eax,cr4				; changing CR4.PGE flushes global pages too
	and	al,7fh
	mov	cr4,eax
	mov	eax,[fs:40000010h]
	call	hex8
	call	crlf

	; paging off
	mov	eax,cr0
	and	eax,7ffeffffh
	mov	cr0,eax
	xor	eax,eax
	mov	cr3,eax
	mov	cr4,eax

	; MSRs
	mov	esi,m_msr
	call	puts
	mov	ebx,msrtab
.m:	mov	ecx,[ebx]
	cmp	ecx,-1
	je	.mend
	mov	eax,ecx
	call	hex8
	mov	dword [cont],.mr
	mov	[savesp],esp
	mov	dword [vec],-1
	rdmsr
	mov	[old],eax
	mov	[old+4],edx
.mr:	mov	esp,[savesp]
	cmp	dword [vec],-1
	jne	.mgp
	test	dword [ebx+4],1			; print the value?
	jz	.mw
	mov	eax,[old+4]
	call	hex8
	mov	eax,[old]
	call	hex8
.mw:	test	dword [ebx+4],2			; write?
	jz	.mn
	mov	dword [cont],.mw2
	mov	ecx,[ebx]
	mov	eax,[ebx+8]
	mov	edx,[ebx+12]
	wrmsr
.mw2:	mov	esp,[savesp]
	cmp	dword [vec],-1
	jne	.mgp
	mov	ecx,[ebx]
	rdmsr
	push	eax
	mov	eax,edx
	call	hex8
	pop	eax
	call	hex8
	mov	ecx,[ebx]			; put it back
	mov	eax,[old]
	mov	edx,[old+4]
	mov	dword [cont],.mn
	wrmsr
	jmp	short .mn
.mgp:	call	result
.mn:	mov	esp,[savesp]
	call	crlf
	add	ebx,16
	jmp	.m
.mend:

	; RDTSC and RDPMC at level 3
	mov	esi,m_tsd
	call	puts
	mov	ebx,l3tab
.t:	mov	eax,[ebx]
	cmp	eax,-1
	je	.tend
	mov	cr4,eax
	mov	dword [cont],.tr
	mov	dword [vec],-1
	mov	[savesp],esp
	mov	ecx,[ebx+8]
	push	dword 23h
	push	dword stack3
	push	dword 2
	push	dword 1bh
	push	dword [ebx+4]
	iretd
.tr:	mov	esp,[savesp]
	call	result
	add	ebx,12
	jmp	.t
.tend:	call	crlf

	; debug registers
	mov	esi,m_de
	call	puts
	xor	edx,edx
	mov	cr4,edx
.d:	mov	dword [cont],.dr
	mov	dword [vec],-1
	mov	[savesp],esp
	mov	eax,dr4
.dr:	mov	esp,[savesp]
	call	result
	mov	dword [cont],.dw
	mov	dword [vec],-1
	mov	eax,400h
	mov	dr5,eax
.dw:	mov	esp,[savesp]
	call	result
	mov	eax,cr4
	xor	al,8
	mov	cr4,eax
	test	al,8
	jnz	.d
	; I/O breakpoint on port 80h, word
	mov	al,8
	mov	cr4,eax
	mov	eax,80h
	mov	dr0,eax
	xor	eax,eax
	mov	dr6,eax
	mov	eax,60701h			; L0, R/W0 = I/O, LEN0 = word
	mov	dr7,eax
	mov	ebx,iotab
.io:	mov	edx,[ebx]
	cmp	edx,-1
	je	.ioend
	mov	dword [cont],.ior
	mov	dword [vec],-1
	mov	[savesp],esp
	mov	al,0
	test	dword [ebx+4],1
	jnz	.iow
	out	dx,al
	nop
	jmp	short .ior
.iow:	out	dx,ax
	nop
.ior:	mov	esp,[savesp]
	call	result
	mov	eax,dr6
	and	eax,0e00fh
	call	hex8
	xor	eax,eax
	mov	dr6,eax
	add	ebx,8
	jmp	.io
.ioend:	xor	eax,eax
	mov	dr7,eax
	mov	cr4,eax
	call	crlf
	mov	byte [edi],'$'
	jmp	30h:rm16

; EDX: address, CL bit 0: write (the value that is there)
access:	test	cl,1
	jnz	.w
	mov	al,[fs:edx]
	ret
.w:	mov	byte [fs:edx+3],12h
	ret
access3:
	mov	ax,23h				; the data segments of level 0 are gone
	mov	ds,ax
	mov	ax,43h
	mov	fs,ax
	call	access
	int	30h
tsc3:	rdtsc
	int	30h
pmc3:	rdpmc
	int	30h

; a list of "register, value": writes it, prints the result and what can be read
docr:	mov	eax,[esi]
	cmp	eax,-1
	je	.end
	push	esi
	mov	dword [cont],.r
	mov	dword [vec],-1
	mov	[savesp],esp
	mov	edx,[esi+4]
	cmp	eax,3
	je	.c3
	cmp	eax,4
	je	.c4
	mov	eax,cr0				; CR0: these bits are turned on
	mov	[old],eax
	or	eax,edx
	mov	cr0,eax
	jmp	short .r
.c3:	mov	eax,cr3
	mov	[old],eax
	mov	cr3,edx
	jmp	short .r
.c4:	mov	eax,cr4
	mov	[old],eax
	mov	cr4,edx
.r:	mov	esp,[savesp]
	mov	esi,[esp]
	mov	al,'0'
	add	al,[esi]
	call	putc
	mov	al,' '
	call	putc
	mov	eax,[esi+4]
	call	hex8
	call	result
	cmp	dword [esi],3
	je	.r3
	cmp	dword [esi],4
	je	.r4
	mov	eax,[old]
	mov	cr0,eax
	jmp	short .n
.r3:	mov	eax,cr3
	mov	edx,[old]
	mov	cr3,edx
	call	hex8
	jmp	short .n
.r4:	mov	eax,cr4
	mov	edx,[old]
	mov	cr4,edx
	call	hex8
.n:	call	crlf
	pop	esi
	add	esi,8
	jmp	docr
.end:	ret

; '-' or the vector and the error code
result:	mov	eax,[vec]
	cmp	eax,-1
	je	.no
	cmp	eax,30h
	je	.no
	call	hex2v
	mov	al,' '
	jmp	short putc
.no:	mov	al,'-'
	call	putc
	mov	al,' '
putc:	mov	[edi],al
	inc	edi
	ret
hex2v:	mov	al,[vec]
	mov	ah,al
	shr	al,4
	call	hex1b
	mov	al,ah
hex1:
hex1b:	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	call	putc
	pop	eax
	ret
hex8:	push	ecx
	mov	ecx,8
.l:	rol	eax,4
	call	hex1b
	loop	.l
	mov	al,' '
	call	putc
	pop	ecx
	ret
puts:	lodsb
	or	al,al
	jz	crlf
	call	putc
	jmp	puts
crlf:	mov	al,13
	call	putc
	mov	al,10
	jmp	putc

; exceptions: keep the vector and the error code, go on at [cont]
	align 8
%assign i 0
%rep 31h
e%[i]:	push	byte i
	jmp	near exc
	align 8
%assign i i+1
%endrep
exc:	push	ss				; DS may be the one of level 3, or null
	pop	ds
	pop	dword [vec]
	pop	dword [err]
	mov	esp,[savesp]
	jmp	[cont]

	bits 16
rm16:	mov	ax,38h
	mov	ds,ax
	mov	es,ax
	mov	fs,ax
	mov	ss,ax
	mov	eax,[oldcr0]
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
	mov	eax,[oldcr4]
	mov	cr4,eax
	sti
	mov	dx,res
	mov	ah,9
	int	21h
	mov	ax,4c00h
	int	21h

nopae:	db	'This CPU has no PAE',13,10,'$'
m_cr:	db	'CR, no paging',0
m_crp:	db	'CR, paging with PAE',0
m_page:	db	'Read, write at level 0 and 3 without and with WP: - and A/D bits, or error code; CR2; data',0
m_pge:	db	'Global pages',0
m_msr:	db	'MSRs: value; after a write',0
m_tsd:	db	'RDTSC, RDPMC at level 3',0
m_de:	db	'DR4, DR5, I/O breakpoints',0

	align 4
crtab:	dd	4,7ffh,4,800h,4,80000000h,4,0,0,20000000h,0,60000000h
	dd	3,PDPT+1fh,3,PDPT+18h,3,PDPTBAD,3,0fffffff7h,4,20h,-1
crtabp:	dd	3,PDPT,3,PDPTBAD,3,PDPT+18h,4,0a0h,4,0b0h,4,820h,-1
; address, the page directory entry, the page table entry (or the directory entry again)
ptab:	dd	40000010h,PD1,PT1
	dd	40001010h,PD1,PT1+8
	dd	40002010h,PD1,PT1
	dd	40003010h,PD1,PT1
	dd	40004010h,PD1,PT1+32
	dd	40270010h,PD1+8,PD1+8
	dd	40400010h,PD1,PD1
	dd	40600010h,PD1,PD1
	dd	40871010h,PD1+32,PD1+32
	dd	40a72010h,PD1+40,PD1+40
	dd	40c00010h,PD1,PD1
	dd	40e00010h,PD1+56,PT1
	dd	80000010h,PD1,PD1
	dd	0c0001010h,PD1,PT1+8
	dd	-1
; MSR, 1: print the value, 2: write, the value
msrtab:	dd	0feh,1,0,0
	dd	0feh,2,0,0
	dd	277h,3,00070406h,00070501h
	dd	277h,2,00070402h,00070406h
	dd	277h,2,00070403h,00070406h
	dd	277h,2,00070408h,00070406h
	dd	2ffh,2,0c06h,0
	dd	2ffh,2,0c02h,0
	dd	2ffh,2,0c07h,0
	dd	2ffh,2,1c06h,0
	dd	20eh,2,0e0000001h,0
	dd	20eh,2,0e0000002h,0
	dd	20eh,2,0e0000101h,0
	dd	20eh,2,0e0000001h,0fh
	dd	20eh,2,0e0000001h,1f0000h
	dd	20fh,2,0fe000800h,0fh
	dd	20fh,2,0fe000801h,0fh
	dd	210h,1,0,0
	dd	250h,2,06060606h,06060605h
	dd	250h,2,06060602h,06060606h
	dd	268h,2,05050505h,00010400h
	dd	26fh,2,05050505h,07050505h
	dd	270h,1,0,0
	dd	179h,1,0,0
	dd	17ah,2,0,0
	dd	400h,2,0ffffffffh,0ffffffffh
	dd	401h,2,0,0
	dd	401h,2,1,0
	dd	40000000h,1,0,0
	dd	-1
l3tab:	dd	0,tsc3,0, 4,tsc3,0, 0,pmc3,0, 100h,pmc3,0, 100h,pmc3,11h, 100h,pmc3,80000000h, 100h,pmc3,40h, -1
iotab:	dd	80h,0, 81h,0, 82h,0, 7fh,0, 7fh,1, 80h,1, -1
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code
	dq	004092000000ffffh	; 10 data
	dq	0040fa000000ffffh	; 18 code, level 3
	dq	0040f2000000ffffh	; 20 data, level 3
	dq	0000890000000067h	; 28 TSS
	dq	00009a000000ffffh	; 30 16-bit code
	dq	000092000000ffffh	; 38 data, 16-bit
	dq	00cff2000000ffffh	; 40 flat data
gdtr:	dw	$-gdt-1
	dd	0
idtr:	dw	31h*8-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
	align 4
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
	section .bss
	alignb 8
idt:	resb	31h*8
base:	resd	1
oldcr0:	resd	1
oldcr4:	resd	1
cont:	resd	1
vec:	resd	1
err:	resd	1
savesp:	resd	1
lastcr2: resd	1
old:	resd	2
	resb	1024
stack3:	resb	1024
stack0:	resb	64
res:	resb	8000
