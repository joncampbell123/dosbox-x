; Test of an NDIS 2.0 Protocol Manager with a network card (MAC) driver, the built-in ones of DOSBox-X or PROTMAN.DOS
; and a driver such as NE2000.DOS. The program is a protocol driver that binds to the card driver.
; nasm -f bin -o NDISTEST.COM ndistest.asm
; NDISTEST T     calls the functions with good and bad arguments and prints what they return
; NDISTEST S [f] sends each frame back to the station it came from, until a "quit" frame or 60 s without one
; NDISTEST C [f] finds the other side with a broadcast, then sends frames of all kinds of sizes and compares the answers
; f: D = leave indications disabled until IndicationComplete, M = find the server with a multicast address (both sides)
; Prints PASS or FAIL, errorlevel 1 if a check fails. The protocol stays bound: restart the machine afterwards.
	cpu 386
	org 100h

MAXF	equ 1514				; largest frame

%macro	say 1
	mov	si,%%s
	call	puts
	jmp	%%e
%%s:	db	%1,0
%%e:
%endmacro
%macro	request 3				; opcode, Param1, address for Param2 or 0
	push	word [protid]
	push	word [handle]
	push	word %2
%ifidn %3,0
	push	word 0
%else
	push	ds
%endif
	push	word %3
	push	word %1
	push	word [macds]
	call	far [macreq]
%endmacro

start:	mov	di,bss				; DOS does not clear it
	mov	cx,bssend-bss
	xor	al,al
	rep	stosb
	mov	sp,stackend			; PROTMAN 2.1 loads its overlay when it binds
	mov	bx,1000h
	mov	ah,4ah
	int	21h
	mov	[cct+22h],cs
	mov	[cct+26h],cs
	mov	[cct+2ah],cs
	mov	[cct+36h],cs
	mov	[ldisp+2],cs
	mov	[ldisp+0ah],cs
	mov	[ldisp+0eh],cs
	mov	[ldisp+12h],cs
	mov	[ldisp+16h],cs
	mov	[ldisp+1ah],cs
	mov	[ldisp+1eh],cs

	mov	al,[82h]
	and	al,0dfh
	mov	[mode],al
	mov	al,[84h]
	and	al,0dfh
	mov	[how],al

	mov	dx,devname
	mov	ax,3dc2h
	int	21h
	mov	si,m_none
	jc	fail
	mov	[pmhandle],ax
	cmp	byte [mode],'T'
	jne	.quiet
	call	protman
	jmp	functions
.quiet:	mov	byte [quiet],1
	call	protman
	mov	byte [quiet],0
	mov	si,m_bind
	cmp	word [macreq+2],0
	je	fail
	jmp	network

; ---- The Protocol Manager

protman:
	say	'Info '
	call	clear
	mov	ax,1
	call	pm
	mov	ax,[req+12]
	call	hexw
	call	nl
	cmp	byte [quiet],0
	jne	.noimage
	cmp	word [req+2],0
	jne	.noimage
	les	bx,[req+4]
.sect:	mov	ax,es
	or	ax,bx
	jz	.noimage
	say	'['
	lea	si,[bx+8]
	call	eputs
	say	']'
	call	nl
	push	es
	push	bx
	add	bx,18h
	mov	ax,[es:bx]			; the first one is always there
.key:	say	'  '
	lea	si,[bx+8]
	call	eputs
	mov	cx,[es:bx+18h]
	lea	si,[bx+1ah]
	jcxz	.kend
.par:	mov	al,' '
	call	putc
	mov	ax,[es:si]
	mov	dx,[es:si+2]
	push	ax
	call	hexw
	mov	al,':'
	call	putc
	mov	ax,dx
	call	hexw
	mov	al,':'
	call	putc
	add	si,4
	pop	ax
	or	ax,ax
	jz	.num
	call	eputs
	jmp	.pnext
.num:	mov	ax,[es:si+2]
	call	hexw
	mov	ax,[es:si]
	call	hexw
.pnext:	add	si,dx
	loop	.par
.kend:	call	nl
	les	bx,[es:bx]
	mov	ax,es
	or	ax,bx
	jnz	.key
	pop	bx
	pop	es
	les	bx,[es:bx]
	jmp	.sect
.noimage:
	say	'Path '
	call	clear
	mov	word [req+4],buf
	mov	[req+6],ds
	mov	word [req+12],80
	mov	ax,5
	call	pm
	push	ds
	pop	es
	mov	si,buf
	call	eputs
	call	nl
	say	'Function 0, 11, 101h '
	call	clear
	xor	ax,ax
	call	pm
	mov	ax,11
	call	pm
	mov	ax,101h
	call	pm
	call	nl
	say	'Module: status, without name, register, again, status '
	call	clear
	call	.status
	call	clear
	mov	ax,10
	call	pm
	call	.reg
	mov	ax,[cct+20h]
	mov	[protid],ax
	call	hexw
	mov	al,' '
	call	putc
	call	.reg
	call	clear
	call	.status
	call	nl
	say	'Linkage '
	call	clear
	mov	ax,4
	call	pm
	call	nl
	mov	eax,[req+4]
	mov	[pmentry],eax
	mov	ax,[req+12]
	mov	[pmds],ax
	say	'Direct call: function 0, bind '
	call	clear
	xor	ax,ax
	call	pmcall
	call	clear
	mov	word [req+4],failing
	mov	[req+6],ds
	mov	ax,3
	call	pmcall
	mov	si,failing
	push	ds
	pop	es
	call	eputs
	mov	al,'/'
	call	putc
	mov	si,failing+16
	call	eputs
	mov	al,' '
	call	putc
	mov	al,[binds]
	call	hex
	mov	al,[lastbind]
	call	hex
	mov	al,' '
	call	putc
	mov	ax,[bindax]
	call	hexw
	call	nl
	say	'After bind: bind, info, status of the bindings '
	call	clear
	mov	word [req+4],failing
	mov	[req+6],ds
	mov	ax,3
	call	pmcall
	call	clear
	mov	ax,1
	call	pm
	call	clear
	mov	ax,9
	call	pm
	jmp	nl
.status:mov	word [req+8],cct+0ch
	mov	[req+10],ds
	mov	ax,10
	jmp	pm
.reg:	call	clear
	mov	word [req+4],cct
	mov	[req+6],ds
	mov	ax,2
	jmp	pm

clear:	push	cx
	push	es
	push	ds
	pop	es
	mov	di,req
	mov	cx,14
	xor	al,al
	rep	stosb
	pop	es
	pop	cx
	ret
pm:	mov	[req],ax				; through the device
	mov	word [req+2],5555h
	mov	bx,[pmhandle]
	mov	cx,14
	mov	dx,req
	mov	ax,4402h
	int	21h
	jc	.err
.show:	mov	ax,[req+2]
	call	hexw
	mov	al,' '
	jmp	putc
.err:	mov	al,'E'
	call	putc
	jmp	.show
pmcall:	mov	[req],ax				; the entry point
	mov	word [req+2],5555h
	push	ds
	push	word req
	push	word [pmds]
	call	far [pmentry]
	call	hexw
	mov	al,' '
	call	putc
	jmp	pm.show

; ---- T

functions:
	mov	ax,[macreq+2]
	or	ax,ax
	mov	si,m_bind
	jz	fail
	say	'Card driver '
	les	si,[maccct]
	mov	cx,24h				; without addresses
	call	dump
	say	'Characteristics '
	les	si,[maccct]
	les	si,[es:si+28h]
	mov	cx,38h
	call	dump
	add	si,3ch
	mov	cx,56h-3ch
	call	dump
	add	si,5ah-3ch
	mov	cx,6
	call	dump
	say	'Multicast list '
	les	si,[maccct]
	les	si,[es:si+28h]
	les	si,[es:si+38h]
	mov	ax,es
	or	ax,si
	jz	.nomc
	mov	cx,4
	call	dump
	jmp	.mc
.nomc:	call	nl
.mc:	call	status
	mov	word [handle],0
	call	requests
	mov	word [handle],1234h
	call	requests
	say	'Open again '
	request	4,0,0
	call	resnl
	say	'Function 0, 15 '
	request	0,0,0
	call	res
	request	15,0,0
	call	res
	call	nl
	say	'Packet filter '
	xor	bp,bp
.filter:request	7,bp,0
	call	res
	inc	bp
	cmp	bp,16
	jbe	.filter
	request	7,3,0
	call	nl
	say	'Multicast: other address, add, again, delete, again '
	request	8,0,uni
	call	res
	request	8,0,multi
	call	res
	request	8,0,multi
	call	res
	request	9,0,multi
	call	res
	request	9,0,multi
	call	res
	call	nl
	say	'Multicast: add until an error '
	xor	bp,bp
.madd:	inc	bp
	mov	ax,bp
	mov	[multi+5],al
	request	8,0,multi
	or	ax,ax
	jnz	.mfull
	cmp	bp,200
	jb	.madd
.mfull:	call	res
	mov	ax,bp
	call	hexw
.mdel:	dec	bp
	jz	.mdone
	mov	ax,bp
	mov	[multi+5],al
	request	9,0,multi
	jmp	.mdel
.mdone:	call	nl
	call	wait2
	say	'Interrupt request: result, indications, completes, opcode '
	call	counts0
	request	12,0,0
	call	res
	call	wait2
	call	counts
	say	'The same with indications disabled, then enabled '
	call	counts0
	push	word [macds]
	call	far [macoff]
	sti
	call	res
	request	12,0,0
	call	res
	call	wait2
	mov	al,[statuses]
	call	hex
	mov	al,' '
	call	putc
	push	word [macds]
	call	far [macon]
	pushf
	sti
	call	res
	pop	ax
	mov	al,ah				; interrupt flag
	and	al,2
	call	hex
	mov	al,' '
	call	putc
	call	wait2
	call	counts
	say	'Reset: result, indications, completes, opcode '
	call	counts0
	request	6,0,0
	call	res
	call	wait2
	call	counts
	say	'Release '
	push	word 1
	push	word [macds]
	call	far [macrel]
	call	res
	call	nl
	say	'Transmit: 65 bytes at once, 1515, 0, 60, 1514 bytes '
	call	frame0
	mov	word [txd],65
	call	send1
	call	frame0
	mov	word [txd+0ch-2],1501
	call	send1
	call	frame0
	mov	word [txd],0
	mov	word [txd+6],0
	call	send1
	call	frame0
	mov	word [txd+0ch-2],46
	call	send1
	call	frame0
	mov	word [txd+0ch-2],1500
	call	send1
	call	nl
	call	status
	call	unbind
	mov	ax,4c00h
	int	21h

status:	say	'Status '
	les	si,[maccct]
	les	si,[es:si+2ch]
	mov	cx,14h
	call	dump
	add	si,14h
	mov	cx,64h-14h
	jmp	dump
requests:
	say	'Requests with handle '
	mov	ax,[handle]
	call	hexw
	mov	al,' '
	call	putc
	mov	bp,tests
.next:	mov	ax,[ds:bp]
	or	ax,ax
	jz	.done
	call	hex				; opcode:result, or the result of the confirmation in brackets
	mov	al,':'
	call	putc
	mov	byte [confirmed],0
	push	word [protid]
	push	word [handle]
	push	word [ds:bp+2]
	push	ds
	push	word [ds:bp+4]
	push	word [ds:bp]
	push	word [macds]
	call	far [macreq]
	call	hexw
	cmp	ax,2
	jne	.sync
	call	wait2
	cmp	byte [confirmed],0
	je	.sync
	say	'('
	mov	ax,[confax]
	call	hexw
	say	')'
.sync:	mov	al,' '
	call	putc
	add	bp,6
	jmp	.next
.done:	jmp	nl
tests:	dw	1,0,0
	dw	2,64,buf
	dw	3,0,uni
	dw	4,0,0
	dw	5,0,0
	dw	10,0,0
	dw	11,0,0
	dw	13,0,multi
	dw	14,0,0
	dw	14,64,0
	dw	14,256,0
	dw	14,257,0
	dw	14,64,0
	dw	0

counts0:mov	word [statuses],0
	mov	byte [statop],0
	ret
counts:	mov	al,[statuses]
	call	hex
	mov	al,' '
	call	putc
	mov	al,[completes]
	or	al,al
	jz	.z
	mov	al,1				; there can be one for more than one indication
.z:	call	hex
	mov	al,' '
	call	putc
	mov	al,[statop]
	call	hex
	jmp	nl

frame0:	mov	byte [confirmed],0		; 14 bytes at once and one fragment
	mov	word [txd],14
	mov	word [txd+2],hdr
	mov	[txd+4],ds
	mov	word [txd+6],1
	mov	word [txd+8],0
	mov	word [txd+10],46
	mov	word [txd+12],tx
	mov	[txd+14],ds
	mov	dword [hdr],0ffffffffh
	mov	word [hdr+4],0ffffh
	call	source
	mov	word [hdr+12],0b588h
	ret
source:	push	es
	les	si,[maccct]
	les	si,[es:si+28h]
	mov	eax,[es:si+24h]
	mov	[hdr+6],eax
	mov	ax,[es:si+28h]
	mov	[hdr+10],ax
	pop	es
	ret
send1:	push	word [protid]
	push	word 77h
	push	ds
	push	word txd
	push	word [macds]
	call	far [mactx]
	call	res
	cmp	ax,2
	jne	.no
	call	wait2
	cmp	byte [confirmed],0
	je	.no
	say	'('
	mov	ax,[confax]
	call	hexw
	say	') '
.no:	ret

; ---- S and C
network:
	mov	word [handle],0
	request	4,0,0				; a card can need it before the others
	cmp	byte [how],'M'
	jne	.nomc
	mov	word [multi+4],0302h
	request	8,0,multi
	mov	si,m_multi
	or	ax,ax
	jnz	fail
.nomc:	request	14,64,0
	request	7,3,0
	cmp	ax,2
	jbe	.open				; success or queued
	mov	si,m_filter
	jmp	fail
.open:	call	source
	mov	si,hdr+6
	call	putmac
	mov	word [hdr+12],0b588h
	cmp	byte [mode],'S'
	je	server

	mov	byte [tries],20
	mov	dword [hdr],0ffffffffh
	mov	word [hdr+4],0ffffh
	cmp	byte [how],'M'
	jne	.find
	mov	eax,[multi]
	mov	[hdr],eax
	mov	ax,[multi+4]
	mov	[hdr+4],ax
.find:	mov	dword [tx],'find'
	mov	word [txlen],64
	call	send
	jc	fail
	mov	word [timeout],18
	call	wait_rx
	jnc	.found
	dec	byte [tries]
	jnz	.find
	mov	si,m_nobody
	jmp	fail
.found:	mov	si,m_found
	call	puts
	mov	si,rx+6
	call	putmac
	mov	eax,[rx+6]
	mov	[hdr],eax
	mov	ax,[rx+10]
	mov	[hdr+4],ax
	mov	word [rxlen],0
	mov	word [txlen],20
.size:	mov	di,tx
	mov	cx,[txlen]
	sub	cx,14
	mov	al,cl
	add	al,ch
.fill:	stosb
	add	al,7
	loop	.fill
	call	send
	jc	fail
	mov	word [timeout],36
	call	wait_rx
	mov	si,m_lost
	jc	fail
	call	check
	jc	fail
	mov	word [rxlen],0
	mov	ax,[txlen]
	cmp	ax,MAXF
	je	.done
	add	ax,27
	cmp	ax,MAXF
	jbe	.set
	mov	ax,MAXF
.set:	mov	[txlen],ax
	jmp	.size
.done:	mov	dword [tx],'burs'		; 10 frames at once
	mov	word [txlen],1000
	mov	cx,10
.b:	push	cx
	call	send
	pop	cx
	jc	fail
	loop	.b
	mov	word [timeout],36
	call	delay
	cmp	byte [bursts],10
	mov	si,m_burst
	jne	fail
	mov	dword [tx],'quit'
	mov	word [txlen],64
	call	send
	mov	word [timeout],4
	call	delay
	jmp	pass

check:	mov	si,m_len
	mov	ax,[rxlen]
	cmp	ax,[txlen]
	je	.len
	jb	.bad
	cmp	ax,64				; padding, some cards include the CRC
	ja	.bad
.len:	mov	si,m_rx
	cmp	byte [rxbad],0
	jne	.bad
	mov	si,m_addr
	mov	eax,[hdr]
	cmp	[rx+6],eax
	jne	.bad
	mov	eax,[hdr+6]
	cmp	[rx],eax
	jne	.bad
	mov	si,tx
	mov	di,rx+14
	mov	cx,[txlen]
	sub	cx,14
	repe	cmpsb
	mov	si,m_data
	jne	.bad
	clc
	ret
.bad:	stc
	ret

server:	mov	si,m_ready
	call	puts
.loop:	mov	word [timeout],1092
	call	wait_rx
	mov	si,m_nobody
	jc	fail
	mov	si,m_rx
	cmp	byte [rxbad],0
	jne	fail
	mov	si,rx+14
	mov	di,tx
	mov	cx,1500
	rep	movsb
	mov	eax,[rx+6]
	mov	[hdr],eax
	mov	ax,[rx+10]
	mov	[hdr+4],ax
	mov	ax,[rxlen]
	mov	[txlen],ax
	mov	word [rxlen],0
	cmp	dword [tx],'quit'
	je	pass
	call	send
	jc	fail
	jmp	.loop

pass:	call	unbind
	mov	si,m_pass
	call	puts
	mov	ax,4c00h
	int	21h
fail:	push	si
	call	unbind
	mov	si,m_fail
	call	puts
	pop	si
	call	puts
	cmp	si,m_rx
	jne	.exit
	mov	al,[rxbad]			; which check of the receive handler
	call	hex
	call	nl
.exit:	mov	ax,4c01h
	int	21h
unbind:	cmp	word [macreq+2],0
	je	.no
	mov	word [handle],0
	request	7,0,0
	mov	byte [quiet],1
	call	clear
	mov	word [req+4],failing
	mov	[req+6],ds
	mov	word [req+8],cct+0ch
	mov	[req+10],ds
	mov	ax,8
	call	pmcall
	mov	byte [quiet],0
.no:	ret

; send TXLEN bytes from HDR and TX in three fragments. CF=1, SI text: failed
send:	mov	byte [confirmed],0
	mov	ax,[txlen]
	mov	word [txd],14
	mov	word [txd+2],hdr
	mov	[txd+4],ds
	mov	word [txd+6],3
	mov	word [txd+8],0
	mov	word [txd+10],1
	mov	word [txd+12],tx
	mov	[txd+14],ds
	mov	word [txd+16],0
	mov	word [txd+18],3
	mov	word [txd+20],tx+1
	mov	[txd+22],ds
	mov	word [txd+24],0
	sub	ax,14+4
	mov	[txd+26],ax
	mov	word [txd+28],tx+4
	mov	[txd+30],ds
	push	word 40h
	pop	fs
	mov	cx,[fs:6ch]
.again:	push	cx
	push	word [protid]
	push	word 77h
	push	ds
	push	word txd
	push	word [macds]
	call	far [mactx]
	sti
	pop	cx
	or	ax,ax
	jz	.ok
	cmp	ax,2
	je	.w
	cmp	ax,6				; no buffer, try again
	mov	si,m_send
	jne	.bad
	mov	ax,[fs:6ch]
	sub	ax,cx
	cmp	ax,18
	jb	.again
	jmp	.bad
.w:	cmp	byte [confirmed],0
	jne	.conf
	mov	ax,[fs:6ch]
	sub	ax,cx
	cmp	ax,18
	jb	.w
	mov	si,m_conf
	jmp	.bad
.conf:	mov	si,m_send
	cmp	word [confax],0
	jne	.bad
.ok:	clc
	ret
.bad:	stc
	ret

; ---- Entry points of the protocol, Pascal calling convention

%macro	enter_ds 1				; offset of the data segment on the stack is always 6
	push	bp
	mov	bp,sp
	push	ds
	push	es
	push	si
	push	di
	mov	ds,[bp+6]
%endmacro
%macro	leave_ds 1
	pop	di
	pop	si
	pop	es
	pop	ds
	pop	bp
	retf	%1
%endmacro

system:	enter_ds 0
	mov	ax,8
	cmp	word [bp+8],1			; InitiateBind
	je	.bind
	cmp	word [bp+8],4			; InitiateUnbind
	jne	.exit
	mov	word [macreq+2],0
	xor	ax,ax
	jmp	.exit
.bind:	inc	byte [binds]
	mov	al,[bp+10]
	mov	[lastbind],al
	les	bx,[bp+12]			; table of the card driver
	mov	ax,es
	or	ax,bx
	jz	.exit
	push	ds
	push	word cct
	push	ds
	push	word maccct
	push	word 0
	push	word 2
	push	word [es:bx+22h]
	call	far [es:bx+24h]
	mov	[bindax],ax
	or	ax,ax
	jnz	.exit
	les	bx,[maccct]
	mov	ax,[es:bx+22h]
	mov	[macds],ax
	les	bx,[es:bx+30h]
	mov	eax,[es:bx+8]
	mov	[mactx],eax
	mov	eax,[es:bx+0ch]
	mov	[mactd],eax
	mov	eax,[es:bx+10h]
	mov	[macrel],eax
	mov	eax,[es:bx+14h]
	mov	[macon],eax
	mov	eax,[es:bx+18h]
	mov	[macoff],eax
	mov	eax,[es:bx+4]
	mov	[macreq],eax
	xor	ax,ax
.exit:	leave_ds 14

reqconf:enter_ds 0
	mov	ax,[bp+10]
	jmp	txconf.c
txconf:	enter_ds 0
	mov	ax,[bp+8]
	mov	[confax],ax
	mov	byte [confirmed],1
	xor	ax,ax
	leave_ds 10
.c:	mov	[confax],ax
	mov	byte [confirmed],1
	xor	ax,ax
	leave_ds 12

; +6 DS, +8 indicate, +12 buffer, +16 bytes available, +18 frame size, +20 MAC
lookahead:
	enter_ds 0
	push	bx
	push	cx
	push	dx
	pushf
	pop	ax
	mov	cl,1
	test	ah,4				; direction flag
	jnz	.bad
	les	bx,[maccct]
	mov	ax,[es:bx+20h]
	inc	cl
	cmp	[bp+20],ax
	jne	.bad
	les	bx,[bp+8]
	inc	cl
	cmp	byte [es:bx],0ffh
	jne	.bad
	cmp	byte [how],'D'
	jne	.on
	mov	byte [es:bx],0
	mov	byte [turnon],1
.on:	les	bx,[bp+12]
	inc	cl
	mov	ax,[bp+16]
	cmp	ax,18
	jb	.bad
	cmp	word [es:bx+12],0b588h
	jne	.not
	inc	cl
	mov	dx,[bp+18]
	or	dx,dx
	jz	.nosize
	cmp	ax,dx				; more than the frame?
	ja	.bad
	je	.nosize
	cmp	ax,64				; less than the minimum
	jb	.bad
.nosize:cmp	dword [es:bx+14],'burs'
	jne	.n
	cmp	byte [mode],'C'
	jne	.n
	inc	byte [bursts]
	jmp	.reject
.n:	cmp	word [rxlen],0
	jne	.reject
	cld					; the start from the buffer
	mov	ax,[es:bx]
	mov	[rx],ax
	mov	ax,[es:bx+2]
	mov	[rx+2],ax
	mov	al,[es:bx+4]
	mov	[rx+4],al
	push	ds				; the rest in three fragments
	push	word copied
	push	word 5
	push	ds
	push	word tdd
	mov	[tdd+8],ds
	mov	[tdd+16],ds
	mov	[tdd+24],ds
	push	word [macds]
	call	far [mactd]
	mov	cl,6
	or	ax,ax
	jnz	.bad
	mov	ax,[copied]
	add	ax,5
	inc	cl
	mov	dx,[bp+18]
	or	dx,dx
	jz	.sized
	cmp	ax,dx
	jne	.bad
.sized:	mov	[rxlen],ax
	xor	ax,ax
	jmp	.exit
.bad:	mov	[rxbad],cl
	mov	word [rxlen],1
.reject:mov	ax,4
	jmp	.exit
.not:	mov	ax,3
.exit:	pop	dx
	pop	cx
	pop	bx
	leave_ds 16

complete:
	enter_ds 0
	inc	byte [completes]
	cmp	byte [turnon],0
	je	.no
	mov	byte [turnon],0
	push	word [macds]
	call	far [macon]
	sti
.no:	xor	ax,ax
	leave_ds 4

chain:	enter_ds 0				; for card drivers with this kind of indication, not supported
	mov	byte [rxbad],20h
	mov	word [rxlen],1
	mov	ax,4
	leave_ds 18

statind:enter_ds 0
	inc	byte [statuses]
	mov	al,[bp+8]
	shl	byte [statop],4
	or	[statop],al
	xor	ax,ax
	leave_ds 12

; ---- Waiting. CF=1: nothing after TIMEOUT ticks
wait_rx:push	word 40h
	pop	fs
	mov	bx,[fs:6ch]
.w:	cmp	word [rxlen],0
	jne	.got
	mov	ax,[fs:6ch]
	sub	ax,bx
	cmp	ax,[timeout]
	jb	.w
	stc
	ret
.got:	clc
	ret
wait2:	mov	word [timeout],4
delay:	push	ax
	push	bx
	push	word 40h
	pop	fs
	mov	bx,[fs:6ch]
.w:	mov	ax,[fs:6ch]
	sub	ax,bx
	cmp	ax,[timeout]
	jb	.w
	pop	bx
	pop	ax
	ret

; ---- Output, all registers are kept
resnl:	call	res
	jmp	nl
res:	call	hexw
	push	ax
	mov	al,' '
	call	putc
	pop	ax
	ret
nl:	push	ax
	mov	al,13
	call	putc
	mov	al,10
	call	putc
	push	bx				; a hang does not lose the output
	mov	bx,1
	mov	ah,68h
	int	21h
	pop	bx
	pop	ax
	ret
dump:	pusha
.l:	mov	al,[es:si]
	inc	si
	call	hex
	loop	.l
	popa
	jmp	nl
eputs:	push	ax				; ES:SI, SI is kept
	push	si
.l:	mov	al,[es:si]
	inc	si
	or	al,al
	jz	.e
	call	putc
	jmp	.l
.e:	pop	si
	pop	ax
	ret
puts:	push	ax
	push	si
.l:	mov	al,[cs:si]
	inc	si
	or	al,al
	jz	.e
	call	putc
	jmp	.l
.e:	pop	si
	pop	ax
	ret
putmac:	pusha
	mov	cx,6
.l:	mov	al,[si]
	inc	si
	call	hex
	loop	.l
	popa
	jmp	nl
hexw:	push	ax
	mov	al,ah
	call	hex
	pop	ax
hex:	push	ax
	shr	al,4
	call	.d
	pop	ax
	push	ax
	and	al,15
	call	.d
	pop	ax
	ret
.d:	cmp	al,10
	sbb	al,69h
	das
putc:	cmp	byte [cs:quiet],0
	jne	.q
	push	ax
	push	bx
	push	cx
	push	dx
	mov	dl,al
	mov	ah,2
	int	21h
	pop	dx
	pop	cx
	pop	bx
	pop	ax
.q:	ret

devname	db	'PROTMAN$',0
	align 2
cct	dw	40h				; characteristics of this module
	db	2,0
	dw	0
	db	1,0
	dd	2+4				; binds at the lower side, dynamic
	db	'NDISTEST',0,0,0,0,0,0,0,0
	db	2,0,1,1
	dw	0,0				; ID, DS
	dw	system,0
	dw	pct,0
	dd	0,0
	dw	ldisp,0
	dd	0,0
pct	dw	20
	db	'NDISTEST',0,0,0,0,0,0,0,0
	dw	0
ldisp	dw	cct,0
	dd	1				; frames that are not LLC
	dw	reqconf,0
	dw	txconf,0
	dw	lookahead,0
	dw	complete,0
	dw	chain,0
	dw	statind,0
tdd	dw	3				; 1 byte, 13 bytes, and the rest
	dw	0,1,rx+5,0
	dw	0,13,rx+6,0
	dw	0,1600,rx+19,0
uni	db	2,0,0,0,0,1
multi	db	1,0,5eh,1,2,3
m_none	db	'no Protocol Manager',13,10,0
m_bind	db	'not bound to a card driver',13,10,0
m_multi	db	'multicast address',13,10,0
m_filter db	'packet filter',13,10,0
m_nobody db	'nobody answers',13,10,0
m_found	db	'Found ',0
m_ready	db	'Waiting for packets',13,10,0
m_send	db	'send',13,10,0
m_conf	db	'no transmit confirmation',13,10,0
m_lost	db	'no answer',13,10,0
m_len	db	'length',13,10,0
m_rx	db	'receive handler, check ',0
m_addr	db	'address',13,10,0
m_data	db	'data',13,10,0
m_burst	db	'packets lost in a burst',13,10,0
m_pass	db	'PASS',13,10,0
m_fail	db	'FAIL: ',0

	align 4
bss:	absolute $
pmentry	resd	1
maccct	resd	1
macreq	resd	1
mactx	resd	1
mactd	resd	1
macrel	resd	1
macon	resd	1
macoff	resd	1
pmds	resw	1
pmhandle resw	1
protid	resw	1
macds	resw	1
handle	resw	1
bindax	resw	1
confax	resw	1
copied	resw	1
timeout	resw	1
txlen	resw	1
rxlen	resw	1
statuses resb	1				; the two are cleared together
completes resb	1
statop	resb	1
binds	resb	1
lastbind resb	1
mode	resb	1
how	resb	1
quiet	resb	1
tries	resb	1
confirmed resb	1
bursts	resb	1
rxbad	resb	1
turnon	resb	1
req	resb	14
failing	resb	32
txd	resb	8+8*3
hdr	resb	14
buf	resb	128
tx	resb	1600
rx	resb	2000
	resb	1024
stackend:
bssend:
