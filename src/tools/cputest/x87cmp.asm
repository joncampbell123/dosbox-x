; What compares and FPREM leave with an invalid or denormal exception that is not masked, then with all of them masked:
; the status word and EFLAGS. The compares set the condition codes (FCOMI and FUCOMI the flags) all the same. IRQ 13 is
; masked at the PIC and nothing waits, so no exception is raised. FCOMI and FUCOMI only if the CPU has them.
	org 100h
	cpu 686
	bits 16
%macro Q 3	; ST1, ST0, instruction
	fninit
	%1
	%2
	fldcw [cw]
	mov ah,0d5h
	sahf
	%3
	fnstsw [w]
	pushf
	pop word [w+2]
	fnclex
	fninit
	call show
%endmacro
	in al,0A1h
	mov [m],al
	or al,20h
	out 0A1h,al
	mov eax,cr0
	push eax
	and al,0D1h
	mov cr0,eax
	mov eax,1
	cpuid
	mov [feat],edx
	call all
	mov word [cw],37Fh
	call all
	pop eax
	mov cr0,eax
	out 0F0h,al
	mov al,[m]
	out 0A1h,al
	mov ax,4C00h
	int 21h
all:	Q fld1,{fld tword [snan]},{fcom st1}
	Q {fld tword [snan]},fld1,{fcom st1}
	Q fld1,{fld tword [snan]},{fucom st1}
	Q fld1,{fld tword [qnan]},{fcom st1}
	Q fld1,{fld tword [qnan]},{fucom st1}
	Q nop,fld1,{fcom st1}
	Q nop,nop,{fcom st1}
	Q nop,nop,ftst
	Q fld1,{fld tword [unsup]},{fcom st1}
	Q fld1,{fld tword [den]},{fcom st1}
	Q {fld tword [den]},fld1,{fcom st1}
	Q fld1,{fld tword [den]},ftst
	Q fld1,fld1,{fcom dword [dsnan]}
	Q fld1,fld1,{fcom dword [dden]}
	Q fld1,{fld tword [snan]},{fcompp}
	Q {fld tword [snan]},{fld tword [den]},{fprem}
	Q {fld tword [inf]},{fld tword [den]},{fprem}
	Q {fld tword [inf]},{fld tword [den]},{fprem1}
	test word [feat],8000h
	jz .no
	Q fld1,{fld tword [snan]},{fcomi st1}
	Q fld1,{fld tword [snan]},{fucomi st1}
	Q fld1,{fld tword [qnan]},{fcomi st1}
	Q nop,fld1,{fcomi st1}
	Q fld1,{fld tword [den]},{fcomi st1}
	Q fld1,{fld tword [unsup]},{fcomi st1}
	Q fld1,fldz,{fcomi st1}
	Q fldz,fld1,{fcomi st1}
	Q fld1,fld1,{fcomi st1}
	Q fld1,fldz,{fucomip st1}
	Q fldz,fld1,{fucomip st1}
	Q fld1,{fld tword [qnan]},{fucomi st1}
.no:	ret
show:	inc byte [n]
	mov al,[n]
	call h8
	mov al,' '
	call pc
	mov ax,[w]
	call h16
	mov al,' '
	call pc
	mov ax,[w+2]
	and ax,8D5h
	call h16
	mov al,13
	call pc
	mov al,10
	jmp short pc
h16:	push ax
	mov al,ah
	call h8
	pop ax
h8:	push ax
	shr al,4
	call .d
	pop ax
	and al,15
.d:	add al,'0'
	cmp al,'9'
	jbe pc
	add al,7
pc:	push dx
	push ax
	mov dl,al
	mov ah,2
	int 21h
	pop ax
	pop dx
	ret
	align 4
feat:	dd 0
dsnan:	dd 7F800001h
dden:	dd 1
w:	dw 0,0
cw:	dw 340h
m:	db 0
n:	db 0
snan:	dw 1,0,0,8000h,7FFFh
qnan:	dw 1,0,0,0C000h,7FFFh
unsup:	dw 1,0,0,4000h,3FFFh
den:	dw 3,0,0,1000h,0
inf:	dw 0,0,0,8000h,7FFFh
