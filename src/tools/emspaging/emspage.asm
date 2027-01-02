; EMSPAGE: the EMS page frame after protected mode with paging.
;
; Without virtual 8086 mode (ems=true) the pages in the EMS frame are there as long as paging is off. A DOS
; extender turns paging on, calls the BIOS or DOS, turns it off and goes back to real mode, where the program
; uses the frame again. Each step prints the first word of two pages in the frame, then OK or FAILED.
;
; nasm -f bin -o EMSPAGE.COM emspage.asm

	org	100h
	cpu	386

CB_CALL	equ	1		; call INT 12h's handler while paging is on
WRITE	equ	2		; in real mode: write other values
PORTS	equ	4		; read a port while paging is on
IDLE	equ	8		; no exit for some milliseconds while paging is on

	mov	sp,0F000h
	smsw	ax
	mov	dx,m_v86
	test	al,1
	jnz	quit
	mov	ah,41h		; page frame
	int	67h
	mov	dx,m_noems
	or	ah,ah
	jnz	quit
	mov	[frame],bx
	mov	ax,4300h	; two pages
	mov	bx,2
	int	67h
	mov	[handle],dx
	mov	dx,m_noems
	or	ah,ah
	jnz	quit
	mov	ax,4400h
	xor	bx,bx
	mov	dx,[handle]
	int	67h
	mov	dx,m_nomap
	or	ah,ah
	jnz	quit
	mov	ax,4401h
	mov	bx,1
	mov	dx,[handle]
	int	67h
	mov	dx,m_nomap
	or	ah,ah
	jnz	quit
	mov	es,[frame]
	mov	word [es:0],1234h
	mov	word [es:4000h],5678h

; page directory and one page table: 4MB as they are
	mov	ax,cs
	add	ax,2000h+0FFh
	and	ax,0FF00h
	mov	es,ax
	movzx	eax,ax
	shl	eax,4
	mov	[pagedir],eax
	xor	di,di
	cld
	add	eax,1007h
	stosd
	mov	cx,1023
	xor	eax,eax
	rep	stosd
	mov	eax,7
	mov	cx,1024
.table:	stosd
	add	eax,1000h
	loop	.table

; descriptors
	mov	ax,cs
	movzx	eax,ax
	shl	eax,4
	mov	ebx,eax
	mov	[g_code+2],ax
	mov	[g_data+2],ax
	shr	eax,16
	mov	[g_code+4],al
	mov	[g_data+4],al
	add	ebx,gdt
	mov	[gdtr+2],ebx
	xor	ax,ax
	mov	es,ax
	les	bx,[es:12h*4]
	mov	[callback],bx
	mov	ax,es
	movzx	eax,ax
	shl	eax,4
	mov	[g_bios+2],ax
	shr	eax,16
	mov	[g_bios+4],al
	mov	[trip.back+3],cs

	mov	si,steps
.step:	lodsb
	cmp	al,0FFh
	je	.done
	mov	[what],al
	lodsw
	mov	dx,ax
	push	si
	mov	ah,9
	int	21h
	call	trip
	mov	bx,[got]
	call	hex
	mov	bx,[got+2]
	call	hex
	mov	ax,[got]
	mov	bx,[got+2]
	mov	dx,m_ok
	cmp	ax,[want]
	jne	.bad
	cmp	bx,[want+2]
	je	.good
.bad:	mov	dx,m_failed
	mov	byte [result],1
.good:	mov	ah,9
	int	21h
	test	byte [what],WRITE
	jz	.next
	mov	word [want],0ABCDh
	mov	word [want+2],0EF01h
.next:	pop	si
	jmp	.step

.done:	mov	ah,45h
	mov	dx,[handle]
	int	67h
	mov	ah,4Ch
	mov	al,[result]
	int	21h

quit:	mov	ah,9
	int	21h
	mov	ax,4C02h
	int	21h

; to protected mode with paging, what [what] says, back to real mode, and look at the frame
trip:	push	0
	popf			; NT too, for the IRET of the handler
	in	al,21h
	mov	[mask],al
	mov	al,0FFh
	out	21h,al
	mov	eax,[pagedir]
	mov	cr3,eax
	lgdt	[gdtr]
	mov	eax,cr0
	or	eax,80000001h
	mov	cr0,eax
	jmp	8:.pm
.pm:	mov	ax,16
	mov	ds,ax
	mov	ss,ax
	test	byte [what],CB_CALL
	jz	.nocall
	pushf
	call	far [callback]
	cli
.nocall:
	test	byte [what],PORTS
	jz	.noports
	mov	dx,3DAh
	mov	cx,1000
.port:	in	al,dx
	loop	.port
.noports:
	test	byte [what],IDLE
	jz	.noidle
	mov	ecx,400000
.idle:	dec	ecx
	jnz	.idle
.noidle:
	mov	eax,cr0
	and	eax,7FFFFFFEh
	mov	cr0,eax
.back:	jmp	0:.rm
.rm:	mov	ax,cs
	mov	ds,ax
	mov	ss,ax
	mov	es,[frame]
	test	byte [what],WRITE	; the write comes first: it must not get lost
	jz	.read
	mov	word [es:0],0ABCDh
	mov	word [es:4000h],0EF01h
	mov	word [want],0ABCDh
	mov	word [want+2],0EF01h
.read:	mov	ax,[es:0]
	mov	[got],ax
	mov	ax,[es:4000h]
	mov	[got+2],ax
	mov	al,[mask]
	out	21h,al
	sti
	ret

hex:	mov	cx,4
.digit:	rol	bx,4
	mov	dl,bl
	and	dl,15
	add	dl,'0'
	cmp	dl,'9'
	jbe	.out
	add	dl,7
.out:	mov	ah,2
	int	21h
	loop	.digit
	mov	dl,' '
	int	21h
	ret

steps	db	0
	dw	m_1
	db	CB_CALL
	dw	m_2
	db	PORTS
	dw	m_3
	db	IDLE
	dw	m_4
	db	CB_CALL|WRITE
	dw	m_5
	db	0
	dw	m_6
	db	0FFh
m_1	db	'paging on, off              $'
m_2	db	'paging on, BIOS call, off   $'
m_3	db	'paging on, port reads, off  $'
m_4	db	'paging on, a while, off     $'
m_5	db	'as with the call, write     $'
m_6	db	'paging on, off again        $'
m_ok	db	'OK',13,10,'$'
m_failed db	'FAILED',13,10,'$'
m_noems	db	'No EMS',13,10,'$'
m_nomap	db	'Cannot map the EMS pages',13,10,'$'
m_v86	db	'Not in virtual 8086 mode',13,10,'$'
want	dw	1234h,5678h
got	dw	0,0
frame	dw	0
handle	dw	0
pagedir	dd	0
callback dw	0,24
mask	db	0
what	db	0
result	db	0
	align	8
gdt	dq	0
g_code	dw	0FFFFh,0,9A00h,0
g_data	dw	0FFFFh,0,9200h,0
g_bios	dw	0FFFFh,0,9A00h,0
gdtr	dw	31
	dd	0
