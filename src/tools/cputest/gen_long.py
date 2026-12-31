#!/usr/bin/env python3
"""LONGI.COM: the instructions of 64-bit mode (and of compatibility mode, 32-bit code) on random and edge values, for
comparing the 64-bit core with core=kvm, which runs them on the host CPU. One line per instruction: its number and a checksum
over 48 runs, made from the registers, the flags that are defined, the memory around the operand, the stack, XMM0 to XMM15
and MXCSR, and the exception with its error code and address. The comments in longi.asm say which instruction a number is.
LONGS.COM: the same for sequences of 6 to 20 or so random instructions with jumps, for what a dynamic core keeps from one
to the next. LONGC.COM: such sequences in 32-bit code. LONG3D.COM: 3DNow!. LONG4.COM: SSE3 to SSE4.2 (cputype=core_i7). The others: cputype=opteron, plain DOS. Memory from 2 MB to 4 MB is overwritten."""
import os, random, re, sys
random.seed(6464)
out = sys.argv[1] if len(sys.argv) > 1 else "."

N64 = "rax rcx rdx rbx rsp rbp rsi rdi r8 r9 r10 r11 r12 r13 r14 r15".split()
N32 = "eax ecx edx ebx esp ebp esi edi r8d r9d r10d r11d r12d r13d r14d r15d".split()
N16 = "ax cx dx bx sp bp si di r8w r9w r10w r11w r12w r13w r14w r15w".split()
N8 = "al cl dl bl spl bpl sil dil r8b r9b r10b r11b r12b r13b r14b r15b".split()
NAMES = {1: N8, 2: N16, 4: N32, 8: N64}
SIZE = {1: "byte", 2: "word", 4: "dword", 8: "qword", 10: "tword", 16: "oword"}
CF, PF, AF, ZF, SF, OF = 1, 4, 0x10, 0x40, 0x80, 0x800
ALL = CF | PF | AF | ZF | SF | OF
# flags of a test
COMPAT, SSE, FLOAT, HIGH, DF, SMALLC, X87 = 1, 2, 4, 8, 16, 32, 64
tests = []

def T(text, undef=0, flags=0, base=(), index=()):
    a = sum(1 << r for r in set(base)); s = sum(1 << r for r in set(index) - set(base))
    tests.append((text, undef, flags, a, s))

def reg(size, no=(4,)):
    while True:
        r = random.randrange(16)
        if r not in no: return r

def mem(kind=None, no=()):
    """an address: text, base registers, index registers, flags"""
    kind = random.randrange(10) if kind is None else kind
    no = tuple(no)
    b = reg(8, no + (4,)); i = reg(8, no + (4, b)); s = random.choice((1, 2, 4, 8)); d = random.randrange(-60, 60)
    if kind == 0: return "[%s]" % N64[b], (b,), (), 0
    if kind == 1: return "[%s%+d]" % (N64[b], d), (b,), (), 0
    if kind == 2: return "[%s%+d]" % (N64[b], random.randrange(128, 160)), (b,), (), 0
    if kind == 3: return "[%s+%s*%d%+d]" % (N64[b], N64[i], s, d), (b,), (i,), 0
    if kind == 4: return "[nosplit %s*%d+BUF+%d]" % (N64[i], s, d + 60), (), (i,), 0
    if kind == 5: return "[abs BUF+%d]" % (d + 60), (), (), 0
    if kind == 6: return "[rel $+%d]" % (0x140 + d), (), (), 0
    if kind == 7: return "[%s%+d]" % (N32[b], d), (b,), (), HIGH
    if kind == 8: return "[%s+%s*%d%+d]" % (N32[b], N32[i], s, d), (b,), (i,), HIGH
    return "[%s+%d]" % (N64[4], d + 60), (), (), 0

def M(fmt, size, undef=0, flags=0, kind=None, no=()):
    """fmt with %s for the memory operand, without its size for the instructions with an XMM register"""
    m, b, i, f = mem(kind, no)
    if flags & SSE and size < 16: T(fmt % m, undef, flags | f, b, i); return
    T(fmt % (SIZE[size] + " " + m), undef, flags | f, b, i)

def imm(size):
    v = random.choice((random.getrandbits(8), random.getrandbits(32), 0x7f, 0x80, 1, 0xffffffff))
    if size == 1: return str(v & 0xff)
    if size == 2: return str(v & 0xffff)
    v &= 0xffffffff
    return str(v - (1 << 32) if v >> 31 else v)

# arithmetic
for op in "add or adc sbb and sub xor cmp".split():
    u = AF if op in ("or", "and", "xor") else 0
    for z in (1, 2, 4, 8):
        n = NAMES[z]
        for k in range(2): T("%s %s,%s" % (op, n[reg(z)], n[reg(z)]), u)
        M("%s %%s,%s" % (op, n[reg(z)]), z, u); M("%s %s,%%s" % (op, n[reg(z)]), z, u)
        T("%s %s,%s" % (op, n[reg(z)], imm(z)), u); T("%s %s,%s" % (op, n[0], imm(z)), u)
        M("%s %%s,%s" % (op, imm(z)), z, u)
        if z > 1: M("%s %%s,byte %d" % (op, random.randrange(-128, 128)), z, u, kind=6); T("%s %s,byte %d" % (op, n[reg(z)], random.randrange(-128, 128)), u)
    T("%s ah,ch" % op, u); T("%s dl,bh" % op, u)
for z in (1, 2, 4, 8):
    n = NAMES[z]
    T("test %s,%s" % (n[reg(z)], n[reg(z)]), AF); M("test %%s,%s" % n[reg(z)], z, AF); T("test %s,%s" % (n[0], imm(z)), AF)
    M("test %%s,%s" % imm(z), z, AF, kind=6); T("test %s,%s" % (n[reg(z)], imm(z)), AF)
    for op in ("inc", "dec", "neg", "not"): T("%s %s" % (op, n[reg(z)])); M("%s %%s" % op, z)
    for op in ("lock inc", "lock neg"): M("%s %%s" % op, z)
    for op in "rol ror rcl rcr shl shr sar".split():
        shift = op in ("shl", "shr", "sar"); u = AF if shift else 0
        T("%s %s,1" % (op, n[reg(z)]), u); M("%s %%s,1" % op, z, u)
        for k in range(2):
            c = random.randrange(2, 70); T("%s %s,%d" % (op, n[reg(z)], c), u | OF); M("%s %%s,%d" % (op, c), z, u | OF)
        T("%s %s,cl" % (op, n[reg(z, (4, 1))]), u | OF); M("%s %%s,cl" % op, z, u | OF, no=(1,))
    for op in ("mul", "imul"):
        for k in range(2): T("%s %s" % (op, n[reg(z)]), SF | ZF | AF | PF); M("%s %%s" % op, z, SF | ZF | AF | PF)
    for op in ("div", "idiv"):
        for k in range(2):
            T("%s %s" % (op, n[reg(z)]), ALL); M("%s %%s" % op, z, ALL)
            wide = {1: "cbw", 2: "cwd", 4: "cdq", 8: "cqo"}[z] if op == "idiv" else ("mov ah,0" if z == 1 else "xor edx,edx")
            T("%s\n\t%s %s" % (wide, op, n[reg(z, (0, 2, 4))]), ALL)
    T("xchg %s,%s" % (n[reg(z)], n[reg(z)])); M("xchg %%s,%s" % n[reg(z)], z)
    T("xadd %s,%s" % (n[reg(z)], n[reg(z)])); M("xadd %%s,%s" % n[reg(z)], z); M("lock xadd %%s,%s" % n[reg(z)], z)
    T("cmpxchg %s,%s" % (n[reg(z)], n[reg(z)])); M("cmpxchg %%s,%s" % n[reg(z)], z)
    T("mov %s,%s\n\tcmpxchg %s,%s" % (n[3], n[0], n[3], n[reg(z)]))
    M("mov %s,%%s" % n[reg(z)], z); M("mov %%s,%s" % n[reg(z)], z); T("mov %s,%s" % (n[reg(z)], n[reg(z)]))
    M("mov %%s,%s" % imm(z), z); T("mov %s,%s" % (n[reg(z)], imm(z)))
    T("mov %s,[qword BUF+8]" % n[0]); T("mov [qword BUF+8],%s" % n[0])
T("mov r11,0x123456789abcdef0"); T("mov rax,0xfedcba9876543210")
T("mov ah,bl"); T("mov ch,dh"); T("mov dh,[abs BUF+1]"); T("add bh,ah"); T("db 0x40\n\tadd bh,ah"); T("movzx eax,bh"); T("movsx edx,ch")
for z in (2, 4, 8):
    n = NAMES[z]
    for k in range(3): T("imul %s,%s" % (n[reg(z)], n[reg(z)]), SF | ZF | AF | PF)
    M("imul %s,%%s" % n[reg(z)], z, SF | ZF | AF | PF)
    T("imul %s,%s,%s" % (n[reg(z)], n[reg(z)], imm(z)), SF | ZF | AF | PF); T("imul %s,%s,byte %d" % (n[reg(z)], n[reg(z)], random.randrange(-128, 128)), SF | ZF | AF | PF)
    M("imul %s,%%s,%s" % (n[reg(z)], imm(z)), z, SF | ZF | AF | PF, kind=6); M("imul %s,%%s,byte -7" % n[reg(z)], z, SF | ZF | AF | PF, kind=6)
    for op in ("bt", "bts", "btr", "btc"):
        u = OF | SF | AF | PF
        T("%s %s,%s" % (op, n[reg(z)], n[reg(z)]), u); T("%s %s,%d" % (op, n[reg(z)], random.randrange(256)), u)
        M("%s %%s,%d" % (op, random.randrange(256)), z, u)
        r = reg(z, (4, 5, 3))
        T("movsx %s,%s\n\t%s [rbx],%s" % (N32[r] if z == 2 else n[r], N8[r], op, n[r]), u, 0, (3,))
    for op in ("bsf", "bsr"): T("%s %s,%s" % (op, n[reg(z)], n[reg(z)]), ALL & ~ZF); M("%s %s,%%s" % (op, n[reg(z)]), z, ALL & ~ZF)
    for op in ("shld", "shrd"):
        for k in range(2):
            c = random.randrange(2, 16 if z == 2 else 70); u = AF | OF
            T("%s %s,%s,%d" % (op, n[reg(z)], n[reg(z)], c), u); M("%s %%s,%s,%d" % (op, n[reg(z)], c), z, u)
        T("%s %s,%s,1" % (op, n[reg(z)], n[reg(z)]), AF)
        if z > 2: T("%s %s,%s,cl" % (op, n[reg(z)], n[reg(z)]), AF | OF); M("%s %%s,%s,cl" % (op, n[reg(z)]), z, AF | OF, no=(1,))
    for op in ("movzx", "movsx"):
        for y in (1, 2):
            if y < z: T("%s %s,%s" % (op, n[reg(z)], NAMES[y][reg(y)])); M("%s %s,%%s" % (op, n[reg(z)]), y)
    for k in range(8):
        m, b, i, f = mem(random.choice((1, 2, 3, 4, 6, 7, 8))); T("lea %s,%s" % (n[reg(z)], m), 0, f, b if k < 5 else (), i if k < 5 else ())
    T("lea %s,[rbp+r13*8+0x12345678]" % n[reg(z)]); T("lea %s,[r12+rbp]" % n[reg(z)]); T("lea %s,[rsp+rax*2-5]" % n[reg(z)])
for a, b in ((8, 4), (4, 4), (2, 2)):
    T("db %s0x63,0xc%d" % ({8: "0x4d,", 4: "0x45,", 2: "0x66,0x45,"}[a], reg(8, (4,)) & 7)); T("db %s0x63,0x03" % {8: "0x48,", 4: "", 2: "0x66,"}[a], 0, 0, (3,))
for t in "cbw cwde cdqe cwd cdq cqo".split(): T(t)
for r in (1, 6, 9, 13): T("bswap %s" % N32[r]); T("bswap %s" % N64[r]); T("xchg eax,%s" % N32[r]); T("xchg rax,%s" % N64[r]); T("xchg ax,%s" % N16[r])
T("cmpxchg8b [rbx]", 0, 0, (3,)); T("mov eax,[rdi]\n\tmov edx,[rdi+4]\n\tcmpxchg8b [rdi]", 0, 0, (7,))
T("xlatb", 0, 0, (3,)); T("db 0x67\n\txlatb", 0, HIGH, (3,))
for t in "clc stc cmc cld std nop pause".split(): T(t)
for c in range(16):
    T("cmov%s %s,%s" % ("o no b nb z nz be nbe s ns p np l nl le nle".split()[c], N64[reg(8)], N64[reg(8)])); T("db 0x0f,0x%02x,0xd1" % (0x40 + c)); M("cmov%s %s,%%s" % ("o no b nb z nz be nbe s ns p np l nl le nle".split()[c], N16[reg(2)]), 2)
    T("db 0x40,0x0f,0x%02x,0xc7" % (0x90 + c)); T("db 0x%02x,2,0xb0,0x5a" % (0x70 + c)); T("db 0x0f,0x%02x,2,0,0,0,0xb0,0x5a" % (0x80 + c))
    for a, b in (("add", 1), ("sub", 8), ("xor", 4), ("shl", 8)): T("%s %s,%s\n\tdb 0x40,0x0f,0x%02x,0xc7" % (a, "%s" % NAMES[b][2], NAMES[b][1] if a != "shl" else "1", 0x90 + c), AF)
for op in (0xe0, 0xe1, 0xe2, 0xe3): T("db 0x%02x,2,0xb0,0x5a" % op, 0, SMALLC); T("db 0x67,0x%02x,2,0xb0,0x5a" % op, 0, SMALLC)

# the stack, and near branches
for r in (0, 4, 5, 9, 12): T("push %s" % N64[r]); T("push %s" % N16[r]); T("pop %s" % N64[r]); T("pop %s" % N16[r])
M("push %s", 8); M("push %s", 2); M("pop %s", 8); M("pop %s", 2); T("pop qword [rsp]"); T("pop qword [rsp+8]"); T("push qword [rsp+8]")
T("push -5"); T("push 0x12345678"); T("push word 0x1234"); T("push -0x12345678"); T("pushfq\n\tpop rax\n\tand eax,0x8ff"); T("pushfw\n\tpop cx\n\tand ecx,0xff")
T("and dword [rsp],0x8d5\n\tpopfq"); T("push fs"); T("push gs"); T("mov eax,ds"); T("mov rax,cs"); T("mov r9w,ss"); T("mov [rdi],cs", 0, 0, (7,))
T("db 0xe8,2,0,0,0,0xeb,1,0xc3"); T("db 0xe8,2,0,0,0,0xeb,3,0xc2,8,0"); T("lea rax,[rel $+9]\n\tcall rax"); T("lea r9,[rel $+10]\n\tjmp r9") ; T("enter 16,0"); T("enter 32,1")
T("mov rbp,rsp\n\tenter 8,3"); T("mov rbp,rsp\n\tleave"); T("db 0x66\n\tenter 16,0"); T("lea rbp,[rsp+8]\n\tdb 0x66,0xc9")
T("jmp short $+4\n\tmov al,1"); T("db 0xe9,2,0,0,0,0xb0,1")
T("bts rcx,40\n\tpush rcx\n\tret"); T("bts rcx,40\n\tjmp rcx"); T("bts rdx,40\n\tcall rdx")

# strings
for z, c in ((1, "b"), (2, "w"), (4, "d"), (8, "q")):
    for op in ("movs", "stos", "lods", "scas", "cmps"):
        b = [r for r in (6, 7) if not (r == 6 and op in ("stos", "scas")) and not (r == 7 and op == "lods")]
        T(op + c, 0, DF, b); T("rep " + op + c if op in ("movs", "stos", "lods") else "repe " + op + c, 0, DF | SMALLC, b)
        T("db 0x67\n\trep " + op + c if op in ("movs", "stos", "lods") else "db 0x67\n\trepne " + op + c, 0, DF | SMALLC | HIGH, b)
        if op == "movs": T("lea rdi,[rsi+%d]\n\trep movs%s" % (z, c), 0, SMALLC, b)
        if op == "scas": T("mov %s,[rdi+%d]\n\trepne scas%s" % (NAMES[z][0], z * 3, c), 0, SMALLC, b)
        if op == "cmps": T("push rsi\n\tpush rdi\n\tmov ecx,4\n\trep movsq\n\tpop rdi\n\tpop rsi\n\tmov ecx,3\n\trepe cmps%s" % c, 0, 0, b)

# faults (bit 40 makes an address one that is not mapped, or not canonical), and instructions that do not exist
for t in ("bts rcx,40\n\tmov al,[rcx]", "bts rdx,40\n\tmov [rdx],r8", "bts r9,40\n\tadd [r9],eax", "db 0x6", "db 0x27", "db 0x37", "db 0x60", "db 0x62,0xc0", "db 0x82,0xc0,1", "db 0x9a,0,0,0,0,0,0", "db 0xce", "db 0xd4,10",
          "db 0xea,0,0,0,0,0,0", "db 0xc4,0xc0", "ud2", "int3", "int 0x21", "db 0xf0,0x90", "db 0xf0,0x01,0xc0", "db 0xf0,0x8b,0x07", "db 0xf0,0x0f,0xa3,0x07", "db 0x0f,0xff,0xc0",
          "db 0xc6,0xc8,0", "db 0xfe,0xd0", "db 0xff,0xf8", "db 0x8e,0xc8", "db 0x8c,0xf0", "db 0x8d,0xc0", "db 0x0f,0xba,0xc0,1", "mov eax,0xfff8\n\tmov ds,eax", "mov eax,8\n\tmov ss,eax",
          "mov eax,0x10\n\tmov es,eax", "mov eax,0\n\tmov ss,eax", "mov eax,3\n\tmov ss,eax", "verr ax", "verw cx", "mov eax,8\n\tlar ebx,ax", "mov eax,8\n\tlsl rbx,ax", "mov eax,0x30\n\tlar ebx,ax",
          "mov eax,0x10\n\tverw ax", "mov eax,8\n\tverw ax", "mov eax,8\n\tverr ax", "mov eax,0x40\n\tlsl ecx,ax", "str eax", "sldt eax", "smsw eax", "smsw rax", "smsw ax",
          "push 0\n\tpush 0\n\to64 retf", "push 0x13\n\tpush 0\n\to64 retf", "db 0x0f,0x20,0xc8", "mov rax,cr4\n\tor eax,0x4000\n\tmov cr4,rax",
          "mov rax,cr0\n\tbts rax,32\n\tmov cr0,rax", "mov eax,0x10\n\tmov cr8,rax", "bts rax,33\n\tmov dr7,rax", "mov ecx,0x12345678\n\trdmsr", "db 0x0f,0x34",
          "mov ecx,0xc0000100\n\tmov edx,0x8000\n\twrmsr", "mov ecx,0xc0000100\n\txor eax,eax\n\tmov edx,0xffffff\n\twrmsr"):
    # the dynamic core does not store flags that the next instruction sets, also if that one faults
    T(t, ALL if t.startswith(("lar", "verr", "verw")) or t.endswith("add [r9],eax") else 0)
for r in range(8): T("bts rcx,40\n\tmov %s,[rcx+8]" % N64[r + 8])
T("mov ax,[rbx+0x7fffffff]", 0, 0, (3,)); T("mov eax,[rsp+rcx]"); T("bts rbp,40\n\tmov eax,[rbp]"); T("db 0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x90"); T("db 0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x90")

# REX in places where it does not count, prefixes in another order, segment prefixes
for t in ("db 0x48,0x66,0x01,0xc8", "db 0x66,0x48,0x01,0xc8", "db 0x4f,0x2e,0x01,0xc8", "db 0x41,0x90", "db 0x49,0x90", "db 0x48,0x90", "db 0x48,0x40,0x01,0xc8", "db 0xf2,0x48,0x01,0xc8", "db 0x44,0x88,0xe0",
          "db 0x2e,0x74,2,0xb0,0x5a", "db 0x26,0x8b,0x07", "db 0x36,0x8b,0x07", "db 0x67,0x48,0x8b,0x07", "db 0x4b,0x8b,0x04,0x27", "db 0x43,0x8b,0x44,0x25,0"):
    T(t, 0, 0, (7, 15, 13), (12,))
for t in ("mov rax,[fs:rdi]", "add [gs:rdi],ecx", "mov eax,[fs:edi+4]", "lea rax,[fs:rdi]", "fs lodsq", "push qword [gs:rdi]"): T(t, 0, 0, (6, 7))

# SSE and SSE2 with the upper registers and REX.W
X = lambda: "xmm%d" % random.randrange(16)
def S(fmt, size, f=0):
    T(fmt % X(), 0, SSE | f); m, b, i, fl = mem(); T(fmt % m, 0, SSE | f | fl, b, i)
for op, z in [(o + p, {"ps": 16, "pd": 16, "ss": 4, "sd": 8}[p]) for o in ("add", "sub", "mul", "div", "min", "max", "sqrt") for p in ("ps", "pd", "ss", "sd")]:
    for k in range(2): S("%s %s,%%s" % (op, X()), z, FLOAT)
for op in ("andps", "xorpd", "andnps", "orpd", "unpcklps", "unpckhpd", "pand", "pxor", "por", "pandn", "paddb", "paddq", "psubd", "psubusw", "pmullw", "pmuludq", "pmaddwd", "psadbw", "pcmpeqd", "pcmpgtb", "punpcklqdq",
           "punpckhbw", "packssdw", "packuswb", "pminub", "pmaxsw", "pavgb", "psllw", "psrlq", "psrad"): S("%s %s,%%s" % (op, X()), 16)
for op in ("shufps", "shufpd", "pshufd", "pshuflw", "pshufhw"): S("%s %s,%%s,%d" % (op, X(), random.randrange(256)), 16)
for op, z in (("cmpps", 16), ("cmppd", 16), ("cmpss", 4), ("cmpsd", 8)):
    for k in range(4): S("%s %s,%%s,%d" % (op, X(), random.randrange(8)), z, FLOAT)
for op, z in (("comiss", 4), ("ucomiss", 4), ("comisd", 8), ("ucomisd", 8)): S("%s %s,%%s" % (op, X()), z, FLOAT)
for op, z in (("cvtps2pd", 8), ("cvtpd2ps", 16), ("cvtss2sd", 4), ("cvtsd2ss", 8), ("cvtdq2ps", 16), ("cvtps2dq", 16), ("cvttps2dq", 16), ("cvtdq2pd", 8), ("cvtpd2dq", 16), ("cvttpd2dq", 16)): S("%s %s,%%s" % (op, X()), z, FLOAT)
for g, z in ((N32, 4), (N64, 8)):
    for op in ("cvtsi2ss", "cvtsi2sd"):
        for k in range(3): T("%s %s,%s" % (op, X(), g[reg(8)]), 0, SSE | (FLOAT if k else 0))
        m, b, i, f = mem(); T("%s %s,%s %s" % (op, X(), SIZE[z], m), 0, SSE | f, b, i)
    for op, y in (("cvtss2si", 4), ("cvtsd2si", 8), ("cvttss2si", 4), ("cvttsd2si", 8)):
        for k in range(3): S("%s %s,%%s" % (op, g[reg(8)]), y, FLOAT)
    for t in ("mov%s %%s,%s", "mov%s %s,%%s"):
        w = "d" if z == 4 else "q"; T(t % (w, X()) % g[reg(8)], 0, SSE); M(t % (w, X()), z, 0, SSE)
    T("movmskps %s,%s" % (N32[reg(4)], X()), 0, SSE); T("movmskpd %s,%s" % (N32[reg(4)], X()), 0, SSE); T("pmovmskb %s,%s" % (N32[reg(4)], X()), 0, SSE)
    T("pextrw %s,%s,%d" % (N32[reg(4)], X(), random.randrange(256)), 0, SSE); T("pinsrw %s,%s,%d" % (X(), N32[reg(4)], random.randrange(256)), 0, SSE); M("pinsrw %s,%%s,%d" % (X(), random.randrange(256)), 2, 0, SSE)
    M("movnti %%s,%s" % g[reg(8)], z)
for op, z in (("movups", 16), ("movaps", 16), ("movupd", 16), ("movapd", 16), ("movdqa", 16), ("movdqu", 16), ("movss", 4), ("movsd", 8), ("movq", 8)):
    S("%s %s,%%s" % (op, X()), z); S("%s %%s,%s" % (op, X()), z)
for op, z in (("movlps", 8), ("movhps", 8), ("movlpd", 8), ("movhpd", 8)): M("%s %s,%%s" % (op, X()), z, 0, SSE); M("%s %%s,%s" % (op, X()), z, 0, SSE)
for op in ("movntps", "movntpd", "movntdq"): M("%s %%s,%s" % (op, X()), 16, 0, SSE)
T("movhlps xmm9,xmm3", 0, SSE); T("movlhps xmm2,xmm12", 0, SSE); T("maskmovdqu xmm3,xmm11", 0, SSE, (7,)); T("maskmovdqu xmm13,xmm1", 0, SSE, (7,))
for op in ("psllw", "psrld", "psraw", "psrlq", "pslldq", "psrldq"): T("%s xmm%d,%d" % (op, random.randrange(8, 16), random.randrange(20)), 0, SSE)
T("stmxcsr [rdi]", 0, SSE, (7,)); T("and dword [rdi],0xffbf\n\tldmxcsr [rdi]", 0, SSE, (7,)); T("and dword [rdi],~0x20040\n\tldmxcsr [rdi]", 0, SSE, (7,)); T("lfence"); T("mfence"); T("sfence"); T("clflush [rdi]", 0, 0, (7,)); T("prefetchnta [rcx]"); T("prefetchw [rcx]"); T("nop dword [rcx+rdx]")
# MMX: into XMM registers for the checksum
for op in ("paddw", "pmulhw", "psubsb", "pxor", "pcmpeqw", "punpckhwd", "pmuludq", "pavgw"):
    T("movdq2q mm3,xmm%d\n\tmovdq2q mm5,xmm9\n\t%s mm3,mm5\n\tmovq2dq xmm12,mm3\n\temms" % (random.randrange(16), op), 0, SSE)
    T("movdq2q mm3,xmm%d\n\t%s mm3,[r9]\n\tmovq2dq xmm12,mm3\n\temms" % (random.randrange(16), op), 0, SSE, (9,))
for t in ("movd mm1,r8d\n\tmovd r9d,mm1\n\temms", "movq mm1,r8\n\tmovq r9,mm1\n\temms", "movq mm1,[r8]\n\tmovq [r9],mm1\n\temms", "movq mm2,r8\n\tpmovmskb r10d,mm2\n\temms", "movq mm2,r8\n\tpextrw r10d,mm2,3\n\temms",
          "movq mm2,r8\n\tpinsrw mm2,r15d,2\n\tmovq rax,mm2\n\temms", "movq mm2,rax\n\tmovntq [r8],mm2\n\temms", "movq mm2,rax\n\tmovq mm7,rcx\n\tmaskmovq mm2,mm7\n\temms", "movq mm2,rax\n\tcvtpi2ps xmm9,mm2\n\temms", "cvttpd2pi mm1,xmm10\n\tmovq rax,mm1\n\temms"):
    T(t, 0, SSE, (7, 9) if "r8]" not in t else (7, 8, 9))
# x87
for op in ("fadd", "fmul", "fsub", "fsubr", "fdiv", "fdivr"):
    for z in (4, 8): m, b, i, f = mem(random.choice((0, 1, 3, 6, 7))); T("fld1\n\tfldpi\n\t%s %s %s\n\tfstp tword [r15+16]\n\tfninit" % (op, SIZE[z], m), 0, FLOAT | f, tuple(b) + (15,), i)
for z in (2, 4, 8):
    m, b, i, f = mem(random.choice((0, 1, 3, 6, 7))); T("fild %s %s\n\tfstp tword [r15+16]\n\tfninit" % (SIZE[z], m), 0, f, tuple(b) + (15,), i)
    T("fldpi\n\tfistp %s [r8+rcx*2]\n\tfninit" % SIZE[z], 0, 0, (8,), (1,)); T("fld qword [r14]\n\tfistp %s [r8]\n\tfnstsw ax\n\tand eax,0x7f\n\tfninit" % SIZE[z], 0, FLOAT, (8, 14))
for t in ("fld qword [r14]\n\tfst dword [r8]\n\tfstp qword [r8+8]\n\tfninit", "fld tword [r14]\n\tfstp tword [r8+32]\n\tfninit", "fldpi\n\tfbstp [r8+32]\n\tfninit", "fnstcw [r8]", "fnstsw [r8]\n\tand word [r8],0xff\n\tfninit",
          "fld1\n\tfldpi\n\tfcomip st1\n\tfninit", "fld qword [r14]\n\tfld qword [r8]\n\tfucomi st1\n\tfninit", "stc\n\tfld1\n\tfldpi\n\tfcmovb st1\n\tfstp qword [r8]\n\tfninit", "fldpi\n\tfsin\n\tfstp dword [r8]\n\tfninit"):
    T(t, OF | SF | AF if "comi" in t else 0, FLOAT, (8, 14))
for t in ("fldpi\n\tdb 0x48\n\tfxsave [rdi+512]\n\tfninit\n\tmov rax,[rdi+512]\n\tmov rbx,[rdi+544]", "fxsave [rdi+512]\n\tmov rax,[rdi+512+416-8]\n\tmov rbx,[rdi+512+288]", "fxsave [rdi+512]\n\tpxor xmm9,xmm9\n\txorps xmm2,xmm2\n\tfxrstor [rdi+512]", "fxsave [rdi+513]"):
    T(t, 0, SSE, (7,))

# compatibility mode: the encodings of 32-bit code
C32 = N32[:8]
def C(t, undef=0, flags=0, base=(), index=()): T(t, undef, flags | COMPAT, base, index)
for op in "add sbb xor cmp".split():
    u = AF if op == "xor" else 0
    for z in (1, 2, 4):
        n = "al cl dl bl ah ch dh bh".split() if z == 1 else NAMES[z][:8]
        C("%s %s,%s" % (op, n[random.randrange(4)], n[random.randrange(4)]), u); C("%s %s [edi+ecx*4-8],%s" % (op, SIZE[z], n[2]), u, 0, (7,), (1,)); C("%s %s,[esi+0x70]" % (op, n[3]), u, 0, (6,)); C("%s %s,%s" % (op, n[0], imm(z)), u)
for t in ("inc eax", "dec esi", "inc cx", "dec bp", "db 0x48,0x01,0xc8", "db 0x41,0x90", "daa", "das", "aaa", "aas", "aam", "aad", "aam 7", "db 0xd6", "lahf", "sahf", "push es", "push cs", "pushad", "pushaw", "pushfd\n\tpop eax\n\tand eax,0x8ff",
          "popad", "popaw", "push eax", "push ax", "pop ecx", "pop cx", "push -3", "mov ebp,esp\n\tenter 8,2", "mov ebp,esp\n\tleave", "lea ebp,[esp+8]\n\tdb 0x66,0xc9", "call $+5", "db 0xe8,2,0,0,0,0xeb,1,0xc3", "into", "mov eax,ss", "db 0x82,0xc0,5", "shl edx,cl", "imul ecx,edx,77", "cdq",
          "bswap esi", "movzx eax,dh", "mov eax,[esp+4]", "jecxz $+4\n\tmov al,1", "loop $+4\n\tmov al,1", "mov eax,0\n\tmov es,eax\n\tmov al,[es:edi]", "mov eax,8\n\tmov ds,eax", "mov [cs:edi],al", "mov al,[cs:edi]", "arpl ax,cx", "arpl cx,ax",
          "mov eax,0\n\tmov ss,eax", "db 0x67,0x8d,0x07", "db 0x67,0x8d,0x40,4", "db 0x67,0x8d,0xb6,0,1", "db 0x67,0x8d,3", "sgdt [edi]", "bound eax,[edi]", "int 0x21", "ud2", "mov eax,cr0\n\tand eax,1", "movq xmm1,[edi]", "cmpxchg8b [edi]", "lds eax,[edi]"):
    u = {"daa": OF, "das": OF, "aaa": OF | SF | ZF | PF, "aas": OF | SF | ZF | PF}.get(t, OF | AF | CF if t.startswith("aa") and t[2] in "md" else 0)
    if t.startswith("shl"): u = AF | OF
    if t.startswith("imul"): u = SF | ZF | AF | PF
    C(t, u, 0, (7,))
C("mov eax,[ebp]", 0, 0, (5,)); C("mov eax,[ebp+ecx*2+4]", 0, 0, (5,), (1,))
for t in ("movsd", "stosb", "lodsd", "scasb", "cmpsw", "rep movsb", "rep stosd", "repne scasb", "repe cmpsb"): C(t, 0, DF | (SMALLC if " " in t else 0), (6, 7))

# LONG3D.COM: 3DNow!. The operands are MM1 and an operand in memory or MM2, the result goes below the stack pointer.
# With --registers the operand is always loaded with MOVQ before: the output has to be the same.
longi, tests = tests, []
registers = "--registers" in sys.argv
def D(suffix, m, flags=0, base=(), index=()):
    code = "0x%02x" % suffix
    load = "movq mm1,[rsp-16]\n\t"
    if m is None: op = "movq mm2,[rsp-24]\n\tdb 0x0f,0x0f,0xca,%s" % code
    elif registers: op = "movq mm2,%s\n\tdb 0x0f,0x0f,0xca,%s" % (m, code)
    else: op = NAMED[suffix] + " mm1," + m
    text = load + op + "\n\tmovq [rsp-8],mm1\n\tfemms"
    T(text.replace("rsp", "esp") if flags & COMPAT else text, 0, flags, base, index)
NAMED = {0x0c: "pi2fw", 0x0d: "pi2fd", 0x1c: "pf2iw", 0x1d: "pf2id", 0x8a: "pfnacc", 0x8e: "pfpnacc", 0x90: "pfcmpge", 0x94: "pfmin",
         0x96: "pfrcp", 0x97: "pfrsqrt", 0x9a: "pfsub", 0x9e: "pfadd", 0xa0: "pfcmpgt", 0xa4: "pfmax", 0xa6: "pfrcpit1",
         0xa7: "pfrsqit1", 0xaa: "pfsubr", 0xae: "pfacc", 0xb0: "pfcmpeq", 0xb4: "pfmul", 0xb6: "pfrcpit2", 0xb7: "pmulhrwa",
         0xbb: "pswapd", 0xbf: "pavgusb"}
for n, x in enumerate(sorted(NAMED)):
    D(x, None)
    for kind in (n % 10, (n + 5) % 10):
        m, b, i, f = mem(kind)
        if kind == 6: m = "[rel .s%d+0x140]" % len(tests) # from the start: the same in both versions
        D(x, m, f | FLOAT, b, i)
    D(x, "[edi+ecx*4-8]", COMPAT | FLOAT, (7,), (1,))
L = "movq mm1,[rsp-16]\n\tmovq mm2,[rsp-24]\n\t"; S = "\n\tmovq [rsp-8],mm1\n\tfemms"; ADD = "db 0x0f,0x0f,0xca,0x9e"
T(L + "db 0x4f,0x0f,0x0f,0xca,0x9e" + S) # REX does not change the number of an MMX register
T(L + "db 0x66,0x0f,0x0f,0xca,0x9e" + S); T(L + "db 0xf3,0x0f,0x0f,0xca,0x9e" + S)
T(L + "db 0x0f,0x0f,0xca,0x00" + S); T(L + "db 0x0f,0x0f,0xca,0xff" + S) # there are no such instructions
T(L + "db 0xf0,0x0f,0x0f,0xca,0x9e" + S) # LOCK
T("ud2"); C("ud2")
T("mov eax,5\n\tdb 0x0f,0x0f,0x04,0x25,0,0,0x50,0,0x9e" + S) # page fault
T("mov rax,1<<63\n\tpfadd mm1,[rax]" + S); T("mov rax,1<<60\n\tpfadd mm1,[rax]" + S) # #GP
# operands above 4 GB, also of the other MMX and SSE instructions that share code with the 32-bit cores
UP = "mov rax,0xffff800000000000+BUF-16\n\tmovq mm1,[rax]\n\t"
for t in ("pfadd mm1,[rax+24]", "pfadd mm1,[rax+r9*2+8]", "pavgusb mm1,[rax-7]", "paddb mm1,[rax+24]", "pshufw mm1,[rax+24],0x1b", "movd mm1,[rax+4]", "movq [rax+8],mm1", "movntq [rax+8],mm1"):
    T(UP + ("mov r9d,40\n\t" if "r9" in t else "") + t + S)
for t in ("fxsave [rax+16]\n\tand dword [rax+44],0", "stmxcsr [rax+16]", "ldmxcsr [rel .m%d]\n\tstmxcsr [rax+20]\n\tjmp $+6\n.m%d:\tdd 0x1f80" % ((len(tests) + 2,) * 2)): T(UP + t + S)
for t in ("movups xmm1,[rax+24]", "addps xmm1,[rax+32]", "cvtpi2ps xmm1,[rax+24]", "cvtsi2ss xmm1,dword [rax+24]", "movups [rax+24],xmm3", "movhps [rax+24],xmm3", "shufps xmm1,[rax+32],0x93", "movntps [rax+32],xmm5", "movdqa xmm2,[rax+32]", "punpcklqdq xmm2,[rax+32]", "cvtpd2pi mm2,[rax+32]"):
    T("mov rax,0xffff800000000000+BUF-16\n\t" + t + "\n\temms", 0, SSE)
T("push -1\n\tpfadd mm1,[rsp]\n\tpfmul mm1,[rsp]\n\tpop rax" + S)
T(L + "mov ecx,900\n.l:\tpfadd mm1,mm2\n\tadd rax,rcx\n\tdec ecx\n\tjnz .l" + S) # more than one time slice of the 64-bit core
T(L + ADD + "\n\tud2" + S); T(L + "ud2\n\t" + ADD + S)
T("mov rax,cr0\n\tor al,8\n\tmov cr0,rax\n\tmov eax,0\n\t" + ADD) # #NM
T("mov rax,cr0\n\tor al,4\n\tmov cr0,rax\n\tmov eax,0\n\t" + ADD) # #UD
T("mov rax,cr0\n\tor al,4\n\tmov cr0,rax\n\tmov eax,0\n\tfemms")
T(L + "pushfq\n\tor dword [rsp],0x100\n\tpopfq\n\t" + ADD + S, 0) # single step: #DB after it
T(L + "pushfq\n\tor dword [rsp],0x10000\n\tpopfq\n\t" + ADD + S, 0)
DR = "lea rax,[rel .b%d]\n\tmov dr%d,rax\n\tmov eax,%s\n\tmov dr7,rax\n\tmov eax,0\n\t"
for n in range(4): # an instruction breakpoint on it, on the next one, and a data breakpoint
    k = len(tests); T(L + DR % (k, n, hex(0x400 | 1 << 2 * n)) + "\n.b%d:\t" % k + ADD + S)
k = len(tests); T(L + DR % (k, 0, "0x401") + ADD + "\n.b%d:\tnop" % k + S)
k = len(tests); T(L + DR % (k, 0, "0x401") + "ud2\n.b%d:\tnop" % k + S)
T("lea rax,[rsp-24]\n\tand al,0xf8\n\tmov dr1,rax\n\tmov eax,0xb00404\n\tmov dr7,rax\n\tmov eax,0\n\tmovq mm1,[rsp-16]\n\tpfadd mm1,[rsp-24]" + S)
dnow = tests

# LONGS.COM: sequences of instructions, for what a dynamic core does with registers and flags from one to the next. Flags that
# an instruction leaves undefined are not used. With --seed n there are other sequences
tests = []
CC = "o no b ae e ne be a s ns p np l ge le g".split()
READS = [OF, CF, ZF, CF | ZF, SF, PF, SF | OF, ZF | SF | OF]
def sequence(sse, compat=False):
    # 32-bit code is made as 64-bit code with less registers and sizes, and then rewritten
    base = random.sample([3, 5, 6, 7] if compat else [3, 5, 6, 7, 9, 13, 14, 15], 2)
    index = random.choice([r for r in ((1, 2) if compat else (1, 2, 8, 10, 11, 12)) if r not in base])
    keep = tuple(base) + (4, index); lines = []; undef = 0; labels = []; k = len(tests); loop = False
    def g(size, no=()): return reg(size, keep + tuple(no))
    def reg(size, no=(4,)):
        while True:
            r = random.randrange(8 if compat else 16)
            if r not in no and not (compat and size == 1 and r > 3): return r
    def N(size, no=()):
        if size == 1 and random.randrange(3) == 0:
            h = [r for r in range(4) if r not in keep and r not in no]
            if h: return ("ah", "ch", "dh", "bh")[random.choice(h)]
        return NAMES[size][g(size, no)]
    def low(size): # with REX there is no AH, so both or none
        a, b = N(size), N(size)
        while size == 1 and (a[1:] == "h") != (b[1:] == "h"): a, b = N(size), N(size)
        return a, b
    def E(): # an address
        b = N64[random.choice(base)]; d = random.randrange(-56, 56)
        return ("[%s%+d]" % (b, d), "[%s+%s*%d%+d]" % (b, N64[index], random.choice((1, 2, 4)), d), "[%s]" % b, "[rsp+%d]" % (d + 60), "[abs BUF+%d]" % (d + 60))[random.randrange(5)]
    def plain(name): return name if name[1:] != "h" or compat else random.choice([NAMES[1][r] for r in range(16) if r not in keep])
    count = random.randrange(6, 15)
    if random.randrange(8) == 0 and index != 1 and 1 not in base:
        loop = True; keep += (1,); lines += ["mov ecx,%d" % random.randrange(2, 5), ".l%d:" % k]
    for n in range(count):
        for x in [x for x in labels if x[0] == n]: lines.append(x[1] + ":"); labels.remove(x); undef |= x[2] # from the jump
        z = random.choice((1, 2, 4, 4, 4) if compat else (1, 2, 4, 4, 4, 8, 8, 8)); w = random.choice((2, 4, 4) if compat else (2, 4, 4, 8, 8)); c = random.randrange(16); what = random.randrange(34 if sse else 25)
        sized = SIZE[z] + " "
        if what < 6:
            op = random.choice("add or adc sbb and sub xor cmp".split() + ["cmp", "test"])
            if op in ("adc", "sbb") and undef & CF: op = "add"
            a, b = low(z); form = random.randrange(5)
            if form == 1 or (form == 2 and op == "test"): lines.append("%s %s%s,%s" % (op, sized, E(), plain(b)))
            elif form == 2: lines.append("%s %s,%s" % (op, plain(a), E()))
            elif form == 3: lines.append("%s %s,%s" % (op, a, imm(z)))
            elif form == 4: lines.append("%s %s%s,%s" % (op, sized, E(), imm(z)))
            else: lines.append("%s %s,%s" % (op, a, b))
            undef = AF if op in ("or", "and", "xor", "test") else 0
        elif what < 8:
            if undef & CF: continue
            op = random.choice(("inc", "dec", "inc", "dec", "neg", "not"))
            lines.append("%s %s" % (op, N(z) if random.randrange(3) else sized + E()))
            if op != "not": undef = 0
        elif what < 10:
            op = random.choice("rol ror rcl rcr shl shr sar shl shr sar".split()); n1 = random.choice((1, 1, 2, 7, 13, 31, 35, 63))
            if op[:2] == "rc" and undef & CF: continue
            target = N(z, (1,)) if random.randrange(3) else sized + E()
            if random.randrange(3) == 0: lines.append("%s %s,cl" % (op, target)); many = True; undef |= OF | (AF if op[0] == "s" else 0)
            elif n1 & (63 if z == 8 else 31): lines.append("%s %s,%d" % (op, target, n1)); many = n1 != 1; undef = (undef & ~(CF | OF) if op[0] == "r" else AF) | (OF if many else 0)
        elif what < 13:
            if undef & READS[c >> 1]: continue
            if random.randrange(4): lines.append("set%s %s" % (CC[c], N(1)))
            else: lines.append("set%s byte %s" % (CC[c], E()))
        elif what < 15:
            if undef & READS[c >> 1]: continue
            lines.append("cmov%s %s,%s" % (CC[c], NAMES[w][g(w)], NAMES[w][g(w)] if random.randrange(2) else E()))
        elif what < 17:
            if undef & READS[c >> 1] or n + 1 >= count: continue
            name = ".j%d_%d" % (k, n); lines.append("j%s %s%s" % (CC[c], random.choice(("", "near ")), name)); labels.append((random.randrange(n + 1, count + 1), name, undef))
        elif what < 20:
            a, b = low(z); f = random.randrange(7)
            lines.append(("mov %s,%s" % (a, b), "mov %s,%s" % (plain(a), E()), "mov %s,%s" % (E(), plain(b)), "xchg %s,%s" % (a, b), "mov %s,%s" % (a, imm(z)),
                          "movzx %s,%s" % (N32[g(4)], random.choice(("al", "ah", "dh", "dl" if compat else "r12b"))) if not {0, 2, 12} & set(base) else "nop", "xchg %s,%s" % (E(), plain(b)))[f])
        elif what == 20: lines.append(random.choice(("lea %s,%s" % (NAMES[w][g(w)], E()), "movsx %s,%s %s" % (NAMES[w][g(w)], "byte", E()), "bswap %s" % N64[g(8)], "movsxd %s,%s" % (N64[g(8)], N32[reg(4)]), "movzx %s,word %s" % (N32[g(4)], E()))))
        elif what == 21: r = N64[g(8)]; lines.append(random.choice(("push %s" % N64[reg(8)], "push qword " + E(), "push -7", "call .c%d_%d\n.c%d_%d:" % (k, n, k, n)))); lines.append("pop %s" % r if random.randrange(3) or lines[-1].endswith(":") else "pop qword " + E().replace("rsp", "rsp+0"))
        elif what == 22:
            if random.randrange(2) or {0, 2} & set(keep): lines.append("imul %s,%s,%s" % (NAMES[w][g(w)], NAMES[w][g(w)], imm(w)))
            else: lines.append(random.choice(("mul %s", "imul %s")) % N(z))
            undef = SF | ZF | AF | PF
        elif what == 23:
            f = random.randrange(5)
            if f == 0: lines.append("%s %s,%d" % (random.choice(("bt", "bts", "btr", "btc")), NAMES[w][g(w)], random.randrange(64))); undef |= OF | SF | AF | PF; undef &= ~CF
            elif f == 1: lines.append("%s %s %s,%d" % (random.choice(("bt", "bts", "btr", "btc")), SIZE[w], E(), random.randrange(64))); undef |= OF | SF | AF | PF; undef &= ~CF
            elif f == 2: lines.append("%s %s,%s" % (random.choice(("bsf", "bsr")), NAMES[w][g(w)], NAMES[w][g(w)])); undef = ALL & ~ZF
            elif f == 3: lines.append("%s %s,%s,%d" % (random.choice(("shld", "shrd")), NAMES[w][g(w)], NAMES[w][reg(w)], random.randrange(1, 15))); undef = AF | OF
            elif 0 not in keep: lines.append(random.choice(("cmpxchg %s%s,%s" % (sized, E(), NAMES[z][reg(z)]), "xadd %s%s,%s" % (sized, E(), NAMES[z][g(z)])))); undef = 0
        elif what == 24:
            f = random.randrange(5)
            if f < 3:
                if f == 2 and undef & CF: continue
                lines.append(("clc", "stc", "cmc")[f]); undef &= ~CF
            elif f == 3 and undef == 0: lines += ["pushfq", "pop %s" % N64[g(8)]]
            elif 0 not in keep and 2 not in keep: lines.append(random.choice("cdq cqo cwde cdqe cbw cwd".split()))
        elif what < 28: lines.append("%s xmm%d,%s" % (random.choice("pxor paddb psubd pand pcmpeqb punpcklqdq addpd mulsd subss addsd maxps".split()), random.randrange(16), "xmm%d" % random.randrange(16)))
        elif what < 30: lines.append(random.choice(("movups xmm%d,%s", "movsd xmm%d,%s", "addss xmm%d,%s", "sqrtsd xmm%d,%s", "movd xmm%d,%s")) % (random.randrange(16), E()))
        elif what == 30: lines.append(random.choice(("movups", "movss", "movq", "movhps")) + " %s,xmm%d" % (E(), random.randrange(16)))
        elif what == 31: lines.append("%s xmm%d,xmm%d" % (random.choice(("ucomisd", "comiss")), random.randrange(16), random.randrange(16))); undef = 0
        elif what == 32: lines.append(random.choice(("cvtsi2sd xmm3,%s", "movq xmm9,%s", "movd xmm2,%s")) % (N32 if random.randrange(2) else N64)[reg(8)])
        else: lines.append(random.choice(("cvttsd2si %s,xmm3", "movmskps %s,xmm5", "pmovmskb %s,xmm10")) % N32[g(4)])
        if lines: lines[-1] = lines[-1].replace("movd xmm2,r", "movq xmm2,r").replace("movq xmm9,e", "movd xmm9,e")
    for x in labels: lines.append(x[1] + ":"); undef |= x[2]
    if loop: lines += ["stc"] * (undef & CF) + ["dec ecx", "jnz .l%d" % k]; undef = 0
    lines = [re.sub(r"movq (xmm\d+),(r\d+d)", r"movd \1,\2", x) for x in lines] # movd with one of R8D to R15D is right as it is
    lines = [re.sub(r"\b([a-d])h\b", r"\1l", x) if re.search(r"\b(r\d|[sd]il|[sb]pl)", x) else x for x in lines] # AH is not there with REX
    if compat:
        for a, b in ((r"movsxd (\w+),(\w+)", r"mov \1,\2"), (r"movq (xmm\d+),([re]\w\w)\b", r"movd \1,\2"), (r"\br([a-ds][xpi])\b", r"e\1"),
                     (r"^(push|pop) qword", r"\1 dword"), (r"pushfq", "pushfd"), (r"cqo", "cdq"), (r"cdqe", "cwde")):
            lines = [re.sub(a, b, x) for x in lines]
        lines = [re.sub(r"xmm(\d+)", lambda x: "xmm%d" % (int(x.group(1)) & 7), x) for x in lines]
        lines = [re.sub(r"\[(?=e|abs)", lambda x: "[" + random.choice(("es:", "ds:", "ss:")), x) if x[:3] != "lea" and random.randrange(4) == 0 else x for x in lines]
    T("\n\t".join(lines), undef, ((SSE | FLOAT) if sse else 0) | (COMPAT if compat else 0), base, (index,))
if "--seed" in sys.argv: random.seed(int(sys.argv[sys.argv.index("--seed") + 1])) # other ones
for n in range(900): sequence(n % 3 == 2)
longs = tests

# LONGC.COM: the same in 32-bit code
tests = []
for n in range(900): sequence(n % 3 == 2, True)
longc = tests

# LONGX.COM: sequences of x87 instructions with some integer ones, a third of them in 32-bit code. There are four values in the
# x87 at the start, and all exceptions are masked. With --faults some are not, and some instructions
# find an empty register or a full stack: DOSBox-X does not do all of that as the CPU does. LONGU.COM has the same
# sequences, and some of the exceptions that come after the calculation are not masked: overflow, underflow and precision
faults = "--faults" in sys.argv
def x87(compat):
    N = N32[:8] if compat else N64
    base = random.sample([3, 6, 7] if compat else [3, 6, 7, 9, 13, 14], 2); index = random.choice((1, 2) if compat else (1, 2, 8, 10))
    free = [r for r in range(8 if compat else 16) if r not in base + [index, 4]]
    lines = []; labels = []; k = len(tests); depth = 4; undef = 0; count = random.randrange(8, 22); loop = random.randrange(6) == 0 and index != 1
    if loop: lines += ["mov ecx,%d" % random.randrange(2, 7), ".l%d:" % k]; free = [r for r in free if r != 1]
    def E():
        b = N[random.choice(base)]; d = random.randrange(-56, 56)
        e = ("[%s%+d]" % (b, d), "[%s+%s*%d%+d]" % (b, N[index], random.choice((1, 2, 4)), d), "[%s]" % b, "[%s+%d]" % (N[4], d + 60), "[abs BUF+%d]" % (d + 60))[random.randrange(5)]
        return "[" + random.choice(("es:", "ds:", "ss:")) + e[1:] if compat and random.randrange(6) == 0 else e
    def st(): return random.randrange(8) if faults and random.randrange(16) == 0 else random.randrange(max(depth, 1))
    for n in range(count):
        for x in [x for x in labels if x[0] == n]: lines.append(x[1] + ":"); labels.remove(x)
        what = random.randrange(40); i = st(); r = N[random.choice(free)]
        if (depth < 3 and what >= 9) or (loop and n == count - 1 and depth < 4): what = random.randrange(9)
        if depth > 5 and what < 9: what = 9 + random.randrange(7)
        if labels and not faults: what = random.choice((17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 34, 36, 37, 38, 39)) # the depth is the same with the jump
        if what < 6: lines.append("%s %s" % (random.choice(("fld dword", "fld qword", "fld qword", "fld tword", "fild word", "fild dword", "fild qword")), E())); depth += 1
        elif what < 8: lines.append("fld st%d" % i); depth += 1
        elif what == 8: lines.append(random.choice("fld1 fldz fldpi fldl2e fldl2t fldlg2 fldln2".split())); depth += 1
        elif what < 12: lines.append("%s %s" % (random.choice(("fstp dword", "fstp qword", "fstp qword", "fstp tword", "fistp word", "fistp dword", "fistp qword")), E())); depth -= 1
        elif what < 14: lines.append("fstp st%d" % i); depth -= 1
        elif what < 17: lines.append("%s st%d,st0" % (random.choice("faddp fmulp fsubp fsubrp fdivp fdivrp".split()), i or 1)); depth -= 1
        elif what < 18: lines.append("%s %s" % (random.choice(("fst dword", "fst qword", "fist word", "fist dword")), E()))
        elif what < 22: lines.append("%s %s %s" % (random.choice("fadd fmul fsub fsubr fdiv fdivr fcom".split()), random.choice(("dword", "qword")), E()))
        elif what < 23: lines.append("%s %s %s" % (random.choice("fiadd fimul fisub fisubr fidiv fidivr ficom".split()), random.choice(("word", "dword")), E()))
        elif what < 26: lines.append("%s %s" % (random.choice("fadd fmul fsub fsubr fdiv fdivr".split()), random.choice(("st0,st%d", "st%d,st0")) % i))
        elif what < 29: lines.append("fxch st%d" % i)
        elif what < 30: lines.append(random.choice(("fchs", "fabs", "fsqrt", "frndint", "fxam", "ftst", "fst st%d" % i, "fnop", "fwait", "fincstp\n\tfdecstp")))
        elif what < 31:
            t = random.choice("fpatan fyl2x fyl2xp1 fprem fprem1 fscale fsin fcos f2xm1 fptan fsincos fxtract".split())
            if t in ("fptan", "fsincos") and not faults: lines += ["fstp st0", random.choice(("fldl2t", "fld1", "fldln2", "fldz"))] # they push nothing if the value is too large
            lines.append(t)
            depth += -1 if t in ("fpatan", "fyl2x", "fyl2xp1") else 1 if t in ("fptan", "fsincos", "fxtract") else 0
        elif what < 33:
            t = random.choice(("fcom st%d", "fucom st%d", "fcomp st%d", "fucomp st%d", "fcompp", "fucompp")); lines.append(t % i if "%" in t else t); depth -= t[-2:] == "pp" and 2 or ("p st" in t and 1 or 0)
            if 0 in free: lines.append("fnstsw ax"); lines += ["sahf"] * (random.randrange(2) and compat)
        elif what < 34:
            t = random.choice("fcomi fucomi fcomip fucomip".split()); lines.append("%s st0,st%d" % (t, i)); depth -= t[-1] == "p"
            if n + 1 < count and random.randrange(2): lines.append("j%s .j%d_%d" % (random.choice("b e be p ae ne a np".split()), k, n)); labels.append((n + 1, ".j%d_%d" % (k, n)))
        elif what < 35: lines.append("fcmov%s st0,st%d" % (random.choice("b e be u nb ne nbe nu".split()), i))
        elif what < 36:
            t = random.randrange(8)
            if t < 2: lines.append("fnstsw %s" % ("ax" if t and 0 in free else "word " + E()))
            elif t < 4: lines.append("fnstcw " + E())
            elif t < 6: lines += ["fnstcw [%s-60]" % N[4], "%s byte [%s-59],%d" % (random.choice(("or", "xor")), N[4], random.choice((4, 8, 12, 2))), "fldcw [%s-60]" % N[4]]
            elif t == 6: lines.append("ffree st%d" % i if faults else "ffree st0\n\tfincstp"); depth -= not faults
            else: lines.append(random.choice(("fnclex", "fbld tword " + E()) + (("fnstenv [%s-120]" % N[4], "fldcw " + E()) if faults else ())))
            if lines[-1][:4] == "fbld": depth += 1
        elif what < 38: lines.append("%s %s,%s" % (random.choice(("add", "mov", "sub", "xor", "cmp")), *random.choice(((r, E()), (E(), r)))))
        elif what < 39: lines.append(random.choice(("inc %s" % r, "lea %s,%s" % (r, E().replace("es:", "").replace("ds:", "").replace("ss:", "")), "push %s\n\tpop %s" % (r, r))))
        else: lines.append("j%s .j%d_%d" % (random.choice(CC), k, n)); labels.append((random.randrange(n + 1, count + 1), ".j%d_%d" % (k, n)))
    for x in labels: lines.append(x[1] + ":")
    if loop: lines += (["fld1"] * (4 - depth) + ["fstp st0"] * (depth - 4)) * (not faults) + ["dec ecx", "jnz .l%d" % k]
    T("\n\t".join(lines).replace("fbld tword", "fbld").replace("fnstsw word", "fnstsw"), 0, FLOAT | X87 | (COMPAT if compat else 0), base, (index,))
tests = []
for n in range(700): x87(n % 3 == 2)
longx = tests

# LONG4.COM: SSE3 to SSE4.2, CRC32, POPCNT, CMPXCHG16B, RDTSCP, LAHF, SAHF and FISTTP (cputype=core_i7), one by one and in sequences
XMM4 = [(o, 16) for o in """pshufb phaddw phaddd phaddsw pmaddubsw phsubw phsubd phsubsw psignb psignw psignd pmulhrsw pabsb pabsw pabsd pblendvb blendvps
    blendvpd ptest pmuldq pcmpeqq packusdw pminsb pminsd pminuw pminud pmaxsb pmaxsd pmaxuw pmaxud pmulld phminposuw pcmpgtq haddps haddpd hsubps hsubpd
    addsubps addsubpd movsldup movshdup""".split()] + [("movddup", 8)] + [
    ("pmov%sx%s" % (s, w), z) for s in "sz" for w, z in (("bw", 8), ("bd", 4), ("bq", 2), ("wd", 8), ("wq", 4), ("dq", 8))]
IMM4 = [(o, 16) for o in "roundps roundpd blendps blendpd pblendw palignr dpps dppd mpsadbw pcmpestrm pcmpestri pcmpistrm pcmpistri".split()] + [("roundss", 4), ("roundsd", 8), ("insertps", 4)]
FLOAT4 = "haddps haddpd hsubps hsubpd addsubps addsubpd roundps roundpd dpps dppd roundss roundsd".split()
def one4(X, G, E):
    """a random one: text, size of the operand in memory, floating point. X: an XMM register, G: a general one, E: an address, with True an aligned one"""
    k = random.randrange(20)
    if k < 10:
        op, z = random.choice(XMM4); return "%s %s,%s" % (op, X(), X() if random.randrange(2) else E(z == 16)), op in FLOAT4
    if k < 15:
        op, z = random.choice(IMM4); return "%s %s,%s,%d" % (op, X(), X() if random.randrange(2) else E(z == 16 and op[:4] != "pcmp"), random.randrange(128 if op[:4] == "pcmp" else 256)), op in FLOAT4
    if k < 16: k = random.randrange(2); return ("lddqu %s,%s", "movntdqa %s,%s")[k] % (X(), E(k)), False
    g32 = lambda: G(4); w = random.choice((4, 8)); n = random.randrange(256)
    if k < 17:
        op, z = random.choice((("pextrb", 1), ("pextrw", 2), ("pextrd", 4), ("pextrq", 8), ("extractps", 4)))
        return "%s %s,%s,%d" % (op, G(8 if z == 8 else 4) if random.randrange(2) else SIZE[z] + " " + E(), X(), n), False
    if k < 18:
        op, z = random.choice((("pinsrb", 1), ("pinsrd", 4), ("pinsrq", 8)))
        return "%s %s,%s,%d" % (op, X(), G(8 if z == 8 else 4) if random.randrange(2) else SIZE[z] + " " + E(), n), False
    if k < 19:
        z = random.choice((1, 2, 4, 8)); return "crc32 %s,%s" % (G(8 if z == 8 or (z == 1 and random.randrange(2)) else 4), G(z) if random.randrange(2) else SIZE[z] + " " + E()), False
    z = random.choice((2, 4, 8)); return "popcnt %s,%s" % (G(z), G(z) if random.randrange(2) else SIZE[z] + " " + E()), False
tests = []
X4 = lambda: "xmm%d" % random.randrange(16)
for ops, tail in ((XMM4, 0), (IMM4, 1)):
    for op, z in ops:
        for k in range(8 if op[:4] == "pcmp" and tail else 2 if tail else 1):
            t = ",%d" % random.randrange(128 if op[:4] == "pcmp" else 256) if tail else ""; f = SSE | (FLOAT if op in FLOAT4 else 0)
            T("%s %s,%s%s" % (op, X4(), X4(), t), 0, f)
            if op[:5] in ("pcmpe", "pcmpi") and tail: T("pcmpeqb xmm3,xmm3\n\tpsrldq xmm3,%d\n\tpand xmm9,xmm3\n\tpand xmm3,xmm5\n\tdb 0x66,0x%02x,0x0f,0x3a,0x%02x,0xd9,%d" % (random.randrange(1, 14), random.choice((0x41, 0x49)), 0x60 + "estrm estri istrm istri".split().index(op[4:]), int(t[1:])), 0, f)
            m, b, i, fl = mem(); T("%s %s,%s%s" % (op, X4(), m, t), 0, f | fl, b, i)
            m, b, i, fl = mem(); T("movups %s,%s\n\tand r8,-16\n\t%s %s,[r8+16]%s" % (X4(), "xmm4", op, X4(), t), 0, f, (8,)) # aligned
for n in range(250):
    m, b, i, fl = mem(); t, f = one4(X4, lambda z: NAMES[z][reg(z)], lambda aligned=0: m); T(t, 0, SSE | fl | (FLOAT if f else 0), b if m in t else (), i if m in t else ())
for t in ("cmpxchg16b [rdi]", "and rdi,-16\n\tcmpxchg16b [rdi]", "and rdi,-16\n\tmov rax,[rdi]\n\tmov rdx,[rdi+8]\n\tlock cmpxchg16b [rdi]", "and rdi,-16\n\tmov rax,[rdi]\n\tcmpxchg16b [rdi]", "bts rdi,40\n\tand rdi,-16\n\tcmpxchg16b [rdi]",
          "db 0x66\n\tcmpxchg16b [rdi]", "db 0x48,0x0f,0xc7,0xcf", "lahf", "sahf", "mov ah,0xd5\n\tsahf\n\tsetc cl\n\tsetp dl\n\tlahf", "sub ecx,edx\n\tlahf\n\tsahf\n\tsbb ebx,ebx", "add al,0x70\n\tsahf\n\tseto bl", "db 0x4f,0x9f", "db 0x66,0x9e",
          "mov ecx,0xc0000103\n\tmov eax,0x12345678\n\txor edx,edx\n\twrmsr\n\trdtscp\n\tmov eax,0\n\tmov edx,0", "mov rax,cr4\n\tor al,4\n\tmov cr4,rax\n\trdtscp\n\tmov eax,0\n\tmov edx,0\n\tmov rbx,cr4\n\tand bl,0xfb\n\tmov cr4,rbx",
          "db 0x0f,0xb8,0xc1", "db 0x66,0x0f,0xb8,0xc1", "db 0xf2,0x0f,0xb8,0xc1", "db 0x66,0xf3,0x0f,0xb8,0xc1", "db 0xf3,0x66,0x48,0x0f,0xb8,0xc1", "db 0x66,0xf2,0x0f,0x38,0xf1,0xc1", "db 0xf2,0x66,0x0f,0x38,0xf1,0xc1", "db 0xf0,0xf2,0x0f,0x38,0xf1,0x07",
          "db 0x0f,0x38,0x20,0xc1", "db 0x66,0x0f,0x38,0x80,0x07", "db 0x66,0x0f,0x38,0x2a,0xc1", "db 0xf3,0x0f,0x38,0x00,0xc1", "db 0x66,0x0f,0x3a,0x10,0xc1,0", "db 0xf2,0x0f,0xf0,0xc1", "db 0x66,0x40,0x0f,0x3a,0x14,0xc7,3", "db 0x66,0x48,0x0f,0x3a,0x14,0xc3,3", "db 0x66,0x49,0x0f,0x3a,0x17,0xc3,3"):
    T(t, OF if "sahf" in t and "seto" not in t else 0, SSE, (7,) if "rdi" in t or "0x07" in t else ())
for t in ("pshufb mm3,mm5", "palignr mm3,mm5,3", "palignr mm3,mm5,11", "phaddw mm3,mm5", "psignd mm3,mm5", "pabsb mm3,mm5", "db 0x4f,0x0f,0x38,0x04,0xdd"): T("movdq2q mm3,xmm7\n\tmovdq2q mm5,xmm9\n\t%s\n\tmovq2dq xmm12,mm3\n\temms" % t, 0, SSE)
for t in ("phsubsw mm3,[r9]", "pmulhrsw mm3,[r9+3]", "palignr mm3,[r9],5"): T("movdq2q mm3,xmm7\n\t%s\n\tmovq2dq xmm12,mm3\n\temms" % t, 0, SSE, (9,))
for z in (2, 4, 8): T("fld qword [r14]\n\tfisttp %s [r8]\n\tfnstsw ax\n\tand eax,0x27f\n\tfninit" % SIZE[z], 0, FLOAT, (8, 14)); T("fldpi\n\tfchs\n\tfld1\n\tfisttp %s [r8+rcx*2]\n\tfisttp %s [r8]\n\tfninit" % (SIZE[z], SIZE[z]), 0, 0, (8,), (1,))
def sequence4(compat):
    base = random.sample([3, 6, 7] if compat else [3, 6, 7, 9, 13, 14, 15], 2); index = random.choice([r for r in ((1, 2, 0) if compat else (1, 2, 8, 10, 11)) if r not in base]); keep = base + [index, 4]
    N = N32[:8] if compat else N64
    def E(aligned=False): # not aligned: a #GP. The dynamic core has not stored flags then that a later instruction sets
        b = N[random.choice(base)]; d = random.randrange(-56, 56)
        return ("[%s%+d]" % (b, d), "[%s+%s*%d%+d]" % (b, N[index], random.choice((1, 2, 4)), d), "[%s]" % N[4], "[%s+16]" % N[4], "[abs (BUF+%d)&-16]" % (d + 60))[random.randrange(2, 5) if aligned else random.randrange(5)]
    def G(z): return NAMES[z][random.choice([r for r in range(4 if compat and z == 1 else 8 if compat else 16) if r not in keep])]
    lines = ["and %s,-16" % N[4]]; undef = 0; float4 = 0; k = len(tests)
    for n in range(random.randrange(5, 14)):
        what = random.randrange(20)
        if what < 14:
            t = "q"
            while compat and "q" in t.split(",")[0].replace("pcmpeqq", "").replace("pcmpgtq", "").replace("qdq", ""): t, f = one4(lambda: "xmm%d" % random.randrange(8), G, E)
            if not compat: t, f = one4(X4, G, E)
            if compat and re.search(r"\br\w+", t): continue
            lines.append(t); float4 |= f; undef = 0 if t[:5] in ("ptest", "popcn", "pcmpe", "pcmpi") and "eqq" not in t else undef
        elif what < 16: lines.append("%s %s,%s" % (random.choice("add sub cmp adc".split()), G(4), G(4)))
        elif what < 18: lines.append("set%s %s" % (random.choice(CC), G(1)))
        elif what < 19: lines.append("j%s .q%d_%d\n\tnot %s\n.q%d_%d:" % (random.choice(CC), k, n, G(4), k, n))
        elif 0 not in keep: lines.append("lahf")
        else: lines.append("%s xmm3,xmm%d" % (random.choice(("paddd", "movaps", "addps")), random.randrange(8))); float4 = 1
    T("\n\t".join(lines), 0, SSE | FLOAT | (COMPAT if compat else 0), base, (index,))
for n in range(500): sequence4(n % 4 == 3)
long4 = tests

here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, "long_run.inc")).read()
for name, tests in (("longi", longi), ("long3d", dnow), ("longs", longs), ("longc", longc), ("longx", longx), ("longu", longx), ("long4", long4)):
    lines = []
    for k, (text, undef, flags, a, s) in enumerate(tests):
        lines.append("; %d: %s" % (k, "; ".join(text.split("\n\t")).replace("\n", " ")))
        lines.append("\tdb .e%d-.s%d,%d\n\tdw %d,%d,%d\n\tbits %d\n.s%d:\t%s\n.e%d:" % (k, k, flags, undef, a, s, 32 if flags & COMPAT else 64, k, text, k))
    head = "COUNT\tequ %d\n" % len(tests)
    open(os.path.join(out, name + ".asm"), "w").write(("%define DNOW\n" if name == "long3d" else "%define FAULTS\n" if name == "longx" and faults else
        "%define UNMASKED\n" if name == "longu" else "") + src.replace("%TESTS%", "%s\ntable:\n%s" % (head, "\n".join(lines))))
    print(len(tests), "instructions in", name)
