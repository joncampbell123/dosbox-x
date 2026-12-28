/*
 *  Copyright (C) 2026  The DOSBox-X Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

/* MMX and SSE instructions as NEON instructions (Advanced SIMD, part of every ARMv8 CPU in 64-bit mode that runs a
 * common operating system). Moves, logic, shuffles and integer arithmetic have no exception flags, the result is the
 * same bit for bit. Floating point arithmetic is done with ordinary numbers only, see media_neon_arith. Included by
 * decoder.h.
 *
 * The inline code does the common case. Whatever it can't decide (CR0.EM, CR0.TS, CR4.OSFXSR, an x87 exception that
 * is pending, x87 registers that are not in MMX state, a misaligned operand, a segment limit, a page without a direct
 * pointer) branches to the call of CPU_MediaInsn that follows, which does the whole instruction and raises the
 * exceptions. Nothing is changed before the last of these branches.
 *
 * v0: the register of ModR/M.reg, v1: the r/m operand, v2 to v7 and v16 to v31: free. */

#define NEON3(op,d,n,m)		((uint32_t)(op) | (uint32_t)(d) | ((uint32_t)(n) << 5) | ((uint32_t)(m) << 16))
// ins vd.t[i], vn.t[j], lg: 0 bytes, 1 words, 2 dwords, 3 qwords
#define NEON_INS(lg,d,i,n,j)	(0x6e000400u | (uint32_t)(d) | ((uint32_t)(n) << 5) | ((((uint32_t)(i) * 2u + 1u) << (lg)) << 16) | (((uint32_t)(j) << (lg)) << 11))
// dup vd.t, vn.t[j] (128 bits)
#define NEON_DUP(lg,d,n,j)	(0x4e000400u | (uint32_t)(d) | ((uint32_t)(n) << 5) | ((((uint32_t)(j) * 2u + 1u) << (lg)) << 16))
#define NEON_MOV(d,n)		NEON3(0x4ea01c00,d,n,n)		// mov vd.16b, vn.16b
#define NEON_ZERO(d)		(0x6f00e400u | (uint32_t)(d))	// movi vd.2d, #0

struct MediaNeon {
	uint32_t code[64];
	unsigned int count = 0;
	bool load_g = false;		// v0 is needed
	unsigned int result = 0;	// the vector register with the result
	unsigned int size = 0;		// of the memory operand in bytes
	bool align = false;		// it has to be aligned to 16 bytes
	bool store = false;		// memory or a general register is the destination
	bool swap = false;		// ModR/M.rm is the destination, ModR/M.reg the source
	bool general = false;		// the r/m operand is a general register if not memory
	bool to_e = false;		// shifts by an immediate: ModR/M.rm is source and destination
	bool high = false;		// store: the upper quadword
	bool keep_exponent = false;	// MMX: don't write bits 64-79 of the x87 register
	bool scalar = false;		// only the lowest element (size bytes) of the registers is read and written
	enum { EXACT, NEAREST, TRUNCATE } rounds = EXACT;	// the result can be inexact: check MXCSR. TRUNCATE: whatever it says about rounding
	bool narrow = false;		// load only size bytes if the r/m operand is a register, the rest is zero
	unsigned int out = 0;		// bytes of the result to write, 0: as many as are read
	enum { VECTOR, TO_INT, TO_FLAGS } dest = VECTOR;	// TO_INT: convert v1 to a general register, TO_FLAGS: compare v0 with v1
	bool dbl = false;		// for these two
	bool mmx_source = false;	// SSE instructions with an MMX register: the r/m operand is one if not memory
	bool mmx_dest = false;		// ModR/M.reg is one
	unsigned int bad = 0;		// a vector register that has to be zero (its lowest element if scalar), 0: none

	void add(const uint32_t op) {
		if (count >= sizeof(code)/sizeof(code[0])) E_Exit("dynrec: SSE instruction too long");
		code[count++] = op;
	}
	// two operands: result in v0
	void op(const uint32_t o,const unsigned int n=0,const unsigned int m=1) { load_g = true; add(NEON3(o,0,n,m)); }
	// only the r/m operand
	void move(void) { result = 1; }
};

// a shuffle of 4 words or dwords from v1 to v2, elements 4-7 of the source with base 4
static void media_neon_shuffle(MediaNeon &p,const unsigned int lg,const uint8_t imm) {
	p.result = 2;
	p.add(NEON_DUP(lg,2,1,imm & 3u));
	for (unsigned int k=1;k < 4;k++) {
		const unsigned int from = (imm >> (2u*k)) & 3u;
		if (from != (imm & 3u)) p.add(NEON_INS(lg,2,k,1,from));
	}
}

/* The integer instructions with two operands that are one NEON instruction, for 128 bits. With the MMX registers the
 * lower half of the result is used, those for which that is not right are in media_neon_plan. 0: another one */
static uint32_t media_neon_integer(const uint8_t op) {
	switch (op) {
		case 0x60: return 0x4e003800;	// PUNPCKLBW: zip1 .16b
		case 0x61: return 0x4e403800;	// PUNPCKLWD: zip1 .8h
		case 0x62: return 0x4e803800;	// PUNPCKLDQ: zip1 .4s
		case 0x64: return 0x4e203400;	// PCMPGTB: cmgt .16b
		case 0x65: return 0x4e603400;	// PCMPGTW
		case 0x66: return 0x4ea03400;	// PCMPGTD
		case 0x74: return 0x6e208c00;	// PCMPEQB: cmeq .16b
		case 0x75: return 0x6e608c00;	// PCMPEQW
		case 0x76: return 0x6ea08c00;	// PCMPEQD
		case 0xD5: return 0x4e609c00;	// PMULLW: mul .8h
		case 0xD8: return 0x6e202c00;	// PSUBUSB: uqsub .16b
		case 0xD9: return 0x6e602c00;	// PSUBUSW
		case 0xDA: return 0x6e206c00;	// PMINUB: umin .16b
		case 0xDB: return 0x4e201c00;	// PAND: and .16b
		case 0xDC: return 0x6e200c00;	// PADDUSB: uqadd .16b
		case 0xDD: return 0x6e600c00;	// PADDUSW
		case 0xDE: return 0x6e206400;	// PMAXUB: umax .16b
		case 0xE0: return 0x6e201400;	// PAVGB: urhadd .16b
		case 0xE3: return 0x6e601400;	// PAVGW
		case 0xE8: return 0x4e202c00;	// PSUBSB: sqsub .16b
		case 0xE9: return 0x4e602c00;	// PSUBSW
		case 0xEA: return 0x4e606c00;	// PMINSW: smin .8h
		case 0xEB: return 0x4ea01c00;	// POR: orr .16b
		case 0xEC: return 0x4e200c00;	// PADDSB: sqadd .16b
		case 0xED: return 0x4e600c00;	// PADDSW
		case 0xEE: return 0x4e606400;	// PMAXSW: smax .8h
		case 0xEF: return 0x6e201c00;	// PXOR: eor .16b
		case 0xF8: return 0x6e208400;	// PSUBB: sub .16b
		case 0xF9: return 0x6e608400;	// PSUBW
		case 0xFA: return 0x6ea08400;	// PSUBD
		case 0xFC: return 0x4e208400;	// PADDB: add .16b
		case 0xFD: return 0x4e608400;	// PADDW
		case 0xFE: return 0x4ea08400;	// PADDD
		default: return 0;
	}
}

// The MMX and the 66h forms of the integer instructions. False: not one of them
static bool media_neon_plan_integer(MediaNeon &p,const uint8_t op,const uint8_t imm,const unsigned int subop,const bool memory,const bool mmx) {
	p.size = mmx ? 8 : 16;
	p.align = !mmx;
	if (const uint32_t o = media_neon_integer(op)) {
		p.op(o);
		if (mmx && op >= 0x60 && op <= 0x62) p.size = 4;	// PUNPCKLxx mm, m32
		return true;
	}
	switch (op) {
		case 0xDF: p.op(0x4e601c00,1,0); return true;		// PANDN: bic v0, v1, v0
		case 0x63:case 0x67:case 0x6B: {			// PACKSSWB, PACKUSWB, PACKSSDW: sqxtn, sqxtun
			const uint32_t o = op == 0x63 ? 0x0e214800u : op == 0x67 ? 0x2e212800u : 0x0e614800u;
			p.load_g = true;
			if (mmx) {
				p.add(NEON_INS(3,0,1,1,0));
				p.add(o | (0u << 5) | 0u);
			}
			else {
				p.add(o | (0u << 5) | 2u);
				p.add(o | 0x40000000u | (1u << 5) | 2u);	// the second half: sqxtn2, sqxtun2
				p.result = 2;
			}
			return true;
		}
		case 0x68:case 0x69:case 0x6A: {			// PUNPCKHBW, PUNPCKHWD, PUNPCKHDQ: zip2
			const uint32_t o = 0x4e007800u | ((uint32_t)(op - 0x68u) << 22);
			p.op(mmx ? o & ~0x40000000u : o);
			return true;
		}
		case 0xE4:case 0xE5:					// PMULHUW, PMULHW: umull, smull
		case 0xF5: {						// PMADDWD
			const uint32_t mull = op == 0xE4 ? 0x2e60c000u : 0x0e60c000u;
			p.op(mull | 2u);
			if (!mmx) p.add(NEON3(mull | 0x40000000u,3,0,1));
			const unsigned int h = mmx ? 2 : 3;
			p.add(op == 0xF5 ? NEON3(0x4ea0bc00,0,2,h) : NEON3(0x4e405800,0,2,h));	// addp .4s, uzp2 .8h
			return true;
		}
		case 0x71:case 0x72:case 0x73: {			// shifts by an immediate
			if (memory) return false;
			const unsigned int bits = op == 0x71 ? 16u : op == 0x72 ? 32u : 64u;
			p.to_e = true;
			if (subop == 3 || subop == 7) {			// PSRLDQ, PSLLDQ: bytes
				if (op != 0x73 || mmx) return false;
				if (imm == 0) { p.move(); return true; }
				p.add(NEON_ZERO(2));
				p.result = 2;
				if (imm > 15) return true;
				p.add(subop == 3 ? NEON3(0x6e000000u | ((uint32_t)imm << 11),2,1,2) : NEON3(0x6e000000u | ((uint32_t)(16u-imm) << 11),2,2,1));	// ext
				return true;
			}
			if (subop != 2 && subop != 6 && (subop != 4 || op == 0x73)) return false;
			if (imm == 0) { p.move(); return true; }
			p.result = 2;
			if (imm >= bits && subop != 4) p.add(NEON_ZERO(2));
			else if (subop == 6) p.add(0x4f005400u | ((bits+imm) << 16) | (1u << 5) | 2u);	// shl
			else p.add((subop == 4 ? 0x4f000400u : 0x6f000400u) | ((2u*bits-(imm < bits ? imm : bits)) << 16) | (1u << 5) | 2u);	// sshr, ushr
			return true;
		}
		default:
			return false;
	}
}

/* ADDPS and the others, as h_vector and h_lane in sse_fp.cpp: if all operands and results are normal numbers or zeros and
 * MXCSR says round to nearest, PE masked and already set, then there is no new exception flag and the host computes the
 * same. The other cases go to the C++ code, also results that may have been a denormal before rounding. With a scalar
 * instruction the upper elements of v0 and v1 are zero. */
static bool media_neon_arith(MediaNeon &p,const uint8_t op,const uint8_t imm,const unsigned int prefix) {
	const bool dbl = prefix == MP_66 || prefix == MP_F2;
	const uint32_t sz = dbl ? 0x00400000u : 0u;
	const bool divide = op == 0x5E,multiply = op == 0x59,root = op == 0x51,compare = op == 0xC2 || op == 0x5D || op == 0x5F;
	enum { A = 0,B = 1,R = 2,ONES = 3,SMALL = 4,BAD = 5,T = 6,U = 7,ZERO = 16,LIMIT = 17 };

	p.scalar = prefix == MP_F2 || prefix == MP_F3;
	p.size = p.scalar ? (dbl ? 8 : 4) : 16;
	p.align = !p.scalar;
	p.load_g = !root;
	p.rounds = compare ? MediaNeon::EXACT : MediaNeon::NEAREST;
	p.result = R;
	p.bad = BAD;

	switch (op) {
		case 0x51: p.add((p.scalar ? 0x1e21c000u : 0x6ea1f800u) | sz | (B << 5) | R); break;	// fsqrt
		case 0x58: p.add(NEON3((p.scalar ? 0x1e202800u : 0x4e20d400u) | sz,R,A,B)); break;	// fadd
		case 0x59: p.add(NEON3((p.scalar ? 0x1e200800u : 0x6e20dc00u) | sz,R,A,B)); break;	// fmul
		case 0x5C: p.add(NEON3((p.scalar ? 0x1e203800u : 0x4ea0d400u) | sz,R,A,B)); break;	// fsub
		case 0x5E: p.add(NEON3((p.scalar ? 0x1e201800u : 0x6e20fc00u) | sz,R,A,B)); break;	// fdiv
		case 0x5D:case 0x5F:									// MIN, MAX: fcmgt, bsl
			if (op == 0x5D) p.add(NEON3(0x6ea0e400u | sz,R,B,A));
			else p.add(NEON3(0x6ea0e400u | sz,R,A,B));
			p.add(NEON3(0x6e601c00,R,A,B));
			break;
		case 0xC2:										// no NaN here
			switch (imm & 7u) {
				case 0:case 4: p.add(NEON3(0x4e20e400u | sz,R,A,B)); break;		// fcmeq
				case 1: p.add(NEON3(0x6ea0e400u | sz,R,B,A)); break;			// fcmgt
				case 2: p.add(NEON3(0x6e20e400u | sz,R,B,A)); break;			// fcmge
				case 5: p.add(NEON3(0x6e20e400u | sz,R,A,B)); break;
				case 6: p.add(NEON3(0x6ea0e400u | sz,R,A,B)); break;
				case 3: p.add(NEON_ZERO(R)); break;
				default: p.add(0x4f07e7e0u | R); break;					// movi v.16b, #255
			}
			if ((imm & 7u) == 4) p.add(0x6e205800u | (R << 5) | R);				// mvn
			break;
		default: return false;
	}

	const uint32_t ishl1 = dbl ? 0x4f415400u : 0x4f215400u;		// shl v, v, #1: without the sign
	const uint32_t iadd = 0x4ea08400u | sz,isub = 0x6ea08400u | sz,icmhi = 0x6ea03400u | sz,icmhs = 0x6ea03c00u | sz,icmeq = 0x6ea08c00u | sz;
	const uint32_t vorr = 0x4ea01c00u,vorn = 0x4ee01c00u;
	p.add(0x4f07e7e0u | ONES);					// movi v.16b, #255
	p.add((dbl ? 0x6f750400u : 0x6f380400u) | (ONES << 5) | SMALL);	// ushr: 2 * the smallest normal number - 1

	// denormal operands: 2 * |x| - 1 < SMALL. For zero it is the largest number
	p.add(ishl1 | (B << 5) | T);
	p.add(NEON3(iadd,T,T,ONES));
	if (multiply) p.add(NEON3(icmeq,ZERO,T,ONES));
	p.add(NEON3(icmhi,BAD,SMALL,T));
	if (!root) {
		p.add(ishl1 | (A << 5) | T);
		p.add(NEON3(iadd,T,T,ONES));
		if (multiply || divide) p.add(NEON3(icmeq,U,T,ONES));
		if (multiply) p.add(NEON3(vorr,ZERO,ZERO,U));
		else if (divide) p.add(NEON_MOV(ZERO,U));
		p.add(NEON3(icmhi,T,SMALL,T));
		p.add(NEON3(vorr,BAD,BAD,T));
	}
	if (compare) {							// NaN operands
		p.add(NEON3(0x4e20e400u | sz,T,A,A));
		p.add(NEON3(0x4e20e400u | sz,U,B,B));
		p.add(NEON3(vorn,BAD,BAD,T));
		p.add(NEON3(vorn,BAD,BAD,U));
		return true;
	}
	p.add(NEON3(0x4ea0d400u | sz,T,R,R));				// fsub: not zero if the result is infinite or a NaN
	p.add(NEON3(vorr,BAD,BAD,T));
	if (op == 0x58 || op == 0x5C) {					// a denormal result
		p.add(ishl1 | (R << 5) | T);
		p.add(NEON3(iadd,T,T,ONES));
		p.add(NEON3(icmhi,T,SMALL,T));
		p.add(NEON3(vorr,BAD,BAD,T));
	}
	else if (multiply || divide) {					// up to the smallest normal number, if no operand (the dividend) is zero
		p.add(NEON3(isub,LIMIT,SMALL,ONES));
		p.add(ishl1 | (R << 5) | T);
		p.add(NEON3(vorr,T,T,ZERO));
		p.add(NEON3(icmhs,T,LIMIT,T));
		p.add(NEON3(vorr,BAD,BAD,T));
	}
	return true;
}

/* HADDPS, HSUBPS, ADDSUBPS and PD: ADDPS or SUBPS after a change of the operands. x + (-y) is the same as x - y for the
 * numbers that are not left to the C++ code, also the sign of a zero */
static bool media_neon_sse3(MediaNeon &p,const uint8_t op,const bool dbl) {
	enum { A = 0,B = 1,T = 6 };
	if (op == 0xD0) {
		p.add(0x4f046400u | T);						// movi v.4s, #0x80, lsl #24
		if (dbl) {
			p.add(0x4f605400u | (T << 5) | T);			// shl v.2d, #32
			p.add(0x0ea01c00u | (T << 16) | (T << 5) | T);		// mov v.8b: only the lower double
		}
		else p.add(0x6f600400u | (T << 5) | T);				// ushr v.2d, #32: the floats 0 and 2
		p.add(NEON3(0x6e201c00,B,B,T));					// eor
	}
	else {
		const uint32_t sz = dbl ? 0x00400000u : 0u;
		p.add(NEON3(0x4e801800u | sz,T,A,B));				// uzp1: the even elements of v0, v1
		p.add(NEON3(0x4e805800u | sz,B,A,B));				// uzp2: the odd ones
		p.add(NEON_MOV(A,T));
	}
	return media_neon_arith(p,op == 0x7D ? 0x5C : 0x58,0,dbl ? MP_66 : MP_NONE);
}

// v[reg] = all bits of the elements in select (bits 0-3 floats, 0-1 doubles). tmp is changed
static void media_neon_mask(MediaNeon &p,const unsigned int reg,const unsigned int tmp,const unsigned int select,const bool dbl) {
	// movi d, #imm64: a bit of the immediate for each byte. The upper half is zero
	const auto movi = [&p](const unsigned int r,const unsigned int bytes) {
		p.add(0x2f00e400u | ((bytes >> 5) << 16) | ((bytes & 31u) << 5) | r);
	};
	const unsigned int lo = dbl ? ((select & 1u) ? 0xffu : 0u) : (((select & 1u) ? 0x0fu : 0u) | ((select & 2u) ? 0xf0u : 0u));
	const unsigned int hi = dbl ? ((select & 2u) ? 0xffu : 0u) : (((select & 4u) ? 0x0fu : 0u) | ((select & 8u) ? 0xf0u : 0u));
	movi(reg,lo);
	if (hi) {
		movi(tmp,hi);
		p.add(NEON_INS(3,reg,1,tmp,0));
	}
}

/* DPPS, DPPD (0F 3A 40, 41): MULPS with the operands that are not selected as zero, then one or two FADDP, whose results
 * have to be normal numbers or zeros too. An infinite sum shows in the last one */
static bool media_neon_dot(MediaNeon &p,const uint8_t imm,const bool dbl) {
	enum { A = 0,B = 1,R = 2,ONES = 3,SMALL = 4,BAD = 5,T = 6,U = 7,SUM = 18 };
	const uint32_t sz = dbl ? 0x00400000u : 0u;
	const unsigned int all = dbl ? 3u : 15u,in = ((unsigned int)imm >> 4) & all,out = imm & all;

	if (in != all) {
		media_neon_mask(p,T,U,in,dbl);
		p.add(NEON3(0x4e201c00,A,A,T));					// and
		p.add(NEON3(0x4e201c00,B,B,T));
	}
	if (!media_neon_arith(p,0x59,0,dbl ? MP_66 : MP_NONE)) return false;	// leaves ONES and SMALL
	for (unsigned int step=0;step < (dbl ? 1u : 2u);step++) {
		const unsigned int from = step ? SUM : R;
		p.add(NEON3(0x6e20d400u | sz,SUM,from,from));			// faddp
		p.add((dbl ? 0x4f415400u : 0x4f215400u) | (SUM << 5) | T);	// shl #1
		p.add(NEON3(0x4ea08400u | sz,T,T,ONES));			// add
		p.add(NEON3(0x6ea03400u | sz,T,SMALL,T));			// cmhi: denormal
		p.add(NEON3(0x4ea01c00,BAD,BAD,T));				// orr
	}
	p.add(NEON3(0x4ea0d400u | sz,T,SUM,SUM));				// fsub: infinite or a NaN
	p.add(NEON3(0x4ea01c00,BAD,BAD,T));
	if (out != all) {
		media_neon_mask(p,T,U,out,dbl);
		p.add(NEON3(0x4e201c00,SUM,SUM,T));
	}
	p.result = SUM;
	return true;
}

/* ROUNDPS, ROUNDPD, ROUNDSS, ROUNDSD (0F 3A 08-0B), as round_int in sse_fp.cpp. Denormals, infinite numbers and zeros are
 * as on x86, a NaN goes to the C++ code. No PE if bit 3 of the immediate is set */
static bool media_neon_round(MediaNeon &p,const uint8_t op,const uint8_t imm) {
	enum { B = 1,R = 2,BAD = 5 };
	static const uint32_t frint[4] = { 0x4e218800,0x4e219800,0x4ea18800,0x4ea19800 };	// frintn, frintm, frintp, frintz v.4s
	const uint32_t sz = (op & 1u) ? 0x00400000u : 0u;

	if (op >= 0x0A) {
		p.size = p.out = sz ? 8 : 4;
		p.narrow = true;
	}
	else {
		p.size = 16;
		p.align = true;
	}
	p.result = R;
	p.bad = BAD;
	// bit 2: the rounding of MXCSR, only to nearest here. TRUNCATE: PE is masked and set, whatever MXCSR says about rounding
	p.rounds = (imm & 4u) ? MediaNeon::NEAREST : (imm & 8u) ? MediaNeon::EXACT : MediaNeon::TRUNCATE;
	p.add(frint[(imm & 4u) ? 0u : (imm & 3u)] | sz | (B << 5) | R);
	p.add(NEON3(0x4e20e400u | sz,BAD,B,B));					// fcmeq
	p.add(0x6e205800u | (BAD << 5) | BAD);					// mvn: a NaN
	return true;
}

// v2 = the four floats in v1 as integers
static void media_neon_floats_to_int(MediaNeon &p,const bool truncate) {
	enum { B = 1,R = 2,BAD = 5,T = 6,U = 7 };
	p.size = 16;
	p.align = true;
	p.result = R;
	p.bad = BAD;
	p.rounds = truncate ? MediaNeon::TRUNCATE : MediaNeon::NEAREST;
	p.add((truncate ? 0x4ea1b800u : 0x4e21a800u) | (B << 5) | R);	// fcvtzs, fcvtns v.4s
	p.add(0x4f046400u | T);						// movi v.4s, #0x80, lsl #24
	p.add(0x6f046400u | U);						// mvni: 7FFFFFFFh
	p.add(NEON3(0x6ea08c00,T,T,R));					// cmeq: too large
	p.add(NEON3(0x6ea08c00,U,U,R));
	p.add(NEON3(0x4ea01c00,BAD,T,U));				// orr
	p.add(NEON3(0x4e20e400,T,B,B));					// fcmeq: a NaN
	p.add(NEON3(0x4ee01c00,BAD,BAD,T));				// orn
}

// the lower half of v2 = the two doubles in v1 as 32-bit integers, the upper half is zero
static void media_neon_doubles_to_int(MediaNeon &p,const bool truncate) {
	enum { B = 1,R = 2,BAD = 5,T = 6,U = 7 };
	p.size = 16;
	p.align = true;
	p.result = R;
	p.bad = BAD;
	p.rounds = truncate ? MediaNeon::TRUNCATE : MediaNeon::NEAREST;
	p.add((truncate ? 0x4ee1b800u : 0x4e61a800u) | (B << 5) | U);	// fcvtzs, fcvtns v.2d
	p.add(0x0ea12800u | (U << 5) | R);				// xtn v.2s, v.2d
	p.add(0x0f20a400u | (R << 5) | T);				// sshll v.2d, v.2s, #0
	p.add(NEON3(0x6ee08c00,T,T,U));					// cmeq v.2d: does it fit?
	p.add(NEON3(0x4e60e400,U,B,B));					// fcmeq v.2d: a NaN
	p.add(NEON3(0x4e201c00,T,T,U));					// and
	p.add(0x6e205800u | (T << 5) | BAD);				// mvn
}

/* RCPPS, RCPSS, RSQRTPS, RSQRTSS: the results of f_rcp in sse_fp.cpp, which are those of a Pentium III: the upper 11 (RCP)
 * or 10 (RSQRT) bits of the significand select an interval, the result is that of the number in its middle, rounded to
 * 13 bits. No exception flags. 1/sqrt(x) in two steps gives the same for all intervals. 1/x needs the direction in which
 * the division rounded: in one interval the quotient is just below the middle of two results and is rounded to it. */
static bool media_neon_reciprocal(MediaNeon &p,const bool root,const bool scalar) {
	enum { B = 1,R = 2,ONES = 3,SMALL = 4,BAD = 5,T = 6,U = 7,Y = 16,ONE = 17 };
	const uint32_t drop = root ? 13u : 12u;		// bits of the significand that are not used
	p.scalar = scalar;
	p.size = scalar ? 4 : 16;
	p.align = !scalar;
	p.result = R;
	p.bad = BAD;

	p.add(0x6f000400u | ((64u - drop) << 16) | (B << 5) | Y);	// ushr
	p.add(0x4f005400u | ((32u + drop) << 16) | (Y << 5) | Y);	// shl
	p.add((root ? 0x4f003600u : 0x4f003500u) | Y);			// orr v.4s, #0x10 or #8, lsl #8: the middle
	p.add(0x4f03f600u | ONE);					// fmov v.4s, #1.0
	if (root) p.add((scalar ? 0x1e21c000u : 0x6ea1f800u) | (Y << 5) | Y);	// fsqrt
	p.add(NEON3(scalar ? 0x1e201800u : 0x6e20fc00u,R,ONE,Y));	// fdiv

	// zero, denormal (operand or result), infinite, NaN, root of a negative number
	p.add(0x4f07e7e0u | ONES);					// movi v.16b, #255
	p.add(0x6f380400u | (ONES << 5) | SMALL);			// ushr: 2 * the smallest normal number - 1
	p.add(0x4f215400u | (B << 5) | T);				// shl #1: without the sign
	p.add(0x4f215400u | (R << 5) | U);
	p.add(NEON3(0x6ea06c00,T,T,U));					// umin
	p.add(NEON3(0x6ea03c00,T,SMALL,T));				// cmhs
	p.add(NEON3(0x4ea0d400,BAD,R,R));				// fsub
	p.add(NEON3(0x4ea01c00,BAD,BAD,T));				// orr

	if (!root) {
		p.add(NEON3(0x4ea0cc00,ONE,R,Y));			// fmls: 1 - R * Y
		p.add(0x4ea0e800u | (ONE << 5) | ONE);			// fcmlt #0.0: -1 if R was rounded up
		p.add(NEON3(0x4ea08400,R,R,ONE));			// add
	}
	p.add(0x6f002400u | ((64u - 11u) << 16) | (R << 5) | R);	// urshr #11: rounds to 13 bits
	p.add(0x4f005400u | ((32u + 11u) << 16) | (R << 5) | R);	// shl #11
	return true;
}

/* The conversions, COMISS and UCOMISS, as h_to_int, h_from_int, h_convert and h_comis in sse_fp.cpp. What x86 does in
 * another way than NEON goes to the C++ code: NaN, numbers that don't fit into an integer (80000000h and IE on x86) and
 * denormal operands or results. Denormals converted to an integer are only inexact. */
static bool media_neon_convert(MediaNeon &p,const uint8_t op,const unsigned int prefix) {
	enum { A = 0,B = 1,R = 2,ONES = 3,SMALL = 4,BAD = 5,T = 6,U = 7,ZERO = 16,LIMIT = 17 };
	const uint32_t vorr = 0x4ea01c00u;
	const bool none = prefix == MP_NONE,p66 = prefix == MP_66,f2 = prefix == MP_F2,f3 = prefix == MP_F3;

	// ONES, and SMALL: 2 * the smallest normal number - 1
	const auto constants = [&p](const bool dbl) {
		p.add(0x4f07e7e0u | ONES);						// movi v.16b, #255
		p.add((dbl ? 0x6f750400u : 0x6f380400u) | (ONES << 5) | SMALL);		// ushr
	};
	// to = 2 * |from| - 1
	const auto twice = [&p](const bool dbl,const unsigned int to,const unsigned int from) {
		p.add((dbl ? 0x4f415400u : 0x4f215400u) | (from << 5) | to);		// shl #1
		p.add(NEON3(dbl ? 0x4ee08400u : 0x4ea08400u,to,to,ONES));		// add
	};

	p.result = R;
	switch (op) {
		case 0x2A:								// CVTSI2SS, CVTSI2SD
			if (none || p66) {						// CVTPI2PS, CVTPI2PD xmm, mm/m64
				p.size = 8;
				p.out = none ? 8 : 16;
				p.narrow = true;
				p.mmx_source = true;
				if (none) {
					p.rounds = MediaNeon::NEAREST;
					p.add(0x4e21d800u | (B << 5) | R);			// scvtf v.4s
				}
				else {
					p.add(0x0f20a400u | (B << 5) | R);			// sshll v.2d, v.2s, #0
					p.add(0x4e61d800u | (R << 5) | R);			// scvtf v.2d
				}
				return true;
			}
			p.size = 4;
			p.general = true;
			if (f3) {
				p.out = 4;
				p.rounds = MediaNeon::NEAREST;
				p.add(0x5e21d800u | (B << 5) | R);				// scvtf s, s
			}
			else {
				p.out = 8;
				p.add(0x0f20a400u | (B << 5) | R);				// sshll v.2d, v.2s, #0
				p.add(0x4e61d800u | (R << 5) | R);				// scvtf v.2d
			}
			return true;
		case 0x2C:case 0x2D:							// CVTTSS2SI, CVTSS2SI and SD
			if (none || p66) {						// CVTTPS2PI, CVTPS2PI, CVTTPD2PI, CVTPD2PI
				if (none) {
					media_neon_floats_to_int(p,op == 0x2C);
					p.size = 8;
					p.align = false;
					p.narrow = true;
				}
				else media_neon_doubles_to_int(p,op == 0x2C);
				p.out = 8;
				p.mmx_dest = true;
				return true;
			}
			p.dbl = f2;
			p.size = f2 ? 8 : 4;
			p.narrow = true;
			p.dest = MediaNeon::TO_INT;
			p.rounds = op == 0x2C ? MediaNeon::TRUNCATE : MediaNeon::NEAREST;
			return true;
		case 0x2E:case 0x2F:							// UCOMISS, COMISS and SD
			if (f2 || f3) return false;
			p.dbl = p66;
			p.size = p66 ? 8 : 4;
			p.scalar = true;
			p.load_g = true;
			p.dest = MediaNeon::TO_FLAGS;
			p.bad = BAD;
			constants(p66);
			twice(p66,T,A);
			twice(p66,U,B);
			p.add(NEON3(p66 ? 0x6ee03400u : 0x6ea03400u,T,SMALL,T));	// cmhi
			p.add(NEON3(p66 ? 0x6ee03400u : 0x6ea03400u,U,SMALL,U));
			p.add(NEON3(vorr,BAD,T,U));
			return true;
		case 0x5A:
			p.bad = BAD;
			constants(false);
			if (none || f3) {						// CVTPS2PD, CVTSS2SD
				p.size = none ? 8 : 4;
				p.out = none ? 16 : 8;
				p.narrow = true;
				p.add(0x0e617800u | (B << 5) | R);				// fcvtl v.2d, v.2s
				twice(false,T,B);
				p.add(NEON3(0x6ea03400,T,SMALL,T));				// cmhi: a denormal operand
				p.add(NEON3(0x4ea0d400,BAD,B,B));				// fsub: infinite or a NaN
				p.add(NEON3(vorr,BAD,BAD,T));
				return true;
			}
			// CVTPD2PS, CVTSD2SS: the upper elements of the result are zero
			p.size = p66 ? 16 : 8;
			p.out = p66 ? 16 : 4;
			p.align = p66;
			p.narrow = true;
			p.rounds = MediaNeon::NEAREST;
			p.add(0x0e616800u | (B << 5) | R);					// fcvtn v.2s, v.2d
			p.add(0x4ee0d800u | (B << 5) | ZERO);				// fcmeq v.2d, #0.0
			p.add(0x0ea12800u | (ZERO << 5) | ZERO);				// xtn v.2s, v.2d
			p.add(NEON3(0x6ea08400,LIMIT,SMALL,ONES));				// sub
			p.add(0x4f215400u | (R << 5) | T);					// shl #1: 0 has to stay 0 here
			p.add(NEON3(vorr,T,T,ZERO));
			p.add(NEON3(0x2ea03c00,T,LIMIT,T));					// cmhs v.2s: up to the smallest normal number
			p.add(NEON3(0x4ea0d400,BAD,R,R));					// fsub: infinite or a NaN
			p.add(NEON3(vorr,BAD,BAD,T));
			return true;
		case 0x5B:
			if (f2) return false;
			if (none) {							// CVTDQ2PS
				p.size = 16;
				p.align = true;
				p.rounds = MediaNeon::NEAREST;
				p.add(0x4e21d800u | (B << 5) | R);				// scvtf v.4s
				return true;
			}
			media_neon_floats_to_int(p,f3);					// CVTPS2DQ, CVTTPS2DQ
			return true;
		case 0xE6:
			if (none) return false;
			if (f3) {							// CVTDQ2PD
				p.size = 8;
				p.out = 16;
				p.narrow = true;
				p.add(0x0f20a400u | (B << 5) | R);				// sshll v.2d, v.2s, #0
				p.add(0x4e61d800u | (R << 5) | R);				// scvtf v.2d
				return true;
			}
			media_neon_doubles_to_int(p,p66);				// CVTPD2DQ, CVTTPD2DQ
			return true;
		default:
			return false;
	}
}

// What to do for this instruction. False: call the C++ code
static bool media_neon_plan(MediaNeon &p,const MediaDecoded &in,const uint8_t imm,const unsigned int subop,const bool memory,const bool mmx) {
	if (in.map == MEDIA_MAP_0F3A && in.prefix == MP_66 && in.op >= 0x08 && in.op <= 0x0B)
		return CPU_HasSSE4() && media_neon_round(p,in.op,imm);
	if (in.map == MEDIA_MAP_0F3A && in.prefix == MP_66 && (in.op == 0x40 || in.op == 0x41))
		return CPU_HasSSE4() && media_neon_dot(p,imm,in.op == 0x41);
	if (in.map != MEDIA_MAP_0F) return false;
	const uint8_t op = in.op;
	const unsigned int prefix = in.prefix;
	if (mmx) {
		if (prefix != MP_NONE || CPU_ArchitectureType < CPU_ARCHTYPE_PMMXSLOW) return false;
		switch (op) {
			case 0x70:case 0xDA:case 0xDE:case 0xE0:case 0xE3:case 0xE4:case 0xE7:case 0xEA:case 0xEE:
				if (CPU_ArchitectureType < CPU_ARCHTYPE_PENTIUMIII) return false;
				break;
			default:
				break;
		}
		p.size = 8;
		switch (op) {
			case 0x6E: p.size = 4; p.general = true; p.move(); return true;			// MOVD mm, r/m32
			case 0x7E: p.size = 4; p.general = true; p.store = true; return true;		// MOVD r/m32, mm
			case 0x6F: p.move(); return true;						// MOVQ mm, mm/m64
			case 0x7F:									// MOVQ mm/m64, mm
				if (memory) p.store = true;
				else { p.swap = true; p.keep_exponent = true; p.move(); }
				return true;
			case 0xE7: p.store = true; return memory;					// MOVNTQ
			case 0x70: media_neon_shuffle(p,1,imm); return true;				// PSHUFW
			default: return media_neon_plan_integer(p,op,imm,subop,memory,true);
		}
	}

	const bool none = prefix == MP_NONE,p66 = prefix == MP_66,f2 = prefix == MP_F2,f3 = prefix == MP_F3;
	if (CPU_ArchitectureType < CPU_ARCHTYPE_PENTIUMIII) return false;
	if ((p66 || f2) && !CPU_HasSSE2()) return false;
	p.size = 16;
	switch (op) {
		case 0x10:case 0x11:							// MOVUPS, MOVUPD, MOVSS, MOVSD
			if (f3 || f2) p.size = f3 ? 4 : 8;
			if (op == 0x11) {
				if (memory) { p.store = true; return true; }
				p.swap = true;
			}
			if (memory || none || p66) p.move();
			else { p.load_g = true; p.add(f3 ? NEON_INS(2,0,0,1,0) : NEON_INS(3,0,0,1,0)); }
			return true;
		case 0x12:								// MOVLPS, MOVHLPS, MOVLPD, MOVDDUP, MOVSLDUP
		case 0x16:								// MOVHPS, MOVLHPS, MOVHPD, MOVSHDUP
			if (f2 || f3) {
				if (!CPU_HasSSE4() || (f2 && op == 0x16)) return false;
				p.result = 0;
				if (f2) { p.size = 8; p.add(NEON_DUP(3,0,1,0)); }
				else { p.align = true; p.add(NEON3(op == 0x12 ? 0x4e802800 : 0x4e806800,0,1,1)); }	// trn1, trn2
				return true;
			}
			if (p66 && !memory) return false;
			p.size = 8;
			p.load_g = true;
			p.add(op == 0x16 ? NEON_INS(3,0,1,1,0) : memory ? NEON_INS(3,0,0,1,0) : NEON_INS(3,0,0,1,1));
			return true;
		case 0x13:case 0x17:							// MOVLPS, MOVHPS, MOVLPD, MOVHPD to memory
			if (f2 || f3 || !memory) return false;
			p.size = 8;
			p.store = true;
			p.high = op == 0x17;
			return true;
		case 0x14:case 0x15:							// UNPCKxPS, UNPCKxPD: zip1, zip2
			if (f2 || f3) return false;
			p.align = true;
			p.op((none ? 0x4e803800u : 0x4ec03800u) | (op == 0x15 ? 0x4000u : 0u));
			return true;
		case 0x28:								// MOVAPS, MOVAPD
			if (f2 || f3) return false;
			p.align = true;
			p.move();
			return true;
		case 0x29:case 0x2B:							// and to memory, MOVNTPS, MOVNTPD
			if (f2 || f3) return false;
			p.align = true;
			if (memory) p.store = true;
			else if (op == 0x2B) return false;
			else { p.swap = true; p.move(); }
			return true;
		case 0x54:case 0x55:case 0x56:case 0x57:				// ANDPS, ANDNPS, ORPS, XORPS and PD
			if (f2 || f3) return false;
			p.align = true;
			if (op == 0x55) p.op(0x4e601c00,1,0);				// bic v0, v1, v0
			else p.op(op == 0x54 ? 0x4e201c00 : op == 0x56 ? 0x4ea01c00 : 0x6e201c00);
			return true;
		case 0xC6:								// SHUFPS, SHUFPD
			if (f2 || f3) return false;
			p.align = true;
			p.load_g = true;
			p.result = 2;
			if (none) {
				p.add(NEON_DUP(2,2,0,imm & 3u));
				if (((imm >> 2) & 3u) != (imm & 3u)) p.add(NEON_INS(2,2,1,0,(imm >> 2) & 3u));
				p.add(NEON_INS(2,2,2,1,(imm >> 4) & 3u));
				p.add(NEON_INS(2,2,3,1,(imm >> 6) & 3u));
			}
			else {
				p.add(NEON_DUP(3,2,0,imm & 1u));
				p.add(NEON_INS(3,2,1,1,(imm >> 1) & 1u));
			}
			return true;
		case 0x51:case 0x58:case 0x59:case 0x5C:case 0x5D:case 0x5E:case 0x5F:case 0xC2:	// ADDPS, ADDPD, ADDSS, ADDSD ...
			return media_neon_arith(p,op,imm,prefix);
		case 0x52:case 0x53:							// RSQRTPS, RCPPS and SS
			if (p66 || f2) return false;
			return media_neon_reciprocal(p,op == 0x52,f3);
		case 0x2A:case 0x2C:case 0x2D:case 0x2E:case 0x2F:			// CVTSI2SS, CVTTSS2SI, CVTSS2SI, UCOMISS, COMISS and SD
			return media_neon_convert(p,op,prefix);
		default:
			break;
	}

	// from here on SSE2
	if (!CPU_HasSSE2()) return false;
	if (op == 0x5A || op == 0x5B || op == 0xE6) return media_neon_convert(p,op,prefix);
	if (none) return false;							// another instruction
	if (op == 0x7C || op == 0x7D || op == 0xD0) return !f3 && CPU_HasSSE4() && media_neon_sse3(p,op,p66);
	switch (op) {
		case 0x6E:								// MOVD xmm, r/m32
			if (!p66) return false;
			p.size = 4; p.general = true; p.move();
			return true;
		case 0x7E:								// MOVD r/m32, xmm and MOVQ xmm, xmm/m64
			if (p66) { p.size = 4; p.general = true; p.store = true; return true; }
			if (!f3) return false;
			p.size = 8; p.move();
			return true;
		case 0xD6:								// MOVQ xmm/m64, xmm
			if (!p66) return false;
			p.size = 8;
			if (memory) p.store = true;
			else { p.swap = true; p.move(); }
			return true;
		case 0x6F:case 0x7F:							// MOVDQA, MOVDQU
			if (f2) return false;
			p.align = p66;
			if (op == 0x6F) p.move();
			else if (memory) p.store = true;
			else { p.swap = true; p.move(); }
			return true;
		case 0xE7:								// MOVNTDQ
			if (!p66 || !memory) return false;
			p.align = true; p.store = true;
			return true;
		case 0x70:								// PSHUFD, PSHUFLW, PSHUFHW
			p.align = true;
			if (p66) media_neon_shuffle(p,2,imm);
			else {
				const unsigned int base = f3 ? 4u : 0u;
				p.result = 2;
				p.add(NEON_MOV(2,1));
				for (unsigned int k=0;k < 4;k++) {
					const unsigned int from = (imm >> (2u*k)) & 3u;
					if (from != k) p.add(NEON_INS(1,2,base+k,1,base+from));
				}
			}
			return true;
		case 0x6C: if (!p66) return false; p.align = true; p.op(0x4ec03800); return true;	// PUNPCKLQDQ: zip1 .2d
		case 0x6D: if (!p66) return false; p.align = true; p.op(0x4ec07800); return true;	// PUNPCKHQDQ: zip2 .2d
		case 0xD4: if (!p66) return false; p.align = true; p.op(0x4ee08400); return true;	// PADDQ
		case 0xFB: if (!p66) return false; p.align = true; p.op(0x6ee08400); return true;	// PSUBQ
		case 0xF4:								// PMULUDQ
			if (!p66) return false;
			p.align = true;
			p.load_g = true;
			p.add(NEON3(0x4e801800,2,0,0));					// uzp1 v2.4s, v0.4s, v0.4s
			p.add(NEON3(0x4e801800,3,1,1));
			p.add(NEON3(0x2ea0c000,0,2,3));					// umull v0.2d, v2.2s, v3.2s
			return true;
		default:
			return p66 && media_neon_plan_integer(p,op,imm,subop,memory,false);
	}
}

/* The checks that CPU_MediaInsn starts with. decode.media_ready has those that an instruction before in this block has
 * already passed: instructions that change CR0 or CR4 end the block, a page fault leaves it, and x87 instructions, EMMS and
 * FEMMS clear MEDIA_READY_MMX. */
static void media_neon_checks(DrcInlineMemFix &fix,const uint8_t need) {
	if (!(decode.media_ready & (MEDIA_READY_SSE | MEDIA_READY_MMX))) {
		gen_im_ld(temp1,&cpu.cr0,4);
		static_assert((CR0_FPUEMULATION|CR0_TASKSWITCH)==0xc,"media_neon_checks: tst #0xc");
		cache_addd( 0x721e041f + (temp1 << 5) );				// tst w10, #0xc
		gen_im_jcc(fix,B_COND(DRC_CC_NE));
	}
	if (need & ~decode.media_ready & MEDIA_READY_SSE) {
		gen_im_ld(temp1,&cpu.cr4,4);
		gen_im_jcc(fix,TBZ(temp1,9));						// CR4.OSFXSR
	}
	if (!(need & ~decode.media_ready & MEDIA_READY_MMX)) return;
	// what EnterMMX makes: TOP 0, all registers valid and with 80 bits. And no x87 exception is pending
	gen_fpu_ldst(true,temp1,&fpu.sw.reg,2);
	gen_fpu_ldst(true,temp2,&fpu.cw.reg,2);
	cache_addd( BIC_REG_LSL_IMM(temp2,temp1,temp2,0) );				// bic w11, w10, w11
	cache_addd( 0x7200141f + (temp2 << 5) );					// tst w11, #0x3f
	gen_im_jcc(fix,B_COND(DRC_CC_NE));
	cache_addd( 0x7215081f + (temp1 << 5) );					// tst w10, #0x3800
	gen_im_jcc(fix,B_COND(DRC_CC_NE));
	gen_fpu_ldst(true,temp1,&fpu.regvalid[0],8);
	gen_fpu_ldst(true,temp2,&fpu.use80[0],8);
	cache_addd( AND64_REG_LSL_IMM(temp1,temp1,temp2,0) );
	cache_addd( 0xb200c3e0 + temp2 );						// mov x11, #0x0101010101010101
	cache_addd( CMP64_REG(temp1,temp2) );
	gen_im_jcc(fix,B_COND(DRC_CC_NE));
}
static_assert(sizeof(bool)==1 && sizeof(fpu.regvalid)==9 && sizeof(fpu.use80)==9,"media_neon_checks: eight bool in a register");

// CVTPI2PS, CVTTPS2PI, CVTPS2PI and the PD forms: an XMM and an MMX register
static bool media_is_mixed(const MediaDecoded &in) {
	return (in.op == 0x2A || in.op == 0x2C || in.op == 0x2D) && in.map == MEDIA_MAP_0F && (in.prefix == MP_NONE || in.prefix == MP_66);
}

// of the translated instructions: does this one use only the MMX registers?
static bool media_is_mmx(const MediaDecoded &in) {
	return in.UsesMMX() == MediaDecoded::MEDIA_MMX_YES && !(in.op == 0xD6 && in.prefix == MP_66) && !media_is_mixed(in);
}

// The checks that a translated instruction needs, MEDIA_READY_xxx. CVTPI2PS xmm, m64 does not change to MMX state
static uint8_t dyn_media_needs(const MediaDecoded &in,const bool memory) {
	if (media_is_mixed(in)) return (in.op == 0x2A && memory) ? MEDIA_READY_SSE : (MEDIA_READY_SSE | MEDIA_READY_MMX);
	return media_is_mmx(in) ? MEDIA_READY_MMX : MEDIA_READY_SSE;
}

/* Emits the inline code. The linear address of a memory operand is in FC_ADDR. Returns the branch over the call of the
 * C++ code that has to follow, nullptr if the instruction is not translated. */
static uint8_t * dyn_media_neon(const MediaDecoded &in,const uint8_t imm,const bool memory,const uint8_t seg) {
	const bool mmx = media_is_mmx(in);
	// prefixes that are ignored without SSE2
	if (in.UsesMMX() == MediaDecoded::MEDIA_MMX_UNLESS_SSE2 && !CPU_HasSSE2()) return nullptr;

	MediaNeon p;
	if (!media_neon_plan(p,in,imm,(unsigned int)decode.modrm.reg,memory,mmx)) return nullptr;

	const unsigned int full = mmx ? 8u : 16u;
	const auto reg_ptr = [mmx](const unsigned int i) -> void * { return mmx ? (void*)reg_mmx[i] : (void*)&fpu.xmmreg[i]; };
	unsigned int g = (unsigned int)decode.modrm.reg,e = (unsigned int)decode.modrm.rm;
	if (p.swap) std::swap(g,e);

	DrcInlineMemFix fix;
	media_neon_checks(fix,dyn_media_needs(in,memory));
	if (p.rounds) {
		gen_fpu_ldst(true,temp1,&fpu.mxcsr,4);
		cache_addd( 0x52140000 + temp1 + (temp1 << 5) );			// eor w10, w10, #0x1000: PE is masked
		if (p.rounds == MediaNeon::NEAREST) cache_addd( 0x7214081f + (temp1 << 5) );	// tst w10, #0x7000: and rounding to nearest
		else cache_addd( 0x7214001f + (temp1 << 5) );				// tst w10, #0x1000
		gen_im_jcc(fix,B_COND(DRC_CC_NE));
		gen_im_jcc(fix,TBZ(temp1,5));						// the flag PE
	}
	uint8_t *cold = nullptr,*check = nullptr,*access = nullptr;
	if (memory) {
		if (p.align) {
			cache_addd( 0x72000c1f + (FC_ADDR << 5) );			// tst w19, #15
			gen_im_jcc(fix,B_COND(DRC_CC_NE));
		}
		const HostReg v = p.store ? DRC_V(0) : DRC_V(1);
		if (p.store) gen_fpu_ldst(true,v,(uint8_t*)reg_ptr(g)+(p.high ? 8 : 0),p.size);
		if (seg != DRC_EA_SEG_NONE && do_seg_limits) {
			gen_im_ld(HOST_x15,&Segs_fast[seg],1);
			check = cache.pos;
			cache_addd( TBZ(HOST_x15,p.store ? SEGS_FAST_FLAT_WRITE_BIT : SEGS_FAST_FLAT_READ_BIT) );
			access = cache.pos;
		}
		gen_im_tlb_access(fix,FC_ADDR,v,p.size,p.store,false,&fix,false,p.store ? &cold : nullptr);
	}
	else if (p.general) {
		if (p.store) {
			gen_fpu_ldst(true,temp1,reg_ptr(g),4);
			MOV_REG_WORD32_FROM_HOST_REG(temp1,e);
		}
		else {
			MOV_REG_VAL_TO_HOST_REG(temp1,e);
			cache_addd( 0x1e270000 + (temp1 << 5) + 1 );			// fmov s1, w10: the rest is 0
		}
	}
	else if (!p.store) gen_fpu_ldst(true,DRC_V(1),p.mmx_source ? (void*)reg_mmx[e] : reg_ptr(e),(p.result == 1 || p.scalar || p.narrow) ? p.size : full);

	if (!p.store) {
		const unsigned int width = p.scalar ? p.size : full;
		if (p.load_g) gen_fpu_ldst(true,DRC_V(0),reg_ptr(g),width);
		for (unsigned int i=0;i < p.count;i++) cache_addd( p.code[i] );
		if (p.bad) {
			if (!p.scalar) cache_addd( NEON3(0x6ea0a400,p.bad,p.bad,p.bad) );	// umaxp v.4s: to the lower half
			if (width == 4) {
				cache_addd( 0x1e260000 + (p.bad << 5) + temp1 );		// fmov w10, s
				gen_im_jcc(fix,CBNZ32(temp1));
			}
			else {
				cache_addd( 0x9e660000 + (p.bad << 5) + temp1 );		// fmov x10, d
				gen_im_jcc(fix,CBNZ64(temp1));
			}
		}
		const unsigned int d = p.to_e ? e : g;
		if (p.dest == MediaNeon::VECTOR) gen_fpu_ldst(false,DRC_V(p.result),p.mmx_dest ? (void*)reg_mmx[d] : reg_ptr(d),p.out ? p.out : width);
		else {
			const uint32_t sz = p.dbl ? 0x00400000u : 0u;
			if (p.dest == MediaNeon::TO_INT) {
				cache_addd( 0x1e212020 + sz );					// fcmp s1, s1
				gen_im_jcc(fix,B_COND(DRC_CC_VS));				// a NaN
				cache_addd( (p.rounds == MediaNeon::TRUNCATE ? 0x9e380020u : 0x9e200020u) + sz + temp1 );	// fcvtzs, fcvtns x10, s1
				cache_addd( 0xeb20c01f + (temp1 << 5) + (temp1 << 16) );	// cmp x10, w10, sxtw: does it fit?
				gen_im_jcc(fix,B_COND(DRC_CC_NE));
				MOV_REG_WORD32_FROM_HOST_REG(temp1,d);
			}
			else {
				static_assert(FMASK_TEST==0x8d5 && FLAG_ZF==0x40 && FLAG_CF==1 && t_UNKNOWN==0,"dyn_media_neon: flags of COMISS");
				cache_addd( 0x1e212000 + sz );					// fcmp s0, s1
				gen_im_jcc(fix,B_COND(DRC_CC_VS));				// a NaN
				gen_im_ld(temp1,&reg_flags,4);
				cache_addd( MOVZ(temp2,FMASK_TEST,0) );
				cache_addd( BIC_REG_LSL_IMM(temp1,temp1,temp2,0) );
				cache_addd( CSET(temp2,DRC_CC_EQ) );
				cache_addd( ORR_REG_LSL_IMM(temp1,temp1,temp2,6) );		// ZF
				cache_addd( CSET(temp2,DRC_CC_MI) );
				cache_addd( ORR_REG_LSL_IMM(temp1,temp1,temp2,0) );		// CF
				gen_im_st(temp1,&reg_flags,4);
				gen_im_st((HostReg)31,&lflags.type,sizeof(lflags.type));	// str xzr: t_UNKNOWN
			}
		}
		if ((mmx || p.mmx_dest) && !p.keep_exponent) {
			cache_addd( MOVZ(temp1,0xffff,0) );
			gen_fpu_ldst(false,temp1,&reg_mmx[d]->fpu.e,2);
		}
	}

	uint8_t * const done = gen_im_b();
	if (check) {
		gen_im_patch(check);
		gen_im_seg_check(fix,FC_ADDR,p.size,p.store,seg);
		gen_im_b_to(access);
	}
	if (cold) {
		gen_im_patch(cold);
		gen_im_codepage_write(fix,FC_ADDR,DRC_V(0),p.size,false);
		gen_im_b_to(done);
	}
	gen_im_fill_all(fix);
	return done;
}

#undef NEON3
#undef NEON_INS
#undef NEON_DUP
#undef NEON_MOV
#undef NEON_ZERO
