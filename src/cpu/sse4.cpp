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

/* SSSE3, SSE4.1 and SSE4.2 (0F 38 and 0F 3A), CRC32 and POPCNT. The floating point part is in sse_fp.cpp */

#include "dosbox.h"

#include <type_traits>
#include "cpu.h"
#include "regs.h"
#include "sse_fp.h"
#include "sse4.h"

namespace {

/* the elements of a register, whatever the byte order of the host is */
template <typename T> inline T get(const XMM_Reg &r,const unsigned i) {
	return (T)(r.u64[(i * sizeof(T)) >> 3u] >> (((i * sizeof(T)) & 7u) * 8u));
}
template <typename T> inline void put(XMM_Reg &r,const unsigned i,const T v) {
	typedef typename std::make_unsigned<T>::type U;
	const unsigned sh = (unsigned)((i * sizeof(T)) & 7u) * 8u;
	uint64_t &q = r.u64[(i * sizeof(T)) >> 3u];
	q = (q & ~((uint64_t)(U)~(U)0 << sh)) | ((uint64_t)(U)v << sh);
}

inline int32_t sat16(const int32_t v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

/* n elements: d = f(d,s) */
template <typename T,typename F> inline void each(XMM_Reg &d,const XMM_Reg &s,const unsigned bytes,F f) {
	for (unsigned i=0;i < bytes / sizeof(T);i++) put<T>(d,i,(T)f(get<T>(d,i),get<T>(s,i)));
}
/* neighbours: first those of d, then those of s */
template <typename T,typename F> inline void horizontal(XMM_Reg &d,const XMM_Reg &s,const unsigned bytes,F f) {
	const unsigned n = bytes / (unsigned)sizeof(T);
	XMM_Reg r;
	r.u64[0] = r.u64[1] = 0;
	for (unsigned i=0;i < n;i++) {
		const XMM_Reg &from = i < n / 2u ? d : s;
		const unsigned k = (i % (n / 2u)) * 2u;
		put<T>(r,i,(T)f(get<T>(from,k),get<T>(from,k + 1u)));
	}
	d = r;
}
template <typename T> inline T sign(const T a,const T b) { return b < 0 ? (T)(0 - a) : b == 0 ? (T)0 : a; }
template <typename S,typename D> inline void extend(XMM_Reg &d,const XMM_Reg &s) {
	for (unsigned i=0;i < 16u / sizeof(D);i++) put<D>(d,i,(D)get<S>(s,i));
}
/* mask: the sign bits of XMM0 */
template <typename T> inline void blendv(XMM_Reg &d,const XMM_Reg &s,const XMM_Reg &mask) {
	for (unsigned i=0;i < 16u / sizeof(T);i++) if (get<T>(mask,i) < 0) put<T>(d,i,get<T>(s,i));
}
template <typename T> inline void blend(XMM_Reg &d,const XMM_Reg &s,const unsigned imm) {
	for (unsigned i=0;i < 16u / sizeof(T);i++) if ((imm >> i) & 1u) put<T>(d,i,get<T>(s,i));
}

/* SSSE3, for 8 bytes (MMX) or 16 */
void ssse3(const uint8_t op,XMM_Reg &d,const XMM_Reg &s,const unsigned bytes) {
	switch (op) {
		case 0x00: { /* PSHUFB */
			const XMM_Reg a = d;
			for (unsigned i=0;i < bytes;i++) {
				const uint8_t k = get<uint8_t>(s,i);
				put<uint8_t>(d,i,(k & 0x80u) ? (uint8_t)0 : get<uint8_t>(a,k & (bytes - 1u)));
			}
			break;
		}
		case 0x01: horizontal<uint16_t>(d,s,bytes,[](uint16_t a,uint16_t b) { return a + b; }); break;			/* PHADDW */
		case 0x02: horizontal<uint32_t>(d,s,bytes,[](uint32_t a,uint32_t b) { return a + b; }); break;			/* PHADDD */
		case 0x03: horizontal<int16_t>(d,s,bytes,[](int16_t a,int16_t b) { return sat16((int32_t)a + b); }); break;	/* PHADDSW */
		case 0x04: { /* PMADDUBSW */
			for (unsigned i=0;i < bytes / 2u;i++) {
				const int32_t v = (int32_t)get<uint8_t>(d,i * 2u) * get<int8_t>(s,i * 2u) +
					(int32_t)get<uint8_t>(d,i * 2u + 1u) * get<int8_t>(s,i * 2u + 1u);
				put<int16_t>(d,i,(int16_t)sat16(v));
			}
			break;
		}
		case 0x05: horizontal<uint16_t>(d,s,bytes,[](uint16_t a,uint16_t b) { return a - b; }); break;			/* PHSUBW */
		case 0x06: horizontal<uint32_t>(d,s,bytes,[](uint32_t a,uint32_t b) { return a - b; }); break;			/* PHSUBD */
		case 0x07: horizontal<int16_t>(d,s,bytes,[](int16_t a,int16_t b) { return sat16((int32_t)a - b); }); break;	/* PHSUBSW */
		case 0x08: each<int8_t>(d,s,bytes,sign<int8_t>); break;		/* PSIGNB */
		case 0x09: each<int16_t>(d,s,bytes,sign<int16_t>); break;	/* PSIGNW */
		case 0x0A: /* PSIGND */
			each<uint32_t>(d,s,bytes,[](uint32_t a,uint32_t b) { return (b >> 31u) ? 0u - a : b == 0 ? 0u : a; });
			break;
		case 0x0B: /* PMULHRSW */
			each<int16_t>(d,s,bytes,[](int16_t a,int16_t b) { return ((((int32_t)a * b) >> 14) + 1) >> 1; });
			break;
		case 0x1C: each<int8_t>(d,s,bytes,[](int8_t,int8_t b) { return b < 0 ? 0 - b : b; }); break;	/* PABSB */
		case 0x1D: each<int16_t>(d,s,bytes,[](int16_t,int16_t b) { return b < 0 ? 0 - b : b; }); break;	/* PABSW */
		case 0x1E: each<uint32_t>(d,s,bytes,[](uint32_t,uint32_t b) { return (b >> 31u) ? 0u - b : b; }); break; /* PABSD */
	}
}
void palignr(XMM_Reg &d,const XMM_Reg &s,const unsigned bytes,const unsigned n) {
	const XMM_Reg a = d;
	for (unsigned i=0;i < bytes;i++) {
		const unsigned k = i + n;
		put<uint8_t>(d,i,k < bytes ? get<uint8_t>(s,k) : k < bytes * 2u ? get<uint8_t>(a,k - bytes) : (uint8_t)0);
	}
}

/* PCMPESTRM, PCMPESTRI, PCMPISTRM, PCMPISTRI. a = d and b = s, with the names of Intel's manual */
template <typename T> void string_compare(SSE4_Operand &o,const bool explicit_length) {
	const unsigned n = 16u / (unsigned)sizeof(T);
	unsigned la = 0,lb = 0;

	if (explicit_length) {
		const auto length = [n](const uint64_t v) {
			const uint64_t u = (v >> 63u) ? 0u - v : v;
			return u > n ? n : (unsigned)u;
		};
		la = length(o.rax); lb = length(o.rdx);
	}
	else {
		while (la < n && get<T>(o.d,la) != 0) la++;
		while (lb < n && get<T>(o.s,lb) != 0) lb++;
	}

	unsigned r = 0;
	switch ((o.imm >> 2u) & 3u) {
		case 0: /* equal any */
			for (unsigned j=0;j < lb;j++) for (unsigned i=0;i < la;i++)
				if (get<T>(o.d,i) == get<T>(o.s,j)) r |= 1u << j;
			break;
		case 1: /* ranges */
			for (unsigned j=0;j < lb;j++) for (unsigned i=0;i + 1u < la;i+=2u)
				if (get<T>(o.s,j) >= get<T>(o.d,i) && get<T>(o.s,j) <= get<T>(o.d,i + 1u)) r |= 1u << j;
			break;
		case 2: /* equal each */
			for (unsigned j=0;j < n;j++)
				if (j < la && j < lb ? get<T>(o.d,j) == get<T>(o.s,j) : (j >= la && j >= lb)) r |= 1u << j;
			break;
		default: /* equal ordered */
			for (unsigned j=0;j < n;j++) {
				bool same = true;
				for (unsigned i=0;i < la && i + j < n;i++) same = same && i + j < lb && get<T>(o.d,i) == get<T>(o.s,i + j);
				if (same) r |= 1u << j;
			}
			break;
	}
	const unsigned all = (1u << n) - 1u;
	if (o.imm & 0x10u) r ^= (o.imm & 0x20u) ? (1u << lb) - 1u : all;

	o.flags = (r ? (uint32_t)FLAG_CF : 0u) | (lb < n ? (uint32_t)FLAG_ZF : 0u) | (la < n ? (uint32_t)FLAG_SF : 0u) |
		((r & 1u) ? (uint32_t)FLAG_OF : 0u);
	o.has_flags = true;
	if (o.op & 1u) { /* an index */
		o.ecx = n;
		if (r && (o.imm & 0x40u)) { while (!((r >> --o.ecx) & 1u)) { } }
		else if (r) for (o.ecx=0;!((r >> o.ecx) & 1u);o.ecx++) { }
		o.has_ecx = true;
	}
	else { /* a mask in XMM0 */
		XMM_Reg &x = fpu.xmmreg[0];
		x.u64[0] = x.u64[1] = 0;
		if (o.imm & 0x40u) { for (unsigned i=0;i < n;i++) put<T>(x,i,(r >> i) & 1u ? (T)~(T)0 : (T)0); }
		else x.u64[0] = r;
	}
}

}

SSE4_Kind SSE4_Decode(SSE4_Operand &o,const uint8_t prefix,const unsigned os) {
	const uint8_t op = o.op;

	o.has_flags = o.has_ecx = false;
	o.size = 16;
	if (o.map == 0x38) {
		if (op == 0xF0 || op == 0xF1) {
			o.size = op == 0xF0 ? 1 : (uint8_t)os;
			return prefix == MP_F2 ? SSE4_CRC : SSE4_NONE;
		}
		if (op <= 0x0B || (op >= 0x1C && op <= 0x1E)) {
			if (prefix == MP_NONE) o.size = 8;
			return prefix == MP_NONE ? SSE4_MMX : prefix == MP_66 ? SSE4_XMM : SSE4_NONE;
		}
		if (prefix != MP_66) return SSE4_NONE;
		switch (op) {
			case 0x20: case 0x23: case 0x25: case 0x30: case 0x33: case 0x35: o.size = 8; return SSE4_XMM;	/* PMOVSXBW, WD, DQ, PMOVZX */
			case 0x21: case 0x24: case 0x31: case 0x34: o.size = 4; return SSE4_XMM;			/* BD, WQ */
			case 0x22: case 0x32: o.size = 2; return SSE4_XMM;						/* BQ */
			case 0x2A: return SSE4_LOAD;
			case 0x10: case 0x14: case 0x15: case 0x17: case 0x28: case 0x29: case 0x2B: return SSE4_XMM;
			default: return op >= 0x37 && op <= 0x41 ? SSE4_XMM : SSE4_NONE;
		}
	}
	if (op == 0x0F) {
		if (prefix == MP_NONE) o.size = 8;
		return prefix == MP_NONE ? SSE4_MMX : prefix == MP_66 ? SSE4_XMM : SSE4_NONE;
	}
	if (prefix != MP_66) return SSE4_NONE;
	switch (op) {
		case 0x0A: case 0x21: o.size = 4; return SSE4_XMM;				/* ROUNDSS, INSERTPS */
		case 0x0B: o.size = 8; return SSE4_XMM;						/* ROUNDSD */
		case 0x08: case 0x09: case 0x0C: case 0x0D: case 0x0E: case 0x40: case 0x41: case 0x42: return SSE4_XMM;
		case 0x14: o.size = 1; return SSE4_TO;
		case 0x15: o.size = 2; return SSE4_TO;
		case 0x16: o.size = o.wide ? 8 : 4; return SSE4_TO;
		case 0x17: o.size = 4; return SSE4_TO;
		case 0x20: o.size = 1; return SSE4_FROM;
		case 0x22: o.size = o.wide ? 8 : 4; return SSE4_FROM;
		case 0x60: case 0x61: case 0x62: case 0x63: return SSE4_UNALIGNED;
		default: return SSE4_NONE;
	}
}

bool SSE4_Execute(SSE4_Operand &o,const SSE4_Kind kind) {
	XMM_Reg &d = o.d;
	const XMM_Reg &s = o.s;
	const unsigned imm = o.imm,bytes = kind == SSE4_MMX ? 8u : 16u;

	if (o.map == 0x38) {
		switch (o.op) {
			case 0x10: blendv<int8_t>(d,s,fpu.xmmreg[0]); break;		/* PBLENDVB */
			case 0x14: blendv<int32_t>(d,s,fpu.xmmreg[0]); break;		/* BLENDVPS */
			case 0x15: blendv<int64_t>(d,s,fpu.xmmreg[0]); break;		/* BLENDVPD */
			case 0x17: /* PTEST */
				o.flags = (((d.u64[0] & s.u64[0]) | (d.u64[1] & s.u64[1])) == 0 ? (uint32_t)FLAG_ZF : 0u) |
					(((~d.u64[0] & s.u64[0]) | (~d.u64[1] & s.u64[1])) == 0 ? (uint32_t)FLAG_CF : 0u);
				o.has_flags = true;
				break;
			case 0x20: extend<int8_t,int16_t>(d,s); break;			/* PMOVSX */
			case 0x21: extend<int8_t,int32_t>(d,s); break;
			case 0x22: extend<int8_t,int64_t>(d,s); break;
			case 0x23: extend<int16_t,int32_t>(d,s); break;
			case 0x24: extend<int16_t,int64_t>(d,s); break;
			case 0x25: extend<int32_t,int64_t>(d,s); break;
			case 0x30: extend<uint8_t,uint16_t>(d,s); break;		/* PMOVZX */
			case 0x31: extend<uint8_t,uint32_t>(d,s); break;
			case 0x32: extend<uint8_t,uint64_t>(d,s); break;
			case 0x33: extend<uint16_t,uint32_t>(d,s); break;
			case 0x34: extend<uint16_t,uint64_t>(d,s); break;
			case 0x35: extend<uint32_t,uint64_t>(d,s); break;
			case 0x28: /* PMULDQ */
				for (unsigned i=0;i < 2;i++) d.u64[i] = (uint64_t)((int64_t)(int32_t)d.u64[i] * (int32_t)s.u64[i]);
				break;
			case 0x29: each<uint64_t>(d,s,16,[](uint64_t a,uint64_t b) { return a == b ? ~(uint64_t)0 : (uint64_t)0; }); break;	/* PCMPEQQ */
			case 0x37: each<int64_t>(d,s,16,[](int64_t a,int64_t b) { return a > b ? (int64_t)-1 : (int64_t)0; }); break;		/* PCMPGTQ */
			case 0x2A: d = s; break;					/* MOVNTDQA */
			case 0x2B: { /* PACKUSDW */
				const XMM_Reg a = d;
				for (unsigned i=0;i < 8;i++) {
					const int32_t v = get<int32_t>(i < 4 ? a : s,i & 3u);
					put<uint16_t>(d,i,v < 0 ? (uint16_t)0 : v > 0xFFFF ? (uint16_t)0xFFFF : (uint16_t)v);
				}
				break;
			}
			case 0x38: each<int8_t>(d,s,16,[](int8_t a,int8_t b) { return a < b ? a : b; }); break;		/* PMINSB, SD, UW, UD */
			case 0x39: each<int32_t>(d,s,16,[](int32_t a,int32_t b) { return a < b ? a : b; }); break;
			case 0x3A: each<uint16_t>(d,s,16,[](uint16_t a,uint16_t b) { return a < b ? a : b; }); break;
			case 0x3B: each<uint32_t>(d,s,16,[](uint32_t a,uint32_t b) { return a < b ? a : b; }); break;
			case 0x3C: each<int8_t>(d,s,16,[](int8_t a,int8_t b) { return a > b ? a : b; }); break;		/* PMAXSB, SD, UW, UD */
			case 0x3D: each<int32_t>(d,s,16,[](int32_t a,int32_t b) { return a > b ? a : b; }); break;
			case 0x3E: each<uint16_t>(d,s,16,[](uint16_t a,uint16_t b) { return a > b ? a : b; }); break;
			case 0x3F: each<uint32_t>(d,s,16,[](uint32_t a,uint32_t b) { return a > b ? a : b; }); break;
			case 0x40: each<uint32_t>(d,s,16,[](uint32_t a,uint32_t b) { return a * b; }); break;		/* PMULLD */
			case 0x41: { /* PHMINPOSUW */
				unsigned k = 0;
				for (unsigned i=1;i < 8;i++) if (get<uint16_t>(s,i) < get<uint16_t>(s,k)) k = i;
				d.u64[0] = get<uint16_t>(s,k) | (k << 16u);
				d.u64[1] = 0;
				break;
			}
			default: ssse3(o.op,d,s,bytes); break;
		}
		return false;
	}

	switch (o.op) {
		case 0x08: return SSEFP_Round(d.u32,s.u32,4,imm);			/* ROUNDPS, PD, SS, SD */
		case 0x09: return SSEFP_Round(d.u64,s.u64,2,imm);
		case 0x0A: return SSEFP_Round(d.u32,s.u32,1,imm);
		case 0x0B: return SSEFP_Round(d.u64,s.u64,1,imm);
		case 0x0C: blend<uint32_t>(d,s,imm); break;				/* BLENDPS, PD, PBLENDW */
		case 0x0D: blend<uint64_t>(d,s,imm); break;
		case 0x0E: blend<uint16_t>(d,s,imm); break;
		case 0x0F: palignr(d,s,bytes,imm); break;
		case 0x14: o.value = get<uint8_t>(d,imm & 15u); break;			/* PEXTRB, W, D, Q */
		case 0x15: o.value = get<uint16_t>(d,imm & 7u); break;
		case 0x16: o.value = o.wide ? get<uint64_t>(d,imm & 1u) : get<uint32_t>(d,imm & 3u); break;
		case 0x17: o.value = get<uint32_t>(d,imm & 3u); break;			/* EXTRACTPS */
		case 0x20: put<uint8_t>(d,imm & 15u,(uint8_t)o.value); break;		/* PINSRB, D, Q */
		case 0x22:
			if (o.wide) put<uint64_t>(d,imm & 1u,o.value);
			else put<uint32_t>(d,imm & 3u,(uint32_t)o.value);
			break;
		case 0x21: /* INSERTPS. An operand in memory is in element 0, the caller has cleared the number of the element */
			put<uint32_t>(d,(imm >> 4u) & 3u,get<uint32_t>(s,imm >> 6u));
			for (unsigned i=0;i < 4;i++) if ((imm >> i) & 1u) put<uint32_t>(d,i,0);
			break;
		case 0x40: return SSEFP_Dot(d.u32,s.u32,4,imm);				/* DPPS, DPPD */
		case 0x41: return SSEFP_Dot(d.u64,s.u64,2,imm);
		case 0x42: { /* MPSADBW */
			const XMM_Reg a = d;
			for (unsigned i=0;i < 8;i++) {
				unsigned sum = 0;
				for (unsigned k=0;k < 4;k++) {
					const int v = (int)get<uint8_t>(a,((imm >> 2u) & 1u) * 4u + i + k) - (int)get<uint8_t>(s,(imm & 3u) * 4u + k);
					sum += (unsigned)(v < 0 ? -v : v);
				}
				put<uint16_t>(d,i,(uint16_t)sum);
			}
			break;
		}
		case 0x60: case 0x61: case 0x62: case 0x63:
			switch (imm & 3u) {
				case 0: string_compare<uint8_t>(o,o.op < 0x62); break;
				case 1: string_compare<uint16_t>(o,o.op < 0x62); break;
				case 2: string_compare<int8_t>(o,o.op < 0x62); break;
				default: string_compare<int16_t>(o,o.op < 0x62); break;
			}
			break;
	}
	return false;
}

uint32_t SSE4_CRC32(uint32_t crc,const uint64_t v,const unsigned bytes) {
	static uint32_t table[256];
	if (table[1] == 0) {
		for (unsigned i=255;i != 0;i--) {
			uint32_t c = i;
			for (unsigned k=0;k < 8;k++) c = (c >> 1u) ^ ((c & 1u) ? 0x82F63B78u : 0u);
			table[i] = c;
		}
	}
	for (unsigned i=0;i < bytes;i++) crc = (crc >> 8u) ^ table[(crc ^ (uint32_t)(v >> (i * 8u))) & 0xFFu];
	return crc;
}

uint32_t SSE4_PopCount(uint64_t v) {
	v -= (v >> 1u) & 0x5555555555555555ull;
	v = (v & 0x3333333333333333ull) + ((v >> 2u) & 0x3333333333333333ull);
	v = (v + (v >> 4u)) & 0x0F0F0F0F0F0F0F0Full;
	return (uint32_t)((v * 0x0101010101010101ull) >> 56u);
}
