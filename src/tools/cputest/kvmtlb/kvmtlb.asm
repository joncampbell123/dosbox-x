; KVMTLB.COM [i|c]: page table changes made while the KVM core has the guest on the emulated core
; ([cpu] kvm vga core). Needs real mode, 486+, VGA, 12 MB. Each round: read 128 pages (under KVM,
; which loads the CPU's TLB), write planar video memory heavily (the KVM core changes to the
; emulated core), map the 128 pages elsewhere with INVLPG (i) or a CR3 reload (c), stop writing
; video memory (back to KVM) and read the pages again. Prints the number of pages that still
; showed the old memory, of 20 rounds: must be 0000.
	cpu 486
	org 100h
start:	mov al,[82h]
	or al,20h
	mov [cas],al
	mov ax,2401h
	int 15h
	mov ax,12h
	int 10h
	cli
	mov [savss],ss
	mov [savsp],sp
	mov [bkseg],cs
	xor eax,eax
	mov ax,cs
	shl eax,4
	mov [gcode+2],ax
	mov [gdata+2],ax
	mov [gc16+2],ax
	mov ebx,eax
	shr ebx,16
	mov [gcode+4],bl
	mov [gdata+4],bl
	mov [gc16+4],bl
	lea edx,[eax+gdt]
	mov [gdtr+2],edx
	lea edi,[eax+10FFFh]
	and edi,0FFFFF000h
	mov esi,edi			; page directory, then three page tables
	mov [pdir],esi
	mov eax,edi
	shr eax,4
	mov es,ax
	xor di,di
	mov cx,4096
	xor eax,eax
	rep stosd
	lea eax,[esi+1003h]
	mov [es:0],eax			; 0-4 MB as it is
	add eax,1000h
	mov [es:4],eax			; 4 MB: the pages that change
	add eax,1000h
	mov [es:8],eax			; 8-12 MB as it is
	mov eax,3
	mov di,1000h
	mov cx,1024
.p:	stosd
	add eax,1000h
	loop .p
	mov eax,800003h
	mov di,3000h
	mov cx,1024
.q:	stosd
	add eax,1000h
	loop .q
	lgdt [gdtr]
	mov cr3,esi
	mov eax,cr0
	or eax,80000001h
	mov cr0,eax
	jmp 8:pm
	bits 32
pm:	mov ax,10h
	mov ds,ax
	mov ss,ax
	mov esp,0FFF0h
	mov ax,18h
	mov es,ax
	; 128 pages at 8 MB hold 0, 128 pages at 9 MB hold 1
	xor ecx,ecx
.f:	mov dword [es:800000h+ecx],0
	mov dword [es:900000h+ecx],1
	add ecx,1000h
	cmp ecx,80000h
	jb .f
	mov dword [cur],0
	call map
.round:	mov ebp,10			; about 10 frames without video memory
.k:	call touch
	call frame
	dec ebp
	jnz .k
	call touch
	mov ebp,4
.v:	call video
	dec ebp
	jnz .v
	xor dword [cur],1
	call map
	mov ebp,10			; the change back to KVM comes in here
.w:	call check
	mov dx,3DAh
	in al,dx
	and al,8
	mov ah,[vr]
	mov [vr],al
	cmp al,ah
	je .w
	dec ebp
	jnz .w
	dec dword [rounds]
	jnz .round
	jmp 20h:pm16

map:	mov edi,[pdir]
	add edi,2000h
	mov eax,[cur]
	shl eax,20
	add eax,800003h
	mov ebx,400000h
	mov ecx,128
.1:	mov [es:edi],eax
	cmp byte [cas],'c'
	je .2
	invlpg [es:ebx]
.2:	add edi,4
	add eax,1000h
	add ebx,1000h
	dec ecx
	jnz .1
	cmp byte [cas],'c'
	jne .3
	mov eax,cr3
	mov cr3,eax
.3:	ret
touch:	xor ecx,ecx
.1:	mov eax,[es:400000h+ecx]
	add ecx,1000h
	cmp ecx,80000h
	jb .1
	ret
check:	xor ecx,ecx
.1:	mov eax,[es:400000h+ecx]
	cmp eax,[cur]
	je .2
	inc dword [stale]
.2:	add ecx,1000h
	cmp ecx,80000h
	jb .1
	ret
frame:	mov dx,3DAh
.1:	in al,dx
	test al,8
	jnz .1
.2:	in al,dx
	test al,8
	jz .2
	ret
video:	mov edi,0A0000h			; a frame with video memory reads and writes
	mov dx,3DAh
.1:	mov ecx,200
.2:	mov al,[es:edi]
	mov [es:edi],cl
	inc edi
	dec ecx
	jnz .2
	and edi,0A7FFFh
	in al,dx
	test al,8
	jnz .1
.3:	mov ecx,200
.4:	mov al,[es:edi]
	mov [es:edi],cl
	inc edi
	dec ecx
	jnz .4
	and edi,0A7FFFh
	in al,dx
	test al,8
	jz .3
	ret
	bits 16
pm16:	mov ax,28h
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov eax,cr0
	and eax,7FFFFFFEh
	mov cr0,eax
	db 0EAh
	dw back
bkseg:	dw 0
back:	xor eax,eax
	mov cr3,eax
	mov ax,cs
	mov ds,ax
	mov es,ax
	mov ss,[savss]
	mov sp,[savsp]
	sti
	mov ax,3
	int 10h
	mov bx,[stale]
	mov cx,4
.h:	rol bx,4
	mov al,bl
	and al,0Fh
	add al,90h
	daa
	adc al,40h
	daa
	mov dl,al
	mov ah,2
	int 21h
	loop .h
	mov dx,crlf
	mov ah,9
	int 21h
	mov ax,4C00h
	int 21h
crlf:	db 13,10,'$'
	align 8
gdt:	dq 0
gcode:	dw 0FFFFh,0,9A00h,0040h
gdata:	dw 0FFFFh,0,9200h,00CFh
	dw 0FFFFh,0,9200h,00CFh		; 18h: flat data
gc16:	dw 0FFFFh,0,9A00h,0		; 20h: 16-bit code
	dw 0FFFFh,0,9200h,0		; 28h: 64 KB data, for real mode
gdtr:	dw 47
	dd 0
pdir:	dd 0
cur:	dd 0
stale:	dd 0
rounds:	dd 20
savss:	dw 0
savsp:	dw 0
cas:	db 0
vr:	db 0
