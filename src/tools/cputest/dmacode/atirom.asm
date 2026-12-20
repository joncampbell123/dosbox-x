; ROM paging of the ATI 28800 (registers A4h/A5h): calls the routine at C000:4000 with each page of a
; 64KB ROM in that slot. run.sh makes a ROM where the routine of page N returns N in AL. Prints the
; number of calls that returned something else (a dynamic core running the code of an earlier page).
; nasm -f bin -o ATIROM.COM atirom.asm
	cpu 386
	org 100h
	xor bp,bp
	mov si,3
.r:	mov bl,4
.p:	mov dx,1ceh
	mov al,0a4h
	mov ah,bl
	or ah,50h
	out dx,al
	inc dx
	mov al,ah
	out dx,al
	mov cx,40
.c:	call 0c000h:4000h
	cmp al,bl
	je .ok
	inc bp
.ok:	loop .c
	inc bl
	cmp bl,16
	jb .p
	dec si
	jnz .r
	mov ax,bp
	mov bx,10
	mov di,n+4
.d:	xor dx,dx
	div bx
	add dl,'0'
	mov [di],dl
	dec di
	or ax,ax
	jnz .d
	mov dx,m
	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h
m	db 'wrong: '
n	db '     ',13,10,'$'
