; PAE: the page directory pointers (PDPTEs) are loaded by writes to CR3, CR0 and CR4 and by task switches, and the CPU
; does not look at them in memory after that; reserved bits in them; and memory above 4 GB, if there is some: data
; through pages of 4 KB and 2 MB, a page table up there, and code that is changed after it ran.
; nasm -f bin -o PAE.COM pae.asm
; Plain DOS (real mode, no EMM386). Uses 60000h-68FFFh.
	cpu p4
	org 100h
	bits 16
%define PDPT 60000h
%define PDPT2 60020h
%define PDPT3 60040h
%define PD0 61000h
%define PDA 62000h
%define PDB 63000h
%define PTA 64000h
%define PTB 65000h
%define PTH 66000h
%define DATAA 67000h
%define DATAB 68000h
	mov	ax,6000h
	mov	es,ax
	xor	di,di
	mov	cx,2400h
	xor	eax,eax
	rep stosd
	push	cs
	pop	es
	xor	eax,eax
	mov	ax,cs
	mov	[retcs],ax
	shl	eax,4
	mov	[base],eax
	mov	si,gdt+8		; the code and data segments
	mov	cx,2
.b:	or	[si+2],eax
	add	si,8
	loop	.b
	mov	si,gdt+30h
	or	[si+2],eax
	or	[si+10h+2],eax
	lea	edx,[eax+tss1]
	or	[gdt+20h+2],edx
	lea	edx,[eax+tss2]
	or	[gdt+28h+2],edx
	mov	di,idt
	mov	cx,32
	mov	bx,other
.i:	mov	[di],bx
	mov	dword [di+2],8e000008h
	mov	word [di+4],8e00h
	mov	word [di+6],0
	add	di,8
	loop	.i
	mov	word [idt+13*8],gp
	mov	word [idt+14*8],pf
	lea	edx,[eax+gdt]
	mov	[gdtr+2],edx
	lea	edx,[eax+idt]
	mov	[idtr+2],edx
	cli
	mov	[oldss],ss
	mov	[oldsp],sp
	lgdt	[gdtr]
	lidt	[idtr]
	mov	eax,cr0
	or	al,1
	mov	cr0,eax
	jmp	8:pm

	bits 32
pm:	mov	ax,10h
	mov	ds,ax
	mov	es,ax
	mov	ss,ax
	mov	ax,18h				; FS: flat
	mov	fs,ax
	mov	esp,stack0
	mov	edi,res
	mov	ax,20h
	ltr	ax

	; linear 0-2 MB: identity. 40000000h: AAAA0001h through PDA, BBBB0002h through PDB
	mov	dword [fs:PDPT],PD0+1
	mov	dword [fs:PDPT+8],PDA+1
	mov	dword [fs:PDPT2],PD0+1
	mov	dword [fs:PDPT2+8],PDB+1
	mov	dword [fs:PDPT3],PD0+1
	mov	dword [fs:PDPT3+16],PDB+3	; reserved bit
	mov	dword [fs:PD0],83h
	mov	dword [fs:PDA],PTA+3
	mov	dword [fs:PDB],PTB+3
	mov	dword [fs:PTA],DATAA+3
	mov	dword [fs:PTB],DATAB+3
	mov	dword [fs:DATAA],0aaaa0001h
	mov	dword [fs:DATAB],0bbbb0002h

	mov	eax,1
	cpuid
	mov	esi,m_cpuid
	call	puts
	mov	eax,edx
	shr	eax,6
	and	eax,1
	call	hex
	mov	esi,m_cr4
	call	puts
	mov	eax,20h
	mov	dword [cont],.nopae
	mov	cr4,eax
	mov	eax,cr4
	call	hex
	mov	eax,PDPT
	mov	cr3,eax
	mov	eax,cr0
	or	eax,80000000h
	mov	cr0,eax
	jmp	short .on
.nopae:	call	fault
	jmp	quit
.on:	mov	esi,m_first
	call	puts
	call	look
	; another PDPTE in memory: only the next load sees it
	mov	dword [fs:PDPT+8],PDB+1
	invlpg	[fs:40000000h]
	call	look
	mov	eax,cr3
	mov	cr3,eax
	call	look
	; not present in memory, then present again
	mov	dword [fs:PDPT+8],0
	invlpg	[fs:40000000h]
	call	look
	mov	eax,cr3
	mov	cr3,eax
	call	look
	mov	dword [fs:PDPT+8],PDA+1
	call	look
	mov	eax,cr3
	mov	cr3,eax
	call	look
	call	crlf

	; loads by CR4 (PSE changes) and CR0 (CD changes, TS does not load them)
	mov	esi,m_cr
	call	puts
	mov	dword [fs:PDPT+8],PDB+1
	mov	eax,cr4
	xor	al,10h
	mov	cr4,eax
	call	look
	mov	dword [fs:PDPT+8],PDA+1
	mov	eax,cr0
	xor	al,8
	mov	cr0,eax
	invlpg	[fs:40000000h]
	call	look
	clts
	mov	eax,cr0
	xor	eax,40000000h
	mov	cr0,eax
	invlpg	[fs:40000000h]
	call	look
	mov	eax,cr0
	xor	eax,40000000h
	mov	cr0,eax
	; PSE does not matter for the 2 MB pages; paging off and on
	mov	dword [fs:PDPT+8],PDB+1
	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax
	or	eax,80000000h
	mov	cr0,eax
	call	look
	call	crlf

	; reserved bits: #GP, and nothing is loaded
	mov	esi,m_res
	call	puts
	mov	dword [cont],.r1
	mov	eax,PDPT3
	mov	cr3,eax
	call	ok
.r1:	call	fault
	mov	eax,cr3
	call	hex
	mov	eax,PDPT
	mov	cr3,eax
	call	look
	mov	dword [fs:PDPT+16],PDB+1
	mov	dword [fs:PDPT+20],10h		; bit 36
	mov	dword [cont],.r2
	mov	eax,cr3
	mov	cr3,eax
	call	ok
.r2:	call	fault
	mov	dword [cont],.r3
	mov	eax,cr4
	xor	al,10h
	mov	cr4,eax
	call	ok
.r3:	call	fault
	mov	dword [cont],.r4
	mov	eax,cr0
	xor	eax,40000000h
	mov	cr0,eax
	call	ok
.r4:	call	fault
	mov	eax,cr4
	call	hex
	call	look
	mov	dword [fs:PDPT+16],0
	mov	dword [fs:PDPT+20],0
	call	crlf

	; task switches: to a CR3 with other PDPTEs and back, then to one with a reserved bit
	mov	esi,m_task
	call	puts
	mov	dword [tss2+1ch],PDPT2
	mov	eax,cr3
	mov	[tss1+1ch],eax
	mov	dword [fs:PDPT+8],PDA+1
	mov	cr3,eax
	call	look
	mov	[tss2+44h],edi
	call	28h:0
	mov	edi,[tss2+44h]
	call	look
	mov	dword [tss2+1ch],PDPT3
	mov	dword [cont],.t1
	call	28h:0
	call	ok
.t1:	call	fault
	str	ax
	movzx	eax,ax
	call	hex
	call	look
	call	crlf

	; above 4 GB: linear 80000000h, 4 KB pages; 80200000h, a 2 MB page. PDPTE 2 -> PDB, whose entries 0 and 1 are used
	mov	esi,m_high
	call	puts
	mov	dword [fs:PDB],PTH+3
	mov	dword [fs:PDB+4],0
	mov	dword [fs:PDB+8],83h		; 4 GB, 2 MB page
	mov	dword [fs:PDB+12],1
	mov	dword [fs:PTH],1003h	; 4 GB + 4 KB
	mov	dword [fs:PTH+4],1
	mov	dword [fs:PDPT+16],PDB+1
	mov	eax,cr3
	mov	cr3,eax
	mov	ebx,[fs:1000h]			; not the same memory
	mov	dword [fs:80000000h],13579bdfh
	cmp	dword [fs:80000000h],13579bdfh
	jne	.none
	mov	eax,[fs:80201000h]
	call	hex
	cmp	ebx,[fs:1000h]
	sete	al
	movzx	eax,al
	call	hex
	mov	eax,[fs:PDB+8]			; accessed, dirty
	call	hex
	mov	eax,[fs:PTH]
	call	hex
	; the page table itself above 4 GB, at 4 GB + 8 KB
	mov	dword [fs:80202000h],1003h
	mov	dword [fs:80202004h],1
	mov	dword [fs:80202008h],3003h
	mov	dword [fs:8020200ch],1
	mov	dword [fs:PDB],2003h
	mov	dword [fs:PDB+4],1
	mov	eax,cr3
	mov	cr3,eax
	mov	eax,[fs:80000000h]
	call	hex
	mov	dword [fs:80001000h],2468ace0h
	mov	eax,[fs:80203000h]
	call	hex
	mov	eax,[fs:80202008h]
	call	hex
	; code at 4 GB + 12 KB: MOV EAX,n / RETF, changed after it ran, through both addresses
	mov	dword [fs:80001100h],000001b8h
	mov	word [fs:80001104h],0cb00h
	xor	ebx,ebx
	mov	ecx,3000
.c:	call	38h:80001100h
	add	ebx,eax
	mov	edx,ecx
	and	edx,1
	imul	edx,202000h
	inc	dword [fs:80001101h+edx]
	loop	.c
	mov	eax,ebx
	call	hex
	jmp	short .hend
.none:	mov	esi,m_none
	call	puts
.hend:	call	crlf

quit:	mov	byte [edi],'$'
	mov	eax,cr0
	and	eax,7fffffffh
	mov	cr0,eax
	xor	eax,eax
	mov	cr3,eax
	mov	cr4,eax
	jmp	30h:rm16

task2:	call	look
	iretd

; prints what is at 40000000h, or the page fault
look:	mov	dword [cont],.f
	mov	[savesp],esp
	mov	eax,[fs:40000000h]
	jmp	hex
.f:	mov	esp,[savesp]
	mov	eax,cr2
	call	hex
	jmp	fault
ok:	mov	dword [vec],0
	mov	dword [err],0
	ret
fault:	mov	eax,[vec]
	shl	eax,16
	mov	ax,[err]
	jmp	hex
gp:	mov	dword [vec],13
	jmp	short got
pf:	mov	dword [vec],14
	jmp	short got
other:	mov	dword [vec],0ffh
	push	eax
got:	pop	dword [err]
	mov	eax,[cont]
	mov	[esp],eax
	push	dword [esp+8]			; not the RF of the fault
	popfd
	mov	esp,[savesp]
	cmp	dword [cont],look.f
	je	.l
	mov	esp,stack0
.l:	jmp	eax

hex:	push	ecx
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
	pop	ecx
	ret
puts:	lodsb
	or	al,al
	jz	.x
	stosb
	jmp	puts
.x:	ret
crlf:	mov	ax,0a0dh
	stosw
	ret

	bits 16
rm16:	mov	ax,40h				; back to real mode, with 64 KB segments
	mov	ds,ax
	mov	es,ax
	mov	fs,ax
	mov	ss,ax
	mov	eax,cr0
	and	al,0feh
	mov	cr0,eax
	db	0eah
	dw	rm
retcs:	dw	0
rm:	mov	ax,cs
	mov	ds,ax
	mov	es,ax
	mov	ss,[oldss]
	mov	sp,[oldsp]
	xor	ax,ax
	mov	fs,ax
	lidt	[rmidt]
	sti
	mov	dx,res
	mov	ah,9
	int	21h
	mov	ax,4c00h
	int	21h

m_cpuid: db "CPUID ",0
m_cr4:	db "CR4 ",0
m_first: db 13,10,"CR3: ",0
m_cr:	db "CR4, CR0: ",0
m_res:	db "reserved: ",0
m_task:	db "task: ",0
m_high:	db "above 4 GB: ",0
m_none:	db "none",0
	align 8
gdt:	dq 0
	dq 00cf9a000000ffffh	; 08 code
	dq 00cf92000000ffffh	; 10 data
	dq 00cf92000000ffffh	; 18 flat data
	dq 0000890000000067h	; 20, 28: TSS
	dq 0000890000000067h
	dq 00009a000000ffffh	; 30 code, 16 bits
	dq 00cf9a000000ffffh	; 38 flat code
	dq 000092000000ffffh	; 40 data, 16 bits
gdtend:
gdtr:	dw gdtend-gdt-1
	dd 0
idtr:	dw 32*8-1
	dd 0
rmidt:	dw 3ffh
	dd 0
	align 4
tss1:	times 26 dd 0
tss2:	dd 0,0,0,0,0,0,0,0		; CR3 is at 1Ch
	dd task2,2,0,0,0,0,stack2+800h,0,0,0
	dd 10h,8,10h,10h,18h,0,0,0
base:	dd 0
cont:	dd 0
vec:	dd 0
err:	dd 0
savesp:	dd 0
oldss:	dw 0
oldsp:	dw 0
	align 8
idt	equ $
res	equ idt+32*8
stack2	equ res+2000h
stack0	equ stack2+1000h
