; Test of the RTL8139 emulation ([ne2000] card type=rtl8139). No driver is loaded.
; nasm -f bin -o RTLTEST.COM rtl8139test.asm
;   A   test the registers, sending and receiving in loopback mode, the timer and the interrupt. One DOSBox-X is enough.
; For two DOSBox-X instances connected with ETHNET:
;   S   start the card            P   stop the card
;   U   wait for the link to be up, 20 s
;   T   send a broadcast, has to succeed with a link
;   R   wait for a broadcast from another card, 20 s
; For save states:
;   L   send and check frames in loopback mode with interrupts, for ever. The number of good ones is at the top left of
;       the screen (32 bits, not as text), 'F' next to it (B800:0004) if one was wrong. That ends it.
; Prints PASS or FAIL, errorlevel 1 if it fails. It has not run on a real card.
	cpu 386
	org 100h
%include "../nettime.inc"

RING	equ 3000h			; receive ring, 8 KB + 2 KB, in this segment
TXB	equ 6000h			; four buffers of 2 KB
LIN	equ 8000h			; a frame out of the ring

%macro	rout 3				; register, size (al, ax, eax), value
	mov	dx,[io]
	add	dx,%1
	mov	%2,%3
	out	dx,%2
%endmacro
%macro	rin 2				; size, register
	mov	dx,[io]
	add	dx,%2
	in	%1,dx
%endmacro
%macro	check 1				; message; carry is set if it is wrong
	mov	si,%%m
	call	report
	jmp	%%e
%%m	db %1,0
%%e:
%endmacro

	mov	al,[82h]
	and	al,0dfh
	mov	[cmd],al
	mov	ax,0b102h		; find the card
	mov	cx,8139h
	mov	dx,10ech
	xor	si,si
	int	1ah
	jnc	.found
	mov	dx,m_nocard
	jmp	die
.found:	mov	ax,0b10ah
	mov	di,10h
	int	1ah
	and	cx,0ff00h
	mov	[io],cx
	mov	ax,0b108h
	mov	di,3ch
	int	1ah
	mov	[irq],cl
	xor	eax,eax
	mov	ax,cs
	shl	eax,4
	mov	[seg0],eax
	mov	al,[cmd]
	cmp	al,'A'
	je	all
	cmp	al,'S'
	je	c_start
	cmp	al,'P'
	je	c_stop
	cmp	al,'U'
	je	c_link
	cmp	al,'T'
	je	c_send
	cmp	al,'R'
	je	c_recv
	cmp	al,'L'
	je	c_loop
	mov	dx,m_usage
die:	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h

; ---- two instances ----

c_start:mov	eax,0eh			; own address, multicast, broadcast
	call	init
	clc
	jmp	done
c_stop:	rout	37h,al,10h
	clc
	jmp	done
c_link:	tick	bx
.w:	rin	al,58h
	test	al,4
	jz	.up
	tick	ax
	sub	ax,bx
	cmp	ax,364
	jb	.w
	stc
.up:	jmp	done
c_send:	call	keep
	mov	bx,0
	mov	cx,60
	mov	di,bcast
	call	send
	jc	done
	call	settle
	tick	bx			; give the ETHNET server time to pass it on, DOSBox-X may exit after this
.w:	tick	ax
	sub	ax,bx
	cmp	ax,3
	jb	.w
	mov	eax,[si]
	test	eax,80000000h		; carrier lost
	jz	.ok
	stc
.ok:	jmp	done
c_recv:	call	keep
	tick	bx
.w:	rin	al,37h
	test	al,1
	jz	.got
	tick	ax
	sub	ax,bx
	cmp	ax,364
	jb	.w
	stc
	jmp	done
.got:	call	fetch
	jc	done
	cmp	word [LIN+12],0b588h	; ethertype of these frames, 88B5h
	jne	.bad
	clc
	jmp	done
.bad:	stc
; start the card if it does not run. If it does, the ring has what arrived since: DOS loads the program at the same
; address again, and nothing overwrites the memory behind it.
keep:	rin	al,37h
	and	al,0ch
	cmp	al,0ch
	mov	eax,0eh
	jne	init
	mov	eax,[seg0]
	add	eax,RING
	mov	ecx,eax
	rin	eax,30h
	cmp	eax,ecx
	mov	eax,0eh
	jne	init
	rin	eax,0
	mov	[mac],eax
	rin	ax,4
	mov	[mac+4],ax
	rin	ax,38h			; CAPR
	add	ax,16
	and	ax,1fffh
	mov	[cur],ax
	ret

done:	mov	dx,m_pass
	mov	al,0
	jnc	.p
	mov	dx,m_fail
	mov	al,1
.p:	push	ax
	mov	ah,9
	int	21h
	pop	ax
	mov	ah,4ch
	int	21h

c_loop:	push	0b800h
	pop	fs
	mov	dword [fs:0],0
	mov	byte [fs:4],'.'
	call	hook
	mov	eax,0eh
	call	initlb
	rout	3ch,ax,5
	mov	bp,0
.l:	mov	bx,bp
	and	bx,3
	mov	cx,bp
	and	cx,1023
	add	cx,60
	mov	di,mac
	mov	ax,[count]
	mov	[t1],ax
	call	sendchk
	jc	.bad
	mov	ax,[count]		; the interrupt has come too
	cmp	ax,[t1]
	je	.bad
	inc	dword [fs:0]
	inc	bp
	jmp	.l
.bad:	mov	byte [fs:4],'F'
	call	unhook
	stc
	jmp	done

; ---- all ----

all:	rin	eax,40h
	and	eax,7cc00000h
	cmp	eax,74000000h
	jne	.x1
	rin	al,5eh
	cmp	al,10h
.x1:	call	nz2c
	check	'chip version'

	; EEPROM: word 0 is the ID, words 7 to 9 are the address
	mov	bx,0
	call	eeread
	cmp	ax,8129h
	jne	.x2
	rout	50h,al,40h		; load it into the registers
	mov	bx,7
	mov	bp,0
.e:	call	eeread
	mov	cx,ax
	mov	dx,[io]
	add	dx,bp
	in	ax,dx
	mov	[mac+bp],ax
	cmp	ax,cx
	jne	.x2
	inc	bx
	add	bp,2
	cmp	bp,6
	jb	.e
	cmp	ax,ax
.x2:	call	nz2c
	check	'EEPROM'

	; the address can only be changed with the configuration registers unlocked
	rout	50h,al,0
	mov	ecx,[mac]
	rout	0,eax,12345678h
	rin	eax,0
	cmp	eax,ecx
	jne	.x3
	rout	50h,al,0c0h
	rout	0,eax,12345678h
	rin	eax,0
	mov	ebx,eax
	rout	0,eax,ecx
	rout	50h,al,0
	cmp	ebx,12345678h
.x3:	call	nz2c
	check	'write protection'

	; registers with other sizes than their own
	rout	37h,al,10h
	rout	38h,ax,1234h
	rin	al,39h
	cmp	al,12h
	jne	.x4
	rout	3dh,al,40h
	rin	ax,3ch
	cmp	ax,4000h
	jne	.x4
	rin	al,60h
	cmp	al,0fh			; OWN of all descriptors
.x4:	call	nz2c
	check	'byte accesses'

	; loopback: a frame of each size with each descriptor
	mov	eax,0eh
	call	initlb
	mov	bp,sizes
	mov	bx,0
.l:	mov	cx,[bp]
	mov	di,mac
	call	sendchk
	jc	.x5
	add	bp,2
	inc	bx
	cmp	bx,4
	jb	.l
	clc
.x5:	check	'loopback, 4 descriptors'

	; the ring wraps around: 40 frames, data split and in one piece
	mov	eax,0eh
	call	wrap
	check	'end of the ring, split'
	mov	eax,8eh
	call	wrap
	check	'end of the ring, WRAP'

	; which frames it takes
	mov	eax,02h			; own address only
	mov	di,mac
	mov	bl,1
	call	filter
	jc	.x6
	mov	eax,02h
	mov	di,bcast
	mov	bl,0
	call	filter
	jc	.x6
	mov	eax,08h
	mov	di,bcast
	mov	bl,1
	call	filter
	jc	.x6
	mov	eax,0eh
	mov	di,other
	mov	bl,0
	call	filter
	jc	.x6
	mov	eax,01h			; all
	mov	di,other
	mov	bl,1
	call	filter
	jc	.x6
	mov	dword [mar],0		; multicast, not in the filter
	mov	dword [mar+4],0
	mov	eax,04h
	mov	di,mcast
	mov	bl,0
	call	filter
	jc	.x6
	call	hash			; and in it
	mov	eax,04h
	mov	di,mcast
	mov	bl,1
	call	filter
	jc	.x6
	not	dword [mar]		; all others but this one
	not	dword [mar+4]
	mov	eax,04h
	mov	di,mcast
	mov	bl,0
	call	filter
.x6:	check	'address filter'

	; nobody reads: overflow, and frames that are missed
	mov	eax,0eh
	call	initlb
	mov	bp,8
.o:	mov	bx,bp
	and	bx,3
	mov	cx,1514
	mov	di,mac
	call	send
	jc	.x7
	call	settle
	dec	bp
	jnz	.o
	rin	ax,3eh
	test	al,10h
	jz	.o1
	rin	eax,4ch			; 5 fit in 8 KB
	cmp	eax,3
	jne	.o1
	mov	cx,5			; those are right
.o2:	push	cx
	mov	cx,1514
	mov	di,mac
	call	fetchchk
	pop	cx
	jc	.x7
	loop	.o2
	rin	al,37h
	test	al,1
	jz	.o1
	clc
	jmp	.x7
.o1:	stc
.x7:	check	'overflow'

	; the receiver starts again with an empty ring
	mov	eax,0eh
	call	initlb
	mov	bx,0
	mov	cx,200
	mov	di,mac
	call	send
	jc	.x8
	call	settle
	rout	37h,al,4
	rout	37h,al,0ch
	mov	word [cur],0
	rin	al,37h
	test	al,1
	jz	.r1
	mov	bx,1
	mov	cx,300
	mov	di,mac
	call	sendchk
	jmp	.x8
.r1:	stc
.x8:	check	'receiver stop and start'

	; time of 20 frames of 1514 bytes, 24 more for each on the wire: 2.461 ms at 100 Mbit/s or 24.61 ms at 10
	mov	eax,0
	call	initlb
	rin	al,58h
	mov	edi,82027
	test	al,8
	jz	.f100
	mov	edi,820266
.f100:	mov	[expect],edi
	mov	bx,3			; fill the buffers first, that takes longer than sending
.t0:	mov	cx,1514
	mov	di,mac
	call	send
	jc	.x9
	dec	bx
	jns	.t0
	call	settleall
	mov	byte [filled],1
	rout	48h,eax,0
	mov	bp,20
	mov	bx,0
.t:	mov	cx,1514
	mov	di,mac
	call	send
	jc	.x9
	inc	bx
	and	bx,3
	dec	bp
	jnz	.t
	call	settleall
	rin	eax,48h
	mov	[clocks],eax
	mov	ecx,[expect]
	call	near10
.x9:	mov	byte [filled],0
	check	'time to send'

	; timer: 33333333 clocks are 1 s, and the interrupt comes at the value of TimerInt
	rout	37h,al,10h
	tick	bx
.s0:	tick	ax
	cmp	ax,bx
	je	.s0
	mov	bx,ax
	rout	54h,eax,16666666	; 0.5 s
	rout	48h,eax,0
.s1:	tick	ax
	sub	ax,bx
	cmp	ax,18
	jae	.s2
	rin	ax,3eh
	test	ah,40h
	jz	.s1
	tick	ax
	sub	ax,bx
	cmp	ax,9
	jb	.s2
	cmp	ax,10
	ja	.s2
	rin	eax,48h
	mov	ecx,16666666
	call	near10
	jmp	.s3
.s2:	stc
.s3:	check	'timer'

	; the interrupt: 10 frames, 10 times TOK and ROK
	call	hook
	mov	eax,0eh
	call	initlb
	rout	3ch,ax,1
	sti
	mov	bp,10
.i:	mov	bx,bp
	and	bx,3
	mov	cx,64
	mov	di,mac
	call	send
	jc	.i9
	call	settle
	mov	cx,64
	mov	di,mac
	call	fetchchk
	jc	.i9
	dec	bp
	jnz	.i
.i9:	pushf
	rout	3ch,ax,0
	call	unhook
	popf
	jc	.x10
	cmp	word [count],10
	call	nz2c
.x10:	check	'interrupt'

	rout	37h,al,10h
	cmp	byte [failed],1
	cmc
	jmp	done

; ---- routines ----

nz2c:	stc
	jne	.r
	clc
.r:	ret

report:	pushad
	mov	al,0
	adc	al,0
	or	[failed],al
	mov	di,m_ok
	test	al,al
	jz	.o
	mov	di,m_bad
.o:	mov	dx,di
	mov	ah,9
	int	21h
.l:	lodsb
	test	al,al
	jz	.e
	mov	dl,al
	mov	ah,2
	int	21h
	jmp	.l
.e:	mov	dx,m_crlf
	mov	ah,9
	int	21h
	popad
	ret

; eax is within 10% of ecx, or carry
near10:	push	ebx
	push	edx
	mov	ebx,ecx
	mov	edx,ecx
	shr	edx,3
	sub	ebx,edx
	cmp	eax,ebx
	jb	.r
	mov	ebx,ecx
	add	ebx,edx
	cmp	ebx,eax
.r:	pop	edx
	pop	ebx
	ret

; EEPROM word bx to ax
eeread:	push	bx
	push	cx
	push	dx
	mov	dx,[io]
	add	dx,50h
	mov	al,80h
	out	dx,al
	or	bx,180h			; start bit, read
	mov	cx,9
.o:	mov	al,88h
	bt	bx,8
	jnc	.z
	or	al,2
.z:	out	dx,al
	or	al,4
	out	dx,al
	shl	bx,1
	loop	.o
	mov	al,88h
	out	dx,al
	xor	bx,bx
	mov	cx,16
.i:	mov	al,8ch
	out	dx,al
	in	al,dx
	shr	al,1
	rcl	bx,1
	mov	al,88h
	out	dx,al
	loop	.i
	mov	al,0
	out	dx,al
	mov	ax,bx
	pop	dx
	pop	cx
	pop	bx
	ret

; start the card with the receive configuration in eax
initlb:	mov	dword [tcrval],03060700h
	jmp	init0
init:	mov	dword [tcrval],03000700h
init0:	push	eax
	rout	37h,al,10h
.w:	in	al,dx
	test	al,10h
	jnz	.w
	mov	eax,[seg0]
	add	eax,RING
	mov	ecx,eax
	rout	30h,eax,ecx
	rout	37h,al,0ch
	pop	ecx
	rout	44h,eax,ecx
	rout	40h,eax,[tcrval]
	rout	8,eax,[mar]
	rout	0ch,eax,[mar+4]
	rin	eax,0
	mov	[mac],eax
	rin	ax,4
	mov	[mac+4],ax
	mov	word [cur],0
	ret

; send cx bytes to the address at di with descriptor bx. Waits until that is free. Carry if it is not after 1 s.
send:	pushad
	mov	bp,bx
	shl	bp,2
	tick	ax
	mov	[t0],ax
.w:	mov	dx,[io]
	add	dx,10h
	add	dx,bp
	in	eax,dx
	test	ah,20h
	jnz	.f
	tick	ax
	sub	ax,[t0]
	cmp	ax,18
	jb	.w
	popad
	stc
	ret
.f:	mov	ax,bx
	shl	ax,11
	add	ax,TXB
	push	ax
	cmp	byte [filled],0
	jne	.g
	call	pattern
.g:	pop	ax
	movzx	eax,ax
	add	eax,[seg0]
	mov	dx,[io]
	add	dx,20h
	add	dx,bp
	out	dx,eax
	movzx	eax,cx
	sub	dx,10h
	out	dx,eax
	popad
	clc
	ret

; frame of cx bytes to the address di at ax: the byte at offset n is n*7 + length
pattern:pusha
	mov	bx,ax
	mov	si,di
	mov	di,ax
	push	cx
	mov	cx,3
	rep	movsw
	mov	si,mac
	mov	cx,3
	rep	movsw
	mov	ax,0b588h
	stosw
	pop	cx
	mov	dx,14
.l:	mov	al,dl
	mov	ah,7
	mul	ah
	add	al,cl
	stosb
	inc	dx
	cmp	dx,cx
	jb	.l
	popa
	ret

; wait for the end of descriptor bx. si: where its status is
settle:	pushad
	mov	bp,bx
	shl	bp,2
	mov	dx,[io]
	add	dx,10h
	add	dx,bp
.w:	in	eax,dx
	test	ah,20h
	jz	.w
	mov	[stat],eax
	popad
	mov	si,stat
	ret
settleall:
	push	bx
	mov	bx,3
.l:	call	settle
	dec	bx
	jns	.l
	pop	bx
	ret

; send and look at what comes back
sendchk:call	send
	jc	.r
	call	settle
	test	word [si],8000h		; TOK
	jz	.bad
	jmp	fetchchk
.bad:	stc
.r:	ret

; the next frame of the ring has to be the pattern for cx bytes to di
fetchchk:
	pushad
	call	fetch
	jc	.r
	cmp	[flen],cx
	jne	.bad
	mov	ax,9000h
	call	pattern
	mov	si,LIN
	mov	di,9000h
	repe	cmpsb
	jne	.bad
	clc
	jmp	.r
.bad:	stc
.r:	popad
	ret

; take a frame out of the ring to LIN, its length without the CRC to flen. Carry if there is none, or the header or
; the CRC is wrong.
fetch:	pushad
	rin	al,37h
	test	al,1
	jnz	.bad
	mov	bx,[cur]
	test	word [RING+bx],1	; ROK
	jz	.bad
	mov	cx,[RING+bx+2]
	cmp	cx,64
	jb	.bad
	cmp	cx,1518
	ja	.bad
	mov	ax,cx
	sub	ax,4
	mov	[flen],ax
	add	bx,4
	push	cx
	mov	di,LIN
	rin	eax,44h
	mov	ah,al
.c:	test	ah,80h			; WRAP: goes on after the end
	jnz	.n
	and	bx,1fffh
.n:	mov	al,[RING+bx]
	stosb
	inc	bx
	loop	.c
	pop	cx
	mov	si,LIN			; CRC of everything, with its own at the end
	mov	eax,-1
.x:	xor	al,[si]
	inc	si
	mov	dl,8
.y:	shr	eax,1
	jnc	.z
	xor	eax,0edb88320h
.z:	dec	dl
	jnz	.y
	loop	.x
	cmp	eax,0debb20e3h
	jne	.bad
	mov	ax,[cur]
	add	ax,[flen]
	add	ax,4+4+3
	and	ax,1ffch
	mov	[cur],ax
	sub	ax,16
	mov	cx,ax
	rout	38h,ax,cx
	popad
	clc
	ret
.bad:	popad
	stc
	ret

wrap:	call	initlb
	mov	bp,40
.l:	mov	bx,bp
	and	bx,3
	mov	cx,bp
	imul	cx,cx,35
	add	cx,64
	mov	di,mac
	call	sendchk
	jc	.r
	dec	bp
	jnz	.l
	clc
.r:	ret

; receive configuration eax, a frame to di: has to arrive (bl 1) or not (bl 0)
filter:	push	di
	call	initlb
	pop	di
	push	bx
	mov	bx,0
	mov	cx,100
	call	send
	call	settle
	pop	bx
	rin	al,37h
	and	al,1
	xor	al,1
	cmp	al,bl
	jmp	nz2c

; the bit of the multicast filter for mcast, as Linux and BSD drivers calculate it
hash:	mov	si,mcast
	mov	eax,-1
	mov	cx,6
.b:	mov	bl,[si]
	inc	si
	mov	dl,8
.i:	mov	ebp,eax
	shr	ebp,31
	movzx	edi,bl
	and	edi,1
	xor	ebp,edi
	shl	eax,1
	shr	bl,1
	test	ebp,ebp
	jz	.n
	xor	eax,4c11db7h
.n:	dec	dl
	jnz	.i
	loop	.b
	shr	eax,26
	bts	[mar],ax
	ret

; interrupt handler
hook:	cli
	mov	word [count],0
	movzx	bx,byte [irq]
	add	bx,8
	cmp	bl,16
	jb	.v
	add	bx,70h-16
.v:	shl	bx,2
	mov	[vec],bx
	push	es
	push	0
	pop	es
	mov	eax,[es:bx]
	mov	[old],eax
	mov	word [es:bx],handler
	mov	[es:bx+2],cs
	pop	es
	in	al,0a1h
	mov	ah,al
	in	al,21h
	mov	[mask],ax
	movzx	bx,byte [irq]
	btr	ax,bx
	btr	ax,2
	out	21h,al
	mov	al,ah
	out	0a1h,al
	sti
	ret
unhook:	cli
	mov	ax,[mask]
	out	21h,al
	mov	al,ah
	out	0a1h,al
	mov	bx,[vec]
	push	es
	push	0
	pop	es
	mov	eax,[old]
	mov	[es:bx],eax
	pop	es
	sti
	ret
handler:push	ax
	push	dx
	inc	word [cs:count]
	mov	dx,[cs:io]
	add	dx,3eh
	in	ax,dx
	out	dx,ax
	mov	al,20h
	cmp	byte [cs:irq],8
	jb	.m
	out	0a0h,al
.m:	out	20h,al
	pop	dx
	pop	ax
	iret

m_usage	db 'RTLTEST A|S|P|U|T|R|L, see rtl8139test.asm',13,10,'$'
m_nocard db 'no RTL8139',13,10,'$'
m_pass	db 'PASS',13,10,'$'
m_fail	db 'FAIL',13,10,'$'
m_ok	db 'ok    $'
m_bad	db 'WRONG $'
m_crlf	db 13,10,'$'
sizes	dw 60,101,777,1514
bcast	db 0ffh,0ffh,0ffh,0ffh,0ffh,0ffh
mcast	db 01h,00h,5eh,00h,00h,0fbh
other	db 02h,11h,22h,33h,44h,55h
failed	db 0
filled	db 0
	align 4
mar	dd 0,0
tcrval	dd 0
seg0	dd 0
old	dd 0
stat	dd 0
expect	dd 0
clocks	dd 0
mac	dw 0,0,0,0
io	dw 0
cur	dw 0
flen	dw 0
t0	dw 0
t1	dw 0
vec	dw 0
mask	dw 0
count	dw 0
irq	db 0
cmd	db 0
