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

/* SSE single precision arithmetic in software, see sse_fp.h.
 *
 * Rules (all checked on a Pentium III):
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
 *   result is the Pentium III table value (see f_rcp). */

#include "dosbox.h"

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

namespace {

struct Mode {
	unsigned	rc;		/* rounding control 0-3: nearest, down, up, toward zero */
	bool		ftz;
	bool		um;		/* underflow masked */
	bool		om;		/* overflow masked */
};

inline unsigned SGN(uint32_t x) { return (unsigned)(x >> 31u); }
inline unsigned EXPF(uint32_t x) { return (unsigned)(x >> 23u) & 0xFFu; }
inline uint32_t MANF(uint32_t x) { return x & 0x7FFFFFu; }

inline bool f_isnan(uint32_t x) { return EXPF(x) == 0xFFu && MANF(x) != 0; }
inline bool f_issnan(uint32_t x) { return f_isnan(x) && !(x & 0x400000u); }
inline bool f_isinf(uint32_t x) { return (x & 0x7FFFFFFFu) == 0x7F800000u; }
inline bool f_iszero(uint32_t x) { return (x & 0x7FFFFFFFu) == 0; }
inline bool f_isden(uint32_t x) { return EXPF(x) == 0 && MANF(x) != 0; }

/* value = m * 2^e, m < 2^24 */
inline void f_unp(uint32_t x,int &e,uint32_t &m) {
	if (EXPF(x)) {
		m = MANF(x) | 0x800000u;
		e = (int)EXPF(x) - 150;
	}
	else {
		m = MANF(x);
		e = -149;
	}
}

inline void f_norm(int &e,uint32_t &m) {
	while (!(m & 0x800000u)) { m <<= 1u; e--; }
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
uint32_t rpack(const Mode &md,unsigned sign,int e,uint64_t m,unsigned &post) {
	const uint32_t s = (uint32_t)sign << 31u;
	uint64_t q;
	bool inx;

	if (m == 0) return s;
	while (!(m & 0x4000000000000000ull)) {
		if (!(m & 0x7FFF800000000000ull)) { m <<= 16u; e -= 16; }
		else { m <<= 1u; e--; }
	}
	/* value = (m / 2^62) * 2^(e+62) */
	long E = (long)e + 62l + 127l;
	bool tiny = false;
	if (E < 1) {
		tiny = true;
		if (E == 0) {
			/* tininess after rounding: round to 24 bits with an unbounded exponent */
			q = rnd(md,m,39,sign,inx);
			if (q >= 0x1000000ull) tiny = false;
		}
	}
	if (tiny) {
		if (md.ftz && md.um) {
			post |= F_UE | F_PE;
			return s;
		}
		if (!md.um) {
			rnd(md,m,39,sign,inx);
			post |= F_UE | (inx ? F_PE : 0u);
			return s;
		}
		const long sh = 39l + 1l - E;
		q = rnd(md,m,sh > 64l ? 64u : (unsigned)sh,sign,inx);
		if (inx) post |= F_UE | F_PE;
		return s | (uint32_t)q;		/* q = 800000h is the smallest normal */
	}
	q = rnd(md,m,39,sign,inx);
	if (q >= 0x1000000ull) { q >>= 1u; E++; }
	if (inx) post |= F_PE;
	if (E >= 255l) {
		post |= F_OE | (md.om ? F_PE : 0u);
		if (md.rc == 3 || (md.rc == 1 && !sign) || (md.rc == 2 && sign)) return s | 0x7F7FFFFFu;
		return s | 0x7F800000u;
	}
	return s | ((uint32_t)E << 23u) | ((uint32_t)q & 0x7FFFFFu);
}

uint32_t nan2(uint32_t a,uint32_t b,unsigned &pre) {
	if (f_issnan(a) || f_issnan(b)) pre |= F_IE;
	if (f_isnan(a)) return a | 0x400000u;
	return b | 0x400000u;
}

uint32_t f_add(const Mode &md,uint32_t a,uint32_t b,bool sub,unsigned &pre,unsigned &post) {
	if (f_isnan(a) || f_isnan(b)) return nan2(a,b,pre);
	if (sub) b ^= 0x80000000u;
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	unsigned sa = SGN(a),sb = SGN(b);
	if (f_isinf(a) && f_isinf(b) && sa != sb) { pre |= F_IE; return QNAN_DEF; }
	if (f_isinf(a)) return a;
	if (f_isinf(b)) return b;
	if (f_iszero(a) && f_iszero(b)) {
		if (sa == sb) return a;
		return md.rc == 1 ? 0x80000000u : 0;
	}
	int ea,eb;
	uint32_t ma,mb;
	f_unp(a,ea,ma); f_unp(b,eb,mb);
	if (ea < eb || (ea == eb && ma < mb)) {
		std::swap(ma,mb); std::swap(ea,eb); std::swap(sa,sb);
	}
	const uint64_t A = (uint64_t)ma << 38u;
	uint64_t B = (uint64_t)mb << 38u;
	const int d = ea - eb;
	if (d >= 63) B = B ? 1 : 0;
	else if (d > 0) B = (B >> d) | ((B & ((uint64_t(1) << d) - 1u)) ? 1 : 0);
	const uint64_t S = (sa == sb) ? A + B : A - B;
	if (S == 0) return md.rc == 1 ? 0x80000000u : 0;
	return rpack(md,sa,ea - 38,S,post);
}

uint32_t f_mul(const Mode &md,uint32_t a,uint32_t b,unsigned &pre,unsigned &post) {
	if (f_isnan(a) || f_isnan(b)) return nan2(a,b,pre);
	const unsigned s = SGN(a) ^ SGN(b);
	if ((f_isinf(a) && f_iszero(b)) || (f_iszero(a) && f_isinf(b))) { pre |= F_IE; return QNAN_DEF; }
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	if (f_isinf(a) || f_isinf(b)) return ((uint32_t)s << 31u) | 0x7F800000u;
	if (f_iszero(a) || f_iszero(b)) return (uint32_t)s << 31u;
	int ea,eb;
	uint32_t ma,mb;
	f_unp(a,ea,ma); f_unp(b,eb,mb);
	return rpack(md,s,ea + eb,(uint64_t)ma * (uint64_t)mb,post);
}

uint32_t f_div(const Mode &md,uint32_t a,uint32_t b,unsigned &pre,unsigned &post) {
	if (f_isnan(a) || f_isnan(b)) return nan2(a,b,pre);
	const unsigned s = SGN(a) ^ SGN(b);
	if ((f_isinf(a) && f_isinf(b)) || (f_iszero(a) && f_iszero(b))) { pre |= F_IE; return QNAN_DEF; }
	if (f_iszero(b) && !f_isinf(a)) { pre |= F_ZE; return ((uint32_t)s << 31u) | 0x7F800000u; }	/* no DE for a denormal dividend */
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	if (f_isinf(a)) return ((uint32_t)s << 31u) | 0x7F800000u;
	if (f_isinf(b)) return (uint32_t)s << 31u;
	if (f_iszero(a)) return (uint32_t)s << 31u;
	int ea,eb;
	uint32_t ma,mb;
	f_unp(a,ea,ma); f_unp(b,eb,mb);
	f_norm(ea,ma); f_norm(eb,mb);
	const uint64_t q = ((uint64_t)ma << 39u) / (uint64_t)mb;
	const uint64_t r = ((uint64_t)ma << 39u) % (uint64_t)mb;
	return rpack(md,s,ea - 40 - eb,(q << 1u) | (r ? 1u : 0u),post);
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

uint32_t f_sqrt(const Mode &md,uint32_t a,unsigned &pre,unsigned &post) {
	if (f_isnan(a)) { if (f_issnan(a)) pre |= F_IE; return a | 0x400000u; }
	if (f_iszero(a)) return a;
	if (SGN(a)) { pre |= F_IE; return QNAN_DEF; }
	if (f_isinf(a)) return a;
	if (f_isden(a)) pre |= F_DE;
	int e;
	uint32_t m;
	bool ex;
	f_unp(a,e,m);
	f_norm(e,m);
	if (e & 1) { m <<= 1u; e--; }
	const uint32_t r = isqrt64((uint64_t)m << 38u,ex);
	e -= 38;
	return rpack(md,0,e / 2 - 1,((uint64_t)r << 1u) | (ex ? 0u : 1u),post);
}

/* 0 lt, 1 eq, 2 gt, 3 unordered */
unsigned f_cmp(uint32_t a,uint32_t b) {
	if (f_isnan(a) || f_isnan(b)) return 3;
	if (f_iszero(a) && f_iszero(b)) return 1;
	const int64_t ia = SGN(a) ? -(int64_t)(a & 0x7FFFFFFFu) : (int64_t)a;
	const int64_t ib = SGN(b) ? -(int64_t)(b & 0x7FFFFFFFu) : (int64_t)b;
	return ia < ib ? 0 : (ia == ib ? 1 : 2);
}

uint32_t f_minmax(uint32_t a,uint32_t b,bool max,unsigned &pre) {
	if (f_isnan(a) || f_isnan(b)) { pre |= F_IE; return b; }
	if (f_isden(a) || f_isden(b)) pre |= F_DE;
	const unsigned c = f_cmp(a,b);
	if (max) return c == 2 ? a : b;
	return c == 0 ? a : b;
}

uint32_t f_cmpp(uint32_t a,uint32_t b,unsigned pred,unsigned &pre) {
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
	return t ? 0xFFFFFFFFu : 0;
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
		const unsigned n = 2049u + 2u * (m >> 13u);
		const int ue = e - 127;
		uint64_t a;
		if (ue & 1) { a = (uint64_t)1u << 36u; er = 127 - (ue - 1) / 2 - 1; }
		else { a = (uint64_t)1u << 37u; er = 127 - ue / 2 - 1; }
		q = (isqrt64((a * 4u) / n) + 1u) >> 1u;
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

}

bool SSEFP_Arith(unsigned op,uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm) {
	const Mode md = mode_now();
	unsigned pre = 0,post = 0;
	uint32_t res[4];

	for (unsigned k=0;k < lanes;k++) {
		const uint32_t a = d[k],b = s[k];
		switch (op) {
			case SSEFP_ADD:		res[k] = f_add(md,a,b,false,pre,post); break;
			case SSEFP_SUB:		res[k] = f_add(md,a,b,true,pre,post); break;
			case SSEFP_MUL:		res[k] = f_mul(md,a,b,pre,post); break;
			case SSEFP_DIV:		res[k] = f_div(md,a,b,pre,post); break;
			case SSEFP_MIN:		res[k] = f_minmax(a,b,false,pre); break;
			case SSEFP_MAX:		res[k] = f_minmax(a,b,true,pre); break;
			case SSEFP_SQRT:	res[k] = f_sqrt(md,b,pre,post); break;
			case SSEFP_CMP:		res[k] = f_cmpp(a,b,imm,pre); break;
			case SSEFP_RCP:		res[k] = f_rcp(b,false); break;
			case SSEFP_RSQRT:	res[k] = f_rcp(b,true); break;
			default:		res[k] = a; break;
		}
	}
	if (resolve(pre,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

bool SSEFP_Comiss(uint32_t a,uint32_t b,bool quiet,uint32_t *zpc) {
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

bool SSEFP_FromInt(uint32_t *d,const uint32_t *s,unsigned lanes) {
	const Mode md = mode_now();
	unsigned post = 0;
	uint32_t res[2];

	for (unsigned k=0;k < lanes;k++) {
		const int32_t v = (int32_t)s[k];
		if (v == 0) res[k] = 0;
		else if (v < 0) res[k] = rpack(md,1,0,(uint64_t)(0u - (uint32_t)v),post);
		else res[k] = rpack(md,0,0,(uint64_t)v,post);
	}
	if (resolve(0,post)) return true;
	for (unsigned k=0;k < lanes;k++) d[k] = res[k];
	return false;
}

bool SSEFP_ToInt(uint32_t *d,const uint32_t *s,unsigned lanes,bool trunc) {
	Mode md = mode_now();
	unsigned pre = 0,post = 0;
	uint32_t res[2];

	if (trunc) md.rc = 3;
	for (unsigned k=0;k < lanes;k++) {
		const uint32_t a = s[k];
		const unsigned sg = SGN(a);
		int e;
		uint32_t m;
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
