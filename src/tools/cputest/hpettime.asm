; HPETTIME: is the time right when one instruction runs apart from the others? Reads the counter of the HPET (needs
; hpet=true and acpi) normally, then in one of three ways, then normally again; the counts must come in this order.
;   x87          FILD, which the KVM core cannot do on a device: an emulated core runs it
;   single step  with the trap flag set
;   breakpoint   with a data breakpoint set in the debug registers
; Prints PASS or the number of wrong ones of 3000 for each, or "no HPET". In real mode, with a 4 GB limit in FS.
;
; nasm -f bin -o HPETTIME.COM hpettime.asm
	org 100h
	cpu 386
%define COUNTER fs:esi+0F0h

%macro compare 0		; EAX: the third count
	mov ebx,[second]
	sub ebx,[first]
	jns %%notearly
	inc word [wrong]
%%notearly:
	sub eax,[second]
	jns %%notlate
	inc word [wrong]
%%notlate:
%endmacro

	mov ax,2401h		; A20 on
	int 15h
	fninit
	mov eax,cr0
	test al,1
	jnz nohpet		; V86 mode
	cli
	xor eax,eax
	mov ax,cs
	shl eax,4
	add eax,gdt
	mov [gdtr+2],eax
	lgdt [gdtr]
	mov eax,cr0
	or al,1
	mov cr0,eax
	jmp short $+2
	mov bx,8
	mov fs,bx
	and al,0FEh
	mov cr0,eax
	jmp short $+2
	xor bx,bx
	mov fs,bx
	mov esi,0FED00000h
	mov eax,[fs:esi]	; capabilities: vendor in the high half
	shr eax,16
	sti
	cmp ax,8086h
	jne nohpet
	mov es,bx
	mov eax,[es:4]
	mov [oldint1],eax
	mov word [es:4],int1
	mov [es:6],cs
	push ds
	pop es
	or dword [fs:esi+10h],1	; let it count

	mov di,3000
x87:	mov eax,[COUNTER]
	mov [first],eax
	fild qword [COUNTER]
	fistp qword [second]
	mov eax,[COUNTER]
	compare
	dec di
	jnz x87
	mov dx,mx87
	call result

	mov di,3000
step:	mov eax,[COUNTER]
	mov [first],eax
	pushf
	mov bp,sp
	or byte [bp+1],1
	popf
	nop
	mov eax,[COUNTER]
	mov [second],eax
	pushf
	mov bp,sp
	and byte [bp+1],0FEh
	popf
	mov eax,[COUNTER]
	compare
	dec di
	jnz step
	mov dx,mstep
	call result

	xor eax,eax
	mov ax,cs
	shl eax,4
	add eax,unused
	mov dr0,eax
	mov di,3000
break:	mov eax,[COUNTER]
	mov [first],eax
	mov eax,000F0002h	; DR0: reads and writes, 4 bytes
	mov dr7,eax
	mov eax,[COUNTER]
	mov [second],eax
	xor eax,eax
	mov dr7,eax
	mov eax,[COUNTER]
	compare
	dec di
	jnz break
	mov dx,mbreak
	call result
	xor ax,ax
	mov es,ax
	mov eax,[oldint1]
	mov [es:4],eax
	mov al,[failed]
	mov ah,4Ch
	int 21h

nohpet:	mov dx,mnone
	mov ah,9
	int 21h
	mov ax,4C02h
	int 21h

result:	mov ah,9
	int 21h
	mov ax,[wrong]
	mov word [wrong],0
	mov dx,pass
	or ax,ax
	jz .print
	mov byte [failed],1
	mov di,num+4
	mov bx,10
.digit:	xor dx,dx
	div bx
	add dl,'0'
	dec di
	mov [di],dl
	or ax,ax
	jnz .digit
	mov dx,di
.print:	mov ah,9
	int 21h
	mov dword [num],20202020h
	ret
int1:	iret

mx87:	db 'x87: $'
mstep:	db 'single step: $'
mbreak:	db 'breakpoint: $'
mnone:	db 'no HPET',13,10,'$'
pass:	db 'PASS',13,10,'$'
num:	db '     of 3000 reads at a wrong time: FAIL',13,10,'$'
failed:	db 0
	align 8
gdt:	dq 0
	dq 00CF92000000FFFFh
gdtr:	dw 15
	dd 0
first:	dd 0
second:	dq 0
unused:	dd 0
oldint1: dd 0
wrong:	dw 0
