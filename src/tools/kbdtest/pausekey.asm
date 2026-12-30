; PAUSEKEY.COM: every key ends the wait of the BIOS after the Pause key, is not
; entered itself, and the next key is. nasm -f bin -o PAUSEKEY.COM pausekey.asm
; Prints the scan codes of the keys that fail and FAIL, or PASS.
; The scan codes come from the keyboard controller (command D2h), so no key has
; to be pressed.

	org 100h
	cpu 8086

FLAGS1	equ 417h
FLAGS2	equ 418h	; bit 3: pause
FLAGS3	equ 496h	; bit 0: the last scan code was E1h

	mov ax,351Ch
	int 21h
	mov [old],bx
	mov [old+2],es
	mov dx,timer
	mov ax,251Ch
	int 21h
	xor ax,ax
	mov es,ax

	mov si,keys
next:	lodsb
	or al,al
	jz done
	mov [key],al
	mov byte [bad],0

	; the Pause key is E1h 1Dh 45h, here only its last byte. The BIOS waits in the
	; keyboard interrupt then, and the timer interrupt sends the key that ends it
	cli
	or byte [es:FLAGS3],1
	mov byte [step],1
	mov al,45h
	call send
	sti
.wait:	cmp byte [step],0
	jne .wait

	; the key is not in the buffer
	mov ah,1
	int 16h
	jz .empty
	mov byte [bad],1
	mov ah,0
	int 16h
.empty:	; but the next one is
	mov al,2Dh		; X
	call send
	mov al,0ADh
	call wait1
	call send
	call wait1
	mov ah,1
	int 16h
	jz .lost
	mov ah,0
	int 16h
	cmp ah,2Dh
	je .good
.lost:	mov byte [bad],1
.good:	cmp byte [bad],0
	je next
	mov byte [failed],1
	mov al,[key]
	call hex
	jmp next

done:	push ds
	lds dx,[old]
	mov ax,251Ch
	int 21h
	pop ds
	mov dx,pass
	cmp byte [failed],0
	je .out
	mov dx,fail
.out:	mov ah,9
	int 21h
	mov al,[failed]
	mov ah,4Ch
	int 21h

; one tick
wait1:	push ax
	mov al,[ticks]
.w:	cmp al,[ticks]
	je .w
	pop ax
	ret

; AL = scan code, comes from the keyboard with an IRQ 1
send:	push ax
.full:	in al,64h
	test al,2
	jnz .full
	mov al,0D2h
	out 64h,al
.cmd:	in al,64h
	test al,2
	jnz .cmd
	pop ax
	out 60h,al
	ret

; steps: 1 and 2 let the pause begin, 3 sends the key, 5 looks
timer:	push ax
	push es
	inc byte [cs:ticks]
	cmp byte [cs:step],0
	je .end
	xor ax,ax
	mov es,ax
	inc byte [cs:step]
	cmp byte [cs:step],3
	jne .look
	test byte [es:FLAGS2],8
	jnz .press
	mov byte [cs:bad],1	; no pause
.press:	mov al,[cs:key]
	call send
	jmp .end
.look:	cmp byte [cs:step],5
	jne .end
	test byte [es:FLAGS2],8
	jz .over
	mov byte [cs:bad],1	; still waiting: end it, so that the test goes on
	and byte [es:FLAGS2],0F7h
.over:	mov byte [cs:step],0
.end:	pop es
	pop ax
	jmp far [cs:old]

hex:	mov cx,2
	mov bl,al
.h:	push cx
	mov cl,4
	rol bl,cl
	pop cx
	mov dl,bl
	and dl,15
	add dl,'0'
	cmp dl,'9'
	jbe .p
	add dl,7
.p:	mov ah,2
	int 21h
	loop .h
	mov dl,' '
	int 21h
	ret

keys	db 01h,02h,03h,04h,05h,06h,07h,08h,09h,0Ah,0Bh,0Ch,0Dh,0Eh,0Fh
	db 10h,11h,12h,13h,14h,15h,16h,17h,18h,19h,1Ah,1Bh,1Ch,1Eh,1Fh
	db 20h,21h,22h,23h,24h,25h,26h,27h,28h,29h,2Bh,2Ch,2Dh,2Eh,2Fh
	db 30h,31h,32h,33h,34h,35h,39h,3Bh,4Bh,0
pass	db 'PASS',13,10,'$'
fail	db 'FAIL',13,10,'$'
old	dd 0
step	db 0
key	db 0
bad	db 0
failed	db 0
ticks	db 0
