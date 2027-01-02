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

#include "dosbox.h"

#include "pic.h"
#include "regs.h"
#include "cpu.h"
#include "logging.h"
#include "lazyflags.h"
#include "paging.h"
#include "fpu.h"
#include "mmx.h"
#include "debug.h"
#include "inout.h"
#include "callback.h"

extern bool do_lds_wraparound;
extern bool ignore_opcode_63;
extern bool enable_msr;
extern bool enable_syscall;
extern bool enable_cmpxchg8b;

bool CPU_RDMSR();
bool CPU_SYSENTER();
bool CPU_SYSEXIT();
bool CPU_WRMSR();
void CPU_CMPXCHG8B(PhysPt eaa);

#define CPU_OMIT_8086
#define CPU_CORE CPU_ARCHTYPE_386

typedef PhysPt EAPoint;
#define SegBase(c)	SegPhys(c)

/* segment limit check of the ModR/M operand (inst.rm_seg), core_normal/seglimit.h */
#define SEGLIMIT_NO_CORE_STRUCT
#include "core_normal/seglimit.h"

#define LoadMb(off) (Core_SegLimitCheck(inst.rm_seg,off,1u),mem_readb_inline(off))
#define LoadMw(off) (Core_SegLimitCheck(inst.rm_seg,off,2u),mem_readw_inline(off))
#define LoadMd(off) (Core_SegLimitCheck(inst.rm_seg,off,4u),mem_readd_inline(off))

#define LoadMbs(off) (int8_t)(LoadMb(off))
#define LoadMws(off) (int16_t)(LoadMw(off))
#define LoadMds(off) (int32_t)(LoadMd(off))

#define SaveMb(off,val)	(Core_SegLimitCheck(inst.rm_seg,off,1u,true),mem_writeb_inline(off,val))
#define SaveMw(off,val)	(Core_SegLimitCheck(inst.rm_seg,off,2u,true),mem_writew_inline(off,val))
#define SaveMd(off,val)	(Core_SegLimitCheck(inst.rm_seg,off,4u,true),mem_writed_inline(off,val))

#define LoadD(reg) reg
#define SaveD(reg,val)	reg=val

#include "lock.h"
static INLINE uint8_t LockPrefixRead(PhysPt address) {
	return mem_readb_inline(address);
}

#include "core_full/loadwrite.h"
#include "core_full/support.h"
#include "core_full/optable.h"
#include "instructions.h"

#define EXCEPTION(blah)										\
	{														\
		uint8_t new_num=blah;									\
		CPU_Exception(new_num,0);							\
		continue;											\
	}

#if C_FPU
/* MMX and SSE run the code of the normal core (core_normal/prefix_0f_mmx.h, included in
 * core_full/load.h). These are the names it uses, the ModR/M byte is already decoded there. */
#define SUPPORT_SSE_ONLY
#include "core_normal/support.h"
#include "modrm.h"

#undef GetRM
#define GetRM			const uint8_t rm=(uint8_t)inst.rm
#define GetEAa			const PhysPt eaa=inst.rm_eaa; (void)eaa
#define LoadMq(off) (Core_SegLimitCheck(inst.rm_seg,off,8u),mem_readq_inline(off))
#define SaveMq(off,val)	(Core_SegLimitCheck(inst.rm_seg,off,8u,true),mem_writeq_inline(off,(uint64_t)(val)))
#define SSE_LoadMq		LoadMq
#define SSE_SaveMq		SaveMq
#define CASE_0F_MMX(x)	case x:
#define RUNEXCEPTION()	RunException()
#define illegal_opcode	illegalopcode
#define last_prefix		inst.opt_prefix
#define MEDIA_ADDRESS		PhysPt
#define MEDIA_OPCODE3()	inst.opcode3
#define MEDIA_IMMEDIATE()	Fetchb()
#define MEDIA_SIZE()		((inst.entry & 0x200u) ? 4u : 2u)
#define BaseDS			((inst.prefix & PREFIX_SEG) ? inst.seg.base : SegBase(ds))
#define TEST_PREFIX_ADDR	(inst.prefix & PREFIX_ADDR)

static const uint32_t AddrMaskTable[2]={0x0000ffffu,0xffffffffu};
#endif

Bits CPU_Core_Normal_Trap_Run(void);

Bits CPU_Core_Full_Run(void) {
	static bool tf_warn=false;
	FullData inst;

	if (CPU_Cycles <= 0)
		return CBRET_NONE;

	while (CPU_Cycles-->0) {
		cycle_count++;

		/* this core isn't written to emulate the Trap Flag. at least
		 * let the user know. some demos (Second Reality, Future Crew)
		 * use the Trap Flag to self-decrypt on execute, which is why
		 * they normally crash when run under core=full */
		if (GETFLAG(TF)) {
			if (!tf_warn) {
				tf_warn = true;
				LOG(LOG_CPU,LOG_WARN)("Trap Flag single-stepping not supported by full core. Using normal core for TF emulation.");
			}

			return CPU_Core_Normal_Trap_Run();
		}
		else {
			tf_warn = false;
		}

#if C_DEBUG		
#if C_HEAVY_DEBUG
		if (DEBUG_HeavyIsBreakpoint()) {
			FillFlags();
			return (Bits)debugCallback;
		}
#endif
#endif

		LoadIP();
		inst.entry=cpu.code.big*(Bitu)0x200u;
		inst.prefix=cpu.code.big;
		inst.opt_prefix=MP_NONE;
		inst.rm_seg=CORE_EA_NONE;
restartopcode:
		inst.entry=(inst.entry & 0xffffff00u) | Fetchb();
		inst.code=OpCodeTable[inst.entry];
		/* A guest page fault (GuestPageFaultException) restarts the instruction once the guest has
		 * resolved it, so whatever the instruction changed before the faulting access is put back:
		 * the flags (reg_flags and the pending lazy flags together, since an instruction may have
		 * computed its flags or called FillFlags() before a memory write faults), ESP, and EIP (near
		 * CALL saves the return EIP before its push). The memory operands are written last, after
		 * the operands are read, and the string instructions keep their progress in ESI/EDI/ECX. */
		const Bitu old_flags = reg_flags;
		const LazyFlags old_lflags = lflags;
		const uint32_t old_esp = reg_esp;
		const uint32_t old_eip = reg_eip;
		try {
			#include "core_full/load.h"
			#include "core_full/op.h"
			#include "core_full/save.h"
		}
		/* One handler for both kinds: with two of them the Visual Studio 2026 compiler crashes here */
		catch (const CoreAccessFault &f) {
			reg_esp = old_esp;
			if (f.vector == 0) { /* guest page fault */
				reg_flags = old_flags;
				lflags = old_lflags;
				reg_eip = old_eip;
				throw;
			}
			/* segment limit violation of a memory operand or the stack, EIP is still at the instruction */
			FillFlags();
			CPU_Exception(f.vector,0);
			continue;
		}
nextopcode:;
		SaveIP();
		continue;
illegalopcode:
#if C_DEBUG	
		{
			bool ignore=false;
			Bitu len=(GetIP()-reg_eip);
			LoadIP();
			if (len>16) len=16;
			char tempcode[16*2+1];char * writecode=tempcode;
			if (ignore_opcode_63 && mem_readb(inst.cseip) == 0x63)
				ignore = true;
			for (;len>0;len--) {
				sprintf(writecode,"%02X",mem_readb(inst.cseip++));
				writecode+=2;
			}
			if (!ignore)
				LOG(LOG_CPU,LOG_NORMAL)("Illegal/Unhandled opcode %s",tempcode);
		}
#endif
		CPU_Exception(0x6,0);
	}
	FillFlags();
	return CBRET_NONE;
}


void CPU_Core_Full_Init(void) {

}
