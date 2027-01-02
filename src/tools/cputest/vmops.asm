; Virtualization and MONITOR/MWAIT instructions, which no emulated CPU has: a U for each that raises #UD, a dot if it does
; not, and M after it if the instruction in memory is another one then (KVM can replace VMCALL by VMMCALL).
; nasm -f bin -o VMOPS.COM vmops.asm. 386 or later, real mode.
	org 100h
	bits 16
%macro T 3
	mov word [resume],%%e
	mov byte [result],'.'
	mov eax,-1		; no hypercall that KVM knows
	xor ecx,ecx
	xor edx,edx
%%i:	db %1,%2,%3
%%e:	mov dl,[result]
	mov ah,2
	int 21h
	cmp word [%%i],%1+%2*256
	jne %%m
	cmp byte [%%i+2],%3
	je %%d
%%m:	mov dl,'M'
	mov ah,2
	int 21h
%%d:
%endmacro
	mov ax,2506h
	mov dx,h
	int 21h
	T 0Fh,01h,0C1h		; VMCALL
	T 0Fh,01h,0D9h		; VMMCALL
	T 0Fh,01h,0C2h		; VMLAUNCH
	T 0Fh,01h,0C3h		; VMRESUME
	T 0Fh,01h,0C4h		; VMXOFF
	T 0Fh,01h,0D4h		; VMFUNC
	T 0Fh,01h,0D8h		; VMRUN
	T 0Fh,01h,0DAh		; VMLOAD
	T 0Fh,01h,0DBh		; VMSAVE
	T 0Fh,01h,0DCh		; STGI
	T 0Fh,01h,0DDh		; CLGI
	T 0Fh,01h,0DEh		; SKINIT
	T 0Fh,01h,0DFh		; INVLPGA
	T 0Fh,01h,0C8h		; MONITOR
	T 0Fh,01h,0C9h		; MWAIT
	mov ah,2
	mov dl,10
	int 21h
	int 20h
h:	push bp
	mov bp,sp
	push word [cs:resume]
	pop word [bp+2]
	pop bp
	mov byte [cs:result],'U'
	iret
resume:	dw 0
result:	db 0
