; Long mode of the Opteron and the Core i7: 64-bit registers, addresses in the upper half, the 64-bit interrupt table with IST, exceptions
; and interrupts from the PIC, SYSCALL, SYSRET, SWAPGS, compatibility mode, NX, CR8, and the way back to real mode.
; nasm -f bin -o LONG.COM long.asm
; Intel's CPUs have no SYSCALL in 32-bit code. There it is SYSENTER and SYSEXIT, which AMD's do not have in long mode.
; Plain DOS (real mode, no EMM386), cputype=opteron or core_i7. Without long mode: "no long mode", and what EFER.LME does.
; LONG S stays in 64-bit mode for about 4 seconds with values in all registers, for savestate.py.
; Memory from 2 MB to 3 MB and at 4 MB is overwritten.
	cpu x64
	org 100h
	bits 16
	default rel

PT	equ 200000h				; page tables
STK0	equ 211000h				; ring 0 from ring 3
STK	equ 213000h				; 64-bit code
STKI	equ 214000h				; IST 1
STKU	equ 215000h				; ring 3
KERN	equ 0ffffffff80000000h			; the first 2 MB again
KSTK	equ KERN + 600000h - 200000h		; 2 MB to 4 MB: add the physical address
HIGH	equ 0ffff800000000000h			; the first 4 GB again

	jmp	start
%macro gate 1					; exception stubs, 16 bytes each
	align 16
	%if %1 = 8 || (%1 >= 10 && %1 <= 14) || %1 = 17
	%else
	push	0
	%endif
	push	%1
	jmp	exception
%endmacro

start:	mov	ax,cs
	movzx	ebx,ax
	shl	ebx,4
	mov	[base],ebx
	mov	eax,80000000h
	cpuid
	cmp	ecx,444d4163h			; "cAMD"
	je	.amd
	push	eax
	xor	eax,eax
	cpuid
	pop	eax
	cmp	ecx,6c65746eh			; "ntel"
	jne	.no
	mov	byte [intel],1
.amd:
	cmp	eax,80000001h
	jb	.no
	mov	eax,80000001h
	cpuid
	bt	edx,29
	jc	haslm
.no:	mov	dx,m_no				; is EFER.LME refused then?
	mov	ah,9
	int	21h
	mov	ax,350dh
	int	21h
	mov	[old13],bx
	mov	[old13+2],es
	mov	dx,gp16
	mov	ax,250dh
	int	21h
	mov	ecx,0c0000080h
	mov	eax,100h
	xor	edx,edx
	db	0fh,30h				; WRMSR
	mov	dx,m_set
	jmp	prmsg
gp16:	add	sp,6
	mov	dx,m_gp
prmsg:	push	cs
	pop	ds
	mov	ah,9
	int	21h
	push	ds
	lds	dx,[old13]
	mov	ax,250dh
	int	21h
	pop	ds
	mov	ax,4c01h
	int	21h
haslm:	mov	al,[82h]			; option S
	and	al,0dfh
	cmp	byte [80h],2
	jb	.nos
	cmp	al,'S'
	jne	.nos
	mov	byte [state],1
	mov	ah,3ch
	xor	cx,cx
	mov	dx,ready
	int	21h
	mov	bx,ax
	mov	ah,3eh
	int	21h
.nos:	cli
	in	al,21h
	mov	[mask1],al
	in	al,0a1h
	mov	[mask2],al
	mov	al,0feh				; only IRQ 0
	out	21h,al
	mov	al,0ffh
	out	0a1h,al
	mov	ebx,[base]			; addresses in the tables
	lea	eax,[ebx+gdt]
	mov	[gdtr+2],eax
	add	[j32],ebx
	add	[j64],ebx
	add	[jback],ebx
	add	[rj32],ebx
	add	[rj64],ebx
	mov	eax,ebx
	mov	[gdt+48h+2],ax			; 16-bit segments with the base of this one
	mov	[gdt+50h+2],ax
	shr	eax,16
	mov	[gdt+48h+4],al
	mov	[gdt+50h+4],al
	mov	[realcs],cs
	mov	[rcs],cs
	mov	[realsp],sp
	o32 lgdt [gdtr]
	mov	eax,cr4
	mov	[oldcr4],eax
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	db	66h,0eah			; jmp 40h:prot
j32:	dd	prot
	dw	40h

	bits 32
	default abs
prot:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,STK
	cld
	mov	edi,PT				; page tables: PML4, PDPT, 4 page directories, PDPT, PD, PT
	xor	eax,eax
	mov	ecx,9*1024
	rep stosd
	mov	dword [PT],PT+1007h
	mov	dword [PT+256*8],PT+1007h
	mov	dword [PT+511*8],PT+6007h
	mov	dword [PT+1000h],PT+2007h
	mov	dword [PT+1008h],PT+3007h
	mov	dword [PT+1010h],PT+4007h
	mov	dword [PT+1018h],PT+5007h
	mov	edi,PT+2000h
	mov	eax,87h
.pd:	mov	[edi],eax
	add	edi,8
	add	eax,200000h
	jnc	.pd
	mov	dword [PT+6000h+510*8],PT+7007h
	mov	dword [PT+7000h],83h		; KERN: 0 to 2 MB
	mov	dword [PT+7008h],400083h	; KERN + 2 MB: no execute
	mov	dword [PT+700ch],80000000h
	mov	dword [PT+7010h],PT+8007h	; KERN + 4 MB: small pages, the first one read-only
	mov	dword [PT+8000h],400001h
	mov	dword [PT+7018h],200083h	; KERN + 6 MB: 2 MB to 4 MB
	mov	dword [400000h],0c3c3c3c3h	; RET
	mov	eax,cr4
	or	eax,2a0h			; PAE, PGE, OSFXSR
	mov	cr4,eax
	mov	eax,PT
	mov	cr3,eax
	mov	ecx,0c0000080h
	rdmsr
	mov	[ebx+efer0],eax
	or	eax,901h			; SCE, LME, NXE
	wrmsr
	rdmsr
	mov	[ebx+efer1],eax
	mov	eax,cr0
	mov	[ebx+oldcr0],eax
	and	eax,0fffffff3h			; no EM, no TS
	or	eax,80010002h			; paging, WP, MP
	mov	cr0,eax
	rdmsr					; compatibility mode now
	mov	[ebx+efer2],eax
	db	0eah
j64:	dd	long64
	dw	8

	bits 64
	default rel
long64:	mov	edx,[base]
	mov	rax,KERN
	add	rax,rdx
	lea	rbx,[rax+upper]			; go on in the upper half
	mov	[kbase],rax
	jmp	rbx
upper:	mov	rsp,KSTK+STK
	xor	eax,eax
	mov	ds,ax
	mov	es,ax
	mov	ss,ax				; allowed in ring 0
	; interrupt table and TSS
	lea	rdi,[idt]
	lea	rsi,[stubs]
	xor	ecx,ecx
.idt:	cmp	ecx,21
	jb	.g
	lea	rsi,[int40]
	cmp	ecx,40h
	je	.g
	lea	rsi,[int41]
	cmp	ecx,41h
	je	.g
	lea	rsi,[exception]
.g:	mov	[rdi],si
	mov	word [rdi+2],8
	mov	word [rdi+4],0ee00h		; interrupt gate, DPL 3
	mov	rax,rsi
	shr	rax,16
	mov	[rdi+6],ax
	shr	rax,16
	mov	[rdi+8],eax
	and	dword [rdi+12],0
	add	rsi,16
	add	rdi,16
	inc	ecx
	cmp	ecx,42h
	jb	.idt
	lea	rsi,[irq0]			; the PIC still has its vectors at 8: IRQ 0
	mov	[idt+8*16],si
	mov	rax,rsi
	shr	rax,16
	mov	[idt+8*16+6],ax
	mov	byte [idt+6*16+4],1		; #UD on IST 1
	lea	rax,[idt]
	mov	[idtr+2],rax
	lidt	[idtr]
	lea	rax,[gdt]
	mov	[gdtr+2],rax
	lgdt	[gdtr]
	lea	rax,[tss]
	mov	[gdt+30h+2],ax
	shr	rax,16
	mov	[gdt+30h+4],al
	mov	[gdt+30h+7],ah
	shr	rax,16
	mov	[gdt+30h+8],eax
	mov	rax,KSTK+STK0
	mov	[tss+4],rax
	mov	rax,KSTK+STKI
	mov	[tss+24h],rax
	mov	ax,30h
	ltr	ax

	mov	eax,[efer0]
	call	hex8
	mov	eax,[efer1]
	call	hex8
	mov	eax,[efer2]
	call	hex8
	mov	rax,cr0
	call	hex16
	mov	rax,cr3
	call	hex16
	sgdt	[tmp]
	mov	rax,[tmp+2]
	sub	rax,[kbase]
	sub	rax,gdt
	call	hex8				; 0
	str	eax
	call	hex8
	call	crlf

	cmp	byte [state],0
	jne	keep

; all registers over a port read, a HLT, and interrupts
	mov	byte [what],'P'
	call	setregs
	push	rax
	in	al,61h
	pop	rax
	call	chkregs
	mov	byte [what],'H'
	call	setregs
	sti
	hlt
	hlt
	cli
	call	chkregs
	mov	byte [what],'I'
	call	setregs
	and	dword [ticks],0
	sti
.w:	cmp	dword [ticks],4
	jb	.w
	cli
	call	chkregs
; IRQ 0 every millisecond while INT3 goes on: none may get lost (it would stay in service, and no other one comes)
	mov	al,34h
	out	43h,al
	mov	al,0a9h
	out	40h,al
	mov	al,4
	out	40h,al
	mov	rbx,[idt+3*16]
	lea	rax,[int3n]
	mov	[idt+3*16],ax
	shr	rax,16
	mov	[idt+3*16+6],ax
	xor	ecx,ecx
	and	dword [ticks],0
	sti
.n:	int3
	cmp	dword [ticks],300
	jae	.ne
	cmp	ecx,3000000
	jb	.n
.ne:	cli
	mov	[idt+3*16],rbx
	xor	eax,eax
	cmp	dword [ticks],300
	jae	.nok
	mov	al,20h
	out	20h,al
	mov	eax,1
.nok:	call	hex8				; 0
	call	crlf
	xor	eax,eax
	out	40h,al
	out	40h,al
	mov	byte [what],'V'			; device memory, 8 bytes at a time
	call	setregs
	push	rax
	push	rbx
	mov	rbx,HIGH+0b8f98h
	push	qword [rbx]
	mov	rax,0720073007200731h
	mov	[rbx],rax
	xor	rax,[rbx]
	mov	[tmp],rax
	pop	qword [rbx]
	pop	rbx
	pop	rax
	call	chkregs
	mov	rax,[tmp]
	call	hex16
	call	crlf

; exceptions: vector, error code, CS, SS, RSP less the one before, flags; for a page fault CR2
%macro try 1+					; go on after it whatever happens
	lea	r12,[%%on]
	mov	[resume],r12
	mov	[rsp0],rsp
	%1
%%on:
%endmacro
	try	ud2
	try	int3
	try	int	3
	xor	ecx,ecx
	try	div	ecx
	mov	rbx,8000000000000000h		; not canonical: #GP, and #SS with RSP
	try	mov	eax,[rbx]
	mov	rbp,rbx
	try	mov	eax,[rbp]
	mov	rbx,KERN+401000h		; not present
	try	mov	[rbx],eax
	mov	rbx,0123456789000h
	try	mov	eax,[rbx]
	mov	rbx,KERN+400000h		; read-only (CR0.WP)
	try	mov	[rbx],eax
	mov	eax,[rbx]
	call	hex8
	call	crlf
	mov	rbx,KERN+200000h		; no execute
	try	call	rbx
	try	int	44h			; beyond the table
	mov	eax,0fff8h
	try	mov	fs,eax
%ifndef TCG				; QEMU without KVM lets it, and stops
	mov	ecx,0c0000080h			; LME cannot change with paging on
	rdmsr
	and	ah,0feh
	try	wrmsr
	mov	rax,cr4				; nor PAE
	and	al,0dfh
	mov	rbx,rax
	try	mov	cr4,rbx
%endif
	emms
	pushfq					; single step
	or	dword [rsp],100h
	lea	rax,[.step]
	mov	[resume],rax
	mov	[rsp0],rsp
	add	qword [rsp0],8
	popfq
	nop
.step:	lea	rax,[.bp]			; instruction breakpoint
	mov	dr0,rax
	mov	rax,dr0
	lea	rbx,[.bp]
	sub	rax,rbx
	call	hex16
	call	crlf
	mov	eax,401h
	mov	dr7,rax
	lea	rax,[.bpon]
	mov	[resume],rax
	mov	[rsp0],rsp
	jmp	.bp
	align	8
.bp:	nop
.bpon:	mov	eax,400h
	mov	dr7,rax

; CR8 and 64-bit MSRs
	mov	eax,9
	mov	cr8,rax
	in	al,61h
	mov	rax,cr8
	call	hex8
	xor	eax,eax
	mov	cr8,rax
	lea	rsi,[msrs]
.ms:	lodsd
	test	eax,eax
	jz	.msd
	mov	ecx,eax
	mov	eax,11223344h
	mov	edx,0ffff8765h
	wrmsr
	in	al,61h
	rdmsr
	shl	rdx,32
	or	rax,rdx
	call	hex16
	xor	eax,eax
	xor	edx,edx
	wrmsr
	jmp	.ms
.msd:	call	crlf
	lea	rax,[data]			; FS and GS bases in the upper half
	mov	ecx,0c0000100h
	call	wrbase
	add	rax,8
	mov	ecx,0c0000101h
	call	wrbase
	add	rax,8
	mov	ecx,0c0000102h
	call	wrbase
	mov	rax,[fs:0]
	call	hex16
	mov	rax,[gs:0]
	call	hex16
	swapgs
	mov	rax,[gs:0]
	call	hex16
	swapgs
	call	crlf

; ring 3 with SYSCALL and SYSRET
	mov	ecx,174h
	mov	eax,8
	xor	edx,edx
	wrmsr
	inc	ecx
	mov	rax,KSTK+STK0
	mov	rdx,rax
	shr	rdx,32
	wrmsr
	inc	ecx
	lea	rax,[sysent]
	mov	rdx,rax
	shr	rdx,32
	wrmsr
	mov	ecx,0c0000081h			; STAR
	xor	eax,eax
	mov	edx,001b0008h
	wrmsr
	lea	rax,[sysc]
	mov	ecx,0c0000082h
	call	wrbase
	lea	rax,[syscc]
	mov	ecx,0c0000083h
	call	wrbase
	mov	eax,300h			; SFMASK: IF, TF
	xor	edx,edx
	mov	ecx,0c0000084h
	wrmsr
	mov	eax,[base]
	lea	rcx,[rax+user]
	mov	r11d,202h
	mov	[rsp0],rsp
	and	dword [ticks],0
	o64 sysret

; compatibility mode, ring 0: 32-bit code at the low address
compat:	mov	esp,STKU			; 32 bits of it count there
	mov	eax,10h				; and segments matter
	mov	ds,eax
	mov	eax,[base]
	lea	rbx,[rax+c32]
	push	40h
	push	rbx
	mov	rbx,1234567887654321h
	mov	r9,rbx
	mov	r15,rbx
	o64 retf
c32ret:	mov	rsp,[rsp0]			; INT 41h came here
	mov	rax,r9
	call	hex16
	mov	rax,r15
	call	hex16
	mov	eax,[c32v]
	call	hex8
	mov	eax,[c32v+4]
	call	hex8
	call	crlf

; R8-R15 and XMM0-XMM15 stay while the CPU is in real mode for a BIOS call. The loader of 64-bit Windows Vista does this
	mov	byte [what],'R'
	call	setregs
	mov	[tsp],rsp
	mov	ebx,[base]
	lea	rax,[rbx+gdt]			; there the base has 32 bits
	mov	[gdtr+2],rax
	lgdt	[gdtr]
	mov	esp,STK
	lea	rax,[rbx+trip32]
	push	40h
	push	rax
	o64 retf
tripup:	mov	rsp,[tsp]
	lidt	[idtr]
	lea	rax,[gdt]
	mov	[gdtr+2],rax
	lgdt	[gdtr]
	mov	rax,[pat]			; these have 32 bits there
	mov	rcx,[pat+8]
	mov	rdx,[pat+16]
	mov	rbx,[pat+24]
	mov	rbp,[pat+40]
	mov	rsi,[pat+48]
	mov	rdi,[pat+56]
	call	chkregs

leave:	mov	ebx,[base]			; back: compatibility mode, protected mode, real mode
	lea	rax,[rbx+gdt]			; there the base has 32 bits
	mov	[gdtr+2],rax
	lgdt	[gdtr]
	mov	esp,STK
	lea	rax,[rbx+back32]
	push	40h
	push	rax
	o64 retf

; LONG S: values in everything while the state is saved
keep:	mov	byte [what],'S'
	mov	ecx,0c0000100h
	mov	rax,KERN+111222h
	call	wrbase
	mov	ecx,0c0000101h
	mov	rax,HIGH+333444h
	call	wrbase
	mov	ecx,0c0000102h
	mov	rax,HIGH+555666h
	call	wrbase
	mov	eax,7
	mov	cr8,rax
	lea	rax,[keep]
	mov	dr1,rax
	call	setregs
	and	dword [ticks],0
	sti
.w:	test	dword [ticks],8
	jnz	.b
	hlt					; halted half of the time
.b:	cmp	dword [ticks],73
	jb	.w
	cli
	call	chkregs
	xor	r8d,r8d
	mov	ecx,0c0000100h
	mov	rbx,KERN+111222h
	call	chkmsr
	mov	ecx,0c0000101h
	mov	rbx,HIGH+333444h
	call	chkmsr
	mov	ecx,0c0000102h
	mov	rbx,HIGH+555666h
	call	chkmsr
	mov	rax,cr8
	cmp	rax,7
	setne	al
	add	r8b,al
	mov	rax,dr1
	lea	rbx,[keep]
	cmp	rax,rbx
	setne	al
	add	r8b,al
	add	r8b,[bad]
	xor	eax,eax
	mov	cr8,rax
	mov	dr1,rax
	mov	word [outp],outbuf		; only this line
	lea	rsi,[m_bad]
	test	r8b,r8b
	jnz	.p
	lea	rsi,[m_ok]
.p:	lodsb
	call	putc
	cmp	al,10
	jne	.p
	jmp	leave
chkmsr:	rdmsr
	shl	rdx,32
	or	rax,rdx
	cmp	rax,rbx
	setne	al
	add	r8b,al
	ret

wrbase:	push	rax				; MSR ECX = RAX
	mov	rdx,rax
	shr	rdx,32
	wrmsr
	pop	rax
	ret

; Values in all registers but RSP, and XMM0 to XMM15; then compare them
setregs:
	%assign i 0
	%rep 16
	movdqu	xmm %+ i,[xpat+i*4]
	%assign i i+1
	%endrep
	mov	rax,[pat]
	mov	rcx,[pat+8]
	mov	rdx,[pat+16]
	mov	rbx,[pat+24]
	mov	rbp,[pat+40]
	mov	rsi,[pat+48]
	mov	rdi,[pat+56]
	%assign i 8
	%rep 8
	mov	r %+ i,[pat+i*8]
	%assign i i+1
	%endrep
	ret
chkregs:
	mov	[got],rax
	mov	[got+8],rcx
	mov	[got+16],rdx
	mov	[got+24],rbx
	mov	[got+40],rbp
	mov	[got+48],rsi
	mov	[got+56],rdi
	%assign i 8
	%rep 8
	mov	[got+i*8],r %+ i
	%assign i i+1
	%endrep
	%assign i 0
	%rep 16
	movdqu	[xgot+i*16],xmm %+ i
	%assign i i+1
	%endrep
	mov	al,[what]
	call	putc
	xor	ecx,ecx
	xor	ebx,ebx				; a bit for each that is wrong
	lea	rsi,[got]
	lea	rdi,[pat]
.r:	cmp	ecx,4
	je	.n
	mov	rax,[rsi+rcx*8]
	cmp	rax,[rdi+rcx*8]
	je	.n
	bts	ebx,ecx
.n:	inc	ecx
	cmp	ecx,16
	jb	.r
	xor	ecx,ecx
	lea	rsi,[xgot]
	lea	rdi,[xpat]
.x:	movdqu	xmm0,[rsi]
	movdqu	xmm1,[rdi]
	pcmpeqb	xmm0,xmm1
	pmovmskb eax,xmm0
	cmp	eax,0ffffh
	je	.xn
	lea	eax,[rcx+16]
	bts	ebx,eax
.xn:	add	rsi,16
	add	rdi,4
	inc	ecx
	cmp	ecx,16
	jb	.x
	test	ebx,ebx
	setnz	al
	or	[bad],al
	mov	eax,ebx
	call	hex8
	jmp	crlf

; interrupts
irq0:	push	rax
	inc	dword [ticks]
	mov	al,20h
	out	20h,al
	pop	rax
	iretq

int3n:	inc	ecx
	iretq

exception:					; the stack: vector, error code, RIP, CS, RFLAGS, RSP, SS
	push	rax
	push	rbx
	mov	rax,[rsp+16]
	call	hex2
	mov	rax,[rsp+24]
	call	hex8
	mov	rax,[rsp+40]
	call	hex8
	mov	rax,[rsp+64]
	call	hex8
	mov	rax,[rsp+56]
	sub	rax,[rsp0]
	call	hex16
	mov	rax,[rsp+48]
	and	eax,10300h			; RF, IF, TF
	call	hex8
	cmp	byte [rsp+16],1
	jne	.nd
	mov	rax,dr6
	and	eax,0e00fh
	call	hex8
	xor	eax,eax
	mov	dr6,rax
.nd:	cmp	byte [rsp+16],14
	jne	.np
	mov	rax,cr2
	call	hex16
.np:	mov	rax,rsp				; the stack is that of IST 1 for #UD
	mov	rbx,KSTK+STKI
	sub	rbx,rax
	cmp	rbx,1000h
	sbb	eax,eax
	and	eax,1
	call	hex2
	call	crlf
	mov	rax,[resume]
	mov	[rsp+32],rax
	mov	rax,[rsp0]
	mov	[rsp+56],rax
	and	dword [rsp+48],0fffffeffh
	pop	rbx
	pop	rax
	add	rsp,16
	iretq
	align 16
stubs:
%assign v 0
%rep 21
	gate v
%assign v v+1
%endrep

	align 16
int40:	push	rax				; from ring 3: selectors, and the stack from the TSS
	mov	al,'3'
	call	putc
	mov	rax,[rsp+16]
	call	hex8
	mov	rax,[rsp+40]
	call	hex8
	mov	rax,rsp
	mov	rbx,KSTK+STK0
	sub	rax,rbx
	call	hex16
	mov	rax,cs
	call	hex8
	call	crlf
	pop	rax
	iretq
	align 16
int41:	jmp	c32ret

sysc:	swapgs					; SYSCALL from 64-bit code
	mov	[tmp],rsp
	mov	rsp,[rsp0]
	push	r11
	push	rcx
	cmp	eax,2
	je	.end
	push	rax
	mov	al,'6'
	call	putc
	mov	rax,[gs:0]			; the kernel's base
	call	hex16
	mov	rax,cs
	call	hex8
	mov	rax,ss
	call	hex8
	pushfq
	pop	rax
	and	eax,300h
	call	hex8
	mov	rax,r11
	and	eax,300h
	call	hex8
	mov	rax,[rsp+8]
	mov	ebx,[base]
	sub	rax,rbx
	sub	rax,user1
	call	hex8				; 0
	mov	rax,[tmp]
	call	hex16
	call	crlf
	pop	rax
	pop	rcx
	pop	r11
	mov	rsp,[tmp]
	swapgs
	cmp	eax,1
	je	.c
	o64 sysret
.c:	mov	eax,[base]			; to 32-bit code
	lea	rcx,[rax+user32]
	o32 sysret
.end:	swapgs
	jmp	compat
syscc:	swapgs					; SYSCALL from 32-bit code
	mov	[tmp],rsp
	mov	rsp,[rsp0]
	push	r11
	push	rcx
	push	rax
	mov	al,'c'
	call	putc
	mov	rax,cs
	call	hex8
	mov	rax,[tmp]
	call	hex16
	mov	rax,[rsp+8]
	mov	ebx,[base]
	sub	rax,rbx
	sub	rax,user321
	call	hex8
	call	crlf
	pop	rax
	pop	rcx
	pop	r11
	mov	rsp,[tmp]
	swapgs
	o32 sysret

sysent:	push	rax				; SYSENTER
	push	rcx
	push	rdx
	mov	al,'e'
	call	putc
	mov	rax,cs
	call	hex8
	mov	rax,ss
	call	hex8
	lea	rax,[rsp+24]
	mov	rcx,KSTK+STK0
	sub	rax,rcx
	call	hex16				; 0
	pushfq
	pop	rax
	and	eax,200h
	call	hex8				; 0
	mov	rax,[rsp]
	mov	ecx,[base]
	sub	rax,rcx
	sub	rax,u32end
	call	hex8				; 0, or how far user3 is from it
	call	crlf
	pop	rdx
	pop	rcx
	pop	rax
	cmp	eax,3
	je	.l
	o32 sysexit
.l:	o64 sysexit

; ring 3, 64-bit, at the low address: the upper half and what is KERN are not for it
user:	mov	esp,STKU
	int	40h
	pushfq
	pop	rax
	and	eax,200h
	mov	[uflags],eax
.w:	cmp	dword [ticks],2			; interrupts change to the stack in the TSS
	jb	.w
	xor	eax,eax
	syscall
user1:	lea	rax,[.on]
	mov	[resume],rax			; page fault and #GP from ring 3
	mov	[rsp0u],rsp
	mov	rax,[rsp0]
	mov	[rsp0k],rax
	mov	[rsp0],rsp
	mov	rax,KERN
	mov	eax,[rax]
.on:	lea	rax,[.on2]
	mov	[resume],rax
	mov	[rsp0],rsp
	cli
.on2:	mov	rax,[rsp0k]
	mov	[rsp0],rax
	mov	eax,1
	syscall
	bits 32
	default abs
user32:	mov	eax,cs				; 32-bit code in ring 3
	cmp	eax,1bh
	jne	u32end
	mov	esp,STKU-100h
	push	eax
	pop	eax
	int	40h
	call	u32e
u32e:	pop	ebx
	xor	eax,eax
	cmp	byte [cs:ebx+intel-u32e],0
	jne	u32i
	syscall
user321:
	jmp	u32end
u32i:	mov	ecx,esp
	lea	edx,[ebx+u32end-u32e]
	sysenter
u32end:	push	2bh				; and back to 64-bit code
	call	.eip
.eip:	pop	eax
	add	eax,user2-.eip
	push	eax
	retf
	bits 64
	default rel
user2:	cmp	byte [intel],0
	je	user2n
	mov	eax,3
	mov	ecx,STKU-200h
	lea	rdx,[user3]
	sysenter
user3:	cmp	esp,STKU-200h
	jne	user3
user2n:	mov	eax,2
	syscall

	bits 32
	default abs
c32:	call	.eip				; compatibility mode in ring 0
.eip:	pop	eax
	sub	eax,.eip
	mov	ecx,0
	dec	ecx				; one byte: no REX prefix here
	mov	[eax+c32v],ecx
	mov	ecx,cs
	mov	[eax+c32v+4],ecx
	int	41h

trip32:	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax				; EFER.LME stays
	mov	ax,50h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	jmp	48h:trip16
	bits 16
trip16:	lidt	[ridt]
	mov	eax,cr0
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	tripr
rcs:	dw	0
tripr:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	sp,[realsp]
	mov	ah,0
	int	1ah
	in	al,61h
	cli
	o32 lgdt [gdtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	db	66h,0eah
rj32:	dd	tripp
	dw	40h
	bits 32
tripp:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,STK
	mov	eax,cr0
	or	eax,80000000h
	mov	cr0,eax
	db	0eah
rj64:	dd	trip64
	dw	8
	bits 64
	default rel
trip64:	mov	rax,[kbase]
	add	rax,tripup
	jmp	rax

	bits 32
	default abs
back32:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax				; paging off: long mode is off
	mov	ecx,0c0000080h
	rdmsr
	mov	[ebx+efer3],eax
	mov	eax,[ebx+efer0]
	xor	edx,edx
	wrmsr
	xor	eax,eax
	mov	cr3,eax
	mov	eax,[ebx+oldcr4]
	mov	cr4,eax
	db	0eah
jback:	dd	.f
	dw	40h
.f:	mov	ax,50h
	mov	ds,ax
	mov	es,ax
	mov	fs,ax
	mov	gs,ax
	mov	ss,ax
	jmp	48h:prot16
	bits 16
prot16:	lidt	[ridt]
	mov	eax,[oldcr0]
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	real
realcs:	dw	0
real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	fs,ax
	mov	gs,ax
	mov	ss,ax
	mov	sp,[realsp]
	mov	al,[mask1]
	out	21h,al
	mov	al,[mask2]
	out	0a1h,al
	sti
	mov	cx,[outp]
	mov	dx,outbuf
	sub	cx,dx
	mov	bx,1
	mov	ah,40h
	int	21h
	cmp	byte [state],0
	jne	.end
	mov	eax,[efer3]			; EFER after paging went off
	mov	cx,8
.h:	rol	eax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	mov	ah,2
	int	21h
	pop	ax
	loop	.h
	mov	dx,m_real
	mov	ah,9
	int	21h
.end:	mov	ax,4c00h
	int	21h

	bits 64
	default rel
hex16:	push	rcx
	mov	ecx,16
	jmp	hex
hex8:	push	rcx
	mov	ecx,8
	shl	rax,32
	jmp	hex
hex2:	push	rcx
	mov	ecx,2
	shl	rax,56
hex:	push	rax
.h:	rol	rax,4
	push	rax
	and	al,15
	add	al,'0'
	cmp	al,'9'
	jbe	.d
	add	al,7
.d:	call	putc
	pop	rax
	loop	.h
	mov	al,' '
	call	putc
	pop	rax
	pop	rcx
	ret
crlf:	push	rax
	mov	al,13
	call	putc
	mov	al,10
	call	putc
	pop	rax
	ret
putc:	push	rbx
	push	rdx
	movzx	ebx,word [outp]
	mov	rdx,[kbase]
	mov	[rdx+rbx],al
	inc	word [outp]
	pop	rdx
	pop	rbx
	ret

m_no	db 'no long mode$'
m_set	db ', EFER.LME can be set',13,10,'$'
m_gp	db ', EFER.LME: #GP',13,10,'$'
m_real	db ' real mode',13,10,'$'
m_ok	db 'STATE ok',13,10
m_bad	db 'STATE wrong',13,10
ready	db 'READY.TXT',0
	align 8
pat	dq 1122334455667788h,99aabbccddeeff00h,0123456789abcdefh,0fedcba9876543210h
	dq 0,8000000000000001h,7fffffffffffffffh,0f0f0f0f0f0f0f0fh
	dq 0808080808080808h,0909090909090909h,0a0a0a0a0a0a0a0ah,0b0b0b0b0b0b0b0bh
	dq 0c0c0c0c0c0c0c0ch,0d0d0d0d0d0d0d0dh,0e0e0e0e0e0e0e0eh,0f1f1f1f1f1f1f1fh
xpat	dd 1,2,3,4,5,6,7,80000008h,9,10,11,12,13,14,15,16,17,18,19
data	dq 00f500f500f500f5h,0600060006000600h,0ab00ab00ab00ab0h
intel:	db 0
	align 4
msrs	dd 0c0000082h,0c0000083h,0c0000100h,0c0000101h,0c0000102h,175h,176h,0
	align 8
gdt	dq 0
	dq 00209a0000000000h			; 08 64-bit code
	dq 00cf92000000ffffh			; 10 data
	dq 00cffa000000ffffh			; 18 ring 3, 32-bit code
	dq 00cff2000000ffffh			; 20 ring 3, data
	dq 0020fa0000000000h			; 28 ring 3, 64-bit code
	dq 0000890000000067h,0			; 30 TSS
	dq 00cf9a000000ffffh			; 40 32-bit code
	dq 00009a000000ffffh			; 48 16-bit code
	dq 000092000000ffffh			; 50 16-bit data
gdtr	dw 57h
	dq 0
idtr	dw 42h*16-1
	dq 0
ridt	dw 3ffh
	dd 0
outp	dw outbuf
mask1	db 0
mask2	db 0
state	db 0
bad	db 0
what	db 0
	align 8
base	dd 0
oldcr0	dd 0
oldcr4	dd 0
efer0	dd 0
efer1	dd 0
efer2	dd 0
efer3	dd 0
old13	dd 0
realsp	dw 0
	align 8
kbase	dq 0
ticks	dd 0
uflags	dd 0
c32v	dd 0,0
rsp0	dq 0
rsp0u	dq 0
rsp0k	dq 0
resume	dq 0
tsp	dq 0
tmp	dq 0,0
tss	times 68h db 0
	align 16
idt	equ $
got	equ idt+42h*16
xgot	equ got+16*8
outbuf	equ xgot+16*16
