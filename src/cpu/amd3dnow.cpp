/*
 *  Copyright (C) 2026  The DOSBox-X Team
 *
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

/* AMD's 3DNow! instructions (0F 0F ModR/M suffix) of the AMD K6-2, after the 3DNow! Technology Manual (AMD publication
 * 21928).
 *
 * The numbers have the format of a single precision float, but there are no denormals, infinities and NaNs: an exponent of 0
 * is zero, a result that is too small becomes zero, one that is too large becomes the largest number, both with their sign.
 * The K6-2 rounds to nearest. There are no exceptions and no flags. An operand with the exponent FFh gives an undefined
 * result on the CPU, here it counts as the number that its bits would be if there were such an exponent.
 *
 * All of it is computed with integers, so that neither the host's rounding mode nor its FPU matters. */

#include <utility>

#include "dosbox.h"
#include "cpu.h"

/* mantissa * 2^exp, not normalized */
struct Num {
	uint64_t	m;
	int		exp;
	bool		sign;
};

static Num unpack(const uint32_t f) {
	const int e = (int)((f >> 23u) & 0xFFu);
	Num n;
	n.sign = (f >> 31u) != 0;
	n.m = e != 0 ? (0x800000u | (f & 0x7FFFFFu)) : 0;
	n.exp = e - 127 - 23;
	return n;
}

static unsigned int top_bit(uint64_t m) {
	unsigned int n = 0;
	for (unsigned int s=32;s != 0;s >>= 1u) if (m >> s) { m >>= s; n += s; }
	return n;
}

/* the lowest bit of the mantissa may stand for more bits below it (sticky), if it has more than 25 bits */
static uint32_t pack(Num n,const bool truncate=false) {
	const uint32_t sign = n.sign ? 0x80000000u : 0;
	if (n.m == 0) return sign;

	const int top = (int)top_bit(n.m);
	int e = n.exp + top;
	uint32_t m;
	if (top <= 23) m = (uint32_t)(n.m << (23 - top));
	else {
		const unsigned int s = (unsigned int)(top - 23);
		m = (uint32_t)(n.m >> s);
		const uint64_t rest = n.m & (((uint64_t)1u << s) - 1u),half = (uint64_t)1u << (s - 1u);
		if (!truncate && (rest > half || (rest == half && (m & 1u)))) {
			if (++m == 0x1000000u) { m >>= 1u; e++; }
		}
	}
	if (e > 127) return sign | 0x7F7FFFFFu;
	if (e < -126) return sign;
	return sign | ((uint32_t)(e + 127) << 23u) | (m & 0x7FFFFFu);
}

static uint32_t add(const uint32_t fa,const uint32_t fb) {
	Num a = unpack(fa),b = unpack(fb);

	if (a.m == 0 && b.m == 0) return fa & fb & 0x80000000u;
	if (a.m == 0) return pack(b);
	if (b.m == 0) return pack(a);
	if (a.exp < b.exp) std::swap(a,b);
	/* 38 bits below the larger one's last: enough to round, the rest is sticky */
	const unsigned int d = (unsigned int)(a.exp - b.exp);
	a.m <<= 38u; a.exp -= 38;
	b.m <<= 38u;
	b.m = d < 64u ? (b.m >> d) | ((b.m & (((uint64_t)1u << d) - 1u)) != 0 ? 1u : 0u) : 1u;
	if (a.sign == b.sign) a.m += b.m;
	else if (a.m >= b.m) a.m -= b.m;
	else { a.m = b.m - a.m; a.sign = b.sign; }
	if (a.m == 0) a.sign = false;
	return pack(a);
}

static inline uint32_t negate(const uint32_t f) {
	return f ^ 0x80000000u;
}

static Num product(const uint32_t fa,const uint32_t fb) {
	const Num a = unpack(fa),b = unpack(fb);
	Num r;
	r.m = a.m * b.m;
	r.exp = a.exp + b.exp;
	r.sign = a.sign != b.sign;
	return r;
}

/* for comparing: zeros are equal */
static int32_t order(const uint32_t f) {
	if ((f & 0x7F800000u) == 0) return 0;
	return (f >> 31u) ? -(int32_t)(f & 0x7FFFFFFFu) : (int32_t)f;
}

static uint32_t larger(const uint32_t a,const uint32_t b,const bool smaller) {
	const int32_t oa = order(a),ob = order(b);
	const uint32_t r = (smaller ? oa < ob : oa > ob) ? a : b;
	return order(r) == 0 ? 0 : r; /* never -0 */
}

static uint32_t to_int(const uint32_t f) {
	const Num n = unpack(f);
	if (n.m == 0 || n.exp < -23) return 0;
	if (n.exp >= 8) return n.sign ? 0x80000000u : 0x7FFFFFFFu;
	const uint32_t v = (uint32_t)(n.exp >= 0 ? n.m << (unsigned int)n.exp : n.m >> (unsigned int)-n.exp);
	return n.sign ? 0u - v : v;
}

static uint32_t from_int(const uint32_t v) {
	Num n;
	n.sign = (v >> 31u) != 0;
	n.m = n.sign ? (uint32_t)(0u - v) : v;
	n.exp = 0;
	return pack(n,true);
}

/* The estimates come from tables of the CPU, whose contents are not documented. They are good to 14 (PFRCP) and 15 bits
 * (PFRSQRT): here it is the right value, rounded to so many bits after the leading one. */
static uint32_t estimate(uint64_t m,const int exp,const bool sign,const unsigned int bits) {
	const unsigned int s = top_bit(m) - bits;
	Num n;
	m = (m + ((uint64_t)1u << (s - 1u))) >> s;
	n.m = m; n.exp = exp + (int)s; n.sign = sign;
	return pack(n);
}

static uint32_t reciprocal(const uint32_t f) {
	const Num n = unpack(f);
	if (n.m == 0) return (f & 0x80000000u) | 0x7F7FFFFFu;
	return estimate(((uint64_t)1u << 62u) / n.m,-62 - n.exp,n.sign,14);
}

static uint32_t reciprocal_root(const uint32_t f) {
	Num n = unpack(f);
	if (n.m == 0) return (f & 0x80000000u) | 0x7F7FFFFFu;
	/* 1/sqrt(m * 2^e), e even: sqrt(2^86 / m) * 2^(-43 - e/2) */
	if (n.exp & 1) { n.m <<= 1u; n.exp--; }
	const uint64_t q = (((uint64_t)1u << 62u) / n.m) << 24u;
	uint64_t root = 0;
	for (uint64_t b=(uint64_t)1u << 31u;b != 0;b >>= 1u) if ((root | b) * (root | b) <= q) root |= b;
	return estimate(root,-43 - n.exp / 2,n.sign,15);
}

/* The steps of the Newton-Raphson iteration: the product p of two numbers whose result is near 1, rounded to 32 bits, then
 * 2 - p (PFRCPIT1) or (3 - p) / 2 (PFRSQIT1). The subtraction is a one's complement. The 32 bits after it are 1, then eight
 * equal bits, then 23 more, and the eight are left out in the result; PFRCPIT2 puts them in again.
 * For products not between 0.5 and 2, for which AMD does not define the result, it is 1, so that PFRCPIT2 gives back the
 * estimate: that keeps the largest number as the reciprocal of 0. */
static uint32_t iterate(const uint32_t fa,const uint32_t fb,const bool root) {
	const Num n = product(fa,fb);
	const uint32_t one = 0x3F800000u;

	if (n.m == 0) return one;
	const int top = (int)top_bit(n.m);
	if (n.exp + top != 0 && n.exp + top != -1) return one;

	uint64_t p = (top >= 32) ? (n.m + ((uint64_t)1u << (unsigned int)(top - 32))) >> (unsigned int)(top - 31) : n.m << (unsigned int)(31 - top);
	int half = n.exp + top; /* p is in units of 2^-31, or 2^-32 if this is -1 */
	if (p >> 32u) { p >>= 1u; half++; }
	if (half > 0) return one;

	uint64_t v = half ? 0x1FFFFFFFFull - p : 0xFFFFFFFFull - p; /* 2 - p */
	if (root) v += half ? 0x100000000ull : 0x80000000ull;
	if (v == 0) return one;
	const int t = (int)top_bit(v);
	const uint32_t sig = (uint32_t)(t >= 31 ? v >> (unsigned int)(t - 31) : v << (unsigned int)(31 - t));
	const int e = t - 31 + half - (root ? 1 : 0);
	return (n.sign ? 0x80000000u : 0) | ((uint32_t)(e + 127) << 23u) | (sig & 0x7FFFFFu);
}

static uint32_t iterate2(const uint32_t fa,const uint32_t fb) {
	Num a = unpack(fa);
	const Num b = unpack(fb);

	if (a.m == 0 || b.m == 0) return (fa ^ fb) & 0x80000000u;
	a.m = 0x80000000u | ((fa & 0x400000u) ? 0x7F800000u : 0) | (fa & 0x7FFFFFu);
	a.m *= b.m;
	a.exp += b.exp - 8;
	a.sign = a.sign != b.sign;
	return pack(a);
}

bool AMD3DNow_Valid(const uint8_t suffix) {
	switch (suffix) {
		case 0x0D: case 0x1D: case 0x90: case 0x94: case 0x96: case 0x97: case 0x9A: case 0x9E:
		case 0xA0: case 0xA4: case 0xA6: case 0xA7: case 0xAA: case 0xAE:
		case 0xB0: case 0xB4: case 0xB6: case 0xB7: case 0xBF:
			return true;
		case 0x0C: case 0x1C: case 0x8A: case 0x8E: case 0xBB: /* came with the Athlon */
			return CPU_IsOpteron();
		default:
			return false;
	}
}

uint32_t AMD3DNow_Count = 0;

/* d: both, the destination and first source */
void AMD3DNow(const uint8_t suffix,uint64_t &d,const uint64_t src) {
	const uint32_t a[2] = { (uint32_t)d,(uint32_t)(d >> 32u) };
	const uint32_t b[2] = { (uint32_t)src,(uint32_t)(src >> 32u) };
	uint32_t r[2];

	AMD3DNow_Count++;
#define EACH(x) for (unsigned int i=0;i < 2;i++) r[i] = (x)
	switch (suffix) {
		case 0x0C: EACH(from_int((uint32_t)(int32_t)(int16_t)b[i])); break;		/* PI2FW */
		case 0x1C:									/* PF2IW */
			for (unsigned int i=0;i < 2;i++) {
				const int32_t v = (int32_t)to_int(b[i]);
				r[i] = v > 0x7FFF ? 0x7FFFu : v < -0x8000 ? 0xFFFF8000u : (uint32_t)v;
			}
			break;
		case 0x8A: r[0] = add(a[0],negate(a[1])); r[1] = add(b[0],negate(b[1])); break;	/* PFNACC */
		case 0x8E: r[0] = add(a[0],negate(a[1])); r[1] = add(b[0],b[1]); break;		/* PFPNACC */
		case 0xBB: r[0] = b[1]; r[1] = b[0]; break;					/* PSWAPD */
		case 0x0D: EACH(from_int(b[i])); break;						/* PI2FD */
		case 0x1D: EACH(to_int(b[i])); break;						/* PF2ID */
		case 0x90: EACH(order(a[i]) >= order(b[i]) ? 0xFFFFFFFFu : 0); break;		/* PFCMPGE */
		case 0x94: EACH(larger(a[i],b[i],true)); break;					/* PFMIN */
		case 0x96: r[0] = r[1] = reciprocal(b[0]); break;				/* PFRCP */
		case 0x97: r[0] = r[1] = reciprocal_root(b[0]); break;				/* PFRSQRT */
		case 0x9A: EACH(add(a[i],negate(b[i]))); break;					/* PFSUB */
		case 0x9E: EACH(add(a[i],b[i])); break;						/* PFADD */
		case 0xA0: EACH(order(a[i]) > order(b[i]) ? 0xFFFFFFFFu : 0); break;		/* PFCMPGT */
		case 0xA4: EACH(larger(a[i],b[i],false)); break;				/* PFMAX */
		case 0xA6: EACH(iterate(a[i],b[i],false)); break;				/* PFRCPIT1 */
		case 0xA7: EACH(iterate(a[i],b[i],true)); break;				/* PFRSQIT1 */
		case 0xAA: EACH(add(b[i],negate(a[i]))); break;					/* PFSUBR */
		case 0xAE: r[0] = add(a[0],a[1]); r[1] = add(b[0],b[1]); break;			/* PFACC */
		case 0xB0: EACH(order(a[i]) == order(b[i]) ? 0xFFFFFFFFu : 0); break;		/* PFCMPEQ */
		case 0xB4: EACH(pack(product(a[i],b[i]))); break;				/* PFMUL */
		case 0xB6: EACH(iterate2(a[i],b[i])); break;					/* PFRCPIT2 */
		case 0xB7:									/* PMULHRW */
			for (unsigned int i=0;i < 2;i++) {
				const uint32_t lo = (uint32_t)((int32_t)(int16_t)a[i] * (int32_t)(int16_t)b[i]) + 0x8000u;
				const uint32_t hi = (uint32_t)((int32_t)(int16_t)(a[i] >> 16u) * (int32_t)(int16_t)(b[i] >> 16u)) + 0x8000u;
				r[i] = (hi & 0xFFFF0000u) | (lo >> 16u);
			}
			break;
		case 0xBF:									/* PAVGUSB */
			/* (x + y + 1) >> 1 = (x | y) - ((x ^ y) >> 1) */
			EACH((a[i] | b[i]) - (((a[i] ^ b[i]) & 0xFEFEFEFEu) >> 1u));
			break;
		default:
			return;
	}
#undef EACH
	d = ((uint64_t)r[1] << 32u) | r[0];
}
