/*
 *  Copyright (C) 2002-2021  The DOSBox Team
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

/*
	Lazy flag system was designed after the same kind of system used in Bochs.
	Probably still some bugs left in here.
*/

#include "cpu.h"
#include "lazyflags.h"
#include "logging.h"

LazyFlags lflags;

/* Undefined flags of DIV/IDIV on a Pentium (checked on a real Pentium MMX, every vector fits):
 * the flags of the last step of a non-restoring divide of the magnitudes n / d. With
 * R1 = (n >> 1) % d and n0 = n & 1, that step is SUB(2*R1+n0, d) when quotient bit 1 is set,
 * otherwise ADD(2*(R1-d)+n0, d), at the operand width. Call after FillFlags(). */
void P5_DivFlags(uint64_t n,uint64_t d,unsigned int bits) {
	const uint64_t m = (bits >= 64u) ? ~(uint64_t)0 : (((uint64_t)1 << bits) - 1u);
	const uint64_t msb = (uint64_t)1 << (bits - 1u);
	const uint64_t q = n / d;
	const uint64_t r1 = (n >> 1u) % d;
	const uint64_t n0 = n & 1u;
	uint64_t a,b,res; bool cf,of;
	if (q & 2u) {
		a = (2u*r1 + n0) & m; b = d & m; res = (a - b) & m;
		cf = a < b;
		of = (((a ^ b) & (a ^ res)) & msb) != 0;
	} else {
		a = (2u*(r1 - d) + n0) & m; b = d & m; res = (a + b) & m;
		cf = res < a;
		of = ((~(a ^ b) & (a ^ res)) & msb) != 0;
	}
	SETFLAGBIT(CF,cf);
	SETFLAGBIT(OF,of);
	SETFLAGBIT(ZF,res == 0);
	SETFLAGBIT(SF,(res & msb) != 0);
	SETFLAGBIT(AF,((a ^ b ^ res) & 0x10u) != 0);
	SETFLAGBIT(PF,parity_lookup[res & 0xffu] != 0);
}


/* BSF/BSR flags of a Pentium (P5), fitted to every vector recorded on a real Pentium MMX
 * (6144 probe records plus the P5DIFF vectors, 16 and 32-bit, sources of every bit index).
 * idx is the index found. Call after FillFlags(); all six arithmetic flags are set.
 *   src == 0: ZF=1 PF=1 CF=SF=OF=0, AF=0 for BSF and 1 for BSR.
 *   BSR: ZF=0, AF=1, CF = src[idx-1], SF = src[idx-2], OF = CF^SF (idx 0: SF=OF=1),
 *        PF = XOR of bits 0..5 of src<<n (n = bits-1-idx) XOR (n odd or n >= 7).
 *   BSF: ZF=0, AF = idx<4, CF = src[idx+1] (1 for idx = bits-1),
 *        SF = !src[bits-1] (1 for idx = bits-1), OF = src[bits-1] for idx 0, 0 when
 *        idx%16 == 4, else 1, PF = 1 ^ XOR(src[idx+1..7]) ^ (idx&1) for idx < 8, else 1. */
void P5_BitScanFlags(uint32_t src,unsigned int bits,bool reverse) {
	const uint32_t m = (bits >= 32u) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
	src &= m;
	bool cf,pf,af,zf,sf,of;
	const auto bitof = [](uint32_t v,int k) -> bool { return k >= 0 && ((v >> (unsigned int)k) & 1u) != 0; };
	if (src == 0) {
		cf = false; pf = true; af = reverse; zf = true; sf = false; of = false;
	}
	else if (reverse) {
		int idx = (int)bits - 1;
		while (!bitof(src,idx)) idx--;
		const unsigned int n = bits - 1u - (unsigned int)idx;
		const uint32_t x = (src << n) & m;
		cf = bitof(x,(int)bits - 2);
		sf = (idx == 0) ? true : bitof(x,(int)bits - 3);
		of = (idx == 0) ? true : (cf != sf);
		bool p = (n & 1u) != 0 || n >= 7u;
		for (int k = 0;k <= 5;k++) p ^= bitof(x,k);
		pf = p; af = true; zf = false;
	}
	else {
		int idx = 0;
		while (!bitof(src,idx)) idx++;
		const int top = (int)bits - 1;
		cf = (idx == top) ? true : bitof(src,idx + 1);
		sf = (idx == top) ? true : !bitof(src,top);
		of = (idx == 0) ? bitof(src,top) : ((idx % 16) != 4);
		if (idx < 8) {
			bool p = true ^ ((idx & 1) != 0);
			for (int k = idx + 1;k <= 7;k++) p ^= bitof(src,k);
			pf = p;
		}
		else pf = true;
		af = idx < 4; zf = false;
	}
	SETFLAGBIT(CF,cf);
	SETFLAGBIT(PF,pf);
	SETFLAGBIT(AF,af);
	SETFLAGBIT(ZF,zf);
	SETFLAGBIT(SF,sf);
	SETFLAGBIT(OF,of);
}

/* 8-bit SHL/SHR and 16-bit SHLD/SHRD computed as the normal core does (instructions.h SHLB,
 * SHRB, DSHLW, DSHRW), setting all flags in reg_flags. For cores that run these on the host CPU
 * (dynamic_x86), whose flags differ from the Pentium's at large counts. count is masked to 5
 * bits; a count of 0 changes nothing. */
uint8_t Flags_ShiftByte(uint8_t val,unsigned int count,bool left) {
	count &= 0x1fu;
	if (!count) return val;
	lf_var1b = val;
	lf_var2b = (uint8_t)count;
	lf_resb = (count < 8u) ? (uint8_t)(left ? ((unsigned int)val << count) : ((unsigned int)val >> count)) : 0u;
	if ((count == 16u || count == 24u) && CPU_ArchitectureType >= CPU_ARCHTYPE_PENTIUM) lf_var2b = 8u;
	lflags.type = left ? t_SHLb : t_SHRb;
	FillFlags();
	return lf_resb;
}

uint16_t Flags_DShiftWord(uint16_t dst,uint16_t src,unsigned int count,bool left) {
	count &= 0x1fu;
	if (!count) return dst;
	lf_var2b = (uint8_t)count;
	if (left) {
		lf_var1d = ((uint32_t)dst << 16u) | src;
		uint32_t tempd = lf_var1d << count;
		if (count > 16u) tempd |= ((uint32_t)src << (count - 16u));
		lf_resw = (uint16_t)(tempd >> 16u);
		lflags.type = t_DSHLw;
	}
	else {
		lf_var1d = ((uint32_t)src << 16u) | dst;
		uint32_t tempd = lf_var1d >> count;
		if (count > 16u) tempd |= ((uint32_t)src << (32u - count));
		lf_resw = (uint16_t)tempd;
		lflags.type = t_DSHRw;
	}
	FillFlags();
	return lf_resw;
}

/* DIV/IDIV flags on cputypes other than pentium and pentium_mmx, as the normal core sets them
 * (instructions.h DIVB ... IDIVD): AF=SF=OF=0, ZF = remainder 0 and quotient odd, CF = remainder
 * bits 1:0 are 01 or 10, PF from both. quo and rem are the results, only their low bits count
 * (signed results as two's complement) */
void Flags_DivNonP5(uint32_t quo,uint32_t rem,unsigned int bits) {
	const uint32_t m = (bits == 8u) ? 0xFFu : ((bits == 16u) ? 0xFFFFu : 0xFFFFFFFFu);
	quo &= m; rem &= m;
	SETFLAGBIT(AF,0);
	SETFLAGBIT(SF,0);
	SETFLAGBIT(OF,0);
	SETFLAGBIT(ZF,(rem == 0) && ((quo & 1u) != 0));
	SETFLAGBIT(CF,(rem & 3u) >= 1u && (rem & 3u) <= 2u);
	unsigned int p = parity_lookup[rem & 0xFFu] ^ parity_lookup[quo & 0xFFu];
	if (bits >= 16u) p ^= parity_lookup[(rem >> 8u) & 0xFFu] ^ parity_lookup[(quo >> 8u) & 0xFFu];
	if (bits == 32u) p ^= parity_lookup[(rem >> 16u) & 0xFFu] ^ parity_lookup[(quo >> 16u) & 0xFFu] ^
		parity_lookup[(rem >> 24u) & 0xFFu] ^ parity_lookup[(quo >> 24u) & 0xFFu];
	SETFLAGBIT(PF,(p ^ FLAG_PF) != 0);	/* parity_lookup is FLAG_PF for even parity; as the macros' final ^FLAG_PF */
}

/* 32-bit SHLD/SHRD as the normal core computes them (instructions.h DSHLD, DSHRD), all flags
 * into reg_flags. A count of 0 (after masking to 5 bits) changes nothing */
uint32_t Flags_DShiftDword(uint32_t dst,uint32_t src,unsigned int count,bool left) {
	count &= 0x1fu;
	if (!count) return dst;
	lf_var2b = (uint8_t)count;
	lf_var1d = dst;
	if (left) {
		lf_resd = (dst << count) | (src >> (32u - count));
		lflags.type = t_DSHLd;
	}
	else {
		lf_resd = (dst >> count) | (src << (32u - count));
		lflags.type = t_DSHRd;
	}
	FillFlags();
	return lf_resd;
}

/* 8-bit and 16-bit RCL/RCR as the normal core does them (instructions.h RCLB, RCLW, RCRB, RCRW):
 * the count is masked to 5 bits, then taken modulo 9 or 17. A count of 0 modulo 9/17 changes
 * nothing, except that on pentium and later OF is set as for a rotate by 1. Only CF and OF
 * change. CF is read from reg_flags, which must be current: for cores that keep the flags
 * elsewhere and store them before calling this (dynamic_x86) */
uint32_t Flags_RotateCarry(uint32_t val,unsigned int count,unsigned int bits,bool left) {
	const uint32_t m = (bits == 8u) ? 0xFFu : 0xFFFFu,msb = (bits == 8u) ? 0x80u : 0x8000u;
	const uint32_t cf = reg_flags & 1u;
	uint32_t res;

	val &= m;
	count &= 0x1fu;
	if (!count) return val;
	const unsigned int n = count % (bits + 1u);
	if (left) {
		if (!n) {
			if (CPU_ArchitectureType >= CPU_ARCHTYPE_PENTIUM) SETFLAGBIT(OF,cf ^ ((val & msb) ? 1u : 0u));
			return val;
		}
		res = ((val << n) | (cf << (n - 1u)) | (val >> (bits + 1u - n))) & m;
		SETFLAGBIT(CF,(val >> (bits - n)) & 1u);
		SETFLAGBIT(OF,(reg_flags & 1u) ^ ((res & msb) ? 1u : 0u));
	}
	else {
		if (!n) {
			if (CPU_ArchitectureType >= CPU_ARCHTYPE_PENTIUM) SETFLAGBIT(OF,(val ^ (val << 1u)) & msb);
			return val;
		}
		res = ((val >> n) | (cf << (bits - n)) | (val << (bits + 1u - n))) & m;
		SETFLAGBIT(CF,(val >> (n - 1u)) & 1u);
		SETFLAGBIT(OF,(res ^ (res << 1u)) & msb);
	}
	return res;
}

/* One-operand MUL/IMUL into AX, DX:AX or EDX:EAX with the flags of the normal core's non-Pentium
 * rules (instructions.h MULB ... IMULD): CF=OF from the high half; MUL sets ZF and PF, IMUL ZF and
 * SF, from the low half; the other flags stay as they are in reg_flags. For cores that run MUL on
 * the host CPU (dynamic_x86), whose undefined flags differ. */
#define FMUL_PARITY16(x)  (parity_lookup[((unsigned int)((uint16_t)(x))>>8u)&0xffu]^parity_lookup[((uint8_t)(x))&0xffu]^FLAG_PF)
#define FMUL_PARITY32(x)  (FMUL_PARITY16(((uint32_t)(x))&0xffffu)^FMUL_PARITY16(((uint32_t)(x))>>16u)^FLAG_PF)
void Flags_Mul(uint32_t val,unsigned int bits,bool sign) {
	if (bits == 8u) {
		if (sign) {
			reg_ax = (uint16_t)((int16_t)(int8_t)reg_al * (int16_t)(int8_t)val);
			SETFLAGBIT(ZF,reg_al == 0);
			SETFLAGBIT(SF,reg_al & 0x80);
			const bool ov = !((reg_ax & 0xff80) == 0xff80 || (reg_ax & 0xff80) == 0x0000);
			SETFLAGBIT(CF,ov);SETFLAGBIT(OF,ov);
		}
		else {
			reg_ax = (uint16_t)(reg_al * (uint8_t)val);
			SETFLAGBIT(ZF,reg_al == 0 && CPU_ArchitectureType >= CPU_ARCHTYPE_286);
			SETFLAGBIT(PF,FMUL_PARITY16(reg_ax));
			SETFLAGBIT(CF,reg_ax & 0xff00);SETFLAGBIT(OF,reg_ax & 0xff00);
		}
	}
	else if (bits == 16u) {
		if (sign) {
			const int32_t temps = (int32_t)(int16_t)reg_ax * (int32_t)(int16_t)val;
			reg_ax = (uint16_t)temps;
			reg_dx = (uint16_t)((uint32_t)temps >> 16u);
			SETFLAGBIT(ZF,reg_ax == 0);
			SETFLAGBIT(SF,reg_ax & 0x8000);
			const bool ov = !(((uint32_t)temps & 0xffff8000u) == 0xffff8000u || ((uint32_t)temps & 0xffff8000u) == 0u);
			SETFLAGBIT(CF,ov);SETFLAGBIT(OF,ov);
		}
		else {
			const uint32_t tempu = (uint32_t)reg_ax * (uint32_t)(uint16_t)val;
			reg_ax = (uint16_t)tempu;
			reg_dx = (uint16_t)(tempu >> 16u);
			SETFLAGBIT(ZF,reg_ax == 0 && CPU_ArchitectureType >= CPU_ARCHTYPE_286);
			SETFLAGBIT(PF,FMUL_PARITY16(reg_ax)^FMUL_PARITY16(reg_dx)^FLAG_PF);
			SETFLAGBIT(CF,reg_dx != 0);SETFLAGBIT(OF,reg_dx != 0);
		}
	}
	else {
		if (sign) {
			const int64_t temps = (int64_t)(int32_t)reg_eax * (int64_t)(int32_t)val;
			reg_eax = (uint32_t)temps;
			reg_edx = (uint32_t)((uint64_t)temps >> 32u);
			SETFLAGBIT(ZF,reg_eax == 0);
			SETFLAGBIT(SF,reg_eax & 0x80000000u);
			const bool ov = !((reg_edx == 0xffffffffu && (reg_eax & 0x80000000u)) || (reg_edx == 0u && reg_eax < 0x80000000u));
			SETFLAGBIT(CF,ov);SETFLAGBIT(OF,ov);
		}
		else {
			const uint64_t tempu = (uint64_t)reg_eax * (uint64_t)val;
			reg_eax = (uint32_t)tempu;
			reg_edx = (uint32_t)(tempu >> 32u);
			SETFLAGBIT(ZF,reg_eax == 0 && CPU_ArchitectureType >= CPU_ARCHTYPE_286);
			SETFLAGBIT(PF,FMUL_PARITY32(reg_eax)^FMUL_PARITY32(reg_edx)^FLAG_PF);
			SETFLAGBIT(CF,reg_edx != 0);SETFLAGBIT(OF,reg_edx != 0);
		}
	}
}
#undef FMUL_PARITY16
#undef FMUL_PARITY32

/* CF     Carry Flag -- Set on high-order bit carry or borrow; cleared
          otherwise.
*/
uint32_t get_CF(void) {

	switch (lflags.type) {
	case t_UNKNOWN:
	case t_INCb:
	case t_INCw:
	case t_INCd:
	case t_DECb:
	case t_DECw:
	case t_DECd:
	case t_MUL:
		return GETFLAG(CF);
	case t_ADDb:	
		return (lf_resb<lf_var1b);
	case t_ADDw:	
		return (lf_resw<lf_var1w);
	case t_ADDd:
		return (lf_resd<lf_var1d);
	case t_ADCb:
		return (lf_resb < lf_var1b) || (lflags.oldcf && (lf_resb == lf_var1b));
	case t_ADCw:
		return (lf_resw < lf_var1w) || (lflags.oldcf && (lf_resw == lf_var1w));
	case t_ADCd:
		return (lf_resd < lf_var1d) || (lflags.oldcf && (lf_resd == lf_var1d));
	case t_SBBb:
		return (lf_var1b < lf_resb) || (lflags.oldcf && (lf_var2b==0xff));
	case t_SBBw:
		return (lf_var1w < lf_resw) || (lflags.oldcf && (lf_var2w==0xffff));
	case t_SBBd:
		return (lf_var1d < lf_resd) || (lflags.oldcf && (lf_var2d==0xffffffff));
	case t_SUBb:
	case t_CMPb:
		return (lf_var1b<lf_var2b);
	case t_SUBw:
	case t_CMPw:
		return (lf_var1w<lf_var2w);
	case t_SUBd:
	case t_CMPd:
		return (lf_var1d<lf_var2d);
	case t_SHLb:
		if (lf_var2b>8) return false;
		else return (lf_var1b >> (8-lf_var2b)) & 1;
	case t_SHLw:
		if (lf_var2b>16) return false;
		else return (lf_var1w >> (16-lf_var2b)) & 1;
	case t_SHLd:
	case t_DSHLw:	/* Hmm this is not correct for shift higher than 16 */
	case t_DSHLd:
		return (lf_var1d >> (32 - lf_var2b)) & 1;
	/* the 8086 does not mask the count: a count past the operand size shifts everything out (a C shift
	 * by 32 or more is undefined, and x86 hosts gave the low bit) */
	case t_SHRb:
		if (lf_var2b>8) return false;
		return (lf_var1b >> (lf_var2b - 1)) & 1;
	case t_RCRb:
		return (lf_var1b >> (lf_var2b - 1)) & 1;
	case t_SHRw:
		if (lf_var2b>16) return false;
		return (lf_var1w >> (lf_var2b - 1)) & 1;
	case t_RCRw:
		return (lf_var1w >> (lf_var2b - 1)) & 1;
	case t_RCRd:
	case t_SHRd:
	case t_DSHRw:	/* Hmm this is not correct for shift higher than 16 */
	case t_DSHRd:
		return (lf_var1d >> (lf_var2b - 1)) & 1;
	case t_SARb:
		return (((int8_t) lf_var1b) >> (lf_var2b > 8 ? 7 : lf_var2b - 1)) & 1;
	case t_SARw:
		return (((int16_t) lf_var1w) >> (lf_var2b > 16 ? 15 : lf_var2b - 1)) & 1;
	case t_SARd:
		return (((int32_t) lf_var1d) >> (lf_var2b - 1)) & 1;
	case t_NEGb:
		return lf_var1b;
	case t_NEGw:
		return lf_var1w;
	case t_NEGd:
		return lf_var1d;
	case t_ORb:
	case t_ORw:
	case t_ORd:
	case t_ANDb:
	case t_ANDw:
	case t_ANDd:
	case t_XORb:
	case t_XORw:
	case t_XORd:
	case t_TESTb:
	case t_TESTw:
	case t_TESTd:
		return false;	/* Set to false */
	case t_DIV:
		return false;	/* Unknown */
	default:
		LOG(LOG_CPU,LOG_ERROR)("get_CF Unknown %d",(int)lflags.type);
	}
	return 0;
}

/* AF     Adjust flag -- Set on carry from or borrow to the low order
            four bits of   AL; cleared otherwise. Used for decimal
            arithmetic.
*/
uint32_t get_AF(void) {
	Bitu type=lflags.type;
	switch (type) {
	case t_UNKNOWN:
		return GETFLAG(AF);
	case t_ADDb:	
	case t_ADCb:
	case t_SBBb:
	case t_SUBb:
	case t_CMPb:
		return ((lf_var1b ^ lf_var2b) ^ lf_resb) & 0x10;
	case t_ADDw:
	case t_ADCw:
	case t_SBBw:
	case t_SUBw:
	case t_CMPw:
		return ((lf_var1w ^ lf_var2w) ^ lf_resw) & 0x10;
	case t_ADCd:
	case t_ADDd:
	case t_SBBd:
	case t_SUBd:
	case t_CMPd:
		return ((lf_var1d ^ lf_var2d) ^ lf_resd) & 0x10;
	case t_INCb:
		return (lf_resb & 0x0f) == 0;
	case t_INCw:
		return (lf_resw & 0x0f) == 0;
	case t_INCd:
		return (lf_resd & 0x0f) == 0;
	case t_DECb:
		return (lf_resb & 0x0f) == 0x0f;
	case t_DECw:
		return (lf_resw & 0x0f) == 0x0f;
	case t_DECd:
		return (lf_resd & 0x0f) == 0x0f;
	case t_NEGb:
		return lf_var1b & 0x0f;
	case t_NEGw:
		return lf_var1w & 0x0f;
	case t_NEGd:
		return lf_var1d & 0x0f;
	case t_SHLb:
	case t_SHRb:
	case t_SARb:
		return lf_var2b & 0x1f;
	case t_SHLw:
	case t_SHRw:
	case t_SARw:
		return lf_var2w & 0x1f;
	case t_SHLd:
	case t_SHRd:
	case t_SARd:
		return lf_var2d & 0x1f;
	case t_ORb:
	case t_ORw:
	case t_ORd:
	case t_ANDb:
	case t_ANDw:
	case t_ANDd:
	case t_XORb:
	case t_XORw:
	case t_XORd:
	case t_TESTb:
	case t_TESTw:
	case t_TESTd:
	case t_DIV:
	case t_MUL:
		return false;			          /* Unknown */
	case t_DSHLw:
	case t_DSHLd:
	case t_DSHRw:
	case t_DSHRd:
		return CPU_IsPentiumP5() ? FLAG_AF : 0;	/* undefined; the Pentium sets it */
	default:
		LOG(LOG_CPU,LOG_ERROR)("get_AF Unknown %d",(int)lflags.type);
	}
	return 0;
}

/* ZF     Zero Flag -- Set if result is zero; cleared otherwise.
*/

uint32_t get_ZF(void) {
	Bitu type=lflags.type;
	switch (type) {
	case t_UNKNOWN:
		return GETFLAG(ZF);
	case t_ADDb:	
	case t_ORb:
	case t_ADCb:
	case t_SBBb:
	case t_ANDb:
	case t_XORb:
	case t_SUBb:
	case t_CMPb:
	case t_INCb:
	case t_DECb:
	case t_TESTb:
	case t_SHLb:
	case t_SHRb:
	case t_SARb:
	case t_NEGb:
		return (lf_resb==0);
	case t_ADDw:	
	case t_ORw:
	case t_ADCw:
	case t_SBBw:
	case t_ANDw:
	case t_XORw:
	case t_SUBw:
	case t_CMPw:
	case t_INCw:
	case t_DECw:
	case t_TESTw:
	case t_SHLw:
	case t_SHRw:
	case t_SARw:
	case t_DSHLw:
	case t_DSHRw:
	case t_NEGw:
		return (lf_resw==0);
	case t_ADDd:
	case t_ORd:
	case t_ADCd:
	case t_SBBd:
	case t_ANDd:
	case t_XORd:
	case t_SUBd:
	case t_CMPd:
	case t_INCd:
	case t_DECd:
	case t_TESTd:
	case t_SHLd:
	case t_SHRd:
	case t_SARd:
	case t_DSHLd:
	case t_DSHRd:
	case t_NEGd:
		return (lf_resd==0);
	case t_DIV:
	case t_MUL:
		return false;		/* Unknown */
	default:
		LOG(LOG_CPU,LOG_ERROR)("get_ZF Unknown %d",(int)lflags.type);
	}
	return false;
}
/* SF     Sign Flag -- Set equal to high-order bit of result (0 is
            positive, 1 if negative).
*/
uint32_t get_SF(void) {
	Bitu type=lflags.type;
	switch (type) {
	case t_UNKNOWN:
		return GETFLAG(SF);
	case t_ADDb:
	case t_ORb:
	case t_ADCb:
	case t_SBBb:
	case t_ANDb:
	case t_XORb:
	case t_SUBb:
	case t_CMPb:
	case t_INCb:
	case t_DECb:
	case t_TESTb:
	case t_SHLb:
	case t_SHRb:
	case t_SARb:
	case t_NEGb:
		return	(lf_resb&0x80);
	case t_ADDw:
	case t_ORw:
	case t_ADCw:
	case t_SBBw:
	case t_ANDw:
	case t_XORw:
	case t_SUBw:
	case t_CMPw:
	case t_INCw:
	case t_DECw:
	case t_TESTw:
	case t_SHLw:
	case t_SHRw:
	case t_SARw:
	case t_DSHLw:
	case t_DSHRw:
	case t_NEGw:
		return	(lf_resw&0x8000);
	case t_ADDd:
	case t_ORd:
	case t_ADCd:
	case t_SBBd:
	case t_ANDd:
	case t_XORd:
	case t_SUBd:
	case t_CMPd:
	case t_INCd:
	case t_DECd:
	case t_TESTd:
	case t_SHLd:
	case t_SHRd:
	case t_SARd:
	case t_DSHLd:
	case t_DSHRd:
	case t_NEGd:
		return	(lf_resd&0x80000000);
	case t_DIV:
	case t_MUL:
		return false;	/* Unknown */
	default:
		LOG(LOG_CPU,LOG_ERROR)("get_SF Unknown %d",(int)lflags.type);
	}
	return false;

}
uint32_t get_OF(void) {
	Bitu type=lflags.type;
	switch (type) {
	case t_UNKNOWN:
	case t_MUL:
		return GETFLAG(OF);
	case t_ADDb:
	case t_ADCb:
		return ((lf_var1b ^ lf_var2b ^ 0x80) & (lf_resb ^ lf_var2b)) & 0x80;
	case t_ADDw:
	case t_ADCw:
		return ((lf_var1w ^ lf_var2w ^ 0x8000) & (lf_resw ^ lf_var2w)) & 0x8000;
	case t_ADDd:
	case t_ADCd:
		return ((lf_var1d ^ lf_var2d ^ 0x80000000) & (lf_resd ^ lf_var2d)) & 0x80000000;
	case t_SBBb:
	case t_SUBb:
	case t_CMPb:
		return ((lf_var1b ^ lf_var2b) & (lf_var1b ^ lf_resb)) & 0x80;
	case t_SBBw:
	case t_SUBw:
	case t_CMPw:
		return ((lf_var1w ^ lf_var2w) & (lf_var1w ^ lf_resw)) & 0x8000;
	case t_SBBd:
	case t_SUBd:
	case t_CMPd:
		return ((lf_var1d ^ lf_var2d) & (lf_var1d ^ lf_resd)) & 0x80000000;
	case t_INCb:
		return (lf_resb == 0x80);
	case t_INCw:
		return (lf_resw == 0x8000);
	case t_INCd:
		return (lf_resd == 0x80000000);
	case t_DECb:
		return (lf_resb == 0x7f);
	case t_DECw:
		return (lf_resw == 0x7fff);
	case t_DECd:
		return (lf_resd == 0x7fffffff);
	case t_NEGb:
		return (lf_var1b == 0x80);
	case t_NEGw:
		return (lf_var1w == 0x8000);
	case t_NEGd:
		return (lf_var1d == 0x80000000);
	case t_SHLb:
		return (lf_resb ^ lf_var1b) & 0x80;
	case t_SHLw:
		return (lf_resw ^ lf_var1w) & 0x8000;
	case t_DSHRw:		/* lf_var1d = op2:op1, lf_var1w is the original destination */
		if (CPU_IsPentiumP5()) return (lf_resw ^ (lf_resw << 1u)) & 0x8000;
		return (lf_resw ^ lf_var1w) & 0x8000;
	case t_DSHLw:		/* lf_var1d = op1:op2, the original destination is the high word */
		if (CPU_IsPentiumP5()) return ((lf_resw >> 15u) ^ get_CF()) & 1u;
		return (lf_resw ^ (lf_var1d >> 16u)) & 0x8000;
	case t_SHLd:
		return (lf_resd ^ lf_var1d) & 0x80000000;
	case t_DSHLd:
		if (CPU_IsPentiumP5()) return ((lf_resd >> 31u) ^ get_CF()) & 1u;
		return (lf_resd ^ lf_var1d) & 0x80000000;
	case t_DSHRd:
		if (CPU_IsPentiumP5()) return (lf_resd ^ (lf_resd << 1u)) & 0x80000000;
		return (lf_resd ^ lf_var1d) & 0x80000000;
	case t_SHRb:
		if ((lf_var2b&0x1f)==1) return (lf_var1b > 0x80);
		else return false;
	case t_SHRw:
		if ((lf_var2b&0x1f)==1) return (lf_var1w > 0x8000);
		else return false;
	case t_SHRd:
		if ((lf_var2b&0x1f)==1) return (lf_var1d > 0x80000000);
		else return false;
	case t_ORb:
	case t_ORw:
	case t_ORd:
	case t_ANDb:
	case t_ANDw:
	case t_ANDd:
	case t_XORb:
	case t_XORw:
	case t_XORd:
	case t_TESTb:
	case t_TESTw:
	case t_TESTd:
	case t_SARb:
	case t_SARw:
	case t_SARd:
		return false;			/* Return false */
	case t_DIV:
		return false;		/* Unknown */
	default:
		LOG(LOG_CPU,LOG_ERROR)("get_OF Unknown %d",(int)lflags.type);
	}
	return false;
}

#define PARITY16(x)  (parity_lookup[((x)>>8)&0xff]^parity_lookup[(x)&0xff]^FLAG_PF)
#define PARITY32(x)  (PARITY16((x)&0xffff)^PARITY16(((x)>>16)&0xffff)^FLAG_PF)

uint16_t parity_lookup[256] = {
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0,
  FLAG_PF, 0, 0, FLAG_PF, 0, FLAG_PF, FLAG_PF, 0, 0, FLAG_PF, FLAG_PF, 0, FLAG_PF, 0, 0, FLAG_PF
  };

uint32_t get_PF(void) {
	switch (lflags.type) {
	case t_UNKNOWN:
		return GETFLAG(PF);
	case t_XORd:
	case t_ADDd:
	case t_SUBd:
	case t_ANDd:
	case t_ADCd:
	case t_SHRd:
	case t_SHLd:
	case t_SARd:
	case t_ORd:
		return	PARITY32(lf_resd);
	case t_XORw:
	case t_ADDw:
	case t_SUBw:
	case t_ANDw:
	case t_ADCw:
	case t_SHRw:
	case t_SHLw:
	case t_SARw:
	case t_ORw:
		return	PARITY16(lf_resw);
	default:
		return	(parity_lookup[lf_resb]);
	}
	return 0;
}


#if 0

Bitu FillFlags(void) {
//	if (lflags.type==t_UNKNOWN) return reg_flags;
	Bitu new_word=(reg_flags & ~FLAG_MASK);
	if (get_CF()) new_word|=FLAG_CF;
	if (get_PF()) new_word|=FLAG_PF;
	if (get_AF()) new_word|=FLAG_AF;
	if (get_ZF()) new_word|=FLAG_ZF;
	if (get_SF()) new_word|=FLAG_SF;
	if (get_OF()) new_word|=FLAG_OF;
	reg_flags=new_word;
	lflags.type=t_UNKNOWN;
	return reg_flags;
}

#else

#define DOFLAG_PF	reg_flags=(reg_flags & ~FLAG_PF) | parity_lookup[lf_resb];

#define DOFLAG_AF	reg_flags=(reg_flags & ~FLAG_AF) | (((lf_var1b ^ lf_var2b) ^ lf_resb) & 0x10U);

#define DOFLAG_ZFb	SETFLAGBIT(ZF,lf_resb==0);
#define DOFLAG_ZFw	SETFLAGBIT(ZF,lf_resw==0);
#define DOFLAG_ZFd	SETFLAGBIT(ZF,lf_resd==0);

#define DOFLAG_SFb	reg_flags=(reg_flags & ~FLAG_SF) | ((lf_resb & 0x80U) >> 0U);
#define DOFLAG_SFw	reg_flags=(reg_flags & ~FLAG_SF) | ((lf_resw & 0x8000U) >> 8U);
#define DOFLAG_SFd	reg_flags=(reg_flags & ~FLAG_SF) | ((lf_resd & 0x80000000U) >> 24U);

#define SETCF(NEWBIT) reg_flags=(reg_flags & ~FLAG_CF)|(NEWBIT);

#define SET_FLAG SETFLAGBIT

Bitu FillFlags(void) {
	switch (lflags.type) {
	case t_UNKNOWN:
		break;
	case t_ADDb:	
		SET_FLAG(CF,(lf_resb<lf_var1b));
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,((lf_var1b ^ lf_var2b ^ 0x80) & (lf_resb ^ lf_var1b)) & 0x80);
		DOFLAG_PF;
		break;
	case t_ADDw:	
		SET_FLAG(CF,(lf_resw<lf_var1w));
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,((lf_var1w ^ lf_var2w ^ 0x8000) & (lf_resw ^ lf_var1w)) & 0x8000);
		DOFLAG_PF;
		break;
	case t_ADDd:
		SET_FLAG(CF,(lf_resd<lf_var1d));
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,((lf_var1d ^ lf_var2d ^ 0x80000000) & (lf_resd ^ lf_var1d)) & 0x80000000);
		DOFLAG_PF;
		break;
	case t_ADCb:
		SET_FLAG(CF,(lf_resb < lf_var1b) || (lflags.oldcf && (lf_resb == lf_var1b)));
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,((lf_var1b ^ lf_var2b ^ 0x80) & (lf_resb ^ lf_var1b)) & 0x80);
		DOFLAG_PF;
		break;
	case t_ADCw:
		SET_FLAG(CF,(lf_resw < lf_var1w) || (lflags.oldcf && (lf_resw == lf_var1w)));
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,((lf_var1w ^ lf_var2w ^ 0x8000) & (lf_resw ^ lf_var1w)) & 0x8000);
		DOFLAG_PF;
		break;
	case t_ADCd:
		SET_FLAG(CF,(lf_resd < lf_var1d) || (lflags.oldcf && (lf_resd == lf_var1d)));
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,((lf_var1d ^ lf_var2d ^ 0x80000000) & (lf_resd ^ lf_var1d)) & 0x80000000);
		DOFLAG_PF;
		break;


	case t_SBBb:
		SET_FLAG(CF,(lf_var1b < lf_resb) || (lflags.oldcf && (lf_var2b==0xff)));
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,(lf_var1b ^ lf_var2b) & (lf_var1b ^ lf_resb) & 0x80);
		DOFLAG_PF;
		break;
	case t_SBBw:
		SET_FLAG(CF,(lf_var1w < lf_resw) || (lflags.oldcf && (lf_var2w==0xffff)));
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,(lf_var1w ^ lf_var2w) & (lf_var1w ^ lf_resw) & 0x8000);
		DOFLAG_PF;
		break;
	case t_SBBd:
		SET_FLAG(CF,(lf_var1d < lf_resd) || (lflags.oldcf && (lf_var2d==0xffffffff)));
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,(lf_var1d ^ lf_var2d) & (lf_var1d ^ lf_resd) & 0x80000000);
		DOFLAG_PF;
		break;
	

	case t_SUBb:
	case t_CMPb:
		SET_FLAG(CF,(lf_var1b<lf_var2b));
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,(lf_var1b ^ lf_var2b) & (lf_var1b ^ lf_resb) & 0x80);
		DOFLAG_PF;
		break;
	case t_SUBw:
	case t_CMPw:
		SET_FLAG(CF,(lf_var1w<lf_var2w));
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,(lf_var1w ^ lf_var2w) & (lf_var1w ^ lf_resw) & 0x8000);
		DOFLAG_PF;
		break;
	case t_SUBd:
	case t_CMPd:
		SET_FLAG(CF,(lf_var1d<lf_var2d));
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,(lf_var1d ^ lf_var2d) & (lf_var1d ^ lf_resd) & 0x80000000);
		DOFLAG_PF;
		break;


	case t_ORb:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	case t_ORw:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	case t_ORd:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	
	
	case t_TESTb:
	case t_ANDb:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	case t_TESTw:
	case t_ANDw:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	case t_TESTd:
	case t_ANDd:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;

	
	case t_XORb:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	case t_XORw:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;
	case t_XORd:
		SET_FLAG(CF,false);
		SET_FLAG(AF,false);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		break;


	case t_SHLb:
		if (lf_var2b>8) SET_FLAG(CF,false);
		else SET_FLAG(CF,(lf_var1b >> (8-lf_var2b)) & 1);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,((unsigned int)lf_resb >> 7U) ^ GETFLAG(CF)); /* MSB of result XOR CF. WARNING: This only works because FLAGS_CF == 1 */
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2b&0x1f));
		break;
	case t_SHLw:
		if (lf_var2b>16) SET_FLAG(CF,false);
		else SET_FLAG(CF,(lf_var1w >> (16-lf_var2b)) & 1);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,((unsigned int)lf_resw >> 15U) ^ GETFLAG(CF)); /* MSB of result XOR CF. WARNING: This only works because FLAGS_CF == 1 */
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2w&0x1f));
		break;
	case t_SHLd:
		SET_FLAG(CF,(lf_var1d >> (32 - lf_var2b)) & 1);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,((unsigned int)lf_resd >> 31U) ^ GETFLAG(CF)); /* MSB of result XOR CF. WARNING: This only works because FLAGS_CF == 1 */
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2d&0x1f));
		break;


	case t_DSHLw:
		SET_FLAG(CF,(lf_var1d >> (32 - lf_var2b)) & 1);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		if (CPU_IsPentiumP5()) {	/* Pentium, any count: OF = MSB XOR CF, AF set */
			SET_FLAG(OF,((lf_resw >> 15u) ^ GETFLAG(CF)) & 1u);
			SET_FLAG(AF,true);
		}
		else SET_FLAG(OF,(lf_resw ^ (lf_var1d >> 16u)) & 0x8000);	/* lf_var1d = op1:op2, the original destination is the high word */
		DOFLAG_PF;
		break;
	case t_DSHLd:
		SET_FLAG(CF,(lf_var1d >> (32 - lf_var2b)) & 1);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		if (CPU_IsPentiumP5()) {
			SET_FLAG(OF,((lf_resd >> 31u) ^ GETFLAG(CF)) & 1u);
			SET_FLAG(AF,true);
		}
		else SET_FLAG(OF,(lf_resd ^ lf_var1d) & 0x80000000);
		DOFLAG_PF;
		break;


	case t_SHRb:
		SET_FLAG(CF,(lf_var2b > 8) ? 0 : ((lf_var1b >> (lf_var2b - 1)) & 1));	/* 8086: no count masking */
		DOFLAG_ZFb;
		DOFLAG_SFb;
		if ((lf_var2b&0x1f)==1) SET_FLAG(OF,(lf_var1b >= 0x80));
		else SET_FLAG(OF,false);
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2b&0x1f));
		break;
	case t_SHRw:
		SET_FLAG(CF,(lf_var2b > 16) ? 0 : ((lf_var1w >> (lf_var2b - 1)) & 1));	/* 8086: no count masking */
		DOFLAG_ZFw;
		DOFLAG_SFw;
		if ((lf_var2w&0x1f)==1) SET_FLAG(OF,(lf_var1w >= 0x8000));
		else SET_FLAG(OF,false);
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2w&0x1f));
		break;
	case t_SHRd:
		SET_FLAG(CF,(lf_var1d >> (lf_var2b - 1)) & 1);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		if ((lf_var2d&0x1f)==1) SET_FLAG(OF,(lf_var1d >= 0x80000000));
		else SET_FLAG(OF,false);
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2d&0x1f));
		break;

	
	case t_DSHRw:	/* Hmm this is not correct for shift higher than 16 */
		SET_FLAG(CF,(lf_var1d >> (lf_var2b - 1)) & 1);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		if (CPU_IsPentiumP5()) {	/* Pentium, any count: OF = top two result bits XORed, AF set */
			SET_FLAG(OF,(lf_resw ^ (lf_resw << 1u)) & 0x8000);
			SET_FLAG(AF,true);
		}
		else SET_FLAG(OF,(lf_resw ^ lf_var1w) & 0x8000);
		DOFLAG_PF;
		break;
	case t_DSHRd:
		SET_FLAG(CF,(lf_var1d >> (lf_var2b - 1)) & 1);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		if (CPU_IsPentiumP5()) {
			SET_FLAG(OF,(lf_resd ^ (lf_resd << 1u)) & 0x80000000);
			SET_FLAG(AF,true);
		}
		else SET_FLAG(OF,(lf_resd ^ lf_var1d) & 0x80000000);
		DOFLAG_PF;
		break;


	case t_SARb:
		SET_FLAG(CF,(((int8_t) lf_var1b) >> (lf_var2b > 8 ? 7 : lf_var2b - 1)) & 1);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2b&0x1f));
		break;
	case t_SARw:
		SET_FLAG(CF,(((int16_t) lf_var1w) >> (lf_var2b > 16 ? 15 : lf_var2b - 1)) & 1);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2w&0x1f));
		break;
	case t_SARd:
		SET_FLAG(CF,(((int32_t) lf_var1d) >> (lf_var2b - 1)) & 1);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,false);
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2d&0x1f));
		break;

	case t_INCb:
		SET_FLAG(AF,(lf_resb & 0x0f) == 0);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,(lf_resb == 0x80));
		DOFLAG_PF;
		break;
	case t_INCw:
		SET_FLAG(AF,(lf_resw & 0x0f) == 0);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,(lf_resw == 0x8000));
		DOFLAG_PF;
		break;
	case t_INCd:
		SET_FLAG(AF,(lf_resd & 0x0f) == 0);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,(lf_resd == 0x80000000));
		DOFLAG_PF;
		break;

	case t_DECb:
		SET_FLAG(AF,(lf_resb & 0x0f) == 0x0f);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,(lf_resb == 0x7f));
		DOFLAG_PF;
		break;
	case t_DECw:
		SET_FLAG(AF,(lf_resw & 0x0f) == 0x0f);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,(lf_resw == 0x7fff));
		DOFLAG_PF;
		break;
	case t_DECd:
		SET_FLAG(AF,(lf_resd & 0x0f) == 0x0f);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,(lf_resd == 0x7fffffff));
		DOFLAG_PF;
		break;

	case t_NEGb:
		SET_FLAG(CF,(lf_var1b!=0));
		SET_FLAG(AF,(lf_resb & 0x0f) != 0);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		SET_FLAG(OF,(lf_var1b == 0x80));
		DOFLAG_PF;
		break;
	case t_NEGw:
		SET_FLAG(CF,(lf_var1w!=0));
		SET_FLAG(AF,(lf_resw & 0x0f) != 0);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		SET_FLAG(OF,(lf_var1w == 0x8000));
		DOFLAG_PF;
		break;
	case t_NEGd:
		SET_FLAG(CF,(lf_var1d!=0));
		SET_FLAG(AF,(lf_resd & 0x0f) != 0);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		SET_FLAG(OF,(lf_var1d == 0x80000000));
		DOFLAG_PF;
		break;

	
	case t_DIV:
	case t_MUL:
		break;

	default:
		LOG(LOG_CPU,LOG_ERROR)("Unhandled flag type %d",(int)lflags.type);
		return 0;
	}
	lflags.type=t_UNKNOWN;
	return reg_flags;
}

void FillFlagsNoCFOF(void) {
	switch (lflags.type) {
	case t_UNKNOWN:
		return;
	case t_ADDb:	
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_ADDw:	
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_ADDd:
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;
	case t_ADCb:
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_ADCw:
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_ADCd:
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;


	case t_SBBb:
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_SBBw:
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_SBBd:
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;
	

	case t_SUBb:
	case t_CMPb:
		DOFLAG_AF;
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_SUBw:
	case t_CMPw:
		DOFLAG_AF;
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_SUBd:
	case t_CMPd:
		DOFLAG_AF;
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;


	case t_ORb:
		SET_FLAG(AF,false);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_ORw:
		SET_FLAG(AF,false);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_ORd:
		SET_FLAG(AF,false);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;
	
	
	case t_TESTb:
	case t_ANDb:
		SET_FLAG(AF,false);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_TESTw:
	case t_ANDw:
		SET_FLAG(AF,false);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_TESTd:
	case t_ANDd:
		SET_FLAG(AF,false);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;

	
	case t_XORb:
		SET_FLAG(AF,false);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_XORw:
		SET_FLAG(AF,false);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_XORd:
		SET_FLAG(AF,false);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;


	case t_SHLb:
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2b&0x1f));
		break;
	case t_SHLw:
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2w&0x1f));
		break;
	case t_SHLd:
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2d&0x1f));
		break;


	case t_DSHLw:
	case t_DSHRw:
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		if (CPU_IsPentiumP5()) SET_FLAG(AF,true);
		break;
	case t_DSHLd:
	case t_DSHRd:
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		if (CPU_IsPentiumP5()) SET_FLAG(AF,true);
		break;


	case t_SHRb:
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2b&0x1f));
		break;
	case t_SHRw:
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2w&0x1f));
		break;
	case t_SHRd:
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2d&0x1f));
		break;

	


	case t_SARb:
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2b&0x1f));
		break;
	case t_SARw:
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2w&0x1f));
		break;
	case t_SARd:
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		SET_FLAG(AF,(lf_var2d&0x1f));
		break;

	case t_INCb:
		SET_FLAG(AF,(lf_resb & 0x0f) == 0);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_INCw:
		SET_FLAG(AF,(lf_resw & 0x0f) == 0);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_INCd:
		SET_FLAG(AF,(lf_resd & 0x0f) == 0);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;

	case t_DECb:
		SET_FLAG(AF,(lf_resb & 0x0f) == 0x0f);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_DECw:
		SET_FLAG(AF,(lf_resw & 0x0f) == 0x0f);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_DECd:
		SET_FLAG(AF,(lf_resd & 0x0f) == 0x0f);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;

	case t_NEGb:
		SET_FLAG(AF,(lf_resb & 0x0f) != 0);
		DOFLAG_ZFb;
		DOFLAG_SFb;
		DOFLAG_PF;
		break;
	case t_NEGw:
		SET_FLAG(AF,(lf_resw & 0x0f) != 0);
		DOFLAG_ZFw;
		DOFLAG_SFw;
		DOFLAG_PF;
		break;
	case t_NEGd:
		SET_FLAG(AF,(lf_resd & 0x0f) != 0);
		DOFLAG_ZFd;
		DOFLAG_SFd;
		DOFLAG_PF;
		break;

	
	case t_DIV:
	case t_MUL:
		break;

	default:
		LOG(LOG_CPU,LOG_ERROR)("Unhandled flag type %d",(int)lflags.type);
		break;
	}
	lflags.type=t_UNKNOWN;
}

void DestroyConditionFlags(void) {
	lflags.type=t_UNKNOWN;
}

#endif

// save state support
void POD_Save_CPU_Flags( std::ostream& stream )
{
	// - pure data
	WRITE_POD( &lflags, lflags );
}

void POD_Load_CPU_Flags( std::istream& stream )
{
	// - pure data
	READ_POD( &lflags, lflags );
}
