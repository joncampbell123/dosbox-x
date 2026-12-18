#!/usr/bin/env python3
# CPU identification (CPUINFO.COM, real mode): which EFLAGS bits can be toggled (AC: 486+,
# ID: CPUID), the CPUID leaves 0, 1 and the extended range when present, and the reset-style
# signature hints (CR0 bits that read back). Prints one "name value" line per item.
# usage: gen_cpuinfo.py outdir  (writes cpuinfo.asm there; build.sh assembles it with nasm)
import os,sys
src = r'''	cpu 586
	org 100h
	; EFLAGS bits that can be toggled
	pushfd
	pop eax
	mov ebx,eax
	xor eax,00240000h	; AC (bit 18), ID (bit 21)
	push eax
	popfd
	pushfd
	pop eax
	push ebx
	popfd
	xor eax,ebx
	and eax,00240000h
	mov [toggle],eax
	mov dx,m_tog
	call puts
	call hex8
	call crlf
	test dword [toggle],00200000h
	jz no_cpuid
	; leaf 0
	xor eax,eax
	cpuid
	mov [maxleaf],eax
	mov [vend],ebx
	mov [vend+4],edx
	mov [vend+8],ecx
	mov dx,m_l0
	call puts
	call hex8
	mov dx,m_vend
	call puts
	mov dx,vend
	call puts
	call crlf
	; leaves 1 .. max (at most 3)
	mov esi,1
leaf_loop:
	cmp esi,[maxleaf]
	ja leaf_done
	cmp esi,3
	ja leaf_done
	mov eax,esi
	xor ecx,ecx
	cpuid
	call dump4
	inc esi
	jmp leaf_loop
leaf_done:
	; extended leaves
	mov eax,80000000h
	cpuid
	cmp eax,80000000h
	jbe no_ext
	cmp eax,80000008h
	jbe ext_ok
	mov eax,80000008h
ext_ok:	mov [maxext],eax
	mov esi,80000000h
ext_loop:
	cmp esi,[maxext]
	ja no_ext
	mov eax,esi
	xor ecx,ecx
	cpuid
	call dump4
	inc esi
	jmp ext_loop
no_ext:
	jmp done
no_cpuid:
	mov dx,m_nocpuid
	call puts
	call crlf
done:
	; CR0 as read in real mode
	mov eax,cr0
	mov dx,m_cr0
	call puts
	call hex8
	call crlf
	mov ax,4c00h
	int 21h

; leaf esi: eax ebx ecx edx
dump4:	push edx
	push ecx
	push ebx
	push eax
	mov dx,m_leaf
	call puts
	mov eax,esi
	call hex8
	mov dx,m_colon
	call puts
	pop eax
	call hex8
	call space
	pop eax
	call hex8
	call space
	pop eax
	call hex8
	call space
	pop eax
	call hex8
	call crlf
	ret

puts:	push ax
	mov ah,9
	int 21h
	pop ax
	ret
space:	push ax
	push dx
	mov dl,' '
	mov ah,2
	int 21h
	pop dx
	pop ax
	ret
crlf:	push ax
	push dx
	mov dx,m_crlf
	mov ah,9
	int 21h
	pop dx
	pop ax
	ret
hex8:	push eax
	shr eax,16
	call hex4
	pop eax
hex4:	push cx
	push dx
	push ax
	mov cx,4
.h:	rol ax,4
	push ax
	and al,15
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop ax
	loop .h
	pop ax
	pop dx
	pop cx
	ret

toggle:	dd 0
maxleaf:	dd 0
maxext:	dd 0
vend:	times 12 db 0
	db "$"
m_tog:	db "eflags-toggle $"
m_l0:	db "cpuid-0 max $"
m_vend:	db " vendor $"
m_leaf:	db "cpuid $"
m_colon:	db ": $"
m_nocpuid:	db "no-cpuid$"
m_cr0:	db "cr0 $"
m_crlf:	db 13,10,"$"
'''
open(os.path.join(sys.argv[1],'cpuinfo.asm'),'w').write(src)
