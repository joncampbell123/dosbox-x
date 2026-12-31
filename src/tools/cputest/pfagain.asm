; Page faults whose handler returns without mapping the page (PFAGAIN.COM)
; nasm -f bin -o PFAGAIN.COM pfagain.asm
;
; A program in V86 mode calls INT 16h AH=00h and AH=01h with a key in the buffer, while the page with the
; BIOS data area is not present. The #PF handler returns to the instruction the first time without having
; mapped the page, as Windows 98 does it, and maps it the second time: the instruction has to fault again.
; In DOSBox-X the BIOS is a callback, and the access comes from there. It went on after the callback
; then, INT 16h returned without a key, and a nested machine loop was left behind (it ends after 80).
	cpu 386
	org 100h
	bits 16
CALLS	equ 200
KEY	equ 1E61h
	mov [rmcs],cs
	mov [v86cs],cs
	mov [v86ss],cs
	mov [mainsp],sp
	xor ax,ax
	mov es,ax
	mov eax,[es:16h*4]
	mov [int16],eax
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov edx,eax
	mov di,gdt+8
	mov cx,3
.a:	mov [di+2],ax
	ror eax,16
	mov [di+4],al
	ror eax,16
	add di,8
	loop .a
	add eax,tss
	mov [di+2],ax
	ror eax,16
	mov [di+4],al
	lea eax,[edx+gdt]
	mov [gdtr+2],eax
	lea eax,[edx+idt]
	mov [idtr+2],eax
	; page directory and page table for 4 MB, page 300h is page 0 too
	lea eax,[edx+free+0fffh]
	and eax,0fffff000h
	mov [pdlin],eax
	mov ebx,eax
	shr eax,4
	mov es,ax
	xor di,di
	xor eax,eax
	mov cx,1024
	cld
	rep stosd
	lea eax,[ebx+1007h]
	mov [es:0],eax
	mov eax,7
	mov cx,1024
.c:	stosd
	add eax,1000h
	loop .c
	mov dword [es:1000h+300h*4],7
	mov di,idt
	mov cx,32
.i:	mov word [di],bad
	mov word [di+2],8
	mov word [di+4],8e00h
	mov word [di+6],0
	add di,8
	loop .i
	mov word [idt+14*8],pf
	mov word [idt+3*8],done
	mov word [idt+3*8+4],0ee00h
	in al,21h
	mov [mask1],al
	in al,0a1h
	mov [mask2],al
	cli
	mov al,0ffh
	out 21h,al
	out 0a1h,al
	lgdt [gdtr]
	lidt [idtr]
	mov eax,[pdlin]
	mov cr3,eax
	mov eax,cr0
	or eax,80000001h
	mov cr0,eax
	jmp 8:pm
	bits 32
pm:	mov ax,16
	mov ds,ax
	mov ss,ax
	mov esp,kstack
	push dword 2
	popfd
	mov ax,32
	ltr ax
	mov ax,40
	mov es,ax
	; the next call: a key in the buffer, page 0 away
next:	mov ebx,300400h
	mov word [es:ebx+1ah],1eh
	mov word [es:ebx+1ch],20h
	mov word [es:ebx+1eh],KEY
	mov eax,[pdlin]
	and byte [es:eax+1000h],0feh
	mov eax,cr3
	mov cr3,eax
	and dword [faults],0
	mov esp,kstack
	xor eax,eax
	push eax		; GS FS DS ES
	push eax
	push eax
	push eax
	push dword [v86ss]
	push dword v86stack
	push dword 23002h	; V86, IOPL 3
	push dword [v86cs]
	push dword v86
	iretd
pf:	push eax
	push ds
	push es
	mov ax,16
	mov ds,ax
	mov ax,40
	mov es,ax
	mov eax,cr2
	shr eax,12
	jnz near bad		; page 0 only
	inc dword [faults]
	test byte [faults],1
	jnz .again
	mov eax,[pdlin]
	or byte [es:eax+1000h],1
	mov eax,cr3
	mov cr3,eax
.again:	pop es
	pop ds
	pop eax
	add esp,4
	iretd
	; INT3: the call returned with AX, and the flags in BX
done:	mov cx,16
	mov ds,cx
	mov cx,40
	mov es,cx
	cmp ax,KEY
	jne .wrong
	test byte [count],1
	jz .buffer
	test bl,40h		; AH=01h: ZF is clear
	jnz .wrong
	mov ebx,300400h
	cmp word [es:ebx+1ah],1eh
	je .n
	jmp short .wrong
.buffer:
	mov ebx,300400h		; AH=00h takes the key
	cmp word [es:ebx+1ah],20h
	je .n
.wrong:	inc dword [wrong]
.n:	cmp dword [faults],2
	jae .f
	inc dword [few]
.f:	inc dword [count]
	cmp dword [count],CALLS
	jb near next
	jmp 24:pm16
bad:	mov ax,16
	mov ds,ax
	mov ss,ax
	mov esp,kstack
	inc dword [others]
	jmp 24:pm16
	bits 16
pm16:	mov ax,48		; 64 KB limits for real mode
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov fs,ax
	mov gs,ax
	mov eax,cr0
	and eax,7ffffffeh
	mov cr0,eax
	db 0eah
	dw rm
rmcs:	dw 0
rm:	mov ax,cs
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov sp,[mainsp]
	lidt [ridtr]
	mov al,[mask1]
	out 21h,al
	mov al,[mask2]
	out 0a1h,al
	push es
	xor ax,ax
	mov es,ax
	mov ax,[es:41ch]	; empty the buffer
	mov [es:41ah],ax
	pop es
	sti
	mov eax,[wrong]
	call dec3
	mov dx,mwrong
	call print
	mov eax,[few]
	call dec3
	mov dx,mfew
	call print
	mov eax,[others]
	call dec3
	mov dx,mothers
	call print
	mov dx,pass
	mov eax,[wrong]
	or eax,[few]
	or eax,[others]
	jz .p
	mov dx,fail
.p:	call print
	mov ax,4c00h
	int 21h
print:	mov ah,9
	int 21h
	ret
dec3:	mov bl,100
	div bl
	mov cl,ah
	call .digit
	mov al,cl
	xor ah,ah
	mov bl,10
	div bl
	mov cl,ah
	call .digit
	mov al,cl
.digit:	mov dl,al
	add dl,'0'
	mov ah,2
	int 21h
	ret
	; V86 mode: INT 16h without the interrupt table, which is not present
v86:	mov ah,[cs:count]
	and ah,1
	mov al,0A5h
	pushf
	call far [cs:int16]
	pushf
	pop bx
	int3
mwrong:	db ' calls returned without the key',13,10,'$'
mfew:	db ' calls without two page faults',13,10,'$'
mothers: db ' other exceptions',13,10,'$'
pass:	db 'PASS',13,10,'$'
fail:	db 'FAIL',13,10,'$'
	align 8
gdt:	dq 0
	dw 0ffffh,0
	db 0,9ah,40h,0		; 8 code
	dw 0ffffh,0
	db 0,92h,40h,0		; 16 data
	dw 0ffffh,0
	db 0,9ah,0,0		; 24 16-bit code
	dw 67h,0
	db 0,89h,0,0		; 32 TSS
	dw 0ffffh,0
	db 0,92h,0cfh,0		; 40 all of the memory
	dw 0ffffh,0
	db 0,92h,0,0		; 48
gdtr:	dw 55
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
int16:	dd 0
pdlin:	dd 0
v86cs:	dd 0
v86ss:	dd 0
count:	dd 0
faults:	dd 0
wrong:	dd 0
few:	dd 0
others:	dd 0
mainsp:	dw 0
mask1:	db 0
mask2:	db 0
	align 4
tss:	dd 0,kstack,16
	times 23 dd 0
idt:	times 32*8 db 0
	times 256 dd 0
kstack:	times 256 dw 0
v86stack:
free:
