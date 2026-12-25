/*
 *  Copyright (C) 2026  The DOSBox-X Team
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

/* Segment limit checks for the ModR/M memory operand.
 *
 * The EA functions (table_ea.h) record which segment register the operand
 * uses in core.ea_seg (through EA_SEG_DS/EA_SEG_SS). LoadM* and SaveM* then
 * check offset+size-1 against that segment's limit, so the check happens at
 * the actual access with the actual size (LEA never faults, LES checks both
 * the offset and the segment word). Accesses that do not come from a ModR/M
 * operand (code fetch, stack, string instructions, XLAT) have core.ea_seg set
 * to CORE_EA_NONE and are not checked here.
 *
 * A violation throws CoreSegLimitFault, which the core loop catches and turns
 * into #SS(0) for the stack segment or #GP(0) otherwise, with EIP still at
 * the start of the instruction. Real mode and V86 mode use the limits held
 * in the segment descriptor cache (64KB, or 4GB after "unreal" mode).
 *
 * A limit of EANoSegmentLimitMagic (FFFFFFFFh) turns the check off, as
 * table_ea.h explains: a 386 with a 4GB segment does not
 * fault an access that wraps past FFFFFFFFh. The Pentium does fault a data
 * access there (CPU_SegLimitWrapFaults); the stack check keeps the 386 rule.
 *
 * The full core (core_full) uses Core_SegLimitCheck with the segment it
 * records in inst.rm_seg, and defines SEGLIMIT_NO_CORE_STRUCT.
 *
 * Controlled by the "segment limits" setting (do_seg_limits). */

#define CORE_EA_NONE		0xFFu

/* same definition as in core_normal/helpers.h, which is included later.
 * A core that does not define CPU_CORE (the full core) defines it before this file */
#ifndef EANoSegmentLimitMagic
#define EANoSegmentLimitMagic 0xFFFFFFFFul
#endif

/* The exception for a limit violation in segment register s. The 286 has only INT 13 for this in real
 * mode, also for the stack segment (checked on a real one). */
#if CPU_CORE == CPU_ARCHTYPE_286
#define CORE_LIMIT_FAULT_VECTOR(s)	(((s) == ss && cpu.pmode) ? EXCEPTION_SS : EXCEPTION_GP)
#else
#define CORE_LIMIT_FAULT_VECTOR(s)	(((s) == ss) ? EXCEPTION_SS : EXCEPTION_GP)
#endif

struct CoreSegLimitFault {
	unsigned int vector;
};

#if defined(__GNUC__)
# define CORE_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
# define CORE_NOINLINE __declspec(noinline)
#else
# define CORE_NOINLINE
#endif

/* check an access of size bytes at linear address lin through segment register seg (CORE_EA_NONE: no check),
 * a write if write is set; the comparison itself stays out of line, so it is not expanded at every operand
 * access of the core loop. An expand-down segment ends at FFFFh unless its B bit is set; in protected mode
 * a write through a code or read-only data segment and a read through an execute-only code segment raise
 * #GP(0) as well. */
static CORE_NOINLINE void Core_SegLimitCheckSlow(const uint8_t seg,const PhysPt lin,const uint32_t size,const bool write) {
	const SegNames s = (SegNames)seg;
	const uint32_t off = (uint32_t)(lin - SegPhys(s));
	const uint64_t last = (uint64_t)off + (uint64_t)size - 1ull;
	const uint32_t lim = (uint32_t)SegLimit(s);
	bool bad;

	if (Segs.expanddown[s])
		bad = (off <= lim && lim != 0) || last > CPU_SegExpandDownTop(s);	/* limit 0: see the note in table_ea.h */
	else
		bad = last > (uint64_t)lim && (lim != (uint32_t)EANoSegmentLimitMagic || CPU_SegLimitWrapFaults());
	if (!bad && cpu.pmode && !(reg_flags & FLAG_VM) && CPU_SegTypeFaults(s,write)) {
		CoreSegLimitFault f;
		f.vector = EXCEPTION_GP;
		throw f;
	}

	if (GCC_UNLIKELY(bad)) {
		CoreSegLimitFault f;
		f.vector = CORE_LIMIT_FAULT_VECTOR(s);
		throw f;
	}
}

static INLINE void Core_SegLimitCheck(const uint8_t seg,const PhysPt lin,const uint32_t size,const bool write=false) {
	if (seg != CORE_EA_NONE && do_seg_limits) {
		/* inline: an expand-up segment, the access inside the limit and allowed by the type */
		const SegNames s = (SegNames)seg;
		if (GCC_LIKELY(!Segs.expanddown[s] &&
			(uint64_t)(uint32_t)(lin - SegPhys(s)) + (uint64_t)(size - 1u) <= (uint64_t)(uint32_t)SegLimit(s) &&
			(!cpu.pmode || (reg_flags & FLAG_VM) || !CPU_SegTypeFaults(s,write))))
			return;
		Core_SegLimitCheckSlow(seg,lin,size,write);
	}
}

/* FPU memory operands (ESC 0-7, ModR/M below C0h): the whole operand (size from FPU_EAOperandSize,
 * fpu.h) is checked before the FPU instruction runs, so a fault leaves the FPU state unchanged.
 * FISTTP only exists for CPU_ARCHTYPE_EXPERIMENTAL (as in fpu.cpp). */
static INLINE void Core_FPUSegLimitCheck(const uint8_t seg,const unsigned int code,const uint8_t rm,const PhysPt lin,const bool op16) {
	if (seg == CORE_EA_NONE || !do_seg_limits) return;
	bool write;
	const uint32_t size = FPU_EAOperandSize(code,(rm >> 3u) & 7u,op16,CPU_ArchitectureType == CPU_ARCHTYPE_EXPERIMENTAL,write);
	if (size != 0u) Core_SegLimitCheck(seg,lin,size,write);
}

#ifndef SEGLIMIT_NO_CORE_STRUCT
/* normal core variants: the EA functions record the segment in core.ea_seg */
#define EA_SEG_DS		core.ea_seg=(uint8_t)core.base_val_ds;
#define EA_SEG_SS		core.ea_seg=(uint8_t)core.base_val_ss;

#define CORE_EA_LIMIT_CHECK
static INLINE void Core_EALimitCheck(const PhysPt lin,const uint32_t size,const bool write=false) {
	Core_SegLimitCheck(core.ea_seg,lin,size,write);
}

#define CORE_FPU_EA_LIMIT_CHECK
static INLINE void Core_FPUEALimitCheck(const unsigned int code,const uint8_t rm,const PhysPt lin,const bool op16) {
	Core_FPUSegLimitCheck(core.ea_seg,code,rm,lin,op16);
}
#endif

/* Stack limit checks for the PUSH/POP type accesses of the instructions this
 * core executes itself (pushes done by CPU_Interrupt and the far control
 * transfers in cpu.cpp are not checked here). The upper bound of an
 * expand-down stack segment comes from its B bit (cpu.stack.big). */
static INLINE void Core_StackLimitCheck(const uint32_t off,const uint32_t size) {
	if (do_seg_limits) {
		const uint64_t last = (uint64_t)off + (uint64_t)size - 1ull;
		const uint32_t lim = (uint32_t)SegLimit(ss);
		bool bad;

		if (Segs.expanddown[ss])
			bad = (off <= lim && lim != 0) || last > (cpu.stack.big ? 0xFFFFFFFFull : 0xFFFFull);
		else
			bad = last > (uint64_t)lim && lim != (uint32_t)EANoSegmentLimitMagic;

		if (GCC_UNLIKELY(bad)) {
			CoreSegLimitFault f;
			f.vector = CORE_LIMIT_FAULT_VECTOR(ss);
			throw f;
		}
	}
}

#if CPU_CORE == CPU_ARCHTYPE_286
/* the instructions that pop n words through cpu.cpp (POP Sreg, POPF, RETF, IRET) */
static INLINE void Core_StackPopCheck286(const unsigned int n) {
	for (unsigned int i=0;i < n;i++) Core_StackLimitCheck((uint32_t)((reg_esp + i*2u) & cpu.stack.mask),2u);
}
/* ENTER: the pushes and the reads of the frame pointers. Only an odd SP or BP can get to a word at FFFFh. */
static INLINE void Core_EnterCheck286(const unsigned int level) {
	if (!((reg_sp | reg_bp) & 1u)) return;
	for (unsigned int i=0;i <= level;i++) {
		Core_StackLimitCheck((uint32_t)((reg_esp - 2u - i*2u) & cpu.stack.mask),2u);
		if (i != 0 && i < level) Core_StackLimitCheck((uint32_t)((reg_ebp - i*2u) & cpu.stack.mask),2u);
	}
}
#define STACK_POP_CHECK_286(n)	Core_StackPopCheck286(n)
#endif

static INLINE void Core_Push16(const uint16_t v) {
	Core_StackLimitCheck((uint32_t)((reg_esp - 2u) & cpu.stack.mask),2u);
	CPU_Push16(v);
}

static INLINE void Core_Push32(const uint32_t v) {
	Core_StackLimitCheck((uint32_t)((reg_esp - 4u) & cpu.stack.mask),4u);
	CPU_Push32(v);
}

static INLINE uint16_t Core_Pop16(void) {
	Core_StackLimitCheck((uint32_t)(reg_esp & cpu.stack.mask),2u);
	return CPU_Pop16();
}

static INLINE uint32_t Core_Pop32(void) {
	Core_StackLimitCheck((uint32_t)(reg_esp & cpu.stack.mask),4u);
	return CPU_Pop32();
}
