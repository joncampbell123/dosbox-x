; pcistate.asm - guest side of pcistate.py: sets PCI configuration registers and the time stamp
; counter, then reads them back all the time.  nasm -f bin -o PCISTATE.COM pcistate.asm
	cpu 586
	org 100h

start:	cli
	mov	eax,000100000h		; time stamp counter = 100000_00000000h
	xchg	eax,edx
	xor	eax,eax
	mov	ecx,10h
	wrmsr

	mov	dx,4d0h			; edge/level control registers: IRQ 5, 10 and 11 level
	mov	al,20h
	out	dx,al
	inc	dx
	mov	al,0ch
	out	dx,al

	cmp	byte [80h],0		; any argument: draw in planar VGA memory all the time
	je	.nodraw
	mov	ax,0dh
	int	10h
	mov	byte [draw],1
.nodraw:

	; bus 0: function 0 of each device
	xor	bx,bx			; device
.scan:	mov	al,0
	call	rd
	cmp	eax,71108086h		; PIIX4 PCI to ISA bridge
	je	.isa
	cmp	eax,70008086h		; PIIX3
	je	.isa
	cmp	ax,5333h		; S3
	je	.vga
	cmp	ax,121ah		; 3dfx
	je	.sst
.next:	inc	bx
	cmp	bx,32
	jb	.scan
	jmp	.run
.isa:	mov	si,isa
	mov	cx,0a060h		; PIRQ route control
	mov	edx,0a0b0980h
	jmp	.set
.vga:	mov	si,vga
	mov	cx,10h			; BAR 0
	mov	edx,0e8000000h
	jmp	.set
.sst:	mov	si,sst
	mov	cx,10h
	mov	edx,0c5000000h
.set:	mov	[si],bx			; device, register
	mov	[si+2],cl
	mov	al,cl
	call	addr
	mov	eax,edx
	mov	dx,0cfch
	out	dx,eax
	jmp	.next

.run:	sti
.loop:	mov	si,isa			; read the registers back
	mov	cx,3
.dev:	cmp	word [si],0ffffh
	je	.skip
	mov	bx,[si]
	mov	al,[si+2]
	call	rd
	mov	[si+4],eax
.skip:	add	si,8
	loop	.dev

	mov	dx,4d0h
	in	al,dx
	mov	[elcr],al
	inc	dx
	in	al,dx
	mov	[elcr+1],al

	mov	eax,80003a5ch		; an address register value to be found again
	mov	dx,0cf8h
	out	dx,eax
	cmp	byte [draw],0
	je	.halt
	mov	ax,0a000h
	mov	es,ax
	xor	di,di
	mov	cx,8000
.dot:	mov	al,[es:di]
	stosb
	loop	.dot
	jmp	.drawn
.halt:	hlt
.drawn:
	mov	dx,0cf8h
	in	eax,dx
	cmp	eax,80003a5ch
	je	.adrok
	inc	dword [badadr]
.adrok:
	rdtsc
	cmp	edx,[tsc+4]		; it must never go back
	ja	.fwd
	jb	.back
	cmp	eax,[tsc]
	jae	.fwd
.back:	inc	dword [back]
.fwd:	mov	[tsc],eax
	mov	[tsc+4],edx
	inc	dword [loops]
	jmp	.loop

; address register: device BX, register AL
addr:	push	edx
	push	ebx
	movzx	eax,al
	movzx	ebx,bx
	shl	ebx,11
	or	eax,ebx
	or	eax,80000000h
	mov	dx,0cf8h
	out	dx,eax
	pop	ebx
	pop	edx
	ret
rd:	call	addr
	push	dx
	mov	dx,0cfch
	in	eax,dx
	pop	dx
	ret

draw:	db	0

	align	16
; what pcistate.py looks for in the memory
	db	'PCISTATE','RESULTS:'
tsc:	dd	0,0
back:	dd	0
badadr:	dd	0
loops:	dd	0
isa:	dw	0ffffh,0
	dd	0
vga:	dw	0ffffh,0
	dd	0
sst:	dw	0ffffh,0
	dd	0
elcr:	dd	0
