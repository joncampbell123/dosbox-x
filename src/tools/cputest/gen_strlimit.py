#!/usr/bin/env python3
# REP MOVS/STOS near the limit of expand-up and expand-down segments, protected mode (SLM.COM)
# usage: gen_strlimit.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
import random
random.seed(3)
B=[]
def a(x): B.append('\t'+x)
n=0
SZ=[('b',1),('w',2),('d',4)]
cases=[]
for tseg,tsel in (('up',24),('down',32)):
    for op in ('movs','stos'):
        for side in (('dst','src') if op=='movs' else ('dst',)):
            for sz,b in SZ:
                for df in (0,1):
                    for start_off in (-40,-7,-3,-2,-1,0,1,2,3,9):
                        cnt=random.choice([5,20,60,200])
                        cases.append((tseg,tsel,op,side,sz,b,df,start_off,cnt))
for (tseg,tsel,op,side,sz,b,df,so,cnt) in cases:
    L=0x3000
    if tseg=='up':
        # crossing upward needs df=0 from below; df=1 start above limit -> faults at once, or below -> no fault
        idx=L+so-(cnt*b if df==0 and so<0 else 0)
        idx=L+so if df==0 else L+so
    else:
        idx=L+so
    idx&=0xffff
    other=0x8000
    if op=='movs':
        if side=='dst': a(f'mov ax,40\n\tmov ds,ax\n\tmov ax,{tsel}\n\tmov es,ax'); si,di=other,idx
        else: a(f'mov ax,{tsel}\n\tmov ds,ax\n\tmov ax,40\n\tmov es,ax'); si,di=idx,other
    else:
        a(f'mov ax,{tsel}\n\tmov es,ax'); si,di=0,idx
    a(f'mov esi,{si:#x}\n\tmov edi,{di:#x}\n\tmov ecx,{cnt}\n\tmov eax,12345678h')
    a('std' if df else 'cld')
    a(f'rep {op}{sz}')
    a('cld')
    a('mov ax,16\n\tmov ds,ax\n\tmov es,ax')
    a(f'mov [results+{n*24}],esi\n\tmov [results+{n*24+4}],edi\n\tmov [results+{n*24+8}],ecx')
    a(f'mov eax,[gpsi]\n\tmov [results+{n*24+12}],eax\n\tmov eax,[gpdi]\n\tmov [results+{n*24+16}],eax')
    a(f'movzx eax,word [gpcnt]\n\tshl eax,16\n\tmov ax,[gpcx]\n\tmov [results+{n*24+20}],eax')
    a('mov dword [gpsi],0\n\tmov dword [gpdi],0\n\tmov word [gpcx],0\n\tmov word [gpcnt],0')
    n+=1
body='\n'.join(B)
src=r'''	cpu 586
	org 100h
	bits 16
	mov ax,cs
	movzx eax,ax
	shl eax,4
	mov [base],eax
	mov eax,[base]
	add eax,gdt
	mov [gdtr+2],eax
	mov eax,[base]
	add eax,idt
	mov [idtr+2],eax
	; code and flat-ish data: base = cs*16
	mov eax,[base]
	mov [gdt+8+2],ax
	mov [gdt+16+2],ax
	shr eax,16
	mov [gdt+8+4],al
	mov [gdt+16+4],al
	; test segments: base = cs*16 + 10000h
	mov eax,[base]
	add eax,10000h
	mov [gdt+24+2],ax
	mov [gdt+32+2],ax
	mov [gdt+40+2],ax
	shr eax,16
	mov [gdt+24+4],al
	mov [gdt+32+4],al
	mov [gdt+40+4],al
	mov di,idt
	mov cx,32
.id:	mov word [di],bad
	mov word [di+2],8
	mov word [di+4],8600h
	mov word [di+6],0
	add di,8
	loop .id
	mov word [idt+13*8],gph
	mov [rmcs],cs
	cli
	lgdt [gdtr]
	lidt [idtr]
	mov eax,cr0
	or al,1
	mov cr0,eax
	jmp 8:pm1
pm1:	mov ax,16
	mov ds,ax
	mov es,ax
	mov ss,ax
''' + body + r'''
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
	lidt [ridtr]
	sti
	mov si,results
	mov bp,''' + str(n*6) + r'''
.p:	mov eax,[si]
	add si,4
	mov cx,8
.h:	rol eax,4
	push eax
	push cx
	and al,0fh
	add al,'0'
	cmp al,'9'
	jbe .d
	add al,7
.d:	mov dl,al
	mov ah,2
	int 21h
	pop cx
	pop eax
	loop .h
	mov ah,2
	mov dl,13
	int 21h
	mov dl,10
	int 21h
	dec bp
	jnz .p
	mov ax,4c00h
	int 21h
gph:	push ds
	push ax
	mov ax,16
	mov ds,ax
	inc word [gpcnt]
	mov [gpsi],esi
	mov [gpdi],edi
	mov [gpcx],cx
	pop ax
	pop ds
	xor ecx,ecx
	add sp,2
	iret
bad:	hlt
	jmp bad
	align 8
gdt:	dq 0
	dw 0ffffh,0
	db 0,9ah,0,0
	dw 0ffffh,0
	db 0,92h,0,0
	dw 3000h,0
	db 0,92h,0,0
	dw 3000h,0
	db 0,96h,0,0
	dw 0ffffh,0
	db 0,92h,0,0
gdtr:	dw 47
	dd 0
idtr:	dw 32*8-1
	dd 0
ridtr:	dw 3ffh
	dd 0
base:	dd 0
gpcnt:	dw 0
gpcx:	dw 0
gpsi:	dd 0
gpdi:	dd 0
	align 8
idt:	times 32*8 db 0
results: times ''' + str(n*24) + r''' db 0
'''
open(os.path.join(sys.argv[1],'slm.asm'),'w').write(src)
print(n)
