; Test of the link status of the NE2000 emulation, for two DOSBox-X instances connected with ETHNET. No driver is loaded.
; nasm -f bin -o NE2KTEST.COM ne2ktest.asm
; NE2KTEST command, for a card at 300h. The Realtek cards are RTL8019AS and RTL8029AS.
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
; Prints PASS or FAIL, errorlevel 1 if it fails.
	cpu 386
	org 100h
BASE	equ 300h

	mov	al,[82h]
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
	db 0

%macro	outb 2
	mov	dx,BASE+%1
	mov	al,%2
	out	dx,al
%endmacro

start:	mov	dx,BASE+1fh		; reset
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
	mov	dx,BASE+6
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
	mov	dx,BASE+3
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
	mov	dx,BASE+3
	in	al,dx
	out	dx,al
	call	page0
	clc
.r:	ret

txok:	call	send
	and	al,0ah
	cmp	al,2
	jne	bad
	mov	dx,BASE+4		; TSR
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
	mov	dx,BASE+4		; sent, carrier lost, not aborted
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
	mov	dx,BASE+10h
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
.w:	mov	dx,BASE+7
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
	mov	dx,BASE+7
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
	mov	dx,BASE+10h
	in	al,dx
	mov	[next],al
	dec	al
	cmp	al,46h
	jae	.b
	mov	al,7fh
.b:	mov	dx,BASE+3		; BNRY
	out	dx,al
	jmp	.w
.end:	mov	ax,bp
	mov	bx,[last]
	call	ptime
	cmp	bp,1
	ret

ticks:	push	es
	push	40h
	pop	es
	mov	ax,[es:6ch]
	pop	es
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
	mov	dx,BASE+10h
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
	mov	dx,BASE+10h
	mov	si,frame
	mov	cx,30
	rep	outsw
	outb	4,40h
	outb	5,60
	outb	6,0
	outb	0,26h
	call	tstart
.w:	mov	dx,BASE+7
	in	al,dx
	test	al,0ah
	jnz	.r
	call	tover
	jnc	.w
	xor	al,al
.r:	ret

receive:
	call	tstart
.w:	mov	dx,BASE+7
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
	mov	dx,BASE+10h
	in	ax,dx
	cmp	ax,0b588h
	jne	bad
	clc
	ret

isrtl:	call	page0			; CF=0: RTL8019AS
	mov	dx,BASE+0ah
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
page:	mov	dx,BASE
	in	al,dx
	and	al,3bh
	or	al,20h
	or	al,ah
	out	dx,al
	ret

tstart:	push	es
	push	40h
	pop	es
	mov	cx,[es:6ch]
	pop	es
	ret
tover:	mov	ax,1680h		; CF=1 after 20 s
	int	2fh
	push	es
	push	40h
	pop	es
	mov	ax,[es:6ch]
	pop	es
	sub	ax,cx
	cmp	ax,364
	cmc
	ret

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

name1	db '? ',0
m_pass	db 'PASS',13,10,0
m_fail	db 'FAIL',13,10,0
m_frames db ' frames ',0
m_ms	db ' ms ',0
next	db 0
last	dw 0
	align 2
frame	db 0ffh,0ffh,0ffh,0ffh,0ffh,0ffh, 2,0,0,0,0,1, 88h,0b5h
	times 1500 db 5ah
