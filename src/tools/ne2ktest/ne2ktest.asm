; Test of the link status of the NE2000 emulation, for two DOSBox-X instances connected with ETHNET. No driver is loaded.
; nasm -f bin -o NE2KTEST.COM ne2ktest.asm
; NE2KTEST command, for a card at 300h (PC-98: LGY-98 at 10D0h). The Realtek cards are RTL8019AS and RTL8029AS.
;   S   start the card            P   stop the card
;   D   power down (Realtek cards)    W   power up again (Realtek cards)
;   U   wait for the link to be up, 20 s (Realtek cards)
;   N   wait for the link to be down, 20 s (Realtek cards)
;   T   send a broadcast, has to succeed
;   E   send a broadcast without a link, the transmit status has to say "carrier lost"
;   R   wait for a broadcast from another card, 20 s
;   B   send 200 frames of 1514 bytes, prints the time
;   C   count frames until none comes for 2 s, prints the number and the time from the first to the last
;   O   check that this is an original NE2000, without the registers of the RTL8019AS
; PC-98, for a Melco LGY-98 at 10D0h:
;   L   check the vendor ID, both reset ports, and reading and writing the EEPROM (it is restored)
;   I   print word 6 of the EEPROM, bit n is set for INT n of the C-bus
; Prints PASS or FAIL, errorlevel 1 if it fails.
	cpu 386
	org 100h
%include "../nettime.inc"

	push	word 0ffffh		; PC-98: LGY-98 at 10D0h
	pop	es
	cmp	word [es:3],0fd80h
	push	ds
	pop	es
	jne	.ibm
	mov	word [base],10d0h
	mov	word [dport],10d0h+200h
	mov	word [rport],10d0h+18h
.ibm:	mov	al,[82h]
	and	al,0dfh
	mov	[name1],al
	mov	si,cmds
.f:	cmp	byte [si],0
	je	fail
	cmp	[si],al
	je	.go
	add	si,3
	jmp	.f
.go:	call	[si+1]
	jc	fail
	mov	si,m_pass
	call	result
	mov	ax,4c00h
	int	21h
fail:	mov	si,m_fail
	call	result
	mov	ax,4c01h
	int	21h

cmds	db 'S'
	dw start
	db 'P'
	dw stop
	db 'D'
	dw pdown
	db 'W'
	dw pup
	db 'U'
	dw linkup
	db 'N'
	dw linkdn
	db 'T'
	dw txok
	db 'E'
	dw txerr
	db 'R'
	dw receive
	db 'B'
	dw burst
	db 'C'
	dw count
	db 'O'
	dw orig
	db 'L'
	dw lgy
	db 'I'
	dw lgyint
	db 0

%macro	outb 2
	mov	dx,[base]
	add	dx,%1
	mov	al,%2
	out	dx,al
%endmacro

start:	mov	dx,[rport]		; reset
	in	al,dx
	out	dx,al
	outb	0,21h
	outb	0eh,49h			; DCR: 16 bit
	outb	0ch,04h			; RCR: broadcasts
	outb	0dh,0
	outb	1,46h			; receive buffer 46h-7Fh
	outb	2,80h
	outb	3,46h
	outb	7,0ffh
	outb	0fh,0
	outb	0,61h
	outb	7,47h
	outb	0,22h
	clc
	ret

stop:	outb	0,21h
	clc
	ret

pdown:	mov	bl,2
	jmp	setpwr
pup:	mov	bl,0
setpwr:	call	isrtl
	jc	.r
	call	page3
	outb	1,0c0h
	mov	dx,[base]
	add	dx,6
	in	al,dx
	and	al,0fdh
	or	al,bl
	out	dx,al
	in	al,dx
	mov	bh,al
	outb	1,0
	call	page0
	and	bh,2
	cmp	bh,bl
	je	.ok
	stc
	ret
.ok:	clc
.r:	ret

linkup:	mov	bl,0
	jmp	waitl
linkdn:	mov	bl,4			; CONFIG0.BNC
waitl:	call	isrtl
	jc	.r
	call	tstart
.w:	call	page3
	mov	dx,[base]
	add	dx,3
	in	al,dx
	mov	bh,al
	call	page0
	and	bh,4
	cmp	bh,bl
	je	.ok
	call	tover
	jnc	.w
.r:	ret
.ok:	clc
	ret

orig:	call	isrtl
	cmc
	jc	.r
	call	page3			; used to end DOSBox-X
	mov	dx,[base]
	add	dx,3
	in	al,dx
	out	dx,al
	call	page0
	clc
.r:	ret

txok:	call	send
	and	al,0ah
	cmp	al,2
	jne	bad
	mov	dx,[base]
	add	dx,4		; TSR
	in	al,dx
	and	al,19h
	cmp	al,1
	jne	bad
	clc
	ret
txerr:	call	send
	and	al,0ah
	cmp	al,2			; not a transmit error (DP8390 datasheet)
	jne	bad
	mov	dx,[base]
	add	dx,4		; sent, carrier lost, not aborted
	in	al,dx
	and	al,19h
	cmp	al,11h
	jne	bad
	clc
	ret
bad:	stc
	ret

burst:	call	getmac
	outb	7,0ffh
	outb	8,0
	outb	9,40h
	outb	0ah,(1514 & 255)
	outb	0bh,(1514 >> 8)
	outb	0,12h
	mov	dx,[dport]
	mov	si,frame
	mov	cx,757
	rep	outsw
	outb	4,40h
	outb	5,(1514 & 255)
	outb	6,(1514 >> 8)
	call	tstart
	mov	bp,200
.n:	outb	7,0ah
	outb	0,26h
.w:	mov	dx,[base]
	add	dx,7
	in	al,dx
	test	al,8
	jnz	bad
	test	al,2
	jz	.w
	dec	bp
	jnz	.n
	call	ticks
	mov	bx,ax
	mov	ax,200
	call	ptime
	clc
	ret

count:	xor	bp,bp			; frames
	mov	byte [next],47h
	mov	word [last],0
	call	tstart
.w:	call	ticks
	mov	bx,ax
	mov	ax,364			; 20 s for the first, 2 s for the others
	or	bp,bp
	jz	.f
	mov	ax,[last]
	add	ax,36
.f:	cmp	bx,ax
	jae	.end
	outb	0,62h			; CURR
	mov	dx,[base]
	add	dx,7
	in	al,dx
	mov	bh,al
	outb	0,22h
	cmp	bh,[next]
	je	.w
	or	bp,bp
	jnz	.t
	call	tstart			; time starts with the first
.t:	inc	bp
	call	ticks
	mov	[last],ax
	outb	8,1			; next page, from the packet header
	outb	9,[next]
	outb	0ah,1
	outb	0bh,0
	outb	0,0ah
	mov	dx,[dport]
	in	al,dx
	mov	[next],al
	dec	al
	cmp	al,46h
	jae	.b
	mov	al,7fh
.b:	mov	dx,[base]
	add	dx,3		; BNRY
	out	dx,al
	jmp	.w
.end:	mov	ax,bp
	mov	bx,[last]
	call	ptime
	cmp	bp,1
	ret

ticks:	tick	ax
	sub	ax,cx
	ret

ptime:	push	bx			; AX frames, BX ticks
	call	dec16
	mov	si,m_frames
	call	puts
	pop	ax
	mov	bx,55
	mul	bx
	call	dec16
	mov	si,m_ms
	jmp	puts

dec16:	mov	bx,10
	xor	cx,cx
.d:	xor	dx,dx
	div	bx
	push	dx
	inc	cx
	or	ax,ax
	jnz	.d
.p:	pop	dx
	add	dl,'0'
	mov	ah,2
	int	21h
	loop	.p
	ret

getmac:	outb	8,0			; source address = address of the card
	outb	9,0
	outb	0ah,12
	outb	0bh,0
	outb	0,0ah
	mov	dx,[dport]
	mov	di,frame+6
	mov	cx,6
.l:	in	ax,dx
	stosb
	loop	.l
	ret

send:	call	getmac
	outb	7,0ffh			; frame to page 40h
	outb	8,0
	outb	9,40h
	outb	0ah,60
	outb	0bh,0
	outb	0,12h
	mov	dx,[dport]
	mov	si,frame
	mov	cx,30
	rep	outsw
	outb	4,40h
	outb	5,60
	outb	6,0
	outb	0,26h
	call	tstart
.w:	mov	dx,[base]
	add	dx,7
	in	al,dx
	test	al,0ah
	jnz	.r
	call	tover
	jnc	.w
	xor	al,al
.r:	ret

receive:
	call	tstart
.w:	mov	dx,[base]
	add	dx,7
	in	al,dx
	test	al,1
	jnz	.got
	call	tover
	jnc	.w
	ret
.got:	out	dx,al
	outb	8,4+12			; EtherType of the first packet
	outb	9,47h
	outb	0ah,2
	outb	0bh,0
	outb	0,0ah
	mov	dx,[dport]
	in	ax,dx
	cmp	ax,0b588h
	jne	bad
	clc
	ret

isrtl:	call	page0			; CF=0: RTL8019AS
	mov	dx,[base]
	add	dx,0ah
	in	al,dx
	cmp	al,'P'
	jne	.n
	inc	dx
	in	al,dx
	cmp	al,'p'
	je	.y
	cmp	al,'C'			; RTL8029AS
	jne	.n
.y:	clc
	ret
.n:	stc
	ret

page3:	mov	ah,0c0h
	jmp	page
page0:	mov	ah,0
page:	mov	dx,[base]
	in	al,dx
	and	al,3bh
	or	al,20h
	or	al,ah
	out	dx,al
	ret

tstart:	tick	cx
	ret
tover:	mov	ax,1680h		; CF=1 after 20 s
	int	2fh
	tick	ax
	sub	ax,cx
	cmp	ax,364
	cmc
	ret

lgy:	mov	dx,10d0h+30ah
	in	al,dx
	or	al,al
	jne	bad
	inc	dx
	in	al,dx
	cmp	al,40h
	jne	bad
	inc	dx
	in	al,dx
	cmp	al,26h
	jne	bad
	mov	bx,10d0h+18h		; reset: ISR bit 7
	call	.rst
	jnz	bad
	mov	bx,10d0h+300h
	call	.rst
	jnz	bad
	mov	bx,180h+0fh		; write without write enable: nothing happens
	call	eeread
	mov	di,ax
	mov	cx,1234h
	mov	bx,140h+0fh
	call	eewrite
	mov	bx,180h+0fh
	call	eeread
	cmp	ax,di
	jne	bad
	mov	bx,130h			; write enable
	call	eecmd
	mov	bx,140h+0fh
	mov	cx,1234h
	call	eewrite
	mov	bx,180h+0fh
	call	eeread
	push	ax
	mov	bx,140h+0fh		; restore
	mov	cx,di
	call	eewrite
	mov	bx,100h			; write disable
	call	eecmd
	mov	bx,180h+0fh
	call	eeread
	pop	bx
	cmp	bx,1234h
	jne	bad
	cmp	ax,di
	jne	bad
	clc
	ret
.rst:	mov	dx,10d0h		; start, then reset
	mov	al,22h
	out	dx,al
	add	dx,7
	in	al,dx
	test	al,80h
	jnz	.r
	mov	dx,bx
	in	al,dx
	mov	dx,10d7h
	in	al,dx
	and	al,80h
	xor	al,80h
.r:	ret

lgyint:	mov	bx,180h+6
	call	eeread
	mov	si,m_int
	push	ax
	call	puts
	pop	ax
	call	dec16
	mov	si,m_nl
	call	puts
	clc
	ret

; EEPROM at 13DDh: bit 3 clock, 2 chip select, 1 data in, 0 data out. BX = start bit, opcode, address (9 bits)
eebit:	mov	dx,10d0h+30dh		; CF = data in
	mov	al,4
	jnc	.z
	or	al,2
.z:	out	dx,al
	or	al,8
	out	dx,al
	ret
eesend:	push	bx			; leaves chip select on
	push	cx
	shl	bx,7
	mov	cx,9
.b:	shl	bx,1
	call	eebit
	loop	.b
	pop	cx
	pop	bx
	ret
eeoff:	mov	dx,10d0h+30dh
	push	ax
	xor	al,al
	out	dx,al
	pop	ax
	ret
eecmd:	call	eesend
	jmp	eeoff
eewrite:call	eesend			; CX = data
	push	cx
	push	bx
	mov	bx,cx
	mov	cx,16
.b:	shl	bx,1
	call	eebit
	loop	.b
	pop	bx
	pop	cx
	jmp	eeoff
eeread:	or	bx,100h			; returns AX
	call	eesend
	push	cx
	push	bx
	mov	cx,17			; the first bit is a zero
	xor	bx,bx
.b:	in	al,dx
	shr	al,1
	rcl	bx,1
	clc
	call	eebit
	loop	.b
	mov	ax,bx
	pop	bx
	pop	cx
	jmp	eeoff

result:	push	si
	mov	si,name1
	call	puts
	pop	si
puts:	lodsb
	or	al,al
	jz	.r
	mov	dl,al
	mov	ah,2
	int	21h
	jmp	puts
.r:	ret

m_int	db 'EEPROM word 6 = ',0
m_nl	db 13,10,0
name1	db '? ',0
m_pass	db 'PASS',13,10,0
m_fail	db 'FAIL',13,10,0
m_frames db ' frames ',0
m_ms	db ' ms ',0
next	db 0
base	dw 300h
dport	dw 310h
rport	dw 31fh
last	dw 0
	align 2
frame	db 0ffh,0ffh,0ffh,0ffh,0ffh,0ffh, 2,0,0,0,0,1, 88h,0b5h
	times 1500 db 5ah
