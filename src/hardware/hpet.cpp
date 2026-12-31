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

/* HPET, the High Precision Event Timer (IA-PC HPET specification 1.0a): a counter that never stops and three comparators
 * with interrupts, in memory at FED00000h. As in Intel's ICH: 14.31818 MHz, 64 bits, timer 0 has 64 bits and can be
 * periodic, timers 1 and 2 have 32 bits. The guest finds it in the ACPI tables (bios.cpp).
 *
 * The interrupts go to the pins 20 to 23 of the I/O APIC, or with the "legacy replacement" to IRQ 0 (timer 0) and IRQ 8
 * (timer 1), where the PIT and the RTC then have none: see hpet_legacy in timer.cpp and cmos.cpp. Without an I/O APIC only
 * the latter is there. It cannot send messages to the local APIC directly ("FSB interrupts").
 *
 * The counter follows the emulated time, like the PIT and the ACPI timer. */

#include <string.h>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "setup.h"
#include "control.h"
#include "apic.h"
#include "hpet.h"

#include <algorithm>
#include <istream>
#include <ostream>

bool hpet_present = false;
bool hpet_legacy = false;

#define TIMERS		3u
#define CLOCK_KHZ	14318.18	/* ticks per millisecond, HPET_CLOCK_FS each */

#define CONF_ENABLE	1u
#define CONF_LEGACY	2u

#define TN_LEVEL	0x02u
#define TN_INT_ENABLE	0x04u
#define TN_PERIODIC	0x08u
#define TN_PERIODIC_CAP	0x10u
#define TN_64BIT_CAP	0x20u
#define TN_VALUE_SET	0x40u
#define TN_32BIT	0x100u
#define TN_ROUTE	0x3E00u
#define IOAPIC_ROUTES	0x00F00000u	/* pins 20 to 23, which no other device has */

static struct HPET {
	uint32_t	config,status;
	uint64_t	counter;		/* when it was started, or where it stands */
	double		started;		/* emulated time in milliseconds */
	struct {
		uint32_t	config;
		uint64_t	comparator,period;	/* period: the last value that was written */
		uint64_t	due;		/* the full count that the event waits for */
	} t[TIMERS];
} hpet;

static MEM_Callout_t hpet_mem = MEM_Callout_t_none;

static uint64_t counter_now(void) {
	if (!(hpet.config & CONF_ENABLE)) return hpet.counter;
	const double ms = (double)PIC_FullIndex() - hpet.started;
	return hpet.counter + (ms > 0 ? (uint64_t)(ms * CLOCK_KHZ) : 0u);
}

static inline bool is_32bit(const unsigned int n) {
	return n != 0 || (hpet.t[n].config & TN_32BIT) != 0;
}

/* ---- interrupts ---- */

/* the I/O APIC pin of a timer, or the IRQ with the legacy replacement. False if it has none. */
static bool route(const unsigned int n,unsigned int &irq,bool &pin) {
	pin = !(hpet_legacy && n < 2);
	irq = pin ? (hpet.t[n].config & TN_ROUTE) >> 9u : n == 0 ? 0u : 8u;
	return !pin || (apic_present && (IOAPIC_ROUTES & (1u << irq)) != 0);
}

/* two timers can have the same pin: it stays up for the other one */
static bool pin_in_use(const unsigned int pin) {
	for (unsigned int n=0;n < TIMERS;n++) {
		unsigned int i; bool p;
		if ((hpet.status & (1u << n)) && (hpet.t[n].config & TN_INT_ENABLE) && route(n,i,p) && p && i == pin) return true;
	}
	return false;
}

static void lower(const unsigned int n) {
	unsigned int irq; bool pin;
	if (!route(n,irq,pin)) return;
	if (!pin) PIC_DeActivateIRQ(irq);
	else if (!pin_in_use(irq)) IOAPIC_Lower(irq);
}

static void raise(const unsigned int n) {
	unsigned int irq; bool pin;
	if (!route(n,irq,pin)) return;
	if (!pin) {
		PIC_DeActivateIRQ(irq);	/* an edge each time */
		PIC_ActivateIRQ(irq);
	}
	else {
		IOAPIC_Raise(irq);
		if (!(hpet.t[n].config & TN_LEVEL)) IOAPIC_Lower(irq);
	}
}

/* ---- comparators ---- */

static void HPET_TimerEvent(Bitu val);

static void schedule(const unsigned int n,const uint64_t now) {
	/* from time to time also without a match, for the precision of the event queue */
	const double ms = (double)(hpet.t[n].due - now) / CLOCK_KHZ;
	PIC_AddEvent(HPET_TimerEvent,(pic_tickindex_t)(std::min)(ms,1000.0),n);
}

/* wait for the next match after the count "now" */
static void arm(const unsigned int n) {
	auto &t = hpet.t[n];
	PIC_RemoveSpecificEvents(HPET_TimerEvent,n);
	if (!(hpet.config & CONF_ENABLE)) return;

	const uint64_t now = counter_now();
	if (is_32bit(n)) {
		const uint32_t ahead = (uint32_t)t.comparator - (uint32_t)now;
		t.due = now + (ahead != 0 ? ahead : (uint64_t)0x100000000ull);
	}
	else {
		if (t.comparator <= now) return;	/* 64 bits do not wrap around */
		t.due = t.comparator;
	}
	schedule(n,now);
}

static void HPET_TimerEvent(Bitu val) {
	const unsigned int n = (unsigned int)val;
	if (n >= TIMERS || !(hpet.config & CONF_ENABLE)) return;
	auto &t = hpet.t[n];
	const uint64_t now = counter_now();

	if (now + 1u < t.due) {
		schedule(n,now);
		return;
	}

	if (t.config & TN_LEVEL) hpet.status |= 1u << n;
	if (t.config & TN_INT_ENABLE) raise(n);

	const uint64_t mask = is_32bit(n) ? 0xFFFFFFFFull : ~0ull;
	if ((t.config & TN_PERIODIC) && (t.period & mask) != 0) {
		const uint64_t period = t.period & mask;
		/* not more often than the emulator can handle: without the ones that have passed already */
		const uint64_t steps = now >= t.due ? (now - t.due) / period + 1u : 1u;
		t.due += steps * period;
		t.comparator = t.due & mask;
		schedule(n,now);
	}
	else if (is_32bit(n)) {
		t.due += 0x100000000ull;		/* again when the counter wraps around */
		schedule(n,now);
	}
}

/* ---- registers ---- */

static uint32_t timer_caps(const unsigned int n,const bool high) {
	if (high) return apic_present ? IOAPIC_ROUTES : 0u;
	return n == 0 ? (TN_PERIODIC_CAP | TN_64BIT_CAP) : 0u;
}

static uint32_t hpet_read(const unsigned int reg) {
	const bool high = (reg & 4u) != 0;
	uint64_t v = 0;

	if (reg >= 0x100 && reg < 0x100 + TIMERS * 0x20u) {
		const unsigned int n = (reg - 0x100u) >> 5u;
		switch (reg & 0x18u) {
			case 0x00: return high ? timer_caps(n,true) : (hpet.t[n].config | timer_caps(n,false));
			case 0x08: v = hpet.t[n].comparator; break;
			default: break;
		}
	}
	else switch (reg & ~4u) {
		case 0x000: v = ((uint64_t)HPET_CLOCK_FS << 32u) | HPET_ID; break;
		case 0x010: v = hpet.config; break;
		case 0x020: v = hpet.status; break;
		case 0x0F0: v = counter_now(); break;
		default: break;
	}
	return (uint32_t)(high ? (v >> 32u) : v);
}

static void set_half(uint64_t &r,const uint32_t v,const bool high) {
	r = high ? ((r & 0xFFFFFFFFull) | ((uint64_t)v << 32u)) : ((r & ~0xFFFFFFFFull) | v);
}

static void write_config(const uint32_t v) {
	const bool legacy = (v & (CONF_ENABLE | CONF_LEGACY)) == (CONF_ENABLE | CONF_LEGACY);

	hpet.counter = counter_now();
	hpet.started = (double)PIC_FullIndex();
	hpet.config = v & (CONF_ENABLE | CONF_LEGACY);
	if (legacy != hpet_legacy) {
		/* the lines have another owner now */
		PIC_DeActivateIRQ(0);
		PIC_DeActivateIRQ(8);
		hpet_legacy = legacy;
	}
	for (unsigned int n=0;n < TIMERS;n++) arm(n);
}

static void write_timer(const unsigned int n,const uint32_t v) {
	auto &t = hpet.t[n];
	const uint32_t writable = TN_LEVEL | TN_INT_ENABLE | TN_ROUTE | (n == 0 ? (TN_PERIODIC | TN_VALUE_SET | TN_32BIT) : 0u);
	const bool was_active = (hpet.status & (1u << n)) != 0 && (t.config & TN_INT_ENABLE) != 0;

	if (was_active) {	/* the interrupt may go to another place, or nowhere */
		hpet.status &= ~(1u << n);
		lower(n);
		hpet.status |= 1u << n;
	}
	t.config = v & writable;
	/* only the pins that it has: the guest sees that the others are not taken */
	if (!apic_present || !(IOAPIC_ROUTES & (1u << ((t.config & TN_ROUTE) >> 9u)))) t.config &= ~TN_ROUTE;
	if (!(t.config & TN_LEVEL)) hpet.status &= ~(1u << n);
	if ((hpet.status & (1u << n)) && (t.config & TN_INT_ENABLE)) raise(n);
	if (is_32bit(n)) t.comparator &= 0xFFFFFFFFull;
	arm(n);
}

static void write_comparator(const unsigned int n,const uint32_t v,const bool high) {
	auto &t = hpet.t[n];
	if (high && is_32bit(n)) return;
	/* Periodic: with "value set" it is the next match, too, otherwise only the new period */
	if (t.config & TN_PERIODIC) {
		set_half(t.period,v,high);
		if (!(t.config & TN_VALUE_SET)) return;
		if (high || is_32bit(n)) t.config &= ~TN_VALUE_SET;	/* it has got the whole value */
	}
	set_half(t.comparator,v,high);
	arm(n);
}

static void hpet_write(const unsigned int reg,const uint32_t v) {
	const bool high = (reg & 4u) != 0;

	if (reg >= 0x100 && reg < 0x100 + TIMERS * 0x20u) {
		const unsigned int n = (reg - 0x100u) >> 5u;
		if ((reg & 0x18u) == 0x08) write_comparator(n,v,high);
		else if ((reg & 0x1Cu) == 0) write_timer(n,v);
		return;
	}
	switch (reg) {
		case 0x010: write_config(v); break;
		case 0x020: {
			const uint32_t clear = hpet.status & v;
			hpet.status &= ~clear;
			for (unsigned int n=0;n < TIMERS;n++) {
				if (clear & (1u << n)) lower(n);
			}
			break;
		}
		case 0x0F0: case 0x0F4:
			hpet.counter = counter_now();
			hpet.started = (double)PIC_FullIndex();
			set_half(hpet.counter,v,high);
			for (unsigned int n=0;n < TIMERS;n++) arm(n);
			break;
		default:
			break;
	}
}

/* ---- memory mapped I/O ---- */

/* 32-bit registers, or the halves of 64-bit ones. Smaller reads get their part, smaller writes do nothing. */
class HPET_PageHandler : public PageHandler {
public:
	HPET_PageHandler() : PageHandler(PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override { return (uint8_t)rd(addr); }
	uint16_t readw(PhysPt addr) override { return (uint16_t)rd(addr); }
	uint32_t readd(PhysPt addr) override { return rd(addr); }
	void writeb(PhysPt addr,uint8_t val) override { (void)addr; (void)val; }
	void writew(PhysPt addr,uint16_t val) override { (void)addr; (void)val; }
	void writed(PhysPt addr,uint32_t val) override {
		if ((addr & 3u) == 0) hpet_write((unsigned int)addr & 0xFFFu,val);
	}
private:
	static uint32_t rd(PhysPt addr) {
		return hpet_read((unsigned int)addr & 0xFFCu) >> ((addr & 3u) * 8u);
	}
};

static HPET_PageHandler hpet_page_handler;

static PageHandler *HPET_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return hpet_present ? &hpet_page_handler : NULL;
}

static void install_mem(void) {
	if (hpet_mem == MEM_Callout_t_none) {
		if (!hpet_present) return;
		hpet_mem = MEM_AllocateCallout(MEM_TYPE_MB);
		if (hpet_mem == MEM_Callout_t_none) return;
	}
	MEM_CalloutObject *cb = MEM_GetCallout(hpet_mem);
	if (cb == NULL) return;
	cb->Uninstall();
	if (hpet_present) cb->Install(HPET_BASE >> 12u,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(1)),HPET_MemCallout);
	MEM_PutCallout(cb);
	PAGING_ClearTLB();
}

/* ---- reset ---- */

static void reset(void) {
	PIC_RemoveEvents(HPET_TimerEvent);
	if (apic_present) {
		for (unsigned int n=0;n < TIMERS;n++) {
			if (hpet.status & (1u << n)) { hpet.status &= ~(1u << n); lower(n); }
		}
	}
	memset(&hpet,0,sizeof(hpet));
	hpet_legacy = false;
	for (unsigned int n=0;n < TIMERS;n++) hpet.t[n].comparator = is_32bit(n) ? 0xFFFFFFFFull : ~0ull;
}

void HPET_PowerOff(void) {
	reset();
	hpet_present = false;
	install_mem();
}

void HPET_BIOSInit(const bool acpi) {
	reset();
	const bool wanted = static_cast<Section_prop *>(control->GetSection("dosbox"))->Get_bool("hpet");
	hpet_present = wanted && acpi;
	install_mem();
	if (hpet_present) LOG_MSG("HPET: at %08Xh",HPET_BASE);
	else if (wanted) LOG_MSG("HPET: not there, it needs ACPI");
}

/* ---- save states. The events are in the PIC's. ---- */

void *HPET_TimerEvent_PIC_Event = (void*)((uintptr_t)HPET_TimerEvent);

namespace {
class SerializeHPET : public SerializeGlobalPOD {
public:
	SerializeHPET() : SerializeGlobalPOD("HPET") {}

	bool optional() const override { return true; }

	/* from before there was an HPET: the guest does not know it */
	void missing() override { reset(); }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t head[2] = { version, (uint8_t)(hpet_present ? 1 : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (hpet_present) stream.write(reinterpret_cast<const char*>(&hpet),sizeof(hpet));
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[2] = { 0, 0 };
		HPET h;
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (!stream || head[0] != version) {
			LOG_MSG("HPET: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			missing();
			return;
		}
		if ((head[1] != 0) != hpet_present) {
			LOG_MSG("HPET: the machine of the save state %s an HPET, this one %s. The guest may not go on. See the setting \"hpet\"",
				head[1] ? "has" : "does not have",head[1] ? "does not" : "does");
			missing();
			return;
		}
		if (!hpet_present) return;
		stream.read(reinterpret_cast<char*>(&h),sizeof(h));
		if (!stream) {
			LOG_MSG("HPET: the save state is damaged, state not loaded");
			missing();
			return;
		}
		hpet = h;
		hpet_legacy = (hpet.config & (CONF_ENABLE | CONF_LEGACY)) == (CONF_ENABLE | CONF_LEGACY);
	}
} dummy_hpet;
}
