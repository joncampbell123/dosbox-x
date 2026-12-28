/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* SSE and SSE2 floating point arithmetic in software, see sse_fp.h. The templates work on the bits of a
 * float (uint32_t) or a double (uint64_t).
 *
 * Rules (all checked on a Pentium III with single precision, "24 bits" is 53 bits for double):
 * - Pre-computation exceptions (IE, DE, ZE) of all lanes are found first. If one of them is unmasked
 *   the flags of all lanes are set and nothing is written; the post-computation flags (OE, UE, PE)
 *   are not set.
 * - Otherwise the results are computed and the post-computation flags of all lanes are set. If one
 *   of them is unmasked nothing is written.
 * - Masked overflow gives infinity or the largest number (by rounding mode), OE and PE.
 *   Unmasked overflow: OE, and PE only if rounding the significand to 24 bits is inexact.
 * - Tininess is detected after rounding. Masked underflow: a denormal result, UE only if it is
 *   inexact; with FTZ a zero, UE and PE. Unmasked underflow: UE, PE if the 24-bit rounding is inexact.
 * - A NaN operand gives the first operand's NaN (quieted), else the second's; SNaN sets IE. Invalid
 *   operations give the default NaN FFC00000h. MIN/MAX with any NaN or two zeros give the second
 *   operand, and IE for any NaN.
 * - DE is set for a denormal operand (no DAZ on the Pentium III), but not for x/0 (ZE only).
 * - RCP/RSQRT treat denormals as zero, flush results below 2^-126 to zero and set no flags. The
 *   result is the Pentium III table value (see f_rcp).
 *
 * The common case does not need any of this: with rounding to nearest, PE masked, and only normal numbers
 * and zeros as operands and results, no flag but PE can change and the host computes the same bits (IEEE
 * 754). The functions h_... below do that and return false in all other cases, for the software to do it.
 * They do not look at or change the host's MXCSR, which takes longer than the arithmetic. */

#include "dosbox.h"

#include <cfloat>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <utility>
#include "fpu.h"
#include "sse_fp.h"

#define F_IE		0x01u
#define F_DE		0x02u
#define F_ZE		0x04u
#define F_OE		0x08u
#define F_UE		0x10u
#define F_PE		0x20u

#define QNAN_DEF	0xFFC00000u

/* The host computes float as float and double as double, nothing is reordered. SSEFP_SOFTWARE: for
 * src/tools/ssefptest.
 *
 * 32-bit x86 builds use the x87, which computes with more precision and holds the x87 and MMX registers of the
 * guest while the translated code of core=dynamic_x86 calls these functions. GCC compiles the host functions
 * for SSE2 there (SSEFP_HOST_X86), without any x87 instruction, and they run if the host CPU has SSE2. */
#if !defined(SSEFP_SOFTWARE) && !defined(__FAST_MATH__) && !defined(_M_FP_FAST)
# if defined(__i386__) && defined(__GNUC__) && !defined(__clang__) && !defined(__SSE2_MATH__)
#  define SSEFP_HOST 1
#  define SSEFP_HOST_X86 1
# elif defined(FLT_EVAL_METHOD)
#  if FLT_EVAL_METHOD == 0
#   define SSEFP_HOST 1
#  endif
# endif
#endif
#ifdef SSEFP_HOST
# if defined(__GNUC__)
#  define SSEFP_HOST_VECTOR 1	/* vector types of GCC and Clang */
# endif
# if defined(__SSE2__) && !defined(SSEFP_HOST_X86)
#  define SSEFP_HOST_SSE2 1
#  include <emmintrin.h>
# endif
#endif

/* H_INLINE: a float result would be returned in an x87 register. H_ENTRY: the stack may not be aligned */
#ifdef SSEFP_HOST_X86
# define H_INLINE inline __attribute__((always_inline))
# define H_ENTRY __attribute__((noinline,force_align_arg_pointer))
#else
# define H_INLINE inline
# define H_ENTRY inline
#endif

namespace {

struct Mode {
	unsigned	rc;		/* rounding control 0-3: nearest, down, up, toward zero */
	bool		ftz;
	bool		um;		/* underflow masked */
	bool		om;		/* overflow masked */
};

template <typename T> struct FT;
template <> struct FT<uint32_t> { enum { P = 24, BIAS = 127, EMAX = 255, SB = 31 }; };	/* P: significand bits, SB: sign bit */
template <> struct FT<uint64_t> { enum { P = 53, BIAS = 1023, EMAX = 2047, SB = 63 }; };

template <typename T> inline T c_hid(void) { return (T)1u << (FT<T>::P - 1); }			/* the hidden bit of the significand */
template <typename T> inline T c_quiet(void) { return (T)1u << (FT<T>::P - 2); }		/* set in a QNaN */
template <typename T> inline T c_sign(void) { return (T)1u << FT<T>::SB; }
template <typename T> inline T c_inf(void) { return (T)FT<T>::EMAX << (FT<T>::P - 1); }
template <typename T> inline T c_qnan(void) { return c_sign<T>() | c_inf<T>() | c_quiet<T>(); }	/* default NaN */

template <typename T> inline unsigned SGN(T x) { return (unsigned)(x >> FT<T>::SB); }
template <typename T> inline unsigned EXPF(T x) { return (unsigned)(x >> (FT<T>::P - 1)) & (unsigned)FT<T>::EMAX; }
template <typename T> inline T MANF(T x) { return x & (c_hid<T>() - 1u); }

template <typename T> inline bool f_isnan(T x) { return EXPF(x) == (unsigned)FT<T>::EMAX && MANF(x) != 0; }
template <typename T> inline bool f_issnan(T x) { return f_isnan(x) && !(x & c_quiet<T>()); }
template <typename T> inline bool f_isinf(T x) { return (x & ~c_sign<T>()) == c_inf<T>(); }
template <typename T> inline bool f_iszero(T x) { return (x & ~c_sign<T>()) == 0; }
template <typename T> inline bool f_isden(T x) { return EXPF(x) == 0 && MANF(x) != 0; }

/* value = m * 2^e, m < 2^P */
template <typename T> inline void f_unp(T x,int &e,T &m) {
	const int off = FT<T>::BIAS + FT<T>::P - 1;
	if (EXPF(x)) {
		m = MANF(x) | c_hid<T>();
		e = (int)EXPF(x) - off;
	}
	else {
		m = MANF(x);
		e = 1 - off;
	}
}

template <typename T> inline void f_norm(int &e,T &m) {
	while (!(m & c_hid<T>())) { m <<= 1u; e--; }
}

/* round m right by sh bits */
uint64_t rnd(const Mode &md,uint64_t m,unsigned sh,unsigned sign,bool &inx) {
	if (sh == 0) { inx = false; return m; }
	if (sh >= 64u) {
		inx = (m != 0);
		if (inx && ((md.rc == 1 && sign) || (md.rc == 2 && !sign))) return 1;
		return 0;
	}
	uint64_t q = m >> sh;
	const uint64_t rem = m & ((uint64_t(1) << sh) - 1u);
	const uint64_t half = uint64_t(1) << (sh - 1u);
	inx = (rem != 0);
	if (rem) {
		switch (md.rc) {
			case 0: if (rem > half || (rem == half && (q & 1u))) q++; break;
			case 1: if (sign) q++; break;
			case 2: if (!sign) q++; break;
			default: break;
		}
	}
	return q;
}

/* round and pack sign * m * 2^e */
template <typename T> T rpack(const Mode &md,unsigned sign,int e,uint64_t m,unsigned &post) {
	const T s = (T)sign << FT<T>::SB;
	const unsigned rs = 63u - (unsigned)FT<T>::P;		/* from bit 62 down to P bits */
	const uint64_t carry = uint64_t(1) << FT<T>::P;
	uint64_t q;
	bool inx;

	if (m == 0) return s;
	while (!(m & 0x4000000000000000ull)) {
		if (!(m & 0x7FFF800000000000ull)) { m <<= 16u; e -= 16; }
		else { m <<= 1u; e--; }
	}
	/* value = (m / 2^62) * 2^(e+62) */
	long E = (long)e + 62l + (long)FT<T>::BIAS;
	bool tiny = false;
	if (E < 1) {
		tiny = true;
		if (E == 0) {
			/* tininess after rounding: round to P bits with an unbounded exponent */
			q = rnd(md,m,rs,sign,inx);
			if (q >= carry) tiny = false;
		}
	}
	if (tiny) {
		if (md.ftz && md.um) {
			post |= F_UE | F_PE;
			return s;
		}
		if (!md.um) {
			rnd(md,m,rs,sign,inx);
			post |= F_UE | (inx ? F_PE : 0u);
			return s;
		}
		const long sh = (long)rs + 1l - E;
		q = rnd(md,m,sh > 64l ? 64u : (unsigned)sh,sign,inx);
		if (inx) post |= F_UE | F_PE;
		return s | (T)q;		/* q = 2^(P-1) is the smallest normal */
	}
	q = rnd(md,m,rs,sign,inx);
	if (q >= carry) { q >>= 1u; E++; }
	if (inx) post |= F_PE;
	if (E >= (long)FT<T>::EMAX) {
		post |= F_OE | (md.om ? F_PE : 0u);
		if (md.rc == 3 || (md.rc == 1 && !sign) || (md.rc == 2 && sign)) return s | (c_inf<T>() - 1u);
		return s | c_inf<T>();
	}
	return s | ((T)E << (FT<T>::P - 1)) | MANF((T)q);
}

template <typename T> T nan2(T a,T b,unsigned &pre) {
	if (f_issnan(a) || f_issnan(b)) pre |= F_IE;
	if (f_isnan(a)) return a | c_quiet<T>();
	return b | c_quiet<T>();
}

template <typename T> T f_add(const Mode &md,T a,T b,bool sub,unsigned &pre,unsigned &post) {
	if (f_isnan(a) || f_isnan(b)) return nan2(a,b,pre);
	if (sub) b ^= c_sign<T>();
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	unsigned sa = SGN(a),sb = SGN(b);
	if (f_isinf(a) && f_isinf(b) && sa != sb) { pre |= F_IE; return c_qnan<T>(); }
	if (f_isinf(a)) return a;
	if (f_isinf(b)) return b;
	if (f_iszero(a) && f_iszero(b)) {
		if (sa == sb) return a;
		return md.rc == 1 ? c_sign<T>() : 0;
	}
	int ea,eb;
	T ma,mb;
	const int sh = 62 - FT<T>::P;		/* top bit of the significands to bit 61 */
	f_unp(a,ea,ma); f_unp(b,eb,mb);
	if (ea < eb || (ea == eb && ma < mb)) {
		std::swap(ma,mb); std::swap(ea,eb); std::swap(sa,sb);
	}
	const uint64_t A = (uint64_t)ma << sh;
	uint64_t B = (uint64_t)mb << sh;
	const int d = ea - eb;
	if (d >= 63) B = B ? 1 : 0;
	else if (d > 0) B = (B >> d) | ((B & ((uint64_t(1) << d) - 1u)) ? 1 : 0);
	const uint64_t S = (sa == sb) ? A + B : A - B;
	if (S == 0) return md.rc == 1 ? c_sign<T>() : 0;
	return rpack<T>(md,sa,ea - sh,S,post);
}

/* a = the upper 64 bits of ma * mb (normalized) * 2^21, bit 0 set if any bit below is set */
uint64_t mulhi_sticky(uint64_t ma,uint64_t mb) {
	ma <<= 11u; mb <<= 10u;
	const uint64_t al = ma & 0xFFFFFFFFu,ah = ma >> 32u,bl = mb & 0xFFFFFFFFu,bh = mb >> 32u;
	const uint64_t ll = al * bl,m1 = ah * bl + (ll >> 32u),m2 = al * bh + (m1 & 0xFFFFFFFFu);
	const uint64_t hi = ah * bh + (m1 >> 32u) + (m2 >> 32u);
	return hi | (((m2 & 0xFFFFFFFFu) | (ll & 0xFFFFFFFFu)) ? 1u : 0u);
}

uint32_t mul_sig(const Mode &md,unsigned s,int e,uint32_t ma,uint32_t mb,unsigned &post) {
	return rpack<uint32_t>(md,s,e,(uint64_t)ma * (uint64_t)mb,post);
}

uint64_t mul_sig(const Mode &md,unsigned s,int e,uint64_t ma,uint64_t mb,unsigned &post) {
	f_norm(e,ma); f_norm(e,mb);
	return rpack<uint64_t>(md,s,e + 64 - 21,mulhi_sticky(ma,mb),post);
}

/* ma and mb are normalized */
uint32_t div_sig(const Mode &md,unsigned s,int e,uint32_t ma,uint32_t mb,unsigned &post) {
	const uint64_t q = ((uint64_t)ma << 39u) / (uint64_t)mb;
	const uint64_t r = ((uint64_t)ma << 39u) % (uint64_t)mb;
	return rpack<uint32_t>(md,s,e - 40,(q << 1u) | (r ? 1u : 0u),post);
}

uint64_t div_sig(const Mode &md,unsigned s,int e,uint64_t ma,uint64_t mb,unsigned &post) {
	uint64_t q = ma / mb,r = ma % mb;
	for (unsigned i=0;i < 5;i++) {		/* 11 more bits each, r < 2^53 */
		r <<= 11u;
		q = (q << 11u) | (r / mb);
		r %= mb;
	}
	return rpack<uint64_t>(md,s,e - 56,(q << 1u) | (r ? 1u : 0u),post);
}

template <typename T> T f_mul(const Mode &md,T a,T b,unsigned &pre,unsigned &post) {
	if (f_isnan(a) || f_isnan(b)) return nan2(a,b,pre);
	const unsigned s = SGN(a) ^ SGN(b);
	if ((f_isinf(a) && f_iszero(b)) || (f_iszero(a) && f_isinf(b))) { pre |= F_IE; return c_qnan<T>(); }
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	if (f_isinf(a) || f_isinf(b)) return ((T)s << FT<T>::SB) | c_inf<T>();
	if (f_iszero(a) || f_iszero(b)) return (T)s << FT<T>::SB;
	int ea,eb;
	T ma,mb;
	f_unp(a,ea,ma); f_unp(b,eb,mb);
	return mul_sig(md,s,ea + eb,ma,mb,post);
}

template <typename T> T f_div(const Mode &md,T a,T b,unsigned &pre,unsigned &post) {
	if (f_isnan(a) || f_isnan(b)) return nan2(a,b,pre);
	const unsigned s = SGN(a) ^ SGN(b);
	if ((f_isinf(a) && f_isinf(b)) || (f_iszero(a) && f_iszero(b))) { pre |= F_IE; return c_qnan<T>(); }
	if (f_iszero(b) && !f_isinf(a)) { pre |= F_ZE; return ((T)s << FT<T>::SB) | c_inf<T>(); }	/* no DE for a denormal dividend */
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	if (f_isinf(a)) return ((T)s << FT<T>::SB) | c_inf<T>();
	if (f_isinf(b)) return (T)s << FT<T>::SB;
	if (f_iszero(a)) return (T)s << FT<T>::SB;
	int ea,eb;
	T ma,mb;
	f_unp(a,ea,ma); f_unp(b,eb,mb);
	f_norm(ea,ma); f_norm(eb,mb);
	return div_sig(md,s,ea - eb,ma,mb,post);
}

uint32_t isqrt64(uint64_t v,bool &exact) {
	uint64_t res = 0,bit = uint64_t(1) << 62u;

	while (bit > v) bit >>= 2u;
	while (bit) {
		if (v >= res + bit) { v -= res + bit; res = (res >> 1u) + bit; }
		else res >>= 1u;
		bit >>= 2u;
	}
	exact = (v == 0);
	return (uint32_t)res;
}

/* m is normalized and maybe shifted left by one, e is even */
uint32_t sqrt_sig(const Mode &md,int e,uint32_t m,unsigned &post) {
	bool ex;
	const uint32_t r = isqrt64((uint64_t)m << 38u,ex);
	return rpack<uint32_t>(md,0,(e - 38) / 2 - 1,((uint64_t)r << 1u) | (ex ? 0u : 1u),post);
}

uint64_t sqrt_sig(const Mode &md,int e,uint64_t m,unsigned &post) {
	uint64_t root = 0,rem = 0;
	for (int i=54;i >= 0;i--) {		/* the root of m * 2^56, two bits of it at a time */
		rem = (rem << 2u) | (i >= 28 ? (m >> (unsigned)(2 * (i - 28))) & 3u : 0u);
		const uint64_t t = (root << 2u) | 1u;
		root <<= 1u;
		if (rem >= t) { rem -= t; root |= 1u; }
	}
	return rpack<uint64_t>(md,0,(e - 56) / 2 - 1,(root << 1u) | (rem ? 1u : 0u),post);
}

template <typename T> T f_sqrt(const Mode &md,T a,unsigned &pre,unsigned &post) {
	if (f_isnan(a)) { if (f_issnan(a)) pre |= F_IE; return a | c_quiet<T>(); }
	if (f_iszero(a)) return a;
	if (SGN(a)) { pre |= F_IE; return c_qnan<T>(); }
	if (f_isinf(a)) return a;
	if (f_isden(a)) pre |= F_DE;
	int e;
	T m;
	f_unp(a,e,m);
	f_norm(e,m);
	if (e & 1) { m <<= 1u; e--; }
	return sqrt_sig(md,e,m,post);
}

/* 0 lt, 1 eq, 2 gt, 3 unordered */
template <typename T> unsigned f_cmp(T a,T b) {
	if (f_isnan(a) || f_isnan(b)) return 3;
	if (f_iszero(a) && f_iszero(b)) return 1;
	const int64_t ia = SGN(a) ? -(int64_t)(a & ~c_sign<T>()) : (int64_t)a;
	const int64_t ib = SGN(b) ? -(int64_t)(b & ~c_sign<T>()) : (int64_t)b;
	return ia < ib ? 0 : (ia == ib ? 1 : 2);
}

template <typename T> T f_minmax(T a,T b,bool max,unsigned &pre) {
	if (f_isnan(a) || f_isnan(b)) { pre |= F_IE; return b; }
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	const unsigned c = f_cmp(a,b);
	if (max) return c == 2 ? a : b;
	return c == 0 ? a : b;
}

template <typename T> T f_cmpp(T a,T b,unsigned pred,unsigned &pre) {
	const unsigned c = f_cmp(a,b);
	bool t = false;

	pred &= 7u;
	if (f_issnan(a) || f_issnan(b)) pre |= F_IE;
	else if (c == 3 && (pred == 1 || pred == 2 || pred == 5 || pred == 6)) pre |= F_IE;	/* LT, LE, NLT, NLE signal on QNaN */
	if (c != 3 && (f_isden(a) || f_isden(b))) pre |= F_DE;
	switch (pred) {
		case 0: t = (c == 1); break;			/* EQ */
		case 1: t = (c == 0); break;			/* LT */
		case 2: t = (c == 0 || c == 1); break;		/* LE */
		case 3: t = (c == 3); break;			/* UNORD */
		case 4: t = (c != 1); break;			/* NEQ */
		case 5: t = (c != 0); break;			/* NLT */
		case 6: t = !(c == 0 || c == 1); break;		/* NLE */
		case 7: t = (c != 3); break;			/* ORD */
	}
	return t ? (T)~(T)0 : (T)0;
}

/* RCPPS/RSQRTPS: no flags, denormal inputs are zero, results below 2^-126 are zero.
 *
 * The Pentium III result depends on the top 11 (RCP) or 10 (RSQRT) significand bits only: it is the
 * exact value at the middle of that input interval, rounded to nearest at 13 bits (the low 11 result
 * bits are 0). Checked against all 4096 top-12-bit inputs on a real Pentium III (family 6 model 8). */
static unsigned isqrt64(uint64_t v) {
	uint64_t r = 0,bit = (uint64_t)1u << 62u;
	while (bit > v) bit >>= 2u;
	while (bit != 0) {
		if (v >= r + bit) { v -= r + bit; r = (r >> 1u) + bit; }
		else r >>= 1u;
		bit >>= 2u;
	}
	return (unsigned)r;
}

uint32_t f_rcp(uint32_t x,bool rsq) {
	const uint32_t s = (uint32_t)SGN(x) << 31u;
	const int e = (int)((x >> 23u) & 0xFFu);
	const uint32_t m = x & 0x7FFFFFu;
	int er;
	unsigned q;

	if (f_isnan(x)) return x | 0x400000u;
	if (f_iszero(x) || f_isden(x)) return s | 0x7F800000u;
	if (rsq) {
		if (s) return QNAN_DEF;
		if (f_isinf(x)) return 0;
		/* x = 2^ue * (2049+2i)/2048 at the middle of the interval, 1/sqrt(x) * 2^12 rounded */
		static uint16_t table[2][1024];		/* 0: not computed yet */
		const int ue = e - 127;
		const unsigned odd = (unsigned)ue & 1u;
		er = 127 - (ue - (int)odd) / 2 - 1;
		uint16_t &t = table[odd][m >> 13u];
		if (t == 0) {
			const unsigned n = 2049u + 2u * (m >> 13u);
			t = (uint16_t)((isqrt64((((uint64_t)1u << (37u - odd)) * 4u) / n) + 1u) >> 1u);
		}
		q = t;
	}
	else {
		if (f_isinf(x)) return s;
		/* x = 2^(e-127) * (4097+2i)/4096 at the middle of the interval, 1/x * 2^12 rounded */
		const unsigned n = 4097u + 2u * (m >> 12u);
		q = (unsigned)((((uint64_t)1u << 25u) + n / 2u) / n);
		er = 253 - e;
	}
	if (q == 8192u) { q = 4096u; er++; }
	if (er <= 0) return s;		/* below 2^-126: zero */
	return s | ((uint32_t)er << 23u) | ((uint32_t)(q - 4096u) << 11u);
}

Mode mode_now(void) {
	Mode md;
	md.rc = (unsigned)(fpu.mxcsr >> 13u) & 3u;
	md.ftz = (fpu.mxcsr & 0x8000u) != 0;
	md.um = (fpu.mxcsr & 0x0800u) != 0;
	md.om = (fpu.mxcsr & 0x0400u) != 0;
	return md;
}

/* apply the exception rules, true if an unmasked exception stops the instruction */
bool resolve(unsigned pre,unsigned post) {
	const unsigned um = (unsigned)(~(fpu.mxcsr >> 7u)) & 0x3Fu;

	if (pre & um) {
		fpu.mxcsr |= pre;
		return true;
	}
	fpu.mxcsr |= pre | post;
	return (post & um) != 0;
}

#ifdef SSEFP_HOST
#ifdef SSEFP_HOST_X86
const bool h_cpu = __builtin_cpu_supports("sse2") != 0;
#pragma GCC push_options
#pragma GCC target("sse2,fpmath=sse")
#else
const bool h_cpu = true;
#endif

template <typename T> struct HT;
template <> struct HT<uint32_t> { typedef float F; };
template <> struct HT<uint64_t> { typedef double F; };

H_INLINE float h_val(uint32_t x) { float f; memcpy(&f,&x,sizeof(f)); return f; }
H_INLINE double h_val(uint64_t x) { double f; memcpy(&f,&x,sizeof(f)); return f; }
#if defined(SSEFP_HOST_X86)	/* the functions of emmintrin.h cannot be inlined into these */
H_INLINE float h_sqrt(float f) { __asm__("sqrtss %1,%0" : "=x"(f) : "x"(f)); return f; }
H_INLINE double h_sqrt(double f) { __asm__("sqrtsd %1,%0" : "=x"(f) : "x"(f)); return f; }
#elif defined(SSEFP_HOST_SSE2)
H_INLINE float h_sqrt(float f) { return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(f))); }
H_INLINE double h_sqrt(double f) { const __m128d v = _mm_set_sd(f); return _mm_cvtsd_f64(_mm_sqrt_sd(v,v)); }
#else
H_INLINE float h_sqrt(float f) { return std::sqrt(f); }
H_INLINE double h_sqrt(double f) { return std::sqrt(f); }
#endif
H_INLINE uint32_t h_bits(float f) { uint32_t x; memcpy(&x,&f,sizeof(x)); return x; }
H_INLINE uint64_t h_bits(double f) { uint64_t x; memcpy(&x,&f,sizeof(x)); return x; }

/* normal and not zero */
template <typename T> H_INLINE bool h_normal(T x) { return (T)((x & ~c_sign<T>()) - c_hid<T>()) < (T)(c_inf<T>() - c_hid<T>()); }
template <typename T> H_INLINE bool h_ok(T x) { return h_normal(x) || f_iszero(x); }

/* d = res, 1, 2 or 4 lanes: sizes that the compiler knows, a memcpy with a variable length is a call of the library */
template <typename T,size_t N> H_INLINE void h_store(T *d,const T (&res)[N],unsigned lanes) {
	if (lanes == 1) d[0] = res[0];
	else if (N < 4 || lanes == 2) memcpy(d,res,2 * sizeof(T));
	else memcpy(d,res,N * sizeof(T));
}

/* rounding to nearest and PE masked */
H_INLINE bool h_mode(void) { return (fpu.mxcsr & 0x7000u) == 0x1000u; }
H_INLINE bool h_pe_masked(void) { return (fpu.mxcsr & 0x1000u) != 0; }

/* was r, the result of a op b, rounded? The operands and r are normal or zero. The products of the significands
 * are compared modulo 2^64: they differ by less than 2^55 */
template <typename T> H_INLINE bool h_inexact(unsigned op,T a,T b,T r) {
	int ea,eb,er;
	T ma,mb,mr;

	switch (op) {
		case SSEFP_ADD: case SSEFP_SUB: {
			/* the rounding error of an addition is a number of the same type (Knuth) */
			typedef typename HT<T>::F F;
			const F x = h_val(a),y = op == SSEFP_SUB ? -h_val(b) : h_val(b),z = h_val(r);
			const F v = z - x,u = z - v;
			return (x - u) + (y - v) != (F)0;
		}
		case SSEFP_MUL:
			if (f_iszero(r)) return false;
			f_unp(a,ea,ma); f_unp(b,eb,mb); f_unp(r,er,mr);
			return (uint64_t)ma * (uint64_t)mb != (uint64_t)mr << (unsigned)(er - ea - eb);
		case SSEFP_DIV:
			if (f_iszero(r)) return false;
			f_unp(a,ea,ma); f_unp(b,eb,mb); f_unp(r,er,mr);
			return (uint64_t)mr * (uint64_t)mb != (uint64_t)ma << (unsigned)(ea - er - eb);
		case SSEFP_SQRT:
			if (f_iszero(r)) return false;
			f_unp(b,eb,mb); f_unp(r,er,mr);
			return (uint64_t)mr * (uint64_t)mr != (uint64_t)mb << (unsigned)(eb - 2 * er);
		default:
			return false;
	}
}

template <typename T> H_INLINE bool h_cmp(typename HT<T>::F a,typename HT<T>::F b,unsigned pred) {
	switch (pred & 7u) {		/* no NaN here */
		case 0: return a == b;
		case 1: return a < b;
		case 2: return a <= b;
		case 3: return false;
		case 4: return a != b;
		case 5: return a >= b;
		case 6: return a > b;
		default: return true;
	}
}

/* res = a op b, false if the software has to do it */
template <typename T> H_INLINE bool h_lane(unsigned op,T &res,T a,T b,unsigned imm) {
	const typename HT<T>::F x = h_val(a),y = h_val(b);

	if (op != SSEFP_SQRT && !h_ok(a)) return false;
	if (!h_ok(b)) return false;
	switch (op) {
		case SSEFP_ADD:
		case SSEFP_SUB:
			res = h_bits(op == SSEFP_ADD ? x + y : x - y);
			return h_normal(res) || (f_iszero(res) && ((a ^ b) & ~c_sign<T>()) == 0);
		case SSEFP_MUL:
			res = h_bits(x * y);	/* the smallest normal number may be a denormal rounded up */
			return (h_normal(res) && (res & ~c_sign<T>()) != c_hid<T>()) || f_iszero(a) || f_iszero(b);
		case SSEFP_DIV:
			if (f_iszero(b)) return false;
			res = h_bits(x / y);
			return (h_normal(res) && (res & ~c_sign<T>()) != c_hid<T>()) || f_iszero(a);
		case SSEFP_MIN: res = x < y ? a : b; return true;
		case SSEFP_MAX: res = x > y ? a : b; return true;
		case SSEFP_SQRT:
			if (SGN(b) && !f_iszero(b)) return false;
			res = h_bits(h_sqrt(y));
			return true;
		case SSEFP_CMP: res = h_cmp<T>(x,y,imm) ? (T)~(T)0 : (T)0; return true;
		default: return false;
	}
}

#ifdef SSEFP_HOST_VECTOR
template <typename T> struct VT;
template <> struct VT<uint32_t> {
	typedef float V __attribute__((vector_size(16)));
	typedef int32_t I __attribute__((vector_size(16)));
	static H_INLINE V all(float f) { return V{f,f,f,f}; }
	static H_INLINE I all(int32_t i) { return I{i,i,i,i}; }
	static H_INLINE float min(void) { return FLT_MIN; }
	static H_INLINE float max(void) { return FLT_MAX; }
};
template <> struct VT<uint64_t> {
	typedef double V __attribute__((vector_size(16)));
	typedef int64_t I __attribute__((vector_size(16)));
	static H_INLINE V all(double f) { return V{f,f}; }
	static H_INLINE I all(int64_t i) { return I{i,i}; }
	static H_INLINE double min(void) { return DBL_MIN; }
	static H_INLINE double max(void) { return DBL_MAX; }
};

#if defined(SSEFP_HOST_X86)
H_INLINE VT<uint32_t>::V v_sqrt(VT<uint32_t>::V v) { __asm__("sqrtps %1,%0" : "=x"(v) : "x"(v)); return v; }
H_INLINE VT<uint64_t>::V v_sqrt(VT<uint64_t>::V v) { __asm__("sqrtpd %1,%0" : "=x"(v) : "x"(v)); return v; }
#elif defined(SSEFP_HOST_SSE2)
inline VT<uint32_t>::V v_sqrt(VT<uint32_t>::V v) { return (VT<uint32_t>::V)_mm_sqrt_ps((__m128)v); }
inline VT<uint64_t>::V v_sqrt(VT<uint64_t>::V v) { return (VT<uint64_t>::V)_mm_sqrt_pd((__m128d)v); }
#else
template <typename V> inline V v_sqrt(V v) {
	for (unsigned k=0;k < sizeof(v) / sizeof(v[0]);k++) v[k] = h_sqrt(v[k]);
	return v;
}
#endif

/* h_lane() for all lanes of a register */
template <typename T> H_INLINE bool h_vector(unsigned op,T *res,const T *d,const T *s,unsigned imm) {
	typedef VT<T> X;
	typedef typename X::V V;
	typedef typename X::I I;
	typedef typename std::make_signed<T>::type S;
	const I mask = X::all((S)(c_sign<T>() - 1u));
	const V lo = X::all(X::min()),hi = X::all(X::max());
	V a,b,v;
	I ok;

	memcpy(&a,d,16); memcpy(&b,s,16);
	const I ma = (I)a & mask,mb = (I)b & mask;
	const I az = (I)(ma == 0),bz = (I)(mb == 0);
	ok = ((I)((V)mb >= lo) & (I)((V)mb <= hi)) | bz;
	if (op != SSEFP_SQRT) ok &= ((I)((V)ma >= lo) & (I)((V)ma <= hi)) | az;
	switch (op) {
		case SSEFP_ADD:
		case SSEFP_SUB: {
			v = op == SSEFP_ADD ? a + b : a - b;
			const I m = (I)v & mask;
			ok &= ((I)((V)m >= lo) & (I)((V)m <= hi)) | ((I)(m == 0) & (I)(ma == mb));
			break;
		}
		case SSEFP_MUL: {
			v = a * b;
			const V m = (V)((I)v & mask);
			ok &= ((I)(m > lo) & (I)(m <= hi)) | az | bz;
			break;
		}
		case SSEFP_DIV: {
			v = a / b;
			const V m = (V)((I)v & mask);
			ok &= (((I)(m > lo) & (I)(m <= hi)) | az) & ~bz;
			break;
		}
		case SSEFP_MIN: { const I m = (I)(a < b); v = (V)((m & (I)a) | (~m & (I)b)); break; }
		case SSEFP_MAX: { const I m = (I)(a > b); v = (V)((m & (I)a) | (~m & (I)b)); break; }
		case SSEFP_SQRT:
			ok &= (I)(b >= X::all((typename HT<T>::F)0));
			v = v_sqrt(b);
			break;
		case SSEFP_CMP: {
			I m;
			switch (imm & 7u) {		/* no NaN here */
				case 0: m = (I)(a == b); break;
				case 1: m = (I)(a < b); break;
				case 2: m = (I)(a <= b); break;
				case 3: m = X::all((S)0); break;
				case 4: m = (I)(a != b); break;
				case 5: m = (I)(a >= b); break;
				case 6: m = (I)(a > b); break;
				default: m = X::all((S)-1); break;
			}
			v = (V)m;
			break;
		}
		default: return false;
	}
	uint64_t q[2];
	memcpy(q,&ok,16);
	if ((q[0] & q[1]) != ~(uint64_t)0) return false;
	memcpy(res,&v,16);
	return true;
}
#endif

template <typename T> H_ENTRY bool h_arith(unsigned op,T *d,const T *s,unsigned lanes,unsigned imm) {
	T res[4];

	if (!h_mode()) return false;
#ifdef SSEFP_HOST_VECTOR
	if (lanes * sizeof(T) == 16u) {
		if (!h_vector(op,res,d,s,imm)) return false;
	}
	else
#endif
	for (unsigned k=0;k < lanes;k++) {
		if (!h_lane(op,res[k],d[k],s[k],imm)) return false;
	}
	if (!(fpu.mxcsr & F_PE)) {		/* it stays set until the program clears it */
		for (unsigned k=0;k < lanes;k++) {
			if (h_inexact(op,d[k],s[k],res[k])) { fpu.mxcsr |= F_PE; break; }
		}
	}
	h_store(d,res,lanes);
	return true;
}

/* RCPPS, RSQRTPS: the numbers of f_rcp without its table. x with the middle of its interval as significand, 1/x or 1/sqrt(x)
 * as float, rounded to 13 bits: compared for all intervals and exponents. In one interval of RCP (1984 of 2048) 1/x is just
 * below the middle between two results and the division rounds to that middle: 1 less there. Zero, denormal, infinite, NaN,
 * the root of a negative number and results below 2^-126 are left to f_rcp */
H_INLINE bool h_rcp_lane(uint32_t &res,uint32_t x,bool rsq) {
	const uint32_t drop = rsq ? 0x1FFFu : 0xFFFu,y = (x & ~drop) | ((drop + 1u) >> 1u);

	if (!h_normal(x) || (rsq && SGN(x))) return false;
	uint32_t r = h_bits(1.0f / (rsq ? h_sqrt(h_val(y)) : h_val(y)));
	if (!h_normal(r)) return false;
	if (!rsq && (x & 0x7FF000u) == (1984u << 12u)) r--;
	res = (r + 0x400u) & ~0x7FFu;
	return true;
}

#ifdef SSEFP_HOST_VECTOR
H_INLINE bool h_rcp_vector(uint32_t *d,const uint32_t *s,bool rsq) {
	typedef VT<uint32_t> X;
	const X::I mask = X::all((int32_t)0x7FFFFFFF);
	const X::V lo = X::all(X::min()),hi = X::all(X::max());
	const int32_t drop = rsq ? 0x1FFF : 0xFFF;
	X::I x;

	memcpy(&x,s,16);
	X::V y = (X::V)((x & X::all(~drop)) | X::all((drop + 1) >> 1));
	const X::V ax = (X::V)(rsq ? x : x & mask);
	if (rsq) y = v_sqrt(y);
	X::I r = (X::I)(X::all(1.0f) / y);
	const X::V ar = (X::V)(r & mask);
	const X::I ok = (X::I)(ax >= lo) & (X::I)(ax <= hi) & (X::I)(ar >= lo) & (X::I)(ar <= hi);
	uint64_t q[2];
	memcpy(q,&ok,16);
	if ((q[0] & q[1]) != ~(uint64_t)0) return false;
	if (!rsq) r += (X::I)((x & X::all((int32_t)0x7FF000)) == X::all((int32_t)(1984 << 12)));
	r = (r + X::all((int32_t)0x400)) & X::all((int32_t)~0x7FF);
	memcpy(d,&r,16);
	return true;
}
#endif

H_ENTRY bool h_rcp(uint32_t *d,const uint32_t *s,unsigned lanes,bool rsq) {
#ifdef SSEFP_HOST_VECTOR
	if (lanes == 4) return h_rcp_vector(d,s,rsq);
#endif
	uint32_t res[4];
	for (unsigned k=0;k < lanes;k++) {
		if (!h_rcp_lane(res[k],s[k],rsq)) return false;
	}
	h_store(d,res,lanes);
	return true;
}
inline bool h_rcp(uint64_t *,const uint64_t *,unsigned,bool) { return false; }

/* ADDSUBPS, ADDSUBPD: x - y is x + (-y) but for a NaN, which is not done here */
template <typename T> H_ENTRY bool h_addsub(T *d,const T *s,unsigned lanes) {
	T b[4];

#ifdef SSEFP_HOST_VECTOR
	const T sign[4] = { c_sign<T>(),0,sizeof(T) == 4 ? c_sign<T>() : (T)0,0 };
	typename VT<T>::I v,m;
	memcpy(&v,s,16); memcpy(&m,sign,16);
	v ^= m;
	memcpy(b,&v,16);
#else
	for (unsigned k=0;k < lanes;k++) b[k] = (k & 1u) ? s[k] : s[k] ^ c_sign<T>();
#endif
	return h_arith((unsigned)SSEFP_ADD,d,b,lanes,0);
}

/* DPPS, DPPD: elements that are not selected are zero, so that they do not matter */
#ifdef SSEFP_HOST_VECTOR
H_INLINE VT<uint32_t>::I h_select(const uint32_t *,unsigned bits) {
	const VT<uint32_t>::I b = { 1,2,4,8 };
	return (VT<uint32_t>::I)((VT<uint32_t>::all((int32_t)bits) & b) != 0);
}
H_INLINE VT<uint64_t>::I h_select(const uint64_t *,unsigned bits) {
	const VT<uint64_t>::I b = { 1,2 };
	return (VT<uint64_t>::I)((VT<uint64_t>::all((int64_t)bits) & b) != 0);
}
#endif

template <typename T> H_ENTRY bool h_dot(T *d,const T *s,unsigned imm) {
	const unsigned lanes = 16u / (unsigned)sizeof(T);
	T a[4],b[4],v[4],x,y,sum;

	if (!h_mode()) return false;
#ifdef SSEFP_HOST_VECTOR
	typename VT<T>::I t;
	const typename VT<T>::I m = h_select(d,imm >> 4u);
	memcpy(&t,d,16); t &= m; memcpy(a,&t,16);
	memcpy(&t,s,16); t &= m; memcpy(b,&t,16);
	if (!h_vector(SSEFP_MUL,v,a,b,0)) return false;
#else
	for (unsigned k=0;k < lanes;k++) {
		const T m = (T)0 - (T)((imm >> (4u + k)) & 1u);
		a[k] = d[k] & m;
		b[k] = s[k] & m;
		if (!h_lane(SSEFP_MUL,v[k],a[k],b[k],0)) return false;
	}
#endif
	if (!h_lane(SSEFP_ADD,x,v[0],v[1],0)) return false;
	sum = x;
	if (lanes == 4 && (!h_lane(SSEFP_ADD,y,v[2],v[3],0) || !h_lane(SSEFP_ADD,sum,x,y,0))) return false;
	if (!(fpu.mxcsr & F_PE)) {
		bool inx = h_inexact(SSEFP_ADD,v[0],v[1],x);
		if (lanes == 4) inx = inx || h_inexact(SSEFP_ADD,v[2],v[3],y) || h_inexact(SSEFP_ADD,x,y,sum);
		for (unsigned k=0;k < lanes;k++) inx = inx || h_inexact(SSEFP_MUL,a[k],b[k],v[k]);
		if (inx) fpu.mxcsr |= F_PE;
	}
#ifdef SSEFP_HOST_VECTOR
	t = VT<T>::all((typename std::make_signed<T>::type)sum) & h_select(d,imm);
	memcpy(d,&t,16);
#else
	for (unsigned k=0;k < lanes;k++) d[k] = ((imm >> k) & 1u) ? sum : (T)0;
#endif
	return true;
}

/* ROUNDPS and the like with rounding rc: |x| + 2^23 (floats) or 2^52 (doubles) has no fraction, the host rounds it to
 * nearest. For another rounding the result is 1 less or 1 more if that went the wrong way. Larger numbers have no fraction */
template <typename T> H_INLINE bool h_round_lane(T &res,T x,unsigned rc,bool &inx) {
	typedef typename HT<T>::F F;
	const F big = sizeof(T) == 4 ? (F)8388608.0 : (F)4503599627370496.0;
	const T sign = x & c_sign<T>();

	if (f_isnan(x)) return false;
	const F a = h_val((T)(x ^ sign));
	if (!(a < big)) { res = x; return true; }
	F v = a + big;
	v -= big;
	if (v != a) inx = true;
	if (rc == 3 || (rc == 1 && !sign) || (rc == 2 && sign)) { if (v > a) v -= (F)1; }
	else if (rc != 0 && v < a) v += (F)1;
	res = h_bits(v) | sign;
	return true;
}

#ifdef SSEFP_HOST_VECTOR
template <typename T> H_INLINE bool h_round_vector(T *res,const T *s,unsigned rc,bool &inx) {
	typedef VT<T> X;
	typedef typename X::V V;
	typedef typename X::I I;
	typedef typename std::make_signed<T>::type S;
	typedef typename HT<T>::F F;
	const V big = X::all(sizeof(T) == 4 ? (F)8388608.0 : (F)4503599627370496.0),one = X::all((F)1);
	const I mask = X::all((S)(c_sign<T>() - 1u));
	uint64_t q[2];
	V x;

	memcpy(&x,s,16);
	I m = (I)(x == x);			/* no NaN */
	memcpy(q,&m,16);
	if ((q[0] & q[1]) != ~(uint64_t)0) return false;
	const I sign = (I)x & ~mask;
	const V a = (V)((I)x & mask);
	const I fraction = (I)(a < big);
	V v = a + big;
	v -= big;
	m = (I)(v != a) & fraction;
	memcpy(q,&m,16);
	if ((q[0] | q[1]) != 0) inx = true;
	if (rc != 0) {
		const I less = (I)(v > a) & (I)one,more = (I)(v < a) & (I)one;
		if (rc == 3) v -= (V)less;
		else {				/* down: the magnitude of negative numbers up, up: that of positive ones */
			const I negative = (I)(sign != 0),up = rc == 1 ? negative : ~negative;
			v = v - (V)(less & ~up) + (V)(more & up);
		}
	}
	v = (V)((fraction & ((I)v | sign)) | (~fraction & (I)x));
	memcpy(res,&v,16);
	return true;
}
#endif

template <typename T> H_ENTRY bool h_round(T *d,const T *s,unsigned lanes,unsigned imm) {
	const unsigned rc = (imm & 4u) ? (unsigned)(fpu.mxcsr >> 13u) & 3u : imm & 3u;
	bool inx = false;
	T res[4];

	if (!(imm & 8u) && !h_pe_masked()) return false;
#ifdef SSEFP_HOST_VECTOR
	if (lanes * sizeof(T) == 16u) {
		if (!h_round_vector(res,s,rc,inx)) return false;
	}
	else
#endif
	for (unsigned k=0;k < lanes;k++) {
		if (!h_round_lane(res[k],s[k],rc,inx)) return false;
	}
	if (inx && !(imm & 8u)) fpu.mxcsr |= F_PE;
	h_store(d,res,lanes);
	return true;
}

template <typename T> H_ENTRY bool h_to_int(uint32_t *d,const T *s,unsigned lanes,bool trunc) {
	uint32_t res[4];
	bool inx = false;

	if (trunc ? !h_pe_masked() : !h_mode()) return false;
	for (unsigned k=0;k < lanes;k++) {
		if (!h_ok(s[k])) return false;
		const double x = (double)h_val(s[k]);
		if (!(x > -2147483647.0 && x < 2147483647.0)) return false;
		/* 1.5 * 2^52 + x is rounded to an integer, its lower bits are that integer */
		const int32_t q = trunc ? (int32_t)x : (int32_t)(uint32_t)h_bits(x + 6755399441055744.0);
		if ((double)q != x) inx = true;
		res[k] = (uint32_t)q;
	}
	if (inx) fpu.mxcsr |= F_PE;
	h_store(d,res,lanes);
	return true;
}

H_ENTRY bool h_from_int(uint32_t *d,const uint32_t *s,unsigned lanes) {
	uint32_t res[4];
	bool inx = false;

	if (!h_mode()) return false;
	for (unsigned k=0;k < lanes;k++) {
		const float f = (float)(int32_t)s[k];
		if ((double)f != (double)(int32_t)s[k]) inx = true;
		res[k] = h_bits(f);
	}
	if (inx) fpu.mxcsr |= F_PE;
	h_store(d,res,lanes);
	return true;
}

H_ENTRY bool h_from_int(uint64_t *d,const uint32_t *s,unsigned lanes) {
	uint64_t res[2];

	if (lanes > 2) return false;
	for (unsigned k=0;k < lanes;k++) res[k] = h_bits((double)(int32_t)s[k]);
	h_store(d,res,lanes);
	return true;
}

H_ENTRY bool h_convert(uint64_t *d,const uint32_t *s,unsigned lanes) {
	uint64_t res[2];

	for (unsigned k=0;k < lanes;k++) {
		if (!h_ok(s[k])) return false;
		res[k] = h_bits((double)h_val(s[k]));
	}
	h_store(d,res,lanes);
	return true;
}

H_ENTRY bool h_convert(uint32_t *d,const uint64_t *s,unsigned lanes) {
	uint32_t res[2];
	bool inx = false;

	if (!h_mode()) return false;
	for (unsigned k=0;k < lanes;k++) {
		if (!h_ok(s[k])) return false;
		const double x = h_val(s[k]);
		const float f = (float)x;
		res[k] = h_bits(f);
		if (!(h_normal(res[k]) && (res[k] & 0x7FFFFFFFu) != 0x00800000u) && !f_iszero(s[k])) return false;
		if ((double)f != x) inx = true;
	}
	if (inx) fpu.mxcsr |= F_PE;
	h_store(d,res,lanes);
	return true;
}

/* COMISS and the like, no flags */
template <typename T> H_ENTRY bool h_comis(T a,T b,uint32_t *zpc) {
	if (!h_ok(a) || !h_ok(b)) return false;
	const typename HT<T>::F x = h_val(a),y = h_val(b);
	*zpc = x == y ? 0x40u : x < y ? 0x01u : 0u;
	return true;
}

#ifdef SSEFP_HOST_X86
#pragma GCC pop_options
#endif
#else
const bool h_cpu = false;
template <typename T> inline bool h_comis(T,T,uint32_t *) { return false; }
template <typename T> inline bool h_arith(unsigned,T *,const T *,unsigned,unsigned) { return false; }
template <typename T> inline bool h_rcp(T *,const T *,unsigned,bool) { return false; }
template <typename T> inline bool h_addsub(T *,const T *,unsigned) { return false; }
template <typename T> inline bool h_dot(T *,const T *,unsigned) { return false; }
template <typename T> inline bool h_round(T *,const T *,unsigned,unsigned) { return false; }
template <typename T> inline bool h_to_int(uint32_t *,const T *,unsigned,bool) { return false; }
template <typename T> inline bool h_from_int(T *,const uint32_t *,unsigned) { return false; }
template <typename D,typename S> inline bool h_convert(D *,const S *,unsigned) { return false; }
#endif

inline uint32_t rcp_lane(uint32_t x,bool rsq) { return f_rcp(x,rsq); }
inline uint64_t rcp_lane(uint64_t x,bool) { return x; }		/* SSE2 has no RCPPD, RSQRTPD */

template <typename T> bool arith(unsigned op,T *d,const T *s,unsigned lanes,unsigned imm) {
	if (h_cpu) {
		if (op == SSEFP_RCP || op == SSEFP_RSQRT) {
			if (h_rcp(d,s,lanes,op == SSEFP_RSQRT)) return false;
		}
		else if (h_arith(op,d,s,lanes,imm)) return false;
	}

	const Mode md = mode_now();
	unsigned pre = 0,post = 0;
	T res[4];

	for (unsigned k=0;k < lanes;k++) {
		const T a = d[k],b = s[k];
		switch (op) {
			case SSEFP_ADD:		res[k] = f_add(md,a,b,false,pre,post); break;
			case SSEFP_SUB:		res[k] = f_add(md,a,b,true,pre,post); break;
			case SSEFP_MUL:		res[k] = f_mul(md,a,b,pre,post); break;
			case SSEFP_DIV:		res[k] = f_div(md,a,b,pre,post); break;
			case SSEFP_MIN:		res[k] = f_minmax(a,b,false,pre); break;
			case SSEFP_MAX:		res[k] = f_minmax(a,b,true,pre); break;
			case SSEFP_SQRT:	res[k] = f_sqrt(md,b,pre,post); break;
			case SSEFP_CMP:		res[k] = f_cmpp(a,b,imm,pre); break;
			case SSEFP_RCP:		res[k] = rcp_lane(b,false); break;
			case SSEFP_RSQRT:	res[k] = rcp_lane(b,true); break;
			default:		res[k] = a; break;
		}
	}
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

template <typename T> bool comis(T a,T b,bool quiet,uint32_t *zpc) {
	if (h_cpu && h_comis(a,b,zpc)) return false;

	const unsigned c = f_cmp(a,b);
	unsigned pre = 0;

	if (f_issnan(a) || f_issnan(b) || (!quiet && c == 3)) pre |= F_IE;
	if (c != 3 && (f_isden(a) || f_isden(b))) pre |= F_DE;
	if (resolve(pre,0)) return true;
	if (c == 3) *zpc = 0x45u;		/* ZF PF CF */
	else if (c == 1) *zpc = 0x40u;		/* ZF */
	else if (c == 0) *zpc = 0x01u;		/* CF */
	else *zpc = 0;
	return false;
}

template <typename T> bool from_int(T *d,const uint32_t *s,unsigned lanes) {
	if (h_cpu && h_from_int(d,s,lanes)) return false;

	const Mode md = mode_now();
	unsigned post = 0;
	T res[4];

	for (unsigned k=0;k < lanes;k++) {
		const int32_t v = (int32_t)s[k];
		if (v == 0) res[k] = 0;
		else if (v < 0) res[k] = rpack<T>(md,1,0,(uint64_t)(0u - (uint32_t)v),post);
		else res[k] = rpack<T>(md,0,0,(uint64_t)v,post);
	}
	if (resolve(0,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

template <typename T> bool to_int(uint32_t *d,const T *s,unsigned lanes,bool trunc) {
	if (h_cpu && h_to_int(d,s,lanes,trunc)) return false;

	Mode md = mode_now();
	unsigned pre = 0,post = 0;
	uint32_t res[4];

	if (trunc) md.rc = 3;
	for (unsigned k=0;k < lanes;k++) {
		const T a = s[k];
		const unsigned sg = SGN(a);
		int e;
		T m;
		uint64_t q;
		bool inx = false;

		if (f_isnan(a) || f_isinf(a)) { pre |= F_IE; res[k] = 0x80000000u; continue; }
		if (f_iszero(a)) { res[k] = 0; continue; }
		f_unp(a,e,m);
		if (e >= 0) {
			if (e > 8) { pre |= F_IE; res[k] = 0x80000000u; continue; }
			q = (uint64_t)m << e;
		}
		else {
			q = rnd(md,(uint64_t)m,(unsigned)(-e) > 64u ? 64u : (unsigned)(-e),sg,inx);
		}
		if (q > (sg ? 0x80000000ull : 0x7FFFFFFFull)) { pre |= F_IE; res[k] = 0x80000000u; continue; }
		if (inx) post |= F_PE;
		res[k] = sg ? 0u - (uint32_t)q : (uint32_t)q;
	}
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

template <typename T> bool from_int64(T *d,const uint64_t s) {
	const Mode md = mode_now();
	const unsigned sg = (unsigned)(s >> 63u);
	uint64_t m = sg ? 0u - s : s;
	int e = 0;
	unsigned post = 0;

	if (m >> 63u) { m >>= 1u; e = 1; }	/* only -2^63: rpack() takes 63 bits */
	const T res = rpack<T>(md,m ? sg : 0u,e,m,post);
	if (resolve(0,post)) return true;
	*d = res;
	return false;
}

template <typename T> bool to_int64(uint64_t &d,const T a,bool trunc) {
	Mode md = mode_now();
	const unsigned sg = SGN(a);
	unsigned pre = 0,post = 0;
	uint64_t q = 0;
	int e;
	T m;

	if (trunc) md.rc = 3;
	f_unp(a,e,m);
	if (f_isnan(a) || f_isinf(a) || e > 64 - (int)FT<T>::P) pre |= F_IE;
	else if (e >= 0) q = (uint64_t)m << e;
	else {
		bool inx = false;
		q = rnd(md,(uint64_t)m,(unsigned)(-e) > 64u ? 64u : (unsigned)(-e),sg,inx);
		if (inx) post |= F_PE;
	}
	if (q > (sg ? 0x8000000000000000ull : 0x7FFFFFFFFFFFFFFFull)) pre |= F_IE;
	if (pre) post = 0;
	if (resolve(pre,post)) return true;
	d = pre ? 0x8000000000000000ull : sg ? 0u - q : q;
	return false;
}

/* SSE3 */

/* HADDPS, HADDPD, HSUBPS, HSUBPD */
template <typename T> bool horizontal(T *d,const T *s,const unsigned lanes,const bool sub) {
	const Mode md = mode_now();
	unsigned pre = 0,post = 0;
	T res[4],a[4],b[4];

	for (unsigned k=0;k < lanes;k++) {
		const T *from = k < lanes / 2u ? d : s;
		const unsigned i = (k % (lanes / 2u)) * 2u;
		a[k] = from[i];
		b[k] = from[i + 1u];
	}
	if (h_cpu && h_arith(sub ? (unsigned)SSEFP_SUB : (unsigned)SSEFP_ADD,a,b,lanes,0)) {
		memcpy(d,a,lanes * sizeof(T));
		return false;
	}
	for (unsigned k=0;k < lanes;k++) res[k] = f_add(md,a[k],b[k],sub,pre,post);
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

/* ADDSUBPS, ADDSUBPD: subtracts in the even lanes */
template <typename T> bool addsub(T *d,const T *s,const unsigned lanes) {
	if (h_cpu && h_addsub(d,s,lanes)) return false;

	const Mode md = mode_now();
	unsigned pre = 0,post = 0;
	T res[4];

	for (unsigned k=0;k < lanes;k++) res[k] = f_add(md,d[k],s[k],(k & 1u) == 0,pre,post);
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

/* SSE4.1 */

/* ROUNDPS and the like. imm: bits 0 and 1 the rounding, bit 2: the one of the MXCSR, bit 3: no PE. Denormals do not set DE */
template <typename T> bool round_int(T *d,const T *s,const unsigned lanes,const unsigned imm) {
	if (h_cpu && h_round(d,s,lanes,imm)) return false;

	Mode md = mode_now();
	unsigned pre = 0,post = 0;
	T res[4];

	if (!(imm & 4u)) md.rc = imm & 3u;
	for (unsigned k=0;k < lanes;k++) {
		const T a = s[k];
		const unsigned sg = SGN(a);
		int e;
		T m;

		res[k] = a;
		if (f_isnan(a)) {
			if (f_issnan(a)) pre |= F_IE;
			res[k] = a | c_quiet<T>();
			continue;
		}
		if (f_isinf(a) || f_iszero(a)) continue;
		f_unp(a,e,m);
		if (e >= 0) continue; /* it has no fraction */
		bool inx;
		const uint64_t q = rnd(md,(uint64_t)m,(unsigned)(-e) > 64u ? 64u : (unsigned)(-e),sg,inx);
		if (inx && !(imm & 8u)) post |= F_PE;
		unsigned exact = 0;
		res[k] = rpack<T>(md,sg,0,q,exact);
	}
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

/* DPPS, DPPD: the products, then their sums. Each step has its exceptions */
template <typename T> bool dot(T *d,const T *s,const unsigned lanes,const unsigned imm) {
	if (h_cpu && h_dot(d,s,imm)) return false;

	const Mode md = mode_now();
	unsigned pre = 0,post = 0;
	T v[4];

	for (unsigned k=0;k < lanes;k++) v[k] = ((imm >> (4u + k)) & 1u) ? f_mul(md,d[k],s[k],pre,post) : (T)0;
	if (resolve(pre,post)) return true;
	for (unsigned n=lanes / 2u;n != 0;n /= 2u) {
		pre = post = 0;
		for (unsigned k=0;k < n;k++) v[k] = f_add(md,v[k * 2u],v[k * 2u + 1u],false,pre,post);
		if (resolve(pre,post)) return true;
	}
	for (unsigned k=0;k < lanes;k++) d[k] = ((imm >> k) & 1u) ? v[0] : (T)0;
	return false;
}

/* a NaN keeps the upper bits of its payload */
inline void nan_cvt(uint64_t &d,uint32_t s) { d = ((uint64_t)SGN(s) << 63u) | c_inf<uint64_t>() | c_quiet<uint64_t>() | ((uint64_t)MANF(s) << 29u); }
inline void nan_cvt(uint32_t &d,uint64_t s) { d = ((uint32_t)SGN(s) << 31u) | c_inf<uint32_t>() | c_quiet<uint32_t>() | (uint32_t)(MANF(s) >> 29u); }

/* float to double and double to float */
template <typename D,typename S> bool convert(D *d,const S *s,unsigned lanes) {
	if (h_cpu && h_convert(d,s,lanes)) return false;

	const Mode md = mode_now();
	unsigned pre = 0,post = 0;
	D res[2];

	for (unsigned k=0;k < lanes;k++) {
		const S a = s[k];
		const D sg = (D)SGN(a) << FT<D>::SB;

		if (f_isnan(a)) {
			if (f_issnan(a)) pre |= F_IE;
			nan_cvt(res[k],a);
		}
		else if (f_isinf(a)) res[k] = sg | c_inf<D>();
		else if (f_iszero(a)) res[k] = sg;
		else {
			int e;
			S m;
			if (f_isden(a)) pre |= F_DE;
			f_unp(a,e,m);
			res[k] = rpack<D>(md,SGN(a),e,(uint64_t)m,post);
		}
	}
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

}

bool SSEFP_Arith(unsigned op,uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm) { return arith(op,d,s,lanes,imm); }
bool SSEFP_Arith(unsigned op,uint64_t *d,const uint64_t *s,unsigned lanes,unsigned imm) { return arith(op,d,s,lanes,imm); }

bool SSEFP_Comis(uint32_t a,uint32_t b,bool quiet,uint32_t *zpc) { return comis(a,b,quiet,zpc); }
bool SSEFP_Comis(uint64_t a,uint64_t b,bool quiet,uint32_t *zpc) { return comis(a,b,quiet,zpc); }

bool SSEFP_FromInt(uint32_t *d,const uint32_t *s,unsigned lanes) { return from_int(d,s,lanes); }
bool SSEFP_FromInt(uint64_t *d,const uint32_t *s,unsigned lanes) { return from_int(d,s,lanes); }

bool SSEFP_ToInt(uint32_t *d,const uint32_t *s,unsigned lanes,bool trunc) { return to_int(d,s,lanes,trunc); }
bool SSEFP_ToInt(uint32_t *d,const uint64_t *s,unsigned lanes,bool trunc) { return to_int(d,s,lanes,trunc); }

bool SSEFP_FromInt64(uint32_t *d,uint64_t s) { return from_int64(d,s); }
bool SSEFP_FromInt64(uint64_t *d,uint64_t s) { return from_int64(d,s); }

bool SSEFP_ToInt64(uint64_t &d,uint32_t s,bool trunc) { return to_int64(d,s,trunc); }
bool SSEFP_ToInt64(uint64_t &d,uint64_t s,bool trunc) { return to_int64(d,s,trunc); }

bool SSEFP_Convert(uint64_t *d,const uint32_t *s,unsigned lanes) { return convert(d,s,lanes); }
bool SSEFP_Convert(uint32_t *d,const uint64_t *s,unsigned lanes) { return convert(d,s,lanes); }

bool SSEFP_Horizontal(uint32_t *d,const uint32_t *s,bool sub) { return horizontal(d,s,4,sub); }
bool SSEFP_Horizontal(uint64_t *d,const uint64_t *s,bool sub) { return horizontal(d,s,2,sub); }

bool SSEFP_AddSub(uint32_t *d,const uint32_t *s) { return addsub(d,s,4); }
bool SSEFP_AddSub(uint64_t *d,const uint64_t *s) { return addsub(d,s,2); }

bool SSEFP_Round(uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm) { return round_int(d,s,lanes,imm); }
bool SSEFP_Round(uint64_t *d,const uint64_t *s,unsigned lanes,unsigned imm) { return round_int(d,s,lanes,imm); }

bool SSEFP_Dot(uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm) { return dot(d,s,lanes,imm); }
bool SSEFP_Dot(uint64_t *d,const uint64_t *s,unsigned lanes,unsigned imm) { return dot(d,s,lanes,imm); }
