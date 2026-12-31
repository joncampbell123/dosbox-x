/* The loop of the 64-bit core (core_long.cpp), and what the rest of DOSBox-X calls */

/* single step, instruction breakpoints and data breakpoints */
void SlowStep() {
	const uint32_t dr7 = cpu.drx[7];
	const bool rf = (cpu_long.rflags & FLAG_RF) != 0,tf = (cpu_long.rflags & FLAG_TF) != 0;
	const uint64_t la = m.l64 ? cpu_long.rip : (uint32_t)(cpu_long.seg[cs].base + cpu_long.rip);
	uint32_t hit = 0;
	if (!rf) {
		for (unsigned int i=0;i < 4;i++)
			if (((dr7 >> (i * 2u)) & 3u) && !((dr7 >> (16u + i * 4u)) & 3u) && cpu_long.dr[i] == la) hit |= 1u << i;
	}
	if (hit) {
		RaiseDebug(hit); /* before the instruction, but unlike other faults with RF clear in the flags on the stack */
		return;
	}
	m.dr_hit = 0;
	m.no_trap = false;
	m.shadow = false;
	const uint64_t before = cpu_long.rip;
	if (!Execute()) cpu_long.rip = NextIP();
	if (!cpu_long.active) return;
	/* RF is only for one instruction. IRET sets it for the next */
	if (rf && (cpu_long.rflags & FLAG_RF) && cpu_long.rip != before) { cpu_long.rflags &= ~(uint64_t)FLAG_RF; UpdateSlow(); }
	uint32_t dr6 = m.dr_hit;
	if (tf && !m.no_trap && !m.shadow) dr6 |= 0x4000u; /* no trap directly after a MOV SS */
	if (dr6) RaiseDebug(dr6);
}

inline void Step() {
	FetchStart();
	if (GCC_UNLIKELY(m.slow)) { SlowStep(); return; }
	m.shadow = false;
	if (!Execute()) cpu_long.rip = NextIP();
}

#if LONG_DYNAMIC
}
#include "dyn.h"
namespace {
#endif

/* cpu_long counts, also if something else than this core changed it */
void Enter_() {
	FillFlags(); /* no lazy flags of the 32-bit cores */
	if (!tlb.handler_added) {
		tlb.handler_added = true;
		MEM_AddMapChangeHandler(MapChanged);
		FlushTLB();
	}
	memcpy(m.xmm8,cpu_long.xmm,sizeof(m.xmm8));
	m.cpl = cpu_long.seg[ss].dpl & 3u;
	cpu.cpl = m.cpl;
	m.lazy = false;
	if (GCC_UNLIKELY(m.new_state)) { /* not from this core */
		m.new_state = false;
		FindMSRs();
		FlushTLB();
		DynReset(); /* the memory can be another one */
		UpdateWatch();
		m.cr3_low = ~(uint64_t)0u;
	}
	UpdateMode();
	UpdateSlow();
}

/* The 32-bit registers get the low halves, for whoever wants to look at them */
void Leave_() {
	Flags();
	memcpy(cpu_long.xmm,m.xmm8,sizeof(m.xmm8));
	reg_eax = (uint32_t)R()[RAX]; reg_ecx = (uint32_t)R()[RCX]; reg_edx = (uint32_t)R()[RDX]; reg_ebx = (uint32_t)R()[RBX];
	reg_esp = (uint32_t)R()[RSP]; reg_ebp = (uint32_t)R()[RBP]; reg_esi = (uint32_t)R()[RSI]; reg_edi = (uint32_t)R()[RDI];
	reg_eip = (uint32_t)cpu_long.rip;
	reg_flags = (Bitu)(uint32_t)cpu_long.rflags;
	for (unsigned int i=0;i < 6;i++) {
		Segs.val[i] = cpu_long.seg[i].selector;
		Segs.phys[i] = (PhysPt)cpu_long.seg[i].base;
	}
	cpu.code.big = cpu_long.seg[cs].l || cpu_long.seg[cs].db;
	if (m.cr3_low != cpu_long.cr3) {
		m.cr3_low = cpu_long.cr3;
		CPU_SET_CRX(3,(uint32_t)cpu_long.cr3);
		PAGING_LoadPDPTEs();
	}
}

}

Bits CPU_Core_Long_Run(void) {
	if (!cpu_long.active) {
		/* the guest left long mode, or the CPU was reset */
		DynReset();
		if (cpudecoder == &CPU_Core_Long_Run) cpudecoder = CPU_LongOuterCore();
		return CBRET_NONE;
	}
	if (cpu_long.active & CPU_LONG_HALTED) {
		CPU_IODelayRemoved += CPU_Cycles;
		CPU_Cycles = 0;
		return CBRET_NONE;
	}
	Enter_();
	m.shadow = false;
	if (GCC_UNLIKELY(m.new_core)) {
		/* no translated code of the dynamic cores: it would be wrong when the guest leaves long mode */
		m.new_core = false;
#if (C_DYNAMIC_X86)
		CPU_Core_Dyn_X86_Cache_Reset();
#endif
#if (C_DYNREC)
		CPU_Core_Dynrec_Cache_Reset();
#endif
	}
	if (GCC_UNLIKELY(CPU_QueuedIRQ >= 0) && (cpu_long.rflags & FLAG_IF)) { /* the KVM core had it for the vCPU */
		const uint8_t num = (uint8_t)CPU_QueuedIRQ;
		CPU_QueuedIRQ = -1;
		Raise(num,0,EVENT_EXTERNAL);
	}
#if C_DEBUG
	m.debug_stop = false;
	m.debugger = DEBUG_NeedsEmulatedCore();
#endif
#if LONG_DYNAMIC
	const bool dynamic = cpudecoder == &CPU_Core_Long_Run && DynSelected() && DynInit();
	if (!dynamic) DynReset();
#endif
	for (;;) {
		try {
#if C_DEBUG
			if (GCC_UNLIKELY(m.debugger)) {
				while (cpu_long.active && (CPU_Cycles-- > 0 || m.shadow)) {
#if C_HEAVY_DEBUG
					Leave_();
					if (DEBUG_HeavyIsBreakpoint()) return (Bits)debugCallback;
#endif
					Step();
					if (m.debug_stop) { Leave_(); return (Bits)debugCallback; }
				}
			}
			else
#endif
#if LONG_DYNAMIC
			if (dynamic) {
				DynRun();
#if C_DEBUG && !C_HEAVY_DEBUG
				if (GCC_UNLIKELY(m.debug_stop)) { Leave_(); return (Bits)debugCallback; }
#endif
			}
			else
#endif
			while (CPU_Cycles-- > 0 || m.shadow) {
				Step();
#if C_DEBUG && !C_HEAVY_DEBUG
				if (GCC_UNLIKELY(m.debug_stop)) { Leave_(); return (Bits)debugCallback; }
#endif
			}
			if (GCC_UNLIKELY(!cpu_long.active)) return CBRET_NONE;
			break;
		}
		catch (const LongFault &f) {
			m.shadow = false;
			Raise(f.vector,f.error);
		}
	}
	Leave_();
	return CBRET_NONE;
}

/* A time slice for the KVM core: the debugger has to see each instruction */
Bits CPU_LongRun(void) {
	m.new_state = true; /* the guest ran under KVM since the last time */
	const Bits ret = CPU_Core_Long_Run();
	if (cpu_long.active & CPU_LONG_HALTED) {
		cpu_long.active &= ~(uint64_t)CPU_LONG_HALTED;
		CPU_HLT(reg_eip); /* the KVM core's way to wait */
	}
	return ret;
}

/* one instruction, for the KVM core */
void CPU_LongStep(void) {
	const cpu_cycles_count_t cycles = CPU_Cycles;
	m.new_state = true; /* the guest ran under KVM since the last time */
	Enter_();
	CPU_Cycles = 1;
#if C_DEBUG
	m.debugger = false;
	m.debug_stop = false;
#endif
	try {
		Step();
	}
	catch (const LongFault &f) {
		Raise(f.vector,f.error);
	}
	if (cpu_long.active) Leave_();
	cpu_long.active &= ~(uint64_t)CPU_LONG_HALTED;
	CPU_Cycles = cycles - 1;
}

/* #DB of the guest, for the KVM core. dr6: the reason */
void CPU_LongDebugException(const uint32_t dr6) {
	m.new_state = true;
	Enter_();
	RaiseDebug(dr6);
	if (cpu_long.active) Leave_();
}

/* The guest is at the first instruction of its #UD handler, where the KVM core stopped it. If the exception is from a 3DNow!
 * instruction or FEMMS, return from it, to run the instruction here. Otherwise nothing changes */
bool CPU_LongUndo3DNow(void) {
	const CPU_LongState saved = cpu_long;
	const bool nmi = CPU_NMI_active;
	bool found = false;
	m.new_state = true; /* the guest ran under KVM since the last time */
	Enter_();
	try {
		m.pre = m.no_prefix;
		m.pre.os = 8; /* IRETQ */
		Iret();
		FetchStart();
		uint8_t op = Fetchb();
		while (IsPrefix(op) && (m.l64 || (op & 0xF0u) != 0x40)) op = Fetchb();
		if (op == 0x0F) {
			op = Fetchb();
			found = op == 0x0E || op == 0x0F;
		}
	}
	catch (const LongFault &) {
		found = false;
	}
	CPU_NMI_active = nmi; /* that was no IRET of the guest */
	if (!found) {
		cpu_long = saved;
		Enter_();
	}
	Leave_();
	return found;
}

/* an interrupt from the PIC, or an NMI */
void CPU_LongInterrupt(const uint8_t num) {
	cpu_long.active &= ~(uint64_t)CPU_LONG_HALTED;
	Enter_();
	Raise(num,0,EVENT_EXTERNAL);
	if (cpu_long.active) Leave_();
}

/* The guest is in long mode now, by itself, with a save state or after a change of the settings, which selected the core that
 * is there */
void CPU_LongCheckCore(void) {
	const bool halted = CPU_IsHLTed();
	CPU_Decoder *now = cpudecoder == &HLT_Decode ? cpu.hlt.old_decoder : cpudecoder;
	m.new_state = true;
#if C_KVM
	if (now == &CPU_Core_KVM_Run) {
		cpu_long.active = 1;
		if (halted && cpudecoder != &HLT_Decode) {
			cpu.hlt.cs = (uint32_t)cpu_long.seg[cs].selector;
			cpu.hlt.eip = (uint32_t)cpu_long.rip;
			cpu.hlt.old_decoder = cpudecoder;
			Segs.val[cs] = cpu_long.seg[cs].selector;
			reg_eip = (uint32_t)cpu_long.rip;
			cpudecoder = &HLT_Decode;
		}
		return;
	}
#endif
	if (now != &CPU_Core_Long_Run) {
		cpudecoder = now;
		m.outer = CPU_IsTrapDecoder() ? &CPU_Core_Normal_Run : now;
		m.new_core = true;
	}
	cpudecoder = &CPU_Core_Long_Run;
	if (halted) cpu_long.active |= CPU_LONG_HALTED;
}

CPU_Decoder *CPU_LongOuterCore(void) {
	if (cpudecoder != &CPU_Core_Long_Run) return cpudecoder;
	return m.outer != NULL ? m.outer : &CPU_Core_Normal_Run;
}
