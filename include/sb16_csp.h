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

/* SGS-Thomson ST18932 DSP core of the Sound Blaster 16 ASP/CSP.
 *
 * Instruction semantics follow the ST18930/31 data sheet plus what Creative's CSP programs need; the reference
 * model and the evidence for each choice are in src/tools/csp/st18sim.py and TODO.md ("Sound Blaster 16
 * ASP/CSP"). This file has no DOSBox-X dependencies so that src/tools/csp/st18run.cpp can test it against the
 * Python model instruction by instruction.
 *
 * All machine state is in ST18932_State, plain data, so a save state can store it as it is. */

#ifndef DOSBOX_SB16_CSP_H
#define DOSBOX_SB16_CSP_H

#include <stdint.h>

/* ERAM addresses 800h-FFFh and the external branch conditions belong to the card */
class ST18932_Bus {
public:
	virtual ~ST18932_Bus() {}
	virtual uint16_t ReadIO(uint16_t addr) = 0;
	virtual void WriteIO(uint16_t addr,uint16_t val) = 0;
	virtual bool ExtCond(unsigned int code) = 0;	/* condition field: 1-4 BE6/BE4/BE5/BE3, 0Ch-0Fh BS0/BS1/BS2/RDYOIN */
};

enum {
	ST18_X0=0,ST18_X1,ST18_Y0,ST18_Y1,ST18_E0,ST18_E1,ST18_C0,ST18_C1,ST18_PTRS
};

enum {
	ST18_F_SR=0,ST18_F_SI,ST18_F_CR,ST18_F_CI,ST18_F_Z,ST18_F_OVF,ST18_F_MOVF,ST18_FLAGS
};

struct ST18932_State {
	uint32_t prog[512];		/* program RAM, 32-bit words */
	uint16_t X[256],Y[256],E[512];	/* data RAM (XRAM, YRAM, ERAM below 800h) */
	uint32_t A,B,D;			/* accumulators and ALU result register, 32-bit */
	uint32_t P;			/* multiplier output */
	uint32_t P_next;		/* product in the pipeline, moves to P on the next instruction */
	uint16_t T,M,N;
	uint8_t N_imm;			/* N came from an OPIM immediate: multiplied unsigned */
	uint32_t F[4];			/* FIFO, F[0] oldest */
	uint8_t F_count;
	uint16_t ptr[ST18_PTRS];
	uint8_t flags[ST18_FLAGS];
	uint16_t stack[16];		/* the core has 2 levels; deeper nesting keeps the newest entries */
	uint8_t stack_count;
	uint8_t loop_active;
	uint16_t loop_start,loop_len,loop_rep;
	uint8_t sat;			/* INI SAT */
	uint8_t mode;			/* INI MODE: 1 = REAL */
	uint8_t S;			/* shift count register */
	uint32_t creg[16];		/* RINI control registers */
	uint8_t circ_x,circ_y;		/* circular addressing on, X0 (Y0) wraps between x_lo (y_lo) and X1 (Y1) */
	uint16_t circ_x_lo,circ_y_lo;
	uint16_t x_lo,y_lo;		/* last INI X0 / Y0 value */
	uint16_t pc;
	uint32_t unknown;		/* count of opcodes and operands the model does not know */
	uint64_t cycles;
};

/* Executes on a state kept elsewhere (the SB16 keeps it in its save-state data); cheap to construct */
class ST18932 {
public:
	ST18932_State &s;
	ST18932_Bus *bus;

	ST18932(ST18932_State &st,ST18932_Bus *b) : s(st), bus(b) {}
	void Reset(void);			/* clears registers and data RAM, keeps the program */
	void Restart(void);			/* registers only: PC 0, stack, loop, FIFO, flags; data RAM and program stay */
	void Step(void);			/* one instruction */
	void Interrupt(unsigned int vector);	/* push the PC, continue at the vector */
	bool AtIdle(void) const;		/* at a branch to itself with nothing on the stack (the programs' idle loop) */
private:
	uint16_t Read(char space,uint16_t addr);
	void Write(char space,uint16_t addr,uint16_t val);
	bool Alu(unsigned int code,uint32_t l,uint32_t r,uint32_t &res);
	bool Cond(unsigned int code);
	bool Taken(uint32_t w);
	void Store(uint32_t res,unsigned int dst);
	uint32_t FifoPop(void);
	uint16_t Ccr(void) const;
	uint16_t ZBus(unsigned int sel);
	void Push(uint16_t v);
	uint16_t Pop(void);
	uint16_t LSource(unsigned int code,int &ptr);
	void PostMod(int p,unsigned int code);
	void PostMods(uint32_t w,unsigned int used,bool full);
	void SetShift(uint16_t val);
	void OpIn(uint32_t w);
	void OpDi(uint32_t w);
	void OpIm(uint32_t w);
	void OpShift(uint32_t w);
	void OpSvr(uint32_t w);
	void OpSvr2(uint32_t w);
	void OpRini(uint32_t w);
	void OpBri(uint32_t w);
	void OpBrc(uint32_t w);
	void OpIni(uint32_t w);
};

#endif
