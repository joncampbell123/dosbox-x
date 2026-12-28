; TSCJUMP: compares the time stamp counter with the BIOS timer for 14 seconds, for tscjump.py.
; Prints READY after the first second, then the milliseconds by the TSC from one timer tick to the
; next where that is not about 55, and END. nasm -f bin -o TSCJUMP.COM tscjump.asm
	org 100h
	cpu 586

	mov ax,40h
	mov es,ax
	call tick
	mov [last],eax
	mov [last+4],edx
	mov cx,18
.rate:	call tick
	loop .rate
	sub eax,[last]
	sbb edx,[last+4]
	mov ebx,18*55
	div ebx
	mov [per_ms],eax
	mov dx,ready
	call print

	mov cx,18*14
	call tick
.next:	mov [last],eax
	mov [last+4],edx
	call tick
	push eax
	push edx
	sub eax,[last]
	sbb edx,[last+4]
	js .back
	div dword [per_ms]
	cmp eax,85
	jb .fine
	call number
	jmp short .fine
.back:	mov dx,back
	call print
.fine:	pop edx
	pop eax
	loop .next
	mov dx,end
	call print
	ret

tick:	mov bx,[es:6Ch]
.wait:	cmp bx,[es:6Ch]
	je .wait
	rdtsc
	ret

number:	mov di,digits
	mov ebx,10
.digit:	xor edx,edx
	div ebx
	add dl,'0'
	dec di
	mov [di],dl
	test eax,eax
	jnz .digit
	mov dx,di
print:	mov ah,9
	int 21h
	ret

ready	db 'READY',13,10,'$'
back	db 'BACK',13,10,'$'
end	db 'END',13,10,'$'
	times 10 db ' '
digits	db 13,10,'$'
last	dd 0,0
per_ms	dd 0
