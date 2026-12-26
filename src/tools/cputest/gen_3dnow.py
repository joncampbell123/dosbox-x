#!/usr/bin/env python3
"""3DNow! (cputype=k6_2, and opteron with five more instructions): every instruction with a register and a memory operand on edge values and random values. The
expected results are computed here with exact fractions, after AMD's 3DNow! Technology Manual, so the program itself says
what is wrong. Then FEMMS, PREFETCH(W), prefixes, opcodes that do not exist, CR0.EM and CR0.TS, and the tag word."""
import os, random, sys
from fractions import Fraction as F
random.seed(21928)
BIG, TINY = F(2)**128, F(2)**-126

def val(u):
    e = (u >> 23) & 255
    if e == 0: return F(0)
    v = F((u & 0x7fffff) | 0x800000) * F(2)**(e-150)
    return -v if u >> 31 else v
def lg(v):                                  # floor(log2(v))
    n = v.numerator.bit_length() - v.denominator.bit_length()
    return n if F(2)**n <= v else n-1
def rnd(v, bits, trunc=False):              # to a number of bits after the leading one, to nearest even
    if v == 0: return v
    u = F(2)**(lg(abs(v))-bits); q = abs(v)/u; n = q.numerator // q.denominator; r = q-n
    if not trunc and (r > F(1,2) or (r == F(1,2) and n & 1)): n += 1
    return n*u if v > 0 else -n*u
def enc(v, neg=False, trunc=False):         # neg: the sign of a zero
    s = 0x80000000 if v < 0 or (v == 0 and neg) else 0
    v = abs(rnd(v, 23, trunc))
    if v >= BIG: return s | 0x7f7fffff
    if v < TINY: return s
    e = lg(v)
    return s | ((e+127) << 23) | (int(v / F(2)**(e-23)) & 0x7fffff)
def sg(u): return u >> 31
def add(a, b):
    x, y = val(a), val(b)
    return enc(x+y, x == 0 and y == 0 and sg(a) and sg(b))
def mul(a, b): return enc(val(a)*val(b), sg(a) != sg(b)) if val(a)*val(b) else (sg(a) ^ sg(b)) << 31
def isqrt(n):
    import math; return math.isqrt(n)
def rcp(b):
    if val(b) == 0: return (sg(b) << 31) | 0x7f7fffff
    v = 1/abs(val(b))
    return enc(-rnd(v, 14) if sg(b) else rnd(v, 14), sg(b))
def rsqrt(b):
    if val(b) == 0: return (sg(b) << 31) | 0x7f7fffff
    v = F(isqrt(int(F(2)**400 / abs(val(b)))), 2**200)
    return enc(-rnd(v, 15) if sg(b) else rnd(v, 15))
def step(a, b, root):                       # the operands' product is near 1
    p = val(a)*val(b); u = F(2)**(lg(p)-31)
    q = p/u + F(1,2); p = (q.numerator // q.denominator) * u        # rounded to 32 bits
    ulp = F(2)**-32 if p < 1 else F(2)**-31
    v = (3 - p - ulp)/2 if root else 2 - p - ulp
    e = lg(v); m = int(v / F(2)**(e-31))
    return ((e+127) << 23) | (m & 0x7fffff)
def step2(a, b):
    f = a & 0x7fffff; m = 0x80000000 | (0x7f800000 if f & 0x400000 else 0) | f
    v = F(m) * F(2)**(((a >> 23) & 255) - 127 - 31) * abs(val(b))
    return enc(-v if sg(a) != sg(b) else v)
def toint(u):
    v = val(u); n = abs(v).numerator // abs(v).denominator; n = -n if v < 0 else n
    return max(-2**31, min(2**31-1, n)) & 0xffffffff
def s32(u): return u - 2**32 if u >> 31 else u
def pick(a, b, big):
    r = a if (val(a) > val(b)) == big and val(a) != val(b) else b
    return 0 if val(r) == 0 else r
def lanes(f): return lambda d, s: (f(d[0], s[0]), f(d[1], s[1]))
def low(f): return lambda d, s: (f(s[0]),)*2
def bytewise(d, s): return sum(((((d >> i) & 255) + ((s >> i) & 255) + 1) >> 1) << i for i in (0,8,16,24))
def words(d, s):
    r = 0
    for i in (0,16):
        x, y = (d >> i) & 0xffff, (s >> i) & 0xffff
        x -= (x & 0x8000) << 1; y -= (y & 0x8000) << 1
        r |= (((x*y + 0x8000) >> 16) & 0xffff) << i
    return r
def mask(c): return 0xffffffff if c else 0
neg = lambda x: x ^ 0x80000000
OPS = [
 ("PI2FD",0x0d,"i",lanes(lambda d,s: enc(F(s32(s)),False,True))), ("PF2ID",0x1d,"f",lanes(lambda d,s: toint(s))),
 ("PFCMPGE",0x90,"f",lanes(lambda d,s: mask(val(d) >= val(s)))), ("PFMIN",0x94,"f",lanes(lambda d,s: pick(d,s,False))),
 ("PFRCP",0x96,"f",low(rcp)), ("PFRSQRT",0x97,"f",low(rsqrt)), ("PFSUB",0x9a,"f",lanes(lambda d,s: add(d,neg(s)))),
 ("PFADD",0x9e,"f",lanes(add)), ("PFCMPGT",0xa0,"f",lanes(lambda d,s: mask(val(d) > val(s)))),
 ("PFMAX",0xa4,"f",lanes(lambda d,s: pick(d,s,True))), ("PFRCPIT1",0xa6,"n",lanes(lambda d,s: step(d,s,False))),
 ("PFRSQIT1",0xa7,"n",lanes(lambda d,s: step(d,s,True))), ("PFSUBR",0xaa,"f",lanes(lambda d,s: add(s,neg(d)))),
 ("PFACC",0xae,"f",lambda d,s: (add(*d),add(*s))), ("PFCMPEQ",0xb0,"f",lanes(lambda d,s: mask(val(d) == val(s)))),
 ("PFMUL",0xb4,"f",lanes(mul)), ("PFRCPIT2",0xb6,"2",lanes(step2)), ("PMULHRW",0xb7,"i",lanes(words)),
 ("PAVGUSB",0xbf,"i",lanes(bytewise))]
assert len(OPS) == 19
# the extensions that came with the Athlon
def s16(u): return (u & 0xffff) - ((u & 0x8000) << 1)
OPSX = [
 ("PI2FW",0x0c,"i",lanes(lambda d,s: enc(F(s16(s))))),
 ("PF2IW",0x1c,"w",lanes(lambda d,s: max(-32768,min(32767,s32(toint(s)))) & 0xffffffff)),
 ("PFNACC",0x8a,"f",lambda d,s: (add(d[0],neg(d[1])),add(s[0],neg(s[1])))),
 ("PFPNACC",0x8e,"f",lambda d,s: (add(d[0],neg(d[1])),add(*s))), ("PSWAPD",0xbb,"i",lambda d,s: (s[1],s[0]))]

EDGE = [0,0x80000000,0x3f800000,0xbf800000,0x7f7fffff,0xff7fffff,0x00800000,0x80800000,0x3f800001,0x33800000,0x4b7fffff,
        0x4effffff,0x4f000000,0xcf000000,0xcf000001,0x3f7fffff,0xbf7fffff,0x00ffffff,0x40490fdb,0x7e800000,0x3fc00000,0x00000001]
IEDGE = [0,1,0xffffffff,0x7fffffff,0x80000000,0x80000001,0x01000001,0x01ffffff,0xfe000001,0x80008000,0x7fff8000,0x00ff00ff]
def rf(near=None):
    e = random.randint(1,254) if near is None else max(1,min(254,((near >> 23) & 255) + random.randint(-26,26)))
    return (random.getrandbits(1) << 31) | (e << 23) | random.getrandbits(23)
P = {}
P["f"] = [((a,random.choice(EDGE)),(b,random.choice(EDGE))) for a in EDGE[:12] for b in random.sample(EDGE,4)]
for i in range(40):
    a, c = rf(), rf(); P["f"].append(((a,c),(rf(a),rf(c))))
P["i"] = [(tuple(random.choice(IEDGE) for _ in "ab"),tuple(random.choice(IEDGE) for _ in "ab")) for i in range(30)]
P["i"] += [(tuple(random.getrandbits(32) >> random.randint(0,31) for _ in "ab"),tuple(random.getrandbits(32) for _ in "ab")) for i in range(30)]
P["n"] = []; P["2"] = []
for i in range(60):
    b = [(rf() & 0x7fffffff) % 0x7e000000 + 0x00800000 for _ in "ab"]; x = [rcp(v) for v in b]
    if any(not 0 < abs(val(v)) for v in x): continue
    d = [min(0x3fffffff,max(0x3f000000,random.randint(0x3f7ff000,0x3f800800))) for _ in "ab"]
    P["n"].append((tuple(b),tuple(x))); P["n"].append((tuple(d),(0x3f800000,0x3f800000)))
    P["2"].append(((step(b[0],x[0],False),step(b[1],x[1],False)),tuple(x)))

R = random.Random(1999)
P["w"] = [((a,b),(b,a)) for a in EDGE[:12] for b in (0x46fffe00,0x47000000,0xc7000000,0xc7000100,0xbf000000,0x46ffffff)]
P["w"] += [((0,0),tuple(enc(F(R.randint(-9000000,9000000),R.choice((1,64,256)))) for _ in "ab")) for i in range(40)]

# the whole sequence must give 1/x and 1/sqrt(x) to the last bit or one next to it
for i in range(3000):
    b = (rf() & 0x7fffffff) % 0x3f000000 + 0x20000000; x = rcp(b); r = step2(step(b,x,False),x); e = enc(1/val(b))
    assert abs(r-e) <= 1, (hex(b),hex(r),hex(e))
    x = rsqrt(b); r = step2(step(b,mul(x,x),True),x); e = enc(F(isqrt(int(F(2)**400/val(b))),2**200))
    assert abs(r-e) <= 1, (hex(b),hex(r),hex(e))

o = []
def emit(s): o.append(s)
def q(p): return "0%08x%08xh" % (p[1],p[0])
emit("""	cpu p4
	org 100h
	bits 16
	cld
	mov	ax,2506h
	mov	dx,ud
	int	21h
	mov	ax,2507h
	mov	dx,nm
	int	21h
	mov	eax,cr0
	mov	[oldcr0],eax
	mov	eax,80000000h		; does it have 3DNow!?
	xor	edx,edx
	cpuid
	cmp	eax,80000001h
	jb	none
	cmp	eax,80000fffh
	ja	none
	mov	eax,80000001h
	cpuid
	mov	[feat],edx
	test	edx,edx
	js	have
none:	mov	dx,nono
	call	puts
	jmp	misc
have:	mov	word [tp],tests
next:	mov	si,[tp]
	mov	dx,[si]
	or	dx,dx
	jnz	.go
	btr	dword [feat],30		; the extensions, if it has them
	jnc	misc
	mov	word [tp],testsx
	jmp	next
.go:	call	puts
	mov	ax,[si+2]		; the two routines, pairs, results, count
	mov	[op1],ax
	mov	ax,[si+4]
	mov	[op2],ax
	mov	di,[si+8]
	mov	cx,[si+10]
	mov	bx,[si+6]
	add	word [tp],12
	mov	word [bad],0
	mov	si,bx
.p:	movq	mm1,[si]
	movq	mm2,[si+8]
	call	[op1]
	movq	[res],mm1
	movq	mm1,[si]
	call	[op2]
	movq	[res2],mm1
	mov	bx,res
	call	check
	mov	bx,res2
	call	check
	add	si,16
	add	di,8
	loop	.p
	emms
	mov	ax,[bad]
	or	ax,ax
	mov	dx,ok
	jz	.good
	call	hex4
	mov	dx,wrong
.good:	call	puts
	jmp	next

check:	mov	eax,[bx]
	cmp	eax,[di]
	jne	.bad
	mov	eax,[bx+4]
	cmp	eax,[di+4]
	je	.r
.bad:	inc	word [bad]
	cmp	word [bad],3
	ja	.r
	pusha
	mov	eax,[si+4]
	call	hex8
	mov	eax,[si]
	call	hex8
	mov	eax,[si+12]
	call	hex8
	mov	eax,[si+8]
	call	hex8
	popa
	pusha
	mov	eax,[bx+4]
	call	hex8
	mov	eax,[bx]
	call	hex8
	mov	eax,[di+4]
	call	hex8
	mov	eax,[di]
	call	hex8
	mov	dx,crlf
	call	puts
	popa
.r:	ret

; the other cases: what each does normally, with CR0.TS, with CR0.EM: - nothing, U #UD, N #NM; then the tag word
; (FNSTENV) and the low half of MM1
misc:	mov	word [tp],mtests
.n:	mov	si,[tp]
	mov	dx,[si]
	or	dx,dx
	jz	done
	call	puts
	mov	bx,[si+2]
	add	word [tp],4
	xor	ebp,ebp
.m:	fninit
	fld1
	movq	mm1,[one]
	movq	mm2,[two]
	mov	eax,[oldcr0]
	and	al,0f1h
	or	al,[cr0s+bp]
	mov	word [cont],.back
	mov	[savesp],sp
	mov	byte [what],'-'
	mov	cr0,eax
	mov	si,one
	call	bx
.back:	mov	sp,[savesp]
	mov	eax,cr0
	and	al,0f1h
	mov	cr0,eax
	fnstenv	[env]
	movd	[res],mm1
	pusha
	mov	dl,[what]
	mov	ah,2
	int	21h
	mov	ax,[env+4]
	or	bp,bp
	jnz	.x
	call	hex4
	mov	eax,[res]
	call	hex8
.x:	popa
	inc	bp
	cmp	bp,3
	jb	.m
	mov	dx,crlf
	call	puts
	jmp	.n
done:	mov	eax,[oldcr0]
	mov	cr0,eax
	fninit
	mov	ax,4c00h
	int	21h
ud:	mov	byte [cs:what],'U'
	jmp	short f
nm:	mov	byte [cs:what],'N'
	push	eax
	mov	eax,cr0
	and	al,0f1h
	mov	cr0,eax
	pop	eax
f:	push	bp
	mov	bp,sp
	push	ax
	mov	ax,[cs:cont]
	mov	[bp+2],ax
	pop	ax
	pop	bp
	iret
hex4:	mov	cx,4
	shl	eax,16
	jmp	short hx
hex8:	mov	cx,8
hx:	rol	eax,4
	push	eax
	and	al,15
	cmp	al,10
	sbb	al,69h
	das
	mov	dl,al
	mov	ah,2
	int	21h
	pop	eax
	loop	hx
	mov	dl,' '
	mov	ah,2
	int	21h
	ret
puts:	push	ax
	mov	ah,9
	int	21h
	pop	ax
	ret
nono:	db "no 3DNow!",13,10,"$"
ok:	db "ok",13,10,"$"
wrong:	db "wrong",13,10,"$"
crlf:	db 13,10,"$"
cr0s:	db 0,8,4
what:	db 0
	align 4
oldcr0:	dd 0
feat:	dd 0
tp:	dw 0
op1:	dw 0
op2:	dw 0
bad:	dw 0
cont:	dw 0
savesp:	dw 0
	align 8
res:	dq 0
res2:	dq 0
one:	dq 3f80000040000000h
two:	dq 4000000040400000h
env:	times 28 db 0""")
for k in P:
    emit("\talign 8\np%s:" % k)
    for d, s in P[k]: emit("\tdq %s,%s" % (q(d),q(s)))
t = ["tests:"]
for name, suf, k, f in OPS + OPSX:
    if name == OPSX[0][0]: t.append("\tdw 0\ntestsx:")
    emit("r%02x:\tdb 0fh,0fh,0cah,0%02xh\n\tret\nm%02x:\tdb 0fh,0fh,4ch,8,0%02xh\n\tret\nn%02x:\tdb '%s: $'" % (suf,suf,suf,suf,suf,name))
    emit("e%02x:" % suf)
    for d, s in P[k]: emit("\tdq " + q(f(d,s)))
    t.append("\tdw n%02x,r%02x,m%02x,p%s,e%02x,%d" % (suf,suf,suf,k,suf,len(P[k])))
emit("\n".join(t) + "\n\tdw 0")
M = [("PFADD",[0x0f,0x0f,0xca,0x9e]), ("FEMMS",[0x0f,0x0e]), ("EMMS",[0x0f,0x77])]
for m in (0,1,2,3,7): M.append(("0D /%d mem" % m,[0x0f,0x0d,0x04|(m << 3)]))
M += [("0D /0 reg",[0x0f,0x0d,0xc0]), ("0D /1 reg",[0x0f,0x0d,0xc9])]
for p in (0x66,0xf2,0xf3): M.append(("%02X PFADD" % p,[p,0x0f,0x0f,0xca,0x9e]))
for p in (0x66,0xf3): M.append(("%02X FEMMS" % p,[p,0x0f,0x0e]))
M += [("LOCK PFADD",[0xf0,0x0f,0x0f,0x0c,0x9e]), ("LOCK FEMMS",[0xf0,0x0f,0x0e]), ("ES: PFADD",[0x26,0x0f,0x0f,0x0c,0x9e]),
      ("a32 PFADD",[0x67,0x0f,0x0f,0x4c,0x25,0xf8,0x9e])]
for n, s in (("PI2FW",0x0c),("PF2IW",0x1c),("PFNACC",0x8a),("PFPNACC",0x8e),("PSWAPD",0xbb),("suffix 00",0),("suffix FF",0xff)):
    M.append((n,[0x0f,0x0f,0xca,s]))
t = ["mtests:"]
for i, (name, b) in enumerate(M):
    if name == "a32 PFADD": b = [0x67,0x0f,0x0f,0x0e,0x9e]        # [esi]
    emit("x%d:\tmovzx\tesi,si\n\tdb %s\n\tret\nz%d:\tdb '%s: $'" % (i,",".join("0%02xh" % v for v in b),i,name))
    t.append("\tdw z%d,x%d" % (i,i))
emit("\n".join(t) + "\n\tdw 0")
open(os.path.join(sys.argv[1],'3dnow.asm'),'w').write("\n".join(o)+"\n")
