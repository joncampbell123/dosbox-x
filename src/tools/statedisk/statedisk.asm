; STATEDSK.COM - guest side of statedisk.py. nasm -f bin -o STATEDSK.COM statedisk.asm
; Moves the linear framebuffer of the S3 to F0000000h and writes to it (offset 1FF000h), then reads that and a sector of the
; first hard disk (80h) in a loop. It counts what is right and wrong after the text STATEDISKRESULT:
	org 100h
	cpu 386
	mov dx,3d4h
	mov ax,4838h		; unlock the S3 registers
	out dx,ax
	mov ax,0a539h
	out dx,ax
	mov ax,0f059h		; linear address window F0000000h
	out dx,ax
	mov ax,005ah
	out dx,ax
	mov ax,1358h		; on, 4 MB
	out dx,ax
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov ebx,eax
	add eax,pattern
	mov [gdt+12h],eax	; copy pattern to the framebuffer. Bytes 5 and 7 of the descriptors are set below
	mov byte [gdt+15h],93h
	mov dword [gdt+1ah],001ff000h
	mov byte [gdt+1dh],93h
	mov byte [gdt+1fh],0f0h
	call copy
	add ebx,readback	; from now on the other way
	mov dword [gdt+12h],001ff000h
	mov byte [gdt+15h],93h
	mov byte [gdt+17h],0f0h
	mov [gdt+1ah],ebx
	mov byte [gdt+1dh],93h
	mov byte [gdt+1fh],0
.next:	mov dword [readback],0
	call copy
	mov eax,[readback]
	cmp eax,[pattern]
	jne .lfbbad
	inc dword [lfbok]
	jmp .disk
.lfbbad: inc dword [lfbwrong]
.disk:	mov dword [sector],0
	mov dword [sector+508],0
	mov ax,201h		; cylinder 5, head 3, sector 7
	mov cx,507h
	mov dx,380h
	mov bx,sector
	int 13h
	jc .diskbad
	cmp dword [sector],'DISK'
	jne .diskbad
	cmp dword [sector+508],'KSID'
	jne .diskbad
	inc dword [diskok]
	jmp .wait
.diskbad: inc dword [diskwrong]
.wait:	hlt
	jmp .next

copy:	mov ah,87h		; copy extended memory
	mov cx,2
	mov si,gdt
	int 15h
	ret

	align 4
pattern: db 'S3FB'
readback: dd 0
gdt:	times 10h db 0
	dw 0ffffh,0,0,0		; source
	dw 0ffffh,0,0,0		; destination
	times 10h db 0
	db 'STATEDISKRESULT:'
lfbok:	dd 0
lfbwrong: dd 0
diskok:	dd 0
diskwrong: dd 0
sector:
