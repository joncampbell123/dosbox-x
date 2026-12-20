; DMA writes into code that has already run: the Sound Blaster's DSP command E2h writes one
; byte to memory through the 8-bit DMA channel. Here it changes the immediate byte of a
; MOV AL,imm that has run before, and the next call must return the new value (a dynamic core
; must drop what it translated from the old bytes). Sound Blaster at 220h, DMA 1.
; nasm -f bin -o DMACODE.COM dmacode.asm
	cpu 386
	org 100h
	mov dx,226h		; reset the DSP
	mov al,1
	out dx,al
	mov cx,200
.r1:	in al,80h
	loop .r1
	xor al,al
	out dx,al
	mov dx,22eh
	mov cx,0ffffh
.r2:	in al,dx
	test al,80h
	loopz .r2
	mov dx,22ah
	in al,dx
	cmp al,0aah
	mov dx,mnosb
	jne print

	mov si,16		; rounds
.round:	mov cx,50
.c:	call code		; run it, so that it is translated
	loop .c
	mov [old],al

	; linear address of the immediate byte
	mov ax,cs
	movzx eax,ax
	shl eax,4
	add eax,code+1
	mov ebx,eax
	mov al,5		; mask channel 1
	out 0ah,al
	out 0ch,al		; clear the flip-flop
	mov al,45h		; single, increment, write to memory, channel 1
	out 0bh,al
	mov al,bl
	out 02h,al
	mov al,bh
	out 02h,al
	shr ebx,16
	mov al,bl
	out 83h,al
	xor al,al		; one byte
	out 03h,al
	out 03h,al
	in al,08h		; clear the terminal count bits
	mov al,1		; unmask channel 1
	out 0ah,al
	mov al,0e2h
	call dsp
	mov ax,si
	imul ax,37
	add al,11
	call dsp
	mov cx,0ffffh
.w:	in al,08h		; until channel 1 reached its terminal count
	test al,2
	loopz .w

	call code
	mov ah,[code+1]
	cmp ah,[old]
	je .same
	inc word [changed]
.same:	cmp al,ah
	je .ok
	inc word [bad]
.ok:	dec si
	jnz .round

	mov dx,mnochg
	cmp word [changed],8
	jb print
	mov dx,mfail
	cmp word [bad],0
	jne print
	mov dx,mpass
print:	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h

dsp:	push ax
	mov dx,22ch
	mov cx,0ffffh
.d:	in al,dx
	test al,80h
	loopnz .d
	pop ax
	out dx,al
	ret

	align 16
code:	mov al,5ah
	ret
	align 16
old	db 0
changed	dw 0
bad	dw 0
mnosb	db 'DMACODE: no Sound Blaster at 220h',13,10,'$'
mnochg	db 'DMACODE: the DMA transfers did not write (test not valid)',13,10,'$'
mfail	db 'DMACODE: FAIL (old code ran after a DMA write)',13,10,'$'
mpass	db 'DMACODE: PASS',13,10,'$'
