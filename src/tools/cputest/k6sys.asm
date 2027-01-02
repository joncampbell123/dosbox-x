; The system side of the AMD K6 and K6-2: CPUID, the MSRs, the bits of CR4, SYSCALL and SYSRET, and 3DNow! in protected
; mode (CPL 0 and 3, with 32-bit and 16-bit gates in the IDT) and in virtual 8086 mode, where core=kvm has to find it
; behind the guest's #UD handler.
; nasm -f bin -o K6SYS.COM k6sys.asm
; Plain DOS (real mode, no EMM386), cputype=k6 or k6_2.
	cpu p4
	org 100h
	bits 16
%macro say 1
	mov	dx,%1
	mov	ah,9
	int	21h
%endmacro
	xor	eax,eax
	cpuid
	cmp	ecx,444d4163h			; "cAMD"
	je	.amd
	say	m_no
	mov	ax,4c01h
	int	21h
.amd:	mov	ax,3506h
	int	21h
	mov	[old6],bx
	mov	[old6+2],es
	mov	ax,350dh
	int	21h
	mov	[old13],bx
	mov	[old13+2],es
	push	cs
	pop	es
	mov	ax,2506h
	mov	dx,ud16
	int	21h
	mov	ax,250dh
	mov	dx,gp16
	int	21h

	mov	esi,leaves
.l:	lodsd
	cmp	eax,-1
	je	msrs
	push	si
	call	hex8
	mov	eax,[si-4]
	xor	ecx,ecx
	cpuid
	call	hex8
	mov	eax,ebx
	call	hex8
	mov	eax,ecx
	call	hex8
	mov	eax,edx
	call	hex8
	call	crlf
	pop	si
	jmp	.l

; each MSR: its value, then after writing all ones to it (or the exception), then written back
msrs:	mov	si,msrtab
.l:	lodsd
	cmp	eax,-1
	je	cr4s
	push	si
	mov	[msr],eax
	call	hex8
	mov	ecx,[msr]
	call	rd
	mov	[save],eax
	mov	[save+4],edx
	call	show
	cmp	byte [exc],'-'
	jne	.n
	or	eax,-1
	or	edx,-1
	cmp	dword [msr],0c0000080h		; EFER: only the bits that exist
	jne	.w
	mov	edx,0
	mov	eax,1
.w:	mov	ecx,[msr]
	call	wr
	mov	al,[exc]
	call	putc
	mov	ecx,[msr]
	call	rd
	call	show
	mov	eax,[save]
	mov	edx,[save+4]
	mov	ecx,[msr]
	call	wr
.n:	call	crlf
	pop	si
	jmp	.l
; EFER with a bit that does not exist
cr4s:	mov	ecx,0c0000080h
	mov	eax,100h
	xor	edx,edx
	call	wr
	mov	al,[exc]
	call	putc
	call	crlf
	xor	ebx,ebx				; the bits of CR4 (not PVI, VME: no effect here either)
.l:	mov	eax,1
	mov	cl,bl
	shl	eax,cl
	mov	word [cont],.f
	mov	[savesp],sp
	mov	byte [exc],'-'
	mov	cr4,eax
	mov	ecx,cr4
	cmp	eax,ecx
	je	.f
	mov	byte [exc],'?'
.f:	mov	sp,[savesp]
	xor	eax,eax
	mov	cr4,eax
	mov	al,[exc]
	call	putc
	inc	bl
	cmp	bl,16
	jb	.l
	call	crlf
	mov	eax,8				; CR4.DE: DR4 is #UD
	mov	cr4,eax
	mov	word [cont],.d
	mov	[savesp],sp
	mov	byte [exc],'-'
	mov	eax,dr4
.d:	mov	sp,[savesp]
	xor	eax,eax
	mov	cr4,eax
	mov	al,[exc]
	call	putc
	mov	word [cont],.p			; RDPMC, SYSENTER, CMOV
	mov	byte [exc],'-'
	xor	ecx,ecx
	rdpmc
.p:	mov	al,[exc]
	call	putc
	mov	word [cont],.s
	mov	byte [exc],'-'
	sysenter
.s:	mov	al,[exc]
	call	putc
	mov	word [cont],.c
	mov	byte [exc],'-'
	cmovz	eax,eax
.c:	mov	al,[exc]
	call	putc
	mov	word [cont],.y			; in real mode SYSCALL with SCE clear, SYSRET with SCE clear and set
					; (SYSCALL with SCE set goes to STAR, seen on a Zen 4)
	mov	byte [exc],'-'
	syscall
.y:	mov	al,[exc]
	call	putc
	mov	word [cont],.z
	mov	byte [exc],'-'
	db 0fh,07h
.z:	mov	al,[exc]
	call	putc
	mov	ecx,0c0000080h
	mov	eax,1
	xor	edx,edx
	call	wr
	mov	word [cont],.z2
	mov	byte [exc],'-'
	db 0fh,07h
.z2:	mov	al,[exc]
	call	putc
	call	crlf

; protected mode
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	mov	[vmcs],eax
	shl	eax,4
	mov	[base],eax
	mov	si,gdt+50h
	mov	[si+2],ax
	mov	[si+0ah],ax
	mov	edx,eax
	shr	edx,16
	mov	[si+4],dl
	mov	[si+0ch],dl
	mov	si,gdt+8
	mov	cx,5
.b:	mov	edx,eax
	cmp	si,gdt+28h
	jne	.g
	add	edx,tss
.g:	mov	[si+2],dx
	shr	edx,16
	mov	[si+4],dl
	add	si,8
	loop	.b
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	lea	edx,[eax+idt]
	mov	[idtr+2],edx
	cli
	in	al,21h				; SYSRET sets IF
	mov	[oldmask],al
	mov	al,0ffh
	out	21h,al
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	mov	[oldcr0],eax
	or	al,1
	mov	cr0,eax
	jmp	8:pm32

rd:	mov	word [cont],.f
	mov	[savesp],sp
	mov	byte [exc],'-'
	rdmsr
.f:	mov	sp,[savesp]
	ret
wr:	mov	word [cont],.f
	mov	[savesp],sp
	mov	byte [exc],'-'
	wrmsr
.f:	mov	sp,[savesp]
	ret
show:	cmp	byte [exc],'-'
	je	.v
	mov	al,[exc]
	jmp	putc
.v:	push	eax
	mov	eax,edx
	call	hex8
	pop	eax
	jmp	hex8
ud16:	mov	byte [cs:exc],'U'
	jmp	short f16
gp16:	mov	byte [cs:exc],'G'
f16:	push	bp
	mov	bp,sp
	push	ax
	mov	ax,[cs:cont]
	mov	[bp+2],ax
	pop	ax
	pop	bp
	iret
hex8:	pushad
	mov	cx,8
.l:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	call	putc
	pop	eax
	loop	.l
	mov	al,' '
	call	putc
	popad
	ret
putc:	pushad
	mov	dl,al
	mov	ah,2
	int	21h
	popad
	ret
crlf:	mov	al,13
	call	putc
	mov	al,10
	jmp	putc

back16_pm:
	mov	ax,58h				; 64 KB limits
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,[oldcr0]
	mov	cr0,eax
	db	0eah
	dw	rm16
retcs:	dw	0
rm16:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	ss,[oldss]
	mov	sp,[oldsp]
	lidt	[rmidt]
	mov	al,[oldmask]
	out	21h,al
	sti
	xor	eax,eax
	xor	edx,edx
	mov	ecx,0c0000080h
	wrmsr
	mov	byte [edi],'$'
	say	res
	lds	dx,[old6]
	mov	ax,2506h
	int	21h
	push	cs
	pop	ds
	lds	dx,[old13]
	mov	ax,250dh
	int	21h
	mov	ax,4c00h
	int	21h

	bits 32
pm32:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,stack0
	push	dword 2				; NT may be set
	popfd
	mov	ax,28h
	ltr	ax
	mov	edi,res

	mov	ecx,0c0000081h			; STAR: EIP, CS 30h (flat, SS 38h), for SYSRET CS 40h, SS 48h
	mov	eax,[base]
	add	eax,sysentry
	mov	edx,00430030h
	wrmsr
	; SYSCALL at CPL 3 and back
	mov	dword [ucode],u_syscall
	call	user
	; the same without EFER.SCE: #UD, then SYSRET at CPL 3 without and with it: #UD, #GP
	xor	eax,eax
	call	sce
	mov	dword [ucode],u_syscall
	call	user
	mov	dword [ucode],u_sysret
	call	user
	mov	eax,1
	call	sce
	call	user
	; SYSCALL at CPL 0
	mov	dword [cont32],.s0
	mov	[savesp32],esp
	mov	byte [level0],1
	syscall
.s0:	mov	byte [level0],0
	mov	esp,[savesp32]
	call	pcrlf

	; 3DNow! at CPL 0, CPL 3, and with a 16-bit gate. KVM finds a new #UD handler when DOSBox-X gets control, which
	; is up to a millisecond later if there is no I/O.
	in	al,21h
	call	now0
	mov	dword [ucode],u_now
	call	user
	mov	dword [idt+6*8+4],0000e600h	; 16-bit interrupt gate, DPL 3
	mov	eax,e6_16
	mov	[idt+6*8],ax
	mov	word [idt+6*8+2],50h
	in	al,21h
	call	now0
	call	user
	mov	eax,e6
	mov	[idt+6*8],ax
	mov	word [idt+6*8+2],8
	mov	dword [idt+6*8+4],0000ee00h
	in	al,21h
	; virtual 8086 mode
	mov	dword [cont32],.v86
	mov	[savesp32],esp
	mov	dword [vec],'-'
	push	dword 0
	push	dword 0
	push	dword [vmcs]
	push	dword [vmcs]
	push	dword [vmcs]
	push	dword stack3
	push	dword 23002h
	push	dword [vmcs]
	push	dword v86
	iretd
.v86:	mov	eax,[vec]
	call	pshow
	jmp	50h:back16_pm

now0:	mov	dword [cont32],.r
	mov	[savesp32],esp
	mov	dword [vec],'-'
	call	now
.r:	mov	esp,[savesp32]
	mov	eax,[vec]
	jmp	pshow
; 60 PFADDs with other instructions between, more than one stretch on the normal core
now:	fninit
	movq	mm1,[zero]
	mov	ecx,60
.l:	db 0fh,0fh,0dh				; PFADD MM1,[one]
	dd	one
	db	9eh
	mov	eax,ecx
	shl	eax,4
.w:	dec	eax
	jnz	.w
	loop	.l
	movq	[val1],mm1
	emms
	ret

sce:	mov	ecx,0c0000080h
	xor	edx,edx
	wrmsr
	ret

; run [ucode] at CPL 3; it ends with INT 30h or an exception
user:	mov	dword [cont32],.r
	mov	[savesp32],esp
	mov	dword [vec],'-'
	mov	ax,23h				; IRETD would clear DS and ES of level 0
	mov	ds,ax
	mov	es,ax
	push	dword 23h
	push	dword stack3
	push	dword 3202h			; IF, IOPL 3
	push	dword 43h			; flat: SYSRET returns to a flat segment
	mov	eax,[ucode]
	add	eax,[base]
	push	eax
	iretd
.r:	mov	esp,[savesp32]
	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	eax,[vec]
pshow:	stosb
	mov	eax,[val1]
	call	phex
	mov	eax,[val1+4]
	call	phex
	and	dword [val1],0
	and	dword [val1+4],0
pcrlf:	mov	ax,0a0dh
	stosw
	ret
u_syscall:
	mov	ebp,12345678h
	syscall
.next:	sub	ecx,[base]			; back, with ECX: the address after SYSCALL
	cmp	ecx,.next
	setz	al
	movzx	eax,al
	call	phex
	mov	eax,cs
	call	phex
	mov	eax,ss
	call	phex
	mov	esp,stack3			; the SS from SYSRET is flat
	add	esp,[base]
	pushfd
	pop	eax
	and	eax,37200h
	call	phex
	int	30h
u_sysret:
	db	0fh,07h
	int	30h
u_now:	call	now
	int	30h

; the SYSCALL entry: flat CS and SS, ESP still that of the caller
sysentry:
	mov	esp,stack1			; DS is not changed by SYSCALL
	add	esp,[base]
	push	ecx
	pushfd
	mov	eax,cs
	call	phex
	mov	eax,ss
	call	phex
	pop	eax
	and	eax,37200h
	call	phex
	cmp	byte [level0],0
	jne	.zero
	pop	ecx
	sysret
.zero:	mov	ax,10h
	mov	ss,ax
	mov	esp,[savesp32]
	push	dword 8
	push	dword [cont32]
	retf

phex:	pushad
	mov	ecx,8
.l:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	stosb
	pop	eax
	loop	.l
	mov	al,' '
	stosb
	mov	[esp],edi
	popad
	ret

e0:	push	dword '?'
	jmp	short ex
e6:	push	dword 'U'
	jmp	short ex
e13:	push	dword 'G'
ex:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	pop	dword [vec]
	jmp	short done
e30:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
done:	mov	esp,[savesp32]
	jmp	dword [cont32]

	bits 16
e6_16:	jmp	dword 8:e6

v86:	push	cs
	pop	ds
	fninit
	movq	mm1,[zero]
	mov	cx,60
.l:	pfadd	mm1,[one]
	mov	ax,cx
	shl	ax,4
.w:	dec	ax
	jnz	.w
	loop	.l
	movq	[val1],mm1
	emms
	int	30h

m_no:	db "no AMD K6",13,10,"$"
	align 4
leaves:	dd 0,1,80000000h,80000001h,80000002h,80000003h,80000004h,80000005h,2,80000006h,-1
msrtab:	dd 0,1,0eh,1bh,8bh,174h,0c0000080h,0c0000081h,0c0000082h,0c0000083h,0c0000084h,0c0000085h,0c0000086h
	dd 0c0000087h,0c0000088h,0c0000089h,-1
msr:	dd 0
save:	dq 0
base:	dd 0
vmcs:	dd 0
oldcr0:	dd 0
old6:	dd 0
old13:	dd 0
vec:	dd 0
cont32:	dd 0
savesp32: dd 0
ucode:	dd 0
cont:	dw 0
savesp:	dw 0
oldss:	dw 0
oldsp:	dw 0
exc:	db 0
level0:	db 0
oldmask: db 0
	align 8
zero:	dq 0
one:	dq 3f8000003f000000h			; 1 and 0.5
val1:	dq 0
	align 8
gdt:	dq 0
	dq 00cf9a000000ffffh			; 08 code, data (base: this segment)
	dq 00cf92000000ffffh
	dq 00cffa000000ffffh			; 18 the same for CPL 3
	dq 00cff2000000ffffh
	dq 0000890000000067h			; 28 TSS
	dq 00cf9a000000ffffh			; 30 flat, for SYSCALL and SYSRET
	dq 00cf92000000ffffh
	dq 00cffa000000ffffh
	dq 00cff2000000ffffh
	dq 00009a000000ffffh			; 50 16-bit code and data
	dq 000092000000ffffh
gdtr:	dw 5fh
	dd 0
idtr:	dw 31h*8-1
	dd 0
rmidt:	dw 3ffh
	dd 0
	align 8
idt:
%assign i 0
%rep 31h
 %if i = 6
	dw e6,8,0ee00h,0
 %elif i = 13
	dw e13,8,0ee00h,0
 %elif i = 30h
	dw e30,8,0ee00h,0
 %else
	dw e0,8,0ee00h,0
 %endif
 %assign i i+1
%endrep
	align 4
tss:	dd 0,stack2,10h
	times 23 dd 0
	dw 0,68h
	align 16
	times 1024 db 0
stack3:	times 1024 db 0
stack0:	times 1024 db 0
stack1:	times 1024 db 0
stack2:
res:
