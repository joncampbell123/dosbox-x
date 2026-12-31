; boot sector: reads sector 2 of both drives again and again, and sends the first
; character of each one to COM1 whenever one of the two has changed
	org 7C00h
	xor ax,ax
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov sp,7C00h
	sti
	mov ax,00E3h		; 9600,8,n,1
	xor dx,dx
	int 14h
again:	mov dl,0
	call rd
	mov [now],al
	mov dl,1
	call rd
	mov [now+1],al
	mov ax,[now]
	cmp ax,[last]
	je wt
	mov [last],ax
	call tx
	mov al,ah
	call tx
	mov al,10
	call tx
wt:	mov bx,[46Ch]
.w:	hlt
	mov ax,[46Ch]
	sub ax,bx
	cmp ax,3
	jb .w
	jmp again
rd:	mov si,4		; the first read after a change of the disk fails
.r:	mov ax,0201h
	mov bx,8000h
	mov cx,2
	mov dh,0
	push dx
	int 13h
	pop dx
	mov al,[8000h]
	jnc .ok
	mov ah,0
	push dx
	int 13h
	pop dx
	mov al,'?'
	dec si
	jnz .r
.ok:	ret
tx:	push ax
	push dx
	mov ah,1
	xor dx,dx
	int 14h
	pop dx
	pop ax
	ret
now:	dw 0
last:	dw 0
	times 510-($-$$) db 0
	dw 0AA55h
