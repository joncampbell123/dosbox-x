; Counts the periodic interrupts of the RTC during 91 BIOS timer ticks (4.998 s) at 1024, 512, 256, 64 and 8 Hz.
; One line per rate: the rate, the number expected, "ok" if the count is within 2 and 1/256 of it, otherwise the count.
; Windows with an APIC keeps its time by these interrupts.
	cpu 386
	org 100h
	push cs
	pop ds
	xor ax,ax
	mov es,ax
	cli
	mov eax,[es:70h*4]
	mov [old],eax
	mov word [es:70h*4],isr
	mov [es:70h*4+2],cs
	sti
	in al,0A1h
	and al,0FEh
	out 0A1h,al
	in al,21h
	and al,0FBh
	out 21h,al
	mov si,rates
.next:	lodsb
	or al,al
	jz .done
	push si
	push ax
	or al,20h
	mov ah,al
	mov al,0Ah
	cli
	out 70h,al
	mov al,ah
	out 71h,al
	mov al,0Bh
	out 70h,al
	mov al,42h
	out 71h,al
	mov al,0Ch
	out 70h,al
	in al,71h
	sti
	call tick
	mov dword [cnt],0
	mov cx,91
.w:	call tick
	loop .w
	mov eax,[cnt]
	mov [got],eax
	pop ax
	mov cl,al
	mov eax,8000h		; 32768 Hz >> (rate - 1)
	dec cl
	shr eax,cl
	push eax
	call num
	pop eax
	mov ebx,4998
	mul ebx
	mov ebx,1000
	div ebx
	mov [want],eax
	call num
	mov eax,[got]
	sub eax,[want]
	jns .p
	neg eax
.p:	mov edx,[want]
	shr edx,8
	add edx,2
	cmp eax,edx
	mov dx,ok
	jbe .s
	mov eax,[got]
	call num
	jmp .e
.s:	mov ah,9
	int 21h
.e:
	mov dx,nl
	mov ah,9
	int 21h
	pop si
	jmp .next
.done:	cli
	mov al,0Bh
	out 70h,al
	mov al,2
	out 71h,al
	mov al,0Ah
	out 70h,al
	mov al,26h
	out 71h,al
	mov eax,[old]
	mov [es:70h*4],eax
	sti
	mov ax,4C00h
	int 21h
tick:	mov ax,[es:46Ch]
.t:	cmp ax,[es:46Ch]
	je .t
	ret
isr:	push ax
	mov al,0Ch
	out 70h,al
	in al,71h
	test al,40h
	jz .n
	inc dword [cs:cnt]
.n:	mov al,20h
	out 0A0h,al
	out 20h,al
	pop ax
	iret
num:	mov ebx,10
	xor cx,cx
.d:	xor edx,edx
	div ebx
	push dx
	inc cx
	or eax,eax
	jnz .d
.o:	pop dx
	add dl,'0'
	mov ah,2
	int 21h
	loop .o
	mov dl,' '
	mov ah,2
	int 21h
	ret
rates	db 6,7,8,10,13,0
ok	db 'ok$'
nl	db 13,10,'$'
old	dd 0
cnt	dd 0
got	dd 0
want	dd 0
