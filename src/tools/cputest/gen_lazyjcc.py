#!/usr/bin/env python3
# Jcc right after an ALU op or INC/DEC that follows another flag-setting instruction in the
# same block (LJC1.COM .. LJC7.COM): for each previous op, middle op and value set, the 16
# conditions as taken (1) or not (0) and the flags after the middle op (PUSHFD).
# The dynamic cores set the lazy flags of a dword ALU op or INC/DEC inline when a Jcc follows
# and take that Jcc on the host flags; INC/DEC first need CF of the previous op.
# Groups 5 and 6 put MOV/LEA/PUSH/POP (no flag changes) between the op and the Jcc; group 7
# has INC/DEC of a dword in memory.
# Output lines: "prev | mid:" then per value set the 16-bit condition mask and the flags byte
# (low 8 bits) and OF (bit 11), as hex.
# usage: gen_lazyjcc.py outdir  (writes the .asm files there; build.sh assembles them with nasm)
import os,sys
CC=["o","no","b","nb","z","nz","be","nbe","s","ns","p","np","l","nl","le","nle"]
PREV=['add eax,ecx','sub eax,ecx','cmp eax,ecx','and eax,ecx','or eax,ecx','xor eax,ecx',
      'test eax,ecx','inc eax','dec eax','adc eax,ecx','sbb eax,ecx','shl eax,1','stc','clc',
      'add ax,cx','cmp al,cl']
GROUPS=[['add edx,ebx','sub edx,ebx','cmp edx,ebx'],
        ['and edx,ebx','or edx,ebx','xor edx,ebx'],
        ['test edx,ebx','inc edx','dec edx'],
        ['cmp dx,bx','dec dx','inc dl'],
        # instructions that leave the flags alone between the op and the Jcc
        ['add edx,ebx|mov [tmp],dl','cmp edx,ebx|mov esi,[di]|lea esi,[ebx+esi*2+4]','test edx,ebx|push edx|pop esi'],
        ['dec edx|mov byte [tmp],5|mov si,1234h','inc edx|mov word [tmp],ax|mov [tmp+2],dh','sub edx,ebx|mov esi,[tmp]|mov ecx,eax|mov ax,7'],
        # INC/DEC of a dword in memory (the operand from edx, stored by a MOV after the previous op)
        ['mov [tmp],edx|dec dword [tmp]|mov al,[di]|mov bl,[di+4]','mov [tmp],edx|inc dword [tmp]','mov [tmp],edx|dec dword [tmp]|lea esi,[ebx+esi*2+4]|mov edx,[tmp]']]
# edx, ebx, ecx, eax
VALS=[(0,0,0,0),(1,1,0,0),(0,1,1,0),(0xffffffff,1,1,0xffffffff),(0x7fffffff,0xffffffff,0x80000000,0x7fffffff),
      (0x80000000,1,0xffffffff,1),(0x7fffffff,0,5,3),(0xffffffff,0xffffffff,3,5),
      (0x80000000,0x80000000,0x80000000,0x80000000),(0x12345678,0x87654321,0x7fffffff,0x80000000),
      (0x00ff00ff,0xff00ff00,1,0xffffffff),(0xfffffffe,0x7fffffff,0,0xffffffff),
      (1,0xffffffff,0xffffffff,0),(0x40,0x40,0x40,0x3f),(0x7f,0x80,0x7fffffff,0x7fffffff),
      (0xfffffff0,0x10,2,0xfffffffe)]

def prog(mids):
    L=['\tcpu 386','\torg 100h',
       '\tmov si,rtab',
       'r_loop:\tmov ax,[si]',
       '\tor ax,ax',
       '\tjz the_end',
       '\tmov [cur],ax',
       '\tmov dx,[si+2]',
       '\tmov ah,9',
       '\tint 21h',
       '\tmov di,vals',
       '\tmov cx,%d' % len(VALS),
       'v_loop:\tpush cx',
       '\tmov word [mask],0',
       '\tpush si',
       '\tcall word [cur]',
       '\tpop si',
       '\tmov ax,[mask]',
       '\tcall hex4',
       '\tmov ax,[flg]',
       '\tcall hex4',
       '\tmov dl,\' \'',
       '\tmov ah,2',
       '\tint 21h',
       '\tadd di,16',
       '\tpop cx',
       '\tloop v_loop',
       '\tmov dx,crlf',
       '\tmov ah,9',
       '\tint 21h',
       '\tadd si,4',
       '\tjmp r_loop',
       'the_end:\tmov ax,4c00h',
       '\tint 21h']
    load=['\tmov edx,[di]','\tmov ebx,[di+4]','\tmov ecx,[di+8]','\tmov eax,[di+12]']
    rt=[]
    n=0
    for p in PREV:
        for m in mids:
            logic=m.split()[0] in ('and','or','xor','test')
            fmask=0x8c5 if logic else 0x8d5
            rt.append((n,p,m))
            L.append(f'rt{n}:')
            for i,c in enumerate(CC):
                L+=load
                L.append(f'\t{p}')
                L+=['\t'+x for x in m.split('|')]
                L.append(f'\tj{c} rt{n}_t{i}')
                L.append(f'\tjmp rt{n}_n{i}')
                L.append(f'rt{n}_t{i}:\tor word [mask],{1<<i}')
                L.append(f'rt{n}_n{i}:')
            L+=load
            L.append(f'\t{p}')
            L+=['\t'+x for x in m.split('|')]
            L.append('\tpushfd')
            L.append('\tpop eax')
            L.append(f'\tand ax,{fmask}')
            L.append('\tmov [flg],ax')
            L.append('\tret')
            n+=1
    L.append('''hex4:	push cx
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
	pop cx
	ret''')
    L.append('crlf:\tdb 13,10,"$"')
    L.append('cur:\tdw 0')
    L.append('mask:\tdw 0')
    L.append('flg:\tdw 0')
    L.append('tmp:\tdd 0')
    L.append('vals:')
    for v in VALS: L.append('\tdd ' + ','.join('0x%08x' % x for x in v))
    L.append('rtab:')
    for n,p,m in rt: L.append(f'\tdw rt{n},nm{n}')
    L.append('\tdw 0,0')
    for n,p,m in rt: L.append(f'nm{n}:\tdb "{p} | {m}: $"')
    return '\n'.join(L)+'\n'

out=sys.argv[1]
for g,mids in enumerate(GROUPS):
    open(os.path.join(out,f'ljc{g+1}.asm'),'w').write(prog(mids))
