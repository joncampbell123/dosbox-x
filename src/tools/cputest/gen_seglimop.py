#!/usr/bin/env python3
# ModR/M memory operands and PUSH/POP around the limits of expand-up and expand-down segments, 16-bit protected
# mode (SLO.COM): which accesses raise #GP, compared with what the limit rules say.
# usage: gen_seglimop.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
# name, selector, limit, expand-down, last valid offset of an expand-down segment
SEGS=[('up',24,0x3000,False,0),('down16',32,0x3000,True,0xffff),('down32',40,0x3000,True,0xffffffff),
      ('up4k',48,0x10fff,False,0),('down4k',56,0x10fff,True,0xffffffff),('down32ro',64,0x3000,True,0xffffffff)]
OPS=[('mov al,[fs:edi]',1,0),('mov ax,[fs:edi]',2,0),('mov eax,[fs:edi]',4,0),('fld qword [fs:edi]\n\tfstp st0',8,0),
     ('mov [fs:edi],al',1,1),('mov [fs:edi],ax',2,1),('mov [fs:edi],eax',4,1),('add [fs:edi],eax',4,1),
     # the bit number moves the operand: -100 is 16 bytes (dword) or 14 bytes (word) down
     ('mov ecx,-100\n\tbt [fs:edi+16],ecx',4,0),('mov ecx,-100\n\tbts [fs:edi+14],cx',2,1),
     ('bt dword [fs:edi],5',4,0),('btr word [fs:edi],5',2,1)]
B=[]; n=0; exp=[]
for name,sel,lim,down,top in SEGS:
    offs=[lim+d for d in (-9,-7,-4,-3,-2,-1,0,1,2,3,4,8)]+[0,1]
    if name in ('up','down16'): offs+=[0xffff+d for d in (-8,-7,-4,-3,-2,-1,0,1)]
    if name in ('down32','down4k'): offs+=[0xffffffff+d for d in (-8,-7,-4,-3,-2,-1,0)]
    B.append(f'\tmov ax,{sel}\n\tmov fs,ax')
    for op,size,wr in OPS:
        for off in offs:
            last=off+size-1
            bad=(off<=lim or last>top) if down else last>lim
            if name=='down32ro' and wr: bad=True
            B.append(f'\tmov dword [resume],.f{n}\n\tmov edi,{off:#x}\n\tmov eax,[one]\n\t{op}\n\tcall noflt\n\tjmp short .d{n}\n.f{n}:\tcall flt\n.d{n}:')
            exp.append(1 if bad else 0); n+=1
# the stack: PUSH and POP through SS, where the fault's own frame still fits (expand-down: only
# past the top, expand-up: only past the limit), and the values. A wrong value counts as a fault.
REST='mov cx,16\n\tmov ss,cx\n\tmov esp,[savesp]'
def stk(sel,esp,code,bad):
    global n
    B.append(f'\tmov dword [resume],.f{n}\n\tmov [savesp],esp\n\tmov eax,[one]\n\tmov bx,{sel}\n\tmov ss,bx\n\tmov esp,{esp:#x}\n\t{code}\n\t{REST}\n\tcall noflt\n\tjmp short .d{n}\n.f{n}:\t{REST}\n\tcall flt\n.d{n}:')
    exp.append(1 if bad else 0); n+=1
PP32='mov eax,{v:#x}\n\tpush eax\n\tpop edx\n\tcmp eax,edx\n\tjne .f{n}\n\tmov edx,[ss:esp-4]\n\tcmp eax,edx\n\tjne .f{n}'
PP16='mov eax,{v:#x}\n\tpush ax\n\tpop dx\n\tcmp ax,dx\n\tjne .f{n}'
for d in (-8,-4,-3,-2,-1,0):
    stk(24,0x3000+d,'pop ax',0x3000+d+1>0x3000); stk(24,0x3000+d,'pop eax',0x3000+d+3>0x3000)
    stk(32,0xffff+d,'pop ax',0xffff+d+1>0xffff); stk(32,0xffff+d,'pop eax',0xffff+d+3>0xffff)
v=0x12345678
for sel,esps in ((24,(0x100,0x2ffe)),(32,(0x3005,0x3009,0x8000,0xfffc)),(40,(0x3005,0x3009,0x8000,0x12344,0xfffffff0))):
    for esp in esps:
        for pp in (PP32,PP16):
            stk(sel,esp,pp.format(v=v,n=n),False); v=(v*5+0x1234567)&0xffffffff
src=r'''	cpu 586
	org 100h
	bits 16
	fninit
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov [base],eax
	lea ebx,[eax+gdt]
	mov [gdtr+2],ebx
	lea ebx,[eax+idt]
	mov [idtr+2],ebx
	mov di,gdt+8
	call setbase
	mov di,gdt+16
	call setbase
	add eax,20000h		; the test segments: memory above and below that nothing uses
	mov di,gdt+24
.sb:	call setbase
	add di,8
	cmp di,gdt+72
	jb .sb
	mov word [idt+12*8],gph
	mov word [idt+12*8+2],8
	mov word [idt+12*8+4],8600h
	mov word [idt+13*8],gph
	mov word [idt+13*8+2],8
	mov word [idt+13*8+4],8600h
	mov [rmcs],cs
	cli
	lgdt [gdtr]
	lidt [idtr]
	mov eax,cr0
	or al,1
	mov cr0,eax
	jmp 8:pm1
setbase:
	mov [di+2],ax
	ror eax,16
	mov [di+4],al
	ror eax,16
	ret
noflt:	mov si,[idx]		; no fault: must be expected
	inc word [idx]
	cmp byte [expect+si],0
	je .ok
	inc word [wrong]
.ok:	ret
flt:	mov si,[idx]
	inc word [idx]
	inc word [faults]
	cmp byte [expect+si],1
	je .ok
	inc word [wrong]
.ok:	ret
gph:	add sp,2		; error code
	push ax
	push bp
	mov bp,sp
	mov ax,[cs:resume]
	mov [bp+4],ax
	pop bp
	pop ax
	iret
pm1:	mov ax,16
	mov ds,ax
	mov es,ax
	mov ss,ax
'''+'\n'.join(B)+r'''
	mov ax,16
	mov fs,ax
	mov eax,cr0
	and al,0feh
	mov cr0,eax
	db 0eah
	dw rm1
rmcs:	dw 0
rm1:	mov ax,cs
	mov ds,ax
	mov es,ax
	mov ss,ax
	mov fs,ax
	lidt [ridtr]
	sti
	mov ax,[idx]
	call num
	mov ax,[faults]
	call num
	mov ax,[wrong]
	call num
	mov dl,13
	mov ah,2
	int 21h
	mov dl,10
	int 21h
	mov ax,4c00h
	int 21h
num:	mov cx,4
.h:	rol ax,4
	push ax
	and al,0fh
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop ax
	loop .h
	mov dl,' '
	mov ah,2
	int 21h
	ret
	align 8
gdt:	dq 0
	dw 0ffffh,0
	db 0,9ah,0,0
	dw 0ffffh,0
	db 0,92h,0,0
	dw 3000h,0		; up, 3000h
	db 0,92h,0,0
	dw 3000h,0		; down, 3001h-FFFFh
	db 0,96h,0,0
	dw 3000h,0		; down, 3001h-FFFFFFFFh
	db 0,96h,40h,0
	dw 10h,0		; up, 4KB units, 10FFFh
	db 0,92h,0c0h,0
	dw 10h,0		; down, 4KB units, 11000h-FFFFFFFFh
	db 0,96h,0c0h,0
	dw 3000h,0		; down, 3001h-FFFFFFFFh, read only
	db 0,94h,40h,0
gdtr:	dw 71
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
base:	dd 0
one:	dd 1
resume:	dd 0
savesp:	dd 0
idx:	dw 0
faults:	dw 0
wrong:	dw 0
	align 8
idt:	times 32*8 db 0
expect:	db '''+','.join(map(str,exp))+'\n'
open(os.path.join(sys.argv[1],'slo.asm'),'w').write(src)
print(n,sum(exp))
