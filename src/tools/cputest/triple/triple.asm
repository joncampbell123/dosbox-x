; TRIPLE.COM <case>: triple faults and CPU resets from protected mode (needs real mode, 386+).
;   A  the IDT limit is 0, UD2                       (no page fault involved)
;   B  #PF with the stack in a page that is not present (every push faults)
;   C  the #PF handler resets the CPU through the 8042
;   D  as B, from a loop that runs long enough to be translated
;   E  as D, but INT pushes on that stack
; Lower case: the same with the CMOS shutdown byte 0Ah, the program continues at 40:67.
; Upper case: a full reset, the machine boots again.
	cpu 486
	org 100h
start:	mov al,[82h]
	mov [cas],al
	cli
	xor bx,bx
	mov al,0Fh
	out 70h,al
	mov al,[cas]
	test al,20h
	mov al,0
	jz .s
	mov al,0Ah
.s:	out 71h,al
	xor ax,ax
	mov es,ax
	mov word [es:467h],back
	mov [es:469h],cs
	mov [savss],ss
	mov [savsp],sp
	; linear base of this segment
	xor eax,eax
	mov ax,cs
	shl eax,4
	mov [gcode+2],ax
	mov [gdata+2],ax
	mov ebx,eax
	shr ebx,16
	mov [gcode+4],bl
	mov [gdata+4],bl
	mov ebp,eax
	lea edx,[eax+gdt]
	mov [gdtr+2],edx
	lea edx,[eax+idt]
	mov [idtr+2],edx
	; page tables: at the next 4 KB boundary after 64 KB of this segment
	lea edi,[eax+10FFFh]
	and edi,0FFFFF000h
	mov esi,edi			; page directory
	mov eax,edi
	shr eax,4
	mov es,ax
	xor di,di
	mov cx,2048
	xor eax,eax
	rep stosd
	lea eax,[esi+1003h]
	mov [es:0],eax
	mov eax,3
	mov di,1000h
	mov cx,1024
.p:	stosd
	add eax,1000h
	loop .p
	mov dword [es:1000h+3FFh*4],0	; linear 3FF000h is not present
	mov dword [es:1000h+3FEh*4],0	; linear 3FE000h neither
	; IDT: all vectors to handler
	mov di,idt
	mov cx,32
.i:	mov word [di],handler
	mov word [di+2],8
	mov word [di+4],8E00h
	mov word [di+6],0
	add di,8
	loop .i
	mov al,[cas]
	or al,20h
	cmp al,'a'
	jne .l
	mov word [idtr],0
.l:	lgdt [gdtr]
	lidt [idtr]
	mov cr3,esi
	mov eax,cr0
	or eax,80000001h
	mov cr0,eax
	jmp 8:pm
	bits 32
pm:	mov ax,10h
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov esp,0FFF0h
	mov al,[cas]
	or al,20h
	cmp al,'a'
	je .a
	cmp al,'c'
	je .c
	cmp al,'e'
	je .e
	cmp al,'d'
	jne .b
.e:	mov ecx,200000
.d:	inc dword [cnt]
	dec ecx
	jnz .d
.b:	mov bl,[cas]
	or bl,20h
	mov ax,18h
	mov ss,ax
	mov esp,3FF800h
	cmp bl,'e'
	jne .c
	int 10h
.c:	mov ax,18h
	mov ds,ax
	mov eax,[3FE000h]		; #PF
	jmp $
.a:	ud2
	jmp $
handler: mov al,0FEh			; CPU reset
	out 64h,al
	hlt
	jmp $-1
	bits 16
back:	cli
	mov ax,cs
	mov ds,ax
	mov es,ax
	mov ss,[savss]
	mov sp,[savsp]
	lidt [ridt]
	mov al,0Fh
	out 70h,al
	mov al,0
	out 71h,al
	in al,21h
	mov al,20h
	out 20h,al
	sti
	mov dx,msg
	mov ah,9
	int 21h
	mov ax,4C00h
	int 21h
	align 8
gdt:	dq 0
gcode:	dw 0FFFFh,0,9A00h,0040h
gdata:	dw 0FFFFh,0,9200h,00CFh
	dw 0FFFFh,0,9200h,00CFh		; 18h: flat data
gdtr:	dw 31
	dd 0
idtr:	dw 255
	dd 0
ridt:	dw 3FFh
	dd 0
cnt:	dd 0
savss:	dw 0
savsp:	dw 0
cas:	db 0
msg:	db 'back in real mode',13,10,'$'
	align 8
idt:	times 256 db 0
