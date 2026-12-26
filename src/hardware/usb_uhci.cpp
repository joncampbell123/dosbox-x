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

/* USB 1.1 host controller with the Universal Host Controller Interface (UHCI 1.1): the USB function of the Intel PIIX4,
 * [usb1] type=uhci.
 *
 * The registers are I/O ports. The guest has a list of 1024 pointers in memory, one for each frame of 1 ms. From there on
 * the controller follows links: a transfer descriptor (TD) is one packet, a queue head (QH) has a link to the first TD of
 * its queue and one to the next QH. When a TD is done, the queue head goes on to the next one. The drivers link the last
 * queue back to an earlier one, so the controller goes round until the time of the frame is used up. Interrupts come at
 * the end of the frame.
 *
 * Not there: isochronous transfers do nothing (no device of this emulation has them), the legacy keyboard emulation. */

#include <string.h>
#include <algorithm>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "pic.h"
#include "usb.h"

/* USBCMD */
#define CMD_RS			0x01u		/* run */
#define CMD_HCRESET		0x02u
#define CMD_GRESET		0x04u		/* reset the bus */
#define CMD_EGSM		0x08u		/* suspend */
#define CMD_FGR			0x10u		/* resume */
#define CMD_SWDBG		0x20u		/* one transaction at a time */

/* USBSTS */
#define STS_INT			0x01u
#define STS_ERROR		0x02u
#define STS_RESUME		0x04u
#define STS_PROCESS		0x10u		/* the lists make no sense */
#define STS_HALTED		0x20u

/* USBINTR */
#define INTR_ERROR		0x01u
#define INTR_RESUME		0x02u
#define INTR_IOC		0x04u
#define INTR_SHORT		0x08u

/* PORTSC */
#define PORT_CCS		0x0001u		/* connected */
#define PORT_CSC		0x0002u
#define PORT_PE			0x0004u		/* enabled */
#define PORT_PEC		0x0008u
#define PORT_DPLUS		0x0010u		/* the idle bus of a full speed device */
#define PORT_RD			0x0040u		/* resume */
#define PORT_ONE		0x0080u
#define PORT_PR			0x0200u		/* reset */
#define PORT_SUSPEND		0x1000u

/* links */
#define LINK_T			0x1u		/* none */
#define LINK_QH			0x2u
#define LINK_VF			0x4u		/* go on in this queue */
#define LINK_ADDR		0xFFFFFFF0u

/* transfer descriptor */
#define TD_SPD			0x20000000u	/* an interrupt for a short packet */
#define TD_ISO			0x02000000u
#define TD_IOC			0x01000000u	/* an interrupt when it is done */
#define TD_ACTIVE		0x00800000u
#define TD_STALLED		0x00400000u
#define TD_BABBLE		0x00100000u	/* more data than there is room for */
#define TD_NAK			0x00080000u
#define TD_TIMEOUT		0x00040000u
#define TD_STATUS		0x00FF0000u

#define FRAME_BYTES		1500		/* see usb_ohci.cpp */
#define PACKET_OVERHEAD		13
#define NAK_BYTES		8

class UHCI : public USBController {
public:
	UHCI(unsigned int index_,unsigned int irq_,unsigned int ports_) : USBController(index_,irq_,ports_) {}

	void reset(void) override;
	uint32_t read(unsigned int reg) override;
	void write(unsigned int reg,uint32_t v,uint32_t mask) override;
	void event(unsigned int kind) override;
	void state(USBState &s) override;
	void port_changed(unsigned int p) override;
	void update_irq(void) override;

private:
	enum Result { Done, Short, Retry, Stopped, Full };

	bool port_enabled(unsigned int p) const override { return (port[p] & (PORT_PE | PORT_SUSPEND | PORT_PR)) == PORT_PE; }
	bool running(void) const { return (command & CMD_RS) != 0; }
	void run(bool on);
	void connect(void);
	void frame(void);
	Result transfer(uint32_t td,bool queued,uint32_t &link);
	uint16_t read16(unsigned int reg) const;
	void write16(unsigned int reg,uint16_t v,uint16_t mask);

	uint16_t command,status,int_enable,frame_number;
	uint32_t frame_list;
	uint8_t sof;
	bool int_ioc,int_short;		/* why STS_INT is set */
	uint16_t port[USB_MAX_PORTS];
	/* interrupts for the end of the frame */
	bool next_ioc,next_short,next_error;
	int budget;
};

USBController *USB_CreateUHCI(unsigned int index,unsigned int irq,unsigned int ports) {
	return new UHCI(index,irq,ports);
}

/* ---- interrupts, resets, ports ---- */

void UHCI::update_irq(void) {
	set_irq((int_ioc && (int_enable & INTR_IOC)) || (int_short && (int_enable & INTR_SHORT)) ||
		((status & STS_ERROR) && (int_enable & INTR_ERROR)) || ((status & STS_RESUME) && (int_enable & INTR_RESUME)) ||
		(status & STS_PROCESS));
}

void UHCI::run(bool on) {
	if (on == running()) return;
	unschedule(FRAME);
	if (on) {
		command |= CMD_RS;
		status &= (uint16_t)~STS_HALTED;
		schedule(FRAME,1.0);
	}
	else {
		command &= (uint16_t)~CMD_RS;
		status |= STS_HALTED;
	}
}

/* the ports notice the devices that are there */
void UHCI::connect(void) {
	for (unsigned int p=0;p < USB_MAX_PORTS;p++) {
		port[p] = PORT_ONE;
		if (device[p] != NULL) port[p] |= PORT_CCS | PORT_CSC | PORT_DPLUS;
	}
}

void UHCI::reset(void) {
	unschedule(FRAME);
	command = 0;
	status = STS_HALTED;
	int_enable = frame_number = 0;
	frame_list = 0;
	sof = 0x40;
	int_ioc = int_short = next_ioc = next_short = next_error = false;
	budget = 0;
	for (unsigned int p=0;p < USB_MAX_PORTS;p++)
		if (device[p] != NULL) device[p]->bus_reset();
	connect();
	update_irq();
}

void UHCI::port_changed(unsigned int p) {
	if (port[p] & PORT_PE) port[p] |= PORT_PEC;
	port[p] &= (uint16_t)~(PORT_CCS | PORT_DPLUS | PORT_PE | PORT_SUSPEND | PORT_RD);
	port[p] |= PORT_CSC;
	if (device[p] != NULL) port[p] |= PORT_CCS | PORT_DPLUS;
	if (command & CMD_EGSM) {
		command |= CMD_FGR;
		status |= STS_RESUME;
		update_irq();
	}
}

/* ---- registers ---- */

uint16_t UHCI::read16(unsigned int reg) const {
	if (reg >= 0x10 && reg < 0x10 + ports * 2u) return port[(reg - 0x10) / 2u];
	switch (reg) {
		case 0x00: return command;
		case 0x02: return status;
		case 0x04: return int_enable;
		case 0x06: return frame_number;
		case 0x08: return (uint16_t)frame_list;
		case 0x0A: return (uint16_t)(frame_list >> 16u);
		case 0x0C: return sof;
		default: return 0; /* bit 7 is not set: no port */
	}
}

void UHCI::write16(unsigned int reg,uint16_t v,uint16_t mask) {
	const uint16_t bits = v & mask;

	if (reg >= 0x10 && reg < 0x10 + ports * 2u) {
		const unsigned int n = (reg - 0x10) / 2u;
		uint16_t &p = port[n];
		const uint16_t old = p,rw = PORT_PE | PORT_RD | PORT_PR | PORT_SUSPEND;

		p = (uint16_t)((p & ~(bits & (PORT_CSC | PORT_PEC)) & ~(rw & mask)) | (bits & rw));
		if (p & PORT_PR) {
			p &= (uint16_t)~(PORT_PE | PORT_SUSPEND | PORT_RD);
			if (!(old & PORT_PR) && device[n] != NULL) device[n]->bus_reset();
		}
		if (!(p & PORT_CCS)) p &= (uint16_t)~PORT_PE;
		if ((old & PORT_RD) && !(p & PORT_RD)) p &= (uint16_t)~PORT_SUSPEND; /* the end of the resume signal */
		return;
	}
	switch (reg) {
		case 0x00: {
			const uint16_t to = (uint16_t)((command & ~mask) | bits);
			if (to & (CMD_HCRESET | CMD_GRESET)) {
				const uint16_t bus = to & CMD_GRESET; /* the guest ends that one */
				reset();
				command = bus;
				break;
			}
			command = (uint16_t)((command & CMD_RS) | (to & 0xFCu));
			run((to & CMD_RS) != 0);
			break;
		}
		case 0x02:
			status &= (uint16_t)~(bits & 0x1Fu);
			if (bits & STS_INT) int_ioc = int_short = false;
			update_irq();
			break;
		case 0x04:
			int_enable = (uint16_t)(((int_enable & ~mask) | bits) & 0x0Fu);
			update_irq();
			break;
		case 0x06: if (!running()) frame_number = (uint16_t)(((frame_number & ~mask) | bits) & 0x7FFu); break;
		case 0x08: frame_list = (frame_list & ~(uint32_t)mask) | (bits & 0xF000u); break;
		case 0x0A: frame_list = (frame_list & ~((uint32_t)mask << 16u)) | ((uint32_t)bits << 16u); break;
		case 0x0C: if (mask & 0xFFu) sof = (uint8_t)(bits & 0x7Fu); break;
		default: break;
	}
}

uint32_t UHCI::read(unsigned int reg) {
	return read16(reg) | ((uint32_t)read16(reg + 2u) << 16u);
}

void UHCI::write(unsigned int reg,uint32_t v,uint32_t mask) {
	if (mask & 0xFFFFu) write16(reg,(uint16_t)v,(uint16_t)mask);
	if (mask >> 16u) write16(reg + 2u,(uint16_t)(v >> 16u),(uint16_t)(mask >> 16u));
}

/* ---- frames ---- */

void UHCI::event(unsigned int kind) {
	if (kind != FRAME || !running()) return;
	schedule(FRAME,1.0);

	/* the interrupts of the last frame */
	if (next_ioc || next_short) status |= STS_INT;
	if (next_error) status |= STS_ERROR;
	int_ioc = int_ioc || next_ioc;
	int_short = int_short || next_short;
	next_ioc = next_short = next_error = false;
	update_irq();

	if (bus_master && !(command & CMD_EGSM)) frame();
	frame_number = (frame_number + 1u) & 0x7FFu;
}

/* one packet. link: where the descriptor points to */
UHCI::Result UHCI::transfer(uint32_t td,bool queued,uint32_t &link) {
	link = physdev_readd(td);
	uint32_t ctl = physdev_readd(td + 4u);
	const uint32_t token = physdev_readd(td + 8u),buffer = physdev_readd(td + 12u);

	if (!(ctl & TD_ACTIVE)) {
		if (ctl & TD_IOC) next_ioc = true;
		return Stopped;
	}

	const uint32_t room = ((token >> 21u) + 1u) & 0x7FFu;
	const uint8_t code = (uint8_t)token;
	if (room > 1280u || (code != 0x69 && code != 0xE1 && code != 0x2D)) {
		LOG_MSG("USB: UHCI consistency check failure, transfer descriptor at %08lXh",(unsigned long)td);
		status |= STS_PROCESS;
		run(false);
		update_irq();
		return Full;
	}
	const USBPid pid = code == 0x69 ? USBPid::In : (code == 0xE1 ? USBPid::Out : USBPid::Setup);
	const int slow = (ctl & 0x04000000u) ? 8 : 1;
	if (((int)room + PACKET_OVERHEAD) * slow > budget) return Full;

	uint8_t data[1280];
	if (pid != USBPid::In)
		for (uint32_t i=0;i < room;i++) data[i] = physdev_readb(buffer + i);

	USBDevice *dev = find((uint8_t)((token >> 8u) & 0x7Fu));
	/* a device that has more to send than there is room for is noticed by its packet size only */
	const int n = dev != NULL ? dev->transaction(pid,(token >> 15u) & 15u,data,room) : (int)USB_NO_ANSWER;

	Result r = Retry;
	ctl &= ~TD_STATUS;
	if (n >= 0) {
		budget -= (n + PACKET_OVERHEAD) * slow;
		if (pid == USBPid::In)
			for (int i=0;i < n;i++) physdev_writeb(buffer + (uint32_t)i,data[i]);
		ctl = (ctl & ~0x7FFu) | (((uint32_t)n - 1u) & 0x7FFu);
		r = Done;
		if (queued && pid == USBPid::In && (uint32_t)n < room && (ctl & TD_SPD)) {
			next_short = true;
			r = Short;
		}
	}
	else {
		budget -= NAK_BYTES * slow;
		if (n == USB_NAK && pid != USBPid::Setup) ctl |= TD_ACTIVE | TD_NAK;
		else if (n == USB_STALL && pid != USBPid::Setup) {
			ctl |= TD_STALLED;
			next_error = true;
			r = Stopped;
		}
		else {
			const uint32_t errors = (ctl >> 27u) & 3u;
			ctl |= TD_TIMEOUT | TD_ACTIVE;
			if (errors != 0) ctl -= 1u << 27u;
			if (errors == 1u) {
				ctl = (ctl & ~TD_ACTIVE) | TD_STALLED;
				next_error = true;
				r = Stopped;
			}
		}
	}
	if (ctl & TD_ISO) {
		ctl &= ~TD_ACTIVE;
		r = Done;
	}
	physdev_writed(td + 4u,ctl);
	if ((ctl & TD_IOC) && !(ctl & TD_ACTIVE)) next_ioc = true;
	return r;
}

void UHCI::frame(void) {
	uint32_t seen[64];		/* queue heads since something moved */
	unsigned int queues = 0;
	uint32_t link = physdev_readd(frame_list + (frame_number & 0x3FFu) * 4u);
	uint32_t next;

	budget = FRAME_BYTES;
	/* the limit is for lists that go round without anything to do, and without a queue head */
	for (unsigned int steps=0;!(link & LINK_T) && steps < 4096;steps++) {
		if (!(link & LINK_QH)) {
			if (transfer(link & LINK_ADDR,false,next) == Full) return;
			link = next;
			continue;
		}
		const uint32_t qh = link & LINK_ADDR;
		const uint32_t across = physdev_readd(qh);

		/* round again, and nothing moved: nothing will in this frame */
		for (unsigned int i=0;i < queues;i++)
			if (seen[i] == qh) return;
		if (queues < 64) seen[queues++] = qh;

		uint32_t element = physdev_readd(qh + 4u);
		link = across;
		while (!(element & LINK_T)) {
			if (element & LINK_QH) {
				link = element;
				break;
			}
			const Result r = transfer(element & LINK_ADDR,true,next);
			if (r == Full) return;
			if (r == Done || r == Short) queues = 0;
			if (r != Done) break;
			physdev_writed(qh + 4u,next);
			if ((command & CMD_SWDBG) || !(next & LINK_VF)) break;
			element = next;
		}
		if (command & CMD_SWDBG) {
			run(false);
			return;
		}
	}
}

/* ---- save states ---- */

void UHCI::state(USBState &s) {
	s.num(command,status,int_enable,frame_number,frame_list,sof);
	s.num(int_ioc,int_short,next_ioc,next_short,next_error);
	s.raw(port,sizeof(port));
}
