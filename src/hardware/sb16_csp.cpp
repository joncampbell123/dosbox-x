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

/* SGS-Thomson ST18932 DSP core (Sound Blaster 16 ASP/CSP), a port of src/tools/csp/st18sim.py. Keep the two in
 * step: src/tools/csp/st18cmp.py runs both on Creative's programs and compares the state after every
 * instruction. */

#include <string.h>
#include "sb16_csp.h"

static inline uint32_t bits(uint32_t w,unsigned int hi,unsigned int lo) {
	return (w >> lo) & ((1u << (hi - lo + 1u)) - 1u);
}

static inline int32_t s16(uint32_t v) {
	return (int32_t)(int16_t)(uint16_t)v;
}

static inline uint16_t hi16(uint32_t v) {
	return (uint16_t)(v >> 16u);
}

/* ALU codes that do not use the R input: an R memory operand is then not read (matters for ERAM 800h/801h) */
static bool alu_l_only(unsigned int code) {
	switch (code) {
		case 0x00: case 0x1B: case 0x07: case 0x0B: case 0x0F: case 0x19: case 0x1A: case 0x17: case 0x18:
		case 0x14: case 0x13: case 0x1C: case 0x09:
			return true;
	}
	return false;
}

static char ptr_space(int p) {
	return "XXYYEECC"[p];
}

void ST18932::Reset(void) {
	uint32_t prog[512];
	memcpy(prog,s.prog,sizeof(prog));
	memset(&s,0,sizeof(s));
	memcpy(s.prog,prog,sizeof(prog));
}

void ST18932::Restart(void) {	/* a new program: data RAM stays (Creative's init programs prepare it for main) */
	s.A = s.B = s.D = s.P = s.P_next = 0;
	s.T = s.M = s.N = 0;
	s.N_imm = 0;
	memset(s.F,0,sizeof(s.F));
	s.F_count = 0;
	memset(s.ptr,0,sizeof(s.ptr));
	memset(s.flags,0,sizeof(s.flags));
	s.stack_count = 0;
	s.loop_active = 0;
	s.sat = s.mode = s.S = 0;
	s.circ_x = s.circ_y = 0;
	s.pc = 0;
}

uint16_t ST18932::Read(char space,uint16_t addr) {
	switch (space) {
		case 'X': return s.X[addr & 0xFFu];
		case 'Y': return s.Y[addr & 0xFFu];
		case 'E':
			addr &= 0xFFFu;
			if (addr >= 0x800u) return bus ? bus->ReadIO(addr) : 0;
			return s.E[addr & 0x1FFu];
	}
	s.unknown++;	/* CRAM/CROM */
	return 0;
}

void ST18932::Write(char space,uint16_t addr,uint16_t val) {
	switch (space) {
		case 'X': s.X[addr & 0xFFu] = val; break;
		case 'Y': s.Y[addr & 0xFFu] = val; break;
		case 'E':
			addr &= 0xFFFu;
			if (addr >= 0x800u) { if (bus) bus->WriteIO(addr,val); }
			else s.E[addr & 0x1FFu] = val;
			break;
		default: s.unknown++; break;
	}
}

void ST18932::PostMod(int p,unsigned int code) {
	const bool circ = (p == ST18_X0 && s.circ_x) || (p == ST18_Y0 && s.circ_y);
	if (circ && (code == 1 || code == 3)) {	/* circular mode: X0 (Y0) cycles between INI X0 and X1 */
		const uint16_t lo = (p == ST18_X0) ? s.circ_x_lo : s.circ_y_lo;
		const uint16_t hi = s.ptr[p + 1];
		const uint16_t v = s.ptr[p];
		if (code == 1) s.ptr[p] = (v == hi) ? lo : (uint16_t)(v + 1u);
		else s.ptr[p] = (v == lo) ? hi : (uint16_t)(v - 1u);
	}
	else if (code == 1) s.ptr[p] = (s.ptr[p] + 1u) & 0xFFFu;
	else if (code == 3) s.ptr[p] = (s.ptr[p] - 1u) & 0xFFFu;
	else if (code == 2) s.unknown++;
}

/* used: bit mask of the pointers the instruction used; each address unit's post-modification applies to those */
void ST18932::PostMods(uint32_t w,unsigned int used,bool full) {
	static const unsigned int unit_ptrs[3] = {0x03u,0x0Cu,0xF0u};	/* X: X0 X1, Y: Y0 Y1, E: E0 E1 C0 C1 */
	static const unsigned int unit_lo[3] = {4,6,8};
	static const int unit_default[3] = {ST18_X0,ST18_Y0,ST18_E0};
	for (unsigned int u=0;u < 3;u++) {
		if (u != 0 && !full) continue;
		const unsigned int code = bits(w,unit_lo[u] + 1u,unit_lo[u]);
		if (code == 0) continue;
		unsigned int c = used & unit_ptrs[u];
		if (c == 0) {
			c = 1u << unit_default[u];
			s.unknown++;
		}
		for (int p=0;p < ST18_PTRS;p++) {
			if (c & (1u << p)) PostMod(p,code);
		}
	}
}

/* 32-bit ALU; false if the code has no result (NOP, unknown) */
bool ST18932::Alu(unsigned int code,uint32_t l,uint32_t r,uint32_t &res) {
	int carry = -1;
	bool ovf = false;
	const uint32_t c = s.flags[ST18_F_CR];
	uint64_t t;
#define ADD(x,y,cin) do { const uint32_t ax = (x),ay = (y); t = (uint64_t)ax + ay + (cin); res = (uint32_t)t; \
	carry = (int)((t >> 32u) & 1u); ovf = ((ax ^ res) & (ay ^ res) & 0x80000000u) != 0; } while (0)
	switch (code) {
		case 0x02: ADD(l,r,0u); break;					/* ADD */
		case 0x03: ADD(l,r,c); break;					/* ADDC */
		case 0x01: ADD(r,(uint32_t)((int32_t)l >> 4),0u); break;	/* ADDS: R + L/16 */
		case 0x04: ADD(l,~r,1u); break;					/* SUB: L - R */
		case 0x06: ADD(~l,r,1u); break;					/* SUBR: R - L */
		case 0x05: ADD(l,~r,c); break;					/* SBC */
		case 0x08: ADD(~l,r,c); break;					/* SBCR */
		case 0x1D: ADD(r,~(uint32_t)((int32_t)l >> 4),1u); break;	/* SUBS: R - L/16 */
		case 0x1E:							/* ST18932 (ours: SGN): R, or -R if SR */
			if (s.flags[ST18_F_SR]) ADD(0u,~r,1u);
			else ADD(0u,r,0u);
			break;
		case 0x0E: res = l & r; break;
		case 0x0D: res = l | r; break;
		case 0x0C: res = l ^ r; break;
		case 0x16: res = ~r; break;					/* COMR (the sheet's table reads as A) */
		case 0x18: res = ~l; break;					/* COML */
		case 0x14: res = l; break;					/* TRAA */
		case 0x15: res = r; break;					/* TRAB */
		case 0x13: res = 0; break;					/* CLR */
		case 0x1C: res = 0xFFFFFFFFu; break;				/* SET */
		case 0x0B: res = l << 1u; carry = (int)(l >> 31u); ovf = (((l >> 30u) ^ (l >> 31u)) & 1u) != 0; break;	/* ASL */
		case 0x0F: res = (uint32_t)((int32_t)l >> 1); carry = (int)(l & 1u); break;	/* ASR */
		case 0x1B: res = l << 1u; carry = (int)(l >> 31u); break;	/* LSL */
		case 0x07: res = l >> 1u; carry = (int)(l & 1u); break;		/* LSR */
		case 0x19: res = l << 8u; carry = (int)((l >> 24u) & 1u); break;	/* LSLB */
		case 0x1A: res = l >> 8u; carry = (int)((l >> 7u) & 1u); break;	/* LSRB */
		case 0x17: res = (l >> 1u) | (l << 31u); carry = (int)(l & 1u); break;	/* ROR */
		case 0x1F: {							/* ST18932 (guess): normalise count of L */
			uint32_t v = l;
			unsigned int n = 0;
			while (n < 31 && ((v >> 30u) & 1u) == ((v >> 31u) & 1u)) { v <<= 1u; n++; }
			res = (n < 15 ? n : 15u) << 16u;
			break;
		}
		case 0x00:
			return false;
		default:	/* ADDX, LCCR, RCE, RCER, RCR */
			s.unknown++;
			return false;
	}
#undef ADD
	if (s.sat && ovf) {	/* the true sign: L for a shift, else the opposite of the wrapped sign */
		const bool neg = (code == 0x0B) ? ((int32_t)l < 0) : !(res >> 31u);
		res = neg ? 0x80000000u : 0x7FFFFFFFu;
	}
	if (s.mode == 1) res &= 0xFFFF0000u;	/* MODE=REAL keeps 16 bits */
	s.flags[ST18_F_Z] = (res == 0);
	s.flags[ST18_F_SR] = (uint8_t)(res >> 31u);
	if (carry >= 0) s.flags[ST18_F_CR] = (uint8_t)carry;
	s.flags[ST18_F_OVF] = ovf;
	if (ovf) s.flags[ST18_F_MOVF] = 1;
	return true;
}

bool ST18932::Cond(unsigned int code) {
	switch (code) {
		case 0x0: return true;
		case 0x5: return s.flags[ST18_F_SR] != 0;
		case 0x9: return s.flags[ST18_F_SI] != 0;
		case 0x6: return s.flags[ST18_F_CR] != 0;
		case 0xA: return s.flags[ST18_F_CI] != 0;
		case 0x8: return s.flags[ST18_F_Z] != 0;
		case 0x7: return s.flags[ST18_F_OVF] != 0;
		case 0xB: {	/* MOVF: reading clears it */
			const bool v = s.flags[ST18_F_MOVF] != 0;
			s.flags[ST18_F_MOVF] = 0;
			return v;
		}
	}
	return bus ? bus->ExtCond(code) : false;
}

bool ST18932::Taken(uint32_t w) {
	const unsigned int c = bits(w,26,23);
	const bool sense = (w >> 27u) & 1u;
	if (c == 0) return sense;
	return Cond(c) == sense;
}

/* dst: 0 D, 1 FIFO, 2 A, 3 B; D always takes the result */
void ST18932::Store(uint32_t res,unsigned int dst) {
	s.D = res;
	if (dst == 2) s.A = res;
	else if (dst == 3) s.B = res;
	else if (dst == 1) {
		if (s.F_count == 4) {
			memmove(&s.F[0],&s.F[1],3 * sizeof(s.F[0]));
			s.F_count = 3;
		}
		s.F[s.F_count++] = res;
	}
}

uint32_t ST18932::FifoPop(void) {	/* FIFO reads take the oldest entry */
	if (s.F_count == 0) return 0;
	const uint32_t v = s.F[0];
	memmove(&s.F[0],&s.F[1],3 * sizeof(s.F[0]));
	s.F[--s.F_count] = 0;
	return v;
}

uint16_t ST18932::Ccr(void) const {
	return (uint16_t)(s.flags[ST18_F_SR] | (s.flags[ST18_F_SI] << 1) | (s.flags[ST18_F_CR] << 2) |
		(s.flags[ST18_F_CI] << 3) | (s.flags[ST18_F_Z] << 4) | (s.flags[ST18_F_OVF] << 5) | (s.flags[ST18_F_MOVF] << 6));
}

uint16_t ST18932::ZBus(unsigned int sel) {
	switch (sel) {
		case 0: return hi16(s.D);
		case 1: return hi16(FifoPop());
		case 2: return hi16(s.A);
		case 3: return hi16(s.B);
		case 4: return s.T;
		case 5: return Ccr();
	}
	return 0;
}

void ST18932::Push(uint16_t v) {
	if (s.stack_count == 16) {
		memmove(&s.stack[0],&s.stack[1],15 * sizeof(s.stack[0]));
		s.stack_count = 15;
	}
	s.stack[s.stack_count++] = v;
}

uint16_t ST18932::Pop(void) {
	if (s.stack_count == 0) return 0;
	return s.stack[--s.stack_count];
}

bool ST18932::AtIdle(void) const {
	return s.stack_count == 0 && s.prog[s.pc & 0x1FFu] == (0x88000000u | ((uint32_t)s.pc << 6u));
}

void ST18932::Interrupt(unsigned int vector) {
	Push(s.pc);
	s.pc = (uint16_t)vector;
}

/* L-bus source of OPIN/OPIM: [X0] [X1] [Y0] RIN T [E1] [C0] [C1]; ptr = pointer used or -1 */
uint16_t ST18932::LSource(unsigned int code,int &ptr) {
	static const int map[8] = {ST18_X0,ST18_X1,ST18_Y0,-1,-1,ST18_E1,ST18_C0,ST18_C1};
	ptr = -1;
	if (code == 3) { s.unknown++; return 0; }	/* RIN */
	if (code == 4) return s.T;
	ptr = map[code];
	return Read(ptr_space(ptr),s.ptr[ptr]);
}

void ST18932::SetShift(uint16_t val) {
	val &= 0x1Fu;
	const uint32_t lim = s.creg[1];
	if ((lim & 0xC0u) == 0xC0u && val > ((lim >> 11u) & 0x1Fu)) val = (lim >> 11u) & 0x1Fu;	/* guess: RINI r1 mode 3 = shift count limit */
	s.S = (uint8_t)val;
}

void ST18932::OpIn(uint32_t w) {
	static const int rmap[4] = {ST18_X0,ST18_E0,ST18_Y0,ST18_Y1};
	static const int zmap[8] = {-1,-1,ST18_Y0,ST18_Y1,ST18_E0,ST18_E1,ST18_X0,ST18_X1};
	const unsigned int code = bits(w,21,17);
	const uint16_t zval = ZBus(bits(w,14,12));
	if (w & 1u) s.T = zval;		/* Z->T before the ALU */
	int lptr;
	const uint16_t l = LSource(bits(w,26,24),lptr);
	const bool need = ((w >> 10u) & 1u) || (!((w >> 22u) & 1u) && !alu_l_only(code));
	const int rptr = rmap[bits(w,28,27)];
	const uint16_t r = need ? Read(ptr_space(rptr),s.ptr[rptr]) : 0;
	const unsigned int dst = bits(w,16,15);
	const uint32_t left = ((w >> 23u) & 1u) ? s.P : ((uint32_t)l << 16u);
	const uint32_t right = ((w >> 22u) & 1u) ? (dst == 3 ? s.B : s.A) : ((uint32_t)r << 16u);
	uint32_t res;
	const bool have = Alu(code,left,right,res);
	unsigned int used = 0;
	if (lptr >= 0) used |= 1u << lptr;
	const unsigned int zd = bits(w,3,1);
	if (zd == 1) s.unknown++;	/* ROUT */
	else if (zd) {
		Write(ptr_space(zmap[zd]),s.ptr[zmap[zd]],zval);
		used |= 1u << zmap[zd];
	}
	if ((w >> 29u) & 1u) s.T = l;
	if ((w >> 11u) & 1u) s.M = l;
	if ((w >> 10u) & 1u) { s.N = r; s.N_imm = 0; }
	if (have) Store(res,dst);
	if (!((w >> 22u) & 1u) || ((w >> 10u) & 1u)) used |= 1u << rptr;
	PostMods(w,used,true);
}

void ST18932::OpDi(uint32_t w) {
	static const int rmap[4] = {ST18_X0,ST18_E0,ST18_Y0,ST18_Y1};
	/* Z destination: '' X0 ROUT X1 [Y0] Y0 [Y1] Y1 [E0] E0 [E1] E1 [X0] C0 LCR C1; ptr index, +16 = memory at it */
	static const int zmap[16] = {-1,ST18_X0,-2,ST18_X1,16+ST18_Y0,ST18_Y0,16+ST18_Y1,ST18_Y1,16+ST18_E0,ST18_E0,
		16+ST18_E1,ST18_E1,16+ST18_X0,ST18_C0,-2,ST18_C1};
	const unsigned int code = bits(w,21,17);
	const unsigned int sp = bits(w,26,24);	/* X ?1 Y RIN T E ?6 C */
	const uint16_t addr = (uint16_t)bits(w,15,4);
	uint16_t l = 0;
	if (sp == 0) l = Read('X',addr);
	else if (sp == 2) l = Read('Y',addr);
	else if (sp == 5) l = Read('E',addr);
	else if (sp == 7) l = Read('C',addr);
	else if (sp == 4) l = s.T;
	else s.unknown++;
	const int rptr = rmap[bits(w,28,27)];
	const uint16_t r = (!((w >> 22u) & 1u) && !alu_l_only(code)) ? Read(ptr_space(rptr),s.ptr[rptr]) : 0;
	const uint16_t zval = ((w >> 23u) & 1u) ? hi16(FifoPop()) : hi16(s.D);
	const uint32_t right = ((w >> 22u) & 1u) ? s.A : ((uint32_t)r << 16u);
	uint32_t res;
	const bool have = Alu(code,(uint32_t)l << 16u,right,res);
	const int zd = zmap[bits(w,3,0)];
	if (zd >= 16) Write(ptr_space(zd - 16),s.ptr[zd - 16],zval);
	else if (zd >= 0) s.ptr[zd] = zval & 0xFFFu;
	else if (zd == -2) s.unknown++;	/* ROUT, LCR */
	if (have) Store(res,((w >> 16u) & 1u) ? 2u : 1u);
}

void ST18932::OpIm(uint32_t w) {
	int lptr;
	const uint16_t l = LSource(bits(w,26,24),lptr);
	const uint16_t imm = (uint16_t)bits(w,15,0);
	const uint32_t left = ((w >> 23u) & 1u) ? s.P : ((uint32_t)l << 16u);
	const uint32_t right = ((w >> 22u) & 1u) ? s.A : ((uint32_t)imm << 16u);
	/* guess: OPIM loads the multiplier with L and the (unsigned) immediate (WFM0200A's leaky ADPCM predictor) */
	s.M = l; s.N = imm; s.N_imm = 1;
	uint32_t res;
	if (Alu(bits(w,21,17),left,right,res)) Store(res,((w >> 16u) & 1u) ? 2u : 1u);
}

void ST18932::OpShift(uint32_t w) {
	const unsigned int sp = bits(w,26,24);
	const uint16_t addr = (uint16_t)bits(w,15,4);
	uint32_t v = 0;
	if ((w >> 23u) & 1u) v = s.P;
	else if (sp == 0) v = (uint32_t)Read('X',addr) << 16u;
	else if (sp == 2) v = (uint32_t)Read('Y',addr) << 16u;
	else if (sp == 5) v = (uint32_t)Read('E',addr) << 16u;
	else if (sp == 7) v = (uint32_t)Read('C',addr) << 16u;
	else if (sp == 4) v = (uint32_t)s.T << 16u;
	else s.unknown++;
	const unsigned int n = (w & 8u) ? s.S : bits(w,20,17);	/* low bit 3: count from the shift register */
	uint32_t res;
	switch (bits(w,22,21)) {
		case 0: res = (uint32_t)((int32_t)v >> n); break;
		case 1: res = v << n; break;
		case 2: res = v >> n; break;
		default: res = n ? ((v >> n) | (v << (32u - n))) : v; break;
	}
	s.flags[ST18_F_Z] = (res == 0);
	s.flags[ST18_F_SR] = (uint8_t)(res >> 31u);
	Store(res,((w >> 16u) & 1u) ? 2u : 1u);
}

/* SVR destination: '' ROUT Y AMR E STR X D?7 */
static char svr_dest(uint32_t w) {
	return "\0RYAESXD"[bits(w,3,1)];
}

void ST18932::OpSvr(uint32_t w) {
	const unsigned int src = bits(w,25,22);	/* X0 X1 Y0 Y1 E0 E1 C0 C1 AMR LC A F D STA B ? */
	uint16_t val = 0;
	if (src < 8) val = s.ptr[src];
	else if (src == 10) val = hi16(s.A);
	else if (src == 11) val = hi16(FifoPop());
	else if (src == 12) val = hi16(s.D);
	else if (src == 13) val = Ccr();
	else if (src == 14) val = hi16(s.B);
	const unsigned int mid = bits(w,21,16);
	if (mid == 2) SetShift(val);
	else if (mid) s.unknown++;	/* 10h is in every handler: unknown */
	const char zd = svr_dest(w);
	if (zd == 'X' || zd == 'Y' || zd == 'E') Write(zd,(uint16_t)bits(w,15,4),val);
	else if (zd) s.unknown++;
	if (w & 1u) s.T = val;
}

void ST18932::OpSvr2(uint32_t w) {	/* guess: SVR form with a second register bank */
	const unsigned int src = bits(w,25,22);
	uint16_t val = 0;
	if (src == 3) val = s.S;
	else if (src == 8) val = s.T;	/* guess: WFM0001A stores the mailbox word (in T) this way */
	else s.unknown++;
	if (bits(w,21,16)) s.unknown++;
	const char zd = svr_dest(w);
	if (zd == 'X' || zd == 'Y' || zd == 'E') Write(zd,(uint16_t)bits(w,15,4),val);
	else if (zd) s.unknown++;
	if (w & 1u) s.T = val;
}

void ST18932::OpRini(uint32_t w) {	/* guess: second INI form, writes control register bits 25-22 */
	const unsigned int r = bits(w,25,22);
	s.creg[r] = w & 0x3FFFFFu;
	if (r != 1) s.unknown++;
}

void ST18932::OpBri(uint32_t w) {
	if (bits(w,5,4)) PostMods(w,0,false);
	if (!Taken(w)) return;
	if ((w >> 22u) & 1u) Push(s.pc);
	s.pc = ((w >> 28u) & 1u) ? Pop() : (uint16_t)bits(w,21,6);
}

void ST18932::OpBrc(uint32_t w) {
	if (!Taken(w)) return;
	if ((w >> 19u) & 1u) { s.pc = Pop(); return; }	/* RTI */
	uint16_t tgt;
	switch (bits(w,14,12)) {	/* NONE F A B T */
		case 1: tgt = hi16(FifoPop()); break;
		case 2: tgt = hi16(s.A); break;
		case 3: tgt = hi16(s.B); break;
		case 4: tgt = s.T; break;
		default: s.unknown++; return;
	}
	if ((w >> 22u) & 1u) Push(s.pc);
	s.pc = tgt & 0x1FFu;
}

void ST18932::OpIni(uint32_t w) {
	const unsigned int jd = bits(w,29,27);	/* AMR LCD Y0 Y1 CRR EN EF NONE */
	const unsigned int kd = bits(w,26,24);	/* X0 X1 LCI-LCR NONE E0 E1 C0 C1 */
	const unsigned int j = bits(w,19,12),k = bits(w,11,0);
	s.sat = (w >> 21u) & 1u;
	s.mode = (uint8_t)bits(w,23,22);
	if (jd == 2 || jd == 3) {		/* J bit 7: YRAM circular mode */
		s.ptr[jd == 2 ? ST18_Y0 : ST18_Y1] = j & 0x7Fu;
		if (jd == 2) s.y_lo = j & 0x7Fu;
		s.circ_y = (j & 0x80u) != 0;
		if (s.circ_y) s.circ_y_lo = s.y_lo;
	}
	else if (jd == 6) {			/* EF: empty the FIFO */
		memset(s.F,0,sizeof(s.F));
		s.F_count = 0;
	}
	else if (jd == 4) s.unknown++;		/* CRR */
	if (kd == 0 || kd == 1) {		/* K bit 7: XRAM circular mode */
		s.ptr[kd] = (k & 0x80u) ? (k & 0x7Fu) : k;
		if (kd == 0) s.x_lo = s.ptr[ST18_X0];
		s.circ_x = (k & 0x80u) != 0;
		if (s.circ_x) s.circ_x_lo = s.x_lo;
	}
	else if (kd >= 4) s.ptr[kd] = k;	/* E0 E1 C0 C1 */
	else if (kd == 2) {			/* LCI-LCR: hardware loop */
		const unsigned int d = (jd == 1) ? (j & 7u) : 0u;
		const unsigned int hib = (jd == 1) ? (((j >> 7u) & 1u) << 4u) : 0u;	/* J bit 7 = LCI bit 4 */
		s.loop_active = 1;
		s.loop_start = (uint16_t)(s.pc + d);
		s.loop_len = (uint16_t)((hib | ((k >> 8u) & 0xFu)) + 1u);
		s.loop_rep = (uint16_t)(k & 0xFFu);
	}
}

void ST18932::Step(void) {
	const uint16_t pc = s.pc;
	const uint32_t w = s.prog[pc & 0x1FFu];
	s.pc = (uint16_t)(pc + 1u);
	s.cycles++;
	/* ST18930 sheet: M and N load while P takes the previous product, so P = M*N two instructions after a
	 * load, and it stays until M or N changes */
	s.P = s.P_next;
	s.P_next = (uint32_t)(s16(s.M) * (s.N_imm ? (int32_t)s.N : s16(s.N)));
	if ((w >> 30u) == 0) OpIn(w);
	else if ((w >> 29u) == 2) OpDi(w);
	else if ((w >> 27u) == 0x0E) OpIm(w);
	else if ((w >> 27u) == 0x0F) OpShift(w);
	else if ((w >> 26u) == 0x18) OpSvr(w);
	else if ((w >> 26u) == 0x19) OpSvr2(w);
	else if ((w >> 26u) == 0x1A) OpRini(w);
	else if ((w >> 29u) == 4) OpBri(w);
	else if ((w >> 28u) == 0xA) OpBrc(w);
	else if ((w >> 30u) == 3) OpIni(w);
	else s.unknown++;
	if (s.loop_active && pc == (uint16_t)(s.loop_start + s.loop_len - 1u)) {
		if (s.loop_rep > 0) { s.loop_rep--; s.pc = s.loop_start; }
		else s.loop_active = 0;
	}
}
