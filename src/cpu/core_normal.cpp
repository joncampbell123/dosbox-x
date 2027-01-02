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

#include "cpu.h"
#include "logging.h"
#include "lazyflags.h"
#include "callback.h"
#include "pic.h"
#include "fpu.h"
#include "paging.h"
#include "mmx.h"

extern bool do_lds_wraparound;

bool CPU_RDMSR();
bool CPU_WRMSR();
extern bool enable_msr;
extern bool enable_syscall;
bool CPU_SYSENTER();
bool CPU_SYSEXIT();

#define PRE_EXCEPTION { }

#define CPU_CORE CPU_ARCHTYPE_386

#define DoString DoString_Normal

static uint16_t last_ea86_offset;

extern bool ignore_opcode_63;

#if C_DEBUG
#include "debug.h"
#endif

/* memory operand access, with the segment limit check of the ModR/M operand (core_normal/seglimit.h) */
#define LoadMb(off) (Core_EALimitCheck(off,1u),mem_readb_inline(off))
#define LoadMw(off) (Core_EALimitCheck(off,2u),mem_readw_inline(off))
#define LoadMd(off) (Core_EALimitCheck(off,4u),mem_readd_inline(off))
#define LoadMq(off) (Core_EALimitCheck(off,8u),mem_readq_inline(off))
#define SaveMb(off,val)	{Core_EALimitCheck(off,1u,true);mem_writeb_inline(off,val);}
#define SaveMw(off,val)	{Core_EALimitCheck(off,2u,true);mem_writew_inline(off,val);}
#define SaveMd(off,val)	{Core_EALimitCheck(off,4u,true);mem_writed_inline(off,val);}
#define SaveMq(off,val) {Core_EALimitCheck(off,8u,true);mem_writeq_inline(off,(uint64_t)(val));}

#include "lock.h"
static INLINE uint8_t LockPrefixRead(PhysPt address) {
	return mem_readb_inline(address);
}

Bitu cycle_count;

#if C_FPU
#define CPU_FPU	1u						//Enable FPU escape instructions
#endif

#define CPU_PIC_CHECK 1u
#define CPU_TRAP_CHECK 1u

#define CPU_TRAP_DECODER	CPU_Core_Normal_Trap_Run

#define OPCODE_NONE			0x000u
#define OPCODE_0F			0x100u
#define OPCODE_SIZE			0x200u

#define PREFIX_ADDR			0x1u
#define PREFIX_REP			0x2u

#define TEST_PREFIX_ADDR	(core.prefixes & PREFIX_ADDR)
#define TEST_PREFIX_REP		(core.prefixes & PREFIX_REP)

#define DO_PREFIX_SEG(_SEG)					\
	BaseDS=SegBase(_SEG);					\
	BaseSS=SegBase(_SEG);					\
	core.base_val_ds=_SEG;					\
	core.base_val_ss=_SEG;					\
	goto restart_opcode;

#define DO_PREFIX_ADDR()								\
	core.prefixes=(core.prefixes & ~PREFIX_ADDR) |		\
	(cpu.code.big ^ PREFIX_ADDR);						\
	core.ea_table=&EATable[(core.prefixes&1u) * 256u];	\
	goto restart_opcode;

#define DO_PREFIX_REP(_ZERO)				\
	core.prefixes|=PREFIX_REP;				\
	core.rep_zero=_ZERO;					\
	goto restart_opcode;

#define REMEMBER_PREFIX(_x) last_prefix = (_x)

static uint8_t last_prefix;

typedef PhysPt (*GetEAHandler)(void);

static const uint32_t AddrMaskTable[2]={0x0000ffffu,0xffffffffu};

static struct {
	Bitu opcode_index;
	PhysPt cseip;
	PhysPt base_ds,base_ss;
	SegNames base_val_ds;
	SegNames base_val_ss;					/* segment of BaseSS (SS unless overridden) */
	uint8_t ea_seg;						/* segment of the ModR/M operand, CORE_EA_NONE if none */
	bool rep_zero;
	Bitu prefixes;
	GetEAHandler * ea_table;
} core;

/* FIXME: Someone at Microsoft tell how subtracting PhysPt - PhysPt = __int64, or PhysPt + PhysPt = __int64 */
#define GETIP		((PhysPt)(core.cseip-SegBase(cs)))
#define SAVEIP		reg_eip=GETIP;
#define LOADIP		core.cseip=((PhysPt)(SegBase(cs)+reg_eip));

#define SegBase(c)	SegPhys(c)
#define BaseDS		core.base_ds
#define BaseSS		core.base_ss

#include "core_normal/seglimit.h"

static INLINE void FetchDiscardb() {
	core.cseip+=1;
}

/* instruction fetch: through the fetch cache (the read TLB entry of the current code page, see
 * paging.h) while the bytes are inside that page, else through the TLB, refilling the cache */
static CORE_NOINLINE uint8_t FetchSlowb(const LinearPt a) {
	PAGING_FetchNX(a,1);
	const HostPt tlb_addr=get_tlb_read(a);
	if (tlb_addr) {
		paging_fetch_page=(uint32_t)(a>>12u);
		paging_fetch_host=tlb_addr;
		return host_readb(tlb_addr+a);
	}
	return mem_readb_inline(a);
}

static INLINE uint8_t FetchPeekb() {
	const LinearPt a=core.cseip;
	if (GCC_LIKELY((uint32_t)(a>>12u) == paging_fetch_page)) return host_readb(paging_fetch_host+a);
	return FetchSlowb(a);
}

static INLINE uint8_t FetchbAt(const LinearPt a) {
	uint8_t temp;
	if (GCC_LIKELY((uint32_t)(a>>12u) == paging_fetch_page)) temp=host_readb(paging_fetch_host+a);
	else temp=FetchSlowb(a);
	core.cseip=a+1;
	return temp;
}

static INLINE uint8_t Fetchb() {
	const LinearPt a=core.cseip;
	uint8_t temp;
	if (GCC_LIKELY((uint32_t)(a>>12u) == paging_fetch_page)) temp=host_readb(paging_fetch_host+a);
	else temp=FetchSlowb(a);
	core.cseip=a+1;
	return temp;
}

static INLINE uint16_t Fetchw() {
	const LinearPt a=core.cseip;
	uint16_t temp;
	if (GCC_LIKELY((uint32_t)(a>>12u) == paging_fetch_page && (a&0xfffu) < 0xfffu)) temp=host_readw(paging_fetch_host+a);
	else { PAGING_FetchNX(a,2); temp=mem_readw_inline(a); }
	core.cseip=a+2;
	return temp;
}

static INLINE uint32_t Fetchd() {
	const LinearPt a=core.cseip;
	uint32_t temp;
	if (GCC_LIKELY((uint32_t)(a>>12u) == paging_fetch_page && (a&0xfffu) < 0xffdu)) temp=host_readd(paging_fetch_host+a);
	else { PAGING_FetchNX(a,4); temp=mem_readd_inline(a); }
	core.cseip=a+4;
	return temp;
}

#define Push_16 Core_Push16				/* with the stack limit check, core_normal/seglimit.h */
#define Push_32 Core_Push32
#define Pop_16 Core_Pop16
#define Pop_32 Core_Pop32

#include "instructions.h"
#include "core_normal/support.h"
#include "core_normal/string.h"


#define EALookupTable (core.ea_table)

static Bits CPU_Core_Normal_Run_Loop(void) {
	if (CPU_Cycles <= 0)
		return CBRET_NONE;

	while (CPU_Cycles-->0) {
		Bitu opcode;
		const PhysPt ip=(PhysPt)(SegBase(cs)+reg_eip);
		const Bitu opidx=cpu.code.big*(Bitu)0x200u;
		core.cseip=ip;
		last_prefix=MP_NONE;
		core.opcode_index=opidx;
		core.prefixes=cpu.code.big;
		last_ea86_offset=0;
		core.ea_table=&EATable[cpu.code.big*256u];
		BaseDS=SegBase(ds);
		BaseSS=SegBase(ss);
		core.base_val_ds=ds;
		core.base_val_ss=ss;
		core.ea_seg=CORE_EA_NONE;
#if C_DEBUG
#if C_HEAVY_DEBUG
		if (DEBUG_HeavyIsBreakpoint()) {
			FillFlags();
			return (Bits)debugCallback;
		}
#endif
#endif
		cycle_count++;
		/* the first opcode byte from the values just computed, not reloaded from core (the prefixes
		 * come back through restart_opcode) */
		opcode=opidx+FetchbAt(ip);
		goto dispatch_opcode;
restart_opcode:
		opcode=core.opcode_index+Fetchb();
dispatch_opcode:
		switch (opcode) {
		#include "core_normal/prefix_none.h"
		#include "core_normal/prefix_0f.h"
		#include "core_normal/prefix_66.h"
		#include "core_normal/prefix_66_0f.h"
		default:
		illegal_opcode:
#if C_DEBUG	
			{
				bool ignore=false;
				Bitu len=(GETIP-reg_eip);
				LOADIP;
				if (len>16) len=16;
				char tempcode[16*2+1];char * writecode=tempcode;
				if (ignore_opcode_63 && mem_readb(core.cseip) == 0x63)
					ignore = true;
				for (;len>0;len--) {
					sprintf(writecode,"%02X",mem_readb(core.cseip++));
					writecode+=2;
				}
				if (!ignore)
					LOG(LOG_CPU,LOG_NORMAL)("Illegal/Unhandled opcode %s",tempcode);
			}
#endif
			CPU_Exception(6,0);
			continue;
		gp_fault:
			LOG(LOG_CPU,LOG_NORMAL)("Segment limit violation");
			CPU_Exception(EXCEPTION_GP,0);
			continue;
		}
		SAVEIP;
	}
    FillFlags();
    return CBRET_NONE;
decode_end:
	SAVEIP;
	FillFlags();
	return CBRET_NONE;
}

/* segment limit violations of a ModR/M operand end the instruction here (EIP is still at its start) */
Bits CPU_Core_Normal_Run(void) {
	for (;;) {
		try {
			return CPU_Core_Normal_Run_Loop();
		}
		catch (const CoreSegLimitFault &f) {
			FillFlags();
			CPU_Exception(f.vector,0);
			if (CPU_Cycles <= 0)
				return CBRET_NONE;
		}
	}
}

Bits CPU_Core_Normal_Trap_Run(void) {
	const cpu_cycles_count_t rest = CPU_Cycles - 1; /* of the time slice */
	CPU_CycleLeft += rest; /* the emulated time stays right, see PIC_TickIndexND() */
	CPU_Cycles = 1;
	cpu.trap_skip = false;

	Bits ret=CPU_Core_Normal_Run();
	if (!cpu.trap_skip) CPU_DebugException(DBINT_STEP,reg_eip);
	CPU_CycleLeft -= rest;
	CPU_Cycles = rest;
	cpudecoder = &CPU_Core_Normal_Run;

	return ret;
}



void CPU_Core_Normal_Init(void) {

}
