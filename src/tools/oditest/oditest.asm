; Test of a Novell ODI Link Support Layer with a network card driver, the built-in one of DOSBox-X or LSL.COM and an
; MLID.
; nasm -f bin -o ODITEST.COM oditest.asm
; ODITEST T     calls the functions with good and bad arguments and prints what they return
; ODITEST S [f] sends each packet back to the node it came from, until a "quit" packet or 60 s without one
; ODITEST C [f] finds the other side with a broadcast, then sends packets of all kinds of sizes and compares the answers
; f: frame type 2 = 802.2, 3 = 802.3, I = Ethernet II (default), S = SNAP. A second letter selects how this side
;    receives: P = as a prescan stack, D = as a default stack, R = a prescan stack takes the packets and resubmits them,
;    M = the server is found with a multicast address (both sides)
; Prints PASS or FAIL, errorlevel 1 if a check fails.
	cpu 386
	org 100h

MAXD	equ 1492				; data of the largest SNAP packet

%macro	lsl 1					; call the protocol stack support of the LSL
	mov	bx,%1
	call	far [prot]
%endmacro
%macro	gen 1					; general services
	mov	bx,%1
	call	far [genserv]
%endmacro
%macro	ctl 2					; card driver: function, board
	mov	bx,%1
	mov	ax,%2
	call	far [mlid]
%endmacro
%macro	say 1
	mov	si,%%s
	call	puts
	jmp	%%e
%%s:	db	%1,0
%%e:
%endmacro

start:	mov	di,bss				; DOS does not clear it
	mov	cx,bssend-bss
	xor	al,al
	rep	stosb

	mov	[service+6],cs
	mov	[service2+6],cs
	mov	[fragecb+30h],ds
	mov	[fragecb+36h],ds
	mov	[fragecb+3ch],ds

	mov	ax,0c000h			; find the LSL
.slot:	push	ax
	push	ds
	int	2fh
	cmp	al,0ffh
	pop	ds
	pop	ax
	jne	.next
	mov	di,si
	mov	si,sig
	mov	cx,8
	repe	cmpsb
	je	.found
.next:	inc	ah
	jnz	.slot
	push	ds
	pop	es
	mov	si,m_none
	jmp	fail
.found:	mov	[init],bx
	mov	[init+2],dx
	push	ds
	pop	es
	mov	si,prot
	mov	bx,4				; all entry points
	call	far [init]

	mov	al,[82h]
	and	al,0dfh
	mov	[mode],al
	cmp	al,'T'
	je	functions
	jmp	network

; ---- T
functions:
	say	'LSL configuration '
	lsl	25
	call	res
	mov	cx,16
	call	dump
	say	'LSL statistics '
	lsl	20
	call	res
	mov	cx,8
	call	dump

	xor	bp,bp				; the boards
.board:	say	'Board '
	mov	ax,bp
	call	hexw
	mov	al,' '
	call	putc
	mov	ax,bp
	lsl	18
	mov	[mlid],si
	mov	[mlid+2],es
	call	res
	or	ax,ax
	jnz	.boards
	ctl	0,bp
	call	res
	push	si
	add	si,1ah
	mov	cx,46h-1ah
	call	dump
	pop	si
	push	si
	add	si,46h
	mov	cx,76h-46h
	call	dump
	pop	si
	mov	di,2eh
	mov	cx,3
.str:	push	es				; the names
	push	si
	push	cx
	les	si,[es:si+2eh]
	call	pname
	pop	cx
	pop	si
	pop	es
	add	si,4
	loop	.str
	call	nl
	inc	bp
	jmp	.board
.boards:call	nl
	say	'Driver statistics '
	xor	ax,ax
	lsl	18
	mov	[mlid],si
	mov	[mlid+2],es
	ctl	1,0
	call	res
	mov	cx,8
	call	dump
	say	'Driver: board 200 '
	ctl	0,200
	call	resnl
	say	'Driver: function 99 '
	ctl	99,0
	call	resnl
	say	'Driver: management '
	mov	si,ecb1
	call	es_ds
	ctl	14,0
	call	resnl
	say	'Multicast: other address '
	mov	si,uni
	call	es_ds
	ctl	2,0
	call	resnl
	say	'Multicast: add, again, info '
	mov	si,multi
	call	es_ds
	ctl	2,0
	call	res
	mov	si,multi
	call	es_ds
	ctl	2,0
	call	res
	xor	cx,cx
	ctl	15,0
	call	res
	or	ax,ax
	jnz	.nomc
	mov	ax,cx
	call	hexw
	mov	al,' '
	call	putc
	mov	cx,16
	call	dump
	jmp	.mc
.nomc:	call	nl
.mc:	say	'Multicast: delete, three times '
	mov	cx,3
.mcd:	push	cx
	mov	si,multi
	call	es_ds
	ctl	3,0
	call	res
	pop	cx
	loop	.mcd
	call	nl
	say	'Look ahead size 5, 100 '
	mov	cx,5
	ctl	9,0
	call	res
	mov	cx,100
	ctl	9,0
	call	res
	ctl	0,0
	mov	ax,[es:si+44h]
	call	hexw
	call	nl

	say	'Stack: name of 0, 16 characters '
	mov	word [info],name0
	call	regstack
	mov	word [info],name16
	call	regstack
	call	nl
	say	'Stack: register, again '
	mov	word [info],name
	call	regstack
	mov	[stack],bx
	call	regstack
	call	nl
	say	'Stack from name: right, lower case, unknown, empty '
	mov	si,name
	call	.byname
	mov	si,namel
	call	.byname
	mov	si,nameu
	call	.byname
	mov	si,name0
	call	.byname
	call	nl
	say	'Stack control entry: right, unused, 200 '
	mov	ax,[stack]
	lsl	19
	call	res
	sub	si,control
	mov	ax,si
	call	hexw
	mov	al,' '
	call	putc
	mov	ax,[stack]
	inc	ax
	lsl	19
	call	res
	mov	ax,200
	lsl	19
	call	resnl
	say	'Protocol ID: get, add, again, get, bad stack, bad board, empty name '
	call	getpid
	mov	si,pid
	mov	di,name
	call	addpid
	mov	si,pid
	mov	di,name
	call	addpid
	call	getpid
	mov	si,rxpid
	mov	cx,6
	call	dump
	mov	si,rxpid
	mov	ax,200
	xor	cx,cx
	lsl	17
	call	res
	mov	si,rxpid
	mov	ax,[stack]
	mov	cx,200
	lsl	17
	call	res
	mov	si,pid
	mov	di,name0
	call	addpid
	call	nl
	say	'Bind: bad stack, bad board, good, again, stacks of the board '
	mov	ax,200
	xor	cx,cx
	lsl	21
	call	res
	mov	ax,[stack]
	mov	cx,200
	lsl	21
	call	res
	mov	ax,[stack]
	xor	cx,cx
	lsl	21
	call	res
	mov	ax,[stack]
	xor	cx,cx
	lsl	21
	call	res
	xor	ax,ax
	lsl	42
	call	res
	mov	cx,[stack]
	shr	bx,cl
	mov	ax,bx
	and	ax,1
	call	hexw
	mov	al,' '
	call	putc
	mov	ax,dx
	call	hexw
	call	nl
	say	'Filter: read, set, read, bad stack, bad board '
	mov	dx,0
	call	.filter
	mov	dx,87h
	call	.filter
	mov	dx,0
	call	.filter
	xor	ax,ax
	mov	cx,77
	xor	dx,dx
	lsl	43
	call	res
	mov	ax,200
	mov	cx,[stack]
	xor	dx,dx
	lsl	43
	call	resnl
	say	'Unbind, again '
	mov	ax,[stack]
	xor	cx,cx
	lsl	22
	call	res
	mov	ax,[stack]
	xor	cx,cx
	lsl	22
	call	resnl
	say	'Deregister, again '
	mov	ax,[stack]
	lsl	7
	call	res
	mov	ax,[stack]
	lsl	7
	call	resnl

	say	'Buffers: get '			; the LSL can have none
	lsl	0
	call	res
	or	ax,ax
	jnz	.nobuf
	mov	ax,[es:si+2ch]
	call	hexw
	mov	al,' '
	call	putc
	mov	word [es:si+0eh],5
	mov	word [es:si+22h],1234h
	say	'hold, scan, scan for another, get, return '
	lsl	0
	push	es
	push	si
	mov	word [es:si+0eh],5
	mov	word [es:si+22h],1234h
	lsl	13
	call	res
	xor	si,si
	mov	es,si
	mov	ax,5
	mov	cx,0ffffh
	lsl	15
	call	res
	xor	si,si
	mov	es,si
	mov	ax,5
	mov	cx,1111h
	lsl	15
	call	res
	xor	si,si
	mov	es,si
	mov	ax,5
	mov	cx,1234h
	lsl	14
	call	res
	pop	si
	pop	es
	lsl	1
	call	res
	jmp	.buf
.nobuf:	say	'hold, scan, get '
	mov	si,ecb1
	call	es_ds
	lsl	13
	call	res
	xor	si,si
	mov	es,si
	mov	ax,5
	mov	cx,0ffffh
	lsl	15
	call	res
	xor	si,si
	mov	es,si
	mov	ax,5
	lsl	14
	call	res
.buf:	call	nl
	say	'Return a foreign buffer '
	mov	si,ecb1
	call	es_ds
	lsl	1
	call	resnl

	say	'Copy an ECB, its data only '
	mov	si,fragecb
	mov	di,tx
	mov	cx,34h+12+6
	mov	al,0eeh
	push	di
	rep	stosb
	pop	si
	call	es_ds
	mov	cx,ds
	mov	di,fragecb
	mov	ax,4
	lsl	2
	call	res
	mov	ax,[tx+2ch]			; one fragment behind the ECB and 4 bytes
	call	hexw
	mov	al,' '
	call	putc
	mov	ax,[tx+2eh]
	sub	ax,tx
	call	hexw
	mov	al,' '
	call	putc
	mov	ax,[tx+32h]
	call	hexw
	mov	al,' '
	call	putc
	mov	si,tx+34h
	mov	cx,14
	call	dump
	mov	si,tx
	call	es_ds
	mov	cx,ds
	mov	di,fragecb
	mov	ax,0ffffh
	lsl	2
	call	res
	mov	si,tx
	mov	cx,10
	call	dump

	say	'Timer of 1 s: status, cancel, status, again '
	call	aes
	call	.aesst
	mov	si,aesecb
	call	es_ds
	cli
	lsl	4
	sti
	call	res
	call	.aesst
	mov	si,aesecb
	call	es_ds
	cli
	lsl	4
	sti
	call	resnl
	say	'Timer of 1 s: calls, status, 10 to 30 ticks '
	push	word 40h
	pop	fs
	mov	ax,[fs:6ch]
	mov	bp,ax
	call	aes
.aesw:	mov	ax,[fs:6ch]
	sub	ax,bp
	cmp	ax,36
	ja	.aesd
	cmp	byte [aescount],0
	je	.aesw
.aesd:	push	ax
	mov	al,[aescount]
	call	hex
	mov	al,' '
	call	putc
	call	.aesst
	pop	cx
	mov	al,'N'
	cmp	cx,10
	jb	.aesy
	cmp	cx,30
	ja	.aesy
	mov	al,'Y'
.aesy:	call	putc
	call	nl
	say	'Millisecond and tick counters advance '
	lsl	5
	mov	[tx],ax
	mov	[tx+2],dx
	lsl	26
	mov	[tx+4],ax
	mov	word [timeout],18
	call	delay
	lsl	5
	sub	ax,[tx]
	sbb	dx,[tx+2]
	or	dx,dx
	jnz	.cn
	cmp	ax,800
	jb	.cn
	cmp	ax,1200
	ja	.cn
	lsl	26
	sub	ax,[tx+4]
	cmp	ax,15
	jb	.cn
	cmp	ax,21
	ja	.cn
	mov	al,'Y'
	jmp	.cp
.cn:	mov	al,'N'
.cp:	call	putc
	call	nl
	say	'Critical section: count, start, count, held event, end, event, count '
	call	.crit
	cli
	lsl	38
	sti
	call	.crit
	mov	word [ecb1+0ah],esr_count
	mov	[ecb1+0ch],cs
	mov	si,ecb1
	call	es_ds
	cli
	lsl	37
	call	res
	lsl	41
	mov	al,[esrs]
	call	hex
	mov	al,' '
	call	putc
	cli
	lsl	39
	sti
	mov	al,[esrs]
	call	hex
	mov	al,' '
	call	putc
	call	.crit
	call	nl
	say	'Cancel an event that is not there '
	mov	si,ecb1
	call	es_ds
	cli
	lsl	4
	sti
	call	resnl
	say	'Function 60 '
	lsl	60
	call	resnl

	say	'Prescan chains: bad board, bad position '
	mov	si,chains
	call	es_ds
	mov	word [chains+4],200
	mov	word [chains+6],2
	cli
	lsl	28
	sti
	call	res
	mov	si,chains
	mov	word [chains+4],0
	mov	word [chains+6],5
	cli
	lsl	28
	sti
	call	resnl
	say	'Receive chain  '
	mov	byte [func],28
	call	chain
	say	'Transmit chain '
	mov	byte [func],29
	call	chain
	say	'Default chain  '
	mov	byte [func],27
	call	chain
	say	'Deregister what is not there '
	mov	si,chains
	call	es_ds
	cli
	lsl	31
	sti
	call	resnl
	say	'Boot ROM stack: register, again, deregister, again, bad board '
	mov	bp,8
	call	.rom
	call	.rom
	mov	bp,9
	call	.rom
	call	.rom
	mov	si,info
	call	es_ds
	mov	ax,200
	cli
	lsl	8
	sti
	call	resnl

	say	'Memory: allocate, free, too much '
	mov	cx,16
	gen	0
	call	res
	jz	.free
	mov	si,tx
	call	es_ds
.free:	gen	1
	call	res
	mov	cx,0ffffh
	gen	0
	call	resnl
	say	'General service: call, add, again, call, remove, again, call, 8 '
	xor	ax,ax
	gen	0c123h
	call	res
	mov	si,service
	call	es_ds
	gen	5
	call	res
	mov	si,service2
	call	es_ds
	gen	5
	call	res
	mov	ax,5
	gen	0c123h
	call	hexw
	mov	al,' '
	call	putc
	mov	si,service
	call	es_ds
	gen	6
	call	res
	mov	si,service
	call	es_ds
	gen	6
	call	res
	xor	ax,ax
	gen	0c123h
	call	res
	gen	8
	call	resnl
	say	'Configuration file '
	push	ds
	gen	7
	push	ds
	pop	es
	pop	ds
	call	res
	mov	si,dx
.path:	mov	al,[es:si]
	or	al,al
	jz	.pathe
	inc	si
	call	putc
	jmp	.path
.pathe:	call	nl
	say	'Shut down, send, reset, send '
	mov	cx,1
	ctl	5,0
	call	res
	call	.send
	ctl	6,0
	call	res
	call	.send
	call	nl
	mov	ax,4c00h
	int	21h

.byname:call	es_ds
	lsl	16
	jmp	res
.filter:xor	ax,ax
	mov	cx,[stack]
	lsl	43
	call	res
	mov	ax,dx
	call	hexw
	mov	al,' '
	jmp	putc
.aesst:	mov	ax,[aesecb+8]
	call	hexw
	mov	al,' '
	jmp	putc
.crit:	mov	bx,40
	call	far [prot]
	mov	ax,bx
	call	hexw
	mov	al,' '
	jmp	putc
.rom:	mov	word [info+4],receive
	mov	[info+6],cs
	mov	si,info+4
	call	es_ds
	xor	ax,ax
	cli
	mov	bx,bp
	call	far [prot]
	sti
	jmp	res
.send:	mov	word [ecb1+16h],0
	mov	byte [esrs],0
	mov	word [ecb1+8],7777h
	mov	word [ecb1+2ah],46
	mov	word [ecb1+2ch],1
	mov	word [ecb1+2eh],tx
	mov	[ecb1+30h],ds
	mov	word [ecb1+32h],46
	mov	dword [ecb1+18h],0ffffffffh
	mov	word [ecb1+1ch],0ffffh
	mov	si,ecb1
	call	es_ds
	cli
	lsl	12
	sti
	mov	word [timeout],4
	call	delay
	mov	al,[esrs]
	call	hex
	mov	al,' '
	call	putc
	mov	ax,[ecb1+8]
	call	hexw
	mov	al,' '
	jmp	putc

regstack:
	mov	[info+2],ds
	mov	word [info+4],receive
	mov	[info+6],cs
	mov	word [info+8],control
	mov	[info+10],cs
	mov	si,info
	call	es_ds
	lsl	6
	jmp	res
getpid:	mov	si,rxpid
	call	es_ds
	mov	ax,[stack]
	mov	cx,[board]
	lsl	17
	jmp	res
addpid:	push	si				; SI protocol ID, DI name
	push	di
	ctl	0,[board]
	mov	ax,[es:si+3ch]			; frame type
	pop	di
	pop	si
	call	es_ds
	mov	cx,ds
	lsl	23
	jmp	res

aes:	mov	byte [aescount],0
	mov	dword [aesecb+4],1000
	mov	word [aesecb+10],aes_esr
	mov	[aesecb+12],cs
	mov	si,aesecb
	call	es_ds
	cli
	lsl	3
	sti
	ret
aes_esr:cmp	si,aesecb
	jne	.bad
	inc	byte [cs:aescount]
.bad:	retf

; register stacks for positions 2 2 1 1 3 3 4 0 4, print the order in the chain and deregister them
chain:	mov	word [timeout],8
	mov	si,chains
	mov	di,positions
	mov	cx,9
.reg:	push	cx
	push	di
	push	si
	call	es_ds
	mov	word [si+4],0
	movzx	ax,byte [di]
	mov	[si+6],ax
	mov	word [si+8],receive
	mov	[si+10],cs
	mov	word [si+12],control
	mov	[si+14],cs
	mov	bl,[func]
	xor	bh,bh
	cli
	call	far [prot]
	sti
	call	res
	pop	si
	pop	di
	pop	cx
	add	si,24
	inc	di
	loop	.reg
	say	'order '
	xor	cx,cx
	lsl	33
	cmp	byte [func],28
	je	.go				; SI
	xchg	si,di
	ja	.go				; DI
	mov	si,bx				; BX
.go:	les	si,[es:si]
.walk:	mov	ax,es
	or	ax,si
	jz	.end
	mov	ax,si
	sub	ax,chains
	mov	bl,24
	div	bl
	add	al,'0'
	call	putc
	jmp	.go
.end:	say	' id, mask '
	mov	al,[chains+17]
	call	hex
	mov	al,' '
	call	putc
	mov	ax,[chains+18]
	call	hexw
	mov	si,chains
	mov	cx,8
.der:	push	cx
	push	si
	call	es_ds
	mov	bl,[func]
	add	bl,3
	xor	bh,bh
	cli
	call	far [prot]
	sti
	pop	si
	pop	cx
	add	si,24
	loop	.der
	jmp	nl

esr_count:
	inc	byte [cs:esrs]
	retf
serve:	mov	ax,1111h
	retf
control:mov	ax,8008h
	or	ax,ax
	retf

; ---- S and C
network:
	mov	byte [frame],2			; Ethernet II
	mov	dword [pid],0
	mov	word [pid+4],0b588h
	mov	al,[84h]
	cmp	al,'2'
	jne	.f3
	mov	byte [frame],3
	mov	word [pid+4],4200h
.f3:	cmp	al,'3'
	jne	.fs
	mov	byte [frame],5
	mov	word [pid+4],0
.fs:	and	al,0dfh
	cmp	al,'S'
	jne	.f
	mov	byte [frame],10
.f:	xor	bp,bp				; the board with the frame type
.board:	mov	ax,bp
	lsl	18
	mov	[mlid],si
	mov	[mlid+2],es
	cmp	ax,8003h
	mov	si,m_board
	je	fail
	or	ax,ax
	jnz	.nb
	ctl	0,bp
	mov	al,[frame]
	cmp	[es:si+3ch],al
	je	.got
.nb:	inc	bp
	jmp	.board
.got:	mov	[board],bp
	mov	eax,[es:si+1ch]
	mov	[mymac],eax
	mov	ax,[es:si+20h]
	mov	[mymac+4],ax
	mov	si,mymac
	call	putmac

	mov	byte [quiet],1
	mov	word [info],name
	call	regstack
	or	ax,ax
	mov	si,m_stack
	jnz	fail
	mov	[stack],bx
	mov	byte [opened],1
	mov	si,pid
	mov	di,name
	call	addpid
	or	ax,ax
	jz	.pid
	cmp	ax,8009h
	mov	si,m_stack
	jne	fail
.pid:	call	getpid
	mov	al,[84h]
	cmp	al,20h
	jbe	.bound
	mov	al,[85h]
	and	al,0dfh
	mov	[how],al
	cmp	al,'M'
	jne	.nomc
	mov	si,multi
	call	es_ds
	ctl	2,[board]
	mov	si,m_stack
	or	ax,ax
	jnz	fail
	mov	al,'M'
.nomc:	mov	dx,receive
	cmp	al,'P'
	mov	cx,28
	je	.chain
	cmp	al,'D'
	mov	cx,27
	je	.chain
	cmp	al,'R'
	jne	.bound
	mov	cx,28
	mov	dx,prescan
.chain:	mov	[func],cl
	mov	si,chains
	mov	[si+8],dx
	call	regchain
	mov	si,chains+24			; also see what is sent
	mov	word [si+8],prescan_tx
	mov	cx,29
	call	regchain
	mov	byte [chained],1
	cmp	byte [how],'R'
	jne	.ready
.bound:	mov	ax,[stack]
	mov	cx,[board]
	lsl	21
	or	ax,ax
	mov	si,m_stack
	jnz	fail
.ready:	cmp	byte [mode],'S'
	je	server

; client
	mov	byte [tries],20
	mov	dword [dest],0ffffffffh
	mov	word [dest+4],0ffffh
	cmp	byte [how],'M'
	jne	.find
	mov	eax,[multi]
	mov	[dest],eax
	mov	ax,[multi+4]
	mov	[dest+4],ax
.find:	mov	dword [tx+4],'find'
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
.found:	mov	si,m_look
	cmp	byte [lookbad],0
	jne	fail
	mov	si,m_found
	call	puts
	mov	si,rxecb+18h
	call	putmac
	mov	eax,[rxecb+18h]
	mov	[dest],eax
	mov	ax,[rxecb+1ch]
	mov	[dest+4],ax
	mov	word [rxlen],0
	mov	word [txlen],8
.size:	mov	di,tx+4
	mov	cx,[txlen]
	sub	cx,4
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
	cmp	ax,MAXD
	je	.done
	add	ax,27
	cmp	ax,MAXD
	jbe	.set
	mov	ax,MAXD
.set:	mov	[txlen],ax
	jmp	.size
.done:	mov	dword [tx+4],'burs'		; 10 packets at once
	mov	word [txlen],1000
	mov	byte [bursts],0
	mov	cx,10
.b:	push	cx
	call	send
	pop	cx
	jc	fail
	loop	.b
	mov	word [timeout],36
	call	delay
	mov	al,[bursts]
	cmp	al,10
	mov	si,m_burst
	jne	fail
	mov	dword [tx+4],'quit'
	mov	word [txlen],64
	call	send
	mov	word [timeout],4
	call	delay
	jmp	pass

; the answer has the data that was sent. The buffers are 1 byte, 13 bytes and the rest.
check:	mov	si,m_len
	mov	ax,[rxecb+2ah]
	cmp	ax,[txlen]
	je	.len
	mov	cx,[txlen]			; the driver can have added padding
	inc	cx
	cmp	ax,cx
	je	.len
	cmp	ax,46
	ja	.bad
.len:	mov	si,m_status
	cmp	word [rxecb+8],0
	jne	.bad
	mov	ax,[stack]
	cmp	byte [how],'P'			; only a bound stack gets its ID
	je	.id
	cmp	byte [how],'D'
	je	.id
	cmp	[rxecb+0eh],ax
	jne	.bad
.id:	mov	eax,[dest]
	mov	si,m_addr
	cmp	[rxecb+18h],eax
	jne	.bad
	mov	si,m_look			; the handler has seen the start of the packet
	mov	al,[lookbad]
	or	al,al
	jnz	.bad
	mov	al,[rx1]
	mov	[rx],al
	mov	eax,[rx2]
	mov	[rx+1],eax
	mov	eax,[rx2+4]
	mov	[rx+5],eax
	mov	eax,[rx2+8]
	mov	[rx+9],eax
	mov	al,[rx2+12]
	mov	[rx+13],al
	mov	si,tx
	mov	di,rx
	mov	cx,[txlen]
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
	mov	si,m_look
	cmp	byte [lookbad],0
	jne	fail
	mov	al,[rx1]
	mov	[tx],al
	mov	si,rx2
	mov	di,tx+1
	mov	cx,13
	rep	movsb
	mov	si,rx+14
	mov	cx,MAXD-14
	rep	movsb
	mov	ax,[rxecb+2ah]
	cmp	ax,MAXD
	jbe	.sz
	mov	ax,MAXD
.sz:	mov	[txlen],ax
	mov	eax,[rxecb+18h]
	mov	[dest],eax
	mov	ax,[rxecb+1ch]
	mov	[dest+4],ax
	mov	word [rxlen],0
	cmp	dword [tx+4],'quit'
	je	pass
	call	send
	jc	fail
	jmp	.loop

pass:	call	close
	mov	si,m_noaddr
	cmp	byte [noaddr],0
	je	.addr
	call	puts
.addr:
	mov	si,m_pass
	call	puts
	mov	ax,4c00h
	int	21h
fail:	push	si
	call	close
	mov	si,m_fail
	call	puts
	pop	si
	call	puts
	cmp	si,m_look
	jne	.exit
	mov	al,[lookbad]			; which check of the receive handler
	call	hex
	call	nl
.exit:	mov	ax,4c01h
	int	21h
close:	cmp	byte [how],'M'
	jne	.nomc
	mov	si,multi
	call	es_ds
	ctl	3,[board]
.nomc:	cmp	byte [chained],0
	je	.nochain
	mov	si,chains+24
	call	es_ds
	cli
	lsl	32
	sti
	mov	si,chains
	mov	bl,[func]
	add	bl,3
	xor	bh,bh
	cli
	call	far [prot]
	sti
	mov	si,m_chain
	call	puts
	mov	ax,[sent]
	call	hexw
	mov	al,' '
	call	putc
	mov	ax,[resubmits]
	call	hexw
	call	nl
.nochain:
	cmp	byte [opened],0
	je	.no
	mov	ax,[stack]
	cli
	lsl	7
	sti
.no:	ret

; send TXLEN bytes from TX to DEST in three fragments. CF=1, SI text: failed
send:	mov	dword [tx],0ffffffffh		; an 802.3 packet has to start like this
	mov	byte [txdone],0
	mov	word [ecb1+0ah],esr_tx
	mov	[ecb1+0ch],cs
	mov	ax,[stack]
	mov	[ecb1+0eh],ax
	mov	eax,[rxpid]
	mov	[ecb1+10h],eax
	mov	ax,[rxpid+4]
	mov	[ecb1+14h],ax
	mov	ax,[board]
	mov	[ecb1+16h],ax
	mov	eax,[dest]
	mov	[ecb1+18h],eax
	mov	ax,[dest+4]
	mov	[ecb1+1ch],ax
	mov	ax,[txlen]
	mov	[ecb1+2ah],ax
	mov	word [ecb1+2ch],3
	mov	word [ecb1+2eh],tx
	mov	[ecb1+30h],ds
	mov	word [ecb1+32h],3
	mov	word [ecb1+34h],tx
	mov	[ecb1+36h],ds
	mov	word [ecb1+38h],0
	mov	word [ecb1+3ah],tx+3
	mov	[ecb1+3ch],ds
	sub	ax,3
	mov	[ecb1+3eh],ax
	mov	si,ecb1
	call	es_ds
	cli					; the LSL returns with interrupts disabled
	lsl	12
	sti
	mov	si,m_send
	push	word 40h
	pop	fs
	mov	cx,[fs:6ch]
.w:	cmp	byte [txdone],0
	jne	.ok
	push	cx
	cli
	lsl	24				; relinquish control
	sti
	pop	cx
	mov	ax,[fs:6ch]
	sub	ax,cx
	cmp	ax,18
	jb	.w
	mov	si,m_send
	stc
	ret
.ok:	mov	si,m_send
	cmp	word [ecb1+8],0
	jne	.bad
	clc
	ret
.bad:	stc
	ret
esr_tx:	mov	byte [cs:txdone],1
	retf

regchain:					; SI structure with the handler, CX function
	mov	ax,[board]
	mov	[si+4],ax
	mov	word [si+6],2
	mov	[si+10],cs
	mov	word [si+12],control
	mov	[si+14],cs
	call	es_ds
	mov	bx,cx
	cli
	call	far [prot]
	sti
	or	ax,ax
	mov	si,m_stack
	jnz	fail
	ret

; prescan transmit handler: ES:SI ECB. Let it pass.
prescan_tx:
	inc	word [cs:sent]
	mov	ax,1
	or	ax,ax
	retf

; prescan receive handler that takes all packets. When the data is there, it gives them to the next stack.
prescan:cmp	byte [cs:prebusy],0
	jne	.none
	mov	byte [cs:prebusy],1
	push	cs				; keep a copy of the look-ahead structure
	pop	es
	mov	si,di
	mov	bx,di
	mov	di,prelook
	mov	cx,24h
	cld
	rep	movsb
	mov	di,bx
	push	ds				; and of the header, which is before the data
	push	di
	mov	cx,[cs:prelook+4]
	sub	cx,[cs:prelook]
	mov	word [cs:prelook+4],prebuf+32
	mov	[cs:prelook+6],cs
	lds	si,[cs:prelook]
	mov	di,prebuf+32
	sub	di,cx
	mov	[cs:prelook],di
	mov	[cs:prelook+2],cs
	rep	movsb
	pop	di
	pop	ds
	mov	si,preecb
	mov	word [es:si+0ah],esr_pre
	mov	[es:si+0ch],cs
	mov	word [es:si+2ch],1
	mov	word [es:si+2eh],prebuf+32
	mov	[es:si+30h],cs
	mov	word [es:si+32h],1514
	xor	ax,ax
	retf
.none:	mov	ax,8001h
	or	ax,ax
	retf
esr_pre:pushad
	push	ds
	push	es
	push	cs
	pop	ds
	cld
	inc	word [resubmits]
	mov	ax,[preecb+2ah]
	mov	[prelook+8],ax			; all of the data is there
	mov	[prelook+12h],ax
	mov	di,prelook
	mov	si,chains
	call	es_ds
	lsl	35
	jnz	.done
	mov	word [es:si+8],0		; ES:SI ECB of the next stack, fill it like a driver does
	mov	dword [es:si+4],0
	mov	eax,[preecb+18h]
	mov	[es:si+18h],eax
	mov	ax,[preecb+1ch]
	mov	[es:si+1ch],ax
	mov	eax,[preecb+1eh]
	mov	[es:si+1eh],eax
	mov	dx,[preecb+2ah]
	mov	[es:si+2ah],dx
	push	es
	push	si
	mov	cx,[es:si+2ch]
	lea	bx,[si+2eh]
	mov	si,prebuf+32
.frag:	push	cx
	push	es
	mov	cx,[es:bx+4]
	cmp	cx,dx
	jbe	.fl
	mov	cx,dx
.fl:	sub	dx,cx
	les	di,[es:bx]
	rep	movsb
	pop	es
	pop	cx
	add	bx,6
	loop	.frag
	pop	si
	pop	es
	lsl	37				; its ESR is called after this one
.done:	mov	byte [prebusy],0
	pop	es
	pop	ds
	popad
	retf

; receive handler: DS:DI look-ahead structure, interrupts disabled
receive:pushf
	pop	ax
	test	ah,6				; interrupt and direction flag
	mov	cl,1
	jnz	.bad
	mov	ax,[cs:board]
	cmp	[di+10h],ax
	mov	cl,2
	jne	.bad
	cmp	word [di+8],8
	mov	cl,3
	jb	.bad
	mov	eax,[cs:rxpid]
	cmp	[di+0ah],eax
	mov	cl,4
	jne	.bad
	mov	ax,[cs:rxpid+4]
	cmp	[di+0eh],ax
	mov	cl,5
	jne	.bad
	les	si,[di+4]
	cmp	dword [es:si],0ffffffffh
	mov	cl,6
	jne	.bad
	mov	eax,[es:si+4]
	les	si,[di]				; the header with the source address is right before
	mov	ebx,[es:si+6]
	cmp	ebx,[di+14h]			; NE2000.COM 1.54 does not fill this in
	je	.sa
	mov	byte [cs:noaddr],1
.sa:
	cmp	eax,'burs'
	jne	.n
	cmp	byte [cs:mode],'C'
	jne	.n
	inc	byte [cs:bursts]
	jmp	.none
.bad:	mov	[cs:lookbad],cl			; number of the check
.none:	mov	ax,8001h
	or	ax,ax
	retf
.n:	cmp	byte [cs:busy],0		; a buffer is free?
	jne	.none
	cmp	word [cs:rxlen],0
	jne	.none
	mov	byte [cs:busy],1
	push	cs
	pop	es
	mov	si,rxecb
	mov	word [es:si+0ah],esr_rx
	mov	[es:si+0ch],cs
	mov	word [es:si+2ch],3
	mov	word [es:si+2eh],rx1
	mov	[es:si+30h],cs
	mov	word [es:si+32h],1
	mov	word [es:si+34h],rx2
	mov	[es:si+36h],cs
	mov	word [es:si+38h],13
	mov	word [es:si+3ah],rx+14
	mov	[es:si+3ch],cs
	mov	word [es:si+3eh],1514-14
	xor	ax,ax
	retf
esr_rx:	push	ax
	mov	ax,[es:si+2ah]
	mov	[cs:rxlen],ax
	mov	byte [cs:busy],0
	pop	ax
	retf

; CF=1: nothing after TIMEOUT ticks
wait_rx:push	word 40h
	pop	fs
	mov	bx,[fs:6ch]
.w:	call	events
	cmp	word [rxlen],0
	jne	.got
	cmp	byte [lookbad],0
	jne	.got
	mov	ax,[fs:6ch]
	sub	ax,bx
	cmp	ax,[timeout]
	jb	.w
	stc
	ret
.got:	clc
	ret
delay:	push	word 40h
	pop	fs
	mov	bx,[fs:6ch]
.w:	call	events
	mov	ax,[fs:6ch]
	sub	ax,bx
	cmp	ax,[timeout]
	jb	.w
	ret

; the ECB that a resubmitting stack has held in its ESR can stay in the queue until somebody asks for the events
events:	cmp	byte [how],'R'
	jne	.no
	push	bx
	cli
	lsl	41
	sti
	pop	bx
.no:	ret

es_ds:	push	ds
	pop	es
	ret

; ---- output, all registers are kept
res:	pushf					; AX, and Z if the flag is set
	cld
	cmp	byte [quiet],0
	jne	.q
	call	hexw
	popf
	pushf
	push	ax
	mov	al,'z'
	jz	.z
	mov	al,' '
.z:	call	putc
	mov	al,' '
	call	putc
	pop	ax
.q:	popf
	ret
resnl:	call	res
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
dump:	pusha					; CX bytes from ES:SI
.l:	mov	al,[es:si]
	inc	si
	call	hex
	loop	.l
	popa
	jmp	nl
pname:	pusha					; length byte and text at ES:SI
	mov	cl,[es:si]
	xor	ch,ch
.l:	inc	si
	mov	al,[es:si]
	call	putc
	loop	.l
	mov	al,'/'
	call	putc
	popa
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
putc:	push	ax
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
	ret

sig	db	'LINKSUP$'
name	db	7,'ODITEST',0
namel	db	7,'oditest',0
nameu	db	7,'ODITESX',0
name0	db	0,0
name16	db	16,'ABCDEFGHIJKLMNOP',0
uni	db	2,0,0,0,0,1
multi	db	1,0,5eh,1,2,3
pid	db	0,0,0,0,12h,34h
positions db	2,2,1,1,3,3,4,0,4
service	dd	0
	dw	serve
	dw	0
	dw	0c123h
service2 dd	0
	dw	serve
	dw	0
	dw	0c123h
fragecb	times	2ah db 0
	dw	10,3
	dw	digits,0,4
	dw	digits+4,0,0
	dw	digits+4,0,6
digits	db	'0123456789'
m_none	db	'no LSL',13,10,0
m_board	db	'no board with the frame type',13,10,0
m_stack	db	'the stack cannot be registered',13,10,0
m_nobody db	'nobody answers',13,10,0
m_found	db	'Found ',0
m_ready	db	'Waiting for packets',13,10,0
m_send	db	'send',13,10,0
m_lost	db	'no answer',13,10,0
m_len	db	'length',13,10,0
m_status db	'status or stack ID',13,10,0
m_addr	db	'source address',13,10,0
m_look	db	'look-ahead data',13,10,0
m_data	db	'data',13,10,0
m_burst	db	'packets lost in a burst',13,10,0
m_noaddr db	'The look-ahead data has no source address',13,10,0
m_chain	db	'Packets that the prescan stacks have seen: ',0
m_pass	db	'PASS',13,10,0
m_fail	db	'FAIL: ',0

	absolute $
bss:
init	resd	1
prot	resd	1
genserv	resd	1
mlidsup	resd	1
mlid	resd	1
mode	resb	1
frame	resb	1
quiet	resb	1
opened	resb	1
func	resb	1
tries	resb	1
esrs	resb	1
aescount resb	1
txdone	resb	1
busy	resb	1
bursts	resb	1
lookbad	resb	1
noaddr	resb	1
how	resb	1
chained	resb	1
prebusy	resb	1
sent	resw	1
resubmits resw	1
prelook	resb	24h
preecb	resb	64
prebuf	resb	32+1520
board	resw	1
stack	resw	1
timeout	resw	1
txlen	resw	1
rxlen	resw	1
dest	resb	6
mymac	resb	6
rxpid	resb	6
info	resb	12
aesecb	resb	14
ecb1	resb	64
rxecb	resb	64
rx1	resb	1
rx2	resb	16
chains	resb	24*9
tx	resb	1520
rx	resb	1520
bssend:
