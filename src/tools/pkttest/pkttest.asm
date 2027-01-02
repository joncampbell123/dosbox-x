; Test of a DOS packet driver (PC/TCP Packet Driver Specification), the built-in one of DOSBox-X or any other.
; nasm -f bin -o PKTTEST.COM pkttest.asm
; PKTTEST T  calls the functions with good and bad arguments and prints what they return
; PKTTEST S  sends each packet of type 88B5h back to the node it came from, until a "quit" packet or 60 s without one
; PKTTEST C  finds the other side with a broadcast, then sends packets of 60 to 1514 bytes to it and compares the answers
; Prints PASS or FAIL, errorlevel 1 if a check fails.
	cpu 386
	org 100h
%include "../nettime.inc"

HDR	equ 14
MAXF	equ 1514

start:	mov	di,bss				; DOS does not clear it
	mov	cx,bssend-bss
	xor	al,al
	rep	stosb
	push	ds				; find the driver
	pop	fs
	xor	ax,ax
	mov	gs,ax
	mov	bx,20h*4
.v:	les	di,[gs:bx]
	add	di,3
	mov	si,sig
	mov	cx,9
	repe	cmpsb
	je	.found
	add	bx,4
	cmp	bx,400h
	jb	.v
	push	ds
	pop	es
	mov	si,m_none
	jmp	fail
.found:	shr	bx,2
	mov	[intop+1],bl
	jmp	$+2
	push	ds
	pop	es
	mov	si,m_int
	call	puts
	mov	al,[intop+1]
	call	hex
	call	nl

	mov	al,[82h]
	and	al,0dfh
	cmp	al,'T'
	je	functions
	mov	byte [mode],al

	call	access
	mov	si,m_access
	jc	fail
	mov	[handle],ax
	mov	di,mymac
	mov	cx,6
	mov	bx,ax
	mov	ah,6
	call	pkt
	mov	si,m_addr
	jc	fail
	mov	si,mymac
	call	putmac
	cmp	byte [mode],'S'
	je	server

; ---- client
	mov	byte [tries],20
.find:	mov	di,tx
	mov	al,0ffh
	mov	cx,6
	rep	stosb
	mov	dword [tx+HDR],'find'
	mov	word [txlen],60
	call	send
	mov	word [timeout],18
	call	wait_rx
	jnc	.got
	dec	byte [tries]
	jnz	.find
	mov	si,m_nobody
	jmp	fail
.got:	mov	si,m_found
	call	puts
	mov	si,rx+6
	call	putmac
	mov	si,rx+6
	mov	di,tx
	mov	cx,6
	rep	movsb
	mov	word [rxlen],0
	mov	word [txlen],60
.size:	mov	di,tx+HDR
	mov	cx,[txlen]
	sub	cx,HDR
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
	mov	ax,[rxlen]
	cmp	ax,[txlen]
	mov	si,m_len
	jne	fail
	mov	si,tx+HDR
	mov	di,rx+HDR
	mov	cx,[txlen]
	sub	cx,HDR
	repe	cmpsb
	mov	si,m_data
	jne	fail
	mov	word [rxlen],0
	mov	ax,[txlen]
	cmp	ax,MAXF
	je	.done
	add	ax,31
	cmp	ax,MAXF
	jbe	.set
	mov	ax,MAXF
.set:	mov	[txlen],ax
	jmp	.size
.done:	mov	dword [tx+HDR],'quit'
	mov	word [txlen],60
	call	send
	jmp	release

; ---- server
server:	mov	si,m_ready
	call	puts
.loop:	mov	word [timeout],1092
	call	wait_rx
	mov	si,m_nobody
	jc	fail
	mov	ax,[rxlen]
	mov	[txlen],ax
	mov	cx,ax
	mov	si,rx
	mov	di,tx
	rep	movsb
	mov	si,rx+6
	mov	di,tx
	mov	cx,6
	rep	movsb
	mov	word [rxlen],0
	cmp	dword [tx+HDR],'quit'
	je	release
	call	send
	mov	si,m_send
	jc	fail
	jmp	.loop

release:
	mov	bx,[handle]
	mov	word [handle],0
	mov	ah,3
	call	pkt
	mov	si,m_rel
	jc	fail
	mov	si,m_pass
	call	puts
	mov	ax,4c00h
	int	21h

fail:	push	si
	mov	bx,[handle]
	or	bx,bx
	jz	.n
	mov	ah,3
	call	pkt
.n:	mov	si,m_fail
	call	puts
	pop	si
	call	puts
	mov	ax,4c01h
	int	21h

; ---- T: print the result of each call
functions:
	mov	si,t_info
	call	puts
	push	ds
	mov	ax,1ffh
	xor	bx,bx
	call	pkt
	call	result
	push	si
	mov	di,name
	mov	cx,15
	rep	movsb
	pop	si
	pop	ds
	mov	si,name
	call	puts
	call	nl

	mov	si,t_class
	mov	ax,0203h			; token ring
	mov	cx,2
	call	.acc
	mov	si,t_type
	mov	ax,0201h
	mov	bx,1234h
	mov	cx,2
	call	.acc2
	mov	si,t_len
	mov	ax,0201h
	mov	cx,9
	call	.acc
	mov	si,t_ok
	mov	ax,0201h
	mov	cx,2
	call	.acc
	mov	[handle],ax
	mov	si,t_dup
	mov	ax,0201h
	mov	cx,2
	call	.acc
	mov	si,t_all
	mov	ax,0201h
	mov	cx,0
	call	.acc
	jc	.noall
	mov	bx,ax
	mov	ah,3
	call	pkt
.noall:
	mov	si,t_ieee
	mov	ax,020bh
	mov	cx,2
	call	.acc
	jc	.noieee
	push	ax
	mov	si,t_mode2
	call	puts
	mov	bx,[handle]
	mov	cx,6
	mov	ah,20
	call	pkt
	call	resultnl
	pop	bx
	mov	ah,3
	call	pkt
.noieee:
	mov	si,t_addr0
	call	puts
	mov	bx,[handle]
	mov	di,mymac
	mov	cx,5
	mov	ah,6
	call	pkt
	call	resultnl
	mov	si,t_addr
	call	puts
	mov	bx,[handle]
	mov	di,mymac
	mov	cx,20
	mov	ah,6
	call	pkt
	call	resultnl
	mov	si,t_gmode
	mov	ah,21
	call	.h
	mov	si,t_smode
	mov	cx,6
	mov	ah,20
	call	.h
	mov	si,t_gmode
	mov	ah,21
	call	.h
	mov	si,t_bmode
	mov	cx,9
	mov	ah,20
	call	.h
	mov	si,t_multi
	mov	di,mc
	mov	cx,6
	mov	ah,22
	call	.h
	mov	si,t_multib
	mov	di,mc
	mov	cx,5
	mov	ah,22
	call	.h
	mov	si,t_reset
	mov	ah,7
	call	.h
	mov	si,t_gmode
	mov	ah,21
	call	.h
	mov	si,t_param
	mov	ah,10
	call	.h
	mov	si,t_bad
	mov	ah,99
	call	.h
	mov	si,t_short
	call	puts
	mov	si,tx
	mov	cx,1515
	mov	ah,4
	call	pkt
	call	resultnl
	mov	si,t_send
	call	puts
	mov	word [txlen],60
	call	send
	call	resultnl
	mov	si,t_stat
	call	puts
	push	ds
	mov	bx,[handle]
	mov	ah,24
	call	pkt
	mov	di,tx
	mov	cx,28
	rep	movsb
	pop	ds
	call	resultnl
	mov	si,tx
	mov	cx,7
.st:	push	cx
	lodsd
	push	si
	push	eax
	shr	eax,16
	call	hexw
	pop	eax
	call	hexw
	mov	al,' '
	call	putc
	pop	si
	pop	cx
	loop	.st
	call	nl
	mov	si,t_rel
	mov	ah,3
	call	.h
	mov	si,t_rel2
	mov	ah,3
	call	.h
	mov	word [handle],0
	mov	ax,4c00h
	int	21h
.acc:	mov	bx,0ffffh
.acc2:	push	ax
	call	puts
	pop	ax
	mov	dl,0
	mov	si,type
	mov	di,receiver
	call	pkt
	jmp	resultnl
.h:	push	ax
	call	puts
	pop	ax
	mov	bx,[handle]
	call	pkt
	jmp	resultnl

result:	pushf					; AX BX CX DX and the carry flag, all kept
	pusha
	push	ds
	push	cs
	pop	ds
	push	dx
	push	cx
	push	bx
	call	hexw
	mov	al,' '
	call	putc
	pop	ax
	call	hexw
	mov	al,' '
	call	putc
	pop	ax
	call	hexw
	mov	al,' '
	call	putc
	pop	ax
	call	hexw
	mov	al,' '
	call	putc
	pop	ds
	popa
	popf
	pushf
	pusha
	jnc	.nc
	mov	al,'C'
	call	putc
.nc:	mov	al,' '
	call	putc
	popa
	popf
	ret
resultnl:
	call	result
	pushf
	call	nl
	popf
	ret

; ---- packet driver
access:	mov	ax,0201h
	mov	bx,0ffffh
	mov	dl,0
	mov	si,type
	mov	cx,2
	mov	di,receiver
pkt:
intop:	int	60h
	cld
	push	cs
	pop	es
	ret

send:	mov	si,mymac
	mov	di,tx+6
	mov	cx,6
	rep	movsb
	mov	word [tx+12],0b588h
	mov	si,tx
	mov	cx,[txlen]
	mov	ah,4
	jmp	pkt

wait_rx:					; CF=1: nothing came in [timeout] ticks
	tick	dx
.w:	cmp	word [rxlen],0
	jne	.ok
	tick	ax
	sub	ax,dx
	cmp	ax,[timeout]
	jb	.w
	stc
	ret
.ok:	clc
	ret

receiver:
	or	ax,ax
	jnz	.second
	cmp	word [cs:rxlen],0
	jne	.no
	cmp	cx,MAXF
	ja	.no
	mov	[cs:lentmp],cx
	push	cs
	pop	es
	mov	di,rx
	retf
.no:	xor	di,di
	mov	es,di
	retf
.second:
	push	ax
	mov	ax,[cs:lentmp]
	mov	[cs:rxlen],ax
	pop	ax
	retf

; ---- output
puts:	lodsb
	or	al,al
	jz	.r
	call	putc
	jmp	puts
.r:	ret
putc:	push	dx
	push	ax
	mov	dl,al
	mov	ah,2
	int	21h
	pop	ax
	pop	dx
	ret
nl:	push	ax
	mov	al,13
	call	putc
	mov	al,10
	call	putc
	pop	ax
	ret
hexw:	push	ax
	mov	al,ah
	call	hex
	pop	ax
hex:	push	ax
	shr	al,4
	call	.d
	pop	ax
	and	al,15
.d:	add	al,'0'
	cmp	al,'9'
	jbe	putc
	add	al,7
	jmp	putc
putmac:	mov	cx,6
.l:	lodsb
	call	hex
	loop	.l
	jmp	nl

sig	db 'PKT DRVR',0
type	db 88h,0b5h,0,0,0,0,0,0,0
mc	db 1,0,5eh,0,0,1
m_int	db 'Packet driver at INT ',0
m_none	db 'no packet driver',13,10,0
m_access db 'access_type',13,10,0
m_addr	db 'get_address',13,10,0
m_rel	db 'release_type',13,10,0
m_found	db 'Found ',0
m_ready	db 'Waiting for packets',13,10,0
m_nobody db 'no packet from another node',13,10,0
m_send	db 'send_pkt',13,10,0
m_lost	db 'no answer',13,10,0
m_len	db 'length of the answer',13,10,0
m_data	db 'data of the answer',13,10,0
m_pass	db 'PASS',13,10,0
m_fail	db 'FAIL: ',0
t_info	db 'driver_info            ',0
t_class	db 'access_type class 3    ',0
t_type	db 'access_type type 1234h ',0
t_len	db 'access_type typelen 9  ',0
t_ok	db 'access_type            ',0
t_dup	db 'access_type again      ',0
t_all	db 'access_type typelen 0  ',0
t_ieee	db 'access_type class 11   ',0
t_mode2	db 'set_rcv_mode 2 handles ',0
t_addr0	db 'get_address len 5      ',0
t_addr	db 'get_address len 20     ',0
t_gmode	db 'get_rcv_mode           ',0
t_smode	db 'set_rcv_mode 6         ',0
t_bmode	db 'set_rcv_mode 9         ',0
t_multi	db 'set_multicast_list     ',0
t_multib db 'set_multicast_list 5   ',0
t_reset	db 'reset_interface        ',0
t_param	db 'get_parameters         ',0
t_bad	db 'function 99            ',0
t_short	db 'send_pkt 1515 bytes    ',0
t_send	db 'send_pkt               ',0
t_stat	db 'get_statistics         ',0
t_rel	db 'release_type           ',0
t_rel2	db 'release_type again     ',0

	section .bss
bss:
mode	resb 1
tries	resb 1
handle	resw 1
timeout	resw 1
txlen	resw 1
rxlen	resw 1
lentmp	resw 1
mymac	resb 20
name	resb 16
	alignb 4
tx	resb MAXF
	alignb 4
rx	resb MAXF
bssend:
