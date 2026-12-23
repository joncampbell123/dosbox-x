; Lists the DOS device driver chain, and calls the drivers as DOS would: request header in ES:BX, far call
; to the strategy routine, far call to the interrupt routine.
; nasm -f bin -o DEVCHAIN.COM devchain.asm
; DEVCHAIN          list the chain, starting with the NUL device in the List of Lists
; DEVCHAIN T        test each character device in the chain
; DEVCHAIN W name   write a line of text to the device, through its driver
; DEVCHAIN R name   read characters from the device through its driver and print them as hex until ESC,
;                   using the non-destructive read to wait
; DEVCHAIN S name   print the input status (READY or BUSY) of the driver
; T, W, R: errorlevel 1 if something fails.
	cpu 8086
	org 100h

	mov	ah,52h
	int	21h
	add	bx,22h
	mov	[first],bx
	mov	[first+2],es
	mov	si,81h
.arg:	lodsb
	cmp	al,' '
	je	.arg
	cmp	al,9
	je	.arg
	and	al,0dfh
	cmp	al,'T'
	jne	.n1
	jmp	test_all
.n1:	mov	[mode],al
	cmp	al,'W'
	je	named
	cmp	al,'R'
	je	named
	cmp	al,'S'
	je	named

; ---- list
list:	les	bx,[first]
.next:	call	print_hdr
	mov	dx,crlf
	call	puts
	call	advance
	jnc	.next
	jmp	done

; ---- W, R, S
named:	push	cs
	pop	es
	mov	di,name
	mov	cx,8
.sp:	lodsb
	cmp	al,' '
	je	.sp
.cp:	cmp	al,' '
	jbe	.end
	cmp	al,'a'
	jb	.up
	cmp	al,'z'
	ja	.up
	sub	al,20h
.up:	stosb
	lodsb
	loop	.cp
.end:	les	bx,[first]
.find:	call	cmpname
	je	.found
	call	advance
	jnc	.find
	mov	dx,m_nf
	call	puts
	jmp	fail
.found:	mov	[dev],bx
	mov	[dev+2],es
	call	usable
	jnc	.ok
	mov	dx,m_noent
	call	puts
	jmp	fail
.ok:	cmp	byte [mode],'R'
	je	rd
	cmp	byte [mode],'S'
	je	st
	mov	word [r_count],line_len
	mov	word [r_buf],line
	mov	al,8
	call	request
	call	pstat
	test	word [r_stat],8000h
	jnz	.f
	cmp	word [r_count],line_len
	jne	.f
	jmp	done
.f:	jmp	fail

st:	mov	al,6
	call	request
	mov	dx,m_ready
	test	word [r_stat],200h
	jz	.p
	mov	dx,m_busy
.p:	call	puts
	jmp	done

rd:	mov	al,5			; non-destructive read
	call	request
	test	word [r_stat],8000h
	jnz	.f
	test	word [r_stat],200h
	jnz	rd
	mov	al,[r_media]
	mov	[peek],al
	mov	word [r_count],1
	mov	word [r_buf],buf
	mov	al,4
	call	request
	test	word [r_stat],8000h
	jnz	.f
	cmp	word [r_count],1
	jne	.f
	mov	al,[buf]
	cmp	al,[peek]
	jne	.f
	push	ax
	call	hex2
	mov	al,' '
	call	putc
	pop	ax
	cmp	al,1bh
	jne	rd
	mov	dx,crlf
	call	puts
	jmp	done
.f:	call	pstat
	jmp	fail

; ---- T
test_all:
	les	bx,[first]
	call	advance			; NUL is a part of the kernel, its entry points are not used
	jc	.none
.next:	mov	[dev],bx
	mov	[dev+2],es
	test	word [es:bx+4],8000h
	jnz	.chr
	jmp	.skip
.chr:	call	print_hdr
	call	usable
	jnc	.u
	mov	dx,m_noent
	jmp	.bad
.u:	mov	al,99			; no such command
	call	request
	mov	ax,[r_stat]
	and	ax,81ffh
	mov	dx,m_unk
	cmp	ax,8103h
	jne	.bad
	mov	al,10			; output status
	call	request
	mov	dx,m_ost
	test	word [r_stat],8000h
	jnz	.bad
	test	word [r_stat],100h
	jz	.bad
	mov	al,6			; input status
	call	request
	mov	dx,m_ist
	test	word [r_stat],100h
	jz	.bad
	call	open			; DOS has to know the device too
	mov	dx,m_open
	jc	.bad
	mov	dx,m_pass
	call	puts
	jmp	.skip
.bad:	call	puts
	mov	byte [rc],1
.skip:	les	bx,[dev]
	call	advance
	jnc	.next
.none:	mov	al,[rc]
	or	al,al
	jnz	fail
done:	mov	ax,4c00h
	int	21h
fail:	mov	dx,m_fail
	call	puts
	mov	ax,4c01h
	int	21h

; ---- subroutines

; ES:BX = header -> the next one, CF = end of the chain
advance:
	inc	word [links]
	cmp	word [links],200
	ja	.loop
	les	bx,[es:bx]
	cmp	bx,0ffffh
	je	.end
	clc
	ret
.loop:	mov	dx,m_loop
	call	puts
	jmp	fail
.end:	stc
	ret

; CF = the header has no entry points
usable:	mov	ax,[es:bx+6]
	mov	dx,[es:bx+8]
	cmp	ax,0ffffh
	je	.no
	cmp	dx,0ffffh
	je	.no
	or	ax,dx
	jz	.no
	clc
	ret
.no:	stc
	ret

cmpname:
	push	si
	push	di
	push	cx
	mov	si,name
	lea	di,[bx+10]
	mov	cx,8
	repe	cmpsb
	pop	cx
	pop	di
	pop	si
	ret

; open the device [dev] by its name, CF = failed
open:	push	ds
	push	es
	lds	si,[dev]
	add	si,10
	push	cs
	pop	es
	mov	di,fname
	mov	cx,8
.c:	lodsb
	cmp	al,' '
	je	.e
	stosb
	loop	.c
.e:	xor	al,al
	stosb
	push	cs
	pop	ds
	mov	dx,fname
	mov	ax,3d02h
	int	21h
	jc	.r
	mov	bx,ax
	mov	ax,4400h
	int	21h
	pushf
	push	dx
	mov	ah,3eh
	int	21h
	pop	dx
	popf
	jc	.r
	test	dl,80h
	jnz	.r			; CF is clear
	stc
.r:	pop	es
	pop	ds
	ret

; AL = command
request:
	mov	[r_cmd],al
	mov	word [r_stat],0
	mov	[r_buf+2],cs
	push	bp
	push	es
	mov	bx,55aah		; the driver has to preserve the registers
	mov	cx,1234h
	mov	dx,5678h
	mov	si,9abch
	mov	di,0def0h
	mov	bp,1357h
	push	cs
	pop	es
	push	bx
	mov	bx,req
	push	word [dev+2]
	pop	word [entry+2]
	push	ax
	push	es
	push	bx
	les	bx,[dev]
	mov	ax,[es:bx+6]
	mov	[entry],ax
	pop	bx
	pop	es
	pop	ax
	call	far [entry]
	push	ax
	push	es
	push	bx
	les	bx,[dev]
	mov	ax,[es:bx+8]
	mov	[entry],ax
	pop	bx
	pop	es
	pop	ax
	call	far [entry]
	cmp	bx,req
	pop	bx
	jne	.bad
	cmp	bx,55aah
	jne	.bad
	cmp	cx,1234h
	jne	.bad
	cmp	dx,5678h
	jne	.bad
	cmp	si,9abch
	jne	.bad
	cmp	di,0def0h
	jne	.bad
	cmp	bp,1357h
	jne	.bad
	pop	es
	pop	bp
	ret
.bad:	mov	dx,m_regs
	call	puts
	jmp	fail

pstat:	mov	dx,m_stat
	call	puts
	mov	ax,[r_stat]
	call	hex4
	mov	dx,m_cnt
	call	puts
	mov	ax,[r_count]
	call	hex4
	mov	dx,crlf
	jmp	puts

print_hdr:
	mov	ax,es
	call	hex4
	mov	al,':'
	call	putc
	mov	ax,bx
	call	hex4
	mov	si,4
.w:	mov	al,' '
	call	putc
	mov	ax,[es:bx+si]
	call	hex4
	inc	si
	inc	si
	cmp	si,10
	jb	.w
	mov	al,' '
	call	putc
	test	word [es:bx+4],8000h
	jnz	.chr
	mov	dx,m_block
	call	puts
	mov	al,[es:bx+10]
	jmp	hex2
.chr:	mov	al,[es:bx+si]
	cmp	al,' '
	jae	.p
	mov	al,'.'
.p:	call	putc
	inc	si
	cmp	si,18
	jb	.chr
	ret

hex4:	push	ax
	mov	al,ah
	call	hex2
	pop	ax
hex2:	push	ax
	shr	al,1
	shr	al,1
	shr	al,1
	shr	al,1
	call	.d
	pop	ax
.d:	and	al,0fh
	add	al,'0'
	cmp	al,'9'
	jbe	putc
	add	al,7
putc:	push	dx
	push	ax
	mov	dl,al
	mov	ah,2
	int	21h
	pop	ax
	pop	dx
	ret
puts:	push	ax
	mov	ah,9
	int	21h
	pop	ax
	ret

crlf	db 13,10,'$'
m_block	db 'block, units: $'
m_noent	db ' FAIL: no entry points',13,10,'$'
m_unk	db ' FAIL: unknown command not refused',13,10,'$'
m_ost	db ' FAIL: output status',13,10,'$'
m_ist	db ' FAIL: input status',13,10,'$'
m_open	db ' FAIL: DOS cannot open it',13,10,'$'
m_pass	db ' PASS',13,10,'$'
m_regs	db ' registers changed',13,10,'$'
m_nf	db 'not in the chain',13,10,'$'
m_loop	db 'the chain does not end',13,10,'$'
m_stat	db 'status $'
m_cnt	db ' count $'
m_ready	db 'READY',13,10,'$'
m_busy	db 'BUSY',13,10,'$'
m_fail	db 'FAIL',13,10,'$'
line	db 'written by the driver',13,10
line_len equ $-line
name	db '        '
rc	db 0
links	dw 0
req	db 22
	db 0
r_cmd	db 0
r_stat	dw 0
	times 8 db 0
r_media	db 0
r_buf	dw 0,0
r_count	dw 0
	dw 0

	section .bss
first	resw 2
dev	resw 2
entry	resw 2
mode	resb 1
peek	resb 1
buf	resb 16
fname	resb 16
