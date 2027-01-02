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

#ifndef DOSBOX_PIC_H
#define DOSBOX_PIC_H

#include "dosbox.h"

/* CPU Cycle Timing */
extern cpu_cycles_count_t CPU_Cycles;
extern cpu_cycles_count_t CPU_CycleLeft;
extern cpu_cycles_count_t CPU_CycleMax;

typedef void (PIC_EOIHandler) (void);
typedef void (* PIC_EventHandler)(Bitu val);

enum PIC_irq_hacks {
	PIC_irq_hack_none=0,		        // dispatch IRQ normally
	PIC_irq_hack_cs_equ_ds=(1u<<0u)		// do not fire IRQ unless segment registers in the CPU are DS == CS
        //    explanation: a handful of games and demos have Sound Blaster interrupt service
        //    routines that assume DS == CS and they make no attempt to reload DS to refer
        //    to local variables properly. eventually these programs crash or malfunction
        //    because sooner or later, the ISR is called with CS != DS. This hack can be
        //    used to prevent those games/demos from crashing.
};

extern unsigned int PIC_IRQ_hax[16];

void PIC_Set_IRQ_hack(int IRQ,unsigned int hack);
unsigned int PIC_parse_IRQ_hack_string(const char *str);

extern Bitu PIC_IRQCheck;
extern Bitu PIC_Ticks;

#if defined(HAS_LONG_DOUBLE)
typedef long double pic_tickindex_t;
# define pic_tickfmod fmodl
#else
typedef double pic_tickindex_t;
# define pic_tickfmod fmod
#endif

pic_tickindex_t PIC_GetCurrentEventTime(void);

static INLINE pic_tickindex_t PIC_TickIndex(void) {
	return ((pic_tickindex_t)(CPU_CycleMax-CPU_CycleLeft-CPU_Cycles)) / ((pic_tickindex_t)CPU_CycleMax);
}

static INLINE Bits PIC_TickIndexND(void) {
	return CPU_CycleMax-CPU_CycleLeft-CPU_Cycles;
}

static INLINE Bits PIC_MakeCycles(const pic_tickindex_t amount) {
	return (Bits)((pic_tickindex_t)CPU_CycleMax * amount);
}

static INLINE pic_tickindex_t PIC_FullIndex(void) {
	return (pic_tickindex_t)PIC_Ticks + PIC_TickIndex();
}

void PIC_ActivateIRQ(Bitu irq);
void PIC_DeActivateIRQ(Bitu irq);

/* Interrupt lines that several devices share, as the INTx# lines of PCI: the line is up as long as one of them holds
 * it. The devices are known by a number of their own. A device calls it with its own level, as often as it likes. */
enum {
	PIC_LINE_ACPI_SCI=0,
	PIC_LINE_NE2000,
	PIC_LINE_SCSI,
	PIC_LINE_AUDIOPCI,
	PIC_LINE_EMU10K1,
	PIC_LINE_AC97,
	PIC_LINE_HDAUDIO,
	PIC_LINE_AHCI,
	PIC_LINE_USB1,		/* and the second USB controller */
	PIC_LINE_USB2,
	PIC_LINE_ASPI		/* the SCSI card for the ASPI manager (aspi.cpp) */
};
void PIC_SetIRQLine(Bitu irq,unsigned int device,bool level);
/* after a save state load: what the device holds, the PIC itself has its state already */
void PIC_RestoreIRQLine(Bitu irq,unsigned int device,bool level);
void PIC_EdgeTrigger(Bitu irq,bool set=true);
void PIC_SetLevelTriggered(unsigned int irq); /* ELCR, for the BIOS */

void PIC_runIRQs(void);
bool PIC_CanDeliverIRQ(Bitu irq);	/* requested, and PIC_runIRQs() would deliver it or one that comes before it */
bool PIC_RunQueue(void);

//Delay in milliseconds
void PIC_AddEvent(PIC_EventHandler handler,pic_tickindex_t delay,Bitu val=0);
void PIC_RemoveEvents(PIC_EventHandler handler);
void PIC_RemoveSpecificEvents(PIC_EventHandler handler, Bitu val);

void PIC_SetIRQMask(Bitu irq, bool masked);

/* Host time accounting, for a CPU core that runs guest code for an amount of host time
 * instead of counting instructions (a hardware virtualization core such as KVM).
 *
 * Emulated time stays in cycles as usual: CPU_CycleMax per emulated millisecond, and
 * CPU_Cycles until the next PIC event. Such a core counts one cycle per nanosecond of host
 * time the guest runs. It runs the guest for PIC_HostTimeBudget() nanoseconds (what the
 * remaining CPU_Cycles stand for), and on every return from the guest calls
 * PIC_HostTimeAccount() before anything else, so that the host time used is charged to
 * CPU_Cycles and devices see the current time.
 *
 * CPU_CycleMax is then the guest execution time per emulated millisecond in nanoseconds:
 * cycles=max adjusts it to the host time that device emulation leaves over, and a fixed
 * cycles count throttles the guest to that many nanoseconds per emulated millisecond. Above
 * 1000000 a cycle is less than a nanosecond, so that an emulated millisecond never takes more
 * than a host millisecond of guest execution. */
unsigned int PIC_MaskedRequests(void);		/* IRQs requested that only the PIC masks hold back, one bit each */
uint64_t PIC_HostTimeNow(void);			/* KVM: monotonic host time in nanoseconds */
uint64_t PIC_HostTimeMark(void);		/* KVM: count host time from now (before running the guest),
						   return now */
cpu_cycles_count_t PIC_HostTimeAccount(uint64_t overhead_ns = 0);
						/* KVM: charge the host nanoseconds since the mark, less
						   overhead_ns that were not guest execution (going into and
						   out of the guest), to CPU_Cycles, move the mark to now,
						   return the cycles charged */
uint64_t PIC_HostTimeBudget(void);		/* KVM: host nanoseconds the remaining CPU_Cycles stand for */
#endif
