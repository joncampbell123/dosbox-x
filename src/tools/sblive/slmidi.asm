; Test of the MIDI and timer bits of the SB Live!'s interrupt status register (IPR) for DOS. A MIDI bit is set only
; while its interrupt is enabled in INTE, and the receive bit goes when the last byte is read: the interrupt handler
; of Windows XP's driver ignores an interrupt with a MIDI bit set, also if its timer interrupt is pending.
; Taken from what the drivers need, not measured on a card. Needs [sblive] type=sblive.
; nasm -f bin -o SLMIDI.COM slmidi.asm
; Prints a line for each check, errorlevel 1 if one fails. No interrupt is taken, the IRQ is masked.
	cpu 386
	org 100h

	mov	ax,0b102h		; PCI BIOS: find the EMU10K1
	mov	cx,2
	mov	dx,1102h
	xor	si,si
	int	1ah
	mov	dx,m_nocard
	jc	fatal
	mov	ax,0b109h		; BAR 0
	mov	di,10h
	int	1ah
	and	cl,0e0h
	mov	[base],cx
	in	al,0a1h			; mask IRQ 8-15 and 3-7
	mov	ah,al
	in	al,21h
	push	ax
	or	al,0f8h
	out	21h,al
	mov	al,0ffh
	out	0a1h,al

	xor	eax,eax
	call	inte
	mov	eax,0ffffffffh
	call	ack
	mov	al,0ffh			; UART reset: the card answers FEh
	call	cmd
	call	midi
	mov	si,m_off
	mov	eax,0
	call	expect
	call	data
	cmp	al,0feh
	sete	al
	mov	si,m_ack
	call	report

	mov	eax,1			; receive interrupt on
	call	inte
	call	midi
	mov	si,m_rxnone
	mov	eax,0
	call	expect
	mov	al,0ffh
	call	cmd
	call	midi
	mov	si,m_rx
	mov	eax,80h
	call	expect
	call	data
	call	midi
	mov	si,m_rxread
	mov	eax,0
	call	expect
	mov	al,0ffh			; a byte that waits when the interrupt is enabled
	call	cmd
	xor	eax,eax
	call	inte
	mov	eax,1
	call	inte
	call	midi
	mov	si,m_rxwait
	mov	eax,80h
	call	expect
	call	data

	mov	eax,2			; transmit interrupt on: the transmitter is empty
	call	inte
	call	midi
	mov	si,m_tx
	mov	eax,100h
	call	expect
	mov	eax,100h
	call	ack
	call	midi
	mov	si,m_txack
	mov	eax,0
	call	expect
	mov	al,0ffh
	call	cmd
	call	midi
	mov	si,m_txagain
	mov	eax,100h
	call	expect
	call	data
	xor	eax,eax
	call	inte
	call	midi
	mov	si,m_txoff
	mov	eax,0
	call	expect

	mov	dx,[base]		; the timer alone, as Windows XP uses it
	add	dx,1ah
	mov	ax,48
	out	dx,ax
	mov	al,0ffh
	call	cmd
	mov	eax,4
	call	inte
	mov	ax,40h
	mov	es,ax
	mov	bx,[es:6ch]
	add	bx,2
.w:	cmp	bx,[es:6ch]
	jns	.w
	mov	dx,[base]
	add	dx,8
	in	eax,dx
	and	eax,380h
	mov	ebx,eax
	mov	si,m_timer
	mov	eax,200h
	call	expect
	call	data

	xor	eax,eax
	call	inte
	mov	eax,0ffffffffh
	call	ack
	pop	ax
	out	21h,al
	mov	al,ah
	out	0a1h,al
	mov	al,[failed]
	mov	ah,4ch
	int	21h
fatal:	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h

inte:	mov	dx,[base]		; INTE = EAX
	add	dx,0ch
	out	dx,eax
	ret
ack:	mov	dx,[base]		; IPR: clear the bits in EAX
	add	dx,8
	out	dx,eax
	ret
midi:	mov	dx,[base]		; EBX = MIDI bits of IPR
	add	dx,8
	in	eax,dx
	and	eax,180h
	mov	ebx,eax
	ret
cmd:	mov	dx,[base]		; MPU-401 command AL
	add	dx,19h
	out	dx,al
	ret
data:	mov	dx,[base]		; AL = MPU-401 data
	add	dx,18h
	in	al,dx
	ret

; EBX as EAX, SI=text; report: AL=1 pass
expect:	cmp	eax,ebx
	sete	al
report:	mov	dx,m_pass
	test	al,al
	jnz	.p
	mov	dx,m_fail
	mov	byte [failed],1
.p:	mov	ah,9
	int	21h
	mov	dx,si
	mov	ah,9
	int	21h
	ret

m_nocard:  db	'No SB Live!',13,10,'$'
m_pass:	   db	'PASS $'
m_fail:	   db	'FAIL $'
m_off:	   db	'interrupts off: no MIDI bit after a command',13,10,'$'
m_ack:	   db	'reset answered with FEh',13,10,'$'
m_rxnone:  db	'receive on, nothing received: no bit',13,10,'$'
m_rx:	   db	'receive bit with a byte',13,10,'$'
m_rxread:  db	'receive bit gone after reading it',13,10,'$'
m_rxwait:  db	'receive bit when enabled with a byte waiting',13,10,'$'
m_tx:	   db	'transmit bit when enabled',13,10,'$'
m_txack:   db	'transmit bit acknowledged',13,10,'$'
m_txagain: db	'transmit bit after the next byte',13,10,'$'
m_txoff:   db	'transmit bit gone when disabled',13,10,'$'
m_timer:   db	'timer interrupt pending without MIDI bits',13,10,'$'
failed:	db	0
	align	2
base:	dw	0
