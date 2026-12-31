; Error code of page faults for many instructions with a memory operand: on a not present page (first
; number) and on a read-only one (second number, CR0.WP set), "-" for no fault, "U" for #UD. The CPU reports a write
; (2, 3) for an instruction that reads and then writes its operand, and a read (0) if it only reads.
; Then the same with 16-bit addresses and a segment prefix, operands across two pages, and code whose
; next byte is on the not present page (0, a read).
; The lines after these are results of ARPL, shifts by a count that is a multiple of 32, and CMPXCHG:
; the dword in memory, EAX, and the flags, with all of them set and clear before.
; nasm -f bin -o PFERR.COM pferr.asm. Plain DOS (real mode, no EMM386), 4 MB, 486 or later.
	cpu p4
	org 100h
PAGE	equ 201000h		; the page that comes and goes
M	equ PAGE+10h		; the operand
PTE	equ PTAB+PAGE/1024
PDIR	equ 300000h
PTAB	equ 301000h

%macro T 2+			; name, instruction. EBP and ESI point to the operand, FS:SI too
	jmp	%%go
%%n:	db	%1,0
%%c:	%2
	ret
%%go:	mov	eax,%%n
	mov	edx,%%c
	call	near case
%endmacro

%macro R 2+			; name, instruction. The operand is 12345670h in memory, EAX is 9ABCDE01h
	jmp	%%go
%%n:	db	%1,0
%%c:	%2
	ret
%%go:	mov	eax,%%n
	mov	edx,%%c
	call	near rcase
%endmacro

	bits 16
	in	al,92h			; A20
	or	al,2
	and	al,0feh
	out	92h,al
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[base],eax
	mov	[gdt+8+2],eax
	mov	byte [gdt+8+5],9ah
	mov	[gdt+18h+2],eax
	mov	byte [gdt+18h+5],9ah
	mov	ebx,eax
	add	eax,gdt
	mov	[gdtr+2],eax
	lea	eax,[ebx+idt]
	mov	[idtr+2],eax
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm32

	bits 32
pm32:	mov	ax,10h			; flat data
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	esp,310000h
	cld
	mov	edi,PDIR
	xor	eax,eax
	mov	ecx,1024
	rep	stosd
	mov	dword [PDIR],PTAB+3
	mov	edi,PTAB		; the first 4 MB, 1:1
	mov	eax,3
	mov	ecx,1024
.pt:	stosd
	add	eax,1000h
	loop	.pt
	mov	eax,PDIR
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80010000h		; PG, WP
	mov	cr0,eax
	jmp	$+2

	pushfd				; CPUID (EFLAGS.ID) with SSE: CR4.OSFXSR
	pop	eax
	mov	ecx,eax
	xor	eax,200000h
	push	eax
	popfd
	pushfd
	pop	eax
	xor	eax,ecx
	test	eax,200000h
	jz	.nosse
	push	ebx
	mov	eax,1
	cpuid
	pop	ebx
	test	edx,2000000h
	jz	.nosse
	mov	eax,cr4
	or	eax,200h
	mov	cr4,eax
.nosse:
	fninit
	lea	edi,[ebx+results]
	mov	ax,30h			; FS: base 200000h, 64 KB
	mov	fs,ax
	T "add dword [ebp],1",add dword [ebp],1
	T "add [ebp],cl",add [ebp],cl
	T "or word [ebp],1",or word [ebp],1
	T "adc [ebp],ecx",adc [ebp],ecx
	T "sbb byte [ebp],1",sbb byte [ebp],1
	T "and [ebp],cx",and [ebp],cx
	T "sub dword [ebp],ecx",sub dword [ebp],ecx
	T "xor dword [ebp],0",xor dword [ebp],0
	T "cmp dword [ebp],1",cmp dword [ebp],1
	T "cmp [ebp],ecx",cmp [ebp],ecx
	T "test [ebp],ecx",test [ebp],ecx
	T "test byte [ebp],1",test byte [ebp],1
	T "add ecx,[ebp]",add ecx,[ebp]
	T "mov ecx,[ebp]",mov ecx,[ebp]
	T "mov [ebp],ecx",mov [ebp],ecx
	T "mov byte [ebp],1",mov byte [ebp],1
	T "xchg [ebp],ecx",xchg [ebp],ecx
	T "xchg [ebp],cl",xchg [ebp],cl
	T "inc dword [ebp]",inc dword [ebp]
	T "dec byte [ebp]",dec byte [ebp]
	T "inc word [ebp]",inc word [ebp]
	T "not dword [ebp]",not dword [ebp]
	T "neg byte [ebp]",neg byte [ebp]
	T "mul dword [ebp]",mul dword [ebp]
	T "push dword [ebp]; pop ecx",call .c24
	jmp	.d24
.c24:	push dword [ebp]
	pop ecx
	ret
.d24:
	T "push ecx; pop dword [ebp]",call .c25
	jmp	.d25
.c25:	push ecx
	pop dword [ebp]
	ret
.d25:
	T "shl dword [ebp],1",shl dword [ebp],1
	T "shr byte [ebp],3",shr byte [ebp],3
	T "sar word [ebp],cl",sar word [ebp],cl
	T "rol dword [ebp],cl",rol dword [ebp],cl
	T "rcr byte [ebp],1",rcr byte [ebp],1
	T "shl dword [ebp],0",shl dword [ebp],0
	T "xor cl,cl; shl dword [ebp],cl",call .c32
	jmp	.d32
.c32:	xor cl,cl
	shl dword [ebp],cl
	ret
.d32:
	T "xor cl,cl; rcl byte [ebp],cl",call .c33
	jmp	.d33
.c33:	xor cl,cl
	rcl byte [ebp],cl
	ret
.d33:
	T "shld [ebp],edx,3",shld [ebp],edx,3
	T "shrd [ebp],dx,cl",shrd [ebp],dx,cl
	T "xor cl,cl; shld [ebp],edx,cl",call .c36
	jmp	.d36
.c36:	xor cl,cl
	shld [ebp],edx,cl
	ret
.d36:
	T "shld [ebp],edx,0",shld [ebp],edx,0
	T "shrd [ebp],dx,0",shrd [ebp],dx,0
	T "bt dword [ebp],3",bt dword [ebp],3
	T "bt [ebp],ecx",bt [ebp],ecx
	T "bts dword [ebp],3",bts dword [ebp],3
	T "btr [ebp],ecx",btr [ebp],ecx
	T "btc word [ebp],3",btc word [ebp],3
	T "mov ecx,-31; bts [ebp+4],ecx",call .c42
	jmp	.d42
.c42:	mov ecx,-31
	bts [ebp+4],ecx
	ret
.d42:
	T "mov ecx,8000h; btr [ebp-1000h],ecx",call .c43
	jmp	.d43
.c43:	mov ecx,8000h
	btr [ebp-1000h],ecx
	ret
.d43:
	T "mov cx,-20; btc [ebp+4],cx",call .c44
	jmp	.d44
.c44:	mov cx,-20
	btc [ebp+4],cx
	ret
.d44:
	T "cmpxchg [ebp],ecx",cmpxchg [ebp],ecx
	T "mov al,1; cmpxchg [ebp],cl",call .c46
	jmp	.d46
.c46:	mov al,1
	cmpxchg [ebp],cl
	ret
.d46:
	T "cmpxchg [ebp],cx",cmpxchg [ebp],cx
	T "xadd [ebp],ecx",xadd [ebp],ecx
	T "xadd [ebp],cl",xadd [ebp],cl
	T "setz byte [ebp]",setz byte [ebp]
	T "lock add dword [ebp],1",lock add dword [ebp],1
	T "lock xadd [ebp],cl",lock xadd [ebp],cl
	T "arpl [ebp],cx",arpl [ebp],cx
	T "mov ecx,3; arpl [ebp],cx",call .c54
	jmp	.d54
.c54:	mov ecx,3
	arpl [ebp],cx
	ret
.d54:
	T "arpl [ebp],ax",arpl [ebp],ax
	T "movzx ecx,byte [ebp]",movzx ecx,byte [ebp]
	T "bsf ecx,[ebp]",bsf ecx,[ebp]
	T "imul ecx,[ebp]",imul ecx,[ebp]
	T "stc; cmovc ecx,[ebp]",call .c58
	T "clc; cmovc ecx,[ebp]",call .c59
	jmp	.d58
.c58:	stc
	cmovc ecx,[ebp]
	ret
.c59:	clc
	cmovc ecx,[ebp]
	ret
.d58:
	T "lodsd",lodsd
	T "mov edi,M+20h; movsd",call .c60
	jmp	.d60
.c60:	mov edi,M+20h
	movsd
	ret
.d60:
	T "mov edi,ebp; mov esi,PDIR; movsd",call .c61
	jmp	.d61
.c61:	mov edi,ebp
	mov esi,PDIR
	movsd
	ret
.d61:
	T "mov edi,ebp; stosb",call .c62
	jmp	.d62
.c62:	mov edi,ebp
	stosb
	ret
.d62:
	T "mov edi,ebp; scasb",call .c63
	jmp	.d63
.c63:	mov edi,ebp
	scasb
	ret
.d63:
	T "fld dword [ebp]; fstp st0",call .c64
	jmp	.d64
.c64:	fld dword [ebp]
	fstp st0
	ret
.d64:
	T "fldz; fstp dword [ebp]",call .c65
	jmp	.d65
.c65:	fldz
	fstp dword [ebp]
	ret
.d65:
	T "fnstcw [ebp]",fnstcw [ebp]
	T "sgdt [ebp]",sgdt [ebp]
	T "mov eax,4; inc dword [ebp+eax*2-8]",call .c68
	jmp	.d68
.c68:	mov eax,4
	inc dword [ebp+eax*2-8]
	ret
.d68:
	T "mov edx,M/4; neg dword [edx*4]",call .c69
	jmp	.d69
.c69:	mov edx,M/4
	neg dword [edx*4]
	ret
.d69:
	T "dec dword [M]",dec dword [M]
	T "push ebp; mov ebp,esp; mov ebp,[ebp]; xor dword [ebp],1; pop ebp",call .c71
	jmp	.d71
.c71:	push ebp
	mov ebp,esp
	mov ebp,[ebp]
	xor dword [ebp+1000h-1000h],1
	pop ebp
	ret
.d71:
	T "xor eax,eax; not byte [esi+eax+4]",call .c72
	jmp	.d72
.c72:	xor eax,eax
	not byte [esi+eax+4]
	ret
.d72:
	T "inc dword [fs:bx+si-20h]",inc dword [fs:bx+si-20h]
	T "add [fs:si],cl",add [fs:si],cl
	T "neg word [fs:M-200000h]",neg word [word fs:M-200000h]
	T "cmp [fs:si],cl",cmp [fs:si],cl
	T "mov bp,si; dec byte [fs:bp+4]",call .c77
	jmp	.d77
.c77:	mov bp,si
	dec byte [fs:bp+4]
	ret
.d77:
	T "mov cx,-31; bts [fs:si+4],cx",call .c78
	jmp	.d78
.c78:	mov cx,-31
	bts [fs:si+4],cx
	ret
.d78:
	T "inc dword [PAGE-2]",inc dword [PAGE-2]
	T "cmp dword [PAGE-2],0",cmp dword [PAGE-2],0
	T "xchg cx,[PAGE-1]",xchg cx,[PAGE-1]
	T "add word [PAGE-1],1",add word [PAGE-1],1
	; MMX and SSE, "U" without them
	T "movq mm0,[ebp]",movq mm0,[ebp]
	T "movq [ebp],mm0",movq [ebp],mm0
	T "movd mm0,[ebp]",movd mm0,[ebp]
	T "movd [ebp],mm0",movd [ebp],mm0
	T "paddb mm0,[ebp]",paddb mm0,[ebp]
	T "psllw mm0,[ebp]",psllw mm0,[ebp]
	T "movntq [ebp],mm0",movntq [ebp],mm0
	T "pinsrw mm0,[ebp],1",pinsrw mm0,[ebp],1
	T "movups xmm0,[ebp]",movups xmm0,[ebp]
	T "movups [ebp],xmm0",movups [ebp],xmm0
	T "movaps [ebp],xmm0",movaps [ebp],xmm0
	T "movss xmm0,[ebp]",movss xmm0,[ebp]
	T "movss [ebp],xmm0",movss [ebp],xmm0
	T "movhps [ebp],xmm0",movhps [ebp],xmm0
	T "addps xmm0,[ebp]",addps xmm0,[ebp]
	T "cvtpi2ps xmm0,[ebp]",cvtpi2ps xmm0,[ebp]
	T "ucomiss xmm0,[ebp]",ucomiss xmm0,[ebp]
	T "stmxcsr [ebp]",stmxcsr [ebp]
	T "movq [fs:si],mm0",movq [fs:si],mm0
	T "movq mm0,[PAGE-7]",movq mm0,[PAGE-7]
	T "movq [PAGE-7],mm0",movq [PAGE-7],mm0
	T "movq [PAGE-1],mm0",movq [PAGE-1],mm0
	T "movups xmm0,[PAGE-9]",movups xmm0,[PAGE-9]
	T "movups [PAGE-9],xmm0",movups [PAGE-9],xmm0
	T "movups [PAGE-1],xmm0",movups [PAGE-1],xmm0
	jmp	fetch

; EAX: name, EDX: code
case:	mov	[edi],eax
	mov	ecx,2
	mov	dword [ebx+pte],PAGE+2
once:	push	ecx
	push	edx
	mov	dword [PTE],PAGE+3
	mov	eax,cr3
	mov	cr3,eax
	mov	dword [M],0
	mov	eax,[ebx+pte]
	mov	[PTE],eax
	mov	eax,cr3
	mov	cr3,eax
	mov	dword [ebx+err],80h	; no fault
	push	ebx
	push	edi
	mov	ebp,M
	mov	esi,M
	push	edx
	xor	eax,eax
	mov	ecx,5
	mov	edx,12345678h
	pop	dword [ebx+target]
	push	ebx
	mov	eax,[ebx+target]
	mov	[ebx+oldesp],esp
	mov	ebx,20h
	push	dword case_end
	push	eax
	xor	eax,eax
	ret
case_end:
	pop	ebx
	pop	edi
	pop	ebx
	mov	eax,[ebx+err]
	pop	edx
	pop	ecx
	mov	[edi+ecx+3],al
	mov	dword [ebx+pte],PAGE+1
	dec	ecx
	jnz	near once
	add	edi,8
	ret

; ADD DWORD [ESI],1 with its last byte on the page that is not present, copied through the alias
fetch:	mov	dword [ebx+err],80h
	mov	dword [PTE],PAGE+3
	mov	eax,cr3
	mov	cr3,eax
	mov	dword [PAGE-2],0CB010683h	; 83 06 01, RETF
	mov	esi,302000h
	mov	dword [PTE],PAGE
	mov	cr3,eax
	call	far [ebx+flat]
	mov	al,[ebx+err]
	mov	[edi+5],al
	mov	byte [edi+4],80h
	mov	dword [edi],m_fetch
	mov	dword [edi+8],0

	lea	edi,[ebx+results2]
	R "arpl [ebp],cx",arpl [ebp],cx
	R "arpl [ebp],dx",arpl [ebp],dx
	R "arpl ax,cx",arpl ax,cx
	R "arpl ax,dx",arpl ax,dx
	R "o16 arpl [ebp],cx",o16 arpl [ebp],cx
	R "o16 arpl [ebp],dx",o16 arpl [ebp],dx
	R "o16 arpl ax,cx",o16 arpl ax,cx
	R "o16 arpl ax,dx",o16 arpl ax,dx
	R "shl dword [ebp],0",shl dword [ebp],0
	R "shl dword [ebp],32",shl dword [ebp],32
	R "shl word [ebp],32",shl word [ebp],32
	R "shr byte [ebp],32",shr byte [ebp],32
	R "rol dword [ebp],32",rol dword [ebp],32
	R "rcr word [ebp],0",rcr word [ebp],0
	R "shl eax,0",shl eax,0
	R "shl eax,32",shl eax,32
	R "sar ax,32",sar ax,32
	R "shr al,32",shr al,32
	R "shl ah,32",shl ah,32
	R "rol eax,32",rol eax,32
	R "ror ax,32",ror ax,32
	R "rcl al,32",rcl al,32
	R "shld eax,ecx,0",shld eax,ecx,0
	R "shld eax,ecx,32",shld eax,ecx,32
	R "shrd ax,cx,32",shrd ax,cx,32
	R "shld [ebp],ecx,32",shld [ebp],ecx,32
	R "shrd [ebp],cx,0",shrd [ebp],cx,0
	R "shld [ebp],ecx,cl",shld [ebp],ecx,cl
	R "shrd ax,cx,cl",shrd ax,cx,cl
	R "shl dword [ebp],cl",shl dword [ebp],cl
	R "sar ax,cl",sar ax,cl
	R "cmp edx,ecx; shl eax,32",call .r31
	jmp	.s31
.r31:	cmp edx,ecx
	shl eax,32
	ret
.s31:
	R "cmp edx,ecx; shl dword [ebp],32",call .r32
	jmp	.s32
.r32:	cmp edx,ecx
	shl dword [ebp],32
	ret
.s32:
	R "add dl,cl; shr ax,0",call .r33
	jmp	.s33
.r33:	add dl,cl
	shr ax,0
	ret
.s33:
	R "inc edx; rol al,32",call .r34
	jmp	.s34
.r34:	inc edx
	rol al,32
	ret
.s34:
	R "cmp edx,ecx; shr al,32",call .r35
	jmp	.s35
.r35:	cmp edx,ecx
	shr al,32
	ret
.s35:
	R "cmp edx,ecx; shld eax,ecx,32",call .r36
	jmp	.s36
.r36:	cmp edx,ecx
	shld eax,ecx,32
	ret
.s36:
	R "cmpxchg [ebp],cl",cmpxchg [ebp],cl
	R "mov al,70h; cmpxchg [ebp],cl",call .r101
	jmp	.s101
.r101:	mov al,70h
	cmpxchg [ebp],cl
	ret
.s101:
	R "cmpxchg [ebp],cx",cmpxchg [ebp],cx
	R "mov ax,5670h; cmpxchg [ebp],cx",call .r103
	jmp	.s103
.r103:	mov ax,5670h
	cmpxchg [ebp],cx
	ret
.s103:
	R "cmpxchg [ebp],ecx",cmpxchg [ebp],ecx
	R "mov eax,[ebp]; cmpxchg [ebp],ecx",call .r105
	jmp	.s105
.r105:	mov eax,[ebp]
	cmpxchg [ebp],ecx
	ret
.s105:
	R "mov al,70h; cmpxchg [ebp],ah",call .r106
	jmp	.s106
.r106:	mov al,70h
	cmpxchg [ebp],ah
	ret
.s106:
	R "cmpxchg ah,cl",cmpxchg ah,cl
	R "cmpxchg al,cl",cmpxchg al,cl
	R "cmpxchg ax,cx",cmpxchg ax,cx
	R "cmpxchg eax,ecx",cmpxchg eax,ecx
	R "cmpxchg cl,dl; mov [ebp],ecx",call .r111
	jmp	.s111
.r111:	cmpxchg cl,dl
	mov [ebp],ecx
	ret
.s111:
	R "mov al,cl; cmpxchg cl,dl; mov [ebp],ecx",call .r112
	jmp	.s112
.r112:	mov al,cl
	cmpxchg cl,dl
	mov [ebp],ecx
	ret
.s112:
	R "mov al,ch; cmpxchg ch,dl; mov [ebp],ecx",call .r113
	jmp	.s113
.r113:	mov al,ch
	cmpxchg ch,dl
	mov [ebp],ecx
	ret
.s113:
	R "cmpxchg cx,dx; mov [ebp],ecx",call .r114
	jmp	.s114
.r114:	cmpxchg cx,dx
	mov [ebp],ecx
	ret
.s114:
	R "mov ax,cx; cmpxchg cx,dx; mov [ebp],ecx",call .r115
	jmp	.s115
.r115:	mov ax,cx
	cmpxchg cx,dx
	mov [ebp],ecx
	ret
.s115:
	R "cmpxchg ecx,edx; mov [ebp],ecx",call .r116
	jmp	.s116
.r116:	cmpxchg ecx,edx
	mov [ebp],ecx
	ret
.s116:
	R "mov eax,ecx; cmpxchg ecx,edx; mov [ebp],ecx",call .r117
	jmp	.s117
.r117:	mov eax,ecx
	cmpxchg ecx,edx
	mov [ebp],ecx
	ret
.s117:
	R "lock cmpxchg [ebp],cl",lock cmpxchg [ebp],cl
	R "mov ax,5670h; lock cmpxchg [ebp],dx",call .r119
	jmp	.s119
.r119:	mov ax,5670h
	lock cmpxchg [ebp],dx
	ret
.s119:
	R "mov al,56h; cmpxchg [ebp+1],dl",call .r120
	jmp	.s120
.r120:	mov al,56h
	cmpxchg [ebp+1],dl
	ret
.s120:
	mov	dword [edi],0
	jmp	finish

; EAX: name, EDX: code
rcase:	mov	[edi],eax
	mov	[ebx+target],edx
	mov	dword [ebx+pte],8D7h	; flags
	call	near rrun
	mov	[edi+12],edx
	mov	dword [ebx+pte],2
	call	near rrun
	mov	[edi+14],dx
	add	edi,16
	ret
rrun:	mov	dword [M],12345670h
	mov	ebp,M
	mov	eax,9ABCDE01h
	mov	ecx,60h			; RPL 0, count 0
	mov	edx,63h			; RPL 3
	push	dword [ebx+pte]
	popfd
	call	near [ebx+target]
	pushfd
	pop	edx
	and	edx,8D5h
	mov	[edi+8],eax
	mov	eax,[M]
	mov	[edi+4],eax
	ret

finish:	mov	eax,cr0
	and	eax,7ffeffffh
	mov	cr0,eax
	jmp	18h:rm16

; the CPU (or the core) does not have the instruction: U
ud:	mov	ebx,[cs:base]
	mov	dword [ebx+err],65h
	mov	esp,[cs:oldesp]
	jmp	case_end

; page fault: keep the first error code, make the page present and writable
pf:	push	eax
	push	ebx
	mov	ebx,[cs:base]
	cmp	dword [ebx+err],80h
	jne	.n
	mov	eax,[esp+8]
	mov	[ebx+err],eax
.n:	mov	dword [PTE],PAGE+3
	mov	eax,cr3
	mov	cr3,eax
	pop	ebx
	pop	eax
	add	esp,4
	iretd

	bits 16
rm16:	mov	ax,28h			; real mode limits
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	real
retcs:	dw	0
real:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	lidt	[rmidt]
	mov	ss,[oldss]
	mov	sp,[oldsp]
	sti
	mov	di,results
	cld
.line:	mov	si,[di]
	test	si,si
	jz	near .second
	mov	al,[di+5]
	call	code
	mov	al,[di+4]
	call	code
.c:	lodsb
	test	al,al
	jz	.nl
	call	chr
	jmp	.c
.nl:	mov	al,13
	call	chr
	mov	al,10
	call	chr
	add	di,8
	jmp	.line
.second:
	mov	di,results2
.l2:	mov	si,[di]
	test	si,si
	jz	near .end
	mov	eax,[di+4]
	mov	cx,8
	call	hex
	mov	eax,[di+8]
	mov	cx,8
	call	hex
	mov	eax,[di+12]
	shl	eax,16
	mov	cx,4
	call	hex
	mov	eax,[di+12]
	mov	cx,4
	call	hex
.c2:	lodsb
	test	al,al
	jz	.n2
	call	chr
	jmp	.c2
.n2:	mov	al,13
	call	chr
	mov	al,10
	call	chr
	add	di,16
	jmp	.l2
.end:	mov	ax,4c00h
	int	21h
hex:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	call	chr
	pop	eax
	loop	hex
	mov	al,' '
	jmp	chr
code:	xor	al,30h
	cmp	al,0B0h
	jne	.n
	mov	al,'-'
.n:	call	chr
	mov	al,' '
chr:	mov	dl,al
	mov	ah,2
	int	21h
	ret

m_fetch: db	"code fetch: add dword [esi],1",0
	align 8
gdt:	dq	0
	dq	00409a000000ffffh	; 08 32-bit code, base of the program
	dq	00cf92000000ffffh	; 10 flat data
	dq	00009a000000ffffh	; 18 16-bit code, base of the program
	dq	00cf9a000000ffffh	; 20 flat 32-bit code
	dq	000092000000ffffh	; 28 64 KB data
	dw	0FFFFh,0,9220h,0	; 30 64 KB data at 200000h
gdtr:	dw	$-gdt-1
	dd	0
idt:	times 6 dq 0
	dw	ud,8,8e00h,0
	times 7 dq 0
	dw	pf,8,8e00h,0
idtr:	dw	$-idt-1
	dd	0
rmidt:	dw	3ffh
	dd	0
oldss:	dw	0
oldsp:	dw	0
base:	dd	0
pte:	dd	0
err:	dd	0
oldesp:	dd	0
target:	dd	0
flat:	dd	PAGE-2
	dw	20h
results2 equ $+2048		; name, memory, EAX, flags
results:			; name, two error codes
