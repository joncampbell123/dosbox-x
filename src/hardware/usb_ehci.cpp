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

/* USB 2.0 host controller with the Enhanced Host Controller Interface (EHCI 1.0): Intel 82801DB (ICH4), [usb1] type=ehci.
 *
 * Written with the specification: revision 1.0 of March 12, 2002, from Intel. The chapter numbers are its.
 *
 * The registers are in memory. The guest links queue heads (QH, 48 bytes: device, endpoint, packet size, and the state of
 * the current transfer) into a ring for control and bulk transfers, the asynchronous schedule, and into a tree for the
 * interrupt endpoints, which starts at a table with an entry for each frame of 1 ms, the periodic schedule. A QH has a list
 * of transfer descriptors (qTD, 32 bytes, up to 20 KB in 5 pages). The controller copies a qTD into the QH, does its
 * packets, writes the result back and goes on to the next one. A frame has 8 micro-frames of 125 us.
 *
 * All devices of this emulation are high speed ones when they are on this controller, so there is no companion controller
 * for the slower ones and no port can be handed over to one (HCSPARAMS, 2.2.3).
 *
 * Not there: isochronous transfers (no device of this emulation has them) and split transactions, which need a USB 2.0
 * hub with slow devices behind it. */

#include <math.h>
#include <string.h>
#include <algorithm>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "pic.h"
#include "usb.h"

#define OPERATIONAL		0x20u		/* the operational registers after the capability registers */

/* USBCMD */
#define CMD_RS			0x00000001u	/* run */
#define CMD_HCRESET		0x00000002u
#define CMD_PSE			0x00000010u	/* schedules: periodic, asynchronous */
#define CMD_ASE			0x00000020u
#define CMD_IAAD		0x00000040u	/* doorbell: an interrupt when no QH is in use that was taken out of the ring */
#define CMD_ITC			0x00FF0000u	/* micro-frames between interrupts */
#define CMD_USED		(CMD_RS | CMD_PSE | CMD_ASE | CMD_IAAD | CMD_ITC)

/* USBSTS */
#define STS_INT			0x00000001u	/* a transfer is done */
#define STS_ERROR		0x00000002u
#define STS_PORT		0x00000004u	/* a port changed */
#define STS_ROLLOVER		0x00000008u	/* of the frame list */
#define STS_IAA			0x00000020u	/* the answer to the doorbell */
#define STS_ALL			0x0000003Fu
#define STS_HALTED		0x00001000u
#define STS_RECLAMATION		0x00002000u	/* there was work in the asynchronous schedule */
#define STS_PSS			0x00004000u	/* the schedules are running */
#define STS_ASS			0x00008000u

/* PORTSC */
#define PORT_CCS		0x00000001u	/* connected */
#define PORT_CSC		0x00000002u
#define PORT_PED		0x00000004u	/* enabled */
#define PORT_PEDC		0x00000008u
#define PORT_OCC		0x00000020u
#define PORT_FPR		0x00000040u	/* resume */
#define PORT_SUSPEND		0x00000080u
#define PORT_PR			0x00000100u	/* reset */
#define PORT_J			0x00000800u	/* the idle bus of a device that is not a low speed one */
#define PORT_PP			0x00001000u	/* power */
#define PORT_OWNER		0x00002000u	/* not this controller's */
#define PORT_WAKE		0x00700000u
#define PORT_CHANGES		(PORT_CSC | PORT_PEDC | PORT_OCC)

/* links */
#define LINK_T			0x1u		/* none */
#define LINK_ADDR		0xFFFFFFE0u
#define LINK_TYPE(x)		(((x) >> 1u) & 3u)
#define TYPE_QH			1u

/* the dwords of a queue head */
enum { QH_LINK = 0, QH_INFO, QH_INFO2, QH_CURRENT, QH_NEXT, QH_ALT, QH_TOKEN, QH_BUFFER, QH_DWORDS = 12 };
#define INFO_H			0x00008000u	/* the head of the ring */
#define INFO_DTC		0x00004000u	/* the data toggle is that of the qTD */
#define INFO_I			0x00000080u
#define INFO_SPEED(x)		(((x) >> 12u) & 3u)
#define SPEED_HIGH		2u

/* the third dword of a qTD, and of the copy in the QH */
#define TOKEN_TOGGLE		0x80000000u
#define TOKEN_BYTES(x)		(((x) >> 16u) & 0x7FFFu)
#define TOKEN_IOC		0x00008000u	/* an interrupt when it is done */
#define TOKEN_ERRORS		0x00000C00u	/* errors left until it fails, 0 = no limit */
#define TOKEN_ONE_ERROR		0x00000400u
#define TOKEN_ACTIVE		0x80u
#define TOKEN_HALTED		0x40u
#define TOKEN_BABBLE		0x10u		/* more data than there is room for */
#define TOKEN_XACTERR		0x08u		/* no answer */
#define TOKEN_PING		0x01u		/* ask before data is sent */

/* bytes a micro-frame has room for, and what a transaction needs besides its data: 13 bulk packets of 512 bytes fit */
#define MICROFRAME_BYTES	7500
#define PACKET_OVERHEAD		55
#define MICROFRAME_MS		0.125
#define MOST_LATE		16u		/* micro-frames that are made up for */
#define KEEP_FAST		16u		/* micro-frames without work until only each 8th is looked at */
#define BURST			4u		/* packets for a QH of the ring until it is the next one's turn */

class EHCI : public USBController {
public:
	EHCI(unsigned int index_,unsigned int irq_,unsigned int ports_) : USBController(index_,irq_,ports_) {}

	bool high_speed(void) const override { return true; }
	void reset(void) override;
	uint32_t read(unsigned int reg) override;
	void write(unsigned int reg,uint32_t v,uint32_t mask) override;
	void event(unsigned int kind) override;
	void state(USBState &s) override;
	void port_changed(unsigned int p) override;
	void update_irq(void) override;

private:
	enum Result { Idle, Waiting, Moved, Full };

	bool port_enabled(unsigned int p) const override {
		return (port[p] & (PORT_PED | PORT_SUSPEND | PORT_PR)) == PORT_PED;
	}
	bool running(void) const { return (command & CMD_RS) != 0; }
	uint32_t passed(void) const;
	void next_event(void);
	void soon(void);
	void set_configured(bool on);
	void write_port(unsigned int p,uint32_t bits,uint32_t mask);
	void microframe(uint32_t n);
	void async(void);
	void to_head(void);
	Result service(uint32_t qh,const uint32_t info,unsigned int most);

	uint32_t command,status,int_enable,frame_index,periodic_list,async_list;
	uint32_t pending;		/* bits for the status register at the next interrupt threshold */
	uint32_t port[USB_MAX_PORTS];
	bool configured;		/* the ports are this controller's */
	bool reclamation;
	double start;			/* of the micro-frame in frame_index */
	uint32_t idle;			/* micro-frames without work */
	int budget;			/* bytes left in this micro-frame */
};

USBController *USB_CreateEHCI(unsigned int index,unsigned int irq,unsigned int ports) {
	return new EHCI(index,irq,ports);
}

/* ---- interrupts, resets, ports ---- */

void EHCI::update_irq(void) {
	set_irq((status & int_enable & STS_ALL) != 0);
}

void EHCI::reset(void) {
	unschedule(FRAME);
	command = 8u << 16u;
	status = int_enable = frame_index = periodic_list = async_list = pending = 0;
	configured = reclamation = false;
	start = 0;
	idle = 0;
	budget = 0;
	for (unsigned int p=0;p < USB_MAX_PORTS;p++) {
		port[p] = PORT_PP | PORT_OWNER;
		if (device[p] != NULL) device[p]->bus_reset();
	}
	update_irq();
}

/* CONFIGFLAG: until the driver sets it, the ports belong to the companion controllers (4.2), and nothing is seen here */
void EHCI::set_configured(bool on) {
	if (on == configured) return;
	configured = on;
	for (unsigned int p=0;p < ports;p++) {
		port[p] = (port[p] & PORT_WAKE) | PORT_PP;
		if (!on) port[p] |= PORT_OWNER;
		else if (device[p] != NULL) {
			port[p] |= PORT_CCS | PORT_CSC;
			status |= STS_PORT;
		}
	}
	update_irq();
}

void EHCI::port_changed(unsigned int p) {
	if (!configured) return;
	port[p] &= ~(PORT_CCS | PORT_PED | PORT_SUSPEND | PORT_FPR | PORT_PR);
	port[p] |= PORT_CSC;
	if (device[p] != NULL) port[p] |= PORT_CCS;
	status |= STS_PORT;
	update_irq();
}

void EHCI::write_port(unsigned int n,uint32_t bits,uint32_t mask) {
	uint32_t &p = port[n];
	const uint32_t to = (p & ~mask) | bits;

	p &= ~(bits & PORT_CHANGES);
	p = (p & ~PORT_WAKE) | (to & PORT_WAKE);
	if (!configured) return;

	if (!(to & PORT_PED)) p &= ~(PORT_PED | PORT_SUSPEND | PORT_FPR);
	if (to & PORT_PR) {
		if (!(p & PORT_PR)) {
			p &= ~(PORT_PED | PORT_SUSPEND | PORT_FPR);
			p |= PORT_PR;
			if (device[n] != NULL) device[n]->bus_reset();
		}
	}
	else if (p & PORT_PR) {
		/* the guest ends the reset, and finds the port enabled, as all devices are high speed ones */
		p &= ~PORT_PR;
		if (device[n] != NULL) p |= PORT_PED;
	}
	else if (p & PORT_PED) {
		if (to & PORT_SUSPEND) p |= PORT_SUSPEND;
		if (p & PORT_SUSPEND) {
			if (to & PORT_FPR) p |= PORT_FPR;
			else if (p & PORT_FPR) p &= ~(PORT_FPR | PORT_SUSPEND);
		}
	}
}

/* ---- registers ---- */

uint32_t EHCI::read(unsigned int reg) {
	switch (reg) {
		case 0x00: return 0x01000000u | OPERATIONAL;	/* version 1.0, length of the capability registers */
		case 0x04: return ports;			/* power always on, no companion controllers */
		case 0x08: return 0;				/* 32-bit addresses, 1024 frames, no extended capabilities */
		default: break;
	}
	if (reg < OPERATIONAL) return 0;
	reg -= OPERATIONAL;
	if (reg >= 0x44 && reg < 0x44 + ports * 4u) {
		const uint32_t p = port[(reg - 0x44) / 4u];
		return p | ((p & (PORT_CCS | PORT_PED | PORT_PR)) == PORT_CCS ? PORT_J : 0u);
	}
	switch (reg) {
		case 0x00: return command;
		case 0x04: {
			uint32_t s = status;
			if (!running()) return s | STS_HALTED;
			if (reclamation) s |= STS_RECLAMATION;
			if (command & CMD_PSE) s |= STS_PSS;
			if (command & CMD_ASE) s |= STS_ASS;
			return s;
		}
		case 0x08: return int_enable;
		case 0x0C: return (frame_index + passed()) & 0x3FFFu;
		case 0x14: return periodic_list;
		case 0x18: return async_list;
		case 0x40: return configured ? 1u : 0u;
		default: return 0;
	}
}

void EHCI::write(unsigned int reg,uint32_t v,uint32_t mask) {
	const uint32_t bits = v & mask;

	if (reg < OPERATIONAL) return;
	reg -= OPERATIONAL;
	if (reg >= 0x44 && reg < 0x44 + ports * 4u) {
		write_port((reg - 0x44) / 4u,bits,mask);
		return;
	}
	switch (reg) {
		case 0x00: {
			const uint32_t before = command;
			const uint32_t to = ((command & ~mask) | bits) & (CMD_USED | CMD_HCRESET);
			if (to & CMD_HCRESET) {
				/* the PCI registers stay. This resets the devices too, which the driver does anyway before it uses them */
				reset();
				break;
			}
			if ((before & CMD_RS) && !(to & CMD_RS)) {
				frame_index = (frame_index + passed()) & 0x3FFFu;
				/* what is done is reported, whatever the threshold is */
				status |= pending;
				pending = 0;
				unschedule(FRAME);
			}
			if ((before & CMD_RS) && ((before & ~to) & (CMD_RS | CMD_ASE))) to_head();
			command = to | (before & CMD_IAAD);
			if (!(before & CMD_RS) && (to & CMD_RS)) start = PIC_FullIndex();
			if (running() && ((command & ~before) & (CMD_RS | CMD_PSE | CMD_ASE | CMD_IAAD))) soon();
			update_irq();
			break;
		}
		case 0x04: status &= ~(bits & STS_ALL); update_irq(); break;
		case 0x08: int_enable = ((int_enable & ~mask) | bits) & STS_ALL; update_irq(); break;
		case 0x0C: if (!running()) frame_index = ((frame_index & ~mask) | bits) & 0x3FFFu; break;
		case 0x14: periodic_list = ((periodic_list & ~mask) | bits) & 0xFFFFF000u; break;
		case 0x18: async_list = ((async_list & ~mask) | bits) & LINK_ADDR; break;
		case 0x40: if (mask & 1u) set_configured((bits & 1u) != 0); break;
		default: break;
	}
}

/* ---- time ---- */

/* whole micro-frames since the last one that was worked on */
uint32_t EHCI::passed(void) const {
	if (!running()) return 0;
	const double t = floor((PIC_FullIndex() - start) / MICROFRAME_MS + 0.001);
	return t <= 0.0 ? 0u : (t >= 1000000.0 ? 1000000u : (uint32_t)t);
}

void EHCI::next_event(void) {
	const double wait = start + (idle < KEEP_FAST ? 1.0 : 8.0) * MICROFRAME_MS - PIC_FullIndex();
	schedule(FRAME,(std::max)(wait,0.01));
}

/* there may be work: do not wait for the end of the frame */
void EHCI::soon(void) {
	unschedule(FRAME);
	idle = 0;
	/* the controller worked on nothing in the time before */
	const uint32_t n = passed();
	if (n > 1u) {
		if (((frame_index + n - 1u) ^ frame_index) & 0x2000u) status |= STS_ROLLOVER;
		frame_index = (frame_index + n - 1u) & 0x3FFFu;
		start += (n - 1u) * MICROFRAME_MS;
	}
	next_event();
}

void EHCI::event(unsigned int kind) {
	if (kind != FRAME || !running()) return;

	const uint32_t n = passed();
	if (n != 0) {
		const uint32_t before = frame_index,now = frame_index + n;
		const uint32_t late = (std::min)(n,MOST_LATE);

		idle = (std::min)(idle + n,KEEP_FAST);
		start += n * MICROFRAME_MS;
		if (bus_master) for (uint32_t i=now - late + 1u;i != now + 1u;i++) microframe(i & 0x3FFFu);
		frame_index = now & 0x3FFFu;

		if ((before ^ now) & 0x2000u) status |= STS_ROLLOVER;
		if (command & CMD_IAAD) { /* only the position in the ring is kept from one time to the next */
			to_head();
			command &= ~CMD_IAAD;
			pending |= STS_IAA;
		}
		const uint32_t threshold = (std::max)((command & CMD_ITC) >> 16u,1u);
		if (before / threshold != now / threshold) {
			status |= pending;
			pending = 0;
		}
		else if (pending != 0) idle = 0;
		update_irq();
	}
	next_event();
}

/* ---- schedules ---- */

void EHCI::microframe(uint32_t n) {
	budget = MICROFRAME_BYTES;
	if (command & CMD_PSE) {
		uint32_t link = physdev_readd(periodic_list + ((n >> 3u) & 1023u) * 4u);
		for (unsigned int count=0;!(link & LINK_T) && count < 1024;count++) {
			const uint32_t at = link & LINK_ADDR;
			if (LINK_TYPE(link) == TYPE_QH) {
				const uint32_t info2 = physdev_readd(at + QH_INFO2 * 4u);
				if (info2 & (1u << (n & 7u))) {
					const Result r = service(at,physdev_readd(at + QH_INFO * 4u),(std::max)(info2 >> 30u,1u));
					if (r == Moved) idle = 0;
				}
			}
			/* else an isochronous transfer, or a node for split transactions: their first dword is a link too */
			link = physdev_readd(at);
		}
	}
	if (command & CMD_ASE) async();
}

/* The guest may now use the memory of a QH that it took out of the ring, so the position must not stay at one. The head is
 * always in the ring, and the links of a QH that is not still lead there */
void EHCI::to_head(void) {
	if (!bus_master || !(command & CMD_ASE)) return;
	uint32_t at = async_list;
	for (unsigned int count=0;count < 4096;count++) {
		if (physdev_readd(at + QH_INFO * 4u) & INFO_H) {
			async_list = at;
			return;
		}
		const uint32_t link = physdev_readd(at);
		if (link & LINK_T) return;
		at = link & LINK_ADDR;
	}
}

/* Go around the ring until the micro-frame is full or nothing changes any more: no device has data or takes any, and none
 * will within this micro-frame */
void EHCI::async(void) {
	uint32_t first = async_list;	/* where a round starts: at the head of the ring once it was seen, as the guest may */
	bool head = false,moved = false; /* have taken another one out of the ring */

	for (unsigned int count=0;count < 4096;count++) {
		const uint32_t at = async_list;
		const uint32_t info = physdev_readd(at + QH_INFO * 4u);

		if (count != 0 && at == first) {
			if (!moved) return;
			moved = false;
		}
		if (info & INFO_H) {
			reclamation = false;
			if (!head && at != first) {
				first = at;
				moved = false;
			}
			head = true;
		}
		const Result r = service(at,info,BURST);
		if (r == Full) {
			reclamation = true;
			idle = 0;
			return;
		}
		if (r != Idle) {
			reclamation = true;
			idle = 0;
		}
		if (r == Moved) moved = true;

		const uint32_t link = physdev_readd(at);
		if (link & LINK_T) return;
		async_list = link & LINK_ADDR;
	}
}

/* memory of a qTD: 5 pages, the offset in the first one counts for all */
static void transfer(const uint32_t *buffer,uint32_t page,uint32_t offset,uint8_t *data,uint32_t n,bool to_guest) {
	while (n != 0) {
		const uint32_t a = page < 5u ? (buffer[page] & 0xFFFFF000u) | offset : 0u;
		uint32_t part = (std::min)(n,0x1000u - offset);
		offset = 0;
		n -= part;
		page++;
		for (uint32_t i=0;i < part;) {
			if (((a + i) & 3u) == 0 && part - i >= 4u) {
				if (to_guest) physdev_writed(a + i,host_readd(data));
				else host_writed(data,physdev_readd(a + i));
				i += 4u;
				data += 4;
			}
			else {
				if (to_guest) physdev_writeb(a + i,*data);
				else *data = physdev_readb(a + i);
				i++;
				data++;
			}
		}
	}
}

/* up to this number of transactions for a queue head. Idle: it has nothing to do, Waiting: the device is not ready */
EHCI::Result EHCI::service(uint32_t at,const uint32_t info,unsigned int most) {
	uint32_t qh[QH_DWORDS];

	qh[QH_TOKEN] = physdev_readd(at + QH_TOKEN * 4u);
	if (qh[QH_TOKEN] & TOKEN_HALTED) return Idle;
	const bool high = INFO_SPEED(info) == SPEED_HIGH;
	qh[QH_ALT] = physdev_readd(at + QH_ALT * 4u);

	if (!(qh[QH_TOKEN] & TOKEN_ACTIVE)) {
		/* the next qTD (4.10.2): another one after a short packet */
		if ((info & INFO_I) && !high) return Idle;
		const uint32_t next = (TOKEN_BYTES(qh[QH_TOKEN]) != 0 && !(qh[QH_ALT] & LINK_T)) ? qh[QH_ALT] : physdev_readd(at + QH_NEXT * 4u);
		if (next & LINK_T) return Idle;
		const uint32_t td = next & LINK_ADDR;
		uint32_t token = physdev_readd(td + 8u);
		if (!(token & TOKEN_ACTIVE)) return Idle;

		if (!(info & INFO_DTC)) token = (token & ~TOKEN_TOGGLE) | (qh[QH_TOKEN] & TOKEN_TOGGLE);
		if (high) token = (token & ~TOKEN_PING) | (qh[QH_TOKEN] & TOKEN_PING);
		qh[QH_CURRENT] = td;
		qh[QH_NEXT] = physdev_readd(td);
		/* the number of NAKs until the QH is left alone: it is never reached, see async() */
		qh[QH_ALT] = (physdev_readd(td + 4u) & ~0x1Eu) | ((info >> 28u) << 1u);
		qh[QH_TOKEN] = token;
		for (unsigned int i=0;i < 5;i++) qh[QH_BUFFER + i] = physdev_readd(td + 12u + i * 4u);
		qh[QH_BUFFER + 1] &= ~0xFFu;
		qh[QH_BUFFER + 2] &= ~0x1Fu;
		for (unsigned int i=QH_CURRENT;i < QH_DWORDS;i++) physdev_writed(at + i * 4u,qh[i]);
	}
	else for (unsigned int i=0;i < 5;i++) qh[QH_BUFFER + i] = physdev_readd(at + (QH_BUFFER + i) * 4u);

	uint32_t &token = qh[QH_TOKEN];
	const uint32_t before = token;
	const uint32_t packet = (std::min)((info >> 16u) & 0x7FFu,(uint32_t)USB_MAX_PACKET);
	const unsigned int code = (token >> 8u) & 3u;
	const USBPid pid = code == 0 ? USBPid::Out : (code == 1 ? USBPid::In : USBPid::Setup);
	USBDevice *dev = high && code != 3 ? find((uint8_t)(info & 0x7Fu)) : NULL;
	uint8_t data[USB_MAX_PACKET];
	Result r = Waiting;

	while (most-- != 0 && (token & TOKEN_ACTIVE)) {
		uint32_t left = TOKEN_BYTES(token);
		uint32_t page = (token >> 12u) & 7u,offset = qh[QH_BUFFER] & 0xFFFu;
		const uint32_t want = (std::min)(packet,left);
		if ((int)want + PACKET_OVERHEAD > budget) {
			r = Full;
			break;
		}
		if (pid != USBPid::In) transfer(qh + QH_BUFFER,page,offset,data,want,false);
		const int n = dev != NULL ? dev->transaction(pid,(info >> 8u) & 15u,data,pid == USBPid::In ? packet : want) : (int)USB_NO_ANSWER;

		budget -= PACKET_OVERHEAD + (std::max)(n,0);
		if (n == USB_NAK) {
			if (pid == USBPid::Out) token |= TOKEN_PING;
			break;
		}
		if (n == USB_STALL) token = (token & ~TOKEN_ACTIVE) | TOKEN_HALTED;
		else if (n < 0) {
			token |= TOKEN_XACTERR;
			if (token & TOKEN_ERRORS) {
				token -= TOKEN_ONE_ERROR;
				if (!(token & TOKEN_ERRORS)) token = (token & ~TOKEN_ACTIVE) | TOKEN_HALTED;
			}
			break;
		}
		else if (pid == USBPid::In && (uint32_t)n > left) token = (token & ~TOKEN_ACTIVE) | TOKEN_HALTED | TOKEN_BABBLE;
		else {
			if (pid == USBPid::In) transfer(qh + QH_BUFFER,page,offset,data,(uint32_t)n,true);
			left -= (uint32_t)n;
			offset += (uint32_t)n;
			if (offset >= 0x1000u) {
				offset -= 0x1000u;
				page++;
			}
			qh[QH_BUFFER] = (qh[QH_BUFFER] & 0xFFFFF000u) | offset;
			token = ((token ^ TOKEN_TOGGLE) & ~(0x7FFF7000u | TOKEN_PING)) | (left << 16u) | ((page & 7u) << 12u);
			if (token & TOKEN_ERRORS) token |= TOKEN_ERRORS;
			if (left == 0 || (pid == USBPid::In && (uint32_t)n < packet)) token &= ~TOKEN_ACTIVE;
		}
		r = Moved;
	}

	if (token != before) {
		physdev_writed(at + QH_BUFFER * 4u,qh[QH_BUFFER]);
		physdev_writed(at + QH_TOKEN * 4u,token);
	}
	if (!(token & TOKEN_ACTIVE)) {
		physdev_writed((physdev_readd(at + QH_CURRENT * 4u) & LINK_ADDR) + 8u,token);
		if (token & TOKEN_HALTED) pending |= STS_ERROR;
		if ((token & TOKEN_IOC) || (!(token & TOKEN_HALTED) && TOKEN_BYTES(token) != 0)) pending |= STS_INT;
		r = Moved;
	}
	return r;
}

/* ---- save states ---- */

void EHCI::state(USBState &s) {
	s.num(command,status,int_enable,frame_index,periodic_list,async_list,pending);
	s.num(configured,reclamation,start,idle);
	s.raw(port,sizeof(port));
}
