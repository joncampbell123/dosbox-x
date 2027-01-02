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

/* NEC V20 (uPD70108), cputype=v20, and V30 (uPD70116), cputype=v30: the same CPU with the 16-bit bus of the 8086.
 * The queue of code bytes read ahead (4 bytes in the V20, 6 in the V30) and the bus cycles are not emulated.
 *
 * An 8086 with the instructions of the 80186, some of NEC's own (bit operations, bit fields, packed BCD
 * strings, REPC/REPNC) and a mode that runs 8080 code. This core has its own instruction decoder: the
 * results and flags are those of the real CPU, as recorded by the V20 test suite of Daniel Balsom
 * (https://github.com/SingleStepTests/v20), also where they differ from Intel's. src/tools/v20test runs
 * those tests with this file (V20_STANDALONE).
 *
 * The 8080 mode is entered with BRKEM and left with RETEM, or for the time of an interrupt or CALLN. It
 * is the MD bit of the flags (bit 15, 0 in 8080 mode), which only IRET, POPF and RETEM can clear or set,
 * and only between BRKEM and RETEM (CPU_V20_MDWriteEnable). Its registers are A=AL, BC=CX, DE=DX, HL=BX,
 * SP=BP; code is in CS, data and stack in DS.
 *
 * References: NEC uPD70108/70116 User's Manual, October 1986. */

#ifdef V20_STANDALONE
#include "v20_standalone.h"
#else
#include "dosbox.h"
#include "mem.h"
#include "cpu.h"
#include "lazyflags.h"
#include "inout.h"
#include "callback.h"
#include "pic.h"
#include "fpu.h"
#include "paging.h"
#include "logging.h"
#if C_DEBUG
#include "debug.h"
#endif

extern Bitu cycle_count;
extern bool enable_fpu;

#define V20_READB(lin) mem_readb_inline(lin)
#define V20_WRITEB(lin,v) mem_writeb_inline(lin,v)
#define V20_READW(lin) mem_readw_inline(lin)
#define V20_WRITEW(lin,v) mem_writew_inline(lin,v)
#endif

bool CPU_V20_MDWriteEnable = false;

#define FLAG_MD 0x8000u

namespace {

enum { REP_NONE_=0, REP_NE_, REP_E_, REP_NC_, REP_C_ };

struct {
	uint16_t ip;			// of the next byte to fetch
	uint16_t start;			// of the instruction, with its prefixes
	uint8_t modrm;
	uint8_t rep;
	uint8_t override_seg;	// NO_OVERRIDE if none
	uint8_t ea_seg;
	uint16_t ea;			// offset of the memory operand
} v20;

const uint8_t NO_OVERRIDE = 0xff;

/* ------------------------------------------------------------------ memory: 20 address lines, offsets
 * wrap within the segment, also between the bytes of a word */

inline PhysPt lin(const unsigned int seg,const uint16_t off) {
	return (PhysPt)((SegPhys((SegNames)seg) + off) & 0xfffffu);
}

inline uint8_t rd8(const unsigned int seg,const uint16_t off) {
	return V20_READB(lin(seg,off));
}

inline void wr8(const unsigned int seg,const uint16_t off,const uint8_t v) {
	V20_WRITEB(lin(seg,off),v);
}

inline uint16_t rd16(const unsigned int seg,const uint16_t off) {
	const PhysPt a = lin(seg,off);
	if (off != 0xffffu && a != 0xfffffu) return V20_READW(a);
	const uint8_t lo = V20_READB(a);
	return (uint16_t)(lo | (rd8(seg,(uint16_t)(off+1u)) << 8u));
}

inline void wr16(const unsigned int seg,const uint16_t off,const uint16_t v) {
	const PhysPt a = lin(seg,off);
	if (off != 0xffffu && a != 0xfffffu) { V20_WRITEW(a,v); return; }
	V20_WRITEB(a,(uint8_t)v);
	wr8(seg,(uint16_t)(off+1u),(uint8_t)(v >> 8u));
}

inline uint8_t fetch8(void) { return rd8(cs,v20.ip++); }
inline uint16_t fetch16(void) { const uint16_t v = rd16(cs,v20.ip); v20.ip += 2; return v; }

inline void push16(const uint16_t v) { reg_sp -= 2; wr16(ss,reg_sp,v); }
inline uint16_t pop16(void) { const uint16_t v = rd16(ss,reg_sp); reg_sp += 2; return v; }

/* ------------------------------------------------------------------ flags */

const uint32_t F_CF = 0x001u, F_PF = 0x004u, F_AF = 0x010u, F_ZF = 0x040u, F_SF = 0x080u,
               F_TF = 0x100u, F_IF = 0x200u, F_DF = 0x400u, F_OF = 0x800u;
const uint32_t F_ARITH = F_CF|F_PF|F_AF|F_ZF|F_SF|F_OF;

inline void set_flags(const uint32_t mask,const uint32_t v) { reg_flags = (reg_flags & ~mask) | v; }
inline bool flag(const uint32_t f) { return (reg_flags & f) != 0; }

inline uint32_t parity(uint8_t v) {
	v ^= (uint8_t)(v >> 4u);
	return ((0x9669u >> (v & 15u)) & 1u) ? F_PF : 0u;
}

inline uint32_t szp8(const uint8_t v) { return (v ? 0u : F_ZF) | (v & 0x80u) | parity(v); }
inline uint32_t szp16(const uint16_t v) { return (v ? 0u : F_ZF) | ((v >> 8u) & 0x80u) | parity((uint8_t)v); }
template <typename T> inline uint32_t szp(const T v) { return sizeof(T) == 1 ? szp8((uint8_t)v) : szp16((uint16_t)v); }

template <typename T> inline T do_add(const T a,const T b,const unsigned int c) {
	const unsigned int bits = sizeof(T)*8u;
	const uint32_t r = (uint32_t)a + b + c;
	set_flags(F_ARITH,szp<T>((T)r) | ((r >> bits) & 1u) | ((a ^ b ^ r) & F_AF) |
		((((a ^ r) & (b ^ r)) >> (bits-1u)) & 1u ? F_OF : 0u));
	return (T)r;
}

template <typename T> inline T do_sub(const T a,const T b,const unsigned int c) {
	const unsigned int bits = sizeof(T)*8u;
	const uint32_t r = (uint32_t)a - b - c;
	set_flags(F_ARITH,szp<T>((T)r) | ((r >> bits) & 1u) | ((a ^ b ^ r) & F_AF) |
		((((a ^ b) & (a ^ r)) >> (bits-1u)) & 1u ? F_OF : 0u));
	return (T)r;
}

template <typename T> inline T do_logic(const T r) {
	set_flags(F_ARITH,szp<T>(r));
	return r;
}

/* the eight operations of opcodes 00h-3Fh and 80h-83h; CMP returns the first operand */
template <typename T> inline T alu(const unsigned int op,const T a,const T b) {
	switch (op & 7u) {
	case 0: return do_add<T>(a,b,0);
	case 1: return do_logic<T>((T)(a | b));
	case 2: return do_add<T>(a,b,reg_flags & F_CF);
	case 3: return do_sub<T>(a,b,reg_flags & F_CF);
	case 4: return do_logic<T>((T)(a & b));
	case 5: return do_sub<T>(a,b,0);
	case 6: return do_logic<T>((T)(a ^ b));
	default: do_sub<T>(a,b,0); return a;
	}
}

template <typename T> inline T do_inc(const T a) {
	const uint32_t c = reg_flags & F_CF;
	const T r = do_add<T>(a,1,0);
	set_flags(F_CF,c);
	return r;
}

template <typename T> inline T do_dec(const T a) {
	const uint32_t c = reg_flags & F_CF;
	const T r = do_sub<T>(a,1,0);
	set_flags(F_CF,c);
	return r;
}

/* Shifts and rotates. The count is not masked, it takes as many steps as it says. */
template <typename T> T do_shift(const unsigned int op,T a,unsigned int count) {
	const unsigned int bits = sizeof(T)*8u;
	const T top = (T)(1u << (bits-1u));
	if (!count) return a;
	uint32_t c = reg_flags & F_CF;
	bool o = false;
	if (count > 64u) count = (count-64u)%(bits*(bits+1u)) + 64u;	// rotates repeat, shifts are done by then
	while (count--) {
		const T old = a;
		switch (op & 7u) {
		case 0: c = (a & top) ? 1u : 0u; a = (T)((a << 1u) | c); break;
		case 1: c = a & 1u; a = (T)((a >> 1u) | (c ? top : 0u)); break;
		case 2: { const uint32_t n = (a & top) ? 1u : 0u; a = (T)((a << 1u) | c); c = n; break; }
		case 3: { const uint32_t n = a & 1u; a = (T)((a >> 1u) | (c ? top : 0u)); c = n; break; }
		case 4: case 6: c = (a & top) ? 1u : 0u; a = (T)(a << 1u); break;
		case 5: c = a & 1u; a = (T)(a >> 1u); break;
		case 7: c = a & 1u; a = (T)((a >> 1u) | (a & top)); break;
		}
		o = ((a ^ old) & top) != 0;
	}
	if ((op & 7u) < 4u) set_flags(F_CF|F_OF,c | (o ? F_OF : 0u));
	else set_flags(F_ARITH,szp<T>(a) | c | (o ? F_OF : 0u));
	return a;
}

/* ------------------------------------------------------------------ ModR/M operands */

inline unsigned int data_seg(const unsigned int def) {
	return v20.override_seg == NO_OVERRIDE ? def : v20.override_seg;
}

void decode_ea(void) {
	const unsigned int mod = v20.modrm >> 6u;
	uint16_t off;
	unsigned int seg = ds;
	switch (v20.modrm & 7u) {
	case 0: off = (uint16_t)(reg_bx + reg_si); break;
	case 1: off = (uint16_t)(reg_bx + reg_di); break;
	case 2: off = (uint16_t)(reg_bp + reg_si); seg = ss; break;
	case 3: off = (uint16_t)(reg_bp + reg_di); seg = ss; break;
	case 4: off = reg_si; break;
	case 5: off = reg_di; break;
	case 6:
		if (mod == 0) off = fetch16();
		else { off = reg_bp; seg = ss; }
		break;
	default: off = reg_bx; break;
	}
	if (mod == 1) off = (uint16_t)(off + (int8_t)fetch8());
	else if (mod == 2) off = (uint16_t)(off + fetch16());
	v20.ea = off;
	v20.ea_seg = (uint8_t)data_seg(seg);
}

inline void get_modrm(void) {
	v20.modrm = fetch8();
	if (v20.modrm < 0xc0) decode_ea();
}

inline unsigned int modrm_reg(void) { return (v20.modrm >> 3u) & 7u; }
inline bool is_mem(void) { return v20.modrm < 0xc0; }

template <typename T> inline T get_reg(unsigned int i);
template <> inline uint8_t get_reg<uint8_t>(const unsigned int i) { return reg_8(i); }
template <> inline uint16_t get_reg<uint16_t>(const unsigned int i) { return reg_16(i); }
inline void set_reg(const unsigned int i,const uint8_t v) { reg_8(i) = v; }
inline void set_reg(const unsigned int i,const uint16_t v) { reg_16(i) = v; }

template <typename T> inline T rd(unsigned int seg,uint16_t off);
template <> inline uint8_t rd<uint8_t>(const unsigned int seg,const uint16_t off) { return rd8(seg,off); }
template <> inline uint16_t rd<uint16_t>(const unsigned int seg,const uint16_t off) { return rd16(seg,off); }
inline void wr(const unsigned int seg,const uint16_t off,const uint8_t v) { wr8(seg,off,v); }
inline void wr(const unsigned int seg,const uint16_t off,const uint16_t v) { wr16(seg,off,v); }

template <typename T> inline T get_rm(void) {
	return is_mem() ? rd<T>(v20.ea_seg,v20.ea) : get_reg<T>(v20.modrm & 7u);
}
template <typename T> inline void set_rm(const T v) {
	if (is_mem()) wr(v20.ea_seg,v20.ea,v);
	else set_reg(v20.modrm & 7u,v);
}

template <typename T> inline T fetch_imm(void);
template <> inline uint8_t fetch_imm<uint8_t>(void) { return fetch8(); }
template <> inline uint16_t fetch_imm<uint16_t>(void) { return fetch16(); }

template <typename T> void op_rm_reg(const unsigned int op) {
	get_modrm();
	const T r = alu<T>(op,get_rm<T>(),get_reg<T>(modrm_reg()));
	if (op != 7) set_rm<T>(r);
}
template <typename T> void op_reg_rm(const unsigned int op) {
	get_modrm();
	const T r = alu<T>(op,get_reg<T>(modrm_reg()),get_rm<T>());
	if (op != 7) set_reg(modrm_reg(),r);
}

/* ------------------------------------------------------------------ interrupts, jumps */

/* the return address is that of the next instruction, also for divide errors and BOUND */
inline void interrupt(const unsigned int num) {
	CPU_Interrupt(num,CPU_INT_SOFTWARE|CPU_INT_NOIOPLCHECK,v20.ip);
	v20.ip = (uint16_t)reg_eip;
}

inline void set_cs(const uint16_t v) {
	SegSet16(cs,v);
}

inline void jump_short(const bool cond) {
	const int8_t d = (int8_t)fetch8();
	if (cond) v20.ip = (uint16_t)(v20.ip + d);
}

inline bool condition(const unsigned int cc) {
	bool r;
	switch ((cc >> 1u) & 7u) {
	case 0: r = flag(F_OF); break;
	case 1: r = flag(F_CF); break;
	case 2: r = flag(F_ZF); break;
	case 3: r = flag(F_CF|F_ZF); break;
	case 4: r = flag(F_SF); break;
	case 5: r = flag(F_PF); break;
	case 6: r = flag(F_SF) != flag(F_OF); break;
	default: r = flag(F_ZF) || (flag(F_SF) != flag(F_OF)); break;
	}
	return r != ((cc & 1u) != 0);
}

/* ------------------------------------------------------------------ multiply, divide, decimal */

template <typename T> void grp3(void) {
	get_modrm();
	const T a = get_rm<T>();
	const bool w = sizeof(T) == 2;
	switch (modrm_reg()) {
	case 0: case 1:		// TEST
		do_logic<T>((T)(a & fetch_imm<T>()));
		break;
	case 2:				// NOT
		set_rm<T>((T)~a);
		break;
	case 3:				// NEG
		set_rm<T>(do_sub<T>(0,a,0));
		break;
	case 4: {			// MUL
		bool big;
		if (w) {
			const uint32_t r = (uint32_t)reg_ax * a;
			reg_ax = (uint16_t)r; reg_dx = (uint16_t)(r >> 16u);
			big = reg_dx != 0;
		} else {
			reg_ax = (uint16_t)(reg_al * a);
			big = reg_ah != 0;
		}
		set_flags(F_CF|F_OF,big ? (F_CF|F_OF) : 0u);
		break;
	}
	case 5: {			// IMUL
		bool big;
		if (w) {
			const int32_t r = (int32_t)(int16_t)reg_ax * (int16_t)a;
			reg_ax = (uint16_t)r; reg_dx = (uint16_t)((uint32_t)r >> 16u);
			big = r != (int16_t)r;
		} else {
			const int r = (int)(int8_t)reg_al * (int8_t)a;
			reg_ax = (uint16_t)r;
			big = r != (int8_t)r;
		}
		set_flags(F_CF|F_OF,big ? (F_CF|F_OF) : 0u);
		break;
	}
	case 6:				// DIV
		if (w) {
			const uint32_t n = ((uint32_t)reg_dx << 16u) | reg_ax;
			if (a == 0 || n/a > 0xffffu) { interrupt(0); break; }
			reg_ax = (uint16_t)(n/a); reg_dx = (uint16_t)(n%a);
		} else {
			const unsigned int n = reg_ax;
			if (a == 0 || n/a > 0xffu) { interrupt(0); break; }
			reg_al = (uint8_t)(n/a); reg_ah = (uint8_t)(n%a);
		}
		break;
	default:			// IDIV
		if (w) {
			const int64_t n = (int32_t)(((uint32_t)reg_dx << 16u) | reg_ax);
			const int d = (int16_t)a;
			if (d == 0 || n/d > 0x7fff || n/d < -0x7fff) { interrupt(0); break; }
			reg_ax = (uint16_t)(n/d); reg_dx = (uint16_t)(n%d);
		} else {
			const int n = (int16_t)reg_ax, d = (int8_t)a;
			if (d == 0 || n/d > 0x7f || n/d < -0x7f) { interrupt(0); break; }
			reg_al = (uint8_t)(n/d); reg_ah = (uint8_t)(n%d);
		}
		break;
	}
}

void imul3(const int16_t b) {
	const int32_t r = (int32_t)(int16_t)get_rm<uint16_t>() * b;
	reg_16(modrm_reg()) = (uint16_t)r;
	set_flags(F_CF|F_OF,r != (int16_t)r ? (F_CF|F_OF) : 0u);
}

void daa_das(const bool sub) {
	const uint8_t old = reg_al;
	const bool oc = flag(F_CF);
	uint32_t f = 0;
	uint8_t a = old;
	if ((old & 15u) > 9u || flag(F_AF)) { a = (uint8_t)(sub ? a-6u : a+6u); f |= F_AF; }
	if (oc || old > (flag(F_AF) ? 0x9fu : 0x99u)) { a = (uint8_t)(sub ? a-0x60u : a+0x60u); f |= F_CF; }
	reg_al = a;
	set_flags(F_ARITH & ~F_OF,f | szp8(a));
}

void aaa_aas(const bool sub) {
	if ((reg_al & 15u) > 9u || flag(F_AF)) {
		reg_al = (uint8_t)(sub ? reg_al-6u : reg_al+6u);
		reg_ah = (uint8_t)(sub ? reg_ah-1u : reg_ah+1u);
		set_flags(F_AF|F_CF,F_AF|F_CF);
	} else set_flags(F_AF|F_CF,0);
	reg_al &= 15u;
}

/* ------------------------------------------------------------------ string instructions */

inline uint16_t str_step(const unsigned int size) {
	return (uint16_t)(flag(F_DF) ? 0u-size : size);
}

/* one element; true if a compare */
template <typename T> void str_element(const unsigned int op) {
	const uint16_t step = str_step(sizeof(T));
	switch (op) {
	case 0xa4:	// MOVS
		wr(es,reg_di,rd<T>(data_seg(ds),reg_si)); reg_si += step; reg_di += step;
		break;
	case 0xa6: {	// CMPS
		const T a = rd<T>(data_seg(ds),reg_si);
		do_sub<T>(a,rd<T>(es,reg_di),0); reg_si += step; reg_di += step;
		break;
	}
	case 0xaa:	// STOS
		wr(es,reg_di,get_reg<T>(0)); reg_di += step;
		break;
	case 0xac:	// LODS
		set_reg(0,rd<T>(data_seg(ds),reg_si)); reg_si += step;
		break;
	case 0xae:	// SCAS
		do_sub<T>(get_reg<T>(0),rd<T>(es,reg_di),0); reg_di += step;
		break;
	case 0x6c:	// INS
		wr(es,reg_di,(T)(sizeof(T) == 1 ? IO_ReadB(reg_dx) : IO_ReadW(reg_dx))); reg_di += step;
		break;
	case 0x6e: {	// OUTS
		const T a = rd<T>(data_seg(ds),reg_si);
		reg_si += step;
		if (sizeof(T) == 1) IO_WriteB(reg_dx,a); else IO_WriteW(reg_dx,a);
		break;
	}
	}
}

/* REP counts CX down. After CMPS and SCAS all four prefixes also test a flag, ZF or (REPC, REPNC) CF.
 * When the cycles run out the instruction is left with IP at its first prefix, to be continued. */
template <typename T> void string_op(const unsigned int op) {
	if (v20.rep == REP_NONE_) { str_element<T>(op); return; }
	const bool compare = op == 0xa6 || op == 0xae;
	while (reg_cx != 0) {
		str_element<T>(op);
		reg_cx--;
		if (compare) {
			if (v20.rep == REP_E_ && !flag(F_ZF)) break;
			if (v20.rep == REP_NE_ && flag(F_ZF)) break;
			if (v20.rep == REP_C_ && !flag(F_CF)) break;
			if (v20.rep == REP_NC_ && flag(F_CF)) break;
		}
		if (reg_cx != 0 && --CPU_Cycles <= 0) { v20.ip = v20.start; break; }
	}
}

/* ------------------------------------------------------------------ NEC's instructions (0Fh) */

/* ADD4S, SUB4S, CMP4S: packed BCD strings of CL digits, SI and DI stay. Each byte is added with ADC and
 * adjusted with DAA (SBB and DAS), which decides what invalid digits give. */
void bcd_string(const unsigned int op) {
	const unsigned int n = (reg_cl + 1u) / 2u;
	const unsigned int seg = data_seg(ds);
	const uint8_t al = reg_al;
	bool zero = true;
	set_flags(F_CF|F_AF,0);
	for (unsigned int i=0;i < n;i++) {
		const uint16_t d = (uint16_t)(reg_di + i);
		const uint8_t s = rd8(seg,(uint16_t)(reg_si + i)), a = rd8(es,d);
		const unsigned int c = reg_flags & F_CF;
		reg_al = op == 0x20 ? do_add<uint8_t>(a,s,c) : do_sub<uint8_t>(a,s,c);
		daa_das(op != 0x20);
		if (reg_al) zero = false;
		if (op != 0x26) wr8(es,d,reg_al);
	}
	reg_al = al;
	set_flags(F_ZF,zero ? F_ZF : 0u);
}

/* INS and EXT: a field of len bits (1-16) at a bit offset, which moves on to the next field */
void bit_field(const bool insert,const unsigned int breg,const unsigned int len) {
	const unsigned int bit = reg_8(breg) & 15u;
	const uint32_t mask = ((1u << len) - 1u);
	const unsigned int end = bit + len;
	reg_8(breg) = (uint8_t)(end & 15u);		// first: with AL or AH it changes the data of INS
	if (insert) {
		uint32_t m = rd16(es,reg_di);
		if (end > 16u) m |= (uint32_t)rd16(es,(uint16_t)(reg_di+2u)) << 16u;
		m = (m & ~(mask << bit)) | ((reg_ax & mask) << bit);
		wr16(es,reg_di,(uint16_t)m);
		if (end > 16u) wr16(es,(uint16_t)(reg_di+2u),(uint16_t)(m >> 16u));
		if (end >= 16u) reg_di += 2;
	} else {
		const unsigned int seg = data_seg(ds);
		uint32_t m = rd16(seg,reg_si);
		if (end > 16u) m |= (uint32_t)rd16(seg,(uint16_t)(reg_si+2u)) << 16u;
		if (end >= 16u) reg_si += 2;
		reg_ax = (uint16_t)((m >> bit) & mask);
	}
}

template <typename T> void bit_op(const unsigned int op) {
	get_modrm();
	const T a = get_rm<T>();
	const unsigned int bit = ((op & 8u) ? fetch8() : reg_cl) & (sizeof(T)*8u-1u);
	const T m = (T)(1u << bit);
	switch (op & 6u) {
	case 0: do_logic<T>((T)(a & m)); break;							// TEST1
	case 2: set_rm<T>((T)(a & ~m)); break;							// CLR1
	case 4: set_rm<T>((T)(a | m)); break;							// SET1
	default: set_rm<T>((T)(a ^ m)); break;							// NOT1
	}
}

/* BRKEM: an interrupt that goes on in 8080 mode. Unlike other interrupts it leaves IF and TF alone. */
void brkem(const unsigned int num) {
	push16((uint16_t)reg_flags);
	push16(SegValue(cs));
	push16(v20.ip);
	const PhysPt vec = (PhysPt)(num*4u);
	v20.ip = V20_READW(vec);
	set_cs(V20_READW(vec+2u));
	CPU_V20_MDWriteEnable = true;
	reg_flags &= ~FLAG_MD;
}

void ext_0f(void) {
	const uint8_t op = fetch8();
	if (op >= 0x10 && op <= 0x1f) {
		if (op & 1u) bit_op<uint16_t>(op); else bit_op<uint8_t>(op);
		return;
	}
	switch (op) {
	case 0x20: case 0x22: case 0x26:
		bcd_string(op);
		break;
	case 0x28: case 0x2a: {		// ROL4, ROR4: digits through the low half of AL (the high half: as on the real CPU)
		get_modrm();
		const uint8_t a = get_rm<uint8_t>(), l = reg_al;
		if (op == 0x28) {
			set_rm<uint8_t>((uint8_t)((a << 4u) | (l & 15u)));
			reg_al = (uint8_t)((l << 4u) | (a >> 4u));
		} else {
			set_rm<uint8_t>((uint8_t)((a >> 4u) | (l << 4u)));
			reg_al = a;
		}
		break;
	}
	case 0x31: case 0x33:
		get_modrm();
		bit_field(op == 0x31,v20.modrm & 7u,(reg_8(modrm_reg()) & 15u) + 1u);
		break;
	case 0x39: case 0x3b: {
		get_modrm();
		const unsigned int len = (fetch8() & 15u) + 1u;
		bit_field(op == 0x39,v20.modrm & 7u,len);
		break;
	}
	case 0xff:
		brkem(fetch8());
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ 8080 mode */

uint8_t *const *reg8080(void) {	// B C D E H L (M) A
	static uint8_t *const r[8] = { &reg_ch,&reg_cl,&reg_dh,&reg_dl,&reg_bh,&reg_bl,nullptr,&reg_al };
	return r;
}
uint16_t *const *pair8080(void) {	// BC DE HL SP
	static uint16_t *const r[4] = { &reg_cx,&reg_dx,&reg_bx,&reg_bp };
	return r;
}

inline uint8_t get8080(const unsigned int i) { return i == 6 ? rd8(ds,reg_bx) : *reg8080()[i]; }
inline void set8080(const unsigned int i,const uint8_t v) { if (i == 6) wr8(ds,reg_bx,v); else *reg8080()[i] = v; }

inline void push8080(const uint16_t v) { reg_bp -= 2; wr16(ds,reg_bp,v); }
inline uint16_t pop8080(void) { const uint16_t v = rd16(ds,reg_bp); reg_bp += 2; return v; }

const uint32_t F_8080 = F_CF|F_PF|F_AF|F_ZF|F_SF;

/* AC after a subtraction is the carry out of bit 3 of A + ~B + 1: the opposite of the 8086 */
void alu8080(const unsigned int op,const uint8_t b) {
	const uint8_t a = reg_al;
	const unsigned int c = reg_flags & F_CF;
	switch (op) {
	case 0: case 1: {
		const unsigned int r = (unsigned int)a + b + (op == 1 ? c : 0u);
		reg_al = (uint8_t)r;
		set_flags(F_8080,szp8((uint8_t)r) | (r >> 8u) | ((a ^ b ^ r) & F_AF));
		break;
	}
	case 2: case 3: case 7: {
		const unsigned int r = (unsigned int)a - b - (op == 3 ? c : 0u);
		if (op != 7) reg_al = (uint8_t)r;
		set_flags(F_8080,szp8((uint8_t)r) | ((r >> 8u) & 1u) | (~(a ^ b ^ r) & F_AF));
		break;
	}
	case 4:
		reg_al = a & b;
		set_flags(F_8080,szp8(reg_al) | (((a | b) & 8u) << 1u));
		break;
	case 5: reg_al = a ^ b; set_flags(F_8080,szp8(reg_al)); break;
	case 6: reg_al = a | b; set_flags(F_8080,szp8(reg_al)); break;
	}
}

inline bool cond8080(const unsigned int cc) {
	static const uint32_t f[4] = { F_ZF,F_CF,F_PF,F_SF };
	return flag(f[cc >> 1u]) == ((cc & 1u) != 0);
}

#if C_DEBUG && !defined(V20_STANDALONE)
bool breakpoint8080;
#endif

/* returns false when the core has to leave its loop (HLT, breakpoint) */
bool step8080(void) {
	const uint8_t op = fetch8();
#if C_DEBUG && !defined(V20_STANDALONE)
	/* a breakpoint of the debugger is INT3 here too. As 8080 code CCh is CZ. */
	if (op == 0xcc && DEBUG_Breakpoint()) { v20.ip = v20.start; breakpoint8080 = true; return false; }
#endif
	if (op >= 0x40 && op < 0x80) {
		if (op == 0x76) return false;
		set8080((op >> 3u) & 7u,get8080(op & 7u));
		return true;
	}
	if (op >= 0x80 && op < 0xc0) { alu8080((op >> 3u) & 7u,get8080(op & 7u)); return true; }
	uint16_t &rp = *pair8080()[(op >> 4u) & 3u];
	const unsigned int r = (op >> 3u) & 7u;
	switch (op) {
	case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: break;	// NOP
	case 0x01: case 0x11: case 0x21: case 0x31: rp = fetch16(); break;								// LXI
	case 0x02: case 0x12: wr8(ds,rp,reg_al); break;													// STAX
	case 0x0a: case 0x1a: reg_al = rd8(ds,rp); break;												// LDAX
	case 0x22: wr16(ds,fetch16(),reg_bx); break;													// SHLD
	case 0x2a: reg_bx = rd16(ds,fetch16()); break;													// LHLD
	case 0x32: wr8(ds,fetch16(),reg_al); break;														// STA
	case 0x3a: reg_al = rd8(ds,fetch16()); break;													// LDA
	case 0x03: case 0x13: case 0x23: case 0x33: rp++; break;										// INX
	case 0x0b: case 0x1b: case 0x2b: case 0x3b: rp--; break;										// DCX
	case 0x09: case 0x19: case 0x29: case 0x39: {													// DAD
		const uint32_t s = (uint32_t)reg_bx + rp;
		reg_bx = (uint16_t)s;
		set_flags(F_CF,s >> 16u);
		break;
	}
	case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x34: case 0x3c: {		// INR
		const uint8_t v = (uint8_t)(get8080(r) + 1u);
		set8080(r,v);
		set_flags(F_8080 & ~F_CF,szp8(v) | ((v & 15u) == 0 ? F_AF : 0u));
		break;
	}
	case 0x05: case 0x0d: case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d: {		// DCR
		const uint8_t v = (uint8_t)(get8080(r) - 1u);
		set8080(r,v);
		set_flags(F_8080 & ~F_CF,szp8(v) | ((v & 15u) != 15u ? F_AF : 0u));
		break;
	}
	case 0x06: case 0x0e: case 0x16: case 0x1e: case 0x26: case 0x2e: case 0x36: case 0x3e:			// MVI
		set8080(r,fetch8());
		break;
	case 0x07: { const uint32_t c = reg_al >> 7u; reg_al = (uint8_t)((reg_al << 1u) | c); set_flags(F_CF,c); break; }		// RLC
	case 0x0f: { const uint32_t c = reg_al & 1u; reg_al = (uint8_t)((reg_al >> 1u) | (c << 7u)); set_flags(F_CF,c); break; }	// RRC
	case 0x17: { const uint32_t c = reg_al >> 7u; reg_al = (uint8_t)((reg_al << 1u) | (reg_flags & F_CF)); set_flags(F_CF,c); break; }	// RAL
	case 0x1f: { const uint32_t c = reg_al & 1u; reg_al = (uint8_t)((reg_al >> 1u) | ((reg_flags & F_CF) << 7u)); set_flags(F_CF,c); break; }	// RAR
	case 0x27: {																					// DAA
		unsigned int add = 0;
		uint32_t c = reg_flags & F_CF;
		const unsigned int lo = reg_al & 15u, hi = reg_al >> 4u;
		if (lo > 9u || flag(F_AF)) add = 6u;
		if (hi > 9u || c || (hi == 9u && lo > 9u)) { add |= 0x60u; c = 1; }
		alu8080(0,(uint8_t)add);
		set_flags(F_CF,c);
		break;
	}
	case 0x2f: reg_al = (uint8_t)~reg_al; break;													// CMA
	case 0x37: set_flags(F_CF,F_CF); break;															// STC
	case 0x3f: reg_flags ^= F_CF; break;															// CMC
	case 0xc0: case 0xc8: case 0xd0: case 0xd8: case 0xe0: case 0xe8: case 0xf0: case 0xf8:			// Rcc
		if (cond8080(r)) v20.ip = pop8080();
		break;
	case 0xc9: case 0xd9: v20.ip = pop8080(); break;												// RET
	case 0xc2: case 0xca: case 0xd2: case 0xda: case 0xe2: case 0xea: case 0xf2: case 0xfa: {		// Jcc
		const uint16_t a = fetch16();
		if (cond8080(r)) v20.ip = a;
		break;
	}
	case 0xc3: case 0xcb: v20.ip = fetch16(); break;												// JMP
	case 0xc4: case 0xcc: case 0xd4: case 0xdc: case 0xe4: case 0xec: case 0xf4: case 0xfc: {		// Ccc
		const uint16_t a = fetch16();
		if (cond8080(r)) { push8080(v20.ip); v20.ip = a; }
		break;
	}
	case 0xed: {
		const uint8_t op2 = rd8(cs,v20.ip);
		if (op2 == 0xed) {				// CALLN: an interrupt to native code
			v20.ip++;
			interrupt(fetch8());
			break;
		}
		if (op2 == 0xfd) {				// RETEM
			v20.ip++;
			v20.ip = pop16();
			set_cs(pop16());
			CPU_SetFlags(pop16(),0xffffu);
			CPU_V20_MDWriteEnable = false;
			reg_flags |= FLAG_MD;
			break;
		}
	}
	/* fall through */
	case 0xcd: case 0xdd: case 0xfd: {																// CALL
		const uint16_t a = fetch16();
		push8080(v20.ip);
		v20.ip = a;
		break;
	}
	case 0xc1: case 0xd1: case 0xe1: rp = pop8080(); break;											// POP
	case 0xf1: {
		const uint16_t w = pop8080();
		reg_al = (uint8_t)(w >> 8u);
		set_flags(F_8080,w & F_8080);
		break;
	}
	case 0xc5: case 0xd5: case 0xe5: push8080(rp); break;											// PUSH
	case 0xf5: push8080((uint16_t)((reg_al << 8u) | (reg_flags & F_8080) | 2u)); break;
	case 0xc6: case 0xce: case 0xd6: case 0xde: case 0xe6: case 0xee: case 0xf6: case 0xfe:			// ADI...
		alu8080(r,fetch8());
		break;
	case 0xc7: case 0xcf: case 0xd7: case 0xdf: case 0xe7: case 0xef: case 0xf7: case 0xff:			// RST
		push8080(v20.ip);
		v20.ip = op & 0x38u;
		break;
	case 0xd3: IO_WriteB(fetch8(),reg_al); break;													// OUT
	case 0xdb: reg_al = (uint8_t)IO_ReadB(fetch8()); break;											// IN
	case 0xe3: { const uint16_t w = rd16(ds,reg_bp); wr16(ds,reg_bp,reg_bx); reg_bx = w; break; }	// XTHL
	case 0xe9: v20.ip = reg_bx; break;																// PCHL
	case 0xeb: { const uint16_t w = reg_dx; reg_dx = reg_bx; reg_bx = w; break; }					// XCHG
	case 0xf3: set_flags(F_IF,0); break;															// DI
	case 0xfb: set_flags(F_IF,F_IF); break;															// EI
	case 0xf9: reg_bp = reg_bx; break;																// SPHL
	}
	return true;
}

#if C_FPU
/* the 8087: opcodes D8h-DFh */
void fpu_escape(const unsigned int esc) {
	get_modrm();
	if (!enable_fpu) return;
	const Bitu rm = v20.modrm;
	const PhysPt a = is_mem() ? lin(v20.ea_seg,v20.ea) : 0;
	if (is_mem()) {
		switch (esc) {
		case 0: FPU_ESC0_EA(rm,a); break;
		case 1: FPU_ESC1_EA(rm,a,true); break;
		case 2: FPU_ESC2_EA(rm,a); break;
		case 3: FPU_ESC3_EA(rm,a); break;
		case 4: FPU_ESC4_EA(rm,a); break;
		case 5: FPU_ESC5_EA(rm,a,true); break;
		case 6: FPU_ESC6_EA(rm,a); break;
		case 7: FPU_ESC7_EA(rm,a); break;
		}
	} else {
		switch (esc) {
		case 0: FPU_ESC0_Normal(rm); break;
		case 1: FPU_ESC1_Normal(rm); break;
		case 2: FPU_ESC2_Normal(rm); break;
		case 3: FPU_ESC3_Normal(rm); break;
		case 4: FPU_ESC4_Normal(rm); break;
		case 5: FPU_ESC5_Normal(rm); break;
		case 6: FPU_ESC6_Normal(rm); break;
		case 7: FPU_ESC7_Normal(rm); break;
		}
	}
	if (FPU_UpdatesPointers(esc,rm)) {
		FPU_RecordInstruction(esc,rm);
		if (is_mem()) FPU_RecordOperand((SegNames)v20.ea_seg,a);
	}
}
#endif

} // namespace

/* One instruction with its prefixes. Returns LEAVE to end the slice, LEAVE_CALLBACK with a callback
 * number in v20_callback, or NEXT. */
enum { NEXT=0, LEAVE, LEAVE_CALLBACK };
static Bitu v20_callback;

static int V20_Step(void) {
	v20.start = v20.ip;
	v20.rep = REP_NONE_;
	v20.override_seg = NO_OVERRIDE;

	if (!(reg_flags & FLAG_MD)) {
		if (!step8080()) {
#if C_DEBUG && !defined(V20_STANDALONE)
			if (breakpoint8080) { breakpoint8080 = false; v20_callback = debugCallback; return LEAVE_CALLBACK; }
#endif
			CPU_HLT(v20.ip);
			return LEAVE;
		}
		if (flag(F_IF) && PIC_IRQCheck) return LEAVE;
		return NEXT;
	}

	for (;;) {
		const uint8_t op = fetch8();
		switch (op) {
		/* prefixes */
		case 0x26: v20.override_seg = es; continue;
		case 0x2e: v20.override_seg = cs; continue;
		case 0x36: v20.override_seg = ss; continue;
		case 0x3e: v20.override_seg = ds; continue;
		case 0xf0: case 0xf1: continue;
		case 0xf2: v20.rep = REP_NE_; continue;
		case 0xf3: v20.rep = REP_E_; continue;
		case 0x64: v20.rep = REP_NC_; continue;
		case 0x65: v20.rep = REP_C_; continue;

		case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0x38:
			op_rm_reg<uint8_t>(op >> 3u); break;
		case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0x39:
			op_rm_reg<uint16_t>(op >> 3u); break;
		case 0x02: case 0x0a: case 0x12: case 0x1a: case 0x22: case 0x2a: case 0x32: case 0x3a:
			op_reg_rm<uint8_t>(op >> 3u); break;
		case 0x03: case 0x0b: case 0x13: case 0x1b: case 0x23: case 0x2b: case 0x33: case 0x3b:
			op_reg_rm<uint16_t>(op >> 3u); break;
		case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x34: case 0x3c:
			reg_al = alu<uint8_t>(op >> 3u,reg_al,fetch8()); break;
		case 0x05: case 0x0d: case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d:
			reg_ax = alu<uint16_t>(op >> 3u,reg_ax,fetch16()); break;

		case 0x06: case 0x0e: case 0x16: case 0x1e:
			push16(SegValue((SegNames)(op >> 3u))); break;
		case 0x07: SegSet16(es,pop16()); break;
		case 0x17: SegSet16(ss,pop16()); CPU_Cycles++; break;	/* no interrupt before the next instruction */
		case 0x1f: SegSet16(ds,pop16()); break;
		case 0x0f: ext_0f(); break;

		case 0x27: daa_das(false); break;
		case 0x2f: daa_das(true); break;
		case 0x37: aaa_aas(false); break;
		case 0x3f: aaa_aas(true); break;

		case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
			reg_16(op & 7u) = do_inc<uint16_t>(reg_16(op & 7u)); break;
		case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
			reg_16(op & 7u) = do_dec<uint16_t>(reg_16(op & 7u)); break;
		case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
			reg_sp -= 2; wr16(ss,reg_sp,reg_16(op & 7u)); break;	/* PUSH SP: the new value */
		case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f: {
			const uint16_t v = pop16();
			reg_16(op & 7u) = v;
			break;
		}
		case 0x60: {
			const uint16_t sp = reg_sp;
			push16(reg_ax); push16(reg_cx); push16(reg_dx); push16(reg_bx);
			push16(sp); push16(reg_bp); push16(reg_si); push16(reg_di);
			break;
		}
		case 0x61:
			reg_di = pop16(); reg_si = pop16(); reg_bp = pop16(); pop16();
			reg_bx = pop16(); reg_dx = pop16(); reg_cx = pop16(); reg_ax = pop16();
			break;
		case 0x62: {
			get_modrm();
			const int16_t v = (int16_t)reg_16(modrm_reg());
			const int16_t lo = (int16_t)rd16(v20.ea_seg,v20.ea), hi = (int16_t)rd16(v20.ea_seg,(uint16_t)(v20.ea+2u));
			if (v < lo || v > hi) interrupt(5);
			break;
		}
		case 0x63: get_modrm(); break;	/* undefined */
		case 0x66: case 0x67:			/* FPO2, a coprocessor escape: the CPU only reads the operand */
			get_modrm();
			break;
		case 0x68: push16(fetch16()); break;
		case 0x6a: push16((uint16_t)(int8_t)fetch8()); break;
		case 0x69: { get_modrm(); const int16_t b = (int16_t)fetch16(); imul3(b); break; }
		case 0x6b: { get_modrm(); const int16_t b = (int8_t)fetch8(); imul3(b); break; }

		case 0x6c: case 0x6e: case 0xa4: case 0xa6: case 0xaa: case 0xac: case 0xae:
			string_op<uint8_t>(op); break;
		case 0x6d: case 0x6f: case 0xa5: case 0xa7: case 0xab: case 0xad: case 0xaf:
			string_op<uint16_t>(op & 0xfeu); break;

		case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
		case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f:
			jump_short(condition(op & 15u)); break;

		case 0x80: case 0x82: {
			get_modrm();
			const uint8_t a = get_rm<uint8_t>(), r = alu<uint8_t>(modrm_reg(),a,fetch8());
			if (modrm_reg() != 7) set_rm<uint8_t>(r);
			break;
		}
		case 0x81: case 0x83: {
			get_modrm();
			const uint16_t a = get_rm<uint16_t>(), b = op == 0x81 ? fetch16() : (uint16_t)(int8_t)fetch8();
			const uint16_t r = alu<uint16_t>(modrm_reg(),a,b);
			if (modrm_reg() != 7) set_rm<uint16_t>(r);
			break;
		}
		case 0x84: get_modrm(); do_logic<uint8_t>(get_rm<uint8_t>() & get_reg<uint8_t>(modrm_reg())); break;
		case 0x85: get_modrm(); do_logic<uint16_t>(get_rm<uint16_t>() & get_reg<uint16_t>(modrm_reg())); break;
		case 0x86: { get_modrm(); const uint8_t a = get_rm<uint8_t>(); set_rm<uint8_t>(get_reg<uint8_t>(modrm_reg())); set_reg(modrm_reg(),a); break; }
		case 0x87: { get_modrm(); const uint16_t a = get_rm<uint16_t>(); set_rm<uint16_t>(get_reg<uint16_t>(modrm_reg())); set_reg(modrm_reg(),a); break; }
		case 0x88: get_modrm(); set_rm<uint8_t>(get_reg<uint8_t>(modrm_reg())); break;
		case 0x89: get_modrm(); set_rm<uint16_t>(get_reg<uint16_t>(modrm_reg())); break;
		case 0x8a: get_modrm(); set_reg(modrm_reg(),get_rm<uint8_t>()); break;
		case 0x8b: get_modrm(); set_reg(modrm_reg(),get_rm<uint16_t>()); break;
		case 0x8c: get_modrm(); set_rm<uint16_t>(SegValue((SegNames)(modrm_reg() & 3u))); break;
		case 0x8d: get_modrm(); reg_16(modrm_reg()) = v20.ea; break;
		case 0x8e: {
			get_modrm();
			const unsigned int seg = modrm_reg() & 3u;
			SegSet16(seg,get_rm<uint16_t>());
			if (seg == ss || seg == cs) CPU_Cycles++;
			break;
		}
		case 0x8f: { get_modrm(); const uint16_t v = pop16(); set_rm<uint16_t>(v); break; }

		case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
			const uint16_t a = reg_ax;
			reg_ax = reg_16(op & 7u);
			reg_16(op & 7u) = a;
			break;
		}
		case 0x98: reg_ax = (uint16_t)(int8_t)reg_al; break;
		case 0x99: reg_dx = (reg_ax & 0x8000u) ? 0xffffu : 0u; break;
		case 0x9a: {
			const uint16_t nip = fetch16(), ncs = fetch16();
			push16(SegValue(cs)); push16(v20.ip);
			set_cs(ncs); v20.ip = nip;
			break;
		}
		case 0x9b: break;			/* POLL: the 8087 is always ready */
		case 0x9c: push16((uint16_t)reg_flags); break;
		case 0x9d:
			CPU_SetFlags(pop16(),0xffffu);
			if (flag(F_TF)) return LEAVE;
			if (flag(F_IF) && PIC_IRQCheck) return LEAVE;
			break;
		case 0x9e: set_flags(F_ARITH & ~F_OF,reg_ah & (F_ARITH & ~F_OF)); break;
		case 0x9f: reg_ah = (uint8_t)reg_flags; break;
		case 0xa0: reg_al = rd8(data_seg(ds),fetch16()); break;
		case 0xa1: reg_ax = rd16(data_seg(ds),fetch16()); break;
		case 0xa2: wr8(data_seg(ds),fetch16(),reg_al); break;
		case 0xa3: wr16(data_seg(ds),fetch16(),reg_ax); break;
		case 0xa8: do_logic<uint8_t>(reg_al & fetch8()); break;
		case 0xa9: do_logic<uint16_t>(reg_ax & fetch16()); break;
		case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
			set_reg(op & 7u,fetch8()); break;
		case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
			set_reg(op & 7u,fetch16()); break;

		case 0xc0: case 0xd0: case 0xd2: {
			get_modrm();
			const uint8_t a = get_rm<uint8_t>();
			set_rm<uint8_t>(do_shift<uint8_t>(modrm_reg(),a,op == 0xc0 ? fetch8() : (op == 0xd0 ? 1u : reg_cl)));
			break;
		}
		case 0xc1: case 0xd1: case 0xd3: {
			get_modrm();
			const uint16_t a = get_rm<uint16_t>();
			set_rm<uint16_t>(do_shift<uint16_t>(modrm_reg(),a,op == 0xc1 ? fetch8() : (op == 0xd1 ? 1u : reg_cl)));
			break;
		}
		case 0xc2: { const uint16_t n = fetch16(); v20.ip = pop16(); reg_sp += n; break; }
		case 0xc3: v20.ip = pop16(); break;
		case 0xc4: case 0xc5: {
			get_modrm();
			const uint16_t off = rd16(v20.ea_seg,v20.ea), seg = rd16(v20.ea_seg,(uint16_t)(v20.ea+2u));
			reg_16(modrm_reg()) = off;
			SegSet16(op == 0xc4 ? es : ds,seg);
			break;
		}
		case 0xc6: get_modrm(); set_rm<uint8_t>(fetch8()); break;
		case 0xc7: get_modrm(); set_rm<uint16_t>(fetch16()); break;
		case 0xc8: {		/* ENTER */
			const uint16_t size = fetch16();
			const unsigned int level = fetch8() & 31u;
			push16(reg_bp);
			const uint16_t frame = reg_sp;
			if (level) {
				uint16_t bp = reg_bp;
				for (unsigned int i=1;i < level;i++) { bp -= 2; push16(rd16(ss,bp)); }
				push16(frame);
			}
			reg_bp = frame;
			reg_sp -= size;
			break;
		}
		case 0xc9: reg_sp = reg_bp; reg_bp = pop16(); break;
		case 0xca: { const uint16_t n = fetch16(); v20.ip = pop16(); set_cs(pop16()); reg_sp += n; break; }
		case 0xcb: v20.ip = pop16(); set_cs(pop16()); break;
		case 0xcc:
#ifndef V20_STANDALONE
			if (CALLBACK_Int3Prefix && CALLBACK_Int3PrefixFollows((LinearPt)(SegPhys(cs)+v20.ip))) {
				v20.ip += 2;	/* FE 38 */
				v20_callback = fetch16();
				return LEAVE_CALLBACK;
			}
#if C_DEBUG
			if (DEBUG_Breakpoint() || DEBUG_IntBreakpoint(3)) { v20.ip = v20.start; v20_callback = debugCallback; return LEAVE_CALLBACK; }
#endif
#endif
			interrupt(3); cpu.trap_skip = true;
			break;
		case 0xcd: {
			const uint8_t num = fetch8();
#if C_DEBUG
			if (DEBUG_IntBreakpoint(num)) { v20.ip = v20.start; v20_callback = debugCallback; return LEAVE_CALLBACK; }
#endif
			interrupt(num); cpu.trap_skip = true;
			break;
		}
		case 0xce:
			if (flag(F_OF)) { interrupt(4); cpu.trap_skip = true; }
			break;
		case 0xcf:
			v20.ip = pop16(); set_cs(pop16());
			CPU_SetFlags(pop16(),0xffffu);
			if (flag(F_TF)) return LEAVE;
			if (flag(F_IF) && PIC_IRQCheck) return LEAVE;
			break;
		case 0xd4: {		/* AAM */
			const uint8_t b = fetch8();
			if (b == 0) reg_ah = 0xff;		/* no divide error */
			else { reg_ah = reg_al / b; reg_al = reg_al % b; }
			set_flags(F_SF|F_ZF|F_PF,szp8(reg_al));
			break;
		}
		case 0xd5:			/* AAD: always base 10 */
			fetch8();
			reg_ax = (uint8_t)(reg_ah*10u + reg_al);
			set_flags(F_SF|F_ZF|F_PF,szp8(reg_al));
			break;
		case 0xd6:			/* undocumented: XLAT */
		case 0xd7: reg_al = rd8(data_seg(ds),(uint16_t)(reg_bx + reg_al)); break;
		case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc: case 0xdd: case 0xde: case 0xdf:
#if C_FPU
			fpu_escape(op & 7u);
#else
			get_modrm();
#endif
			break;
		case 0xe0: reg_cx--; jump_short(reg_cx != 0 && !flag(F_ZF)); break;
		case 0xe1: reg_cx--; jump_short(reg_cx != 0 && flag(F_ZF)); break;
		case 0xe2: reg_cx--; jump_short(reg_cx != 0); break;
		case 0xe3: jump_short(reg_cx == 0); break;
		case 0xe4: reg_al = (uint8_t)IO_ReadB(fetch8()); break;
		case 0xe5: reg_ax = (uint16_t)IO_ReadW(fetch8()); break;
		case 0xe6: IO_WriteB(fetch8(),reg_al); break;
		case 0xe7: IO_WriteW(fetch8(),reg_ax); break;
		case 0xe8: { const uint16_t d = fetch16(); push16(v20.ip); v20.ip = (uint16_t)(v20.ip + d); break; }
		case 0xe9: { const uint16_t d = fetch16(); v20.ip = (uint16_t)(v20.ip + d); break; }
		case 0xea: { const uint16_t nip = fetch16(), ncs = fetch16(); set_cs(ncs); v20.ip = nip; break; }
		case 0xeb: jump_short(true); break;
		case 0xec: reg_al = (uint8_t)IO_ReadB(reg_dx); break;
		case 0xed: reg_ax = (uint16_t)IO_ReadW(reg_dx); break;
		case 0xee: IO_WriteB(reg_dx,reg_al); break;
		case 0xef: IO_WriteW(reg_dx,reg_ax); break;
		case 0xf4: CPU_HLT(v20.ip); return LEAVE;
		case 0xf5: reg_flags ^= F_CF; break;
		case 0xf6: grp3<uint8_t>(); break;
		case 0xf7: grp3<uint16_t>(); break;
		case 0xf8: set_flags(F_CF,0); break;
		case 0xf9: set_flags(F_CF,F_CF); break;
		case 0xfa: set_flags(F_IF,0); break;
		case 0xfb: {
			const bool if_before = flag(F_IF);
			set_flags(F_IF,F_IF);
			if (PIC_IRQCheck || CPU_STI_SliceEnd(if_before)) {	/* one more instruction before the interrupt */
				CPU_CycleLeft += CPU_Cycles - 1;
				CPU_Cycles = 1;
			}
			break;
		}
		case 0xfc: set_flags(F_DF,0); cpu.direction = 1; break;
		case 0xfd: set_flags(F_DF,F_DF); cpu.direction = -1; break;
		case 0xfe:
			get_modrm();
			switch (modrm_reg()) {
			case 0: set_rm<uint8_t>(do_inc<uint8_t>(get_rm<uint8_t>())); break;
			case 1: set_rm<uint8_t>(do_dec<uint8_t>(get_rm<uint8_t>())); break;
			case 7:			/* DOSBox-X callback */
				v20_callback = fetch16();
				return LEAVE_CALLBACK;
			default: break;
			}
			break;
		case 0xff:
			get_modrm();
			switch (modrm_reg()) {
			case 0: set_rm<uint16_t>(do_inc<uint16_t>(get_rm<uint16_t>())); break;
			case 1: set_rm<uint16_t>(do_dec<uint16_t>(get_rm<uint16_t>())); break;
			case 2: { const uint16_t a = get_rm<uint16_t>(); push16(v20.ip); v20.ip = a; break; }
			case 3: {
				const uint16_t nip = rd16(v20.ea_seg,v20.ea), ncs = rd16(v20.ea_seg,(uint16_t)(v20.ea+2u));
				push16(SegValue(cs)); push16(v20.ip);
				set_cs(ncs); v20.ip = nip;
				break;
			}
			case 4: v20.ip = get_rm<uint16_t>(); break;
			case 5: {
				const uint16_t nip = rd16(v20.ea_seg,v20.ea), ncs = rd16(v20.ea_seg,(uint16_t)(v20.ea+2u));
				set_cs(ncs); v20.ip = nip;
				break;
			}
			default:
				if (!is_mem()) { reg_sp -= 2; wr16(ss,reg_sp,reg_16(v20.modrm & 7u)); }
				else push16(get_rm<uint16_t>());
				break;
			}
			break;
		default:
			break;
		}
		return NEXT;
	}
}

#ifndef V20_STANDALONE
Bits CPU_CoreV20_Run(void) {
	FillFlags();
	while (CPU_Cycles-- > 0) {
#if C_DEBUG
#if C_HEAVY_DEBUG
		if (DEBUG_HeavyIsBreakpoint()) return (Bits)debugCallback;
#endif
#endif
		cycle_count++;
		v20.ip = reg_ip;
		const int r = V20_Step();
		if (r == LEAVE && CPU_IsHLTed()) return CBRET_NONE;	/* CPU_HLT has set EIP */
		reg_eip = v20.ip;
		if (r == LEAVE_CALLBACK) return (Bits)v20_callback;
		if (r == LEAVE) {
			if (flag(F_TF)) cpudecoder = CPU_CoreV20_Trap_Run;
			return CBRET_NONE;
		}
	}
	return CBRET_NONE;
}

Bits CPU_CoreV20_Trap_Run(void) {
	const cpu_cycles_count_t rest = CPU_Cycles - 1; /* of the time slice */
	CPU_CycleLeft += rest; /* the emulated time stays right, see PIC_TickIndexND() */
	CPU_Cycles = 1;
	cpu.trap_skip = false;

	const Bits ret = CPU_CoreV20_Run();
	if (!cpu.trap_skip) CPU_DebugException(DBINT_STEP,reg_eip);
	CPU_CycleLeft -= rest;
	CPU_Cycles = rest;
	cpudecoder = &CPU_CoreV20_Run;

	return ret;
}
#endif
