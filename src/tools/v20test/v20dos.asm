; NEC V20 under DOS: the 8080 mode with what the stand-alone tests do not have: BRKEM, CALLN to DOS,
; timer interrupts while 8080 code runs, RETEM, the mode flag, single step. One line per test, "ok" or
; what came instead.
	org 100h
	cpu 186
%macro PRINT 1
	mov	dx,%1
	mov	ah,9
	int	21h
%endmacro
%macro CHECK 2			; ZF set if ok, name
	mov	dx,%%n
	call	result
	jmp	%%e
%%n:	db	%2,'$'
%%e:
%endmacro
	cld
	; is it a V20? AAD with an operand other than 10 multiplies by 10 all the same
	mov	ax,0102h
	db	0D5h,16
	cmp	al,12
	CHECK	x,"AAD 16 is AAD 10: "
	mov	ax,5555h
	mov	cl,33			; the count is not masked
	shl	ax,cl
	test	ax,ax
	CHECK	x,"SHL by 33:        "
	pushf
	pop	ax
	and	ah,0F0h
	cmp	ah,0F0h
	CHECK	x,"flags 12-15 set:  "

	; vectors: 60h the 8080 code, 61h a native routine for CALLN
	xor	ax,ax
	mov	es,ax
	mov	word [es:60h*4],code80
	mov	[es:60h*4+2],cs
	mov	word [es:61h*4],native
	mov	[es:61h*4+2],cs
	mov	word [es:62h*4],hook
	mov	[es:62h*4+2],cs
	mov	word [es:63h*4],unhook
	mov	[es:63h*4+2],cs
	push	cs
	pop	es
	mov	[savesp],sp
	mov	bp,stack80
	mov	ax,1234h
	mov	si,5678h
	stc
	db	0Fh,0FFh,60h		; BRKEM 60h
	; back in native mode: BP (the 8080 SP) and SI, AH as they were left
	pushf
	pop	bx
	mov	[flags],bx
	mov	[regax],ax
	cmp	sp,[savesp]
	CHECK	x,"BRKEM, RETEM:     "
	test	word [flags],8000h
	lahf
	xor	ah,40h
	sahf
	CHECK	x,"native after it:  "
	cmp	byte [sum],55
	CHECK	x,"8080 loop:        "
	cmp	byte [natcount],1
	CHECK	x,"CALLN:            "
	cmp	word [natbx],0AA55h
	CHECK	x,"HL in BX:         "
	test	word [natflags],8000h
	lahf
	xor	ah,40h
	sahf
	CHECK	x,"MD in CALLN:      "
	mov	al,[ticks]
	cmp	al,5
	CHECK	x,"IRQ 0 in 8080:    "
	cmp	word [regax],1200h+42h
	CHECK	x,"A in AL, AH kept: "

	; after RETEM the mode flag cannot be cleared
	pushf
	pop	ax
	and	ah,7Fh
	push	ax
	popf
	pushf
	pop	ax
	test	ah,80h
	lahf
	xor	ah,40h
	sahf
	CHECK	x,"MD write disabled:"

	; single step, native
	push	0
	pop	es
	mov	ax,[es:4]
	mov	[old1],ax
	mov	ax,[es:6]
	mov	[old1+2],ax
	mov	word [es:4],step
	mov	[es:6],cs
	pushf
	pop	ax
	or	ah,1
	push	ax
	popf
	nop
	nop
	nop
	pushf
	pop	ax
	and	ah,0FEh
	push	ax
	popf
	mov	ax,[old1]
	mov	[es:4],ax
	mov	ax,[old1+2]
	mov	[es:6],ax
	push	cs
	pop	es
	cmp	byte [steps],8
	CHECK	x,"single step:      "
	mov	ax,4C00h
	int	21h

result:	pushf
	mov	ah,9
	int	21h
	popf
	mov	dx,okmsg
	je	.p
	mov	dx,badmsg
.p:	mov	ah,9
	int	21h
	ret

step:	push	bp
	mov	bp,sp
	inc	byte [cs:steps]
	pop	bp
	iret

; called from 8080 code with CALLN, returns to it with IRET
native:	sti
	pusha
	inc	byte [natcount]
	mov	[natbx],bx
	pushf
	pop	word [natflags]
	PRINT	hello
	popa
	iret

hook:	push	ax
	push	es
	push	0
	pop	es
	mov	ax,[es:1Ch*4]
	mov	[old1c],ax
	mov	ax,[es:1Ch*4+2]
	mov	[old1c+2],ax
	mov	word [es:1Ch*4],tick
	mov	[es:1Ch*4+2],cs
	jmp	unhook.e
unhook:	push	ax
	push	es
	push	0
	pop	es
	mov	ax,[old1c]
	mov	[es:1Ch*4],ax
	mov	ax,[old1c+2]
	mov	[es:1Ch*4+2],ax
.e:	pop	es
	pop	ax
	iret
tick:	inc	byte [cs:ticks]
	jmp	far [cs:old1c]

; ---- 8080 code (addresses are offsets in the same segment, DS=CS)
code80:	db	21h			; LXI H,AA55
	dw	0AA55h
	db	0EDh,0EDh,61h		; CALLN 61h
	db	3Eh,0			; MVI A,0
	db	06h,10			; MVI B,10
.l:	db	80h			; ADD B
	db	05h			; DCR B
	db	0C2h			; JNZ .l
	dw	.l
	db	32h			; STA sum
	dw	sum
	db	0FBh			; EI
	; five timer ticks, counted by native code on INT 1Ch
	db	0EDh,0EDh,62h		; CALLN 62h: hook INT 1Ch
.w:	db	3Ah			; LDA ticks
	dw	ticks
	db	0FEh,5			; CPI 5
	db	0DAh			; JC .w
	dw	.w
	db	0EDh,0EDh,63h		; CALLN 63h: unhook
	db	0CDh			; CALL sub
	dw	.sub
	db	0EDh,0FDh		; RETEM
.sub:	db	3Eh,42h			; MVI A,42
	db	0C9h			; RET

okmsg:	db	' ok',13,10,'$'
badmsg:	db	' WRONG',13,10,'$'
hello:	db	'DOS called from 8080 code',13,10,'$'
savesp:	dw	0
flags:	dw	0
regax:	dw	0
sum:	db	0
natcount: db	0
natbx:	dw	0
natflags: dw	0
ticks:	db	0
steps:	db	0
old1:	dd	0
old1c:	dd	0
	times 64 db 0
stack80:
