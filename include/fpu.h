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

#ifndef DOSBOX_FPU_H
#define DOSBOX_FPU_H

#include "fpu_state.h"

void FPU_ESC0_Normal(Bitu rm);
void FPU_ESC0_EA(Bitu rm,PhysPt addr);
void FPU_ESC1_Normal(Bitu rm);
void FPU_ESC1_EA(Bitu rm,PhysPt addr, bool op16);
void FPU_ESC2_Normal(Bitu rm);
void FPU_ESC2_EA(Bitu rm,PhysPt addr);
void FPU_ESC3_Normal(Bitu rm);
void FPU_ESC3_EA(Bitu rm,PhysPt addr);
void FPU_ESC4_Normal(Bitu rm);
void FPU_ESC4_EA(Bitu rm,PhysPt addr);
void FPU_ESC5_Normal(Bitu rm);
void FPU_ESC5_EA(Bitu rm,PhysPt addr, bool op16);
void FPU_ESC6_Normal(Bitu rm);
void FPU_ESC6_EA(Bitu rm,PhysPt addr);
void FPU_ESC7_Normal(Bitu rm);
void FPU_ESC7_EA(Bitu rm,PhysPt addr);

/* FPU instructions the Pentium Pro introduced: FCMOVcc (DA/DB C0-DF), FUCOMI/FCOMI (DB E8-F7) and
 * FUCOMIP/FCOMIP (DF E8-F7). They raise #UD on earlier CPUs (checked on a real Pentium MMX).
 * esc is the low 3 bits of the D8-DF opcode, rm the ModR/M byte. */
static inline bool FPU_IsP6Instruction(const unsigned int esc,const unsigned int rm) {
	if (rm < 0xC0) return false;
	switch (esc) {
		case 2: return rm < 0xE0;
		case 3: return rm < 0xE0 || (rm >= 0xE8 && rm < 0xF8);
		case 7: return rm >= 0xE8 && rm < 0xF8;
		default: return false;
	}
}

int8_t  SaturateWordSToByteS(int16_t value);
int16_t SaturateDwordSToWordS(int32_t value);
uint8_t  SaturateWordSToByteU(int16_t value);
uint16_t SaturateDwordSToWordU(int32_t value);

void   setFPUTagEmpty();

// TOP = macro for use in C/C++ for top of FPU stack
// FPUSW = macro for the entire FPU status word for use in dynamic core
// NTS: DOSBox-X until 2023/03/11 and all other forks have dynamic core code that generates memory loads
//      from (&TOP). That code is flawed because while you think you are loading the top of the stack,
//      what you are actually doing is taking the address of a bitfield (which doesn't do what you think
//      it does!) and generating code to read that address. Code that you think is using the FPU top of
//      stack is in reality using the entire FPU status word as top of stack!
//
//      This issue has since been resolved by adding a right shift instruction after the load. To make
//      what is actually happening clearer for development going forward, all dynamic core code has been
//      changed to use &FPUSW instead of &TOP.
//
//      FPUSW is a macro that resolves to the "reg" union field which is a plain 16-bit unsigned integer
//      containing all FPU status word bits.
#define TOP fpu.sw.top
#define FPUSW fpu.sw.reg
#define STV(i) FPU_StackIndex(i)


void FPU_FABS();
void FPU_F2XM1();
void FPU_FADD(int op1, int op2);
void FPU_FADD_EA(int op1);
void FPU_FBLD(PhysPt addr);
void FPU_FBST(PhysPt addr);
void FPU_FCHS();
void FPU_FCLEX();
void FPU_FCMOV_B(Bitu dst, Bitu src);
void FPU_FCMOV_BE(Bitu dst, Bitu src);
void FPU_FCMOV_E(Bitu dst, Bitu src);
void FPU_FCMOV_NB(Bitu dst, Bitu src);
void FPU_FCMOV_NBE(Bitu dst, Bitu src);
void FPU_FCMOV_NE(Bitu dst, Bitu src);
void FPU_FCMOV_NU(Bitu dst, Bitu src);
void FPU_FCMOV_U(Bitu dst, Bitu src);
void FPU_FCOM(int op1, int op2);
void FPU_FCOM_EA(int op1);
void FPU_FCOMI(int op1, int op2);
void FPU_FCOS();
void FPU_FDIV(int op1, int op2);
void FPU_FDIV_EA(int op1);
void FPU_FDIVR(int op1, int op2);
void FPU_FDIVR_EA(int op1);
void FPU_FFREE(int st);
void FPU_FINIT();
void FPU_FLD(int src);
void FPU_FLD_F32(PhysPt addr);
void FPU_FLD_F32_EA(PhysPt addr);
/* the loads of a 16/32-bit memory operand with the value already read (the dynamic core's
 * inline read): the same as the PhysPt forms */
void FPU_FLD_F32_V(uint32_t raw);
void FPU_FLD_F32_EA_V(uint32_t raw);
void FPU_FLD_I16_V(uint32_t raw);
void FPU_FLD_I16_EA_V(uint32_t raw);
void FPU_FLD_I32_V(uint32_t raw);
void FPU_FLD_I32_EA_V(uint32_t raw);
void FPU_FLD_F64(PhysPt addr);
void FPU_FLD_F64_EA(PhysPt addr);
void FPU_FLD_F80(PhysPt addr);
void FPU_FLD_I16(PhysPt addr);
void FPU_FLD_I16_EA(PhysPt addr);
void FPU_FLD_I32(PhysPt addr);
void FPU_FLD_I32_EA(PhysPt addr);
void FPU_FLD_I64(PhysPt addr);
void FPU_FLD_I64_EA(PhysPt addr);
void FPU_FLD1();
void FPU_FLDCW(PhysPt addr);
void FPU_FLDENV(PhysPt addr, bool op16);
/* the last instruction and operand pointers (FIP, FCS, FDP, FDS, FOP), addr is the start of the environment */
void FPU_ClearPointers();
// "fpu precision" of dosbox.conf: only for hosts whose FPU has no 80-bit numbers
void FPU_SetPrecision(const char* setting);
// register reg (not relative to TOP) as an 80-bit number
void FPU_GetRegister80(int reg, FPU_Reg_80& value);
void FPU_StorePointers(PhysPt addr, bool op16);
void FPU_LoadPointers(PhysPt addr, bool op16);
void FPU_FLDL2E();
void FPU_FLDL2T();
void FPU_FLDLG2();
void FPU_FLDLN2();
void FPU_FLDPI();
void FPU_FLDZ();
void FPU_FMUL(int op1, int op2);
void FPU_FMUL_EA(int op1);
void FPU_FNOP();
void FPU_FPATAN();
void FPU_FPOP();
void FPU_FPTAN();
void FPU_FPREM();
void FPU_FPREM1();
void FPU_FRNDINT();
void FPU_FRSTOR(PhysPt addr, bool op16);
void FPU_FSAVE(PhysPt addr, bool op16);
void FPU_FSCALE();
void FPU_FSIN();
void FPU_FSINCOS();
void FPU_FSQRT();
void FPU_FST(int src, int dst);
void FPU_FSTENV(PhysPt addr, bool op16);
void FPU_FST_F32(PhysPt addr);
void FPU_FST_F64(PhysPt addr);
void FPU_FST_F80(PhysPt addr);
void FPU_FST_I16(PhysPt addr);
void FPU_FISTTP_I16(PhysPt addr);
void FPU_FST_I32(PhysPt addr);
void FPU_FISTTP_I32(PhysPt addr);
void FPU_FST_I64(PhysPt addr);
void FPU_FISTTP_I64(PhysPt addr);
void FPU_FSUB(int op1, int op2);
void FPU_FSUB_EA(int op1);
void FPU_FSUBR(int op1, int op2);
void FPU_FSUBR_EA(int op1);
void FPU_FTST();
void FPU_FUCOM(int op1, int op2);
void FPU_FUCOMI(int op1, int op2);
void FPU_FXAM();
void FPU_FXCH(int op1, int op2);
void FPU_FXTRACT();
void FPU_FYL2X();
void FPU_FYL2XP1();

static INLINE void FPU_SetTag(uint16_t tags){
	for (auto i=0; i<8; i++)
    {
        auto tag = static_cast<FPUTag>(tags & 0x3);
        fpu.regvalid[i] = (tag != FPUTag::Empty);
        tags >>= 2;
    }
}

void FPU_LOG_WARN(Bitu tree, bool ea, Bitu group, Bitu sub);

// True if the x87 state has an unmasked exception that must be delivered as
// #MF on processors configured with CR0.NE.
bool FPU_NumericExceptionPending();
bool FPU_UnmaskedExceptionPending();
bool FPU_IRQWaiting();		/* without CR0.NE, before an instruction that waits: IRQ 13 is raised for an exception and can be delivered now */
void FPU_RaiseIRQ();		/* the exception that is pending raises IRQ 13 (again) */

/* The last x87 instruction and its memory operand, as the CPU cores record them for every x87
 * instruction except the control ones (FPU_UpdatesPointers()). That must be cheap, so this only holds
 * what the core has at hand; FPU_ResolvePointers() turns it into fpu.fip, fcs, fdp, fds and fop when
 * something reads those (FNSTENV, FNSAVE, FXSAVE, save states).
 *
 * The dynamic cores store ea for each memory operand, and the other fields, which do not change within
 * a block or matter only for its last x87 instruction, once per block (and segment): insn on the way
 * out of the block and before an instruction that reads it. */
struct FPU_LastInstruction {
	uint32_t insn = 0;          // FPU_LAST_*, 0: nothing recorded since the last FPU_ResolvePointers()
	uint32_t pad = 0;           // gen_save_host_direct() of core=dynamic_x86 writes 8 bytes on x86-64
	uint32_t eip = 0;           // EIP of the instruction, minus the offset in insn
	uint32_t cs = 0;            // selector
	uint32_t ea = 0;            // linear address of the last memory operand
	uint32_t ds_base = 0;       // base of its segment
	uint32_t ds = 0xffffffffu;  // selector of its segment, FPU_LAST_NO_OPERAND: none recorded
};
extern FPU_LastInstruction fpu_last;

enum : uint32_t {
	FPU_LAST_FOP          = 0x07ffu,   // the opcode: low 3 bits of the ESC byte, ModR/M byte
	FPU_LAST_BIG          = 0x0800u,   // 32-bit code segment
	FPU_LAST_VALID        = 0x8000u,
	FPU_LAST_OFFSET_SHIFT = 16u,       // offset of the instruction from FPU_LastInstruction::eip
	FPU_LAST_NO_OPERAND   = 0xffffffffu
};

void FPU_ResolvePointers();

/* false for the instructions that leave the instruction and operand pointers alone: FLDENV, FLDCW,
 * FNSTENV, FNSTCW, FRSTOR, FNSAVE, FNSTSW, FNCLEX, FNINIT, FNENI, FNDISI, FNSETPM */
static INLINE bool FPU_UpdatesPointers(const Bitu escape, const Bitu rm)
{
	if (rm < 0xc0) {
		const Bitu reg = (rm >> 3u) & 7u;
		if (escape == 1) return reg < 4;
		if (escape == 5) return reg != 4 && reg != 6 && reg != 7;
		return true;
	}
	if (escape == 3) return (rm & 0xf8u) != 0xe0u;
	if (escape == 7) return rm != 0xe0u;
	return true;
}

/* false for the instructions that do not wait for an exception that is pending: FNSTENV, FNSTCW, FNSAVE,
 * FNSTSW, FNCLEX, FNINIT, FNENI, FNDISI, FNSETPM. The others raise it (#MF, with CR0.NE) before they do anything */
static INLINE bool FPU_Waits(const Bitu escape, const Bitu rm)
{
	if (rm < 0xc0) return !((escape == 1 || escape == 5) && (rm & 0x30u) == 0x30u);
	if (escape == 3) return (rm & 0xf8u) != 0xe0u;
	return !(escape == 7 && rm == 0xe0u);
}

/* FLDENV, FNSTENV, FRSTOR, FNSAVE and FNINIT: read or replace the pointers */
static INLINE bool FPU_AccessesPointers(const Bitu escape, const Bitu rm)
{
	if (rm < 0xc0) return (escape == 1 || escape == 5) && (rm & 0x28u) == 0x20u;
	return escape == 3 && rm == 0xe3u;
}

/* for the interpreting cores, after the instruction */
static INLINE void FPU_RecordInstruction(const Bitu escape, const Bitu rm)
{
	fpu_last.insn = FPU_LAST_VALID | (cpu.code.big ? FPU_LAST_BIG : 0u) |
	                static_cast<uint32_t>((escape << 8u) | rm);
	fpu_last.eip = reg_eip;
	fpu_last.cs  = SegValue(cs);
}

static INLINE void FPU_RecordOperand(const SegNames seg, const PhysPt ea)
{
	fpu_last.ea      = ea;
	fpu_last.ds_base = SegPhys(seg);
	fpu_last.ds      = SegValue(seg);
}

/* FPU exception flags */
enum {
    FPU_EX_INVALID = 0x0001,    // IE
    FPU_EX_DENORMAL = 0x0002,   // DE
    FPU_EX_ZERODIVIDE = 0x0004, // ZE
    FPU_EX_OVERFLOW = 0x0008,   // OE
    FPU_EX_UNDERFLOW = 0x0010,  // UE
    FPU_EX_PRECISION = 0x0020,  // PE
    FPU_EX_STACKFAULT = 0x0040  // SF 
};

static INLINE void FPU_SetException(uint16_t ex) {
    FPUSW |= ex;
}

/* Memory operand of an FPU escape (code 0-7 = D8-DF, reg = ModR/M bits 3-5, ModR/M below C0h):
 * its size in bytes, 0 for the undefined forms (ESC 1 /1, ESC 3 /4 /6, ESC 5 /5) and for FISTTP
 * when the CPU has none (fisttp false); write is set for a store. FLDENV/FSTENV are 14 or 28 bytes,
 * FRSTOR/FSAVE 94 or 108, by the operand size (op16). For the segment limit check of the cores. */
static INLINE uint32_t FPU_EAOperandSize(const unsigned int code,const unsigned int reg,const bool op16,const bool fisttp,bool &write) {
    /* size, 0x80 for a store; 0x7E/0xFE: environment, 0x7C/0xFC: FSAVE area */
    static const uint8_t fpu_ea_size[8][8] = {
        { 4, 4, 4, 4, 4, 4, 4, 4 },                         /* D8 m32real */
        { 4, 0, 0x84, 0x84, 0x7E, 2, 0xFE, 0x82 },          /* D9 FLD/FST/FSTP m32, FLDENV, FLDCW, FNSTENV, FNSTCW */
        { 4, 4, 4, 4, 4, 4, 4, 4 },                         /* DA m32int */
        { 4, 0x84, 0x84, 0x84, 0, 10, 0, 0x8A },            /* DB FILD/FISTTP/FIST/FISTP m32, FLD/FSTP m80 */
        { 8, 8, 8, 8, 8, 8, 8, 8 },                         /* DC m64real */
        { 8, 0x88, 0x88, 0x88, 0x7C, 0, 0xFC, 0x82 },       /* DD FLD/FISTTP/FST/FSTP m64, FRSTOR, FNSAVE, FNSTSW */
        { 2, 2, 2, 2, 2, 2, 2, 2 },                         /* DE m16int */
        { 2, 0x82, 0x82, 0x82, 10, 8, 0x8A, 0x88 },         /* DF FILD/FISTTP/FIST/FISTP m16, FBLD, FILD m64, FBSTP, FISTP m64 */
    };
    const uint8_t v = fpu_ea_size[code & 7u][reg & 7u];
    write = (v & 0x80u) != 0;
    if ((reg & 7u) == 1u && (code & 1u) && code != 1u && !fisttp) return 0;
    switch (v & 0x7Fu) {
        case 0x7E: return op16 ? 14u : 28u;
        case 0x7C: return op16 ? 94u : 108u;
        default:   return v & 0x7Fu;
    }
}

#endif
