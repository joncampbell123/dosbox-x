; Test of the keyboard controller's one byte output buffer (ports 60h/64h) for DOS. A scan code is made with
; command D2h, so no key has to be pressed. Windows 2000 and XP read the command byte (20h) at startup, and got a
; waiting scan code that had been put over the unread answer.
; nasm -f bin -o KBD8042.COM kbd8042.asm
; Prints a line for each check, errorlevel 1 if one fails. Not run on a real machine.
	cpu 386
	org 100h

	cli
	call	flush
	mov	al,20h			; the command byte alone
	out	64h,al
	call	delay
	in	al,60h
	mov	[cmdb],al

	mov	al,20h			; two answers, not read in between
	out	64h,al
	mov	al,0a9h
	out	64h,al
	call	delay
	in	al,60h
	cmp	al,[cmdb]
	mov	si,m_two
	call	report
	call	delay
	in	al,60h
	cmp	al,0
	mov	si,m_two2
	call	report
	call	flush

	mov	bl,1eh			; a scan code and an answer at the same time
	call	key
	mov	al,20h
	out	64h,al
	call	delay
	in	al,60h
	cmp	al,[cmdb]
	mov	si,m_over
	call	report
	call	delay
	in	al,60h
	cmp	al,1eh
	mov	si,m_key
	call	report
	call	flush

	mov	bl,1eh			; an answer replaces an unread scan code
	call	key
	call	delay
	mov	al,20h
	out	64h,al
	call	delay
	in	al,60h
	cmp	al,[cmdb]
	mov	si,m_poll
	call	report
	call	flush

	mov	al,[cmdb]		; IRQ 1 off, a scan code, IRQ 1 on
	and	al,0feh
	call	setcmd
	mov	bl,1eh
	call	key
	call	delay
	call	irr
	test	al,2
	mov	si,m_off
	call	report
	mov	al,[cmdb]
	or	al,1
	call	setcmd
	call	irr
	and	al,2
	cmp	al,2
	mov	si,m_on
	call	report
	call	flush

	mov	al,0ffh			; keyboard reset: FAh, AAh, nothing else
	out	60h,al
	call	delay
	in	al,60h
	cmp	al,0fah
	mov	si,m_ack
	call	report
	mov	cx,1000			; the self test takes a while
.w:	call	delay
	in	al,64h
	test	al,1
	loopz	.w
	in	al,60h
	cmp	al,0aah
	mov	si,m_bat
	call	report
	call	delay
	in	al,64h
	test	al,1
	mov	si,m_end
	call	report
	call	flush

	mov	al,[cmdb]		; D3h: one byte as if from the mouse (IRQ 12 off)
	and	al,0fdh
	call	setcmd
	mov	al,0d3h
	out	64h,al
	mov	al,55h
	out	60h,al
	call	delay
	in	al,64h
	mov	ah,al
	in	al,60h
	test	ah,20h			; no mouse port: the byte went to the keyboard
	jnz	.aux
	mov	dx,m_skip
	mov	ah,9
	int	21h
	jmp	.noaux
.aux:	cmp	al,55h
	mov	si,m_aux
	call	report
	mov	al,0eeh			; the next byte is for the keyboard again: echo
	out	60h,al
	call	delay
	in	al,64h
	mov	ah,al
	in	al,60h
	and	ah,21h
	cmp	ax,1eeh
	mov	si,m_echo
	call	report
.noaux:	call	flush

	mov	al,[cmdb]
	call	setcmd
	call	flush
	sti
	mov	al,[failed]
	mov	ah,4ch
	int	21h

key:	mov	al,0d2h			; BL as if typed
	out	64h,al
	mov	al,bl
	out	60h,al
	ret
setcmd:	push	ax
	mov	al,60h
	out	64h,al
	pop	ax
	out	60h,al
	ret
irr:	mov	al,0ah
	out	20h,al
	in	al,20h
	ret
flush:	call	delay
	in	al,64h
	test	al,1
	jz	.r
	in	al,60h
	jmp	flush
.r:	ret
delay:	push	ax			; about 2 ms on the refresh bit of port 61h
	push	cx
	mov	cx,130
.a:	in	al,61h
	test	al,10h
	jz	.a
.b:	in	al,61h
	test	al,10h
	jnz	.b
	loop	.a
	pop	cx
	pop	ax
	ret
report:	mov	dx,m_pass		; ZF = pass, SI = text
	jz	.p
	mov	dx,m_fail
	mov	byte [failed],1
.p:	mov	ah,9
	int	21h
	mov	dx,si
	mov	ah,9
	int	21h
	ret

m_pass:	db	'PASS $'
m_fail:	db	'FAIL $'
m_two:	db	'first of two answers',13,10,'$'
m_two2:	db	'second of two answers',13,10,'$'
m_over:	db	'answer not overwritten by a scan code',13,10,'$'
m_key:	db	'scan code comes after the answer',13,10,'$'
m_poll:	db	'answer with a scan code unread',13,10,'$'
m_off:	db	'IRQ 1 disabled: not requested',13,10,'$'
m_on:	db	'IRQ 1 enabled with a scan code waiting: requested',13,10,'$'
m_ack:	db	'keyboard reset: FAh',13,10,'$'
m_bat:	db	'keyboard reset: AAh',13,10,'$'
m_end:	db	'keyboard reset: nothing after AAh',13,10,'$'
m_aux:	db	'D3h: byte from the mouse port',13,10,'$'
m_echo:	db	'D3h: the next byte goes to the keyboard',13,10,'$'
m_skip:	db	'SKIP D3h: no mouse port',13,10,'$'
failed:	db	0
cmdb:	db	0
