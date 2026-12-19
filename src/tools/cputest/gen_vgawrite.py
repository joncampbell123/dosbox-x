#!/usr/bin/env python3
# Writes to chained VGA memory (VGW.COM, real mode, needs a VGA): mode 13h, then REP STOSB/W/D
# and REP MOVSB/W/D from RAM, forward and backward (DF=1), at odd offsets and with counts that
# cross 4 KB pages; plain MOV byte/word/dword stores at odd offsets in a loop (translated code
# writing to the video memory handler). Each pass is followed by a checksum of the 64 KB window
# read back with LODSB, which goes to the screen pages through the handler's reads. Text mode is
# set again before printing the checksums (one per pass), so the output goes to OUT.TXT.
# The dynamic core takes runs of such string elements through the handler's direct write
# function and its translated stores through it too; the normal core calls the handler's writes.
# usage: gen_vgawrite.py outdir  (writes vgw.asm there; build.sh assembles it with nasm)
import os,sys
passes=[]
# (instruction, element size, count, di start, direction)
cases=[('stosb',1,5000,3,0),('stosw',2,3001,0x0FFD,0),('stosd',4,2500,0x1FFE,0),
       ('stosd',4,1100,0x7001,1),('movsb',1,4999,0x2FFF,0),('movsw',2,2222,0x0001,0),
       ('movsd',4,3333,0x0003,0),('movsd',4,1500,0x9FFE,1),('movsw',2,900,0xE001,1)]
for k,(ins,size,count,di,down) in enumerate(cases):
    passes.append(r'''	; %(ins)s x %(count)d at %(di)04Xh%(dirn)s
	mov eax,0x%(fill)08X
	mov si,src+%(soff)d
	mov di,%(di)d
	mov ecx,%(count)d
	%(std)s
	rep %(ins)s
	cld
	call sum
''' % {'ins':ins,'count':count,'di':di,'dirn':' (DF=1)' if down else '','fill':(0x9E3779B1*(k+1))&0xFFFFFFFF,
       'soff':(4*count+7 if down else 1+k),'std':'std' if down else ''})
src = r'''	cpu 386
	org 100h
	; source pattern: src[i] = i*7+3 (bytes), 32 KB
	mov di,src
	xor cx,cx
fill:	mov al,cl
	mov bl,7
	mul bl
	add al,3
	stosb
	inc cx
	cmp cx,32768
	jb fill
	mov ax,13h
	int 10h
	mov ax,0A000h
	mov es,ax
	cld
''' + ''.join(passes) + r'''	; plain stores at odd offsets: a loop the dynamic core translates
	mov bx,1
	mov si,src
	mov cx,3000
pl:	mov al,[si]
	mov [es:bx],al
	mov ax,[si+1]
	mov [es:bx+0x4001],ax
	mov eax,[si+2]
	mov [es:bx+0x8003],eax
	add bx,5
	add si,3
	loop pl
	call sum
	mov ax,3
	int 10h
	mov si,sums
	mov cx,NPASS
pr:	lodsd
	call hex8
	mov dl,' '
	mov ah,2
	int 21h
	loop pr
	mov dx,msg_crlf
	mov ah,9
	int 21h
	mov ax,4c00h
	int 21h

; checksum of A000:0000-FFFF (read back through the handler) into sums[n++]
sum:	push ds
	pushad
	mov ax,0A000h
	mov ds,ax
	xor si,si
	xor ebp,ebp
	xor cx,cx
	xor eax,eax
.l:	lodsb
	imul ebp,ebp,31
	add ebp,eax
	loop .l
	mov [cs:tmp],ebp
	popad
	pop ds
	mov ebp,[tmp]
	mov di,[nsum]
	mov [sums+di],ebp
	add word [nsum],4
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
msg_crlf:	db 13,10,"$"
NPASS	equ %(npass)d
nsum:	dw 0
	align 4
tmp:	dd 0
sums:	times NPASS dd 0
src:
''' % {'npass':len(cases)+1}
open(os.path.join(sys.argv[1],'vgw.asm'),'w').write(src)
