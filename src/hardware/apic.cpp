/*
 *  Copyright (C) 2002-2026  The DOSBox-X Team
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

/* The local APIC of the CPU and the I/O APIC (Intel 82093AA), for one CPU. 64-bit Windows does not run without them.
 *
 * A device raises its IRQ with PIC_ActivateIRQ() or PIC_SetIRQLine(). The line goes to the 8259 pair and to the pin of the
 * I/O APIC with the same number (IRQ 0: pin 2, since the 8259 pair itself is on pin 0). The I/O APIC looks up the vector in
 * the entry of the pin and sends it to the local APIC, which holds it in the IRR until nothing of the same or a higher
 * priority class is in service (ISR) and the task priority allows it. The CPU then takes it in PIC_runIRQs().
 *
 * The BIOS leaves "virtual wire" mode: the pins of the I/O APIC are masked, and the 8259 pair gets to the CPU through the
 * LINT0 input of the local APIC, which passes it on (delivery mode ExtINT). So everything that does not know the APIC works
 * as without it. A guest that uses it masks LINT0.
 *
 * The timer counts in emulated time. CR8 of 64-bit mode is the upper half of the task priority register: cpu_long.cr8 has
 * a copy, in all modes.
 *
 * PCI devices with message signaled interrupts send the vector themselves, see APIC_MSI().
 *
 * Not there: other CPUs (messages to them get lost), x2APIC, SMIs, and LINT1: an NMI goes to
 * the CPU directly. The polarity bits have no function, a line is on or off here. */

#include <math.h>
#include <string.h>
#include <algorithm>

#include "dosbox.h"
#include "cpu.h"
#include "cpu_state.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "setup.h"
#include "apic.h"

#include <istream>
#include <ostream>

bool CPU_CanHaveAPIC(void);
unsigned int CPU_APICVersion(void);
unsigned int CPU_PhysicalAddressBits(void);
void CPU_Raise_NMI(void);

bool apic_present = false;

#define BASE_BSP	0x100u		/* this is the CPU that starts the system */
#define BASE_ENABLE	0x800u

#define SVR_ENABLE	0x100u

/* entries of the local vector table and of the I/O APIC */
#define LVT_VECTOR	0xFFu
#define LVT_MODE	0x700u
#define LVT_LOGICAL	0x800u		/* I/O APIC and ICR: logical destination */
#define LVT_REMOTE_IRR	0x4000u		/* level: the CPU has it, and has not ended it yet */
#define LVT_LEVEL	0x8000u
#define LVT_MASKED	0x10000u
#define LVT_PERIODIC	0x20000u	/* timer */

#define MODE_FIXED	0x000u
#define MODE_LOWEST	0x100u
#define MODE_NMI	0x400u
#define MODE_INIT	0x500u
#define MODE_STARTUP	0x600u
#define MODE_EXTINT	0x700u

#define ESR_SEND_VECTOR	0x20u
#define ESR_RECV_VECTOR	0x40u
#define ESR_REGISTER	0x80u

enum { LVT_TIMER=0,LVT_LINT0,LVT_LINT1,LVT_ERROR,LVT_PERF,LVT_THERMAL,LVT_COUNT };
static const uint32_t lvt_bits[LVT_COUNT] = { 0x300FFu,0x1A7FFu,0x1A7FFu,0x100FFu,0x107FFu,0x107FFu };

static struct LocalAPIC {
	uint64_t	base;			/* the MSR */
	uint32_t	id,tpr,ldr,dfr,svr;
	uint32_t	isr[8],tmr[8],irr[8];
	uint32_t	esr,errors;		/* what the guest reads, and what came since it wrote to the register */
	uint32_t	icr[2];
	uint32_t	lvt[LVT_COUNT];
	uint32_t	timer_init,timer_div;	/* 380h, 3E0h */
	double		timer_start;		/* emulated time in milliseconds when the count began */
} lapic;

static struct IOAPIC {
	uint32_t	index,id;
	uint32_t	entry[IOAPIC_PINS][2];
	uint32_t	line;			/* one bit for each pin */
} ioapic;

static MEM_Callout_t lapic_mem = MEM_Callout_t_none,ioapic_mem = MEM_Callout_t_none;

static void APIC_TimerEvent(Bitu val);
static void IOAPIC_EndOfInterrupt(const uint8_t vector);
static void IOAPIC_CheckLevels(void);

/* ---- local APIC: priorities ---- */

static inline bool enabled(void) {
	return apic_present && (lapic.base & BASE_ENABLE) != 0;
}

/* enabled in the spurious interrupt vector register too, otherwise it takes no interrupts */
static inline bool accepting(void) {
	return enabled() && (lapic.svr & SVR_ENABLE) != 0;
}

static int highest(const uint32_t (&r)[8]) {
	for (int i=7;i >= 0;i--) {
		if (r[i] == 0) continue;
		int b = 31;
		while (!(r[i] & (1u << (unsigned int)b))) b--;
		return i * 32 + b;
	}
	return -1;
}

static inline void bit_set(uint32_t (&r)[8],const unsigned int n) { r[n >> 5u] |= 1u << (n & 31u); }
static inline void bit_clear(uint32_t (&r)[8],const unsigned int n) { r[n >> 5u] &= ~(1u << (n & 31u)); }
static inline bool bit_get(const uint32_t (&r)[8],const unsigned int n) { return (r[n >> 5u] >> (n & 31u)) & 1u; }

static uint32_t processor_priority(void) {
	const int v = highest(lapic.isr);
	const uint32_t in_service = v < 0 ? 0 : ((uint32_t)v & 0xF0u);
	return (lapic.tpr & 0xF0u) >= in_service ? lapic.tpr : in_service;
}

bool APIC_HasInterrupt(void) {
	if (!enabled()) return false;
	const int v = highest(lapic.irr);
	return v >= 0 && ((uint32_t)v & 0xF0u) > (processor_priority() & 0xF0u);
}

/* The CPU looks for an interrupt after the instruction that it runs now */
static void check_interrupt(void) {
	if (PIC_IRQCheck) return;
	if (!APIC_HasInterrupt()) return;
	if (CPU_Cycles > 0) {
		CPU_CycleLeft += CPU_Cycles;
		CPU_Cycles = 0;
	}
	PIC_IRQCheck = 1;
}

/* the 8259 pair may have waited for this */
static void check_pic(const bool before) {
	if (!before && APIC_PICConnected()) PIC_IRQCheck = 1;
}

int APIC_Acknowledge(void) {
	if (!APIC_HasInterrupt()) return -1;
	const unsigned int v = (unsigned int)highest(lapic.irr);
	bit_clear(lapic.irr,v);
	bit_set(lapic.isr,v);
	return (int)v;
}

bool APIC_PICConnected(void) {
	if (!enabled()) return true; /* the pins of the CPU are INTR and NMI then */
	if ((lapic.lvt[LVT_LINT0] & (LVT_MASKED | LVT_MODE)) == MODE_EXTINT) return true;
	return accepting() && (ioapic.entry[0][0] & (LVT_MASKED | LVT_MODE)) == MODE_EXTINT;
}

/* ---- local APIC: messages ---- */

static bool accept(const uint8_t vector,const bool level);

static void error(const uint32_t what) {
	lapic.errors |= what;
	if (!(lapic.lvt[LVT_ERROR] & LVT_MASKED)) {
		const uint8_t v = (uint8_t)lapic.lvt[LVT_ERROR];
		if (v >= 16) accept(v,false); /* one with a wrong vector would come back here */
	}
}

/* an interrupt with a vector. False if it gets lost */
static bool accept(const uint8_t vector,const bool level) {
	if (!accepting()) return false;
	if (vector < 16) {
		error(ESR_RECV_VECTOR);
		return false;
	}
	if (level) bit_set(lapic.tmr,vector);
	else bit_clear(lapic.tmr,vector);
	bit_set(lapic.irr,vector);
	check_interrupt();
	return true;
}

/* a message with this destination is for this CPU */
static bool is_destination(const uint8_t dest,const bool logical) {
	if (!logical) return dest == 0xFFu || dest == (uint8_t)(lapic.id >> 24u);
	const uint8_t ldr = (uint8_t)(lapic.ldr >> 24u);
	if (dest == 0xFFu) return true;
	if ((lapic.dfr >> 28u) == 0xFu) return (dest & ldr) != 0; /* flat */
	return (dest >> 4u) == (ldr >> 4u) && (dest & ldr & 0xFu) != 0; /* clusters */
}

/* false if it gets lost */
static bool message(const uint32_t mode,const uint8_t vector,const bool level) {
	switch (mode) {
		case MODE_FIXED:
		case MODE_LOWEST:
			return accept(vector,level);
		case MODE_NMI:
			if (!enabled()) return false;
			CPU_Raise_NMI();
			return true;
		default: /* SMI, INIT and start-up: for the CPUs that are not there */
			LOG(LOG_PIC,LOG_WARN)("APIC: message with delivery mode %u ignored",(unsigned int)(mode >> 8u));
			return false;
	}
}

/* interprocessor interrupt: there is only the CPU itself to get it */
static void send(void) {
	const uint32_t v = lapic.icr[0],mode = v & LVT_MODE;
	const uint8_t vector = (uint8_t)v;

	if ((mode == MODE_FIXED || mode == MODE_LOWEST) && vector < 16) {
		error(ESR_SEND_VECTOR);
		return;
	}
	if (mode == MODE_INIT && (v & 0xC000u) == LVT_LEVEL) return; /* INIT deassert */
	switch ((v >> 18u) & 3u) {
		case 0:
			if (!is_destination((uint8_t)(lapic.icr[1] >> 24u),(v & LVT_LOGICAL) != 0)) return;
			break;
		case 3: /* all but itself */
			return;
		default: /* itself, or all */
			break;
	}
	message(mode,vector,false);
}

/* Address: bits 12-19 the destination, bit 2 logical destination. Data: the vector and the delivery mode at the places of
 * the ICR. The messages of PCI devices are edge triggered. */
bool APIC_MSI(uint32_t address,uint16_t data) {
	if (!apic_present || (address >> 20u) != 0xFEEu) return false;
	if (!is_destination((uint8_t)(address >> 12u),(address & 4u) != 0)) return false;
	return message(data & LVT_MODE,(uint8_t)data,false);
}

static void end_of_interrupt(void) {
	const int v = highest(lapic.isr);
	if (v < 0) return;
	bit_clear(lapic.isr,(unsigned int)v);
	if (bit_get(lapic.tmr,(unsigned int)v)) IOAPIC_EndOfInterrupt((uint8_t)v);
	check_interrupt();
}

/* ---- local APIC: timer ---- */

/* the clock of the timer before the divider: 200 MHz as the HyperTransport clock of the Opteron, 100 MHz the bus clock */
static double timer_clock(void) {
	return CPU_IsOpteron() ? 200000.0 : 100000.0; /* per millisecond */
}

static double timer_period(void) {
	const unsigned int div = (((lapic.timer_div & 3u) | ((lapic.timer_div >> 1u) & 4u)) + 1u) & 7u;
	const double ms = (double)lapic.timer_init * (double)(1u << div) / timer_clock();
	/* not so many interrupts that the guest does nothing else */
	return (lapic.lvt[LVT_TIMER] & LVT_PERIODIC) ? (std::max)(ms,0.02) : ms;
}

static uint32_t timer_count(void) {
	if (lapic.timer_init == 0) return 0;
	const double period = timer_period();
	double gone = ((double)PIC_FullIndex() - lapic.timer_start) / period;
	if (gone < 0) gone = 0;
	if (gone >= 1.0) {
		if (!(lapic.lvt[LVT_TIMER] & LVT_PERIODIC)) return 0;
		gone -= floor(gone);
	}
	return (uint32_t)((double)lapic.timer_init * (1.0 - gone));
}

/* the event for the next interrupt of the timer */
static void timer_schedule(void) {
	PIC_RemoveEvents(APIC_TimerEvent);
	if (lapic.timer_init == 0 || (lapic.lvt[LVT_TIMER] & LVT_MASKED) || !accepting()) return;

	const double now = (double)PIC_GetCurrentEventTime(),period = timer_period();
	double next = lapic.timer_start + period;
	if (lapic.lvt[LVT_TIMER] & LVT_PERIODIC) {
		if (next <= now) next += ceil((now - next) / period) * period;
		if (next <= now) next += period;
	}
	else if (next < now) return; /* it has run out already */
	PIC_AddEvent(APIC_TimerEvent,next - now);
}

static void APIC_TimerEvent(Bitu val) {
	(void)val;
	if (!apic_present) return;
	if (lapic.lvt[LVT_TIMER] & LVT_PERIODIC) {
		lapic.timer_start = (double)PIC_GetCurrentEventTime();
		timer_schedule();
	}
	accept((uint8_t)lapic.lvt[LVT_TIMER],false);
}

/* ---- local APIC: registers ---- */

static uint32_t lapic_read(const unsigned int reg) {
	switch (reg) {
		case 0x020: return lapic.id;
		case 0x030: return CPU_APICVersion();
		case 0x080: return lapic.tpr;
		case 0x090: /* arbitration priority: nobody to arbitrate with */
		case 0x0A0: return processor_priority();
		case 0x0B0:
		case 0x0C0: return 0;
		case 0x0D0: return lapic.ldr;
		case 0x0E0: return lapic.dfr;
		case 0x0F0: return lapic.svr;
		case 0x100: case 0x110: case 0x120: case 0x130: case 0x140: case 0x150: case 0x160: case 0x170:
			return lapic.isr[(reg >> 4u) & 7u];
		case 0x180: case 0x190: case 0x1A0: case 0x1B0: case 0x1C0: case 0x1D0: case 0x1E0: case 0x1F0:
			return lapic.tmr[(reg >> 4u) & 7u];
		case 0x200: case 0x210: case 0x220: case 0x230: case 0x240: case 0x250: case 0x260: case 0x270:
			return lapic.irr[(reg >> 4u) & 7u];
		case 0x280: return lapic.esr;
		case 0x300: return lapic.icr[0];
		case 0x310: return lapic.icr[1];
		case 0x320: return lapic.lvt[LVT_TIMER];
		case 0x330: if (((CPU_APICVersion() >> 16u) & 0xFFu) >= 5u) return lapic.lvt[LVT_THERMAL]; break;
		case 0x340: return lapic.lvt[LVT_PERF];
		case 0x350: return lapic.lvt[LVT_LINT0];
		case 0x360: return lapic.lvt[LVT_LINT1];
		case 0x370: return lapic.lvt[LVT_ERROR];
		case 0x380: return lapic.timer_init;
		case 0x390: return timer_count();
		case 0x3E0: return lapic.timer_div;
		default: break;
	}
	error(ESR_REGISTER);
	return 0;
}

static void write_lvt(const unsigned int n,uint32_t v) {
	const bool pic = APIC_PICConnected();
	v &= lvt_bits[n];
	if (!(lapic.svr & SVR_ENABLE)) v |= LVT_MASKED;
	lapic.lvt[n] = v;
	if (n == LVT_TIMER) timer_schedule();
	else if (n == LVT_LINT0) check_pic(pic);
}

static void lapic_write(const unsigned int reg,const uint32_t v) {
	switch (reg) {
		case 0x020:
			lapic.id = v & (CPU_IsOpteron() || (CPU_APICVersion() & 0xFFu) >= 0x14u ? 0xFF000000u : 0x0F000000u);
			break;
		case 0x080:
			lapic.tpr = v & 0xFFu;
			cpu_long.cr8 = lapic.tpr >> 4u;
			check_interrupt();
			break;
		case 0x0B0: end_of_interrupt(); break;
		case 0x0D0: lapic.ldr = v & 0xFF000000u; break;
		case 0x0E0: lapic.dfr = v | 0x0FFFFFFFu; break;
		case 0x0F0: {
			const bool pic = APIC_PICConnected(),was = accepting();
			lapic.svr = v & 0x3FFu;
			if (!(lapic.svr & SVR_ENABLE)) {
				for (auto &e : lapic.lvt) e |= LVT_MASKED;
			}
			if (was != accepting()) {
				timer_schedule();
				IOAPIC_CheckLevels();
			}
			check_pic(pic);
			break;
		}
		case 0x280:
			lapic.esr = lapic.errors;
			lapic.errors = 0;
			break;
		case 0x300:
			lapic.icr[0] = v & 0xCCFFFu;
			send();
			break;
		case 0x310: lapic.icr[1] = v & 0xFF000000u; break;
		case 0x320: write_lvt(LVT_TIMER,v); break;
		case 0x330:
			if (((CPU_APICVersion() >> 16u) & 0xFFu) >= 5u) write_lvt(LVT_THERMAL,v);
			else error(ESR_REGISTER);
			break;
		case 0x340: write_lvt(LVT_PERF,v); break;
		case 0x350: write_lvt(LVT_LINT0,v); break;
		case 0x360: write_lvt(LVT_LINT1,v); break;
		case 0x370: write_lvt(LVT_ERROR,v); break;
		case 0x380:
			lapic.timer_init = v;
			lapic.timer_start = (double)PIC_FullIndex();
			timer_schedule();
			break;
		case 0x3E0: {
			/* the count goes on from where it is */
			const uint32_t count = timer_count();
			lapic.timer_div = v & 0xBu;
			if (count != 0) {
				lapic.timer_start = (double)PIC_FullIndex() - (1.0 - (double)count / (double)lapic.timer_init) * timer_period();
				timer_schedule();
			}
			break;
		}
		case 0x030: case 0x090: case 0x0A0: case 0x0C0: case 0x390: /* read only */
			break;
		default:
			if (reg < 0x100 || reg >= 0x280) error(ESR_REGISTER);
			break;
	}
}

void APIC_CR8Changed(void) {
	if (!apic_present || (lapic.tpr >> 4u) == (uint32_t)cpu_long.cr8) return;
	lapic.tpr = (uint32_t)cpu_long.cr8 << 4u;
	check_interrupt();
}

/* ---- I/O APIC ---- */

/* what the pin asks for goes to the local APIC */
static void ioapic_send(const unsigned int pin) {
	uint32_t &e = ioapic.entry[pin][0];
	const uint32_t mode = e & LVT_MODE;
	const bool level = (e & LVT_LEVEL) != 0 && (mode == MODE_FIXED || mode == MODE_LOWEST);

	if ((e & LVT_MASKED) || mode == MODE_EXTINT) return;
	if (level && (e & LVT_REMOTE_IRR)) return;
	if (!is_destination((uint8_t)(ioapic.entry[pin][1] >> 24u),(e & LVT_LOGICAL) != 0)) return;
	if (message(mode,(uint8_t)e,level) && level) e |= LVT_REMOTE_IRR;
}

static void IOAPIC_CheckLevels(void) {
	for (unsigned int pin=0;pin < IOAPIC_PINS;pin++) {
		if ((ioapic.line & (1u << pin)) && (ioapic.entry[pin][0] & LVT_LEVEL)) ioapic_send(pin);
	}
}

/* the CPU ended a level triggered interrupt: again if the device still wants something */
static void IOAPIC_EndOfInterrupt(const uint8_t vector) {
	for (unsigned int pin=0;pin < IOAPIC_PINS;pin++) {
		uint32_t &e = ioapic.entry[pin][0];
		if ((uint8_t)e != vector || !(e & LVT_REMOTE_IRR)) continue;
		e &= ~LVT_REMOTE_IRR;
		if (ioapic.line & (1u << pin)) ioapic_send(pin);
	}
}

static inline unsigned int irq_pin(const unsigned int irq) {
	return irq == 0 ? IOAPIC_PIN_IRQ0 : irq;
}

void IOAPIC_Raise(const unsigned int irq) {
	const unsigned int pin = irq_pin(irq);
	ioapic.line |= 1u << pin;
	/* also if the line was up already: ISA devices call this for each pulse (see PIC_ActivateIRQ()) */
	ioapic_send(pin);
}

void IOAPIC_Lower(const unsigned int irq) {
	ioapic.line &= ~(1u << irq_pin(irq));
}

static uint32_t ioapic_read(void) {
	switch (ioapic.index) {
		case 0: return ioapic.id;
		case 1: return ((IOAPIC_PINS - 1u) << 16u) | 0x11u;
		case 2: return ioapic.id; /* arbitration ID */
		default: break;
	}
	const unsigned int n = ioapic.index - 0x10u;
	return n < IOAPIC_PINS * 2u ? ioapic.entry[n >> 1u][n & 1u] : 0;
}

static void ioapic_write(const uint32_t v) {
	if (ioapic.index == 0) {
		ioapic.id = v & 0x0F000000u;
		return;
	}
	const unsigned int n = ioapic.index - 0x10u,pin = n >> 1u;
	if (n >= IOAPIC_PINS * 2u) return;
	if (n & 1u) {
		ioapic.entry[pin][1] = v & 0xFF000000u;
		return;
	}
	const bool pic = APIC_PICConnected();
	uint32_t &e = ioapic.entry[pin][0];
	e = (v & 0x1AFFFu) | (e & LVT_REMOTE_IRR);
	if (!(e & LVT_LEVEL)) e &= ~LVT_REMOTE_IRR; /* the way to get rid of it without an EOI */
	/* an edge while the pin was masked is lost, a level is still there */
	if ((e & LVT_LEVEL) && (ioapic.line & (1u << pin))) ioapic_send(pin);
	check_pic(pic);
}

/* ---- memory mapped I/O ---- */

/* The registers are 16 bytes apart and have 32 bits. Smaller reads get their part, smaller writes do nothing in the local
 * APIC; the index register of the I/O APIC may be written as a byte. */
class APIC_PageHandler : public PageHandler {
public:
	explicit APIC_PageHandler(const bool io) : PageHandler(PFLAG_NOCODE),io_apic(io) {}
	uint8_t readb(PhysPt addr) override { return (uint8_t)rd(addr); }
	uint16_t readw(PhysPt addr) override { return (uint16_t)rd(addr); }
	uint32_t readd(PhysPt addr) override { return rd(addr); }
	void writeb(PhysPt addr,uint8_t val) override { if (io_apic && (addr & 0xFFFu) == 0) ioapic.index = val; }
	void writew(PhysPt addr,uint16_t val) override { writeb(addr,(uint8_t)val); }
	void writed(PhysPt addr,uint32_t val) override {
		const unsigned int reg = (unsigned int)addr & 0xFFFu;
		if (reg & 15u) return;
		if (!io_apic) lapic_write(reg,val);
		else if (reg == 0) ioapic.index = val & 0xFFu;
		else if (reg == 0x10) ioapic_write(val);
	}
private:
	uint32_t rd(PhysPt addr) const {
		const unsigned int reg = (unsigned int)addr & 0xFF0u;
		if ((addr & 15u) > 3u) return 0;
		const uint32_t v = !io_apic ? lapic_read(reg) : reg == 0 ? ioapic.index : reg == 0x10 ? ioapic_read() : 0;
		return v >> ((addr & 3u) * 8u);
	}
	const bool	io_apic;
};

static APIC_PageHandler lapic_page_handler(false),ioapic_page_handler(true);

static PageHandler *LAPIC_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return enabled() ? &lapic_page_handler : NULL;
}
static PageHandler *IOAPIC_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return apic_present ? &ioapic_page_handler : NULL;
}

static void install(MEM_Callout_t &c,const bool on,const uint64_t base,MEM_CalloutHandler *handler) {
	if (c == MEM_Callout_t_none) {
		if (!on) return;
		c = MEM_AllocateCallout(MEM_TYPE_MB);
		if (c == MEM_Callout_t_none) return;
	}
	MEM_CalloutObject *cb = MEM_GetCallout(c);
	if (cb == NULL) return;
	cb->Uninstall();
	if (on) cb->Install((Bitu)(base >> 12u),MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(1)),handler);
	MEM_PutCallout(cb);
	PAGING_ClearTLB();
}

static void install_mem(void) {
	install(ioapic_mem,apic_present,IOAPIC_BASE,IOAPIC_MemCallout);
	install(lapic_mem,enabled(),lapic.base & ~(uint64_t)0xFFFu,LAPIC_MemCallout);
}

/* ---- APIC base MSR, CPUID ---- */

uint64_t APIC_GetBase(void) {
	return apic_present ? lapic.base : 0;
}

bool APIC_InCPUID(void) {
	return enabled();
}

/* as after a power-up, but not the MSR */
static void lapic_reset(void) {
	const uint64_t base = lapic.base;
	PIC_RemoveEvents(APIC_TimerEvent);
	memset(&lapic,0,sizeof(lapic));
	lapic.base = base;
	lapic.dfr = 0xFFFFFFFFu;
	lapic.svr = 0xFFu;
	for (auto &e : lapic.lvt) e = LVT_MASKED;
	cpu_long.cr8 = 0;
}

bool APIC_SetBase(const uint64_t v) {
	if (!apic_present) return true;
	if ((v & 0x6FFu) != 0 || (v >> CPU_PhysicalAddressBits()) != 0) return false;

	const bool pic = APIC_PICConnected();
	const uint64_t n = (v & ~(uint64_t)BASE_BSP) | BASE_BSP;
	if (n == lapic.base) return true;
	if (((n ^ lapic.base) & BASE_ENABLE) != 0) lapic_reset(); /* it has forgotten everything when it is enabled again */
	lapic.base = n;
	install_mem();
	check_pic(pic);
	return true;
}

/* ---- reset ---- */

/* what the BIOS leaves: virtual wire mode */
static void bios_state(void) {
	lapic.base = LAPIC_DEFAULT_BASE | BASE_BSP | BASE_ENABLE;
	lapic_reset();
	lapic.svr = SVR_ENABLE | 0x0Fu;
	lapic.lvt[LVT_LINT0] = MODE_EXTINT;
	lapic.lvt[LVT_LINT1] = MODE_NMI;

	const uint32_t line = ioapic.line; /* the devices have it */
	memset(&ioapic,0,sizeof(ioapic));
	ioapic.line = line;
	ioapic.id = IOAPIC_ID << 24u;
	for (auto &e : ioapic.entry) e[0] = LVT_MASKED;
	install_mem();
}

void APIC_PowerOff(void) {
	PIC_RemoveEvents(APIC_TimerEvent);
	apic_present = false;
	ioapic.line = 0;
	cpu_long.cr8 = 0;
	install_mem();
}

void APIC_BIOSInit(void) {
	apic_present = !IS_PC98_ARCH && CPU_CanHaveAPIC() && MEM_get_address_bits() >= 32;
	bios_state();
	if (apic_present) LOG_MSG("APIC: local APIC at %08Xh and I/O APIC at %08Xh",LAPIC_DEFAULT_BASE,IOAPIC_BASE);
}

/* ---- debugger ---- */

void APIC_LogState(void) {
	if (!apic_present) return;
	LOG_MSG("Local APIC: base=%09llx id=%08x tpr=%02x ppr=%02x svr=%03x ldr=%08x dfr=%08x esr=%02x icr=%08x:%08x, the 8259 pair is %sconnected",
		(unsigned long long)lapic.base,lapic.id,lapic.tpr,processor_priority(),lapic.svr,lapic.ldr,lapic.dfr,lapic.esr,lapic.icr[1],lapic.icr[0],
		APIC_PICConnected() ? "" : "not ");
	LOG_MSG("LVT: timer=%05x lint0=%05x lint1=%05x error=%05x perf=%05x thermal=%05x, timer count %08x of %08x, divide %x",
		lapic.lvt[LVT_TIMER],lapic.lvt[LVT_LINT0],lapic.lvt[LVT_LINT1],lapic.lvt[LVT_ERROR],lapic.lvt[LVT_PERF],lapic.lvt[LVT_THERMAL],
		timer_count(),lapic.timer_init,lapic.timer_div);
	for (unsigned int v=0;v < 256;v++) {
		if (bit_get(lapic.irr,v) || bit_get(lapic.isr,v))
			LOG_MSG("Vector %02x:%s%s%s",v,bit_get(lapic.irr,v) ? " requested" : "",bit_get(lapic.isr,v) ? " in service" : "",
				bit_get(lapic.tmr,v) ? " (level)" : "");
	}
	for (unsigned int pin=0;pin < IOAPIC_PINS;pin++) {
		const uint32_t *e = ioapic.entry[pin];
		if ((e[0] & LVT_MASKED) && !(ioapic.line & (1u << pin))) continue;
		LOG_MSG("I/O APIC pin %2u: vector %02x mode %u %s%s%s destination %02x%s%s",pin,e[0] & LVT_VECTOR,(e[0] & LVT_MODE) >> 8u,
			(e[0] & LVT_LEVEL) ? "level" : "edge",(e[0] & LVT_MASKED) ? " masked" : "",(e[0] & LVT_REMOTE_IRR) ? " in service" : "",
			e[1] >> 24u,(e[0] & LVT_LOGICAL) ? " (logical)" : "",(ioapic.line & (1u << pin)) ? ", line up" : "");
	}
}

/* ---- save states. The event of the timer is in the PIC's. ---- */

void *APIC_TimerEvent_PIC_Event = (void*)((uintptr_t)APIC_TimerEvent);

namespace {
class SerializeAPIC : public SerializeGlobalPOD {
public:
	SerializeAPIC() : SerializeGlobalPOD("APIC") {}

	bool optional() const override { return true; }

	/* from before there was an APIC: the guest uses the 8259 pair */
	void missing() override {
		if (apic_present) bios_state();
	}

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t head[2] = { version, (uint8_t)(apic_present ? 1 : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (!apic_present) return;
		stream.write(reinterpret_cast<const char*>(&lapic),sizeof(lapic));
		stream.write(reinterpret_cast<const char*>(&ioapic),sizeof(ioapic));
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[2] = { 0, 0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (!stream || head[0] != version) {
			LOG_MSG("APIC: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			missing();
			return;
		}
		if ((head[1] != 0) != apic_present) {
			LOG_MSG("APIC: the machine of the save state %s an APIC, this one %s. The guest may not go on. See the setting \"enable apic\"",
				head[1] ? "has" : "does not have",head[1] ? "does not" : "does");
			missing();
			return;
		}
		if (!head[1]) return;
		LocalAPIC l;
		IOAPIC io;
		stream.read(reinterpret_cast<char*>(&l),sizeof(l));
		stream.read(reinterpret_cast<char*>(&io),sizeof(io));
		if (!stream) {
			LOG_MSG("APIC: the save state is damaged, state not loaded");
			missing();
			return;
		}
		lapic = l;
		ioapic = io;
		cpu_long.cr8 = lapic.tpr >> 4u;
		install_mem();
	}
} dummy_apic;
}
