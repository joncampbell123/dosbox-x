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

#ifndef STACK_POP_CHECK_286
#define STACK_POP_CHECK_286(n)	((void)0)
#endif

/* Magic limit value that disables segment limit checks */
/* 4GB - 1. There is none for the 286: a real one raises the exception for a word at offset FFFFh
 * (a 286 segment never has a limit of 4GB - 1). */
#define EANoSegmentLimitMagic 0xFFFFFFFFul

#define GetEAa												\
	PhysPt eaa=EALookupTable[rm]();									\
	(void)eaa

#define GetEAa8086												\
	PhysPt eaa=EATable8086[rm]();									\
	(void)eaa

/* Address of the second word of a memory operand of two words (far pointers, BOUND), eaa is the first.
 * Up to the 286 the offset wraps from FFFEh to 0 (checked on a real 8086 and 286). */
#if CPU_CORE == CPU_ARCHTYPE_8086
static INLINE PhysPt EASecondWord(const PhysPt eaa) {
	last_ea86_offset+=2;		/* LoadMw checks it for a word at FFFFh */
	return last_ea86_offset < 2 ? (PhysPt)(eaa+2u-0x10000u) : (PhysPt)(eaa+2u);
}
#elif CPU_CORE == CPU_ARCHTYPE_286
static INLINE PhysPt EASecondWord(const PhysPt eaa) {
	return (core.ea_seg != CORE_EA_NONE && (uint32_t)(eaa-SegPhys((SegNames)core.ea_seg)) >= 0xfffeu) ? (PhysPt)(eaa+2u-0x10000u) : (PhysPt)(eaa+2u);
}
#else
#define EASecondWord(eaa) ((eaa)+2u)
#endif

#define GetEAaNDEF											\
	PhysPt eaa;											\
	(void)eaa

#define GetEAaN												\
	eaa=EALookupTable[rm]();

#define GetEAaN8086												\
	eaa=EATable8086[rm]();

#define GetRMEAa											\
	GetRM;													\
	GetEAa;											


#define RMEbGb(inst)														\
	{																		\
		GetRMrb;															\
		if (rm >= 0xc0 ) {GetEArb;inst(*earb,*rmrb,LoadRb,SaveRb);}			\
		else {GetEAa;inst(eaa,*rmrb,LoadMb,SaveMb);}						\
	}

#define RMGbEb(inst)														\
	{																		\
		GetRMrb;															\
		if (rm >= 0xc0 ) {GetEArb;inst(*rmrb,*earb,LoadRb,SaveRb);}			\
		else {GetEAa;inst(*rmrb,LoadMb(eaa),LoadRb,SaveRb);}				\
	}

#define RMEb(inst)															\
	{																		\
		if (rm >= 0xc0 ) {GetEArb;inst(*earb,LoadRb,SaveRb);}				\
		else {GetEAa;inst(eaa,LoadMb,SaveMb);}								\
	}

#define RMEwGw(inst)														\
	{																		\
		GetRMrw;															\
		if (rm >= 0xc0 ) {GetEArw;inst(*earw,*rmrw,LoadRw,SaveRw);}			\
		else {GetEAa;inst(eaa,*rmrw,LoadMw,SaveMw);}						\
	}

#define RMEwGwOp3(inst,op3)													\
	{																		\
		GetRMrw;															\
		if (rm >= 0xc0 ) {GetEArw;inst(*earw,*rmrw,op3,LoadRw,SaveRw);}		\
		else {GetEAa;inst(eaa,*rmrw,op3,LoadMw,SaveMw);}					\
	}

#define RMGwEw(inst)														\
	{																		\
		GetRMrw;															\
		if (rm >= 0xc0 ) {GetEArw;inst(*rmrw,*earw,LoadRw,SaveRw);}			\
		else {GetEAa;inst(*rmrw,LoadMw(eaa),LoadRw,SaveRw);}				\
	}																

#define RMGwEwOp3(inst,op3)													\
	{																		\
		GetRMrw;															\
		if (rm >= 0xc0 ) {GetEArw;inst(*rmrw,*earw,op3,LoadRw,SaveRw);}		\
		else {GetEAa;inst(*rmrw,LoadMw(eaa),op3,LoadRw,SaveRw);}			\
	}																

#define RMEw(inst)															\
	{																		\
		if (rm >= 0xc0 ) {GetEArw;inst(*earw,LoadRw,SaveRw);}				\
		else {GetEAa;inst(eaa,LoadMw,SaveMw);}								\
	}

#define RMEdGd(inst)														\
	{																		\
		GetRMrd;															\
		if (rm >= 0xc0 ) {GetEArd;inst(*eard,*rmrd,LoadRd,SaveRd);}			\
		else {GetEAa;inst(eaa,*rmrd,LoadMd,SaveMd);}						\
	}

#define RMEdGdOp3(inst,op3)													\
	{																		\
		GetRMrd;															\
		if (rm >= 0xc0 ) {GetEArd;inst(*eard,*rmrd,op3,LoadRd,SaveRd);}		\
		else {GetEAa;inst(eaa,*rmrd,op3,LoadMd,SaveMd);}					\
	}


#define RMGdEd(inst)														\
	{																		\
		GetRMrd;															\
		if (rm >= 0xc0 ) {GetEArd;inst(*rmrd,*eard,LoadRd,SaveRd);}			\
		else {GetEAa;inst(*rmrd,LoadMd(eaa),LoadRd,SaveRd);}				\
	}																

#define RMGdEdOp3(inst,op3)													\
	{																		\
		GetRMrd;															\
		if (rm >= 0xc0 ) {GetEArd;inst(*rmrd,*eard,op3,LoadRd,SaveRd);}		\
		else {GetEAa;inst(*rmrd,LoadMd(eaa),op3,LoadRd,SaveRd);}			\
	}																




#define RMEw(inst)															\
	{																		\
		if (rm >= 0xc0 ) {GetEArw;inst(*earw,LoadRw,SaveRw);}				\
		else {GetEAa;inst(eaa,LoadMw,SaveMw);}								\
	}

#define RMEd(inst)															\
	{																		\
		if (rm >= 0xc0 ) {GetEArd;inst(*eard,LoadRd,SaveRd);}				\
		else {GetEAa;inst(eaa,LoadMd,SaveMd);}								\
	}

#define ALIb(inst)															\
	{ inst(reg_al,Fetchb(),LoadRb,SaveRb)}

#define AXIw(inst)															\
	{ inst(reg_ax,Fetchw(),LoadRw,SaveRw);}

#define EAXId(inst)															\
	{ inst(reg_eax,Fetchd(),LoadRd,SaveRd);}


/* the segment limit check of FPU memory operands, in the cores with limit checks (seglimit.h) */
#ifdef CORE_FPU_EA_LIMIT_CHECK
#define FPU_EA_LIMIT(code,rm,eaa,op16) Core_FPUEALimitCheck(code,rm,eaa,op16)
#define FPU_EA_SEG(rm,next) ((SegNames)core.ea_seg)
#else
#define FPU_EA_LIMIT(code,rm,eaa,op16)
static INLINE uint8_t Core_FPUPeekCode(const PhysPt pt) { return mem_readb(pt); }
static INLINE uint8_t Core_FPUPeekCode(const HostPt pt) { return host_readb(pt); }
/* the segment of an FPU memory operand, in the cores that do not keep it: next is the address (guest
 * or host, as in core.cseip) of the byte after the ModR/M byte. A segment prefix sets the bases of
 * both default segments to its own. */
template <typename T> static INLINE SegNames Core_FPUEASeg(const uint8_t rm,const T next) {
	if (core.base_val_ds != ds) return core.base_val_ds;
	if (BaseSS != SegBase(ss)) return ds;
	const unsigned int mod=rm>>6u,base=rm&7u;
#if CPU_CORE >= CPU_ARCHTYPE_386
	if (TEST_PREFIX_ADDR) {
		if (base != 4) return (base == 5 && mod != 0) ? ss : ds;
		const unsigned int sib_base=Core_FPUPeekCode(next)&7u;
		return (sib_base == 4 || (sib_base == 5 && mod != 0)) ? ss : ds;
	}
#endif
	(void)next;
	return (base == 2 || base == 3 || (base == 6 && mod != 0)) ? ss : ds;
}
#define FPU_EA_SEG(rm,next) Core_FPUEASeg(rm,next)
#endif

#define FPU_ESC_RECORD(code,rm) if (FPU_UpdatesPointers(code,rm)) FPU_RecordInstruction(code,rm)
#define FPU_ESC_RECORD_EA(code,rm,eaa,next) \
	if (FPU_UpdatesPointers(code,rm)) { FPU_RecordInstruction(code,rm); FPU_RecordOperand(FPU_EA_SEG(rm,next),eaa); }

#define FPU_ESC(code) {														\
	uint8_t rm=Fetchb();														\
	if (rm >= 0xc0) {															\
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PPROSLOW && FPU_IsP6Instruction(code,rm)) goto illegal_opcode; \
		FPU_ESC ## code ## _Normal(rm);										\
		FPU_ESC_RECORD(code,rm);												\
		if (FPU_NumericExceptionPending()) EXCEPTION(EXCEPTION_MF);			\
	} else {																\
		const auto next=core.cseip;(void)next;								\
		GetEAa;FPU_EA_LIMIT(code,rm,eaa,true);FPU_ESC ## code ## _EA(rm,eaa);								\
		FPU_ESC_RECORD_EA(code,rm,eaa,next);									\
		if (FPU_NumericExceptionPending()) EXCEPTION(EXCEPTION_MF);			\
	}																		\
}

#define FPU_ESC_SIZE(code, op16) {														\
	uint8_t rm=Fetchb();														\
	if (rm >= 0xc0) {															\
		FPU_ESC ## code ## _Normal(rm);										\
		FPU_ESC_RECORD(code,rm);												\
		if (FPU_NumericExceptionPending()) EXCEPTION(EXCEPTION_MF);			\
	} else {																\
		const auto next=core.cseip;(void)next;								\
		GetEAa;FPU_EA_LIMIT(code,rm,eaa,op16);FPU_ESC ## code ## _EA(rm,eaa,op16);								\
		FPU_ESC_RECORD_EA(code,rm,eaa,next);									\
		if (FPU_NumericExceptionPending()) EXCEPTION(EXCEPTION_MF);			\
	}																		\
}

#define CASE_W(_WHICH)							\
	case (OPCODE_NONE+_WHICH):

#if CPU_CORE >= CPU_ARCHTYPE_386
# define CASE_D(_WHICH)							\
	case (OPCODE_SIZE+_WHICH):
#else
# define CASE_D(_WHICH)
#endif

#define CASE_B(_WHICH)							\
	CASE_W(_WHICH)								\
	CASE_D(_WHICH)

#define CASE_0F_W(_WHICH)						\
	case ((OPCODE_0F|OPCODE_NONE)+_WHICH):

#if CPU_CORE >= CPU_ARCHTYPE_386
# define CASE_0F_D(_WHICH)						\
	case ((OPCODE_0F|OPCODE_SIZE)+_WHICH):
#else
# define CASE_0F_D(_WHICH)
#endif

#define CASE_0F_B(_WHICH)						\
	CASE_0F_W(_WHICH)							\
	CASE_0F_D(_WHICH)

#define FixEA16 do {							\
		switch (rm & 7) {						\
			case 6:	if (rm < 0x40) break;		\
			case 2:								\
			case 3:								\
				BaseDS=BaseSS;					\
		}										\
		eaa=BaseDS+(uint16_t)(eaa-BaseDS);        \
	} while(0)
