; PCIBIOS.COM: calls the PCI BIOS with the registers of each line of the table, through INT 1Ah in real mode (line R) and
; through the entry point for protected mode that AX=B101h returns in EDI (line P, 32-bit code), and prints EAX, EBX, ECX,
; EDX, EDI and the carry flag after it. P also has the difference of ESP, which has to be 0.
;
; It needs a 386 in real mode (no EMM386). PCIBIOS alone only reads and can run on any PC. PCIBIOS W also writes to the
; bridge at device 6 of DOSBox-X, do not use it on a real one.
	org	100h
	cpu	386
	cld
	mov	si,81h		; W on the command line?
.arg:	lodsb
	cmp	al,13
	je	.noarg
	and	al,0DFh
	cmp	al,'W'
	jne	.arg
	mov	byte [writes],1
.noarg:	smsw	ax
	test	al,1
	mov	dx,m_v86
	jnz	fail

	mov	ax,0B101h
	xor	edi,edi
	stc
	int	1Ah
	jc	.nopci
	test	ah,ah
	jnz	.nopci
	cmp	edx,20494350h	; 'PCI '
	je	.pci
.nopci:	mov	dx,m_nopci
	jmp	fail
.pci:
	mov	[entry],edi
	mov	dx,m_entry
	mov	ah,9
	int	21h
	mov	eax,edi
	call	hex8
	call	newline
	cmp	edi,0E0000h	; not one: the BIOS leaves EDI alone, as later versions of the specification have it
	jb	.noentry
	cmp	edi,0FFFFFh
	ja	.noentry
	mov	byte [usable],1
	call	setup
	jmp	short .start
.noentry: mov	dx,m_noentry
	mov	ah,9
	int	21h
.start:	mov	si,table
.next:	mov	eax,[si]
	test	eax,eax
	jnz	.call
	cmp	byte [writes],0
	je	exit
	mov	byte [writes],0
	mov	si,wtable
	jmp	short .next
.call:	test	eax,ONLY_P
	jnz	.prot
	call	load
	push	ds
	push	es
	push	si
	mov	si,0		; index of the device: the first one
	stc
	int	1Ah
	pop	si
	pop	es
	pop	ds
	call	store
	mov	dl,'R'
	call	print
	call	newline
.prot:	cmp	byte [usable],0
	je	.skip
	test	dword [si],ONLY_R
	jnz	.skip
	call	load
	call	protcall
	mov	dl,'P'
	call	print
	mov	eax,[espdiff]
	call	hex8
	call	newline
.skip:	add	si,20
	jmp	short .next
fail:	mov	ah,9
	int	21h
exit:	int	20h

load:	mov	eax,[si]
	and	eax,~ONLY_BOTH
	mov	ebx,[si+4]
	mov	ecx,[si+8]
	mov	edx,[si+12]
	mov	edi,[si+16]
	ret

store:	mov	[r_eax],eax	; does not change the carry flag
	mov	[r_ebx],ebx
	mov	[r_ecx],ecx
	mov	[r_edx],edx
	mov	[r_edi],edi
	mov	eax,0
	adc	eax,0
	mov	[r_cf],eax
	ret

print:	mov	ah,2		; DL and the results
	int	21h
	mov	dl,' '
	int	21h
	mov	bx,results
.reg:	mov	eax,[bx]
	call	hex8
	add	bx,4
	cmp	bx,results+24
	jb	.reg
	ret

hex8:	mov	cx,8		; EAX and a space
.digit:	rol	eax,4
	push	eax
	and	al,15
	add	al,90h
	daa
	adc	al,40h
	daa
	mov	dl,al
	mov	ah,2
	int	21h
	pop	eax
	loop	.digit
	mov	dl,' '
	mov	ah,2
	int	21h
	ret

newline: mov	dl,13
	mov	ah,2
	int	21h
	mov	dl,10
	int	21h
	ret

ONLY_R	equ	80000000h	; in EAX of the table: this line is only for real mode
ONLY_P	equ	40000000h	; or only for protected mode
ONLY_BOTH equ	ONLY_R|ONLY_P

; descriptors with the address of this program
setup:	xor	eax,eax
	mov	ax,cs
	mov	[realjmp+2],ax
	shl	eax,4
	mov	[base],eax
	mov	[code16+2],ax
	mov	[data16+2],ax
	mov	[code32+2],ax
	mov	ebx,eax
	shr	ebx,16
	mov	[code16+4],bl
	mov	[data16+4],bl
	mov	[code32+4],bl
	add	eax,gdt
	mov	[gdtr+2],eax
	ret

; calls the entry point in flat 32-bit protected mode, with the registers as they are
protcall:
	pushad
	mov	[real_sp],sp
	mov	[real_ss],ss
	cli
	lgdt	[gdtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	18h:.prot
	bits	32
.prot:	mov	ax,20h
	mov	ds,ax
	mov	es,ax
	mov	ebp,[cs:base]
	movzx	eax,word [ds:ebp+real_sp]
	mov	ss,[ds:ebp+flatsel]
	lea	esp,[ebp+stacktop]
	mov	edi,[ebp+eax]	; from PUSHAD
	mov	ebx,[ebp+eax+16]
	mov	edx,[ebp+eax+20]
	mov	ecx,[ebp+eax+24]
	mov	eax,[ebp+eax+28]
	xor	esi,esi		; index of the device
	push	ebp
	push	ebp		; what is behind the return address must not matter
	mov	[ebp+espdiff],esp
	stc
	call	far [ebp+entry]
	mov	ebp,[cs:base]
	mov	[ebp+r_eax],eax
	mov	[ebp+r_ebx],ebx
	mov	[ebp+r_ecx],ecx
	mov	[ebp+r_edx],edx
	mov	[ebp+r_edi],edi
	mov	eax,0
	adc	eax,0
	mov	[ebp+r_cf],eax
	sub	[ebp+espdiff],esp
	neg	dword [ebp+espdiff]
	jmp	8:.prot16
	bits	16
.prot16: mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0FEh
	mov	cr0,eax
	jmp	far [realjmp]
.real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	ss,[real_ss]
	mov	sp,[real_sp]
	sti
	popad
	ret

	align	4
;		EAX		EBX	ECX (device)	EDX (vendor)	EDI
table	dd	1111B101h,	0,	0,		0,		0	; installation check
	dd	0000B102h,	0,	7110h,		8086h,		0	; the PIIX4 bridge, device 6
	dd	0000B102h,	0,	1234h,		4321h,		0	; no such device
	dd	0000B102h,	0,	0FFFFh,		0FFFFh,		0	; what an empty slot has
	dd	0000B102h,	0,	1234h,		0FFFFh,		0
	dd	0000B103h,	0,	060100h,	0,		0	; ISA bridge by its class code
	dd	0000B103h,	0,	123456h,	0,		0	; no such class
	dd	0000B106h,	0,	0,		0,		0	; special cycle
	dd	0000B108h,	30h,	55555555h,	0,		0Ah	; read a byte
	dd	0000B109h,	30h,	55555555h,	0,		2	; a word
	dd	0000B10Ah,	30h,	55555555h,	0,		0	; a dword
	dd	0000B10Ah,	0F8h,	55555555h,	0,		0	; of an empty slot
	dd	0000B17Fh,	0,	0,		0,		0	; no such function
	dd	0
; PIRQ registers, which have no effect in DOSBox-X. Both write, with other values, and both read it back each time.
wtable:
	dd	ONLY_R|0000B10Bh,	30h,	00000008Ah,	0,		60h	; write a byte
	dd	0000B10Ah,	30h,	000000000h,	0,		60h
	dd	ONLY_P|0000B10Bh,	30h,	000000005h,	0,		60h
	dd	0000B10Ah,	30h,	000000000h,	0,		60h
	dd	ONLY_R|0000B10Ch,	30h,	000000B09h,	0,		62h	; write a word
	dd	0000B10Ah,	30h,	000000000h,	0,		60h
	dd	ONLY_P|0000B10Ch,	30h,	000000A8Bh,	0,		62h
	dd	0000B10Ah,	30h,	000000000h,	0,		60h
	dd	ONLY_R|0000B10Dh,	30h,	080808080h,	0,		60h	; write a dword
	dd	0000B10Ah,	30h,	000000000h,	0,		60h
	dd	ONLY_P|0000B10Dh,	30h,	00A0B8583h,	0,		60h
	dd	0000B10Ah,	30h,	000000000h,	0,		60h
	dd	0

	align	8
gdt	dq	0
code16	dw	0FFFFh,0,9B00h,0	; 08h
data16	dw	0FFFFh,0,9300h,0	; 10h
code32	dw	0FFFFh,0,9B00h,0CFh	; 18h, this program
	dw	0FFFFh,0,9300h,0CFh	; 20h, flat
	dw	0FFFFh,0,9B00h,0CFh	; 28h, flat, for the PCI BIOS
gdtr	dw	47
	dd	0
flatsel	dw	20h
entry	dd	0
	dw	28h
realjmp	dw	protcall.real,0
base	dd	0
real_sp	dw	0
real_ss	dw	0
writes	db	0
usable	db	0
m_entry	db	'Protected mode entry point (EDI): $'
m_noentry db	'There is none in the BIOS.',13,10,'$'
m_v86	db	'The CPU is not in real mode, run this without EMM386 and Windows.',13,10,'$'
m_nopci	db	'No PCI BIOS.',13,10,'$'

	absolute $
	alignb	4
results:
r_eax	resd	1
r_ebx	resd	1
r_ecx	resd	1
r_edx	resd	1
r_edi	resd	1
r_cf	resd	1
espdiff	resd	1
	resb	2048
stacktop:
