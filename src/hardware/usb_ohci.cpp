/*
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

/* USB 1.1 host controller with the Open Host Controller Interface (OHCI 1.0a): NEC uPD9210, [usb1] type=ohci.
 *
 * The registers are in memory. The guest links endpoint descriptors (ED, 16 bytes: device, endpoint, packet size, first
 * and last transfer, next ED) into lists: one for control, one for bulk transfers, and 32 periodic ones, of which each
 * frame of 1 ms uses the next, from the table in the communication area (HCCA). A transfer descriptor (TD, 16 bytes) has
 * the memory area, of up to two pages. The controller does one packet for an ED and goes on to the next one, until the
 * time of the frame is used up. A finished TD goes to the done queue, which is given to the guest at the start of a later
 * frame, with an interrupt.
 *
 * Not there: isochronous transfers (no device of this emulation has them), the legacy keyboard emulation and the system
 * management interrupt. */

#include <string.h>
#include <algorithm>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "pic.h"
#include "usb.h"

/* HcControl */
#define CTL_CBSR		0x003u		/* control transfers for each bulk transfer, less 1 */
#define CTL_PLE			0x004u		/* lists: periodic, isochronous, control, bulk */
#define CTL_IE			0x008u
#define CTL_CLE			0x010u
#define CTL_BLE			0x020u
#define CTL_HCFS		0x0C0u		/* state of the bus */
#define CTL_IR			0x100u		/* interrupts go to the SMM BIOS */
#define CTL_RWC			0x200u
#define HCFS_RESET		0x000u
#define HCFS_RESUME		0x040u
#define HCFS_OPERATIONAL	0x080u
#define HCFS_SUSPEND		0x0C0u

/* HcCommandStatus */
#define CMD_HCR			0x1u
#define CMD_CLF			0x2u		/* there is something in the control list */
#define CMD_BLF			0x4u

/* HcInterruptStatus */
#define INT_WDH			0x00000002u	/* the done queue was written */
#define INT_SF			0x00000004u	/* start of frame */
#define INT_RD			0x00000008u	/* resume */
#define INT_FNO			0x00000020u	/* bit 15 of the frame number changed */
#define INT_RHSC		0x00000040u	/* a port changed */
#define INT_MIE			0x80000000u
#define INT_ALL			0x0000007Fu

/* HcRhPortStatus */
#define PORT_CCS		0x00000001u	/* connected */
#define PORT_PES		0x00000002u	/* enabled */
#define PORT_PSS		0x00000004u	/* suspended */
#define PORT_PRS		0x00000010u	/* reset */
#define PORT_PPS		0x00000100u	/* power */
#define PORT_CSC		0x00010000u	/* and the changes */
#define PORT_PESC		0x00020000u
#define PORT_PSSC		0x00040000u
#define PORT_PRSC		0x00100000u
#define PORT_CHANGES		0x001F0000u

#define RHS_DRWE		0x00008000u	/* a new device wakes up the bus */

/* endpoint descriptor */
#define ED_SKIP			0x00004000u
#define ED_ISO			0x00008000u
#define ED_HALTED		0x1u
#define ED_CARRY		0x2u

/* condition codes */
#define CC_OK			0u
#define CC_STALL		4u
#define CC_NO_ANSWER		5u
#define CC_OVERRUN		8u
#define CC_UNDERRUN		9u

/* bytes a frame has room for, and what a transaction needs besides its data: 19 bulk packets of 64 bytes fit */
#define FRAME_BYTES		1500
#define PACKET_OVERHEAD		13
#define NAK_BYTES		8

class OHCI : public USBController {
public:
	OHCI(unsigned int index_,unsigned int irq_,unsigned int ports_) : USBController(index_,irq_,ports_) {}

	void reset(void) override;
	uint32_t read(unsigned int reg) override;
	void write(unsigned int reg,uint32_t v,uint32_t mask) override;
	void event(unsigned int kind) override;
	void state(USBState &s) override;
	void port_changed(unsigned int p) override;
	void update_irq(void) override;

private:
	enum Result { Empty, Idle, Moved, Full };

	bool port_enabled(unsigned int p) const override { return (port[p] & (PORT_PES | PORT_PSS | PORT_PRS)) == PORT_PES; }
	bool operational(void) const { return (control & CTL_HCFS) == HCFS_OPERATIONAL; }
	void soft_reset(void);
	void set_state(uint32_t to);
	void raise(uint32_t bits) { int_status |= bits; update_irq(); }
	void port_bits(unsigned int p,uint32_t changes);
	void frame(void);
	void done_queue(void);
	Result service_list(uint32_t head,uint32_t &current,uint32_t filled);
	Result service(uint32_t ed);
	void retire(uint32_t ed,uint32_t td,uint32_t next,bool toggle,uint32_t cc,unsigned int delay);

	uint32_t control,command,int_status,int_enable;
	uint32_t hcca,period_current,control_head,control_current,bulk_head,bulk_current,done_head;
	uint32_t fm_interval,fm_number,periodic_start,ls_threshold;
	bool fm_toggle;
	double frame_start;
	uint32_t rh_a,rh_b,rh_status;
	uint32_t port[USB_MAX_PORTS];
	uint32_t done_delay;		/* frames until the done queue is written, 7 = never */
	int budget;			/* bytes left in this frame */
};

USBController *USB_CreateOHCI(unsigned int index,unsigned int irq,unsigned int ports) {
	return new OHCI(index,irq,ports);
}

/* ---- interrupts, resets, ports ---- */

void OHCI::update_irq(void) {
	set_irq((int_enable & INT_MIE) && (int_status & int_enable & INT_ALL) && !(control & CTL_IR));
}

void OHCI::soft_reset(void) {
	unschedule(FRAME);
	command = int_status = int_enable = 0;
	hcca = period_current = control_head = control_current = bulk_head = bulk_current = done_head = 0;
	fm_interval = 0x2EDFu;
	fm_number = periodic_start = 0;
	ls_threshold = 0x628u;
	fm_toggle = false;
	frame_start = 0;
	done_delay = 7;
	budget = 0;
}

void OHCI::reset(void) {
	soft_reset();
	control = HCFS_RESET;
	rh_a = 0x01001200u | ports;		/* power is always on, no current protection, good after 2 ms */
	rh_b = rh_status = 0;
	for (unsigned int p=0;p < USB_MAX_PORTS;p++) {
		unschedule(PORT_RESET + p);
		unschedule(PORT_RESUME + p);
		port[p] = PORT_PPS;
		if (device[p] != NULL) {
			device[p]->bus_reset();
			port[p] |= PORT_CCS | PORT_CSC;
			int_status |= INT_RHSC;
		}
	}
	update_irq();
}

void OHCI::set_state(uint32_t to) {
	const uint32_t from = control & CTL_HCFS;

	control = (control & ~CTL_HCFS) | to;
	if (from == to) return;
	if (to == HCFS_OPERATIONAL) {
		done_delay = 7;
		frame_start = PIC_FullIndex();
		schedule(FRAME,1.0);
	}
	else unschedule(FRAME);
	if (to == HCFS_RESET) {
		for (unsigned int p=0;p < ports;p++) {
			unschedule(PORT_RESET + p);
			unschedule(PORT_RESUME + p);
			port[p] &= ~(PORT_PES | PORT_PSS | PORT_PRS);
			if (device[p] != NULL) device[p]->bus_reset();
		}
	}
	else if (to == HCFS_RESUME) {
		for (unsigned int p=0;p < ports;p++) {
			unschedule(PORT_RESUME + p);
			port[p] &= ~PORT_PSS;
		}
	}
}

void OHCI::port_bits(unsigned int p,uint32_t changes) {
	port[p] |= changes;
	raise(INT_RHSC);
}

void OHCI::port_changed(unsigned int p) {
	unschedule(PORT_RESET + p);
	unschedule(PORT_RESUME + p);
	uint32_t changes = PORT_CSC;
	if (port[p] & PORT_PES) changes |= PORT_PESC;
	port[p] &= ~(PORT_CCS | PORT_PES | PORT_PSS | PORT_PRS);
	if (device[p] != NULL) port[p] |= PORT_CCS;
	port_bits(p,changes);
	if ((control & CTL_HCFS) == HCFS_SUSPEND && (rh_status & RHS_DRWE)) {
		set_state(HCFS_RESUME);
		raise(INT_RD);
	}
}

/* ---- registers ---- */

uint32_t OHCI::read(unsigned int reg) {
	if (reg >= 0x54 && reg < 0x54 + ports * 4u) return port[(reg - 0x54) / 4u];
	switch (reg) {
		case 0x00: return 0x10;
		case 0x04: return control;
		case 0x08: return command;
		case 0x0C: return int_status;
		case 0x10:
		case 0x14: return int_enable;
		case 0x18: return hcca;
		case 0x1C: return period_current;
		case 0x20: return control_head;
		case 0x24: return control_current;
		case 0x28: return bulk_head;
		case 0x2C: return bulk_current;
		case 0x30: return done_head;
		case 0x34: return fm_interval;
		case 0x38: { /* bit times left in the frame */
			const uint32_t interval = fm_interval & 0x3FFFu;
			double part = operational() ? PIC_FullIndex() - frame_start : 0.0;
			part = (std::min)((std::max)(part,0.0),1.0);
			return (fm_toggle ? 0x80000000u : 0u) | (interval - (uint32_t)(part * interval));
		}
		case 0x3C: return fm_number;
		case 0x40: return periodic_start;
		case 0x44: return ls_threshold;
		case 0x48: return rh_a;
		case 0x4C: return rh_b;
		case 0x50: return rh_status;
		default: return 0;
	}
}

void OHCI::write(unsigned int reg,uint32_t v,uint32_t mask) {
	if (reg >= 0x54 && reg < 0x54 + ports * 4u) {
		const unsigned int n = (reg - 0x54) / 4u;
		uint32_t &p = port[n];

		p &= ~(v & PORT_CHANGES);
		if (v & 0x01u) p &= ~PORT_PES;		/* clear port enable */
		if (v & 0x02u) {
			if (p & PORT_CCS) p |= PORT_PES;
			else port_bits(n,PORT_CSC);
		}
		if (v & 0x04u) {
			if (p & PORT_CCS) p |= PORT_PSS;
			else port_bits(n,PORT_CSC);
		}
		if ((v & 0x08u) && (p & PORT_PSS)) schedule(PORT_RESUME + n,20.0);
		if (v & 0x10u) {
			if (!(p & PORT_CCS)) port_bits(n,PORT_CSC);
			else if (!(p & PORT_PRS)) {
				p |= PORT_PRS;
				unschedule(PORT_RESUME + n);
				device[n]->bus_reset();
				schedule(PORT_RESET + n,10.0);
			}
		}
		return;
	}

	const uint32_t bits = v & mask;
	auto pointer = [&](uint32_t &r,uint32_t used) { r = ((r & ~mask) | bits) & used; };
	switch (reg) {
		case 0x04: {
			const uint32_t to = (control & ~mask) | bits;
			control = (control & CTL_HCFS) | (to & 0x73Fu);
			set_state(to & CTL_HCFS);
			update_irq();
			break;
		}
		case 0x08:
			if (bits & CMD_HCR) {
				const uint32_t keep = control & (CTL_IR | CTL_RWC);
				soft_reset();
				control = keep | HCFS_SUSPEND;
				update_irq();
				break;
			}
			command |= bits & (CMD_CLF | CMD_BLF);
			break;
		case 0x0C: int_status &= ~bits; update_irq(); break;
		case 0x10: int_enable |= bits & (INT_MIE | 0x40000000u | INT_ALL); update_irq(); break;
		case 0x14: int_enable &= ~bits; update_irq(); break;
		case 0x18: pointer(hcca,0xFFFFFF00u); break;
		case 0x20: pointer(control_head,0xFFFFFFF0u); break;
		case 0x24: pointer(control_current,0xFFFFFFF0u); break;
		case 0x28: pointer(bulk_head,0xFFFFFFF0u); break;
		case 0x2C: pointer(bulk_current,0xFFFFFFF0u); break;
		case 0x34: pointer(fm_interval,0xFFFF3FFFu); break;
		case 0x40: pointer(periodic_start,0x3FFFu); break;
		case 0x44: pointer(ls_threshold,0xFFFu); break;
		case 0x48: rh_a = (rh_a & ~(mask & 0xFF001B00u)) | (bits & 0xFF001B00u); break;
		case 0x4C: pointer(rh_b,0xFFFFFFFFu); break;
		case 0x50:
			if (bits & RHS_DRWE) rh_status |= RHS_DRWE;
			if (bits & 0x80000000u) rh_status &= ~RHS_DRWE;
			break;
		default: break;
	}
}

/* ---- frames ---- */

void OHCI::event(unsigned int kind) {
	if (kind == FRAME) {
		if (!operational()) return;
		schedule(FRAME,1.0);
		frame();
		return;
	}
	if (kind >= PORT_RESUME) {
		const unsigned int p = kind - PORT_RESUME;
		if (p >= ports || !(port[p] & PORT_PSS)) return;
		port[p] &= ~PORT_PSS;
		port_bits(p,PORT_PSSC);
		return;
	}
	const unsigned int p = kind - PORT_RESET;
	if (p >= ports || !(port[p] & PORT_PRS)) return;
	port[p] &= ~(PORT_PRS | PORT_PSS);
	port[p] |= PORT_PES;
	port_bits(p,PORT_PRSC);
}

void OHCI::done_queue(void) {
	if (done_delay != 0) {
		if (done_delay != 7) done_delay--;
		return;
	}
	if (int_status & INT_WDH) return; /* the guest has not taken the last one yet */
	/* bit 0: there are other reasons for the interrupt too */
	const bool more = (int_status & int_enable & INT_ALL) != 0;
	physdev_writed(hcca + 0x84u,done_head | (more ? 1u : 0u));
	done_head = 0;
	done_delay = 7;
	raise(INT_WDH);
}

void OHCI::frame(void) {
	const uint32_t before = fm_number;

	frame_start = PIC_FullIndex();
	fm_number = (fm_number + 1u) & 0xFFFFu;
	fm_toggle = (fm_interval & 0x80000000u) != 0;
	if (!bus_master) return;
	physdev_writed(hcca + 0x80u,fm_number);
	done_queue();
	raise(INT_SF | (((before ^ fm_number) & 0x8000u) ? INT_FNO : 0u));

	budget = FRAME_BYTES;
	if (control & CTL_PLE) {
		uint32_t ed = physdev_readd(hcca + (fm_number & 31u) * 4u) & 0xFFFFFFF0u;
		for (unsigned int n=0;ed != 0 && n < 1024;n++) {
			const uint32_t info = physdev_readd(ed);
			if ((info & ED_ISO) && !(control & CTL_IE)) break;
			period_current = ed;
			if (!(info & ED_ISO) && service(ed) == Full) break;
			ed = physdev_readd(ed + 12u) & 0xFFFFFFF0u;
		}
		period_current = 0;
	}

	/* control and bulk transfers, in turn. Nothing changes within the frame if no device has data or takes any, so that
	 * ends it too */
	for (unsigned int idle=0;idle < 64;) {
		bool moved = false,empty = true;

		for (unsigned int n=0;(control & CTL_CLE) && n <= (control & CTL_CBSR);n++) {
			const Result r = service_list(control_head,control_current,CMD_CLF);
			if (r == Full) return;
			if (r == Empty) break;
			empty = false;
			if (r == Moved) moved = true;
		}
		if (control & CTL_BLE) {
			const Result r = service_list(bulk_head,bulk_current,CMD_BLF);
			if (r == Full) return;
			if (r != Empty) empty = false;
			if (r == Moved) moved = true;
		}
		if (empty) break;
		idle = moved ? 0 : idle + 1u;
	}
}

/* the next endpoint of the control or the bulk list */
OHCI::Result OHCI::service_list(uint32_t head,uint32_t &current,uint32_t filled) {
	if (current == 0) {
		if (!(command & filled)) return Empty;
		command &= ~filled;
		current = head;
		if (current == 0) return Empty;
	}
	const uint32_t ed = current;
	const uint32_t first = physdev_readd(ed + 8u);
	Result r = Idle;

	if (!(physdev_readd(ed) & ED_SKIP) && !(first & ED_HALTED) && ((first ^ physdev_readd(ed + 4u)) & 0xFFFFFFF0u)) {
		command |= filled;
		r = service(ed);
		if (r == Full) return r;
	}
	current = physdev_readd(ed + 12u) & 0xFFFFFFF0u;
	return r;
}

/* the address of a byte of the buffer, which may go on in another page */
static uint32_t buffer_at(uint32_t start,uint32_t end,uint32_t n) {
	const uint32_t a = (start & 0xFFFu) + n;
	return a < 0x1000u ? start + n : ((end & 0xFFFFF000u) | (a & 0xFFFu));
}

/* one transaction for an endpoint */
OHCI::Result OHCI::service(uint32_t ed) {
	const uint32_t info = physdev_readd(ed),first = physdev_readd(ed + 8u);
	if ((info & ED_SKIP) || (first & ED_HALTED) || !((first ^ physdev_readd(ed + 4u)) & 0xFFFFFFF0u)) return Idle;

	const uint32_t td = first & 0xFFFFFFF0u;
	uint32_t flags = physdev_readd(td);
	const uint32_t start = physdev_readd(td + 4u),next = physdev_readd(td + 8u),end = physdev_readd(td + 12u);

	uint32_t left = 0;
	if (start != 0) {
		left = ((((start ^ end) & 0xFFFFF000u) ? 0x1000u : 0u) | (end & 0xFFFu)) + 1u;
		left = left > (start & 0xFFFu) ? left - (start & 0xFFFu) : 0;
	}
	const uint32_t packet = (std::min)((info >> 16u) & 0x7FFu,(uint32_t)USB_MAX_PACKET);
	const uint32_t want = (std::min)(packet,left);
	/* a slow device takes 8 times as long */
	const int slow = (info & 0x2000u) ? 8 : 1;
	if (((int)want + PACKET_OVERHEAD) * slow > budget) return Full;

	unsigned int dir = (info >> 11u) & 3u; /* 1 = out, 2 = in, else that of the transfer */
	if (dir == 0 || dir == 3) dir = (flags >> 19u) & 3u;
	const USBPid pid = dir == 0 ? USBPid::Setup : (dir == 1 ? USBPid::Out : USBPid::In);

	uint8_t data[USB_MAX_PACKET];
	if (pid != USBPid::In)
		for (uint32_t i=0;i < want;i++) data[i] = physdev_readb(buffer_at(start,end,i));

	bool toggle = (flags & 0x02000000u) ? (flags & 0x01000000u) != 0 : (first & ED_CARRY) != 0;
	USBDevice *dev = find((uint8_t)(info & 0x7Fu));
	int n = dev != NULL ? dev->transaction(pid,(info >> 7u) & 15u,data,pid == USBPid::In ? packet : want) : (int)USB_NO_ANSWER;

	if (n == USB_NAK) {
		budget -= NAK_BYTES * slow;
		return Idle;
	}
	uint32_t cc = CC_OK;
	bool done = false;
	flags &= 0x03FFFFFFu; /* no error, no count of errors */
	if (n == USB_STALL) {
		budget -= NAK_BYTES * slow;
		cc = CC_STALL;
		flags |= physdev_readd(td) & 0x0C000000u;
	}
	else if (n < 0) {
		budget -= NAK_BYTES * slow;
		const uint32_t errors = ((physdev_readd(td) >> 26u) & 3u) + 1u;
		if (errors < 3u) {
			physdev_writed(td,flags | (CC_NO_ANSWER << 28u) | (errors << 26u));
			return Idle;
		}
		cc = CC_NO_ANSWER;
		flags |= 2u << 26u;
	}
	else {
		budget -= (n + PACKET_OVERHEAD) * slow;
		uint32_t at = start;
		if (pid == USBPid::In) {
			const uint32_t take = (std::min)((uint32_t)n,left);
			for (uint32_t i=0;i < take;i++) physdev_writeb(buffer_at(start,end,i),data[i]);
			if ((uint32_t)n > left) cc = CC_OVERRUN;
			else if ((uint32_t)n == left) done = true;
			else if ((uint32_t)n < packet) {
				if (flags & 0x00040000u) done = true;
				else cc = CC_UNDERRUN;
			}
		}
		else done = (uint32_t)n >= left;
		if (cc != CC_OVERRUN && n != 0) at = (uint32_t)n >= left ? 0u : buffer_at(start,end,(uint32_t)n);
		physdev_writed(td + 4u,at);
		toggle = !toggle;
		flags = (flags & ~0x01000000u) | 0x02000000u | (toggle ? 0x01000000u : 0u);
	}
	physdev_writed(td,flags | (cc << 28u));
	if (done || cc != CC_OK) retire(ed,td,next,toggle,cc,(flags >> 21u) & 7u);
	return Moved;
}

void OHCI::retire(uint32_t ed,uint32_t td,uint32_t next,bool toggle,uint32_t cc,unsigned int delay) {
	physdev_writed(ed + 8u,(next & 0xFFFFFFF0u) | (toggle ? ED_CARRY : 0u) | (cc != CC_OK ? ED_HALTED : 0u));
	physdev_writed(td + 8u,done_head);
	done_head = td;
	if (cc != CC_OK) delay = 0;
	if (delay != 7 && delay < done_delay) done_delay = delay;
}

/* ---- save states ---- */

void OHCI::state(USBState &s) {
	s.num(control,command,int_status,int_enable);
	s.num(hcca,period_current,control_head,control_current,bulk_head,bulk_current,done_head);
	s.num(fm_interval,fm_number,periodic_start,ls_threshold,fm_toggle,frame_start);
	s.num(rh_a,rh_b,rh_status,done_delay);
	s.raw(port,sizeof(port));
}
