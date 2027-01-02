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

#include <stdarg.h>
#include <string.h>
#include <unordered_map>

#include "config.h"

#if (C_DYNAMIC_X86)
#if defined (WIN32)
#include <windows.h>
#endif

#if (C_HAVE_MPROTECT)
#include <sys/mman.h>

#include <limits.h>
#ifndef PAGESIZE
#define PAGESIZE 4096
#endif
#endif /* C_HAVE_MPROTECT */

#include "callback.h"
#include "cpu.h"
#include "control.h"
#include "cpu_state.h"
#include "debug.h"
#include "logging.h"
#include "paging.h"
#include "fpu.h"
#include "fpu/fpu_helpers.h"

#define CACHE_MAXSIZE	(4096*8)
/* Windows 98 needs far more than 8 MB for its code (TODO.md, "Code cache"). Not on 32-bit hosts,
 * where address space is short and the ARM branches reach 32 MB. */
#if defined(__LP64__) || defined(_WIN64)
# define CACHE_TOTAL	(1024*1024*32)
# define CACHE_PAGES	(2048)
# define CACHE_BLOCKS	(256*1024)
/* Windows 10 translated the same code again and again with 32 MB: eight times as much for a guest with a lot of memory */
# define CACHE_LARGE_FACTOR	(8)
#else
# define CACHE_TOTAL	(1024*1024*8)
# define CACHE_PAGES	(512)
# define CACHE_BLOCKS	(64*1024)
# define CACHE_LARGE_FACTOR	(1)
#endif
#define CACHE_LARGE_MEMORY	(256)		/* MB of guest memory above which the cache is larger */
#define CACHE_ALIGN		(16)
#define DYN_HASH_SHIFT	(4)
#define DYN_PAGE_HASH	(4096>>DYN_HASH_SHIFT)
#define DYN_LINKS		(16)

extern bool do_lds_wraparound;
extern bool enable_fpu;

//#define DYN_LOG 1 //Turn logging on

#if C_FPU
#define CPU_FPU 1                                               //Enable FPU escape instructions
#define X86_DYNFPU_DH_ENABLED
#endif

enum {
	G_EAX,G_ECX,G_EDX,G_EBX,
	G_ESP,G_EBP,G_ESI,G_EDI,
	G_ES,G_CS,G_SS,G_DS,G_FS,G_GS,
	G_FLAGS,G_NEWESP,G_EIP,
	G_EA,G_STACK,G_CYCLES,
	G_TMPB,G_TMPW,G_TMPD,G_SHIFT,
	G_EXIT,
	G_MAX,
};

enum SingleOps {
	SOP_INC,SOP_DEC,
	SOP_NOT,SOP_NEG,
};

enum DualOps {
	DOP_ADD,DOP_ADC,
	DOP_SUB,DOP_SBB,
	DOP_CMP,DOP_XOR,
	DOP_AND,DOP_OR,
	DOP_TEST,
	DOP_MOV,
	DOP_XCHG,
};

enum ShiftOps {
	SHIFT_ROL,SHIFT_ROR,
	SHIFT_RCL,SHIFT_RCR,
	SHIFT_SHL,SHIFT_SHR,
	SHIFT_SAL,SHIFT_SAR,
};

enum BranchTypes {
	BR_O,BR_NO,BR_B,BR_NB,
	BR_Z,BR_NZ,BR_BE,BR_NBE,
	BR_S,BR_NS,BR_P,BR_NP,
	BR_L,BR_NL,BR_LE,BR_NLE
};


enum BlockReturnDynX86 {
	BR_Normal=0,
	BR_Cycles,
	BR_Link1,BR_Link2,
	BR_Opcode,
	BR_Opcode2,
	BR_Iret,
	BR_CallBack,
	BR_SMCBlock,
	BR_Trap,
	BR_CrossPage
};

#define SMC_CURRENT_BLOCK	0xffff


#define DYNFLG_HAS16		0x1		//Would like 8-bit host reg support
#define DYNFLG_HAS8			0x2		//Would like 16-bit host reg support
#define DYNFLG_LOAD			0x4		//Load value when accessed
#define DYNFLG_SAVE			0x8		//Needs to be saved back at the end of block
#define DYNFLG_CHANGED		0x10	//Value is in a register and changed from load
#define DYNFLG_ACTIVE		0x20	//Register has an active value

class GenReg;
class CodePageHandler;

struct DynReg {
	Bitu flags;
	GenReg * genreg;
	void * data;
}; 

enum DynAccess {
	DA_d,DA_w,
	DA_bh,DA_bl
};

enum ByteCombo {
	BC_ll,BC_lh,
	BC_hl,BC_hh,
};

static DynReg DynRegs[G_MAX];
#define DREG(_WHICH_) &DynRegs[G_ ## _WHICH_ ]

static struct {
	uint32_t ea,tmpb,tmpw,tmpd,stack,shift,newesp;
} extra_regs;

#define IllegalOption(msg) E_Exit("DYNX86: illegal option in " msg)

#include "perf_jit.h"
#include "core_dyn_x86/cache.h" 

static struct {
	Bitu callback;
	Bitu readdata;
	void *call_func;
	Bitu pagefault_old_stack;
#ifdef CPU_FPU
	Bitu pagefault_old_fpu_top;
#endif
	Bitu pagefault_faultcode;
	bool pagefault;
} core_dyn;

static struct {
	bool had_pagefault;
	PhysPt lin_addr;
	Bitu page_addr;
	Bitu faultcode;
} decoder_pagefault;

#if defined(X86_DYNFPU_DH_ENABLED)
static struct dyn_dh_fpu_struct {
	uint16_t	cw, host_cw; // Guest CW and the host's pre-DH CW
	bool		state_used;
	bool		state_dirty;	// state may differ from the common FPU (set by the fpu_restore stub)
	// some fields expanded here for alignment purposes
	struct {
		uint32_t cw; // Host CW, with all exceptions masked
		uint32_t sw;
		uint32_t tag;
		uint32_t ip;
		uint32_t cs;
		uint32_t ea;
		uint32_t ds;
		uint8_t st_reg[8][10];
	} state;
	FPU_P_Reg	temp,temp2;
	uint32_t	dh_fpu_enabled;
	uint32_t	dh_fpu_allowed;
	uint8_t		temp_state[128];
} dyn_dh_fpu;
#endif

//#define DYN_DEBUG_PAGEFAULT

#ifdef DYN_DEBUG_PAGEFAULT
#define DYN_PF_LOG_MSG LOG_MSG
#else
#define DYN_PF_LOG_MSG(...)
#endif

extern bool use_dynamic_core_with_paging;
static bool dyn_translated_with_paging = false;	/* its value when the code in the cache was translated */

/* runs x, which returns the result; a page fault sets core_dyn.pagefault and returns fault_result */
#define DYN_PAGEFAULT_CHECK_RET(x,fault_result) { \
	try { \
		x; \
	} catch (const GuestPageFaultException &pf) { \
		core_dyn.pagefault_faultcode = pf.faultcode; \
		core_dyn.pagefault = true; \
		DYN_PF_LOG_MSG("Caught pagefault at %s:%d (%s)", __FILE__, __LINE__, __FUNCTION__); \
	} \
	return fault_result; \
}
#define DYN_PAGEFAULT_CHECK(x) DYN_PAGEFAULT_CHECK_RET(x,0)
/* for the memory accesses: true for a page fault as for any other exception, see dyn_check_mem_exception_al() */
#define DYN_PAGEFAULT_CHECK_MEM(x) DYN_PAGEFAULT_CHECK_RET(x,true)

static INLINE bool mem_writeb_checked_pagefault(const PhysPt address,const uint8_t val) {
	DYN_PAGEFAULT_CHECK_MEM({
		return mem_writeb_checked(address, val);
	});
}

static INLINE bool mem_writew_checked_pagefault(const PhysPt address,const uint16_t val) {
	DYN_PAGEFAULT_CHECK_MEM({
		return mem_writew_checked(address, val);
	});
}

static INLINE bool mem_writed_checked_pagefault(const PhysPt address,const uint32_t val) {
	DYN_PAGEFAULT_CHECK_MEM({
		return mem_writed_checked(address, val);
	});
}

#define X86         0x01
#define X86_64      0x02

#if C_TARGETCPU == X86_64
#include "core_dyn_x86/risc_x64.h"
#elif C_TARGETCPU == X86
#include "core_dyn_x86/risc_x86.h"
#else
#error DYN_X86 core not supported for this CPU target.
#endif

struct DynState {
	DynReg regs[G_MAX];
};

static void dyn_flags_host_to_gen(void) {
	gen_dop_word(DOP_MOV,true,DREG(EXIT),DREG(FLAGS));
	gen_dop_word_imm(DOP_AND,true,DREG(EXIT),FMASK_TEST);
	gen_load_flags(DREG(EXIT));
	gen_releasereg(DREG(EXIT));
	gen_releasereg(DREG(FLAGS));
}

static void dyn_flags_gen_to_host(void) {
	gen_save_flags(DREG(EXIT));
	gen_dop_word_imm(DOP_AND,true,DREG(EXIT),FMASK_TEST);
	gen_dop_word_imm(DOP_AND,true,DREG(FLAGS),~FMASK_TEST);
	gen_dop_word(DOP_OR,true,DREG(FLAGS),DREG(EXIT)); //flags are marked for save
	gen_releasereg(DREG(EXIT));
	gen_releasereg(DREG(FLAGS));
}

static void dyn_savestate(DynState * state) {
	for (Bitu i=0;i<G_MAX;i++) {
		state->regs[i].flags=DynRegs[i].flags;
		state->regs[i].genreg=DynRegs[i].genreg;
	}
}

static void dyn_loadstate(DynState * state) {
	for (Bitu i=0;i<G_MAX;i++) {
		gen_setupreg(&DynRegs[i],&state->regs[i]);
	}
}

static void dyn_synchstate(DynState * state) {
	for (Bitu i=0;i<G_MAX;i++) {
		gen_synchreg(&DynRegs[i],&state->regs[i]);
	}
}

static void dyn_saveregister(DynReg * src_reg, DynReg * dst_reg) {
	dst_reg->flags=src_reg->flags;
	dst_reg->genreg=src_reg->genreg;
}

static void dyn_restoreregister(DynReg * src_reg, DynReg * dst_reg) {
	dst_reg->flags=src_reg->flags;
	dst_reg->genreg=src_reg->genreg;
	dst_reg->genreg->dynreg=dst_reg;	// necessary when register has been released
}

#if defined(X86_DYNFPU_DH_ENABLED)
/* The common FPU (fpu) has the guest's registers, not dyn_dh_fpu. So it is until translated code runs: with false here,
 * the debugger cleared the FPU of a guest that never ran on this core */
static bool using_normal_core = true;
static bool dh_fpu_mode_changed = false;
static bool dh_fpu_update_mode();
static bool dh_fpu_mode_change_pending(void);
#endif

#include "core_dyn_x86/decoder.h"

#if defined(X86_DYNFPU_DH_ENABLED)

static bool dh_fpu_exceptions_masked(const uint16_t control_word)
{
	return (control_word & FPUStatusWord::exceptionMask) == FPUStatusWord::exceptionMask;
}

/* Every switch between the host FPU and the common FPU code resets the code cache, because the
 * translated x87 code depends on the mode. A program that runs with unmasked exceptions and loads
 * a masked control word around each FIST (the usual float to integer conversion; Colony 28 does
 * this thousands of times a second) retranslates its whole loop on each conversion and runs far
 * slower than the normal core. Switching often is cheap when only a few blocks are lost each time,
 * so count the blocks the mode switches throw away: when they pass DH_FPU_DISCARD_LIMIT in an
 * emulated second, keep using the common FPU code for a while, as core=dynamic_nodhfpu does.
 * The pause doubles while the switching goes on. */
enum : Bitu {
	DH_FPU_WINDOW_MS = 1000,
	DH_FPU_DISCARD_LIMIT = 32768,
	DH_FPU_PAUSE_MIN_MS = 1000,
	DH_FPU_PAUSE_MAX_MS = 60000
};
static Bitu dh_fpu_window_start = 0;
static Bitu dh_fpu_discarded = 0;		// blocks thrown away by mode switches in this window
static Bitu dh_fpu_pause_until = 0;
static Bitu dh_fpu_pause_ms = DH_FPU_PAUSE_MIN_MS;
static bool dh_fpu_paused = false;

static void dh_fpu_switch_limit_reset()
{
	dh_fpu_window_start = PIC_Ticks;
	dh_fpu_discarded = 0;
	dh_fpu_pause_ms = DH_FPU_PAUSE_MIN_MS;
	dh_fpu_paused = false;
}

/* called before switching the host FPU on: false keeps the common FPU code */
static bool dh_fpu_switch_on_allowed()
{
	/* an exception is pending: the common FPU code handles it and IRQ 13 */
	if (fpu.sw.ES) return false;
	if (dh_fpu_paused) {
		if ((PIC_Ticks - dh_fpu_pause_until) > (Bitu)INT32_MAX) return false; /* not yet */
		dh_fpu_paused = false;
		dh_fpu_window_start = PIC_Ticks;
		dh_fpu_discarded = 0;
	}
	if ((PIC_Ticks - dh_fpu_window_start) >= DH_FPU_WINDOW_MS) {
		/* a quiet window: the next pause starts short again */
		if (dh_fpu_discarded <= DH_FPU_DISCARD_LIMIT) dh_fpu_pause_ms = DH_FPU_PAUSE_MIN_MS;
		dh_fpu_window_start = PIC_Ticks;
		dh_fpu_discarded = 0;
	}
	if (dh_fpu_discarded > DH_FPU_DISCARD_LIMIT) {
		LOG(LOG_CPU,LOG_DEBUG)("dynamic_x86: x87 exception mask changes keep discarding translated code, host FPU paused for %ums",
		                      (unsigned int)dh_fpu_pause_ms);
		dh_fpu_paused = true;
		dh_fpu_pause_until = PIC_Ticks + dh_fpu_pause_ms;
		dh_fpu_pause_ms = std::min<Bitu>(dh_fpu_pause_ms * 2, DH_FPU_PAUSE_MAX_MS);
		return false;
	}
	return true;
}

static void dh_fpu_copy_to_common()
{
	FPU_SetTag(dyn_dh_fpu.state.tag);
	fpu.cw = dyn_dh_fpu.cw;
	fpu.sw = dyn_dh_fpu.state.sw;
	fpu_detail::UpdateSummary();
	const uint8_t* buffer = &dyn_dh_fpu.state.st_reg[0][0];
	for (Bitu i = 0; i < 8; ++i) {
		memcpy(&fpu.p_regs[STV(i)], buffer + i * 10, 10);
#ifndef HAS_LONG_DOUBLE
		fpu.use80[STV(i)] = true; // this value, not the double in fpu.regs from before (Visual Studio)
#endif
	}
	dyn_dh_fpu.state_dirty = false;
}

static void dh_fpu_copy_from_common()
{
	dyn_dh_fpu.cw = fpu.cw.reg;
	dyn_dh_fpu.state.cw = fpu.cw.reg | FPUStatusWord::exceptionMask;
	dyn_dh_fpu.state.sw = fpu.sw.reg;
	dyn_dh_fpu.state.tag = fpu_detail::GetTag();
	uint8_t* buffer = &dyn_dh_fpu.state.st_reg[0][0];
	for (Bitu i = 0; i < 8; ++i) {
#ifdef FPU_HOST_DOUBLE
		FPU_Reg_80 value; // the register can be a double
		FPU_GetRegister80((int)STV(i), value);
		memcpy(buffer + i * 10, &value, 10);
#else
		memcpy(buffer + i * 10, &fpu.p_regs[STV(i)], 10);
#endif
	}
	dyn_dh_fpu.state_used = false;
	dyn_dh_fpu.state_dirty = false;
}

static bool dh_fpu_update_mode()
{
	if (dyn_dh_fpu.dh_fpu_enabled) {
		if (dh_fpu_exceptions_masked(dyn_dh_fpu.cw)) return false;

		if (dyn_dh_fpu.state_used) gen_dh_fpu_save();
		dh_fpu_copy_to_common();
		dyn_dh_fpu.dh_fpu_enabled = false;
		using_normal_core = true;
		dh_fpu_mode_changed = true;
		return true;
	}

	if (!dyn_dh_fpu.dh_fpu_allowed ||
	    !dh_fpu_exceptions_masked(fpu.cw.reg) ||
	    !dh_fpu_switch_on_allowed()) {
		return false;
	}

	dh_fpu_copy_from_common();
	dyn_dh_fpu.dh_fpu_enabled = true;
	using_normal_core = false;
	dh_fpu_mode_changed = true;
	return true;
}

static bool dh_fpu_mode_change_pending()
{
	return dh_fpu_mode_changed;
}

static void dh_fpu_enter_normal_core (void)
{
	if (dyn_dh_fpu.state_used) {
		gen_dh_fpu_save();
	}
	if (!using_normal_core) {
		using_normal_core = true;
		/* If NOT enabled, the code below will obliterate FPU state and problems result. Not dirty: no
		 * translated code loaded the state since the last copy, the common FPU is the same already. */
		if (dyn_dh_fpu.dh_fpu_enabled && dyn_dh_fpu.state_dirty) {
			dh_fpu_copy_to_common();
		}
	}
}

static void dh_fpu_enter_dyn_core (void)
{
	if (using_normal_core) {
		using_normal_core = false;
		const auto was_enabled = dyn_dh_fpu.dh_fpu_enabled != 0;
		const auto should_enable = dyn_dh_fpu.dh_fpu_allowed &&
		                           dh_fpu_exceptions_masked(fpu.cw.reg) &&
		                           ((was_enabled && !fpu.sw.ES) || dh_fpu_switch_on_allowed());
		if (should_enable) {
			dh_fpu_copy_from_common();
			dyn_dh_fpu.dh_fpu_enabled = true;
		} else {
			dyn_dh_fpu.dh_fpu_enabled = false;
		}
		if (was_enabled != should_enable) dh_fpu_mode_changed = true;
	}
}

static Bits Safe_CPU_Core_Normal_Run (void)
{
	dh_fpu_enter_normal_core();
	return CPU_Core_Normal_Run();
}
static BlockReturnDynX86 safe_gen_runcode(uint8_t* code)
{
	dh_fpu_enter_dyn_core();
	if (dh_fpu_mode_changed) return BR_Cycles;
	return gen_runcode(code);
}

/* give the guest's FPU registers to the common FPU: for the debugger, and before the CPU core changes */
void dyn_core_dh_debug_flush (void) {
	dh_fpu_enter_normal_core();
}
#else
static Bits Safe_CPU_Core_Normal_Run (void)
{
	return CPU_Core_Normal_Run();
}
static BlockReturnDynX86 safe_gen_runcode(uint8_t* code)
{
	return gen_runcode(code);
}

void dyn_core_dh_debug_flush (void) {
}
#endif

extern int dynamic_core_cache_block_size;

Bits CPU_Core_Dyn_X86_Run(void) {
	// helper class to auto-save DH_FPU state on function exit
	class auto_dh_fpu {
	public:
		~auto_dh_fpu(void) {
#if defined(X86_DYNFPU_DH_ENABLED)
			if (dyn_dh_fpu.state_used)
				gen_dh_fpu_save();
#endif
		};
	};
	auto_dh_fpu fpu_saver;

	uint8_t * block_entry;

    /* Determine the linear address of CS:EIP */
restart_core:
	/* Code translated without the page fault checks must not run with them expected: a fault would
	 * throw an exception through it */
	if (GCC_UNLIKELY(dyn_translated_with_paging != use_dynamic_core_with_paging)) {
		dyn_translated_with_paging = use_dynamic_core_with_paging;
		cache_reset();
	}
	if (!use_dynamic_core_with_paging) dosbox_allow_nonrecursive_page_fault = false;
	PhysPt ip_point=SegPhys(cs)+reg_eip;
#if C_DEBUG
#if C_HEAVY_DEBUG
		if (DEBUG_HeavyIsBreakpoint()) return debugCallback;
#endif
#endif
	CodePageHandler * chandler=nullptr;
	if (GCC_UNLIKELY(MakeCodePage(ip_point,chandler))) {
		if (!CPU_ExceptionCatchReset(cpu.exception.which,cpu.exception.error)) return CBRET_NONE;
		goto restart_core;
	}
	if (!chandler) {
		if (!use_dynamic_core_with_paging) dosbox_allow_nonrecursive_page_fault = true;
		return Safe_CPU_Core_Normal_Run();
	}
	/* Find correct Dynamic Block to run */
	CacheBlock * block=chandler->FindCacheBlock(ip_point&4095);
	if (!block) {
		if (!chandler->invalidation_map || (chandler->invalidation_map[ip_point&4095]<4)) {
			decoder_pagefault.had_pagefault = false;
			int cache_size = dynamic_core_cache_block_size;
			block = CreateCacheBlock(chandler,ip_point,cache_size);
			while (decoder_pagefault.had_pagefault) {
				// Can happen only if use_dynamic_core_with_paging is on
				// We can't throw exception during the creation of the block, as it will corrupt things
				// If a page fault occurred, invalidated the block, and try to create smaller block
				// If the page fault is in the current instruction, throw exception
				block->Clear();
				if (cache_size == 1)
					throw GuestPageFaultException(decoder_pagefault.lin_addr, decoder_pagefault.page_addr, decoder_pagefault.faultcode);
				cache_size /= 2;
				decoder_pagefault.had_pagefault = false;
				block = CreateCacheBlock(chandler,ip_point,cache_size);
			}
		} else {
			int32_t old_cycles=(int32_t)CPU_Cycles;
			CPU_Cycles=1;
			CPU_CycleLeft+=old_cycles;
			if (!use_dynamic_core_with_paging) dosbox_allow_nonrecursive_page_fault = true;
			Bits nc_retcode=Safe_CPU_Core_Normal_Run();
			if (!nc_retcode) {
				if (GCC_UNLIKELY(cpu_long.active)) return CBRET_NONE; /* the guest just entered long mode */
				CPU_Cycles=old_cycles-1;
				CPU_CycleLeft-=old_cycles;
				/* the instruction raised an NMI (an I/O access the Ensoniq AudioPCI captures): take it now */
				if (GCC_UNLIKELY(CPU_NMI_pending)) {
					CPU_Check_NMI();
					return CBRET_NONE;
				}
				goto restart_core;
			}
			return nc_retcode; 
		}
	}
#if !(C_DEBUG && C_HEAVY_DEBUG)
	/* the block exits through the dispatch stub find this block without returning here
	 * (not in heavy debug builds, which check breakpoints on each BR_Normal) */
	gen_dispatch_note((uint32_t)ip_point,block);
#endif
run_block:
	block_entry=block->cache.xstart;
run_block_at:
	cache.block.running=nullptr;
	cache_cleared=0;
	core_dyn.pagefault = false;
	BlockReturnDynX86 ret=safe_gen_runcode(block_entry);

#if defined(X86_DYNFPU_DH_ENABLED)
	if (dh_fpu_mode_changed) {
		dh_fpu_mode_changed = false;
		dh_fpu_discarded += cache.block.used;
		cache_reset();
		if (ret == BR_Cycles) return CBRET_NONE;
	}
#endif

	if (sizeof(CPU_Cycles) > 4) {
		// HACK: All dynrec cores for each processor assume CPU_Cycles is 32-bit wide.
		//       The purpose of this hack is to sign-extend the lower 32 bits so that
		//       when CPU_Cycles goes negative it doesn't suddenly appear as a very
		//       large integer value.
		//
		//       This hack is needed for dynrec to work on x86_64 targets.
		CPU_Cycles = (Bits)((int32_t)CPU_Cycles);
	}

#if C_DEBUG
	cycle_count += 32;
#endif
	switch (ret) {
	case BR_Iret:
#if C_DEBUG
#if C_HEAVY_DEBUG
		if (DEBUG_HeavyIsBreakpoint()) {
			return debugCallback;
		}
#endif
#endif
		if (!GETFLAG(TF)) {
			if (GETFLAG(IF) && PIC_IRQCheck) {
				return CBRET_NONE;
			}
			goto restart_core;
		}
		cpudecoder=CPU_Core_Dyn_X86_Trap_Run;
		return CBRET_NONE;
	case BR_Normal:
		if (GCC_UNLIKELY(cpu_long.active)) {
			/* the guest just entered long mode: another core goes on, with the EIP as it is now */
			CPU_EnterLongMode();
			return CBRET_NONE;
		}
		/* Maybe check if we staying in the same page? */
#if C_DEBUG
#if C_HEAVY_DEBUG
		if (DEBUG_HeavyIsBreakpoint()) return debugCallback;
#endif
#endif
		goto restart_core;
	case BR_Cycles:
#if C_DEBUG
#if C_HEAVY_DEBUG			
		if (DEBUG_HeavyIsBreakpoint()) return debugCallback;
#endif
#endif
		return CBRET_NONE;
	case BR_CallBack:
		return core_dyn.callback;
	case BR_SMCBlock:
//		LOG_MSG("selfmodification of running block at %x:%x",SegValue(cs),reg_eip);
		cpu.exception.which=0;
		// fallthrough, let the normal core handle the block-modifying instruction
	case BR_Opcode:
		CPU_CycleLeft+=CPU_Cycles;
		CPU_Cycles=1;
		if (!use_dynamic_core_with_paging) dosbox_allow_nonrecursive_page_fault = true;
		return Safe_CPU_Core_Normal_Run();
	case BR_Opcode2:
		CPU_CycleLeft+=CPU_Cycles;
		CPU_Cycles=2;
		if (!use_dynamic_core_with_paging) dosbox_allow_nonrecursive_page_fault = true;
		return Safe_CPU_Core_Normal_Run();
	case BR_Link1:
	case BR_Link2:
		{
			uint32_t temp_ip=SegPhys(cs)+reg_eip;
			CodePageHandler * temp_handler=(CodePageHandler *)get_tlb_readhandler(temp_ip);
			if (temp_handler->flags & (cpu.code.big ? PFLAG_HASCODE32:PFLAG_HASCODE16)) {
				block=temp_handler->FindCacheBlock(temp_ip & 4095);
				if (!block) goto restart_core;
#if !(C_DEBUG && C_HEAVY_DEBUG)
				gen_dispatch_note(temp_ip,block);
#endif
				/* a link to another page may lead to the block of a page that was there before */
				if (cache.block.running->page.handler) {
					cache.block.running->Unlink(ret==BR_Link2);
					cache.block.running->LinkTo(ret==BR_Link2,block);
				}
				goto run_block;
			}
		}
		goto restart_core;
	case BR_CrossPage:
		/* The block continues on the next page, and the TLB does not have the page it was translated from
		 * there: the TLB was flushed, or the guest mapped another page or none. Nothing has run yet. */
		{
			block=cache.block.running;
			const PhysPt next_ip=(PhysPt)(((SegPhys(cs)+reg_eip)|0xfffu)+1u);
			/* only a look, the fault belongs to the instruction that gets there */
			const auto saved_cr2=paging.cr2;
			const auto saved_which=cpu.exception.which;
			const auto saved_error=cpu.exception.error;
			CodePageHandler * next_page=nullptr;
			const bool fault=MakeCodePage(next_ip,next_page);
			paging.cr2=saved_cr2;
			cpu.exception.which=saved_which;
			cpu.exception.error=saved_error;
			/* making a code page can release others, and the block with them */
			if (block->page.handler) {
				if (!fault && next_page && block->crossblock && block->crossblock->page.handler==next_page) {
					block_entry=(uint8_t*)cache_rwtox(block->cache.start);
					goto run_block_at;
				}
				block->Clear();
			}
		}
		goto restart_core;
	case BR_Trap:
			// trapflag is set, switch to the trap-aware decoder
	#if C_DEBUG
	#if C_HEAVY_DEBUG
			if (DEBUG_HeavyIsBreakpoint()) {
				return debugCallback;
			}
	#endif
	#endif
			cpudecoder=CPU_Core_Dyn_X86_Trap_Run;
			return CBRET_NONE;
	}
	return CBRET_NONE;
}

Bits CPU_Core_Dyn_X86_Trap_Run(void) {
	const cpu_cycles_count_t rest = CPU_Cycles - 1; /* of the time slice */
	CPU_CycleLeft += rest; /* the emulated time stays right, see PIC_TickIndexND() */
	CPU_Cycles = 1;
	cpu.trap_skip = false;

	Bits ret=Safe_CPU_Core_Normal_Run();
	if (!cpu.trap_skip) CPU_DebugException(DBINT_STEP,reg_eip);
	CPU_CycleLeft -= rest;
	CPU_Cycles = rest;
	cpudecoder = &CPU_Core_Dyn_X86_Run;

	return ret;
}

void CPU_Core_Dyn_X86_Shutdown(void) {
	perf_jit_flush();
	gen_free();
}

void CPU_Core_Dyn_X86_Init(void) {
	Bits i;
	/* Setup the global registers and their flags */
	for (i=0;i<G_MAX;i++) DynRegs[i].genreg=nullptr;
	DynRegs[G_EAX].data=&reg_eax;
	DynRegs[G_EAX].flags=DYNFLG_HAS8|DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_ECX].data=&reg_ecx;
	DynRegs[G_ECX].flags=DYNFLG_HAS8|DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_EDX].data=&reg_edx;
	DynRegs[G_EDX].flags=DYNFLG_HAS8|DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_EBX].data=&reg_ebx;
	DynRegs[G_EBX].flags=DYNFLG_HAS8|DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;

	DynRegs[G_EBP].data=&reg_ebp;
	DynRegs[G_EBP].flags=DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_ESP].data=&reg_esp;
	DynRegs[G_ESP].flags=DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_EDI].data=&reg_edi;
	DynRegs[G_EDI].flags=DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_ESI].data=&reg_esi;
	DynRegs[G_ESI].flags=DYNFLG_HAS16|DYNFLG_LOAD|DYNFLG_SAVE;

	DynRegs[G_ES].data=&Segs.phys[es];
	DynRegs[G_ES].flags=DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_CS].data=&Segs.phys[cs];
	DynRegs[G_CS].flags=DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_SS].data=&Segs.phys[ss];
	DynRegs[G_SS].flags=DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_DS].data=&Segs.phys[ds];
	DynRegs[G_DS].flags=DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_FS].data=&Segs.phys[fs];
	DynRegs[G_FS].flags=DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_GS].data=&Segs.phys[gs];
	DynRegs[G_GS].flags=DYNFLG_LOAD|DYNFLG_SAVE;

	DynRegs[G_FLAGS].data=&reg_flags;
	DynRegs[G_FLAGS].flags=DYNFLG_LOAD|DYNFLG_SAVE;

	DynRegs[G_NEWESP].data=&extra_regs.newesp;
	DynRegs[G_NEWESP].flags=0;

	DynRegs[G_EIP].data=&reg_eip;
	DynRegs[G_EIP].flags=DYNFLG_LOAD|DYNFLG_SAVE;

	DynRegs[G_EA].data=&extra_regs.ea;
	DynRegs[G_EA].flags=0;
	DynRegs[G_STACK].data=&extra_regs.stack;
	DynRegs[G_STACK].flags=0;
	DynRegs[G_CYCLES].data=&CPU_Cycles;
	DynRegs[G_CYCLES].flags=DYNFLG_LOAD|DYNFLG_SAVE;
	DynRegs[G_TMPB].data=&extra_regs.tmpb;
	DynRegs[G_TMPB].flags=DYNFLG_HAS8|DYNFLG_HAS16;
	DynRegs[G_TMPW].data=&extra_regs.tmpw;
	DynRegs[G_TMPW].flags=DYNFLG_HAS16;
	DynRegs[G_TMPD].data=&extra_regs.tmpd;
	DynRegs[G_TMPD].flags=DYNFLG_HAS16;
	DynRegs[G_SHIFT].data=&extra_regs.shift;
	DynRegs[G_SHIFT].flags=DYNFLG_HAS8|DYNFLG_HAS16;
	DynRegs[G_EXIT].data=nullptr;
	DynRegs[G_EXIT].flags=DYNFLG_HAS16;
	/* Init the generator */
	gen_init();

#if defined(X86_DYNFPU_DH_ENABLED)
	/* Init the fpu state */
	dyn_dh_fpu.dh_fpu_enabled = true;
	dyn_dh_fpu.dh_fpu_allowed = true;
	dh_fpu_switch_limit_reset();
	dyn_dh_fpu.state_used=false;
	dyn_dh_fpu.state_dirty=true;
	dyn_dh_fpu.cw=0x37f;
	// FINIT
	memset(&dyn_dh_fpu.state, 0, sizeof(dyn_dh_fpu.state));
	dyn_dh_fpu.state.cw = 0x37F;
	dyn_dh_fpu.state.tag = 0xFFFF;
#endif

	return;
}

void CPU_Core_Dyn_X86_Cache_Init(bool enable_cache) {
	/* Initialize code cache and dynamic blocks */
	cache_init(enable_cache);
}

void CPU_Core_Dyn_X86_Cache_Close(void) {
	cache_close();
}

void CPU_Core_Dyn_X86_Cache_Reset(void) {
	cache_reset();
}

void CPU_Core_Dyn_X86_SetFPUMode(bool dh_fpu) {
#if defined(X86_DYNFPU_DH_ENABLED)
	dyn_dh_fpu.dh_fpu_allowed = dh_fpu;
	dh_fpu_switch_limit_reset();
	dyn_dh_fpu.dh_fpu_enabled = dh_fpu && dh_fpu_exceptions_masked(fpu.cw.reg);
	dyn_dh_fpu.state_dirty = true;
#endif
}

uint32_t fpu_state[32];

void CPU_Core_Dyn_X86_SaveDHFPUState(void) {
#if C_TARGETCPU != X86_64
	if (dyn_dh_fpu.dh_fpu_enabled) {
		if (dyn_dh_fpu.state_used!=0) {
#if defined (_MSC_VER)
			__asm {
			__asm	fsave	fpu_state[0]
			__asm	finit
			}
#else
			__asm__ volatile (
				"fsave		%0			\n"
				"finit					\n"
				:	"=m" (fpu_state[0])
				:
				:	"memory"
			);
#endif
		}
	}
#endif
}

void CPU_Core_Dyn_X86_RestoreDHFPUState(void) {
#if C_TARGETCPU != X86_64
	if (dyn_dh_fpu.dh_fpu_enabled) {
		if (dyn_dh_fpu.state_used!=0) {
#if defined (_MSC_VER)
			__asm {
			__asm	frstor	fpu_state[0]
			}
#else
			__asm__ volatile (
				"frstor		%0			\n"
				:
				:	"m" (fpu_state[0])
				:
			);
#endif
		}
	}
#endif
}

#else

void CPU_Core_Dyn_X86_SaveDHFPUState(void) {
}

void CPU_Core_Dyn_X86_RestoreDHFPUState(void) {
}

#endif
