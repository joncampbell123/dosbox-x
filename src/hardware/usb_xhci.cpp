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

/* USB 3.0 host controller with the eXtensible Host Controller Interface (xHCI): NEC uPD720200, [usb1] type=xhci.
 *
 * Written with the specification: revision 1.2 of May 2019, from Intel. The chapter numbers are its. The chip is one of
 * revision 0.96, which has none of the newer optional parts.
 *
 * The guest does not make lists that the controller goes through all the time, as with the older kinds, but puts requests
 * of 16 bytes (TRBs) into rings and writes to a doorbell register: the command ring for the controller itself, and a
 * transfer ring for each endpoint. The controller reports what it did in the event ring. A cycle bit in each TRB tells
 * whether it is a new one. A device has a slot with a context in memory, where the controller writes the states of the
 * device and its endpoints. The controller gives the addresses to the devices by itself (command Address Device).
 *
 * A socket for a USB 3.0 device is two ports of the controller, one for each kind of bus: here 1 to N are those for USB
 * 2.0 and N+1 to 2N those for USB 3.0 (7.2). The storage devices are on the latter, with 5 Gbit/s, the tablet on the
 * former, with 480 Mbit/s.
 *
 * Not there: isochronous transfers (no device of this emulation has them), hubs, streams, MSI, more than one event ring. */

#include <string.h>
#include <algorithm>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "pic.h"
#include "usb.h"

#define OPERATIONAL		0x020u		/* offsets of the parts of the registers */
#define PORTS			0x420u
#define EXTENDED		0x600u
#define RUNTIME			0x800u
#define DOORBELLS		0xA00u

#define SLOTS			32u
#define ENDPOINTS		32u		/* 0 is not used, 1 the control endpoint, then 2 for each number: out, in */

/* USBCMD */
#define CMD_RS			0x00000001u	/* run */
#define CMD_HCRST		0x00000002u
#define CMD_INTE		0x00000004u	/* interrupts */
#define CMD_CRS			0x00000200u	/* restore the state that was saved */
#define CMD_EWE			0x00000400u	/* an event when MFINDEX starts again */
#define CMD_USED		(CMD_RS | CMD_INTE | 0x8u | CMD_EWE)

/* USBSTS */
#define STS_HCH			0x00000001u	/* halted */
#define STS_EINT		0x00000008u
#define STS_PCD			0x00000010u	/* a port changed */
#define STS_SRE			0x00000400u	/* the state could not be restored */
#define STS_CLEARED		(0x4u | STS_EINT | STS_PCD | STS_SRE)	/* by writing 1 */

/* CRCR */
#define CR_STOP			0x6u		/* stop, abort */
#define CR_RUNNING		0x8u

/* PORTSC */
#define PORT_CCS		0x00000001u	/* connected */
#define PORT_PED		0x00000002u	/* enabled. Writing 1 disables it */
#define PORT_PR			0x00000010u	/* reset */
#define PORT_PLS(x)		((x) << 5u)	/* state of the link */
#define PORT_PLS_OF(x)		(((x) >> 5u) & 15u)
#define PORT_PP			0x00000200u	/* power */
#define PORT_SPEED(x)		((x) << 10u)
#define PORT_LWS		0x00010000u	/* write PLS */
#define PORT_CSC		0x00020000u	/* changes: connected, */
#define PORT_WRC		0x00080000u	/* warm reset, */
#define PORT_PRC		0x00200000u	/* reset, */
#define PORT_PLC		0x00400000u	/* state of the link */
#define PORT_CHANGES		0x00FE0000u
#define PORT_WAKE		0x0E000000u
#define PORT_WPR		0x80000000u	/* warm reset */
enum { LINK_U0 = 0, LINK_U3 = 3, LINK_DISABLED = 4, LINK_RXDETECT = 5, LINK_POLLING = 7, LINK_RESUME = 15 };

/* IMAN, ERDP */
#define IMAN_IP			0x1u		/* interrupt pending, enabled */
#define IMAN_IE			0x2u
#define ERDP_EHB		0x8u		/* the guest is working on the events */

/* TRBs: the fourth dword */
#define TRB_CYCLE		0x00000001u
#define TRB_TOGGLE		0x00000002u	/* link: the cycle bit is the other one from there on */
#define TRB_ISP			0x00000004u	/* an event for a short packet */
#define TRB_CHAIN		0x00000010u	/* the next one belongs to the same transfer (TD) */
#define TRB_IOC			0x00000020u	/* an event when it is done */
#define TRB_IDT			0x00000040u	/* the data are in the TRB */
#define TRB_BEI			0x00000200u	/* no interrupt for the event, configure: remove the configuration */
#define TRB_BSR			0x00000200u	/* address device: do not tell the device */
#define TRB_DIR_IN		0x00010000u
#define TRB_TYPE(x)		(((x) >> 10u) & 63u)
#define TRB_LENGTH(x)		((x) & 0x1FFFFu)	/* the third dword */
#define EVENT_DATA		0x00000004u	/* in an event: it is from an Event Data TRB */
enum {
	TRB_NORMAL = 1, TRB_SETUP, TRB_DATA, TRB_STATUS, TRB_ISOCH, TRB_LINK, TRB_EVENT_DATA, TRB_NOOP,
	CR_ENABLE_SLOT, CR_DISABLE_SLOT, CR_ADDRESS_DEVICE, CR_CONFIGURE, CR_EVALUATE, CR_RESET_ENDPOINT, CR_STOP_ENDPOINT,
	CR_SET_DEQUEUE, CR_RESET_DEVICE, CR_NOOP = 23,
	EV_TRANSFER = 32, EV_COMMAND, EV_PORT, EV_CONTROLLER = 37, EV_WRAP = 39,
	EV_NEC = 48, CR_NEC_FIRMWARE	/* of this chip: the version of its firmware */
};
#define NEC_FIRMWARE		0x3034u

/* completion codes (6.4.5) */
enum {
	CC_SUCCESS = 1, CC_BABBLE = 3, CC_TRANSACTION = 4, CC_TRB = 5, CC_STALL = 6, CC_NO_SLOTS = 9, CC_SLOT_NOT_ENABLED = 11,
	CC_EP_NOT_ENABLED = 12, CC_SHORT = 13, CC_PARAMETER = 17, CC_CONTEXT_STATE = 19, CC_RING_FULL = 21, CC_RING_STOPPED = 24,
	CC_STOPPED = 26, CC_STOPPED_LENGTH = 27
};

/* states in the contexts */
enum : uint8_t { SLOT_ENABLED = 0, SLOT_DEFAULT, SLOT_ADDRESSED, SLOT_CONFIGURED };
enum : uint8_t { EP_DISABLED = 0, EP_RUNNING, EP_HALTED, EP_STOPPED, EP_ERROR };
enum { TYPE_CONTROL = 4, TYPE_INTERRUPT_OUT = 3, TYPE_INTERRUPT_IN = 7 };

#define CONTEXT			32u		/* bytes */
#define MICROFRAME_MS		0.125
#define SOON_MS			0.01		/* from the doorbell to the work */
#define KEEP_FAST		16u		/* micro-frames without work until only each 8th is looked at */
#define BURST			16u		/* packets for an endpoint until it is the next one's turn */
#define EVENTS_MAX		(4096u * 16u)	/* bytes that wait for room in the event ring */

/* bytes a micro-frame has room for: about 400 MB/s, and 13 packets of 512 bytes with 480 Mbit/s */
#define SUPER_BYTES		50000
#define HIGH_BYTES		7500
#define HIGH_OVERHEAD		55
#define SUPER_OVERHEAD		24
#define TD_TRBS			4096u		/* no transfer has more. The guest may have made a ring without an end */

struct TRB {
	uint32_t at;
	uint32_t d[4];
	unsigned int type(void) const { return TRB_TYPE(d[3]); }
	bool is(uint32_t flag) const { return (d[3] & flag) != 0; }
	void read(uint32_t a) {
		at = a;
		for (unsigned int i=0;i < 4;i++) d[i] = physdev_readd(a + i * 4u);
	}
};

/* a position in a ring */
struct Cursor {
	uint32_t at;
	bool cycle;
	void next(void) { at += 16u; }
	void follow(const TRB &link) {
		at = link.d[0] & ~15u;
		if (link.is(TRB_TOGGLE)) cycle = !cycle;
	}
};

class XHCI : public USBController {
public:
	XHCI(unsigned int index_,unsigned int irq_,unsigned int ports_) : USBController(index_,irq_,ports_) {}

	USBSpeed speed_of(uint8_t kind) const override { return kind == USBDevice::KIND_STORAGE ? USBSpeed::Super : USBSpeed::High; }
	void reset(void) override;
	uint32_t read(unsigned int reg) override;
	void write(unsigned int reg,uint32_t v,uint32_t mask) override;
	void event(unsigned int kind) override;
	void state(USBState &s) override;
	void port_changed(unsigned int p) override;
	void update_irq(void) override;

private:
	static const unsigned int MODERATION = 1;	/* kinds of events, besides those of the base class */
	static const unsigned int WRAP = 2;

	struct Endpoint {
		uint8_t state,type,interval,errors;
		uint16_t packet;
		bool active;		/* there may be something in the ring */
		bool in_td;		/* in the middle of a transfer */
		bool skipping;		/* a short packet ended it: to its end */
		bool data_event;	/* an Event Data TRB was seen since */
		bool to_host;
		Cursor cursor;
		uint32_t pos;		/* in the TRB there */
		uint32_t total;		/* bytes of the transfer, for Event Data TRBs */
		uint32_t residue;	/* of the short packet */
		uint32_t next_poll;	/* micro-frame, interrupt endpoints */
	};
	struct Slot {
		bool enabled;
		uint8_t state,port;	/* port: from 1 */
		uint32_t context;
		Endpoint ep[ENDPOINTS];
	};
	enum Result { Idle, Waiting, Moved, Full };

	/* the first ones of the ports are for USB 2.0 */
	unsigned int roots(void) const { return ports * 2u; }
	bool is_super(unsigned int root) const { return root >= ports; }
	USBDevice *device_on(unsigned int root) const {
		USBDevice *d = device[root % ports];
		return d != NULL && (d->speed == USBSpeed::Super) == is_super(root) ? d : NULL;
	}
	bool root_enabled(unsigned int root) const {
		return (port[root] & (PORT_PED | PORT_PR)) == PORT_PED && PORT_PLS_OF(port[root]) == LINK_U0;
	}
	bool port_enabled(unsigned int p) const override { return root_enabled(p) || root_enabled(p + ports); }

	bool running(void) const { return (command & CMD_RS) != 0; }
	uint32_t micro(void) const { return running() ? micro_base + (uint32_t)(int64_t)((PIC_FullIndex() - start) / MICROFRAME_MS + 0.001) : micro_base; }

	void connect(unsigned int root);
	void port_status(unsigned int root,uint32_t changes);
	void port_event(unsigned int root);
	void write_port(unsigned int root,uint32_t bits,uint32_t mask);
	void write_command(uint32_t to);

	void post(uint32_t d0,uint32_t d1,uint32_t d2,uint32_t d3,bool wake = true);
	void flush(void);
	void ring_segment(void);
	uint32_t ring_after(uint32_t at,uint32_t left) const;
	void interrupt(void);

	void commands(void);
	unsigned int execute(const TRB &t,unsigned int &slot);
	unsigned int address_device(Slot &s,unsigned int number,const TRB &t);
	unsigned int configure(Slot &s,const TRB &t);
	unsigned int evaluate(Slot &s,const TRB &t);
	void load_endpoint(Slot &s,unsigned int dci,uint32_t from);
	void copy_slot(Slot &s,uint32_t from,uint8_t state,unsigned int address);
	void set_slot_state(Slot &s,uint8_t state);
	void set_endpoint_state(Slot &s,unsigned int dci,uint8_t state);

	void doorbell(unsigned int slot,uint32_t v);
	void soon(void);
	void work(void);
	bool current(unsigned int slot,unsigned int dci,TRB &t);
	void transfer_event(unsigned int slot,unsigned int dci,const TRB &t,unsigned int code,uint32_t length);
	unsigned int gather(const Endpoint &e,uint8_t *data,unsigned int most,bool &complete) const;
	void consume(unsigned int slot,unsigned int dci,const uint8_t *data,uint32_t n);
	void skip(unsigned int slot,unsigned int dci);
	void stop(unsigned int slot,unsigned int dci,uint8_t state,const TRB &t,unsigned int code);
	Result packet(unsigned int slot,unsigned int dci);

	uint32_t command = 0,status = 0,notify,config,contexts;
	Cursor ring;			/* of the commands */
	bool ring_running;
	uint32_t port[USB_MAX_PORTS * 2] = {};
	uint32_t port_power[USB_MAX_PORTS * 2];
	Slot slots[SLOTS + 1];

	uint32_t iman,imod,segments,segment_table,dequeue;	/* the event ring */
	uint32_t segment,enqueue,room;	/* where the controller is in it. room: TRBs left in this segment */
	bool enqueue_cycle,ring_start;
	bool wake;			/* there are events that want an interrupt */
	double quiet;			/* no interrupt until then */
	std::vector<uint8_t> waiting;	/* events that the ring has no room for */

	double start;			/* time of micro_base */
	uint32_t micro_base;
	uint32_t budget_of;		/* the micro-frame */
	int budget[2];			/* high speed, super speed: bytes left in it */
	uint32_t idle;
	bool hurried;			/* the work is due after SOON_MS */
};

USBController *USB_CreateXHCI(unsigned int index,unsigned int irq,unsigned int ports) {
	return new XHCI(index,irq,ports);
}

/* ---- reset, ports ---- */

void XHCI::reset(void) {
	for (unsigned int k=0;k < KINDS;k++) unschedule(k);
	command = status = notify = config = contexts = 0;
	ring.at = 0;
	ring.cycle = ring_running = false;
	memset(slots,0,sizeof(slots));
	iman = segments = segment_table = dequeue = 0;
	imod = 4000;
	segment = enqueue = room = 0;
	enqueue_cycle = ring_start = true;
	wake = false;
	quiet = start = 0;
	waiting.clear();
	micro_base = budget_of = idle = 0;
	budget[0] = budget[1] = 0;
	hurried = false;
	for (unsigned int r=0;r < roots();r++) {
		port[r] = PORT_PP | PORT_PLS(LINK_RXDETECT);
		port_power[r] = 0;
		connect(r);
	}
	update_irq();
}

/* A device is there. With USB 3.0 the link gets ready without the guest, with 2.0 the guest has to reset the port */
void XHCI::connect(unsigned int root) {
	USBDevice *d = device_on(root);
	uint32_t &p = port[root];

	p &= ~(PORT_CCS | PORT_PED | PORT_PR | PORT_PLS(15u) | PORT_SPEED(15u));
	if (d == NULL) {
		p |= PORT_PLS(LINK_RXDETECT);
		return;
	}
	d->bus_reset();
	p |= PORT_CCS | (is_super(root) ? PORT_PED | PORT_PLS(LINK_U0) | PORT_SPEED(4u) : PORT_PLS(LINK_POLLING) | PORT_SPEED(3u));
	port_status(root,PORT_CSC);
}

void XHCI::port_changed(unsigned int p) {
	for (unsigned int r=p;r < roots();r += ports) {
		const bool was = (port[r] & PORT_CCS) != 0;
		if (!was && device_on(r) == NULL) continue;
		unschedule(PORT_RESET + r);
		connect(r);
		if (was) port_status(r,PORT_CSC);
	}
}

/* an event only for the first change, until the guest has cleared them all (4.19.2) */
void XHCI::port_status(unsigned int root,uint32_t changes) {
	const bool first = (port[root] & PORT_CHANGES) == 0;

	port[root] |= changes;
	status |= STS_PCD;
	if (first && running()) port_event(root);
}

void XHCI::port_event(unsigned int root) {
	post((root + 1u) << 24u,0,CC_SUCCESS << 24u,EV_PORT << 10u);
}

void XHCI::write_port(unsigned int root,uint32_t bits,uint32_t mask) {
	uint32_t &p = port[root];

	p &= ~(bits & PORT_CHANGES);
	p = (p & ~(PORT_WAKE & mask)) | (bits & PORT_WAKE);

	if ((bits & PORT_PR) || (is_super(root) && (bits & PORT_WPR))) {
		if (p & PORT_PR) return;
		p = (p & ~PORT_PED) | PORT_PR;
		if (bits & PORT_WPR) p |= PORT_WPR; /* reads as 0 */
		schedule(PORT_RESET + root,is_super(root) ? 1.0 : 10.0);
		return;
	}
	if (bits & PORT_PED) {
		p &= ~(PORT_PED | PORT_PLS(15u));
		p |= PORT_PLS(LINK_DISABLED);
		/* the device of a USB 3.0 port is not seen any more */
		if (is_super(root)) p &= ~(PORT_CCS | PORT_SPEED(15u));
		else if (!(p & PORT_CCS)) p = (p & ~PORT_PLS(15u)) | PORT_PLS(LINK_RXDETECT);
		return;
	}
	if (!(bits & PORT_LWS)) return;

	const unsigned int to = PORT_PLS_OF(bits),from = PORT_PLS_OF(p);
	if (to == LINK_RXDETECT) {
		if (is_super(root) && from == LINK_DISABLED) connect(root);
	}
	else if (p & PORT_PED) {
		if (to == LINK_U3 || (to == LINK_RESUME && from == LINK_U3 && !is_super(root)) || to == LINK_U0) {
			p = (p & ~PORT_PLS(15u)) | PORT_PLS(to);
			if (to == LINK_U0 && (from == LINK_U3 || from == LINK_RESUME)) {
				port_status(root,PORT_PLC);
				soon();
			}
		}
	}
}

/* ---- registers ---- */

uint32_t XHCI::read(unsigned int reg) {
	if (reg >= PORTS && reg < PORTS + roots() * 16u) {
		const unsigned int r = (reg - PORTS) / 16u;
		if ((reg & 15u) == 0) return port[r] & ~PORT_WPR;
		return (reg & 15u) == 4 ? port_power[r] : 0u;
	}
	switch (reg) {
		case 0x00: return 0x00960000u | OPERATIONAL;	/* version 0.96, length of the capability registers */
		case 0x04: return SLOTS | (1u << 8u) | (roots() << 24u);	/* one interrupter */
		case 0x08: return 4u << 4u;			/* 16 segments of the event ring, no scratchpad */
		case 0x10: return (EXTENDED / 4u) << 16u;	/* 32-bit addresses, contexts of 32 bytes */
		case 0x14: return DOORBELLS;
		case 0x18: return RUNTIME;

		case OPERATIONAL + 0x00: return command;
		case OPERATIONAL + 0x04: return status | (running() ? 0u : STS_HCH);
		case OPERATIONAL + 0x08: return 1;		/* pages of 4 KB */
		case OPERATIONAL + 0x14: return notify;
		case OPERATIONAL + 0x18: return ring_running ? CR_RUNNING : 0u;
		case OPERATIONAL + 0x30: return contexts;
		case OPERATIONAL + 0x38: return config;

		/* which ports are for which USB (7.2) */
		case EXTENDED + 0x00: return 0x02000402u;
		case EXTENDED + 0x04: return 0x20425355u;	/* "USB " */
		case EXTENDED + 0x08: return (ports << 8u) | 1u;
		case EXTENDED + 0x10: return 0x03000002u;
		case EXTENDED + 0x14: return 0x20425355u;
		case EXTENDED + 0x18: return (ports << 8u) | (ports + 1u);

		case RUNTIME + 0x00: return micro() & 0x3FFFu;
		case RUNTIME + 0x20: return iman;
		case RUNTIME + 0x24: return imod;
		case RUNTIME + 0x28: return segments;
		case RUNTIME + 0x30: return segment_table;
		case RUNTIME + 0x38: return dequeue;
		default: return 0;
	}
}

void XHCI::write(unsigned int reg,uint32_t v,uint32_t mask) {
	const uint32_t bits = v & mask;
	auto to = [&](uint32_t now) { return (now & ~mask) | bits; };

	if (reg >= PORTS && reg < PORTS + roots() * 16u) {
		const unsigned int r = (reg - PORTS) / 16u;
		if ((reg & 15u) == 0) write_port(r,bits,mask);
		else if ((reg & 15u) == 4) port_power[r] = to(port_power[r]);
		return;
	}
	if (reg >= DOORBELLS && reg <= DOORBELLS + SLOTS * 4u) {
		doorbell((reg - DOORBELLS) / 4u,bits);
		return;
	}
	switch (reg) {
		case OPERATIONAL + 0x00: write_command(to(command)); break;
		case OPERATIONAL + 0x04: status &= ~(bits & STS_CLEARED); break;
		case OPERATIONAL + 0x14: notify = to(notify) & 0xFFFFu; break;
		case OPERATIONAL + 0x18:
			if (!ring_running) {
				ring.at = to(ring.at) & ~63u;
				ring.cycle = (bits & 1u) != 0;
			}
			else if (bits & CR_STOP) { /* a command is never left half done */
				ring_running = false;
				post(ring.at,0,CC_RING_STOPPED << 24u,EV_COMMAND << 10u);
			}
			break;
		case OPERATIONAL + 0x30: contexts = to(contexts) & ~63u; break;
		case OPERATIONAL + 0x38: config = to(config) & 0xFFu; break;

		case RUNTIME + 0x20:
			iman = (iman & ~(IMAN_IE & mask)) | (bits & IMAN_IE);
			if (bits & iman & IMAN_IP) {
				iman &= ~IMAN_IP;
				quiet = PIC_FullIndex() + (imod & 0xFFFFu) * 0.00025;
			}
			interrupt();
			break;
		case RUNTIME + 0x24:
			imod = to(imod);
			if ((mask & 0xFFFFu) && (imod & 0xFFFFu) == 0) quiet = 0;
			interrupt();
			break;
		case RUNTIME + 0x28: segments = to(segments) & 0xFFFFu; break;
		case RUNTIME + 0x30:
			segment_table = to(segment_table) & ~63u;
			ring_start = true;
			break;
		case RUNTIME + 0x38:
			dequeue = (to(dequeue) & ~ERDP_EHB) | (dequeue & ~bits & ERDP_EHB);
			if (!ring_start && (dequeue & ~15u) == enqueue) wake = false; /* all read */
			if (!waiting.empty()) {
				flush();
				if (waiting.empty()) soon();
			}
			interrupt();
			break;
		default: break;
	}
}

void XHCI::write_command(uint32_t to) {
	if (to & CMD_HCRST) {
		reset();
		return;
	}
	/* nothing of the state gets lost here, but the guest's driver sets everything up again if this fails */
	if (to & CMD_CRS) status |= STS_SRE;

	const uint32_t before = command;
	const uint32_t now = micro();
	command = to & CMD_USED;
	if ((before ^ command) & CMD_RS) {
		micro_base = now;
		start = PIC_FullIndex();
		if (running()) {
			for (unsigned int r=0;r < roots();r++)
				if (port[r] & PORT_CHANGES) port_event(r);
			flush();
			soon();
		}
		else {
			ring_running = false;
			unschedule(FRAME);
			hurried = false;
		}
	}
	if ((before ^ command) & (CMD_RS | CMD_EWE)) {
		unschedule(WRAP);
		if ((command & CMD_RS) && (command & CMD_EWE)) schedule(WRAP,(0x4000u - (now & 0x3FFFu)) * MICROFRAME_MS);
	}
	update_irq();
}

/* ---- events and interrupts ---- */

void XHCI::update_irq(void) {
	set_irq((command & CMD_INTE) && (iman & IMAN_IE) && (iman & IMAN_IP));
}

/* 4.17: not while the guest is working on the events, and not too often */
void XHCI::interrupt(void) {
	if (wake && !(dequeue & ERDP_EHB) && !(iman & IMAN_IP)) {
		const double left = quiet - PIC_FullIndex();
		unschedule(MODERATION);
		/* less than 0.1 us is over: the times are rounded, and so short a delay could be none at all, again and again */
		if (left > 0.0001) schedule(MODERATION,left);
		else {
			iman |= IMAN_IP;
			dequeue |= ERDP_EHB;
			status |= STS_EINT;
		}
	}
	update_irq();
}

/* start with the segment that is next */
void XHCI::ring_segment(void) {
	const uint32_t entry = segment_table + segment * 16u;
	enqueue = physdev_readd(entry) & ~63u;
	room = physdev_readd(entry + 8u) & 0xFFFFu;
	if (room == 0) room = 1;
}

/* the place after this one */
uint32_t XHCI::ring_after(uint32_t at,uint32_t left) const {
	if (left > 1u) return at + 16u;
	const uint32_t next = segment + 1u < segments ? segment + 1u : 0u;
	return physdev_readd(segment_table + next * 16u) & ~63u;
}

/* write events to the ring as long as there is room (4.9.4) */
void XHCI::flush(void) {
	if (!bus_master || !running() || segments == 0) return;
	if (ring_start) {
		ring_start = false;
		segment = 0;
		enqueue_cycle = true;
		ring_segment();
	}
	size_t done = 0;
	while (done < waiting.size()) {
		const uint32_t next = ring_after(enqueue,room);
		if (next == (dequeue & ~15u)) break; /* full */

		uint32_t d[4];
		for (unsigned int i=0;i < 4;i++) d[i] = host_readd(&waiting[done + i * 4u]);
		if (room > 2u && next + 16u == (dequeue & ~15u)) { /* the last place is for this event */
			d[0] = d[1] = 0;
			d[2] = CC_RING_FULL << 24u;
			d[3] = EV_CONTROLLER << 10u;
		}
		else done += 16u;
		if (!(d[3] & TRB_BEI)) wake = true;
		d[3] = (d[3] & ~(TRB_BEI | TRB_CYCLE)) | (enqueue_cycle ? TRB_CYCLE : 0u);
		for (unsigned int i=0;i < 4;i++) physdev_writed(enqueue + i * 4u,d[i]);

		if (--room != 0) enqueue += 16u;
		else {
			if (++segment >= segments) {
				segment = 0;
				enqueue_cycle = !enqueue_cycle;
			}
			ring_segment();
		}
	}
	waiting.erase(waiting.begin(),waiting.begin() + (std::ptrdiff_t)done);
	interrupt();
}

void XHCI::post(uint32_t d0,uint32_t d1,uint32_t d2,uint32_t d3,bool wake_) {
	uint8_t e[16];

	if (waiting.size() + sizeof(e) > EVENTS_MAX) {
		LOG(LOG_MISC,LOG_WARN)("USB: xHCI events are lost, the guest does not read them");
		return;
	}
	host_writed(e,d0);
	host_writed(e + 4,d1);
	host_writed(e + 8,d2);
	host_writed(e + 12,d3 | (wake_ ? 0u : TRB_BEI));
	waiting.insert(waiting.end(),e,e + sizeof(e));
	flush();
}

/* ---- commands (4.6) ---- */

void XHCI::commands(void) {
	for (unsigned int count=0;ring_running && bus_master && waiting.empty() && count < 1024;count++) {
		TRB t;
		t.read(ring.at);
		if (t.is(TRB_CYCLE) != ring.cycle) return;
		if (t.type() == TRB_LINK) {
			ring.follow(t);
			continue;
		}
		ring.next();

		unsigned int slot = t.d[3] >> 24u;
		if (t.type() == CR_NEC_FIRMWARE) {
			post(t.at,0,(CC_SUCCESS << 24u) | NEC_FIRMWARE,EV_NEC << 10u);
			continue;
		}
		const unsigned int code = execute(t,slot);
		post(t.at,0,code << 24u,(EV_COMMAND << 10u) | (slot << 24u));
	}
}

void XHCI::set_slot_state(Slot &s,uint8_t state) {
	s.state = state;
	physdev_writed(s.context + 12u,(physdev_readd(s.context + 12u) & 0x07FFFFFFu) | ((uint32_t)state << 27u));
}

/* with the position in the ring */
void XHCI::set_endpoint_state(Slot &s,unsigned int dci,uint8_t state) {
	const uint32_t c = s.context + dci * CONTEXT;
	Endpoint &e = s.ep[dci];

	e.state = state;
	physdev_writed(c,(physdev_readd(c) & ~7u) | state);
	physdev_writed(c + 8u,e.cursor.at | (e.cursor.cycle ? 1u : 0u));
	physdev_writed(c + 12u,0);
}

/* take over an endpoint of an input context: it runs from now on */
void XHCI::load_endpoint(Slot &s,unsigned int dci,uint32_t from) {
	Endpoint &e = s.ep[dci];
	uint32_t c[CONTEXT / 4u];

	for (unsigned int i=0;i < CONTEXT / 4u;i++) c[i] = physdev_readd(from + i * 4u);
	memset(&e,0,sizeof(e));
	e.interval = (uint8_t)(std::min)((c[0] >> 16u) & 0xFFu,15u);
	e.errors = (uint8_t)((c[1] >> 1u) & 3u);
	e.type = (uint8_t)((c[1] >> 3u) & 7u);
	e.packet = (uint16_t)(std::min)(c[1] >> 16u,(uint32_t)USB_MAX_PACKET);
	e.cursor.at = c[2] & ~15u;
	e.cursor.cycle = (c[2] & 1u) != 0;
	e.next_poll = micro();
	for (unsigned int i=0;i < CONTEXT / 4u;i++) physdev_writed(s.context + dci * CONTEXT + i * 4u,c[i]);
	set_endpoint_state(s,dci,EP_RUNNING);
}

void XHCI::copy_slot(Slot &s,uint32_t from,uint8_t state,unsigned int address) {
	for (unsigned int i=0;i < 3;i++) physdev_writed(s.context + i * 4u,physdev_readd(from + i * 4u));
	physdev_writed(s.context + 12u,address);
	set_slot_state(s,state);
}

unsigned int XHCI::address_device(Slot &s,unsigned int number,const TRB &t) {
	const uint32_t input = t.d[0] & ~15u;
	const uint32_t in_slot = input + CONTEXT;
	const unsigned int root = (physdev_readd(in_slot + 4u) >> 16u) & 0xFFu;

	if (s.state != SLOT_ENABLED && (s.state != SLOT_DEFAULT || t.is(TRB_BSR))) return CC_CONTEXT_STATE;
	if ((physdev_readd(input + 4u) & 3u) != 3u) return CC_PARAMETER;
	/* no hubs: the device is on the port itself */
	if (root < 1 || root > roots() || (physdev_readd(in_slot) & 0xFFFFFu) != 0) return CC_PARAMETER;
	if (((physdev_readd(input + 2u * CONTEXT + 4u) >> 3u) & 7u) != TYPE_CONTROL) return CC_PARAMETER;

	s.port = (uint8_t)root;
	s.context = physdev_readd(contexts + number * 8u) & ~63u;
	if (!t.is(TRB_BSR)) {
		uint8_t request[8] = { 0x00,0x05,(uint8_t)number,0,0,0,0,0 },none[USB_MAX_PACKET];
		USBDevice *d = root_enabled(root - 1u) ? device_on(root - 1u) : NULL;
		if (d == NULL) return CC_TRANSACTION;
		if (d->transaction(USBPid::Setup,0,request,8) != 8 || d->transaction(USBPid::In,0,none,sizeof(none)) != 0) return CC_TRANSACTION;
	}
	copy_slot(s,in_slot,t.is(TRB_BSR) ? SLOT_DEFAULT : SLOT_ADDRESSED,t.is(TRB_BSR) ? 0u : number);
	load_endpoint(s,1,input + 2u * CONTEXT);
	return CC_SUCCESS;
}

unsigned int XHCI::configure(Slot &s,const TRB &t) {
	const uint32_t input = t.d[0] & ~15u;
	uint32_t drop,add;

	if (s.state != SLOT_ADDRESSED && s.state != SLOT_CONFIGURED) return CC_CONTEXT_STATE;
	if (t.is(TRB_BEI)) {
		drop = ~3u;
		add = 0;
	}
	else {
		drop = physdev_readd(input) & ~3u;
		add = physdev_readd(input + 4u);
	}
	for (unsigned int d=2;d < ENDPOINTS;d++) {
		if (!(add & (1u << d))) continue;
		const unsigned int type = (physdev_readd(input + (d + 1u) * CONTEXT + 4u) >> 3u) & 7u;
		/* an even number is an endpoint for output */
		if (type == 0 || (type != TYPE_CONTROL && (type > TYPE_CONTROL) != ((d & 1u) != 0))) return CC_PARAMETER;
	}
	bool any = false;
	for (unsigned int d=2;d < ENDPOINTS;d++) {
		if ((drop & (1u << d)) && s.ep[d].state != EP_DISABLED) {
			set_endpoint_state(s,d,EP_DISABLED);
			memset(&s.ep[d],0,sizeof(s.ep[d]));
		}
		if (add & (1u << d)) load_endpoint(s,d,input + (d + 1u) * CONTEXT);
		if (s.ep[d].state != EP_DISABLED) any = true;
	}
	if ((add & 1u) && !t.is(TRB_BEI)) /* the number of contexts */
		physdev_writed(s.context,(physdev_readd(s.context) & 0x07FFFFFFu) | (physdev_readd(input + CONTEXT) & 0xF8000000u));
	set_slot_state(s,any ? SLOT_CONFIGURED : SLOT_ADDRESSED);
	return CC_SUCCESS;
}

unsigned int XHCI::evaluate(Slot &s,const TRB &t) {
	const uint32_t input = t.d[0] & ~15u;
	const uint32_t add = physdev_readd(input + 4u);
	auto part = [&](uint32_t offset,uint32_t from,uint32_t mask) {
		physdev_writed(s.context + offset,(physdev_readd(s.context + offset) & ~mask) | (physdev_readd(from) & mask));
	};

	if (s.state == SLOT_ENABLED) return CC_CONTEXT_STATE;
	if (add & 1u) {
		part(4u,input + CONTEXT + 4u,0x0000FFFFu);	/* maximum exit latency */
		part(8u,input + CONTEXT + 8u,0xFFC00000u);	/* interrupter */
	}
	if (add & 2u) { /* the packet size of the control endpoint */
		part(CONTEXT + 4u,input + 2u * CONTEXT + 4u,0xFFFF0000u);
		s.ep[1].packet = (uint16_t)(std::min)(physdev_readd(s.context + CONTEXT + 4u) >> 16u,(uint32_t)USB_MAX_PACKET);
	}
	return CC_SUCCESS;
}

unsigned int XHCI::execute(const TRB &t,unsigned int &slot) {
	const unsigned int type = t.type();

	if (type == CR_NOOP) return CC_SUCCESS;
	if (type == CR_ENABLE_SLOT) {
		for (slot=1;slot <= (std::min)(config,SLOTS);slot++) {
			if (slots[slot].enabled) continue;
			memset(&slots[slot],0,sizeof(slots[slot]));
			slots[slot].enabled = true;
			return CC_SUCCESS;
		}
		slot = 0;
		return CC_NO_SLOTS;
	}
	if (type < CR_DISABLE_SLOT || type > CR_RESET_DEVICE) {
		LOG(LOG_MISC,LOG_DEBUG)("USB: xHCI command %u is not supported",type);
		return CC_TRB;
	}
	if (slot < 1 || slot > SLOTS || !slots[slot].enabled) return CC_SLOT_NOT_ENABLED;

	Slot &s = slots[slot];
	switch (type) {
		case CR_DISABLE_SLOT:
			if (s.state != SLOT_ENABLED) set_slot_state(s,SLOT_ENABLED);
			memset(&s,0,sizeof(s));
			return CC_SUCCESS;
		case CR_ADDRESS_DEVICE: return address_device(s,slot,t);
		case CR_CONFIGURE: return configure(s,t);
		case CR_EVALUATE: return evaluate(s,t);
		case CR_RESET_DEVICE:
			if (s.state != SLOT_ADDRESSED && s.state != SLOT_CONFIGURED) return CC_CONTEXT_STATE;
			for (unsigned int d=2;d < ENDPOINTS;d++) {
				if (s.ep[d].state == EP_DISABLED) continue;
				set_endpoint_state(s,d,EP_DISABLED);
				memset(&s.ep[d],0,sizeof(s.ep[d]));
			}
			physdev_writed(s.context,(physdev_readd(s.context) & 0x07FFFFFFu) | (1u << 27u));
			physdev_writed(s.context + 12u,0);
			set_slot_state(s,SLOT_DEFAULT);
			return CC_SUCCESS;
		default: break;
	}

	/* those for one endpoint */
	const unsigned int dci = (t.d[3] >> 16u) & 31u;
	if (dci == 0) return CC_TRB;
	Endpoint &e = s.ep[dci];
	if (s.state == SLOT_ENABLED) return CC_CONTEXT_STATE;
	if (e.state == EP_DISABLED) return CC_EP_NOT_ENABLED;
	switch (type) {
		case CR_RESET_ENDPOINT:
			if (e.state != EP_HALTED) return CC_CONTEXT_STATE;
			set_endpoint_state(s,dci,EP_STOPPED);
			return CC_SUCCESS;
		case CR_STOP_ENDPOINT: {
			if (e.state != EP_RUNNING) return CC_CONTEXT_STATE;
			TRB at;
			const bool there = current(slot,dci,at);
			/* table 4-2: at a request that is not done, even if nothing of it was moved, or where there is none */
			if (there && !e.skipping && at.type() != TRB_EVENT_DATA && at.type() != TRB_NOOP) stop(slot,dci,EP_STOPPED,at,CC_STOPPED);
			else {
				at.at = e.cursor.at;
				at.d[2] = 0;
				at.d[3] = 0;
				stop(slot,dci,EP_STOPPED,at,CC_STOPPED_LENGTH);
			}
			return CC_SUCCESS;
		}
		default: /* CR_SET_DEQUEUE */
			if (e.state != EP_STOPPED && e.state != EP_ERROR) return CC_CONTEXT_STATE;
			e.cursor.at = t.d[0] & ~15u;
			e.cursor.cycle = (t.d[0] & 1u) != 0;
			e.pos = e.total = e.residue = 0;
			e.in_td = e.skipping = e.data_event = false;
			set_endpoint_state(s,dci,EP_STOPPED);
			return CC_SUCCESS;
	}
}

/* ---- transfers ---- */

void XHCI::doorbell(unsigned int slot,uint32_t v) {
	const unsigned int target = v & 0xFFu;

	if (!running()) return;
	if (slot == 0) {
		if (target != 0) return;
		ring_running = true;
		soon();
		return;
	}
	if (!slots[slot].enabled || target < 1 || target >= ENDPOINTS) return;
	Endpoint &e = slots[slot].ep[target];
	if (e.state == EP_STOPPED) set_endpoint_state(slots[slot],target,EP_RUNNING);
	if (e.state != EP_RUNNING) return;
	e.active = true;
	soon();
}

void XHCI::soon(void) {
	if (!running() || hurried) return;
	unschedule(FRAME);
	hurried = true;
	idle = 0;
	schedule(FRAME,SOON_MS);
}

void XHCI::event(unsigned int kind) {
	if (kind == FRAME) {
		hurried = false;
		if (running()) work();
	}
	else if (kind == MODERATION) interrupt();
	else if (kind == WRAP) {
		post(0,0,CC_SUCCESS << 24u,EV_WRAP << 10u);
		schedule(WRAP,0x4000u * MICROFRAME_MS);
	}
	else if (kind >= PORT_RESET && kind < PORT_RESET + roots()) {
		const unsigned int r = kind - PORT_RESET;
		uint32_t &p = port[r];
		const uint32_t done = PORT_PRC | ((p & PORT_WPR) ? PORT_WRC : 0u);

		if (!(p & PORT_PR)) return;
		p &= ~(PORT_PR | PORT_WPR | PORT_PED | PORT_PLS(15u) | PORT_SPEED(15u) | PORT_CCS);
		if (device_on(r) != NULL) {
			device_on(r)->bus_reset();
			p |= PORT_CCS | PORT_PED | PORT_PLS(LINK_U0) | PORT_SPEED(is_super(r) ? 4u : 3u);
		}
		else p |= PORT_PLS(LINK_RXDETECT);
		port_status(r,done);
	}
}

/* everything that can be done now: until all rings are empty, the devices are not ready, or the micro-frame is full */
void XHCI::work(void) {
	const uint32_t now = micro();
	bool full = false,moved = false,any = true;

	if (!bus_master) return;
	if (budget_of != now) {
		budget_of = now;
		budget[0] = HIGH_BYTES;
		budget[1] = SUPER_BYTES;
	}
	flush();
	commands();
	while (any && waiting.empty()) {
		any = false;
		for (unsigned int s=1;s <= SLOTS;s++) {
			if (!slots[s].enabled) continue;
			for (unsigned int d=1;d < ENDPOINTS;d++) {
				Endpoint &e = slots[s].ep[d];
				const bool interrupts = e.type == TYPE_INTERRUPT_IN || e.type == TYPE_INTERRUPT_OUT;
				if (e.state != EP_RUNNING || !e.active) continue;
				if (interrupts && (int32_t)(now - e.next_poll) < 0) continue;
				for (unsigned int i=0;i < (interrupts ? 1u : BURST);i++) {
					const Result r = packet(s,d);
					if (r == Full) full = true;
					if (r != Moved) break;
					moved = true;
					if (!interrupts) any = true;
					if (e.state != EP_RUNNING || !waiting.empty()) break;
				}
				if (interrupts) e.next_poll = now + (1u << e.interval);
			}
		}
	}
	if (!waiting.empty()) return; /* until the guest has read events */

	/* when is there something to do again */
	idle = moved || full ? 0u : (std::min)(idle + 1u,KEEP_FAST);
	uint32_t wait = 0;
	for (unsigned int s=1;s <= SLOTS;s++) {
		if (!slots[s].enabled) continue;
		for (unsigned int d=1;d < ENDPOINTS;d++) {
			const Endpoint &e = slots[s].ep[d];
			if (e.state != EP_RUNNING || !e.active) continue;
			uint32_t w = idle < KEEP_FAST ? 1u : 8u;
			if (e.type == TYPE_INTERRUPT_IN || e.type == TYPE_INTERRUPT_OUT) w = (uint32_t)(std::max)((int32_t)(e.next_poll - now),(int32_t)1);
			if (wait == 0 || w < wait) wait = w;
		}
	}
	if (wait != 0 && !hurried) {
		const double at = start + (now - micro_base + wait) * MICROFRAME_MS - PIC_FullIndex();
		unschedule(FRAME);
		schedule(FRAME,(std::max)(at,SOON_MS));
	}
}

/* the TRB where the endpoint is, behind the links. False: there is none yet */
bool XHCI::current(unsigned int slot,unsigned int dci,TRB &t) {
	Endpoint &e = slots[slot].ep[dci];

	for (unsigned int count=0;count < 256;count++) {
		t.read(e.cursor.at);
		if (t.is(TRB_CYCLE) != e.cursor.cycle) return false;
		if (t.type() != TRB_LINK) return true;
		if (t.is(TRB_IOC)) transfer_event(slot,dci,t,CC_SUCCESS,0);
		e.cursor.follow(t);
	}
	return false;
}

void XHCI::transfer_event(unsigned int slot,unsigned int dci,const TRB &t,unsigned int code,uint32_t length) {
	const bool data = t.type() == TRB_EVENT_DATA;
	post(data ? t.d[0] : t.at,data ? t.d[1] : 0u,(code << 24u) | (length & 0xFFFFFFu),
		(EV_TRANSFER << 10u) | (dci << 16u) | (slot << 24u) | (data ? EVENT_DATA : 0u),!t.is(TRB_BEI));
}

/* The bytes of the transfer from here on, at most this number: counted, and read if they are wanted. Not complete: the guest
 * has not written all of its TRBs */
unsigned int XHCI::gather(const Endpoint &e,uint8_t *data,unsigned int most,bool &complete) const {
	Cursor c = e.cursor;
	uint32_t pos = e.pos;
	unsigned int n = 0;

	complete = true;
	for (unsigned int count=0;count < TD_TRBS;count++) {
		TRB t;
		t.read(c.at);
		if (t.is(TRB_CYCLE) != c.cycle) {
			complete = false;
			return n;
		}
		if (t.type() == TRB_LINK) {
			c.follow(t);
			continue;
		}
		if (t.type() != TRB_EVENT_DATA && t.type() != TRB_NOOP) {
			const uint32_t length = TRB_LENGTH(t.d[2]);
			const uint32_t part = (std::min)(length - (std::min)(pos,length),(uint32_t)(most - n));
			if (data != NULL && part != 0) {
				if (t.is(TRB_IDT)) for (uint32_t i=0;i < part;i++) data[n + i] = physdev_readb(t.at + ((pos + i) & 7u));
				else read_guest(t.d[0] + pos,data + n,part);
			}
			n += part;
			pos = 0;
			if (n == most && most != 0) return n;
		}
		if (!t.is(TRB_CHAIN)) return n;
		c.next();
	}
	complete = false;
	return n;
}

/* n bytes went over the bus: go on in the ring, and report the TRBs that are done with them */
void XHCI::consume(unsigned int slot,unsigned int dci,const uint8_t *data,uint32_t n) {
	Endpoint &e = slots[slot].ep[dci];
	bool first = true;
	TRB t;

	for (unsigned int count=0;count < TD_TRBS && current(slot,dci,t);count++) {
		if (t.type() == TRB_EVENT_DATA) {
			if (t.is(TRB_IOC)) transfer_event(slot,dci,t,CC_SUCCESS,e.total);
			e.total = 0;
		}
		else if (t.type() == TRB_NOOP) {
			if (t.is(TRB_IOC)) transfer_event(slot,dci,t,CC_SUCCESS,0);
		}
		else {
			const uint32_t length = TRB_LENGTH(t.d[2]);
			const uint32_t left = length - (std::min)(e.pos,length);
			const uint32_t part = (std::min)(left,n);

			if (n == 0 && !first && left != 0) return;
			if (data != NULL && part != 0) {
				write_guest(t.d[0] + e.pos,data,part);
				data += part;
			}
			first = false;
			n -= part;
			e.pos += part;
			e.total += part;
			if (part != left) return;
			if (t.is(TRB_IOC)) transfer_event(slot,dci,t,CC_SUCCESS,0);
			e.pos = 0;
		}
		e.cursor.next();
		if (!t.is(TRB_CHAIN)) {
			e.in_td = false;
			return;
		}
	}
}

/* to the end of the transfer after a short packet (4.10.1.1) */
void XHCI::skip(unsigned int slot,unsigned int dci) {
	Endpoint &e = slots[slot].ep[dci];
	TRB t;

	for (unsigned int count=0;count < TD_TRBS && current(slot,dci,t);count++) {
		if (t.is(TRB_IOC)) {
			if (t.type() != TRB_EVENT_DATA) transfer_event(slot,dci,t,CC_SHORT,e.residue);
			else if (!e.data_event) transfer_event(slot,dci,t,CC_SHORT,e.total);
		}
		if (t.type() == TRB_EVENT_DATA) e.data_event = true;
		e.cursor.next();
		if (!t.is(TRB_CHAIN)) {
			e.in_td = e.skipping = false;
			return;
		}
	}
}

/* the endpoint ends here, with an event in any case */
void XHCI::stop(unsigned int slot,unsigned int dci,uint8_t state,const TRB &t,unsigned int code) {
	Endpoint &e = slots[slot].ep[dci];
	const uint32_t length = TRB_LENGTH(t.d[2]);

	e.active = false;
	set_endpoint_state(slots[slot],dci,state);
	transfer_event(slot,dci,t,code,length - (std::min)(e.pos,length));
}

/* one packet to or from an endpoint */
XHCI::Result XHCI::packet(unsigned int slot,unsigned int dci) {
	Slot &s = slots[slot];
	Endpoint &e = s.ep[dci];
	uint8_t data[USB_MAX_PACKET];
	TRB t;

	if (e.skipping) skip(slot,dci);
	if (e.skipping || !current(slot,dci,t)) {
		e.active = false;
		return Idle;
	}
	const unsigned int type = t.type();
	if (!e.in_td) {
		e.total = 0;
		e.data_event = false;
	}
	const unsigned int root = s.port - 1u;
	const bool super = is_super(root);
	const int cost = super ? SUPER_OVERHEAD : HIGH_OVERHEAD;
	if (type == TRB_NOOP || type == TRB_EVENT_DATA) {
		if (cost > budget[super]) return Full;
		budget[super] -= cost;
		consume(slot,dci,NULL,0);
		return Moved;
	}
	if (!e.in_td) {
		if (e.type == TYPE_CONTROL ? type < TRB_SETUP || type > TRB_STATUS : type != TRB_NORMAL) {
			LOG(LOG_MISC,LOG_DEBUG)("USB: xHCI TRB type %u in the ring of endpoint %u",type,dci);
			stop(slot,dci,EP_ERROR,t,CC_TRB);
			return Moved;
		}
		e.to_host = e.type == TYPE_CONTROL ? type != TRB_SETUP && t.is(TRB_DIR_IN) : e.type > TYPE_CONTROL;
	}

	const USBPid pid = type == TRB_SETUP ? USBPid::Setup : (e.to_host ? USBPid::In : USBPid::Out);
	const unsigned int size = pid == USBPid::Setup ? 8u : (unsigned int)e.packet;
	bool complete;

	if ((int)size + cost > budget[super]) return Full;
	const unsigned int want = gather(e,pid == USBPid::In ? NULL : data,size,complete);
	if (!complete) {
		e.active = false;
		return Idle;
	}
	USBDevice *d = root_enabled(root) ? device_on(root) : NULL;
	const int n = d != NULL ? d->transaction(pid,dci / 2u,data,pid == USBPid::In ? size : want) : (int)USB_NO_ANSWER;

	budget[super] -= cost + (std::max)(n,0);
	if (n == USB_NAK || (n == USB_NO_ANSWER && e.errors == 0)) return Waiting;
	if (n == USB_STALL) {
		stop(slot,dci,EP_HALTED,t,CC_STALL);
		return Moved;
	}
	if (n < 0) { /* there would be no answer to the next tries either */
		stop(slot,dci,EP_HALTED,t,CC_TRANSACTION);
		return Moved;
	}
	if (pid == USBPid::In && (unsigned int)n > want) {
		stop(slot,dci,EP_HALTED,t,CC_BABBLE);
		return Moved;
	}
	e.in_td = true;
	consume(slot,dci,pid == USBPid::In ? data : NULL,(uint32_t)n);
	if (pid == USBPid::In && (unsigned int)n < want && e.in_td && current(slot,dci,t)) {
		/* the device has no more */
		e.residue = TRB_LENGTH(t.d[2]) - e.pos;
		if (t.is(TRB_ISP | TRB_IOC)) transfer_event(slot,dci,t,CC_SHORT,e.residue);
		e.pos = 0;
		e.cursor.next();
		e.in_td = e.skipping = t.is(TRB_CHAIN);
		if (e.skipping) skip(slot,dci);
	}
	return Moved;
}

/* ---- save states ---- */

void XHCI::state(USBState &s) {
	s.num(command,status,notify,config,contexts,ring.at,ring.cycle,ring_running);
	s.raw(port,sizeof(port));
	s.raw(port_power,sizeof(port_power));
	for (Slot &x : slots) {
		s.num(x.enabled,x.state,x.port,x.context);
		if (s.loading() && (x.state > SLOT_CONFIGURED || x.port > roots())) s.fail();
		if (!x.enabled) {
			if (s.loading()) memset(x.ep,0,sizeof(x.ep));
			continue;
		}
		for (Endpoint &e : x.ep) {
			s.num(e.state,e.type,e.interval,e.errors,e.packet,e.active,e.in_td,e.skipping,e.data_event,e.to_host);
			s.num(e.cursor.at,e.cursor.cycle,e.pos,e.total,e.residue,e.next_poll);
			if (s.loading() && (e.packet > USB_MAX_PACKET || e.interval > 15 || (e.state != EP_DISABLED && x.port == 0))) s.fail();
			if (!s.good()) return;
		}
	}
	s.num(iman,imod,segments,segment_table,dequeue,segment,enqueue,room,enqueue_cycle,ring_start,wake,quiet);
	s.vec(waiting,EVENTS_MAX);
	if (waiting.size() % 16u) s.fail();
	s.num(start,micro_base,budget_of,budget[0],budget[1],idle,hurried);
}
