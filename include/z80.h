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

#ifndef DOSBOX_Z80_H
#define DOSBOX_Z80_H

/* Zilog Z80 (also NEC uPD780, uPD70008), with everything that programs can see: the undocumented instructions, flag bits
 * 3 and 5, the internal register WZ, and the time in T states. No bus cycles: an instruction is one step.
 *
 * It does not need DOSBox-X: memory and I/O are the virtual functions. core_z80.cpp has the instructions, and
 * src/tools/z80test the tests. */

#include <stdint.h>

class Z80 {
public:
	enum : uint8_t { CF = 0x01, NF = 0x02, PF = 0x04, XF = 0x08, HF = 0x10, YF = 0x20, ZF = 0x40, SF = 0x80 };
	enum { B = 0, C, D, E, H, L, F, A };		/* as in the instructions, where 6 is (HL) */

	uint8_t r[8] = { 0,0,0,0,0,0,0xFF,0xFF };
	uint8_t alt[8] = {};				/* BC' DE' HL' AF' */
	uint16_t ix = 0xFFFF,iy = 0xFFFF,sp = 0xFFFF,pc = 0,wz = 0;
	uint8_t i = 0,rr = 0,im = 0;
	bool iff1 = false,iff2 = false,halted = false;
	bool ei = false;				/* the last instruction was EI: no interrupt before the next one is done */
	bool ld_a_ir = false;				/* the last one was LD A,I or LD A,R */
	uint8_t q = 0;					/* the flags, if the last instruction set them, for SCF and CCF */

	uint16_t bc(void) const { return (uint16_t)((r[B] << 8) | r[C]); }
	uint16_t de(void) const { return (uint16_t)((r[D] << 8) | r[E]); }
	uint16_t hl(void) const { return (uint16_t)((r[H] << 8) | r[L]); }
	uint16_t af(void) const { return (uint16_t)((r[A] << 8) | r[F]); }

	virtual ~Z80() {}
	void reset(void);
	unsigned int step(void);			/* one instruction, returns its T states */
	unsigned int irq(void);				/* asks for an interrupt. 0: it was not accepted */
	unsigned int nmi(void);

protected:
	virtual uint8_t rd(uint16_t a) = 0;
	virtual void wr(uint16_t a,uint8_t v) = 0;
	virtual uint8_t fetch(uint16_t a) { return rd(a); }	/* opcodes */
	virtual uint8_t in(uint16_t port) = 0;
	virtual void out(uint16_t port,uint8_t v) = 0;
	virtual uint8_t acknowledge(void) { return 0xFF; }	/* what is on the bus for the interrupt */

private:
	uint8_t m1(void) { rr = (uint8_t)((rr & 0x80) | ((rr + 1) & 0x7F)); return fetch(pc++); }
	uint8_t imm(void) { return rd(pc++); }
	uint16_t imm16(void) { const uint8_t l = imm(); return (uint16_t)(l | (imm() << 8)); }
	uint16_t rd16(uint16_t a) { const uint8_t l = rd(a); return (uint16_t)(l | (rd((uint16_t)(a + 1)) << 8)); }
	void wr16(uint16_t a,uint16_t v) { wr(a,(uint8_t)v); wr((uint16_t)(a + 1),(uint8_t)(v >> 8)); }
	void push(uint16_t v) { wr(--sp,(uint8_t)(v >> 8)); wr(--sp,(uint8_t)v); }
	uint16_t pop(void) { const uint16_t v = rd16(sp); sp += 2; return v; }
	void set_pair(unsigned int p,uint16_t v) { r[p * 2] = (uint8_t)(v >> 8); r[p * 2 + 1] = (uint8_t)v; }
	void flags(uint8_t f) { r[F] = q = f; }
	bool cond(unsigned int c) const;

	void alu(unsigned int op,uint8_t v);
	uint8_t inc(uint8_t v);
	uint8_t dec(uint8_t v);
	uint8_t rotate(unsigned int op,uint8_t v);
	uint16_t add16(uint16_t a,uint16_t b);
	void adc16(uint16_t b);
	void sbc16(uint16_t b);
	void daa(void);
	unsigned int main(uint8_t op,uint16_t *index);
	unsigned int cb(void);
	unsigned int cb_index(uint16_t index);
	unsigned int ed(void);
	unsigned int block(uint8_t op);
};

#endif
