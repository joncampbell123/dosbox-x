; Task switches to a TSS with an invalid LDT, CS, SS or data segment selector. The fault is raised in the new
; task, before its first instruction. Each line: the field and its value, the exception ('-' none, 'T' #TS,
; 'N' #NP, 'S' #SS, 'G' #GP, 'D' #DF), its error code, the saved CS and EIP ('=' is the start of the new task),
; then the task register, the LDT register and CR0.TS in the handler.
; The last line is a #TS handler that is a task itself (task gate): it corrects the TSS and returns to the task.
; The expected results are those of the Intel and AMD manuals. Not for core=kvm: KVM emulates task switches in
; software, raises #GP instead, and stays in a loop if a CALL causes the switch.
; nasm -f bin -o TSFAULT.COM tsfault.asm
; Plain DOS (real mode, no EMM386), 386 or later.
	cpu 386
	org 100h
	bits 16
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	mov	[realcs],ax
	shl	eax,4
	mov	si,gdt+8		; add the base of the program to all descriptors
	mov	cx,(gdtend-gdt)/8-1
.b:	mov	edx,eax
	add	dx,[si+2]
	jnc	.c
	add	edx,10000h
.c:	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
	add	si,8
	loop	.b
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	add	eax,idt
	mov	[idtr+2],eax
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm32

	bits 32
pm32:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esi,cases
	mov	edi,res
next:	mov	ax,10h			; also from the other task: back to the first one without a switch
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	xor	eax,eax
	mov	fs,ax
	mov	gs,ax
	push	dword 2
	popfd
	clts
	mov	byte [gdt+38h+5],89h
	mov	byte [gdt+48h+5],89h
	mov	ax,38h
	ltr	ax
	mov	ax,58h
	lldt	ax
	cmp	word [esi],-1
	je	near last
	call	settss
	movzx	eax,word [esi]
	mov	bx,[esi+2]
	mov	[tss2+eax],bx
	mov	dword [edi],'-'
	mov	al,[esi+4]
	add	esi,16
	mov	[tss2+40h],esi
	mov	[tss2+44h],edi
	cmp	al,1
	je	.call
	cmp	al,2
	je	.int
	cmp	al,3
	je	.ud
	cmp	al,4
	je	.vm
	cmp	al,5
	je	.cs
	jmp	48h:0
.cs:	mov	word [tss2+4ch],0ch	; CS from the LDT as well
	jmp	48h:0
.vm:	mov	dword [tss2+24h],23002h
	mov	ax,[realcs]
	mov	[tss2+4ch],ax
	mov	[tss2+50h],ax
	jmp	48h:0
.call:	call	48h:0
.int:	int	32h
.ud:	mov	word [idt+6*8+2],48h	; #UD through a task gate: an exception, so EXT is set
	mov	word [idt+6*8+4],8500h
	db	0fh,0bh

; the TSS of the new task, all valid
settss:	push	edi
	mov	edi,tss2
	mov	ecx,26
	xor	eax,eax
	cld
	rep	stosd
	pop	edi
	mov	dword [tss2+4],stack2
	mov	dword [tss2+8],10h
	mov	dword [tss2+20h],task
	mov	dword [tss2+24h],2
	mov	dword [tss2+38h],stack2-64
	mov	eax,10h
	mov	[tss2+48h],eax
	mov	[tss2+50h],eax
	mov	[tss2+54h],eax
	mov	dword [tss2+4ch],8
	mov	dword [tss2+60h],58h
	mov	dword [tss2+64h],680000h
	ret

; the new task
task:	str	[edi+12]
	sldt	[edi+14]
	mov	eax,cr0
	shr	eax,3
	and	al,1
	mov	[edi+16],al
	add	edi,20
	jmp	near next

%macro H 2
%1:	push	byte %2
	jmp	short hand
%endmacro
	H	ts,'T'
	H	np,'N'
	H	ssf,'S'
	H	gp,'G'
	H	df,'D'
hand:	mov	ax,10h
	mov	ds,ax
	mov	ebp,esp			; letter, error code, EIP, CS; the base of the stack is the same
	mov	ss,ax
	mov	eax,[ebp]
	mov	[edi],al
	mov	eax,[ebp+4]
	mov	[edi+4],ax
	mov	eax,[ebp+12]
	cmp	ax,[realcs]		; depends on where DOS loads the program
	jne	.cs
	mov	ax,0ffffh
.cs:	mov	[edi+6],ax
	mov	byte [edi+1],'='
	cmp	dword [ebp+8],task
	je	.eq
	mov	byte [edi+1],'?'
.eq:	str	[edi+12]
	sldt	[edi+14]
	mov	eax,cr0
	shr	eax,3
	and	al,1
	mov	[edi+16],al
	add	edi,20
	jmp	near next

; #TS through a task gate, the handler makes the LDT of the task valid and returns to it
last:	cmp	word [res+12],48h
	jne	near .end
	mov	word [idt+10*8+2],40h
	mov	word [idt+10*8+4],8500h
	mov	byte [gdt+40h+5],89h
	call	settss
	mov	dword [tss2+20h],task2
	mov	dword [tss2+60h],60h	; not present
	mov	dword [tss3+20h],tstask
	mov	dword [tss3+24h],2
	mov	dword [tss3+38h],stack2-256
	mov	eax,10h
	mov	[tss3+48h],eax
	mov	[tss3+50h],eax
	mov	[tss3+54h],eax
	mov	dword [tss3+4ch],8
	mov	dword [tss3+64h],680000h
	call	48h:0
	mov	al,'r'
	call	put
.end:	jmp	18h:rm16
task2:	mov	al,'t'			; runs after the correction
	call	put
	sldt	ax
	mov	[lgood+8],ax
	iretd				; to the first task
tstask:	pop	eax			; error code
	mov	[lgood+4],ax
	mov	al,'h'
	call	put
	mov	ax,[tss3]		; the task it came from
	mov	[lgood+6],ax
	mov	dword [tss2+60h],58h
	iretd
put:	push	ebx
	mov	ebx,[putp]
	mov	[ebx],al
	inc	dword [putp]
	pop	ebx
	ret

	bits 16
rm16:	mov	ax,30h			; real mode limits
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	fs,ax
	mov	gs,ax
	mov	eax,cr0
	and	al,0f6h
	mov	cr0,eax
	db	0eah
	dw	real
retcs:	dw	0
real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	lidt	[rmidt]
	mov	ss,[oldss]
	mov	sp,[oldsp]
	sti
	mov	si,cases
	mov	di,res
.l:	cmp	word [si],-1
	je	.end
	lea	bx,[si+6]
	mov	cx,10
	call	text
	mov	ax,[si+2]
	call	hex4
	mov	dl,[di]
	call	chr
	mov	dl,' '
	call	chr
	mov	ax,[di+4]
	call	hex4
	mov	ax,[di+6]
	call	hex4
	mov	dl,[di+1]
	call	chr
	mov	dl,' '
	call	chr
	mov	ax,[di+12]
	call	hex4
	mov	ax,[di+14]
	call	hex4
	mov	dl,[di+16]
	add	dl,'0'
	call	chr
	call	nl
	add	si,16
	add	di,20
	jmp	.l
.end:	mov	bx,mlast
	mov	cx,14
	call	text
	mov	bx,lgood
	mov	cx,4
	call	text
	mov	dl,' '
	call	chr
	mov	ax,[lgood+4]
	call	hex4
	mov	ax,[lgood+6]
	call	hex4
	mov	ax,[lgood+8]
	call	hex4
	call	nl
	mov	ax,4c00h
	int	21h

text:	mov	dl,[bx]
	inc	bx
	call	chr
	loop	text
	ret
nl:	mov	dl,13
	call	chr
	mov	dl,10
	jmp	short chr
hex4:	mov	cx,4
	call	hex
	mov	dl,' '
chr:	push	ax
	mov	ah,2
	int	21h
	pop	ax
	ret
hex:	rol	ax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	call	chr
	pop	ax
	loop	hex
	ret

mlast:	db	'handler task: '
lgood:	db	'----'			; "htr"
	dw	0,0,0
	align 4
putp:	dd	lgood
%macro C 4				; offset in the TSS, value, how, name
%%a:	dw	%1,%2
	db	%3,0,%4
	times 16-($-%%a) db ' '
%endmacro
cases:	C	60h,58h,0,'valid'
	C	60h,0,0,'LDT null'
	C	60h,10h,0,'LDT data'
	C	60h,5ch,0,'LDT in LDT'
	C	60h,0c8h,0,'LDT limit'
	C	60h,60h,0,'LDT np'
	C	60h,63h,0,'LDT np'
	C	60h,60h,1,'LDT call'
	C	60h,60h,2,'LDT int'
	C	60h,60h,4,'LDT v86'
	C	60h,60h,5,'LDT and CS'
	C	60h,60h,3,'LDT #UD'
	C	4ch,0,0,'CS null'
	C	4ch,0c8h,0,'CS limit'
	C	4ch,10h,0,'CS data'
	C	4ch,20h,0,'CS DPL 3'
	C	4ch,28h,0,'CS np'
	C	4ch,58h,0,'CS system'
	C	4ch,0ch,0,'CS in LDT'
	C	50h,0,0,'SS null'
	C	50h,8,0,'SS code'
	C	50h,0c8h,0,'SS limit'
	C	50h,68h,0,'SS DPL 3'
	C	50h,13h,0,'SS RPL 3'
	C	50h,78h,0,'SS r/o'
	C	50h,70h,0,'SS np'
	C	48h,0c8h,0,'ES limit'
	C	48h,80h,0,'ES x only'
	C	48h,70h,0,'ES np'
	C	54h,70h,0,'DS np'
	C	58h,73h,0,'FS RPL 3'
	C	5ch,38h,0,'GS system'
	C	5ch,0,0,'GS null'
	dw	-1
	align 8
gdt:	dq	0
	dq	00409b000000ffffh	; 08 32-bit code
	dq	00c093000000ffffh	; 10 data
	dq	00009b000000ffffh	; 18 16-bit code
	dq	0040fb000000ffffh	; 20 code, DPL 3
	dq	00401b000000ffffh	; 28 code, not present
	dq	000093000000ffffh	; 30 data, 16-bit
	dw	67h,tss,8900h,0		; 38 the first task
	dw	67h,tss3,8900h,0	; 40 the #TS handler
	dw	67h,tss2,8900h,0	; 48 the other task
	dq	004093000000ffffh	; 50
	dw	7fh,gdt,8200h,0		; 58 LDT, the same table as the GDT
	dw	7fh,gdt,0200h,0		; 60 LDT, not present
	dq	0040f3000000ffffh	; 68 data, DPL 3
	dq	004013000000ffffh	; 70 data, not present
	dq	004091000000ffffh	; 78 data, read-only
	dq	004099000000ffffh	; 80 code, execute only
gdtend:
gdtr:	dw	$-gdt-1
	dd	0
	align 8
idt:	times 8 dq 0
	dw	df,8,8e00h,0
	dq	0
	dw	ts,8,8e00h,0
	dw	np,8,8e00h,0
	dw	ssf,8,8e00h,0
	dw	gp,8,8e00h,0
	times 36 dq 0
	dw	0,48h,8500h,0		; 32h task gate
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
realcs:	dw	0
	align 4
tss:	dd	0,stack0,10h
	times 22 dd 0
	dd	680000h
tss2:	times 26 dd 0
tss3:	times 26 dd 0
	times 128 dd 0
stack0:	times 256 dd 0
stack2:
res:	times 40*20 db 0
