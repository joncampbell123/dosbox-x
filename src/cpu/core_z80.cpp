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

/* The Z80 of the PC-8801 (see z80.h). x, y, z in the comments are the bits 7-6, 5-3 and 2-0 of an opcode. */

#include "z80.h"

static uint8_t szp(uint8_t v) {		/* S Z Y X P */
	uint8_t p = (uint8_t)(v ^ (v >> 4)); p ^= (uint8_t)(p >> 2); p ^= (uint8_t)(p >> 1);
	return (uint8_t)((v & (Z80::SF | Z80::YF | Z80::XF)) | (v ? 0 : Z80::ZF) | ((p & 1) ? 0 : Z80::PF));
}
static inline uint8_t sz(uint8_t v) { return (uint8_t)((v & (Z80::SF | Z80::YF | Z80::XF)) | (v ? 0 : Z80::ZF)); }

void Z80::reset(void) {
	pc = 0;
	i = rr = im = 0;
	iff1 = iff2 = halted = ei = ld_a_ir = false;
	sp = 0xFFFF;
	r[A] = r[F] = 0xFF;
	wz = 0;
	q = 0;
}

bool Z80::cond(unsigned int c) const {
	static const uint8_t bit[4] = { ZF,CF,PF,SF };
	return ((r[F] & bit[c >> 1]) != 0) == ((c & 1) != 0);
}

/* ADD ADC SUB SBC AND XOR OR CP */
void Z80::alu(unsigned int op,uint8_t v) {
	const uint8_t a = r[A];
	unsigned int n;

	switch (op) {
		case 0: case 1:
			n = a + v + (op == 1 ? r[F] & CF : 0u);
			flags((uint8_t)(sz((uint8_t)n) | (n >> 8) | ((a ^ v ^ n) & HF) | (((a ^ n) & (v ^ n) & 0x80) >> 5)));
			r[A] = (uint8_t)n;
			break;
		case 2: case 3: case 7:
			n = (unsigned int)a - v - (op == 3 ? r[F] & CF : 0u);
			flags((uint8_t)((sz((uint8_t)n) & ~(XF | YF)) | ((op == 7 ? v : n) & (XF | YF)) | ((n >> 8) & CF) | NF |
				((a ^ v ^ n) & HF) | (((a ^ v) & (a ^ n) & 0x80) >> 5)));
			if (op != 7) r[A] = (uint8_t)n;
			break;
		case 4: r[A] = a & v; flags(szp(r[A]) | HF); break;
		case 5: r[A] = a ^ v; flags(szp(r[A])); break;
		default: r[A] = a | v; flags(szp(r[A])); break;
	}
}

uint8_t Z80::inc(uint8_t v) {
	v++;
	flags((uint8_t)((r[F] & CF) | sz(v) | ((v & 15) == 0 ? HF : 0) | (v == 0x80 ? PF : 0)));
	return v;
}

uint8_t Z80::dec(uint8_t v) {
	v--;
	flags((uint8_t)((r[F] & CF) | NF | sz(v) | ((v & 15) == 15 ? HF : 0) | (v == 0x7F ? PF : 0)));
	return v;
}

/* RLC RRC RL RR SLA SRA SLL SRL */
uint8_t Z80::rotate(unsigned int op,uint8_t v) {
	const uint8_t old = r[F] & CF;
	const uint8_t c = (op & 1) ? v & 1 : v >> 7;

	if (op & 1) v >>= 1; else v = (uint8_t)(v << 1);
	switch (op) {
		case 0: v |= c; break;
		case 1: v |= (uint8_t)(c << 7); break;
		case 2: v |= old; break;
		case 3: v |= (uint8_t)(old << 7); break;
		case 5: v |= (v & 0x40) << 1; break;
		case 6: v |= 1; break;
		default: break;
	}
	flags(szp(v) | c);
	return v;
}

uint16_t Z80::add16(uint16_t a,uint16_t b) {
	const uint32_t n = (uint32_t)a + b;
	wz = (uint16_t)(a + 1);
	flags((uint8_t)((r[F] & (SF | ZF | PF)) | ((n >> 8) & (XF | YF)) | (n >> 16) | (((a ^ b ^ n) >> 8) & HF)));
	return (uint16_t)n;
}

void Z80::adc16(uint16_t b) {
	const uint16_t a = hl();
	const uint32_t n = (uint32_t)a + b + (r[F] & CF);
	wz = (uint16_t)(a + 1);
	flags((uint8_t)(((n >> 8) & (SF | XF | YF)) | ((n & 0xFFFF) ? 0 : ZF) | (n >> 16) | (((a ^ b ^ n) >> 8) & HF) |
		(((a ^ n) & (b ^ n) & 0x8000) >> 13)));
	set_pair(2,(uint16_t)n);
}

void Z80::sbc16(uint16_t b) {
	const uint16_t a = hl();
	const uint32_t n = (uint32_t)a - b - (r[F] & CF);
	wz = (uint16_t)(a + 1);
	flags((uint8_t)(((n >> 8) & (SF | XF | YF)) | ((n & 0xFFFF) ? 0 : ZF) | ((n >> 16) & CF) | NF | (((a ^ b ^ n) >> 8) & HF) |
		(((a ^ b) & (a ^ n) & 0x8000) >> 13)));
	set_pair(2,(uint16_t)n);
}

void Z80::daa(void) {
	const uint8_t a = r[A],f = r[F];
	uint8_t add = 0,c = f & CF;

	if ((f & HF) || (a & 15) > 9) add = 6;
	if (c || a > 0x99) { add |= 0x60; c = CF; }
	r[A] = (uint8_t)((f & NF) ? a - add : a + add);
	flags((uint8_t)(szp(r[A]) | c | (f & NF) | ((a ^ r[A]) & HF)));
}

unsigned int Z80::irq(void) {
	if (!iff1 || ei) return 0;
	if (halted) { halted = false; pc++; }
	if (ld_a_ir) r[F] &= (uint8_t)~PF;	/* IFF2 is copied too late */
	iff1 = iff2 = false;
	ld_a_ir = false;
	q = 0;
	rr = (uint8_t)((rr & 0x80) | ((rr + 1) & 0x7F));
	const uint8_t v = acknowledge();
	if (im == 0 && v == 0) return 6;	/* NOP, as in the disk unit of the PC-8801: it only ends a HALT */
	push(pc);
	if (im == 2) {
		pc = wz = rd16((uint16_t)((i << 8) | v));
		return 19;
	}
	pc = wz = (uint16_t)(im == 0 && (v & 0xC7) == 0xC7 ? v & 0x38 : 0x38);	/* mode 0: only RST is known here */
	return 13;
}

unsigned int Z80::nmi(void) {
	if (halted) { halted = false; pc++; }
	iff1 = false;
	ei = ld_a_ir = false;
	q = 0;
	rr = (uint8_t)((rr & 0x80) | ((rr + 1) & 0x7F));
	push(pc);
	pc = wz = 0x66;
	return 11;
}

unsigned int Z80::step(void) {
	ei = ld_a_ir = false;
	uint8_t before = q;
	q = 0;
	uint8_t op = m1();
	unsigned int t = 0;
	uint16_t *index = 0;
	while (op == 0xDD || op == 0xFD) {
		index = op == 0xDD ? &ix : &iy;
		op = m1();
		before = 0;
		t += 4;
	}
	if (op == 0x37 || op == 0x3F) {		/* SCF, CCF: Y and X are from A, and from F if the last instruction left it alone */
		const uint8_t c = op == 0x37 ? CF : ((r[F] & CF) ? HF : CF);
		flags((uint8_t)((r[F] & (SF | ZF | PF)) | c | (((before ^ r[F]) | r[A]) & (XF | YF))));
		return t + 4;
	}
	if (op == 0xCB) return t + (index ? cb_index(*index) : cb());
	if (op == 0xED) return t + ed();
	return t + main(op,index);
}

unsigned int Z80::main(uint8_t op,uint16_t *index) {
	const unsigned int x = op >> 6,y = (op >> 3) & 7,z = op & 7,p = y >> 1;
	uint8_t half[2] = { index ? (uint8_t)(*index >> 8) : r[H],index ? (uint8_t)*index : r[L] };	/* H and L, or those of IX or IY */
	const uint16_t hlx = index ? *index : hl();
	auto set_hlx = [&](uint16_t v) { if (index) *index = v; else set_pair(2,v); };
	auto get = [&](unsigned int n) -> uint8_t { return n == H || n == L ? half[n - H] : r[n == 7 ? (unsigned int)A : n]; };
	auto put = [&](unsigned int n,uint8_t v) {
		if (n == H) set_hlx((uint16_t)((hlx & 0xFF) | (v << 8)));
		else if (n == L) set_hlx((uint16_t)((hlx & 0xFF00) | v));
		else r[n == 7 ? (unsigned int)A : n] = v;
	};
	auto address = [&]() -> uint16_t {	/* (HL), (IX+d) */
		if (!index) return hlx;
		wz = (uint16_t)(*index + (int8_t)imm());
		return wz;
	};
	const unsigned int extra = index ? 8 : 0;
	uint16_t a;

	if (x == 1) {
		if (op == 0x76) {
			halted = true;
			pc--;
			return 4;
		}
		if (z == 6) { r[y == 7 ? (unsigned int)A : y] = rd(address()); return 7 + extra; }
		if (y == 6) { a = address(); wr(a,r[z == 7 ? (unsigned int)A : z]); return 7 + extra; }
		put(y,get(z));
		return 4;
	}
	if (x == 2) {
		if (z == 6) { alu(y,rd(address())); return 7 + extra; }
		alu(y,get(z));
		return 4;
	}
	if (x == 0) switch (z) {
		case 0:
			if (y == 0) return 4;
			if (y == 1) {
				for (unsigned int n=0;n < 2;n++) { const uint8_t v = r[6 + n]; r[6 + n] = alt[6 + n]; alt[6 + n] = v; }
				return 4;
			}
			{
				const int8_t d = (int8_t)imm();
				if (y == 2) { if (--r[B] == 0) return 8; }
				else if (y >= 4 && !cond(y - 4)) return 7;
				pc = wz = (uint16_t)(pc + d);
				return y == 2 ? 13 : 12;
			}
		case 1:
			if (y & 1) {
				set_hlx(add16(hlx,p == 2 ? hlx : p == 3 ? sp : p ? de() : bc()));
				return 11;
			}
			a = imm16();
			if (p == 2) set_hlx(a); else if (p == 3) sp = a; else set_pair(p,a);
			return 10;
		case 2:
			if (y < 4) {
				a = p ? de() : bc();
				if (y & 1) { r[A] = rd(a); wz = (uint16_t)(a + 1); }
				else { wr(a,r[A]); wz = (uint16_t)((r[A] << 8) | ((a + 1) & 0xFF)); }
				return 7;
			}
			a = imm16();
			wz = (uint16_t)(a + 1);
			if (y == 4) { wr16(a,hlx); return 16; }
			if (y == 5) { set_hlx(rd16(a)); return 16; }
			if (y == 6) { wr(a,r[A]); wz = (uint16_t)((r[A] << 8) | ((a + 1) & 0xFF)); }
			else r[A] = rd(a);
			return 13;
		case 3: {
			const uint16_t d = (y & 1) ? 0xFFFF : 1;
			if (p == 2) set_hlx((uint16_t)(hlx + d)); else if (p == 3) sp += d; else set_pair(p,(uint16_t)((p ? de() : bc()) + d));
			return 6;
		}
		case 4: case 5:
			if (y == 6) {
				a = address();
				wr(a,z == 4 ? inc(rd(a)) : dec(rd(a)));
				return 11 + extra;
			}
			put(y,z == 4 ? inc(get(y)) : dec(get(y)));
			return 4;
		case 6:
			if (y == 6) {
				a = address();
				wr(a,imm());
				return 10 + (index ? 5 : 0);
			}
			put(y,imm());
			return 7;
		default:
			switch (y) {
				case 4: daa(); break;
				case 5: r[A] = (uint8_t)~r[A]; flags((uint8_t)((r[F] & (SF | ZF | PF | CF)) | HF | NF | (r[A] & (XF | YF)))); break;
				default: {	/* RLCA RRCA RLA RRA. SCF and CCF are in step() */
					const uint8_t keep = r[F] & (SF | ZF | PF);
					r[A] = rotate(y,r[A]);
					flags((uint8_t)(keep | (r[A] & (XF | YF)) | (r[F] & CF)));
					break;
				}
			}
			return 4;
	}

	/* x == 3 */
	switch (z) {
		case 0:
			if (!cond(y)) return 5;
			pc = wz = pop();
			return 11;
		case 1:
			if (!(y & 1)) {
				a = pop();
				if (p == 2) set_hlx(a);
				else if (p == 3) { r[A] = (uint8_t)(a >> 8); r[F] = (uint8_t)a; }
				else set_pair(p,a);
				return 10;
			}
			if (p == 0) { pc = wz = pop(); return 10; }
			if (p == 1) {
				for (unsigned int n=0;n < 6;n++) { const uint8_t v = r[n]; r[n] = alt[n]; alt[n] = v; }
				return 4;
			}
			if (p == 2) { pc = hlx; return 4; }
			sp = hlx;
			return 6;
		case 2:
			a = wz = imm16();
			if (cond(y)) pc = a;
			return 10;
		case 3:
			switch (y) {
				case 0: pc = wz = imm16(); return 10;
				case 2: {
					const uint8_t n = imm();
					out((uint16_t)((r[A] << 8) | n),r[A]);
					wz = (uint16_t)((r[A] << 8) | ((n + 1) & 0xFF));
					return 11;
				}
				case 3:
					a = (uint16_t)((r[A] << 8) | imm());
					r[A] = in(a);
					wz = (uint16_t)(a + 1);
					return 11;
				case 4:
					a = rd16(sp);
					wr((uint16_t)(sp + 1),(uint8_t)(hlx >> 8));
					wr(sp,(uint8_t)hlx);
					wz = a;
					set_hlx(a);
					return 19;
				case 5: { const uint16_t v = de(); set_pair(1,hl()); set_pair(2,v); return 4; }	/* HL also after DD */
				case 6: iff1 = iff2 = false; return 4;
				default: iff1 = iff2 = ei = true; return 4;
			}
		case 4:
			a = wz = imm16();
			if (!cond(y)) return 10;
			push(pc);
			pc = a;
			return 17;
		case 5:
			if (!(y & 1)) {
				push(p == 2 ? hlx : p == 3 ? af() : p ? de() : bc());
				return 11;
			}
			a = wz = imm16();	/* CALL. The others are prefixes */
			push(pc);
			pc = a;
			return 17;
		case 6: alu(y,imm()); return 7;
		default:
			push(pc);
			pc = wz = (uint16_t)(y * 8);
			return 11;
	}
}

unsigned int Z80::cb(void) {
	const uint8_t op = m1();
	const unsigned int y = (op >> 3) & 7,z = op & 7,reg = z == 7 ? (unsigned int)A : z;
	const uint8_t v = z == 6 ? rd(hl()) : r[reg];
	uint8_t n;

	switch (op >> 6) {
		case 0: n = rotate(y,v); break;
		case 1: {
			const uint8_t b = v & (uint8_t)(1u << y);
			flags((uint8_t)((r[F] & CF) | HF | (b & SF) | (b ? 0 : ZF | PF) | ((z == 6 ? wz >> 8 : v) & (XF | YF))));
			return z == 6 ? 12 : 8;
		}
		case 2: n = v & (uint8_t)~(1u << y); break;
		default: n = v | (uint8_t)(1u << y); break;
	}
	if (z == 6) wr(hl(),n); else r[reg] = n;
	return z == 6 ? 15 : 8;
}

/* DD CB d op: always (IX+d). The result goes to a register too, if z is not 6 */
unsigned int Z80::cb_index(uint16_t index) {
	wz = (uint16_t)(index + (int8_t)imm());
	const uint8_t op = imm();
	const unsigned int y = (op >> 3) & 7,z = op & 7;
	const uint8_t v = rd(wz);
	uint8_t n;

	switch (op >> 6) {
		case 0: n = rotate(y,v); break;
		case 1: {
			const uint8_t b = v & (uint8_t)(1u << y);
			flags((uint8_t)((r[F] & CF) | HF | (b & SF) | (b ? 0 : ZF | PF) | ((wz >> 8) & (XF | YF))));
			return 16;
		}
		case 2: n = v & (uint8_t)~(1u << y); break;
		default: n = v | (uint8_t)(1u << y); break;
	}
	wr(wz,n);
	if (z != 6) r[z == 7 ? (unsigned int)A : z] = n;
	return 19;
}

unsigned int Z80::ed(void) {
	const uint8_t op = m1();
	const unsigned int y = (op >> 3) & 7,z = op & 7,p = y >> 1;
	uint16_t a;

	if ((op & 0xE4) == 0xA0) return block(op);
	if ((op >> 6) != 1) return 8;
	switch (z) {
		case 0: {
			const uint8_t v = in(bc());
			wz = (uint16_t)(bc() + 1);
			if (y != 6) r[y == 7 ? (unsigned int)A : y] = v;
			flags((uint8_t)((r[F] & CF) | szp(v)));
			return 12;
		}
		case 1:
			out(bc(),y == 6 ? 0 : r[y == 7 ? (unsigned int)A : y]);
			wz = (uint16_t)(bc() + 1);
			return 12;
		case 2:
			a = p == 3 ? sp : p == 2 ? hl() : p ? de() : bc();
			if (y & 1) adc16(a); else sbc16(a);
			return 15;
		case 3:
			a = imm16();
			wz = (uint16_t)(a + 1);
			if (!(y & 1)) wr16(a,p == 3 ? sp : p == 2 ? hl() : p ? de() : bc());
			else if (p == 3) sp = rd16(a);
			else set_pair(p,rd16(a));
			return 20;
		case 4: {
			const uint8_t v = r[A];
			r[A] = 0;
			alu(2,v);
			return 8;
		}
		case 5:
			iff1 = iff2;
			pc = wz = pop();
			return 14;
		case 6: {
			static const uint8_t mode[4] = { 0,0,1,2 };
			im = mode[y & 3];
			return 8;
		}
		default:
			switch (y) {
				case 0: i = r[A]; return 9;
				case 1: rr = r[A]; return 9;
				case 2: case 3:
					r[A] = y == 2 ? i : rr;
					flags((uint8_t)((r[F] & CF) | sz(r[A]) | (iff2 ? PF : 0)));
					ld_a_ir = true;
					return 9;
				case 4: case 5: {
					const uint8_t m = rd(hl());
					wz = (uint16_t)(hl() + 1);
					if (y == 4) { wr(hl(),(uint8_t)((r[A] << 4) | (m >> 4))); r[A] = (uint8_t)((r[A] & 0xF0) | (m & 15)); }
					else { wr(hl(),(uint8_t)((m << 4) | (r[A] & 15))); r[A] = (uint8_t)((r[A] & 0xF0) | (m >> 4)); }
					flags((uint8_t)((r[F] & CF) | szp(r[A])));
					return 18;
				}
				default: return 8;
			}
	}
}

/* LDI CPI INI OUTI, LDD..., LDIR..., LDDR... */
unsigned int Z80::block(uint8_t op) {
	const uint16_t d = (op & 8) ? 0xFFFF : 1;
	const bool repeat = (op & 16) != 0;
	uint8_t v,f;
	bool again;

	switch (op & 3) {
		case 0: {
			v = rd(hl());
			wr(de(),v);
			set_pair(2,(uint16_t)(hl() + d));
			set_pair(1,(uint16_t)(de() + d));
			set_pair(0,(uint16_t)(bc() - 1));
			const uint8_t n = (uint8_t)(v + r[A]);
			f = (uint8_t)((r[F] & (SF | ZF | CF)) | (bc() ? PF : 0) | (n & XF) | ((n << 4) & YF));
			again = repeat && bc() != 0;
			break;
		}
		case 1: {
			v = rd(hl());
			uint8_t n = (uint8_t)(r[A] - v);
			const uint8_t h = (r[A] ^ v ^ n) & HF;
			set_pair(2,(uint16_t)(hl() + d));
			set_pair(0,(uint16_t)(bc() - 1));
			wz += d;
			f = (uint8_t)((r[F] & CF) | NF | h | (n & SF) | (n ? 0 : ZF) | (bc() ? PF : 0));
			again = repeat && bc() != 0 && n != 0;
			if (h) n--;
			f |= (uint8_t)((n & XF) | ((n << 4) & YF));
			break;
		}
		default: {
			unsigned int k;
			if (op & 1) {
				v = rd(hl());
				r[B]--;
				wz = (uint16_t)(bc() + d);
				out(bc(),v);
				set_pair(2,(uint16_t)(hl() + d));
				k = v + r[L];
			}
			else {
				v = in(bc());
				wz = (uint16_t)(bc() + d);
				r[B]--;
				wr(hl(),v);
				set_pair(2,(uint16_t)(hl() + d));
				k = v + (uint8_t)(r[C] + d);
			}
			f = (uint8_t)(sz(r[B]) | ((v & 0x80) ? NF : 0) | (k > 255 ? HF | CF : 0) | (szp((uint8_t)((k & 7) ^ r[B])) & PF));
			again = repeat && r[B] != 0;
			if (again) {	/* flags while it repeats */
				if (f & CF) {
					const uint8_t b = (uint8_t)((f & NF) ? r[B] - 1 : r[B] + 1);
					f = (uint8_t)((f & ~(HF | PF)) | (((r[B] ^ b) & 0x10) ? HF : 0) | (szp((uint8_t)((k & 7) ^ r[B] ^ (b & 7))) & PF));
				}
				else f = (uint8_t)((f & ~PF) | (szp((uint8_t)((k & 7) ^ r[B] ^ (r[B] & 7))) & PF));
			}
			break;
		}
	}
	if (again) {
		pc -= 2;
		wz = (uint16_t)(pc + 1);
		f = (uint8_t)((f & ~(XF | YF)) | ((pc >> 8) & (XF | YF)));
		flags(f);
		return 21;
	}
	flags(f);
	return 16;
}
