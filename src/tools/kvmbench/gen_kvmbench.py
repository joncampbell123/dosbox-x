#!/usr/bin/env python3
# Small DOS benchmarks for the KVM core (core=kvm) next to the emulated cores. Each one does a
# fixed amount of work and exits; run.sh measures the wall time of the whole DOSBox-X run and
# subtracts NULL.COM's (start-up and shut-down).
#   NULL     nothing (start-up time)
#   CBBENCH  100000 x INT 21h AH=30h (callback round trips)
#   IOBENCH  1000000 x IN AL,61h (port read exits)
#   OUTBENCH 1000000 x OUT 80h,AL (queued port writes)
#   VGABENCH mode 13h, 20 full-screen fills with REP STOSD
#   VESABNCH VESA mode 101h (640x480x256), 20 frames of 5 64KB banks (bank switch via INT 10h)
#   PLANBNCH mode 12h: 200000 PutPixels (bit mask OUT, latch load, write), 768000 plane reads,
#            then mode X: 100 full-screen fills with all planes enabled
#   RETRACE  70 frames: wait for the start of vertical retrace polling 3DAh (a port poll loop)
#   PITWAIT  18 waits for a reload of PIT channel 0 (mode 3 reloads twice per BIOS tick), polling
#            its count (latch at 43h, two reads of 40h), as programs that time with the PIT do
# usage: gen_kvmbench.py outdir  (writes the .asm files; build.sh assembles them with nasm)
import os,sys

EXIT='\tmov ax,4c00h\n\tint 21h\n'
progs={}

progs['null']='\torg 100h\n'+EXIT

progs['cbbench']='''	org 100h
	mov si,10		; AH=30h returns BX:CX, so SI/DI count
.o:	mov di,10000
.l:	mov ah,30h
	int 21h
	dec di
	jnz .l
	dec si
	jnz .o
'''+EXIT

progs['iobench']='''	cpu 386
	org 100h
	mov ecx,1000000
.l:	in al,61h
	dec ecx
	jnz .l
'''+EXIT

progs['outbench']='''	cpu 386
	org 100h
	mov ecx,1000000
.l:	out 80h,al
	dec ecx
	jnz .l
'''+EXIT

progs['vgabench']='''	cpu 386
	org 100h
	mov ax,13h
	int 10h
	push word 0A000h
	pop es
	mov bx,20
.f:	xor di,di
	mov eax,ebx
	imul eax,01010101h
	mov cx,16000
	cld
	rep stosd
	dec bx
	jnz .f
	mov ax,3
	int 10h
'''+EXIT

progs['vesabnch']='''	cpu 386
	org 100h
	mov ax,4F02h
	mov bx,101h
	int 10h
	cmp ax,004Fh
	jne .done
	push word 0A000h
	pop es
	mov si,20		; frames
.f:	xor dx,dx		; bank
.b:	push dx
	mov ax,4F05h
	xor bx,bx
	int 10h
	pop dx
	xor di,di
	mov ax,si
	add ax,dx
	mov ah,al
	push ax
	shl eax,16
	pop ax
	mov cx,16384
	cld
	rep stosd
	inc dx
	cmp dx,5
	jb .b
	dec si
	jnz .f
.done:	mov ax,3
	int 10h
'''+EXIT

progs['planbnch']='''	cpu 386
	org 100h
	mov ax,12h
	int 10h
	push word 0A000h
	pop es
	; write mode 2 PutPixels: bit mask, latch load, write
	mov dx,3CEh
	mov ax,0205h		; write mode 2
	out dx,ax
	mov ecx,200000
	xor si,si
.p:	mov ax,si
	and ax,7
	mov bx,ax
	mov ah,80h
	push cx
	mov cl,bl
	shr ah,cl
	pop cx
	mov al,8		; bit mask
	out dx,ax
	mov di,si
	shr di,3
	and di,7FFFh
	mov al,[es:di]		; latch load
	mov al,cl
	mov [es:di],al
	inc si
	dec ecx
	jnz .p
	mov ax,0005h		; write mode 0
	out dx,ax
	mov ax,0FF08h		; bit mask FF
	out dx,ax
	; 768000 plane reads: 4 planes x 192000 bytes (read map select)
	mov bl,0
.rp:	mov al,4
	mov ah,bl
	out dx,ax
	mov ecx,192000
	xor di,di
.r:	mov al,[es:di]
	inc di
	and di,7FFFh
	dec ecx
	jnz .r
	inc bl
	cmp bl,4
	jb .rp
	; mode X: mode 13h, chain 4 off, 100 fills with all planes
	mov ax,13h
	int 10h
	mov dx,3C4h
	mov ax,0604h		; memory mode: chain 4 off
	out dx,ax
	mov ax,0F02h		; map mask: all planes
	out dx,ax
	mov bx,100
.x:	xor di,di
	mov al,bl
	mov ah,al
	mov cx,8000
	cld
	rep stosw
	dec bx
	jnz .x
	mov ax,3
	int 10h
'''+EXIT

progs['retrace']='''	org 100h
	mov ax,13h
	int 10h
	mov dx,3DAh
	mov cx,70
.f:	in al,dx		; wait until not in retrace
	test al,8
	jnz .f
.w:	in al,dx		; wait for the start of retrace
	test al,8
	jz .w
	loop .f
	mov ax,3
	int 10h
'''+EXIT

progs['pitwait']='''	org 100h
	mov cx,18
	mov bx,0FFFFh		; last count
.t:	mov al,0		; latch channel 0
	out 43h,al
	in al,40h
	mov ah,al
	in al,40h
	xchg al,ah
	cmp ax,bx		; the count went up: it was reloaded
	mov bx,ax
	jbe .t
	loop .t
'''+EXIT

out=sys.argv[1]
for n,s in progs.items():
    open(os.path.join(out,n+'.asm'),'w').write(s)
