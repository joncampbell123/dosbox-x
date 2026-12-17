#!/usr/bin/env python3
# SETcc, BT/BTS/BTR/BTC and BSF/BSR (BTV.COM)
# usage: gen_setcc_bt.py outdir  (writes the .asm there; build.sh assembles it with nasm)
import os,sys
import random,sys
random.seed(1234)
L=[]
def a(s): L.append('\t'+s)
CC=["o","no","b","nb","z","nz","be","nbe","s","ns","p","np","l","nl","le","nle"]
vals=[0,1,0x7f,0x80,0xff,0x7fff,0x8000,0xffff,0x7fffffff,0x80000000,0xffffffff,0x12345678,0xedcba987,5,3,0x10000]
a('jmp start')
L.append('acc_flags:\n\tpushfd\n\tpop eax\n\tand eax,08d5h\n\trol ebp,5\n\tadd ebp,eax\n\tret')
L.append('acc_eax:\n\trol ebp,5\n\tadd ebp,eax\n\tret')
L.append('prn:\n\tpushad\n\tpushfd\n\tmov eax,ebp\n\tcall hex\n\tmov dl,13\n\tmov ah,2\n\tint 21h\n\tmov dl,10\n\tmov ah,2\n\tint 21h\n\tpopfd\n\tpopad\n\tret')
L.append('start:')
a('xor ebp,ebp'); a('mov ax,ds'); a('add ax,1000h'); a('mov fs,ax')
ops=['add','sub','cmp','and','or','xor','test','adc','sbb','inc','dec','neg','shl','shr','sar','rol','imul']
regs8=['al','cl','dl','bl','ah','ch','dh','bh']
for i in range(220):
    a('call prn')
    x=random.choice(vals) if random.random()<0.6 else random.getrandbits(32)
    y=random.choice(vals) if random.random()<0.6 else random.getrandbits(32)
    op=random.choice(ops); sz=random.choice(['e','','']); r1=sz+'dx'; r2=sz+'cx'
    a(f'mov edx,{x:#x}'); a(f'mov ecx,{y:#x}'); a(random.choice(['stc','clc']))
    if op in ('inc','dec','neg'): a(f'{op} {r1}')
    elif op in ('shl','shr','sar','rol'): a(f'{op} {r1},{random.randint(1,7)}')
    elif op=='imul': a(f'imul {r1},{r2}')
    else: a(f'{op} {r1},{r2}')
    ccn=CC[random.randrange(16)]
    if random.random()<0.5:
        r=random.choice(regs8); a('mov eax,0aaaaaaaah'); a('mov ebx,055555555h')
        a(f'set{ccn} {r}'); a('add esi,1'); a('call acc_eax'); a('mov eax,ebx'); a('call acc_eax')
    else:
        a('mov byte [buf+7],77h'); a(f'set{ccn} [buf+7]'); a('xor esi,esi'); a('movzx eax,byte [buf+7]'); a('call acc_eax')
    a(f'{op if op not in ("inc","dec","neg","shl","shr","sar","rol","imul") else "cmp"} {r1},{r2}')
    for c in random.sample(range(16),4):
        a(f'set{CC[c]} al'); a('call acc_eax')
bt=['bt','bts','btr','btc']
for i in range(260):
    a('call prn')
    o=random.choice(bt); w=random.choice([16,32]); R='e' if w==32 else ''
    val=random.getrandbits(32)
    bit=random.choice([0,1,15,16,31,32,63,-1,-16,-17,-33,100,-100,random.getrandbits(16),random.getrandbits(32)])
    form=random.choice(['rr','ri','mr','mi','mr','mr'])
    a('mov eax,%#x'%random.getrandbits(32)); a(random.choice(['clc','stc'])); a('cmp eax,%#x'%random.getrandbits(32))
    if form=='rr':
        a(f'mov edx,{val:#x}'); a(f'mov ecx,{bit & 0xffffffff:#x}'); a(f'{o} {R}dx,{R}cx')
        a('call acc_flags'); a('mov eax,edx'); a('call acc_eax')
    elif form=='ri':
        a(f'mov edx,{val:#x}'); a(f'{o} {R}dx,{random.getrandbits(8)}'); a('call acc_flags'); a('mov eax,edx'); a('call acc_eax')
    else:
        mode=random.choice(['bx','bxsi','bp','e32','wrap']); a('call fillmem')
        sz='dword' if w==32 else 'word'
        if form=='mi':
            ib=random.getrandbits(8)
            if mode=='bp': a('mov bp,0e000h'); a(f'{o} {sz} [bp+4],{ib}'); a('xor bp,bp')
            elif mode=='e32': a('mov ebx,8000h'); a(f'{o} {sz} [fs:ebx+8],{ib}')
            else: a('mov bx,8000h'); a(f'{o} {sz} [fs:bx+12],{ib}')
        else:
            b=bit
            if w==16: b=((b+0x8000)%0x10000)-0x8000
            if mode!='wrap':
                while abs(b)>380: b//=7
            a(f'mov ecx,{b & 0xffffffff:#x}')
            if mode=='bp': a('mov bp,0e000h'); a(f'{o} [bp+4],{R}cx'); a('xor bp,bp')
            elif mode=='bxsi': a('mov bx,7ff0h'); a('mov si,10h'); a(f'{o} [fs:bx+si],{R}cx'); a('xor si,si')
            elif mode=='e32': a('mov ebx,8000h'); a(f'{o} [fs:ebx+8],{R}cx')
            elif mode=='wrap':
                a(f'mov ecx,{random.choice([-8,-100,-200]) & 0xffffffff:#x}'); a('mov bx,0004h'); a(f'{o} [fs:bx],{R}cx')
            else: a('mov bx,8000h'); a(f'{o} [fs:bx+12],{R}cx')
        a('call acc_flags'); a('call summem')
for i in range(160):
    a('call prn')
    o=random.choice(['bsf','bsr']); w=random.choice([16,32]); R='e' if w==32 else ''
    v=random.choice([0,0,1,0x80000000,0x8000,0x10000,0xffffffff,random.getrandbits(32),random.getrandbits(32)&0xffff0000,1<<random.randrange(32)])
    a('mov eax,%#x'%random.getrandbits(32)); a(random.choice(['clc','stc'])); a('add eax,%#x'%random.getrandbits(32))
    a('mov edx,%#x'%random.getrandbits(32))
    if random.random()<0.5:
        a(f'mov ecx,{v:#x}'); a(f'{o} {R}dx,{R}cx')
    else:
        a(f'mov dword [fs:8010h],{v:#x}'); a('mov bx,8010h'); a(f'{o} {R}dx,[fs:bx]')
    a('call acc_flags'); a('mov eax,edx'); a('call acc_eax')
a('call prn'); a('mov ax,4c00h'); a('int 21h')
L.append('''fillmem:
	push es
	push di
	push ecx
	mov ax,fs
	mov es,ax
	mov di,7f00h
	mov cx,200h/4
	mov eax,9e3779b9h
.f:	stosd
	rol eax,7
	add eax,61c88647h
	loop .f
	mov di,0
	mov cx,10h
.g:	stosd
	rol eax,3
	loop .g
	mov di,0ffe0h
	mov cx,8
.h:	stosd
	rol eax,3
	loop .h
	mov ax,ss
	mov es,ax
	mov di,0df00h
	mov cx,200h/4
	mov eax,1234567h
.i:	stosd
	rol eax,5
	add eax,3
	loop .i
	pop ecx
	pop di
	pop es
	ret
summem:
	push si
	push ds
	mov ax,fs
	mov ds,ax
	mov si,7f00h
	mov cx,200h/4
.s:	lodsd
	rol ebp,5
	add ebp,eax
	loop .s
	mov si,0
	mov cx,10h
.t:	lodsd
	rol ebp,5
	add ebp,eax
	loop .t
	mov si,0ffe0h
	mov cx,8
.u:	lodsd
	rol ebp,5
	add ebp,eax
	loop .u
	mov ax,ss
	mov ds,ax
	mov si,0df00h
	mov cx,200h/4
.v:	lodsd
	rol ebp,5
	add ebp,eax
	loop .v
	pop ds
	pop si
	ret
hex:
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
	ret
buf: times 16 db 0''')
open(os.path.join(sys.argv[1],'btv.asm'),'w').write('\tcpu 586\n\torg 100h\n'+'\n'.join(L)+'\n')
