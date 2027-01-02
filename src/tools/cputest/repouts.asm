; REPOUTS: REP OUTS to a port that is not queued under core=kvm, where KVM exits for each element and DOSBox-X does the
; most of a long one itself. Data: OUTSB of index and value pairs to the attribute controller (3C0h), OUTSW of the same to
; the CRTC (3D4h: cursor position, start address), read back one by one, with DS, ES and SS, up and down, 16-bit and 32-bit
; addresses, across a page boundary and around the end of the segment, and (E)SI and (E)CX afterwards. "data ok" or the
; numbers of the wrong cases. Speed: blocks of 256 words per second by the BIOS timer, about 3 s; it should be near that of
; the other cores (5000 with the default I/O delay, 390 on core=kvm before 2026-12-29). Needs a VGA. nasm -f bin
	org 100h
	cpu 386
	mov sp,stackend
	mov ax,cs
	add ax,1000h			; a free segment of 64 KB
	mov [dseg],ax
	mov ax,3
	int 10h
	mov dword [case],0

	mov si,table
.case:	cmp word [si],0FFFFh
	je .speed
	push si
	call one
	pop si
	inc word [case]
	add si,8
	jmp .case

.speed:	mov ax,3
	int 10h
	mov dx,m_data
	call puts
	cmp word [bad],0
	jne .bad
	mov dx,m_ok
	call puts
.bad:	xor ax,ax
	mov fs,ax
	mov eax,[fs:46Ch]
.sync:	cmp eax,[fs:46Ch]
	je .sync
	mov ebx,[fs:46Ch]
	add ebx,54
	xor ebp,ebp
	mov dx,300h
	cld
.block:	mov cx,256
	mov si,100h
	rep outsw
	inc ebp
	cmp ebx,[fs:46Ch]
	ja .block
	mov dx,m_speed
	call puts
	mov eax,ebp
	xor edx,edx
	mov ecx,3
	div ecx
	call number
	mov dx,m_end
	call puts
	mov ax,[bad]
	mov ah,4Ch
	int 21h

; one case: SI = offset of the first element, flags, pairs, kind
; flags: 1 down, 2 32-bit address, 4 ES, 8 SS
one:	mov ax,[si]
	mov [off],ax
	mov ax,[si+2]
	mov [flags],ax
	mov ax,[si+4]
	mov [pairs],ax
	mov ax,[si+6]
	mov [kind],ax
	mov es,[dseg]
	; fill: pair n has index base + n mod number, value from a generator; keep the last value of each
	mov di,[off]
	xor cx,cx
.fill:	mov ax,cx
	xor dx,dx
	mov bx,16
	cmp word [kind],0
	je .attr
	mov bx,4
.attr:	div bx
	mov bx,dx			; which register
	imul ax,[seed],25173
	add ax,13849
	mov [seed],ax
	mov al,ah
	and al,3Fh
	mov [want+bx],al
	mov ah,al
	mov al,bl
	cmp word [kind],0
	je .put
	add al,0Ch
.put:	test word [flags],1
	jz .up
	cmp word [kind],0
	jne .word			; down by words: a word is index and value as ever
	mov [es:di],al			; down by bytes: the index is the higher byte
	dec di
	mov [es:di],ah
	dec di
	jmp short .next
.word:	call putw
	sub di,2
	jmp short .next
.up:	call putw
	add di,2
.next:	inc cx
	cmp cx,[pairs]
	jb .fill

	mov dx,3DAh			; the attribute controller expects an index
	in al,dx
	movzx esi,word [off]
	or esi,5A0000h
	movzx ecx,word [pairs]
	mov dx,3C0h
	cmp word [kind],0
	jne .crtc
	add cx,cx
	jmp short .size
.crtc:	mov dx,3D4h
.size:	or ecx,70000h
	mov di,[flags]
	test di,2
	jz .a16
	and esi,0FFFFh
	and ecx,0FFFFh
.a16:	mov bx,ss
	mov [oldss],bx
	mov [oldsp],sp
	cld
	test di,1
	jz .df
	std
.df:	and di,0Eh
	mov bp,[kind]
	and bp,1
	add di,bp			; 0-13: kind, address size, segment
	add di,di
	mov ax,[dseg]
	jmp [cs:di+jumps]

a_ds_b:	push ds
	mov ds,ax
	rep outsb
	pop ds
	jmp done
a_ds_w:	push ds
	mov ds,ax
	rep outsw
	pop ds
	jmp done
b_ds_b:	push ds
	mov ds,ax
	a32 rep outsb
	pop ds
	jmp done
b_ds_w:	push ds
	mov ds,ax
	a32 rep outsw
	pop ds
	jmp done
a_es_b:	es rep outsb
	jmp done
a_es_w:	es rep outsw
	jmp done
b_es_b:	es a32 rep outsb
	jmp done
b_es_w:	es a32 rep outsw
	jmp done
a_ss_b:	cli
	mov ss,ax
	ss rep outsb
	jmp done
a_ss_w:	cli
	mov ss,ax
	ss rep outsw
	jmp done
b_ss_b:	cli
	mov ss,ax
	ss a32 rep outsb
	jmp done
b_ss_w:	cli
	mov ss,ax
	ss a32 rep outsw
done:	cld
	mov ss,[oldss]
	mov sp,[oldsp]
	sti

	mov ax,[pairs]			; (E)SI and (E)CX
	add ax,ax
	test word [flags],1
	jz .plus
	neg ax
.plus:	add ax,[off]
	movzx eax,ax
	xor ebx,ebx
	test word [flags],2
	jnz .full
	or eax,5A0000h
	or ebx,70000h
.full:	cmp esi,eax
	jne .wrong
	cmp ecx,ebx
	jne .wrong

	xor bx,bx			; the registers
.read:	cmp word [kind],0
	jne .rcrtc
	cmp bx,16
	je .done
	mov dx,3DAh
	in al,dx
	mov dx,3C0h
	mov al,bl
	out dx,al
	inc dx
	in al,dx
	jmp short .cmp
.rcrtc:	cmp bx,4
	je .done
	mov dx,3D4h
	mov al,bl
	add al,0Ch
	out dx,al
	inc dx
	in al,dx
.cmp:	cmp al,[want+bx]
	jne .wrong
	inc bx
	jmp .read
.wrong:	inc word [bad]
	movzx eax,word [case]
	call number
	mov dx,m_space
	call puts
.done:	mov dx,3DAh			; the screen on again
	in al,dx
	mov dx,3C0h
	mov al,20h
	out dx,al
	ret

; word AX to ES:DI, a byte at a time: DI may be FFFFh
putw:	mov [es:di],al
	push di
	inc di
	mov [es:di],ah
	pop di
	ret

number:	mov di,digits
	mov ebx,10
.digit:	xor edx,edx
	div ebx
	add dl,'0'
	dec di
	mov [di],dl
	test eax,eax
	jnz .digit
	mov dx,di
puts:	mov ah,9
	int 21h
	ret

jumps	dw a_ds_b,a_ds_w,b_ds_b,b_ds_w,a_es_b,a_es_w,b_es_b,b_es_w,a_ss_b,a_ss_w,b_ss_b,b_ss_w
; offset, flags, pairs (at least 16), 0 = bytes or 1 = words
table	dw 0,0,16,0, 0,0,64,1, 1,0,17,0, 1,0,300,1
	dw 0F00h,0,400,0, 0F01h,0,3000,1, 0F01h,2,3000,1, 0F00h,2,2000,0	; across pages
	dw 9000h,1,500,0, 9000h,1,5000,1, 9001h,3,5000,1, 9003h,3,500,0		; down
	dw 0F80h,4,900,1, 0F81h,6,901,1, 0F80h,4,100,0, 9000h,5,900,1		; ES
	dw 0F80h,8,900,1, 0F81h,10,901,1, 0F80h,8,100,0, 0F81h,10,99,0		; SS
	dw 0FFE0h,0,64,0, 0FFE0h,0,64,1, 40h,1,64,0, 40h,1,64,1			; around the end of the segment
	dw 0FFFFh
m_data	db 'data $'
m_ok	db 'ok$'
m_speed	db 13,10,'blocks/s $'
m_space	db ' $'
m_end	db 13,10,'$'
	times 10 db 0
digits	db '$'
bad	dw 0
case	dd 0
seed	dw 1
dseg	dw 0
off	dw 0
flags	dw 0
pairs	dw 0
kind	dw 0
oldss	dw 0
oldsp	dw 0
want	times 16 db 0
	times 256 db 0
stackend:
