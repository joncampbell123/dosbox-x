; FPUSTATE.COM: the x87/MMX and SSE registers must be the same after DOS and BIOS calls, where a CPU core
; that keeps them somewhere else (the host FPU, the KVM vCPU) may have to hand them over to the rest of
; the emulator and take them back. Also with the values a CPU does not write with XSAVE, because
; they are the initial ones: all XMM registers 0, or the x87 as FNINIT leaves it.
; "FPUSTATE S" does one case only, for savestate.py: it writes READY.TXT and waits 3 seconds, for a state to be
; saved, and loaded in another DOSBox-X.
; Needs a CPU with SSE (cputype=pentium_iii). Prints one line per case, "ok" or "wrong" and what it read.
; nasm -f bin -o FPUSTATE.COM fpustate.asm
	org	100h
	cpu	katmai
start:	mov	eax,cr4
	or	eax,600h		; OSFXSR, OSXMMEXCPT
	mov	cr4,eax
	fninit
	cmp	byte [80h],0
	jne	saved
	call	fillx
	mov	dx,m_xmm
	call	check
	mov	dword [csr],1fa0h	; MXCSR with the inexact flag
	ldmxcsr	[csr]
	mov	dx,m_csr
	call	check
	mov	dword [csr],7f80h	; round to 0
	ldmxcsr	[csr]
	mov	dx,m_csr
	call	check
	call	zerox			; the XMM registers 0, and MXCSR 1F80h: the initial state
	mov	dword [csr],1f80h
	ldmxcsr	[csr]
	mov	dx,m_xmm0
	call	check
	call	fillx
	mov	dx,m_xmm
	call	check
	fld1				; x87
	fldpi
	mov	dx,m_x87
	call	check
	fninit
	mov	dx,m_init
	call	check
	movq	mm0,[pat]		; MMX
	movq	mm5,[pat+8]
	mov	dx,m_mmx
	call	check
	pxor	mm0,mm0
	pxor	mm5,mm5
	emms
	fninit
	mov	dx,m_init
	call	check
	movq	mm5,[pat]
	mov	dx,m_mmx
	call	check
	mov	ax,4c00h
	int	21h

saved:	call	fillx
	mov	dword [csr],7fa0h
	ldmxcsr	[csr]
	fld1
	fldpi
	mov	ah,3ch
	xor	cx,cx
	mov	dx,ready
	int	21h
	mov	bx,ax
	mov	ah,3eh
	int	21h
	mov	word [ticks],55
	mov	dx,m_saved
	call	check
	mov	ax,4c00h
	int	21h

fillx:	movups	xmm0,[pat]
	movups	xmm3,[pat+8]
	movups	xmm7,[pat+16]
	ret
zerox:
%assign i 0
%rep 8
	xorps	xmm%+i,xmm%+i
%assign i i+1
%endrep
	ret

; DX = name. FXSAVE before and after some calls, compare
check:	mov	ah,9
	push	dx
	fxsave	[before]
	mov	cx,[ticks]
.l:	push	cx
	mov	ah,2ch			; DOS: get time
	int	21h
	mov	ah,3ch			; DOS: write a file. Closing it runs guest code from DOSBox-X code, which
	xor	cx,cx			; needs the whole CPU state
	mov	dx,tmpf
	int	21h
	mov	bx,ax
	mov	ah,40h
	mov	cx,1
	int	21h
	mov	ah,3eh
	int	21h
	mov	ah,41h
	mov	dx,tmpf
	int	21h
	mov	ah,1			; BIOS: keyboard status
	int	16h
	mov	ah,0fh			; BIOS: video mode
	int	10h
	mov	ah,0			; wait for the next timer interrupt
	int	1ah
	mov	bx,dx
.w:	mov	ah,0
	int	1ah
	cmp	dx,bx
	je	.w
	pop	cx
	loop	.l
	pop	dx
	mov	ah,9
	int	21h
	fxsave	[after]
	mov	bp,m_ok
	mov	bx,0			; FCW, FSW, tag, then MXCSR, then the registers
	mov	cx,5
	call	cmpb
	mov	bx,24
	mov	cx,4
	call	cmpb
	mov	bx,32
	mov	cx,256
	call	cmpb
	mov	dx,bp
	mov	ah,9
	int	21h
	mov	ax,[after]		; FCW, MXCSR, XMM0, ST0 low words
	call	hex
	mov	ax,[after+24]
	call	hex
	mov	ax,[after+160]
	call	hex
	mov	ax,[after+32]
	call	hex
	mov	ax,[after+32+5*16]
	call	hex
	mov	dx,m_nl
	mov	ah,9
	int	21h
	ret
cmpb:	mov	al,[before+bx]
	cmp	al,[after+bx]
	je	.s
	mov	bp,m_bad
.s:	inc	bx
	loop	cmpb
	ret
hex:	mov	cx,4
.l:	rol	ax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	mov	ah,2
	int	21h
	pop	ax
	loop	.l
	mov	dl,' '
	mov	ah,2
	int	21h
	ret

tmpf:	db "FPUSTATE.TMP",0
ready:	db "READY.TXT",0
m_saved: db "STATE  $"
m_xmm:	db "XMM    $"
m_xmm0:	db "XMM 0  $"
m_csr:	db "MXCSR  $"
m_x87:	db "x87    $"
m_init:	db "FNINIT $"
m_mmx:	db "MMX    $"
m_ok:	db "ok    $"
m_bad:	db "wrong $"
m_nl:	db 13,10,"$"
	align	4
csr:	dd 0
ticks:	dw 3,0
pat:	dq 0123456789abcdefh,0fedcba9876543210h,1122334455667788h,99aabbccddeeff00h
	align	16
before:	times 512 db 0
after:	times 512 db 0
