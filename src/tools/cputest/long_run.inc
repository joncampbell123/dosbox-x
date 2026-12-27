; LONGI.COM, see gen_long.py, which puts the instructions in place of the line with TESTS below.
; nasm -dONLY=n: the registers after each run of instruction n instead (20 qwords: RAX to R15 in the order of the CPU, flags,
; error code and vector, RIP, checksum so far). -dSTATE as well: FNSAVE's x87 state and six that are 0
	cpu default
	org 100h
	bits 16
	default rel
PT	equ 200000h				; page tables
BUF	equ 300000h				; the operands
UST	equ 302000h				; RSP
EXEC	equ 310000h				; where an instruction runs
STK	equ 322000h				; the stack of this program
STKI	equ 324000h				; IST 1
%ifdef ONLY
PRINT	equ RUNS*40
%else
PRINT	equ COUNT
%endif
RUNS	equ 48

	mov	eax,80000001h
	cpuid
	bt	edx,29
	jc	.lm
	mov	dx,m_no
	mov	ah,9
	int	21h
	mov	ax,4c01h
	int	21h
.lm:	cli
	in	al,21h
	mov	[mask1],al
	in	al,0a1h
	mov	[mask2],al
	mov	al,0ffh				; no interrupts
	out	21h,al
	out	0a1h,al
	mov	ax,cs
	movzx	ebx,ax
	shl	ebx,4
	mov	[base],ebx
	lea	eax,[ebx+gdt]
	mov	[gdtr+2],eax
	add	[j32],ebx
	add	[j64],ebx
	add	[jback],ebx
	mov	eax,ebx
	mov	[gdt+48h+2],ax
	mov	[gdt+50h+2],ax
	shr	eax,16
	mov	[gdt+48h+4],al
	mov	[gdt+50h+4],al
	mov	[realcs],cs
	mov	[realsp],sp
	o32 lgdt [gdtr]
	mov	eax,cr4
	mov	[oldcr4],eax
	mov	eax,cr0
	mov	[oldcr0],eax
	or	al,1
	mov	cr0,eax
	db	66h,0eah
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
	mov	edi,PT				; the first 4 GB
	xor	eax,eax
	mov	ecx,6*1024
	rep stosd
	mov	dword [PT],PT+1007h
	mov	dword [PT+1000h],PT+2007h
%ifdef DNOW
	mov	dword [PT+800h],PT+1007h	; and again from 0ffff800000000000h
%endif
	mov	dword [PT+1008h],PT+3007h
	mov	dword [PT+1010h],PT+4007h
	mov	dword [PT+1018h],PT+5007h
	mov	edi,PT+2000h
	mov	eax,87h
.pd:	mov	[edi],eax
	add	edi,8
	add	eax,200000h
	jnc	.pd
	mov	edi,PT+2010h			; only 0 to 4 MB, the random addresses fault
	xor	eax,eax
	mov	ecx,4*1024-4
	rep stosd
	mov	eax,cr4
	or	eax,6a0h			; PAE, PGE, OSFXSR, OSXMMEXCPT
	mov	cr4,eax
	mov	eax,PT
	mov	cr3,eax
	mov	ecx,0c0000080h
	rdmsr
	or	eax,100h
	wrmsr
	mov	eax,cr0
	and	eax,0fffffff3h
	or	eax,80010022h			; paging, WP, NE, MP
	mov	cr0,eax
	db	0eah
j64:	dd	long64
	dw	8

	bits 64
	default rel
long64:	mov	esp,STK
	lea	rdi,[idt]
	lea	rsi,[stubs]
	xor	ecx,ecx
.idt:	mov	[rdi],si
	mov	dword [rdi+2],08h | (0ee01h << 16)	; IST 1
	mov	rax,rsi
	shr	rax,16
	mov	[rdi+6],ax
	and	qword [rdi+8],0
	add	rsi,16
	add	rdi,16
	inc	ecx
	cmp	ecx,34
	jb	.idt
	lea	rax,[idt]
	mov	[idtr+2],rax
	lidt	[idtr]
%ifdef DNOW
	in	al,21h				; core=kvm: DOSBox-X looks for the #UD handler when it has control
%endif
	lea	rax,[tss]
	mov	[gdt+30h+2],ax
	shr	rax,16
	mov	[gdt+30h+4],al
	mov	[gdt+30h+7],ah
	mov	qword [tss+24h],STKI
	mov	eax,30h
	ltr	ax
	lea	eax,[backc]
	mov	[tail32+1],eax
	lea	rax,[back]
	mov	[tail64+6],rax
	mov	edi,BUF				; the same contents at each start
	mov	ecx,(STKI-BUF)/8
	xor	eax,eax
	rep stosq
	fninit

	lea	rsi,[table]
	mov	[tpos],rsi
	and	dword [num],0
test1:	mov	rsi,[tpos]			; put the instruction in place
	movzx	ecx,byte [rsi]
	mov	al,[rsi+1]
	mov	[flags],al
	movzx	eax,word [rsi+2]
	not	eax
	and	eax,8d5h			; the flags that are compared
	mov	[fmask],eax
	mov	ax,[rsi+4]
	mov	[amask],ax
	mov	ax,[rsi+6]
	mov	[smask],ax
	add	rsi,8
	mov	edi,EXEC
	cld
	rep movsb
	mov	[tpos],rsi
	mov	qword [target],EXEC
	lea	rsi,[tail64]
	mov	ecx,14
	test	byte [flags],1
	jz	.t
	lea	rax,[to32]
	mov	[target],rax
	lea	rsi,[tail32]
	mov	ecx,7
.t:	rep movsb
	mov	eax,[num]
	inc	eax
	mov	rbx,9e3779b97f4a7c15h		; the random numbers depend only on the number of the instruction
	imul	rax,rbx
	mov	[seed],rax
	mov	dword [hash],0811c9dc5h
	and	dword [hash+4],0
	mov	dword [runs],RUNS

run1:	mov	ebp,BUF-128			; operands and stack
	mov	ecx,48
.f1:	call	value
	mov	[rbp],rax
	add	ebp,8
	dec	ecx
	jnz	.f1
	mov	ebp,UST-128
	mov	ecx,32
.f2:	call	value
	mov	[rbp],rax
	add	ebp,8
	dec	ecx
	jnz	.f2
	mov	ebp,EXEC+0c0h			; for RIP-relative operands
	mov	ecx,32
.f3:	call	value
	mov	[rbp],rax
	add	ebp,8
	dec	ecx
	jnz	.f3
	lea	rbp,[regs]			; registers
	xor	ecx,ecx
.r:	call	value
	bt	[amask],cx
	jnc	.na
	call	rng				; an address, 1 of 8 not aligned
	mov	edx,eax
	shr	edx,8
	and	edx,7
	test	al,7
	jz	.un
	test	byte [flags],2
	jnz	.al
	test	al,8
	jnz	.un
.al:	xor	edx,edx
.un:	lea	eax,[rdx+BUF]
	test	byte [flags],8			; address size prefix: anything above it
	jz	.set
	call	.hi
	jmp	.set
.na:	bt	[smask],cx
	jnc	.nx
	call	rng
	and	eax,15
	sub	rax,4
	test	byte [flags],8
	jz	.set
	mov	eax,eax
	call	.hi
	jmp	.set
.hi:	mov	r8,rax
	call	rng
	shl	rax,32
	or	rax,r8
	ret
.nx:	cmp	ecx,1
	jne	.set
	test	byte [flags],32			; a small count
	jz	.set
	call	rng
	and	eax,7
.set:	mov	[rbp+rcx*8],rax
	inc	ecx
	cmp	ecx,16
	jb	.r
	mov	qword [regs+32],UST
	call	value
	and	eax,8d5h
	or	eax,2
	mov	ebx,eax
	call	rng
	and	eax,400h
	test	byte [flags],16			; direction flag
	jz	.nd
	or	ebx,eax
.nd:	mov	[rfl],rbx
	test	byte [flags],2
	jz	.ns
	lea	rbp,[xmms]
	mov	ecx,32
.x:	call	value
	mov	[rbp+rcx*8-8],rax
	dec	ecx
	jnz	.x
	call	rng				; rounding, flush to zero
	and	eax,0e000h
	or	eax,1f80h
	mov	[mxcsr],eax
	ldmxcsr	[mxcsr]
	%assign i 0
	%rep 16
	movdqu	xmm %+ i,[xmms+i*16]
	%assign i i+1
	%endrep
.ns:	test	byte [flags],64
	jz	.nf
	call	x87_make
.nf:	mov	qword [vec],-1
	and	qword [vip],0
	mov	eax,10h				; for compatibility mode
	mov	ds,eax
	mov	es,eax
	mov	ss,eax
	push	qword [rfl]
	popfq
	mov	rax,[regs]
	mov	rcx,[regs+8]
	mov	rdx,[regs+16]
	mov	rbx,[regs+24]
	mov	rsp,[regs+32]
	mov	rbp,[regs+40]
	mov	rsi,[regs+48]
	mov	rdi,[regs+56]
	%assign i 8
	%rep 8
	mov	r %+ i,[regs+i*8]
	%assign i i+1
	%endrep
	test	byte [abs EXEC+0fffh],0		; nothing, for the TLB
	push	qword [rfl]
	popfq
	mov	rsp,[regs+32]
	mov	qword [regs+32],0
	jmp	[target]
to32:	jmp	far dword [target32]

exception:					; vector, error code, RIP, CS, RFLAGS, RSP, SS
	mov	[regs],rax
	pop	rax
	mov	[vec],rax
	pop	rax
	shl	rax,32
	or	[vec],rax
	pop	rax
	sub	rax,EXEC
	mov	[vip],rax
	pop	rax
	pop	rax
	mov	[rfl],rax
	pop	rax
	mov	[regs+32],rax
	jmp	saved

backc:						; from compatibility mode: the same
back:	mov	[regs],rax
	mov	[regs+32],rsp
	mov	esp,STK
	pushfq
	pop	rax
	mov	[rfl],rax
saved:	mov	[regs+8],rcx
%ifdef DNOW
	mov	rax,cr0				; LONG3D.COM changes these
	and	al,0f3h
	or	al,2
	mov	cr0,rax
	xor	eax,eax
	mov	dr7,rax
%endif
	mov	[regs+16],rdx
	mov	[regs+24],rbx
	mov	[regs+40],rbp
	mov	[regs+48],rsi
	mov	[regs+56],rdi
	%assign i 8
	%rep 8
	mov	[regs+i*8],r %+ i
	%assign i i+1
	%endrep
	mov	esp,STK
	cld
	test	byte [flags],2
	jz	.ns
	stmxcsr	[mxcsr]
	%assign i 0
	%rep 16
	movdqu	[xmms+i*16],xmm %+ i
	%assign i i+1
	%endrep
.ns:	test	byte [flags],64
	jz	.nf
	call	x87_save
.nf:	mov	eax,[rfl]			; checksum
	and	eax,[fmask]
	mov	[rfl],rax
	test	byte [flags],1
	jz	.n32
	lea	rdx,[regs]
	mov	ecx,15				; compatibility mode: what the upper halves have then is not defined
.c:	and	dword [rdx+rcx*8+4],0
	dec	ecx
	jns	.c
.n32:	mov	r8,[hash]
	mov	r9,100000001b3h
	lea	rsi,[regs]
	mov	ecx,19				; registers, flags, vector, RIP
	call	sum
	mov	esi,BUF-128
	mov	ecx,48
	call	sum
	mov	esi,UST-128
	mov	ecx,32
	call	sum
	mov	esi,EXEC+0c0h
	mov	ecx,32
	call	sum
	test	byte [flags],2
	jz	.nx
	lea	rsi,[xmms]
	mov	ecx,33
	call	sum
.nx:	test	byte [flags],64
	jz	.nh
	lea	rsi,[x87s]
	mov	ecx,14
	call	sum
.nh:	mov	[hash],r8
%ifdef ONLY
	cmp	dword [num],ONLY
	jne	.no
	mov	eax,RUNS
	sub	eax,[runs]
	imul	eax,160
	lea	rdi,[results]
	add	rdi,rax
%ifdef STATE
	lea	rsi,[x87s]
%else
	lea	rsi,[regs]
%endif
	mov	ecx,20
	rep movsq
.no:
%endif
	dec	dword [runs]
	jnz	run1
	mov	rax,[hash]
	mov	rcx,rax
	shr	rcx,32
	xor	eax,ecx
	mov	ecx,[num]
	lea	rdx,[results]
%ifndef ONLY
	mov	[rdx+rcx*4],eax
%endif
	inc	ecx
	mov	[num],ecx
	cmp	ecx,COUNT
	jb	test1
	jmp	leave

sum:	lodsq
	xor	r8,rax
	imul	r8,r9
	mov	rax,r8
	shr	rax,29
	xor	r8,rax
	dec	ecx
	jnz	sum
	ret

; a random state of the x87: with four values and all exceptions masked. With FAULTS other registers can be the empty ones, and
; some of the time an exception is not masked. With UNMASKED it is some of overflow, underflow and precision that are not, and
; the values are near the limits of the formats more often
x87_make:
	lea	rbp,[x87s]
	xor	eax,eax
	mov	ecx,14
.z:	mov	[rbp+rcx*8-8],rax
	dec	ecx
	jnz	.z
	call	rng				; control word
	mov	ecx,eax
	and	eax,0f00h			; rounding and precision
	mov	edx,eax
	and	edx,300h
	cmp	edx,100h
	jne	.pc
	or	ah,3
.pc:	or	eax,7fh
%ifdef UNMASKED
	shr	ecx,16
	and	ecx,38h
	xor	eax,ecx
	jmp	.cw
%endif
	shr	ecx,16
	test	cl,7
	jnz	.cw
	test	cl,8
	jz	.dc
%ifndef FAULTS
	jmp	.cw
%endif
	shr	ecx,4				; one that is not masked
	and	ecx,3
	jz	.dc
	dec	ecx				; not the ones that come after the result: DOSBox-X does not store it then
	btr	eax,ecx
	jmp	.cw
.dc:	mov	eax,37fh
.cw:	mov	[rbp],eax
	call	rng				; status word: TOP, condition codes, no exceptions or the inexact one
	and	eax,7f00h
	mov	ecx,eax
	test	ah,1
	jz	.pe
	bt	dword [rbp],5
	jnc	.pe
	or	al,20h
.pe:	mov	[rbp+4],eax
	shr	ecx,11
	and	ecx,7
	mov	ebx,0ff00h			; the tags
	call	rng
%ifndef FAULTS
	jmp	.tg
%endif
	test	al,7
	jnz	.tg
	shr	rax,8
	movzx	ebx,ax
	mov	edx,ebx				; only valid or empty
	and	edx,5555h
	add	edx,edx
	and	ebx,0aaaah
	and	ebx,edx
	mov	edx,ebx
	shr	edx,1
	or	ebx,edx
.tg:	add	ecx,ecx
	rol	bx,cl
	mov	[rbp+8],ebx
	lea	rbp,[x87s+28]
	mov	ebx,8
.v:	call	rng				; the values
	mov	ecx,eax
	and	ecx,15
	shr	rax,8
	mov	edx,eax
	and	edx,31
	add	edx,3fffh-8			; the exponent
%ifdef UNMASKED
	mov	r8,rax
	shr	r8,40
	and	r8d,15
	lea	r9,[.exp]
	add	edx,[r9+r8*4]
%endif
	shr	eax,8
	and	eax,8000h
	or	edx,eax				; the sign
	push	rdx
	call	rng
	pop	rdx
	cmp	ecx,2
	jb	.zero
	je	.inf
	cmp	ecx,4
	jb	.nan
	je	.den
	cmp	ecx,8
	jae	.nr
	and	eax,3				; a small number, often an integer
	ror	rax,2
	jmp	.nr
.nan:	or	edx,7fffh			; or another one that is invalid
	jmp	.st
.zero:	xor	eax,eax
	and	edx,8000h
	jmp	.st
.inf:	xor	eax,eax
	or	edx,7fffh
.nr:	bts	rax,63
	jmp	.st
.den:	shr	rax,3
	and	edx,8001h
.st:	mov	[rbp],rax
	mov	[rbp+8],dx
	add	rbp,10
	dec	ebx
	jnz	.v
	lea	rbp,[regs]
	frstor	[x87s]
	ret
%ifdef UNMASKED
	align	4
.exp:	dd	0,0,0,0,0,0,-3ff6h,-3ff6h,-3fd0h,3fe0h,3fe0h,3fc0h,-126,126,-1022,1022
%endif
; the state after it. Registers that are empty do not count
x87_save:
	fnsave	[x87s]
	lea	rdx,[x87s]
%ifndef POINTERS
	xor	eax,eax				; the last instruction and operand: core=kvm has what the host stores
	mov	[rdx+12],rax
	mov	[rdx+20],rax
%endif
	and	word [rdx+2],0			; DOSBox-X does not set these reserved words
	and	word [rdx+6],0
	and	word [rdx+10],0
	mov	ecx,[rdx+4]
	shr	ecx,11
	and	ecx,7
	add	ecx,ecx
	mov	ebx,[rdx+8]
	ror	bx,cl
	mov	ecx,8
	add	rdx,28
.r:	mov	eax,ebx
	and	eax,3
	cmp	eax,3
	jne	.u
	and	qword [rdx],0
	and	word [rdx+8],0
.u:	shr	ebx,2
	add	rdx,10
	dec	ecx
	jnz	.r
	ret

rng:	mov	rax,[seed]
	mov	rdx,rax
	shl	rdx,13
	xor	rax,rdx
	mov	rdx,rax
	shr	rdx,7
	xor	rax,rdx
	mov	rdx,rax
	shl	rdx,17
	xor	rax,rdx
	mov	[seed],rax
	ret
value:	call	rng				; random, an edge value, or a small one
	mov	edx,eax
	and	edx,15
	cmp	edx,5
	jae	.r
	test	byte [flags],4
	jnz	.f
	cmp	edx,4
	je	.s
	shr	eax,8
	and	eax,15
	lea	rdx,[edges]
	mov	rax,[rdx+rax*8]
.r:	test	byte [flags],4			; floating point: more edge values
	jz	.ret
	cmp	edx,11
	ja	.ret
.f:	shr	eax,8
	and	eax,31
	lea	rdx,[floats]
	mov	rax,[rdx+rax*8]
.ret:	ret
.s:	shr	eax,8
	movzx	eax,al
	ret

	align 16
stubs:
%assign v 0
%rep 34
	align 16
	%if v = 8 || (v >= 10 && v <= 14) || v = 17
	%else
	push	0
	%endif
	push	v
	jmp	exception
%assign v v+1
%endrep

leave:	xor	eax,eax
	mov	esp,STK
	mov	ecx,0c0000100h
	xor	edx,edx
	wrmsr
	mov	ebx,[base]
	mov	esp,STK
	lea	rax,[rbx+back32]
	push	40h
	push	rax
	o64 retf
	bits 32
	default abs
back32:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax
	mov	ecx,0c0000080h
	rdmsr
	and	ah,0feh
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
	cld
	xor	si,si				; number and checksum
.line:	mov	di,line
	movzx	eax,si
	mov	cx,4
	shl	eax,16
	call	hex
	mov	al,' '
	stosb
	mov	bx,si
	shl	bx,2
	mov	eax,[results+bx]
	mov	cx,8
	call	hex
	mov	ax,0a0dh
	stosw
	mov	dx,line
	mov	cx,15
	mov	bx,1
	mov	ah,40h
	int	21h
	inc	si
	cmp	si,PRINT
	jb	.line
	mov	ax,4c00h
	int	21h
hex:	rol	eax,4
	push	ax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	stosb
	pop	ax
	loop	hex
	ret

m_no	db 'no long mode',13,10,'$'
	align 8
edges	dq 0,-1,1,8000000000000000h,7fffffffffffffffh,80000000h,7fffffffh,0ffffffff80000000h
	dq 8000h,7fffh,80h,7fh,0ffffffffh,100000000h,0ffff8000h,5555555555555555h
floats	dq 0.0,-0.0,1.0,-1.0,1.5,2147483647.0,2147483648.0,-2147483648.0
	dq -2147483649.0,9223372036854774784.0,9223372036854775808.0,-9223372036854775808.0,1.0e300,1.0e-300,0.1,-2.5
	dq 7ff0000000000000h,0fff0000000000000h,7ff8000000000001h,7ff4000000000000h,0000000000000001h,8010000000000000h
	dd 1.0,-1.0,0.5,1.0e10,1.0e19,9.3e18,3.0e38,1.0e-38,7f800000h,0ff800000h,7fc00001h,7fa00000h,1,80000001h,2.5,3.5
	dd 0.0,-0.0,123456.7,-9.2e18
	align 8
gdt	dq 0
	dq 00209a0000000000h			; 08 64-bit code
	dq 00cf92000000ffffh			; 10 data
	dq 00cffa000000ffffh,00cff2000000ffffh,0020fa0000000000h
	dq 0000890000000067h,0			; 30 TSS
	dq 00cf9a000000ffffh			; 40 32-bit code
	dq 00009a000000ffffh			; 48 16-bit code
	dq 000092000000ffffh			; 50 16-bit data
gdtr	dw 57h
	dq 0
idtr	dw 34*16-1
	dq 0
ridt	dw 3ffh
	dd 0
tail64	db 0ffh,25h				; JMP [RIP]
	dd 0
	dq 0
tail32	db 0eah					; JMP 8:backc
	dd 0
	dw 8
	align 8
target	dq 0
target32 dd EXEC
	dw 40h
%TESTS%
	align 8
base	dd 0
oldcr0	dd 0
oldcr4	dd 0
realsp	dw 0
mask1	db 0
mask2	db 0

	absolute $
	alignb 16
xmms	resb 256
mxcsr	resq 1
regs	resq 16
rfl	resq 1
vec	resq 1
vip	resq 1
hash	resq 1
seed	resq 1
tpos	resq 1
x87s	resq 20
num	resd 1
runs	resd 1
fmask	resd 1
amask	resw 1
smask	resw 1
flags	resb 1
line	resb 16
	alignb 8
tss	resb 68h
	alignb 16
idt	resb 34*16
results	resd PRINT
