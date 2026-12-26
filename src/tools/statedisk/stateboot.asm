; Boot sector for statedisk.py, the "operating system" in the disk image. nasm -f bin -o stateboot.bin stateboot.asm
; Counts, and writes to the disk (cylinder 6, head 0, sector 1) while the byte at 0:500h is set.
	org 7c00h
	cpu 386
	jmp 0:start
start:	xor ax,ax
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov sp,7c00h
	mov byte [500h],0
	mov dword [504h],0
	sti
.next:	hlt
	inc dword [504h]
	cmp byte [500h],0
	je .next
	mov eax,[504h]
	mov [600h],eax
	mov ax,301h
	mov cx,601h
	mov dx,80h
	mov bx,600h
	int 13h
	jmp .next
