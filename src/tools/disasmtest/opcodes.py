#!/usr/bin/env python3
"""opcodes.py DISASMTEST

Checks the disassembly of all 256 8080 opcodes against a table (Intel 8080 Assembly Language Programming Manual;
the undocumented ones as 8080 CPUs run them), and of the NEC V20 instructions, of 64-bit code, and the prefixes and names
that ndisasm does not have or that depend on the CPU against lists."""
import subprocess, sys

T8080 = '''nop|lxi b,W|stax b|inx b|inr b|dcr b|mvi b,B|rlc|*nop|dad b|ldax b|dcx b|inr c|dcr c|mvi c,B|rrc
*nop|lxi d,W|stax d|inx d|inr d|dcr d|mvi d,B|ral|*nop|dad d|ldax d|dcx d|inr e|dcr e|mvi e,B|rar
*nop|lxi h,W|shld W|inx h|inr h|dcr h|mvi h,B|daa|*nop|dad h|lhld W|dcx h|inr l|dcr l|mvi l,B|cma
*nop|lxi sp,W|sta W|inx sp|inr m|dcr m|mvi m,B|stc|*nop|dad sp|lda W|dcx sp|inr a|dcr a|mvi a,B|cmc
mov b,b|mov b,c|mov b,d|mov b,e|mov b,h|mov b,l|mov b,m|mov b,a|mov c,b|mov c,c|mov c,d|mov c,e|mov c,h|mov c,l|mov c,m|mov c,a
mov d,b|mov d,c|mov d,d|mov d,e|mov d,h|mov d,l|mov d,m|mov d,a|mov e,b|mov e,c|mov e,d|mov e,e|mov e,h|mov e,l|mov e,m|mov e,a
mov h,b|mov h,c|mov h,d|mov h,e|mov h,h|mov h,l|mov h,m|mov h,a|mov l,b|mov l,c|mov l,d|mov l,e|mov l,h|mov l,l|mov l,m|mov l,a
mov m,b|mov m,c|mov m,d|mov m,e|mov m,h|mov m,l|hlt|mov m,a|mov a,b|mov a,c|mov a,d|mov a,e|mov a,h|mov a,l|mov a,m|mov a,a
add b|add c|add d|add e|add h|add l|add m|add a|adc b|adc c|adc d|adc e|adc h|adc l|adc m|adc a
sub b|sub c|sub d|sub e|sub h|sub l|sub m|sub a|sbb b|sbb c|sbb d|sbb e|sbb h|sbb l|sbb m|sbb a
ana b|ana c|ana d|ana e|ana h|ana l|ana m|ana a|xra b|xra c|xra d|xra e|xra h|xra l|xra m|xra a
ora b|ora c|ora d|ora e|ora h|ora l|ora m|ora a|cmp b|cmp c|cmp d|cmp e|cmp h|cmp l|cmp m|cmp a
rnz|pop b|jnz W|jmp W|cnz W|push b|adi B|rst 0|rz|ret|jz W|*jmp W|cz W|call W|aci B|rst 1
rnc|pop d|jnc W|out B|cnc W|push d|sui B|rst 2|rc|*ret|jc W|in B|cc W|*call W|sbi B|rst 3
rpo|pop h|jpo W|xthl|cpo W|push h|ani B|rst 4|rpe|pchl|jpe W|xchg|cpe W|*call W|xri B|rst 5
rp|pop psw|jp W|di|cp W|push psw|ori B|rst 6|rm|sphl|jm W|ei|cm W|*call W|cpi B|rst 7'''.replace('\n', '|').split('|')

LISTS = {
    '8080': [('eded21', 3, 'calln 21'), ('edfd', 2, 'retem')],
    'v20': [('0f10c3', 3, 'test1 bl,cl'), ('0f1107', 3, 'test1 word [bx],cl'), ('0f124001', 4, 'clr1 byte [bx+si+01],cl'), ('0f14c0', 3, 'set1 al,cl'),
            ('0f17c1', 3, 'not1 cx,cl'), ('0f18c305', 4, 'test1 bl,05'), ('0f1b0705', 4, 'clr1 word [bx],05'), ('0f1dc00f', 4, 'set1 ax,0F'),
            ('0f1ec007', 4, 'not1 al,07'), ('0f20', 2, 'add4s'), ('0f22', 2, 'sub4s'), ('0f26', 2, 'cmp4s'), ('0f2807', 3, 'rol4 byte [bx]'),
            ('0f2ac1', 3, 'ror4 cl'), ('0f31d1', 3, 'ins cl,dl'), ('0f33d1', 3, 'ext cl,dl'), ('0f39c107', 4, 'ins cl,07'), ('0f3bc107', 4, 'ext cl,07'),
            ('0fff40', 3, 'brkem 40'), ('0fa2', 1, 'db 0F'), ('64a6', 2, 'repnc cmpsb'), ('65af', 2, 'repc scasw'), ('6607', 2, 'fpo2 00,word [bx]'),
            ('67ffc0', 2, 'fpo2 0F,di'), ('d6', 1, 'xlat'), ('f140', 2, 'lock inc ax'), ('6c', 1, 'insb'), ('260f3310', 1, 'db 26')],
    '8086': [('0f', 1, 'pop cs'), ('6005', 2, 'jo 00000107 ($+5)'), ('6f05', 2, 'jg 00000107 ($+5)'), ('c00400', 3, 'ret 0004'), ('c1', 1, 'ret'),
             ('c80400', 3, 'retf 0004'), ('c9', 1, 'retf'), ('f190', 2, 'lock nop')],
    '286': [('0f05', 2, '[loadall]'), ('6640', 1, 'db 66'), ('c8040000', 4, 'enter 0004,00')],
    '386': [('0f07', 2, '[loadall]'), ('0fb207', 3, 'lss ax,[bx]')],
    'p3': [('660f60c1', 4, 'punpcklbw mm0,mm1'), ('f30f58c1', 4, 'addss xmm0,xmm1'), ('f20f58c1', 4, 'repne addps xmm0,xmm1'), ('660f73d904', 1, 'db 66')],
    'p4': [('f3260f1007', 5, 'movss xmm0,es:[bx]'), ('66f20f5807', 5, 'addsd xmm0,[bx]'), ('f2660f5807', 5, 'addsd xmm0,[bx]'),
           ('0fc2c100', 4, 'cmpeqps xmm0,xmm1'), ('660fc2c107', 5, 'cmpordpd xmm0,xmm1'), ('0fc2c108', 4, 'cmpps xmm0,xmm1,08'),
           ('ebfe', 2, 'jmp short 00000100 ($-2)'), ('e9fdee', 3, 'jmp 0000F000 ($-1103)'), ('6667e300', 4, 'jecxz 00000104 ($+0)')],
    '64': [
        ('488b0511000000', 7, 'mov rax,[00000118]'),
        ('4883e4f0', 4, 'and rsp,FFFFFFFFFFFFFFF0'),
        ('81051000000044332211', 10, 'add dword [0000011A],11223344'),
        ('4c89e0', 3, 'mov rax,r12'),
        ('4154', 2, 'push r12'),
        ('4088f7', 3, 'mov dil,sil'),
        ('4488e6', 3, 'mov sil,r12b'),
        ('88f4', 2, 'mov ah,dh'),
        ('48b88877665544332211', 10, 'mov rax,1122334455667788'),
        ('41bc44332291', 6, 'mov r12d,91223344'),
        ('48a18877665544332291', 10, 'mov rax,[9122334455667788]'),
        ('67a144332291', 6, 'mov eax,[91223344]'),
        ('65488b042528000000', 9, 'mov rax,gs:[00000028]'),
        ('2e488b00', 4, 'mov rax,[rax]'),
        ('ff1510000000', 6, 'call near qword [00000116]'),
        ('41ffe3', 3, 'jmp near r11'),
        ('e8f0ffffff', 5, 'call 000000F5 ($-10)'),
        ('66e8f0ff', 4, 'call 000000F4 ($-10)'),
        ('0f01f8', 3, 'swapgs'),
        ('0f0138', 3, 'invlpg [rax]'),
        ('480f07', 3, 'sysretq'),
        ('4a8b44a5f8', 5, 'mov rax,[rbp+r12*4-0008]'),
        ('438d446d00', 5, 'lea eax,[r13+r13*2]'),
        ('678b00', 3, 'mov eax,[eax]'),
        ('67418b05fcffffff', 8, 'mov eax,[00000104]'),
        ('8b042500000080', 7, 'mov eax,[FFFFFFFF80000000]'),
        ('8b04ed00100000', 7, 'mov eax,[rbp*8+00001000]'),
        ('428b0420', 4, 'mov eax,[rax+r12]'),
        ('48cf', 2, 'iretq'),
        ('4898', 2, 'cdqe'),
        ('4899', 2, 'cqo'),
        ('6698', 2, 'cbw'),
        ('e3fe', 2, 'jrcxz 00000100 ($-2)'),
        ('67e3fe', 3, 'jecxz 00000101 ($-2)'),
        ('66440f6fc1', 5, 'movdqa xmm8,xmm1'),
        ('66480f6ec0', 5, 'movq xmm0,rax'),
        ('664c0f7ec0', 5, 'movq rax,xmm8'),
        ('0f6ec0', 3, 'movd mm0,eax'),
        ('f348a5', 3, 'repe movsq'),
        ('4863c1', 3, 'movsxd rax,ecx'),
        ('486307', 3, 'movsxd rax,[rdi]'),
        ('f390', 2, 'pause'),
        ('90', 1, 'nop'),
        ('4190', 2, 'xchg r8d,eax'),
        ('4987c0', 3, 'xchg r8,rax'),
        ('662e0f1f840000000000', 10, 'nop word [rax+rax+00000000]'),
        ('6aff', 2, 'push FFFFFFFFFFFFFFFF'),
        ('6800000080', 5, 'push FFFFFFFF80000000'),
        ('440f20c0', 4, 'mov rax,CR8'),
        ('410f22dc', 4, 'mov CR3,r12'),
        ('48c7c0ffffffff', 7, 'mov rax,FFFFFFFFFFFFFFFF'),
        ('66c7030100', 5, 'mov word [rbx],0001'),
        ('490fc8', 3, 'bswap r8'),
        ('0fc8', 2, 'bswap eax'),
        ('f2490f2ac4', 5, 'cvtsi2sd xmm0,r12'),
        ('f3480f2dc1', 5, 'cvtss2si rax,xmm1'),
        ('480fc307', 4, 'movnti [rdi],rax'),
        ('c407', 1, 'db C4'),
        ('06', 1, 'db 06'),
        ('9a', 1, 'db 9A'),
        ('480fc70f', 1, 'db 48'),
        ('0f34', 1, 'db 0F'),
        ('484089c0', 4, 'mov eax,eax'),
        ('486689c0', 4, 'mov ax,ax'),
        ('9c', 1, 'pushfq'),
        ('669c', 2, 'pushf'),
        ('0fa8', 2, 'push gs'),
        ('8f00', 2, 'pop qword [rax]'),
        ('48ed', 2, 'in eax,dx'),
        ('0fc2051000000002', 8, 'cmpleps xmm0,[00000118]'),
        ('0f0f05100000009e', 8, 'pfadd mm0,[00000118]'),
        ('dd0510000000', 6, 'fldq [00000116]'),
    ],
    'i7-64': [
        ('480fc70f', 4, 'cmpxchg16b [rdi]'), ('480fc7cf', 1, 'db 48'), ('0fc70f', 3, 'cmpxchg8b qword [rdi]'), ('0f01f9', 3, 'rdtscp'), ('0f01f8', 3, 'swapgs'),
        ('0f34', 2, 'sysenter'), ('0f35', 2, 'sysexit'), ('480f35', 3, 'sysexitq'), ('9e', 1, 'sahf'), ('9f', 1, 'lahf'),
        ('f3480fb8c1', 5, 'popcnt rax,rcx'), ('66f30fb8c1', 5, 'popcnt ax,cx'), ('0fb8c1', 1, 'db 0F'),
        ('f2480f38f1c1', 6, 'crc32 rax,rcx'), ('f2440f38f0c1', 6, 'crc32 r8d,cl'), ('66f20f38f1c1', 6, 'crc32 eax,cx'), ('f20f38f007', 5, 'crc32 eax,byte [rdi]'),
        ('66450f3800c1', 6, 'pshufb xmm8,xmm9'), ('0f3800c1', 4, 'pshufb mm0,mm1'), ('660f3a0fc105', 6, 'palignr xmm0,xmm1,05'), ('660f382a07', 5, 'movntdqa xmm0,[rdi]'), ('660f382ac1', 1, 'db 66'),
        ('66480f3a16c801', 7, 'pextrq rax,xmm1,01'), ('660f3a16c801', 6, 'pextrd eax,xmm1,01'), ('660f3a14c801', 6, 'pextrb eax,xmm1,01'), ('66480f3a22c801', 7, 'pinsrq xmm1,rax,01'), ('660f3a17c803', 6, 'extractps eax,xmm1,03'),
        ('660f3a63c10c', 6, 'pcmpistri xmm0,xmm1,0C'), ('f20ff007', 4, 'lddqu xmm0,[rdi]'), ('f20ff0c1', 1, 'db F2'), ('f20f12c1', 4, 'movddup xmm0,xmm1'), ('f30f16c1', 4, 'movshdup xmm0,xmm1'), ('660fd0c1', 4, 'addsubpd xmm0,xmm1'),
    ],
}
D3 = {0x0c: 'pi2fw', 0x1c: 'pf2iw', 0x8a: 'pfnacc', 0x8e: 'pfpnacc', 0xbb: 'pswapd', 0x0d: 'pi2fd', 0x1d: 'pf2id', 0x90: 'pfcmpge', 0x94: 'pfmin', 0x96: 'pfrcp', 0x97: 'pfrsqrt', 0x9a: 'pfsub', 0x9e: 'pfadd', 0xa0: 'pfcmpgt',
      0xa4: 'pfmax', 0xa6: 'pfrcpit1', 0xa7: 'pfrsqit1', 0xaa: 'pfsubr', 0xae: 'pfacc', 0xb0: 'pfcmpeq', 0xb4: 'pfmul', 0xb6: 'pfrcpit2',
      0xb7: 'pmulhrw', 0xbf: 'pavgusb'}

for op, text in enumerate(T8080):
    size = 3 if 'W' in text else 2 if 'B' in text else 1
    LISTS['8080'].append(('%02x3412' % op, size, text.replace('W', '1234').replace('B', '34')))
for op in range(256):
    LISTS['p4'].append(('0f0fc1%02x' % op, 4 if op in D3 else 1, D3[op] + ' mm0,mm1' if op in D3 else 'db 0F'))
LISTS['p4'] += [(c, 1, 'db ' + c[:2].upper()) for c in ('0f01f9', 'f30fb8c1', 'f20f38f1c1', '660f3800c1', '660f3a0fc105', 'f20f12c1', 'f30f16c1', '660f7cc1', 'f20ff007')]
LISTS['p4'] += [('0f0f4005b4', 5, 'pfmul mm0,[bx+si+05]'), ('0f0f0634129e', 6, 'pfadd mm0,[1234]')]

wrong = total = 0
for cpu, tests in LISTS.items():
    out = subprocess.run([sys.argv[1]] + (['p4', '64'] if cpu == '64' else ['i7', '64'] if cpu == 'i7-64' else [cpu, '16']), input=''.join(t[0] + '\n' for t in tests), stdout=subprocess.PIPE, universal_newlines=True).stdout.splitlines()
    for (code, size, text), l in zip(tests, out):
        total += 1
        if l.split() != [str(size)] + text.split():
            wrong += 1
            print('%s %s: "%s", should be "%d %s"' % (cpu, code, l, size, text))
print('%d tests, %d wrong' % (total, wrong))
sys.exit(wrong != 0)
