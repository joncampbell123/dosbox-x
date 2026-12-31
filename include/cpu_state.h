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

#ifndef DOSBOX_CPU_STATE_H
#define DOSBOX_CPU_STATE_H

#include <stdint.h>
#include <string>
#include "cpu.h"

/* The complete architectural state of the emulated x86 CPU, in a form that does not depend on
 * how DOSBox-X keeps it, for moving the state between the emulated CPU cores and a hardware
 * virtualization core (KVM). The fields follow what KVM takes (kvm_regs, kvm_sregs, kvm_fpu,
 * kvm_debugregs and MSRs) without depending on Linux headers.
 *
 * DOSBox-X does not keep the access rights of a segment register's descriptor cache, so
 * CPU_GetFullState() builds them from what it does keep (CPL, code and stack size, expand-down)
 * and, in protected mode, from the descriptor tables. CPU_SetFullState() takes only what
 * DOSBox-X keeps. */

struct CPU_FullSegment {
	uint16_t	selector;
	uint32_t	base;
	uint32_t	limit;		/* in bytes, after granularity */
	uint8_t		type;		/* descriptor type, 4 bits */
	uint8_t		dpl;
	bool		s;		/* code or data (not system) segment */
	bool		present;
	bool		db;		/* default operation size / big */
	bool		g;		/* granularity, set when limit > 0xFFFFF */
	bool		avl;
	bool		unusable;	/* null selector in protected mode, or no LDT/TSS loaded */
};

struct CPU_FullTable {
	uint32_t	base;
	uint16_t	limit;
};

struct CPU_FullState {
	/* general registers, in REGI_ order */
	uint32_t	eax,ecx,edx,ebx,esp,ebp,esi,edi;
	uint32_t	eip;
	uint32_t	eflags;

	/* segment registers, indexed by SegNames (es,cs,ss,ds,fs,gs) */
	CPU_FullSegment	seg[6];
	CPU_FullSegment	tr,ldt;
	CPU_FullTable	gdt,idt;

	uint32_t	cr0,cr2,cr3,cr4;
	uint8_t		cpl;
	uint32_t	dr[8];

	/* x87 and SSE state, as FXSAVE stores it */
	uint16_t	fcw,fsw;
	uint8_t		ftw;		/* abridged tag: bit n set = physical register n not empty */
	uint8_t		st[8][10];	/* ST(0)-ST(7), 80-bit */
	uint8_t		xmm[8][16];
	uint32_t	mxcsr;

	/* model specific registers */
	uint32_t	sysenter_cs,sysenter_esp,sysenter_eip;
	bool		nxe;		/* EFER.NXE */
	uint64_t	pat;		/* page attribute table, only cputype=pentium_4, opteron and core_i7 can change it */

	/* cputype=opteron and core_i7 only */
	bool		sce,lme;	/* EFER.SCE, EFER.LME */
	uint64_t	star,lstar,cstar,sfmask,kernel_gs_base,tsc_aux;
};

/* What the CPU state has in long mode (cputype=opteron, core_i7) and the rest of DOSBox-X cannot hold. While 'active' is
 * set, this is the state that counts: the registers, segments and tables are here in their full size, and the 32-bit ones
 * (CPU_FullState and what it is made from) are the low halves, for reading only. Compatibility mode is long mode too. */
struct CPU_LongSegment {
	uint64_t	base;
	uint32_t	limit;		/* in bytes, after granularity */
	uint16_t	selector;
	uint8_t		type;		/* descriptor type, 4 bits */
	uint8_t		dpl;
	uint8_t		s,present,db,l,g,avl,unusable;
	uint8_t		padding;
};

struct CPU_LongState {
	uint64_t	active;		/* bit 0: EFER.LMA, bit 1: CPU_LONG_HALTED */
	uint64_t	reg[16];	/* RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8-R15. R8-R15 stay when the CPU leaves long mode:
				 * the loader of 64-bit Windows Vista needs that for its BIOS calls */
	uint64_t	rip,rflags;
	CPU_LongSegment	seg[6];		/* indexed by SegNames */
	CPU_LongSegment	tr,ldt;
	uint64_t	gdt_base,idt_base;
	uint32_t	gdt_limit,idt_limit;
	uint64_t	cr0,cr2,cr3,cr4,cr8;
	uint64_t	dr[4];
	uint64_t	sysenter_esp,sysenter_eip;
	uint8_t		xmm[8][16];	/* XMM8-XMM15. These stay when the CPU leaves long mode */
};
extern CPU_LongState cpu_long;
#define CPU_LONG_HALTED	2u		/* the 64-bit core waits for an interrupt after HLT */

/* Long mode can be used: cputype=opteron, and with core=kvm the host has it. The guest sees it in CPUID then */
extern bool CPU_HasLongMode;
bool CPU_CanHaveLongMode(void);		/* the CPU type and the settings allow it */

/* The guest switched paging on with EFER.LME set while DOSBox-X ran it: the state as it is, but in long mode */
void CPU_EnterLongMode(void);
/* The guest switched paging off in compatibility mode: back to 32-bit protected mode. Without the decoder */
void CPU_LeaveLongMode(void);

/* The 64-bit core (core_long.cpp). cpudecoder is this while the guest is in long mode, whatever [cpu] core selects, except
 * with the KVM core. */
Bits CPU_Core_Long_Run(void);
void CPU_LongStep(void);			/* one instruction, for the KVM core. The state has to be here (CPU_SyncState()) */
Bits CPU_LongRun(void);			/* a time slice, for the KVM core while the debugger has to see each instruction */
void CPU_LongDebugException(uint32_t dr6);	/* #DB, for the KVM core */
bool CPU_LongUndo3DNow(void);			/* at the guest's #UD handler, for the KVM core: if the instruction is a 3DNow! one, back to
						 * before it. The state has to be here */
void CPU_LongInterrupt(uint8_t num);		/* from the PIC, or an NMI */
CPU_Decoder *CPU_LongOuterCore(void);		/* cpudecoder, or what it is outside of long mode */
void CPU_LongCheckCore(void);			/* in long mode: make cpudecoder the 64-bit core, if it is not the KVM core */

void CPU_GetFullState(CPU_FullState &state);
void CPU_SetFullState(const CPU_FullState &state);

/* Implemented by the FPU, used by the above */
void FPU_GetFullState(CPU_FullState &state);
void FPU_SetFullState(const CPU_FullState &state);

/* Debugging aids: describe the state, and check that CPU_SetFullState(CPU_GetFullState())
 * leaves DOSBox-X's own CPU state as it was. The check returns false and describes each
 * difference in 'report' if it does not. */
std::string CPU_FullStateToString(const CPU_FullState &state);
bool CPU_FullStateRoundTripCheck(std::string &report);

#endif
