#!/usr/bin/env python3
"""ndisasm.py DISASMTEST

Compares disasmtest (cputype=core_i7) with ndisasm: all one byte and 0F opcodes, without a prefix and with 66h, F2h and
F3h, every reg field with a register and memory operand, 16-bit, 32-bit and 64-bit code (there also with REX
prefixes). The length, the name of the
instruction and its registers and immediates must be the same. Prints the differences that are not in the lists of
known ones."""
import multiprocessing, re, subprocess, sys

BLOCK = 32
TAIL = [0x11, 0x22, 0x33, 0x44, 0x15, 0x16]

# the same instruction under another name: ndisasm's -> ours
NAMES = dict(jz='je', jnz='jne', jna='jbe', jng='jle', jpe='jpe', retn='ret', fcompp='fcompp', cmovna='cmovbe', cmova='cmovnbe',
             setna='setbe', seta='setnbe', setng='setle', setpe='setp', setpo='setnp', sal='shl', salc='setalc', int1='icebp', int3='int',
             xlatb='xlat', wait='fwait', cmovng='cmovle', cmovnl='cmovge', cmovpe='cmovp', cmovpo='cmovnp')
J2 = dict(jc='jb', jnc='jnb', je='jz', jne='jnz', jpe='jp', jpo='jnp', jnbe='ja', jae='jnb', jnl='jge')
# not emulated, so the disassembler shows db: SSE4A, AES and later, Cyrix, system instructions of later CPUs
LATER = set('''extrq insertq movbe aadd aand aor axor adcx adox aesdec aesdeclast aesenc aesenclast aesimc aeskeygenassist enqcmd enqcmds gf2p8affineinvqb
gf2p8affineqb gf2p8mulb invept invpcid invvpid movdir64b pclmulqdq pclmulhqhqdq pclmullqlqdq pclmulhqlqdq pclmullqhqdq sha1msg2 sha1nexte sha1rnds4
sha256msg1 sha256msg2 sha256rnds2 wrssd wrssq wrussd wrussq movdiri movntsd movntss sha1msg1 cpu_read cpu_write dmint getsec
jmpe paveb pdistib pmagw pmvlzb psubsiw pmvzb pmvnzb pmvgezb pmulhriw pmachriw pmulhrwc rdshr wrshr rsdc rsldt rsts svdc svldt svts smint rsm
ptwrite rdpid rdrand rdseed rstorssp setssbsy vmclear vmptrld vmptrst vmread vmwrite vmxon xresldtrk xrstors xsavec xsaves xrstor xsave
ud0 ud1 rdfsbase rdgsbase wrfsbase wrgsbase mwait monitor vmcall vmmcall vmgexit xsetbv xgetbv vmovupd xsave xrstor xsaveopt cldemote clwb clflushopt tpause umonitor umwait incsspd clrssbsy'''.split())
FPU = {'fst', 'fist', 'fldcw', 'fxsave', 'ftst', 'fsqrt', 'fprem', 'frndint', 'fbld', 'fcmovb'}
PREFIX64 = ((), (0x66,), (0xf2,), (0xf3,), (0x40,), (0x41,), (0x44,), (0x48,), (0x4d,), (0x66, 0x4c), (0x66, 0x41), (0xf2, 0x49), (0xf3, 0x4c))
PREFIXES = {'rep', 'repe', 'repne', 'lock', 'o16', 'o32', 'o64', 'a16', 'a32', 'bnd', 'xacquire', 'xrelease'}
REG = re.compile(r'\b(?:r(?:8|9|1[0-5])[dwb]?|xmm1[0-5]|cr8|[sb]pl|[sd]il|r[abcd]x|r[sbi]p|r[sd]i|e?[abcd]x|[abcd][lh]|e?[sb]p|e?[sd]i|[cdefgs]s|xmm[0-7]|mm[0-7]|st\(?[0-7]\)?|[cdt]r[0-7])\b')

# valid for the emulation, but not for ndisasm, or shown in another way, seen and right
KNOWN = [r'0f(1[89a-f])', r'82', r'0f(b7|bf)', r'0fc[89a-f]', r'fe(f|3|7)', r'dc[cdef]|dcc', r'dcd', r'dd(c[89a-f])', r'd9d[89a-f]', r'9b', r'c[67]', r'cf',
         r'0fae[ef]', r'0f(bc|bd)', r'8c', r'0f77', r'8e|63', r'(de|df)d', r'ff[de]', r'0fae', r'dbe', r'dfc',
         r'0f2[0-6]', r'90', r'0fc4', r'8f', r'6[01]|9[cd]', r'0f0d', r'c2|c3|ca', r'0f9', r'c[01][37f]', r'cb', r'0f0[019]', r'0f38(1[045])', r'0f3a20', r'f[67][04c][89a-f]', r'd[0-3](3|7|f)']

# 64-bit code: as AMD's CPUs do it. Near jumps with 66h have a 16-bit offset, no SYSENTER and SYSEXIT, no CMPXCHG16B on the first
# Opterons: see opcodes.py for these. REX.W does nothing for IN, OUT, INS and OUTS, and ndisasm takes some SSE instructions with it for Cyrix ones
KNOWN64 = [r'e[89]|0f8', r'd6', r'0f3[45]', r'0fc7', r'e[57]|e[df]|6[df]', r'0f5[1259d]', r'0f50', r'0f07']

def norm(t):
    t = t.lower().split(';')[0].strip()
    w = t.replace(',', ', ').split()
    while w and (w[0] in PREFIXES or w[0].startswith('rex')): w.pop(0)
    if not w or w[0] == 'db': return 'db', ()
    name, rest = w[0], ''.join(w[1:])
    if name.startswith('fn') and name != 'fnop': name = 'f' + name[2:]
    if name.startswith('f') and name[-1] in 'qwt' and name not in FPU: name = name[:-1]    # fldq = fld qword
    if name == 'fs' and t.startswith('fst'): name = 'fst'
    name = NAMES.get(name.strip('[]'), name.strip('[]'))
    name = J2.get(name, name)
    if name.startswith(('cmov', 'set')):
        m = re.match(r'(cmov|set)(.*)', name)
        name = m[1] + dict(c='b', nc='nb', ae='nb', e='z', ne='nz', nae='b', a='nbe', na='be', nge='l', nl='ge', g='g').get(m[2], m[2])
    rest = re.sub(r'\b(st)\(?([0-7])\)?', r'\1\2', rest)
    return name, tuple(sorted(set(REG.findall(rest)) - {'ds', 'ss', 'es', 'cs'}))

def m_is_mem(t):
    i = t.index(0x0f)
    return t[i + (3 if t[i + 1] in (0x38, 0x3a) else 2)] < 0xc0

def compare(bits):
    diff = {}
    total = known = 0
    tests = []
    for page in ((), (0x0f,), (0x0f, 0x38), (0x0f, 0x3a)):
        for op in range(256):
            if not page and op in (0x0f, 0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65, 0x66, 0x67, 0xf0, 0xf2, 0xf3): continue
            if not page and bits == 64 and op in range(0x40, 0x50): continue
            for p in PREFIX64 if bits == 64 else ((), (0x66,), (0xf2,), (0xf3,)):
                for reg in range(8):
                    for m in (0xc1, 0x07, 0x41):
                        tests.append(bytes(p) + bytes(page) + bytes([op, m | reg << 3]) + bytes(TAIL))
    image = b''.join(t.ljust(BLOCK, b'\x90') for t in tests)
    out = subprocess.run(['ndisasm', '-b%d' % bits, '-'], input=image, stdout=subprocess.PIPE).stdout.decode()
    theirs = {}
    last = None
    for l in out.splitlines():
        if l.startswith(' '):
            theirs[last][0] += len(l.strip().lstrip('-')) // 2
            continue
        a, b, t = l.split(None, 2)
        last = int(a, 16)
        theirs[last] = [len(b) // 2, t]
    ours = subprocess.run([sys.argv[1], 'i7', str(bits)], input='\n'.join(t.hex() for t in tests) + '\n', stdout=subprocess.PIPE,
                          universal_newlines=True).stdout.splitlines()
    for i, t in enumerate(tests):
        total += 1
        n, text = ours[i].split(None, 1)
        tn, tt = theirs.get(i * BLOCK, (0, 'none'))
        a, b = norm(text), norm(tt)
        if a[0] == 'db' and (b[0] == 'db' or b[0] in LATER): continue
        if int(n) == tn and a == b: continue
        if any(re.match((r'(66|f2|f3)?(4[0-9a-f])?(%s)' if bits == 64 else r'(66|f2|f3)?(%s)') % k, t.hex()) for k in KNOWN + (KNOWN64 if bits == 64 else [])): known += 1; continue
        if 'mm12' in tt and m_is_mem(t): known += 1; continue    # an operand in memory, or registers only: ndisasm shows xmm12
        key = (a[0], b[0], 'length' if int(n) != tn else 'operands' if a[0] == b[0] else 'name')
        diff.setdefault(key, []).append('%d-bit %-24s %s %-32s| %d %s' % (bits, t.hex(), n, text, tn, tt))
    return diff, total, known

def main():
    diff = {}
    total = known = 0
    with multiprocessing.Pool(3) as pool:
        for d, t, k in pool.map(compare, (64, 16, 32)):
            total += t; known += k
            for key, v in d.items(): diff.setdefault(key, []).extend(v)
    for k, v in sorted(diff.items()): print('%4d  %s' % (len(v), v[0]))
    print('%d encodings, %d with a known difference, %d other kinds of differences' % (total, known, len(diff)))
    return 1 if diff else 0

if __name__ == '__main__': sys.exit(main())
