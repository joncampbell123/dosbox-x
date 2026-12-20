; Page faults whose handler switches tasks (PFSWITCH.COM)
; nasm -f bin -o PFSWITCH.COM pfswitch.asm
;
; Two ring 3 tasks run the same instructions on their own memory. The #PF handler maps the page, takes
; another page away and continues the OTHER task, as a multitasking system does: the faulting instruction
; restarts much later, after other faults. A core that takes the fault in the middle of the instruction and
; waits for the handler to return goes wrong. Instructions: PUSH/POP, PUSHA/POPA, ENTER/LEAVE, PUSHF/POPF,
; near and far CALL, segment loads, string instructions with and without REP, read-modify-write, x87 loads
; and stores (FSTP, FISTP, FBSTP, FSAVE, ...), all with their memory operands across page boundaries. Prints the checksum of the memory and registers of each task;
; they do not depend on the number or the order of the faults.
	cpu 586
	org 100h
	bits 16
ROUNDS	equ 400
T_PT	equ 11000h
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov edx,eax
	mov di,gdt+8
	mov cx,4
.a:	call setbase
	loop .a
	add eax,tss
	call setbase
	lea eax,[edx+gdt]
	mov [gdtr+2],eax
	lea eax,[edx+idt]
	mov [idtr+2],eax
	lea eax,[edx+10fffh]
	and eax,0fffff000h	; T: 64 KB of the tasks, page directory, page table
	mov ebp,eax
	call setbase
	mov eax,edx
	call setbase
	mov eax,ebp
	shr eax,4
	add ax,1000h
	mov es,ax		; T+10000h
	xor di,di
	xor eax,eax
	mov cx,1024
	cld
	rep stosd
	lea eax,[ebp+11007h]
	mov [es:0],eax
	mov eax,7
	mov cx,1024
.c:	stosd
	add eax,1000h
	loop .c
	mov eax,ebp
	shr eax,10
	add eax,T_PT
	mov [ptofs],eax		; the entry of T, from T
	lea eax,[ebp+10000h]
	mov [pdlin],eax
	mov ax,es
	sub ax,1000h
	mov es,ax
	xor di,di
	mov eax,12345678h
	mov cx,4000h
.f:	stosd			; the same data for both tasks, without x87 special cases in the exponents
	imul eax,eax,1003h
	add eax,3039h
	loop .f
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
	mov [rmcs],cs
	mov [mainsp],sp
	cli
	lgdt [gdtr]
	lidt [idtr]
	mov eax,[pdlin]
	mov cr3,eax
	mov eax,cr0
	and eax,0fffffff3h
	or eax,80010021h
	mov cr0,eax
	jmp 8:pm
setbase:
	mov [di+2],ax
	ror eax,16
	mov [di+4],al
	ror eax,16
	add di,8
	ret
	bits 32
pm:	mov ax,16
	mov ds,ax
	mov ss,ax
	mov es,ax
	mov esp,kstack
	push dword 2		; DOS may leave NT set
	popfd
	mov ax,40
	ltr ax
	fninit
	fnsave [ctx0+64]
	fnsave [ctx1+64]
	mov ax,48		; no page of T is mapped at the start
	mov es,ax
	mov eax,[ptofs]
	mov ecx,16
.t:	and dword [es:eax],0fffffffeh
	add eax,4
	loop .t
	mov eax,cr3
	mov cr3,eax
	mov ebx,ctx0
	jmp resume
; a context: 0-31 PUSHAD, 32 EIP, 36 CS, 40 EFLAGS, 44 ESP, 48 SS, 52 done, 56 ES, 60 the other one, 64 x87
pf:	pushad
	push ds
	push es
	mov ax,16
	mov ds,ax
	mov ax,48
	mov es,ax
	inc dword [faults]
	mov ecx,[ptofs]
	mov edx,cr2		; map it
	mov eax,[pdlin]
	sub edx,eax
	add edx,10000h		; from T
	shr edx,12
	cmp edx,16
	jae near bad
	or dword [es:ecx+edx*4],1
	imul eax,[faults],5	; unmap three others, for both tasks in turn
	shr eax,1
	mov ebx,3
.u:	and eax,15
	cmp eax,edx
	je .n
	and dword [es:ecx+eax*4],0fffffffeh
.n:	add eax,3
	dec ebx
	jnz .u
	mov eax,cr3
	mov cr3,eax
	mov ebx,[cur]
	fnsave [ebx+64]
	pop dword [ebx+56]
	add esp,4
	mov esi,esp
	mov ax,16
	mov es,ax
	mov edi,ebx
	mov ecx,8
	cld
	rep movsd
	add esi,4		; error code
	mov ecx,5
	rep movsd
	mov ebx,[ebx+60]
	cmp dword [ebx+52],0
	je resume
	mov ebx,[ebx+60]
resume:	mov [cur],ebx
	mov esp,kstack
	frstor [ebx+64]
	push dword [ebx+48]
	push dword [ebx+44]
	push dword [ebx+40]
	push dword [ebx+36]
	push dword [ebx+32]
	mov esi,ebx
	sub esp,32
	mov edi,esp
	mov ax,16
	mov es,ax
	mov ecx,8
	cld
	rep movsd
	mov es,[ebx+56]
	mov ax,51		; the data of the tasks
	mov ds,ax
	popad
	iretd
done:	mov bx,16		; INT3: the task is finished, its sum is in EAX
	mov ds,bx
	mov ebx,[cur]
	mov [ebx],eax
	mov dword [ebx+52],1
	mov ebx,[ebx+60]
	cmp dword [ebx+52],0
	je resume
	mov ax,16
	mov es,ax
	jmp 32:pm16

; a task: EBP = its half of T (0 or 8000h), pages 0-5 data, 6-7 stack
%macro sum 1
	rol eax,5
	add eax,%1
%endmacro
task:	mov dword [ebp+10],ROUNDS
	xor eax,eax
	mov edx,55aa1234h
	; EBX walks through the pages
round:	imul ebx,[ebp+10],0fedh
	and ebx,1fffh
	lea ebx,[ebx+ebp+20h]
	; stack
	push eax
	push ebx
	pushad
	pushfd
	add esp,4
	popad
	pop ebx
	pop eax
	push dword [ebx+1ffch]
	pop dword [ebx+2ffeh]
	push ax
	push word [ebx+20h]
	pop cx
	pop ax
	sum ecx
	cmp eax,edx
	pushfd
	pop ecx
	and ecx,8d5h
	sum ecx
	push ecx
	popfd
	adc eax,edx
	enter 64,0
	mov [ebp-4],eax
	mov ecx,[ebp-36]
	leave
	push ebp
	lea ebp,[ebx+1002h]
	enter 1200h,2
	mov [esp],edx
	leave
	pop ebp
	pusha
	o16 pusha
	o16 popa
	popa
	; calls
	call sub1
	call 59:sub2
	mov [ebx+0ffeh],dword sub1
	call [ebx+0ffeh]
	mov dword [ebx+1ffbh],sub2
	mov word [ebx+1fffh],59
	call far [ebx+1ffbh]
	; segments
	push es
	mov [ebx+0fffh],ds
	mov es,[ebx+0fffh]
	mov dword [ebx+2ffdh],1234h
	mov word [ebx+3001h],51
	les ecx,[ebx+2ffdh]
	sum ecx
	pop es
	; strings, each over a page boundary
	push eax
	lea esi,[ebx+0f00h]
	lea edi,[ebx+1e81h]
	mov ecx,100h
	rep movsd
	lea esi,[ebx+2f80h]
	lea edi,[ebx+0fc0h]
	mov ecx,99
	rep movsb
	mov ecx,130
	mov eax,edx
	rep stosw
	lea esi,[ebx+0fffh]
	lodsd
	mov ecx,eax
	lodsw
	stosd
	stosb
	movsd
	movsw
	movsb
	pop eax
	sum ecx
	lea esi,[ebx+0ff0h]
	lea edi,[ebx+1ff0h]
	mov ecx,40
	push eax
	mov eax,[esi]
	repne scasd
	mov eax,ecx
	mov ecx,40
	lea edi,[ebx+1ff0h]
	repe cmpsb
	add ecx,eax
	pop eax
	sum ecx
	std
	lea esi,[ebx+2003h]
	lea edi,[ebx+3002h]
	mov ecx,20
	rep movsd
	cld
	; read-modify-write
	add [ebx+0ffdh],eax
	xadd [ebx+1ffeh],edx
	sum edx
	xchg [ebx+2ffdh],edx
	inc dword [ebx+0fffh]
	mov ecx,eax
	and ecx,7fffh
	bts [ebx],ecx
	sbb eax,0
	btr [ebx+1000h],ecx
	adc eax,3
	shld [ebx+1ffdh],eax,7
	cmpxchg [ebx+2ffeh],edx
	xor eax,edx
	not word [ebx+0fffh]
	; x87
	mov dword [ebx+0ffch],eax
	fild dword [ebx+0ffch]
	fstp tword [ebx+1ff9h]
	fld tword [ebx+1ff9h]
	fst qword [ebx+2ffbh]
	fadd qword [ebx+2ffbh]
	fstp dword [ebx+0ffeh]
	fild dword [ebx+0ffdh]
	fistp qword [ebx+1ffdh]
	fild qword [ebx+1ffdh]
	fbstp [ebx+2ff8h]
	fbld [ebx+2ff8h]
	fist word [ebx+0fffh]
	fistp dword [ebx+0fffh]
	fnclex
	fnstcw [ebx+1fffh]
	fldcw [ebx+1fffh]
	fld1
	fldpi
	fnstenv [ebx+2ff0h]
	fldenv [ebx+2ff0h]
	fnsave [ebx+0fc0h]
	frstor [ebx+0fc0h]
	fstp dword [ebx+10h]
	fstp dword [ebx+14h]
	; the fields of the x87 environment are not compared: the cores differ in unused bits and pointers
	xor ecx,ecx
.e:	mov dword [ebx+ecx+2ff0h],0
	mov dword [ebx+ecx+0fc0h],0
	add ecx,4
	cmp ecx,28
	jb .e
	fninit
	dec dword [ebp+10]
	jnz near round
	; the memory below the stack
	mov esi,ebp
	mov ecx,1800h
.s:	sum [esi]
	add esi,4
	dec ecx
	jnz .s
	int3
sub1:	sum 1111h
	mov ecx,[esp]
	sum ecx
	ret
sub2:	sum 2222h
	mov ecx,[esp+4]
	and ecx,0ffffh
	sum ecx
	retf
bad:	mov ax,16
	mov ds,ax
	mov dword [ctx0],0bad0bad0h
	mov eax,cr2
	mov [ctx1],eax
	mov ss,ax
	mov es,ax
	jmp 32:pm16
	bits 16
pm16:	mov ax,64		; 64 KB limits for real mode
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov fs,ax
	mov gs,ax
	mov eax,cr0
	and eax,7ffefffeh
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
	fninit
	sti
	mov eax,[ctx0]
	call hex
	mov eax,[ctx1]
	call hex
	mov dx,few
	cmp dword [faults],2000
	jb .p
	mov dx,many
.p:	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h
hex:	mov cx,8
.h:	rol eax,4
	push eax
	and al,0fh
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop eax
	loop .h
	mov dl,13
	mov ah,2
	int 21h
	mov dl,10
	int 21h
	ret
few:	db 'too few page faults',13,10,'$'
many:	db 'faults ok',13,10,'$'
	align 8
gdt:	dq 0
	dw 0ffffh,0
	db 0,9ah,40h,0		; 8 code
	dw 0ffffh,0
	db 0,92h,40h,0		; 16 data
	dw 0ffffh,0
	db 0,0fah,40h,0		; 24 ring 3 code
	dw 0ffffh,0
	db 0,9ah,0,0		; 32 16-bit code
	dw 67h,0
	db 0,89h,0,0		; 40 TSS
	dw 0ffffh,0
	db 0,0f2h,0cfh,0	; 48 T, ring 3 data
	dw 0ffffh,0
	db 0,0fah,40h,0		; 56 the same as 24, for the far calls
	dw 0ffffh,0
	db 0,92h,0,0		; 64
gdtr:	dw 71
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
pdlin:	dd 0
ptofs:	dd 0
faults:	dd 0
cur:	dd ctx0
mainsp:	dw 0
	align 4
tss:	dd 0,kstack,16
	times 23 dd 0
%macro ctx 2
	dd 0,0,%1,0,0,0,0,0	; EDI ESI EBP ESP EBX EDX ECX EAX
	dd task,27,2,%1+7ffch,51,0,51,%2
	times 108 db 0
%endmacro
	align 8
ctx0:	ctx 0,ctx1
	align 8
ctx1:	ctx 8000h,ctx0
idt:	times 32*8 db 0
	times 512 dd 0
kstack:
