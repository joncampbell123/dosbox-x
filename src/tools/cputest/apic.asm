; The local APIC, its timer, and the I/O APIC (src/hardware/apic.cpp): registers and their bits, interprocessor interrupts to
; the CPU itself, priorities, errors, the PIT and the RTC through the I/O APIC, the 8259 through LINT0, the APIC base MSR.
; nasm -f bin -o APIC.COM apic.asm
; Plain DOS (real mode, no EMM386), cputype=opteron, or a later Intel CPU type with "enable apic=true".
; The handlers write the first digit of their vector (x1h) to a log: 6 to B. N is an NMI, E the error interrupt (C1h).
	cpu p4
	org 100h
	bits 16
LAPIC	equ 0fee00000h
IOA	equ 0fec00000h
%macro	rd 1				; EAX = register of the local APIC
	mov	eax,[fs:dword LAPIC+%1]
%endmacro
%macro	wr 2
	mov	dword [fs:dword LAPIC+%1],%2
%endmacro
%macro	say 1+				; a line with this text and what is in the log
	jmp	%%o
%%t:	db %1,'$'
%%o:	mov	dx,%%t
	call	flush
%endmacro
	mov	eax,1
	cpuid
	test	dh,2
	jnz	.yes
	mov	dx,m_no
	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h
.yes:	cli
	call	big
	push	0
	pop	es
	mov	si,vecs				; the handlers
.v:	lodsw
	or	ax,ax
	jz	.v1
	mov	bx,ax
	lodsw
	xchg	ax,[es:bx]
	mov	[si],ax
	mov	ax,cs
	xchg	ax,[es:bx+2]
	mov	[si+2],ax
	add	si,4
	jmp	.v
.v1:	in	al,21h
	mov	[imr],al
	in	al,0a1h
	mov	[imr+1],al
	mov	al,0ffh				; no interrupts from the 8259 pair
	out	21h,al
	out	0a1h,al
	sti

; --- registers: value, after all ones, after zeros were written
	say	'base'
	mov	ecx,1bh
	rdmsr
	and	eax,0fffff800h
	call	line2
	rd	30h
	and	eax,0f0h
	call	hex8
	call	crlf
	wr	0f0h,1ffh			; on
	mov	si,regs
.r:	lodsw
	or	ax,ax
	jz	.r1
	movzx	ebx,ax
	add	ebx,LAPIC
	mov	eax,ebx
	and	eax,0fffh
	call	hex8
	mov	ecx,[fs:ebx]
	mov	dword [fs:ebx],0ffffffffh
	cmp	bx,0f0h				; with the APIC on
	jne	.r2
	mov	dword [fs:ebx],0ffffdffh
.r2:	mov	eax,[fs:ebx]
	call	hex8
	mov	dword [fs:ebx],0
	mov	eax,[fs:ebx]
	call	hex8
	mov	[fs:ebx],ecx
	call	crlf
	jmp	.r
.r1:	wr	280h,0
	wr	280h,0
	; off: the local vector table gets masked and stays so
	wr	350h,700h
	wr	320h,61h
	wr	0f0h,0ffh
	rd	350h
	call	hex8
	wr	320h,71h
	rd	320h
	call	hex8
	wr	300h,40061h			; and this gets lost
	wr	0f0h,1ffh
	say	'off'
	wr	320h,10000h
	wr	350h,10700h

; --- interrupts to itself
	wr	300h,40061h
	say	'self'
	wr	300h,80071h
	say	'all'
	wr	300h,0c0081h
	say	'others'
	wr	310h,0
	wr	300h,00091h
	say	'physical 0'
	wr	310h,1000000h
	wr	300h,00091h
	say	'physical 1'
	wr	310h,0ff000000h
	wr	300h,000a1h
	say	'physical all'
	wr	0e0h,0ffffffffh
	wr	0d0h,4000000h
	wr	310h,6000000h
	wr	300h,08b1h
	say	'flat 4 of 6'
	wr	310h,3000000h
	wr	300h,08b1h
	say	'flat 4 of 3'
	wr	310h,4000000h
	wr	300h,09b1h
	say	'lowest priority'
	wr	0e0h,0fffffffh
	wr	0d0h,32000000h
	wr	310h,36000000h
	wr	300h,0861h
	say	'cluster 3'
	wr	310h,26000000h
	wr	300h,0861h
	say	'cluster 2'
	wr	0e0h,0ffffffffh
	wr	0d0h,0
	wr	300h,40400h
	say	'nmi'
	wr	310h,0
	wr	300h,8500h			; INIT deassert: nothing
	say	'deassert'

; --- order and priorities
	cli
	wr	300h,40081h
	wr	300h,400a1h
	wr	300h,40061h
	wr	300h,40091h
	wr	300h,40091h			; once more, it is one interrupt
	call	irr
	sti
	say	'order'
	mov	byte [nest],0a1h		; the handler of A1h sends 91h, B1h and A1h, with IF set, and then ends its own
	wr	300h,400a1h
	call	settle
	mov	byte [nest],0
	say	'nested'
	mov	eax,[ppr]
	call	hex8
	mov	eax,[isr]
	call	line2
	wr	80h,95h
	rd	0a0h
	call	hex8
	wr	300h,40071h
	wr	300h,40091h
	wr	300h,400a1h
	call	irr
	say	'TPR 95h'
	wr	80h,8fh
	say	'TPR 8Fh'
	wr	80h,70h
	say	'TPR 70h'
	wr	80h,6fh
	say	'TPR 6Fh'
	wr	80h,0
	wr	0b0h,0				; an EOI for nothing
	say	'EOI'

; --- errors
	wr	370h,0c1h
	wr	300h,40005h
	wr	280h,0
	rd	280h
	call	hex8
	wr	280h,0
	rd	280h
	call	hex8
	say	'vector 5'
	wr	370h,100c1h

; --- timer
	wr	3e0h,0bh			; divide by 1
	wr	320h,61h
	wr	380h,2000
	call	wait1
	rd	390h
	call	hex8
	say	'one-shot'
	wr	320h,10061h
	wr	380h,2000			; masked: no interrupt, now or later
	call	wait1
	wr	320h,61h
	call	wait1
	say	'masked'
	wr	3e0h,0				; divide by 2
	mov	byte [left],4
	wr	320h,20071h
	wr	380h,30000
.t:	cmp	byte [left],0
	jne	.t
	wr	380h,0
	mov	byte [left],0
	say	'periodic'
	wr	320h,10000h
	mov	bx,rates			; the count runs down as fast as the divider says, compared with divide by 1
	mov	al,0bh
	call	rate
	mov	[base],eax
.d:	mov	al,[bx]
	cmp	al,0ffh
	je	.d1
	call	rate
	mov	ecx,eax
	shr	ecx,1
	mov	eax,[base]
	add	eax,ecx
	xor	edx,edx
	shl	ecx,1
	inc	ecx
	div	ecx
	shl	eax,2				; the nearest power of two
	xor	edx,edx
	mov	ecx,3
	div	ecx
	bsr	ecx,eax
	xor	eax,eax
	bts	eax,ecx
	call	hex8
	inc	bx
	jmp	.d
.d1:	call	crlf

; --- I/O APIC
	xor	bl,bl
	call	iord
	and	eax,0
	mov	bl,1
	call	iord
	and	eax,0ffff00h
	call	hex8
	mov	bl,3fh				; pin 23
	mov	eax,-1
	call	iowr
	call	iord
	and	eax,0ff000000h
	call	hex8
	mov	bl,3eh
	call	iowr
	call	iord
	call	hex8
	mov	eax,10000h
	call	iowr
	call	iord
	call	line2
	; the PIT, IRQ 0, is on pin 2
	mov	bl,15h
	xor	eax,eax
	call	iowr
	dec	bl
	mov	byte [left],3
	mov	eax,91h
	call	iowr
.p:	cmp	byte [left],0
	jne	.p
	cli
	mov	eax,10091h
	call	iowr
	sti
	nop
	mov	word [log],log+2
	say	'PIT'
	; the RTC, IRQ 8, as level triggered: it comes again until register C is read
	mov	al,0ch
	call	cmos
	mov	bl,21h
	xor	eax,eax
	call	iowr
	mov	byte [level],3
	dec	bl
	mov	eax,80a1h
	call	iowr
	mov	al,0bh
	call	cmos
	mov	[regb],al
	or	al,40h				; periodic interrupt
	call	cmosw
.l:	cmp	byte [level],0
	jne	.l
	mov	bl,20h
	mov	eax,100a1h
	call	iowr
	mov	al,0ch
	call	cmos
	mov	eax,[rte]
	call	hex8
	call	iord
	call	hex8
	mov	eax,[tmr]
	call	hex8
	say	'RTC, level'
	; the 8259 pair through LINT0
	in	al,21h
	mov	al,0feh
	out	21h,al
	call	ticks
	say	'8259 off'
	wr	350h,700h
	call	ticks
	say	'8259 through LINT0'

; --- the base MSR
	mov	word [es:13*4],gp
	mov	ecx,1bh
	mov	eax,0fee00d00h			; reserved bit
	mov	edx,0
	call	wrm
	mov	eax,0fee00900h
	mov	edx,10000h
	call	wrm
	mov	eax,0fee10900h			; somewhere else
	mov	edx,0
	call	wrm
	mov	eax,[fs:dword LAPIC+10000h+0f0h]
	call	hex8
	rdmsr
	and	eax,0fffff800h
	call	hex8
	mov	eax,0fee00000h			; off
	mov	edx,0
	call	wrm
	mov	eax,1
	cpuid
	shr	edx,9
	and	edx,1
	mov	eax,edx
	call	hex8
	call	ticks
	say	'disabled'
	mov	ecx,1bh
	mov	eax,0fee00900h
	mov	edx,0
	call	wrm
	rd	0f0h
	call	hex8
	rd	350h
	call	line2

; --- as it was
	cli
	wr	0f0h,10fh
	wr	350h,700h
	wr	360h,400h
	mov	si,vecs
.w:	lodsw
	or	ax,ax
	jz	.w1
	mov	bx,ax
	lodsw
	lodsw
	mov	[es:bx],ax
	lodsw
	mov	[es:bx+2],ax
	jmp	.w
.w1:	mov	al,0bh
	call	cmos
	mov	al,[regb]
	call	cmosw
	mov	al,[imr]
	out	21h,al
	mov	al,[imr+1]
	out	0a1h,al
	sti
	mov	ax,4c00h
	int	21h

; the count that the timer goes down by while the PIT counts 2000, with the divider AL
rate:	movzx	eax,al
	wr	3e0h,eax
	cli
	call	pit
	mov	bp,ax
	wr	380h,0ffffffffh
.1:	call	pit
	mov	dx,bp
	sub	dx,ax
	cmp	dx,2000
	jb	.1
	rd	390h
	wr	380h,0
	sti
	not	eax
	ret
pit:	mov	al,0
	out	43h,al
	in	al,40h
	mov	ah,al
	in	al,40h
	xchg	al,ah
	ret
; 2 to 4 ms, by the PIT
wait1:	push	bp
	call	pit
	mov	bp,ax
.1:	call	pit
	mov	dx,bp
	sub	dx,ax
	cmp	dx,5000
	jb	.1
	pop	bp
	ret
; does the BIOS timer count? 1 or 0
ticks:	mov	ecx,[es:46ch]
	mov	dx,60				; at least 120 ms
.1:	push	dx
	call	wait1
	pop	dx
	dec	dx
	jnz	.1
	xor	eax,eax
	cmp	ecx,[es:46ch]
	setne	al
	call	hex8
	ret

; WRMSR: '-' or 'G' for #GP
wrm:	mov	word [cont],.1
	mov	byte [exc],'-'
	wrmsr
.1:	mov	al,[exc]
	call	putc
	mov	al,' '
	jmp	putc
gp:	mov	byte [cs:exc],'G'
	push	bp
	mov	bp,sp
	push	word [cs:cont]
	pop	word [bp+2]
	pop	bp
	iret

cmos:	cli
	out	70h,al
	in	al,71h
	sti
	ret
cmosw:	cli
	mov	ah,al
	mov	al,0bh
	out	70h,al
	mov	al,ah
	out	71h,al
	sti
	ret

iord:	mov	[fs:dword IOA],bl
	mov	eax,[fs:dword IOA+10h]
	ret
iowr:	mov	[fs:dword IOA],bl
	mov	[fs:dword IOA+10h],eax
	ret

; the interrupt requests, vectors 60h-BFh
irr:	rd	230h
	mov	ebx,eax
	rd	240h
	mov	ecx,eax
	rd	250h
	xchg	eax,ebx				; read before the first INT 21h, which sets IF
	call	hex8
	mov	eax,ecx
	call	hex8
	mov	eax,ebx
	jmp	hex8

; time for an interrupt that is on its way
settle:	push	cx
	mov	cx,50
.1:	in	al,61h
	loop	.1
	pop	cx
	ret

%macro	handler 2
h%1:	push	eax
	mov	al,%2
	call	tolog
	mov	al,%1h
	jmp	handle
%endmacro
	handler	61,'6'
	handler	71,'7'
	handler	81,'8'
	handler	91,'9'
	handler	0a1,'A'
	handler	0b1,'B'
	handler	0c1,'E'
handle:	cmp	[cs:nest],al
	jne	.1
	mov	byte [cs:nest],0
	wr	300h,40091h
	wr	300h,400b1h
	wr	300h,400a1h
	sti
	call	settle
	rd	0a0h
	mov	[cs:ppr],eax
	rd	150h
	mov	[cs:isr],eax
	mov	al,'<'
	call	tolog
	wr	0b0h,0				; now the other A1h
	call	settle
	mov	al,'>'
	call	tolog
	pop	eax
	iret
.1:	cmp	byte [cs:level],0
	je	.3
	push	ebx
	mov	bl,20h
	call	iord
	mov	[cs:rte],eax
	rd	1d0h
	mov	[cs:tmr],eax
	pop	ebx
	dec	byte [cs:level]
	jnz	.2
	push	ebx				; that is all: with the next tick of the RTC it would come for ever
	mov	bl,20h
	mov	eax,100a1h
	call	iowr
	pop	ebx
	mov	al,0ch
	out	70h,al
	in	al,71h
	jmp	.2
.3:	cmp	byte [cs:left],0
	je	.2
	dec	byte [cs:left]
	jnz	.2
	cmp	dword [fs:dword LAPIC+380h],0
	je	.2
	wr	380h,0
.2:	wr	0b0h,0
	pop	eax
	iret
nmi:	push	eax
	mov	al,'N'
	call	tolog
	pop	eax
	iret
tolog:	push	bx
	mov	bx,[cs:log]
	cmp	bx,log+30
	jae	.1
	mov	[cs:bx],al
	inc	word [cs:log]
.1:	pop	bx
	ret

; prints the log and the text in DX
flush:	push	dx
	mov	cx,400				; the interrupts that are on their way
.w:	in	al,61h
	loop	.w
	cli
	mov	si,log+2
.1:	cmp	si,[log]
	jae	.2
	lodsb
	call	putc
	jmp	.1
.2:	mov	word [log],log+2
	sti
	mov	al,' '
	call	putc
	pop	dx
	mov	ah,9
	int	21h
crlf:	mov	al,13
	call	putc
	mov	al,10
putc:	pusha
	push	es
	mov	dl,al
	mov	ah,2
	int	21h
	pop	es
	popa
	ret
line2:	call	hex8
	jmp	crlf
hex8:	push	ecx
	push	eax
	mov	cx,8
.1:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	call	putc
	pop	eax
	loop	.1
	mov	al,' '
	call	putc
	pop	eax
	pop	ecx
	ret

; FS with a limit of 4 GB in real mode
big:	mov	[.s],cs
	xor	eax,eax
	mov	ax,cs
	shl	eax,4
	add	eax,gdt
	mov	[gdtr+2],eax
	lgdt	[gdtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	.1
.1:	mov	bx,8
	mov	fs,bx
	and	al,0feh
	mov	cr0,eax
	db 0eah
	dw .2
.s:	dw 0
.2:	xor	bx,bx
	mov	fs,bx
	ret

	align 8
gdt:	dq 0,008f92000000ffffh
gdtr:	dw 15
	dd 0
vecs:	dw 61h*4,h61,0,0, 71h*4,h71,0,0, 81h*4,h81,0,0, 91h*4,h91,0,0, 0a1h*4,h0a1,0,0, 0b1h*4,h0b1,0,0, 0c1h*4,h0c1,0,0
	dw 2*4,nmi,0,0, 13*4,gp,0,0, 0
regs:	dw 80h,0d0h,0e0h,310h,350h,360h,370h,3e0h,0
rates:	db 0bh,0,1,2,3,8,9,0ah,0ffh
m_no:	db 'no local APIC',13,10,'$'
exc:	db 0
cont:	dw 0
nest:	db 0
left:	db 0
level:	db 0
regb:	db 0
imr:	dw 0
	align 4
base:	dd 0
ppr:	dd 0
isr:	dd 0
tmr:	dd 0
rte:	dd 0
log:	dw log+2
	times 32 db 0
