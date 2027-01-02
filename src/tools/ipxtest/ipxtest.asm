; Test of the IPX emulation of the DOSBox-X DOS kernel, for two DOSBox-X instances connected with IPXNET or ETHNET.
; nasm -f bin -o IPXTEST.COM ipxtest.asm
; IPXTEST S  answers each packet with the same data, sent to the node it came from, until a "quit" packet or 60 s
; IPXTEST C  finds the other side with a broadcast, then sends packets of 1 to 1024 bytes to it and compares the answers
; IPXTEST D  the same as C, for a real IPX driver, which needs a valid immediate address
; IPXTEST F  sends 50 broadcasts of 1024 bytes without waiting
; IPXTEST P  sends 50 equal broadcasts, one each timer tick
; IPXTEST L  counts packets until none arrives for 5 s, prints the count, FAIL if it is not 50
; IPXTEST N  checks that sending fails (not connected)
; Prints PASS or FAIL, errorlevel 1 if a check fails.
	cpu 386
	org 100h

SOCK	equ 6955h			; big endian 5569h
MAXD	equ 1024

	mov	ax,7a00h
	int	2fh
	mov	si,m_noipx
	cmp	al,0ffh
	jne	fail
	mov	[entry],di
	mov	[entry+2],es
	push	ds
	pop	es
	xor	bx,bx			; open the socket
	xor	al,al
	mov	dx,SOCK
	call	far [entry]
	mov	si,m_sock
	or	al,al
	jnz	fail
	mov	bx,9			; own address
	mov	si,local
	call	far [entry]
	push	ds
	pop	es
	mov	si,m_addr
	call	puts
	mov	si,local
	mov	cx,10
.a:	lodsb
	call	hex
	loop	.a
	mov	si,m_nl
	call	puts

	mov	al,[82h]
	and	al,0dfh
	cmp	al,'S'
	je	server
	cmp	al,'N'
	je	none
	cmp	al,'F'
	je	flood
	cmp	al,'P'
	je	flood
	cmp	al,'L'
	je	count50

; ---- client
	call	listen
	mov	dword [data],'find'
	mov	word [txlen],4
	mov	byte [tries],20
.find:	mov	di,txhdr+10		; broadcast
	mov	al,0ffh
	mov	cx,6
	rep	stosb
	mov	di,tximm
	mov	cx,6
	rep	stosb
	call	send
	mov	si,m_send
	jc	fail
.fw:	mov	word [timeout],18
	call	wait_rx
	jc	.again
	mov	eax,[rxhdr+22]		; own broadcast comes back
	cmp	eax,[local+4]
	jne	.found
	mov	ax,[rxhdr+26]
	cmp	ax,[local+8]
	jne	.found
	call	listen
	jmp	.fw
.again:	dec	byte [tries]
	jnz	.find
	mov	si,m_nobody
	jmp	fail
.found:	mov	si,m_found
	call	puts
	mov	si,rxhdr+18
	mov	cx,10
.f1:	lodsb
	call	hex
	loop	.f1
	mov	si,m_nl
	call	puts
	cmp	dword [rximm],0		; ECB: node that sent it
	mov	si,m_imm
	je	fail
	call	reply_to
	mov	eax,[rximm]
	mov	[tximm],eax
	mov	ax,[rximm+4]
	mov	[tximm+4],ax
	mov	al,[82h]
	and	al,0dfh
	cmp	al,'D'
	je	.valid
	mov	di,tximm		; not a valid address, some programs leave it like that
	xor	al,al
	mov	cx,6
	rep	stosb
.valid:	call	listen

	mov	word [txlen],1
.size:	mov	di,data			; pattern that depends on the size
	mov	cx,[txlen]
	mov	al,cl
	add	al,ch
.fill:	stosb
	add	al,7
	loop	.fill
	call	send
	mov	si,m_send
	jc	fail
	mov	word [timeout],36
	call	wait_rx
	mov	si,m_lost
	jc	fail
	mov	ax,[rxhdr+2]		; length in the header
	xchg	al,ah
	sub	ax,30
	cmp	ax,[txlen]
	mov	si,m_len
	jne	fail
	mov	si,data
	mov	di,rxdata
	mov	cx,[txlen]
	repe	cmpsb
	jne	baddata
	inc	word [count]
	call	listen
	mov	ax,[txlen]
	add	ax,31
	cmp	word [txlen],MAXD
	je	.done
	cmp	ax,MAXD
	jbe	.set
	mov	ax,MAXD
.set:	mov	[txlen],ax
	jmp	.size
.done:	mov	dword [data],'quit'
	mov	word [txlen],4
	call	send
	mov	ax,[esrs]		; one event service call for each packet
	cmp	ax,[count]
	mov	si,m_esr
	jb	fail
	mov	si,m_pass
	jmp	ok

baddata:				; size, offset, sent and received bytes from there
	dec	si
	dec	di
	push	si
	push	di
	mov	ax,[txlen]
	call	hexw
	mov	ax,si
	sub	ax,data
	call	hexw
	pop	di
	pop	si
	mov	cx,8
	call	dump
	mov	si,di
	mov	cx,8
	call	dump
	mov	si,m_nl
	call	puts
	mov	si,m_data
	jmp	fail

hexw:	push	ax
	mov	al,ah
	call	hex
	pop	ax
	call	hex
	mov	dl,' '
	mov	ah,2
	int	21h
	ret

dump:	lodsb
	call	hex
	loop	dump
	mov	dl,' '
	mov	ah,2
	int	21h
	ret

; ---- server
server:	call	listen
	mov	si,m_ready
	call	puts
.loop:	mov	word [timeout],1092
	call	wait_rx
	mov	si,m_nobody
	jc	fail
	cmp	dword [rxdata],'quit'
	je	.quit
	mov	ax,[rxhdr+2]
	xchg	al,ah
	sub	ax,30
	mov	[txlen],ax
	mov	cx,ax
	mov	si,rxdata
	mov	di,data
	rep	movsb
	call	reply_to
	mov	eax,[rximm]
	mov	[tximm],eax
	mov	ax,[rximm+4]
	mov	[tximm+4],ax
	call	listen
	call	send
	mov	si,m_send
	jc	fail
	jmp	.loop
.quit:	mov	si,m_pass
	jmp	ok

flood:	mov	di,txhdr+10
	mov	al,0ffh
	mov	cx,6
	rep	stosb
	mov	di,tximm
	mov	cx,6
	rep	stosb
	mov	word [txlen],MAXD
	mov	byte [tries],50
.n:	call	send
	mov	si,m_send
	jc	fail
	mov	al,[82h]
	and	al,0dfh
	cmp	al,'P'
	jne	.nw
	call	ticks
	mov	dx,ax
.t:	call	ticks
	cmp	ax,dx
	je	.t
.nw:	dec	byte [tries]
	jnz	.n
	mov	si,m_pass
	jmp	ok

count50:
	call	listen
	mov	si,m_ready
	call	puts
	mov	word [timeout],728		; 40 s for the first one
.l:	call	wait_rx
	jc	.end
	inc	word [count]
	call	listen
	mov	word [timeout],91
	jmp	.l
.end:	mov	al,[count+1]
	call	hex
	mov	al,[count]
	call	hex
	mov	si,m_packets
	call	puts
	cmp	word [count],50
	mov	si,m_count
	jne	fail
	mov	si,m_pass
	jmp	ok

none:	mov	word [txlen],4
	call	send
	mov	si,m_nofail
	jnc	fail
	mov	si,m_pass

ok:	call	puts
	call	close
	mov	ax,4c00h
	int	21h
fail:	push	si
	mov	si,m_fail
	call	puts
	pop	si
	call	puts
	call	close
	mov	ax,4c01h
	int	21h

close:	cmp	word [entry+2],0
	je	.r
	mov	bx,1
	mov	dx,SOCK
	call	far [entry]
.r:	ret

reply_to:				; destination = source of the received packet
	mov	si,rxhdr+18
	mov	di,txhdr+6
	mov	cx,10
	rep	movsb
	ret

listen:	mov	word [rxecb+4],esr
	mov	[rxecb+6],cs
	mov	word [rxecb+0ah],SOCK
	mov	word [rxecb+34],2
	mov	word [rxecb+36],rxhdr
	mov	[rxecb+38],ds
	mov	word [rxecb+40],30
	mov	word [rxecb+42],rxdata
	mov	[rxecb+44],ds
	mov	word [rxecb+46],MAXD
	mov	bx,4
	mov	si,rxecb
	push	ds
	pop	es
	call	far [entry]
	push	ds
	pop	es
	ret

ticks:					; AX = IPX interval marker (18.2 Hz), also there on PC-98
	pushad
	push	ds
	push	es
	mov	bx,8
	call	far [entry]
	pop	es
	pop	ds
	mov	[tickval],ax
	popad
	mov	ax,[tickval]
	ret

wait_rx:				; CF=1: nothing came in [timeout] ticks
	push	ds			; ES = DS on return, IPX calls can change it
	call	ticks
	mov	dx,ax
.w:	cmp	byte [rxecb+8],0
	je	.got
	push	dx
	mov	bx,10
	call	far [entry]
	pop	dx
	call	ticks
	sub	ax,dx
	cmp	ax,[timeout]
	jb	.w
	pop	es
	stc
	ret
.got:	pop	es
	cmp	byte [rxecb+9],0
	je	.ok
	stc
	ret
.ok:	clc
	ret

send:	mov	word [txhdr+16],SOCK
	mov	word [txecb+0ah],SOCK
	mov	word [txecb+34],2
	mov	word [txecb+36],txhdr
	mov	[txecb+38],ds
	mov	word [txecb+40],30
	mov	word [txecb+42],data
	mov	[txecb+44],ds
	mov	ax,[txlen]
	mov	[txecb+46],ax
	mov	bx,3
	mov	si,txecb
	push	ds
	pop	es
	call	far [entry]
	push	ds
	pop	es
	or	al,al
	jnz	.bad
.w:	cmp	byte [txecb+8],0
	jne	.w
	cmp	byte [txecb+9],0
	jne	.bad
	clc
	ret
.bad:	stc
	ret

esr:	inc	word [cs:esrs]
	retf

puts:	lodsb
	or	al,al
	jz	.r
	mov	dl,al
	mov	ah,2
	int	21h
	jmp	puts
.r:	ret

hex:	push	ax
	shr	al,4
	call	.d
	pop	ax
	and	al,15
.d:	add	al,'0'
	cmp	al,'9'
	jbe	.p
	add	al,7
.p:	mov	dl,al
	mov	ah,2
	int	21h
	ret

m_addr	db 'Address ',0
m_found	db 'Found   ',0
m_nl	db 13,10,0
m_ready	db 'Waiting for packets',13,10,0
m_packets db 'h packets',13,10,0
m_count	db 'number of packets',13,10,0
m_pass	db 'PASS',13,10,0
m_fail	db 'FAIL: ',0
m_noipx	db 'no IPX',13,10,0
m_sock	db 'open socket',13,10,0
m_send	db 'send',13,10,0
m_nobody db 'no packet from another node',13,10,0
m_imm	db 'no source node in the ECB',13,10,0
m_lost	db 'no answer',13,10,0
m_len	db 'length of the answer',13,10,0
m_data	db 'data of the answer',13,10,0
m_esr	db 'event service routine calls',13,10,0
m_nofail db 'sent without a connection',13,10,0

entry	dd 0
timeout	dw 0
tickval	dw 0
count	dw 0
esrs	dw 0
tries	db 0
	align 4
txhdr	times 30 db 0
rxhdr	times 30 db 0
txecb	times 28 db 0
tximm	times 20 db 0
rxecb	times 28 db 0
rximm	times 20 db 0
txlen	dw 0
local	times 10 db 0
	align 4
data	times MAXD db 0
rxdata	times MAXD db 0
