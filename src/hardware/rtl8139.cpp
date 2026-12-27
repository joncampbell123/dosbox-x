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


/* Realtek RTL8139C, a PCI Fast Ethernet controller ([ne2000] card type=rtl8139), from Realtek's data sheet "RTL8139C(L)
 * 3.3V Single-Chip Fast Ethernet Controller w/Power Management", revision 1.6. Windows 2000 and later, 64-bit versions
 * included, and Linux come with a driver for it. ne2000.cpp has the connection to the network (backends, IPX, the
 * network drivers of the DOSBox-X DOS kernel), this file has the chip.
 *
 * The 256 bytes of registers are in I/O space (BAR0) and in memory space (BAR1).
 *
 *   Sending: there are 4 descriptors, each with the address (TSAD) and size (TSD) of a frame in guest memory. Writing
 *   TSD with OWN clear starts it. One frame after the other is on the wire for as long as the link speed says.
 *
 *   Receiving: the frames go to one ring in guest memory, each with a 4 byte header (status, length with CRC) and
 *   aligned to 4 bytes. CBR is where the chip writes. CAPR is where the driver reads, minus 16. DOSBox-X gets frames
 *   from the host once in a millisecond, up to dozens at a time. They wait in a queue and arrive one after the other, as
 *   on a wire, or they would not fit in the ring.
 *
 * Not emulated: early interrupts (reported as if the frame came at once), the wake-up functions, the boot ROM, CardBus
 * and flow control. The contents of the serial EEPROM are our own, with the words that the data sheet describes. */

#include <math.h>
#include <string.h>

#include <algorithm>
#include <deque>
#include <vector>

#include "dosbox.h"
#include "inout.h"
#include "hardware.h"
#include "pic.h"
#include "mem.h"
#include "paging.h"
#include "pci_bus.h"
#include "logging.h"
#include "ethernet.h"
#include "eeprom93c46.h"
#include "rtl8139.h"

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);
void Capture_WritePacket(bool send,const unsigned char *buf,size_t len);

extern EthernetConnection* ethernet;

enum {
	RTL_BAR_SIZE = 0x100,
	RTL_FRAME_MAX = 4000,		/* what it receives; longer ones do not come from an Ethernet */
	RTL_SEND_MAX = 1792,		/* largest size in TSD */
	RTL_RX_QUEUE = 256		/* frames that wait, more are lost */
};
/* The CPU can be too slow to read frames as fast as they come from the network, and the ring of a driver can be as small
 * as 16 KB (Windows 2000). When the ring is full, a frame waits up to 50 ms for the driver, as if a switch with flow
 * control held it back, and is lost after that. It looks for room every 0.05 ms. */
static const float RTL_RX_WAIT_STEP = 0.05f;	/* ms */
enum {
	RTL_RX_WAIT_STEPS = 1000,
	RTL_RX_WAIT_IRQ = 20		/* steps from one interrupt to the next */
};

/* PCI clock, which TCTR counts */
static const double RTL_CLOCKS_PER_MS = 33333.333;

enum { /* transmit status of descriptor n, TSD */
	TSD_SIZE = 0x1FFFu,
	TSD_OWN = 1u << 13u,		/* the chip is done with it */
	TSD_TOK = 1u << 15u,
	TSD_ERTXTH = 0x3Fu << 16u,
	TSD_TABT = 1u << 30u,		/* aborted */
	TSD_CRS = 1u << 31u		/* carrier lost */
};

enum : unsigned int { /* command register, CR */
	CR_BUFE = 0x01,			/* receive buffer empty */
	CR_TE = 0x04,
	CR_RE = 0x08,
	CR_RST = 0x10
};

enum { /* ISR, IMR */
	INT_ROK = 0x0001,
	INT_TOK = 0x0004,
	INT_TER = 0x0008,
	INT_RXOVW = 0x0010,
	INT_LINKCHG = 0x0020,
	INT_TIMEOUT = 0x4000,
	INT_ALL = 0xE07F
};

enum { /* RCR */
	RCR_AAP = 0x01,			/* accept: all, */
	RCR_APM = 0x02,			/* own address, */
	RCR_AM = 0x04,			/* multicast (MAR), */
	RCR_AB = 0x08,			/* broadcast */
	RCR_WRAP = 0x80,		/* a frame goes on after the end of the ring */
	RCR_WRITABLE = 0x0F03FFBF
};

enum { /* header of a received frame */
	RSR_ROK = 0x0001,
	RSR_BAR = 0x2000,
	RSR_PAM = 0x4000,
	RSR_MAR = 0x8000
};

enum {
	TCR_CLRABT = 0x00000001,
	TCR_LBK = 0x00060000,		/* loopback, both bits */
	TCR_WRITABLE = 0x030707F0,
	TCR_HWVERID = 0x74000000	/* RTL8139C */
};

enum : unsigned int {
	BMCR_RESET = 0x8000,
	BMCR_SPD = 0x2000,
	BMCR_ANE = 0x1000,
	BMCR_FDX = 0x0100
};

static void RTL8139_TxEvent(Bitu val);
static void RTL8139_RxEvent(Bitu val);
static void RTL8139_TimerEvent(Bitu val);

static uint32_t ether_crc(const uint8_t *p,size_t len) { /* least significant bit first, as it is after a frame */
	static uint32_t table[256];
	if (table[1] == 0) {
		for (unsigned int i=0;i < 256;i++) {
			uint32_t c = i;
			for (unsigned int b=0;b < 8;b++) c = (c & 1u) ? ((c >> 1u) ^ 0xEDB88320u) : (c >> 1u);
			table[i] = c;
		}
	}
	uint32_t crc = 0xFFFFFFFFu;
	while (len--) crc = (crc >> 8u) ^ table[(crc ^ *p++) & 0xFFu];
	return ~crc;
}

/* the bit of the multicast filter: the upper 6 bits of the CRC register, which shifts the other way around */
static unsigned int mcast_bit(const uint8_t *addr) {
	const uint32_t c = ~ether_crc(addr,6);
	unsigned int r = 0;
	for (unsigned int i=0;i < 6;i++) if (c & (1u << i)) r |= 0x20u >> i;
	return r;
}

class RTL8139 {
public:
	/* where it is and what the PCI command register and the power state allow */
	uint32_t		iobase = 0,membase = 0;
	unsigned int		irq = 0;
	bool			bm_enabled = false;
	bool			sleeping = false;	/* power state other than D0 */

	EEPROM_93C46		eeprom;

	uint8_t			idr[8] = {};		/* 00h, MAC address */
	uint32_t		mar[2] = {};		/* 08h, multicast filter */
	uint32_t		tsd[4] = {},tsad[4] = {};
	uint32_t		rbstart = 0;
	uint8_t			cr = 0;
	uint16_t		capr = 0,cbr = 0;
	uint16_t		imr = 0,isr = 0;
	uint32_t		tcr = 0,rcr = 0;
	pic_tickindex_t		tctr_start = 0;		/* when TCTR was 0 */
	uint32_t		mpc = 0;
	uint8_t			eecr = 0;		/* 9346CR, without the data out bit */
	uint8_t			config0 = 0,config1 = 0,config3 = 0,config4 = 0,config5 = 0;
	uint8_t			msr = 0;		/* the flow control bits */
	uint32_t		timerint = 0;
	uint16_t		mulint = 0;
	uint16_t		bmcr = 0,anar = 0;
	uint16_t		dis = 0;		/* link losses */
	uint16_t		nwaytr = 0,cscr = 0;
	uint32_t		phy[3] = {};		/* 78h-83h, no function */
	uint32_t		wake[20] = {};		/* 84h-D3h, wake-up frames, no function */

	bool			link = false,link_changed = false;
	bool			irq_raised = false;
	uint8_t			queue[4] = {};		/* descriptors to send, in the order they were started */
	uint8_t			queued = 0;
	bool			sending = false;	/* the first one of them is on the wire */
	std::vector<uint8_t>	txbuf;
	std::deque< std::vector<uint8_t> > rxqueue;	/* frames that are still on the wire */
	bool			receiving = false;	/* the wire is busy, RTL8139_RxEvent comes when it is free */
	unsigned int		rx_waited = 0;		/* steps that the first frame of the queue has waited for room in the ring */

	bool			io_mapped = false;
	uint32_t		io_mapped_at = 0;
	IO_ReadHandleObject	io_read;
	IO_WriteHandleObject	io_write;
	MEM_Callout_t		mem_cb = MEM_Callout_t_none;

	~RTL8139() {
		PIC_RemoveEvents(RTL8139_TxEvent);
		PIC_RemoveEvents(RTL8139_RxEvent);
		PIC_RemoveEvents(RTL8139_TimerEvent);
		if (irq_raised) PIC_SetIRQLine(irq,PIC_LINE_NE2000,false);
		if (mem_cb != MEM_Callout_t_none) MEM_FreeCallout(mem_cb);
	}

	void update_irq(void) {
		const bool level = !sleeping && (isr & imr) != 0;
		if (level == irq_raised) return;
		irq_raised = level;
		PIC_SetIRQLine(irq,PIC_LINE_NE2000,level);
	}
	void interrupt(uint16_t bits) {
		isr |= bits;
		update_irq();
	}

	bool rx_on(void) const { return !sleeping && bm_enabled && (cr & CR_RE); }
	bool tx_on(void) const { return !sleeping && bm_enabled && (cr & CR_TE); }

	/* bits per second as the PHY sees it */
	bool fast(void) const {
		if (!(bmcr & BMCR_ANE)) return (bmcr & BMCR_SPD) != 0;
		const uint32_t l = (ethernet != NULL) ? ethernet->GetLinkSpeed() : 0;
		if (l != 0 && l <= 10000000u) return false;
		return (anar & 0x0180u) != 0; /* 100BASE-TX, full or half duplex */
	}
	uint32_t speed(void) const {
		const uint32_t s = fast() ? 100000000u : 10000000u;
		const uint32_t l = (ethernet != NULL) ? ethernet->GetLinkSpeed() : 0;
		return (l != 0) ? std::min(l,s) : s;
	}

	void phy_reset(void) {
		const uint8_t b = (uint8_t)eeprom.data[6];	/* MSRBMCR */
		bmcr = (uint16_t)(((b & 0x20u) ? BMCR_SPD : 0u) | ((b & 0x10u) ? BMCR_ANE : 0u) | ((b & 0x01u) ? BMCR_FDX : 0u));
		anar = 0x01E1u | ((b & 0x02u) ? 0u : 0x0400u);
		nwaytr = 0;
		cscr = 0x03C0;
	}

	void autoload(void) {
		for (unsigned int i=0;i < 3;i++) host_writew(idr+i*2u,eeprom.data[7u+i]);
		msr = (uint8_t)(eeprom.data[6] & 0xC0u);
		config3 = (uint8_t)(eeprom.data[6] >> 8u);
		config0 = (uint8_t)(eeprom.data[10] & 0x07u);
		config1 = (uint8_t)((eeprom.data[10] >> 8u) | 0x0Cu);	/* registers in I/O and memory space */
		config4 = (uint8_t)((eeprom.data[12] >> 8u) & 0xBFu);
		config5 = (uint8_t)((eeprom.data[15] >> 8u) & 0x07u);
	}

	/* RST in the command register. The MAC address, the multicast filter and the PHY stay as they are. */
	void soft_reset(void) {
		stop_tx();
		PIC_RemoveEvents(RTL8139_TimerEvent);
		for (unsigned int i=0;i < 4;i++) { tsd[i] = TSD_OWN; tsad[i] = 0; }
		rbstart = 0;
		cr = 0;
		reset_ring();
		imr = isr = 0;
		tcr = 0x00000700u | (3u << 24u);
		rcr = 0;
		tctr_start = PIC_FullIndex();
		timerint = 0;
		mpc = 0;
		mulint = 0;
		update_irq();
	}

	void hard_reset(void) {
		sleeping = false;
		eeprom.Reset();
		eecr = 0;
		mar[0] = mar[1] = 0;
		dis = 0;
		memset(phy,0,sizeof(phy));
		memset(wake,0,sizeof(wake));
		autoload();
		phy_reset();
		soft_reset();
	}

	/* ---- sending ---- */

	void stop_tx(void) {
		PIC_RemoveEvents(RTL8139_TxEvent);
		sending = false;
		queued = 0;
	}
	void write_tsd(unsigned int n,uint32_t v) {
		tsd[n] = v & (TSD_SIZE | TSD_OWN | TSD_ERTXTH);		/* the status of the last frame goes away */
		if (v & TSD_OWN) return;
		for (unsigned int i=0;i < queued;i++) if (queue[i] == n) return;
		queue[queued++] = (uint8_t)n;
		start_tx();
	}
	/* From the handler of an event, the next one counts from the time the first was due, so there are no gaps. */
	void start_tx(void) {
		if (sending || queued == 0 || !tx_on()) return;

		const unsigned int n = queue[0];
		const unsigned int len = tsd[n] & TSD_SIZE;

		txbuf.resize(len <= RTL_SEND_MAX ? len : 0);
		dma_read(tsad[n],txbuf.data(),txbuf.size());
		sending = true;
		PIC_AddEvent(RTL8139_TxEvent,wire_time(txbuf.size()));
	}
	/* milliseconds; preamble, CRC and the gap between frames are 24 bytes */
	float wire_time(size_t len) const {
		return (float)(((double)len + 24.0) * 8.0 * 1000.0 / (double)speed());
	}
	void tx_done(void) {
		if (!sending) return;
		const unsigned int n = queue[0];

		sending = false;
		queued--;
		memmove(queue,queue+1,queued);

		tsd[n] |= TSD_OWN;
		if ((tsd[n] & TSD_SIZE) > RTL_SEND_MAX) {
			tsd[n] |= TSD_TABT;
			interrupt(INT_TER);
		}
		else {
			const bool loopback = (tcr & TCR_LBK) == TCR_LBK;

			tsd[n] |= TSD_TOK;
			if (!loopback && !link) tsd[n] |= TSD_CRS;
			isr |= INT_TOK;
			if (loopback) receive(txbuf.data(),txbuf.size());
			else if (txbuf.size() >= 14) NE2K_TransmitFrame(txbuf.data(),(unsigned int)txbuf.size());
			update_irq();
		}
		start_tx();
	}

	/* ---- receiving ---- */

	uint32_t ring_size(void) const { return 8192u << ((rcr >> 11u) & 3u); }

	void reset_ring(void) {
		cbr = 0;
		capr = 0xFFF0;
	}
	/* bytes that the driver has not read yet */
	uint32_t ring_used(void) const {
		return ((uint32_t)cbr - ((uint32_t)capr + 16u)) & (ring_size() - 1u);
	}
	/* bytes that a frame needs in the ring: header, frame with at least 60 bytes, CRC, alignment */
	static uint32_t ring_need(size_t len) {
		return (uint32_t)((4u + std::max(len,(size_t)60) + 4u + 3u) & ~(size_t)3u);
	}
	bool ring_room(size_t len) const {	/* a frame that fills the ring up would make it look empty */
		return ring_need(len) < ring_size() - ring_used();
	}
	/* a frame from the network */
	void arrive(const uint8_t *buf,size_t len) {
		if (receiving) {
			if (rxqueue.size() < RTL_RX_QUEUE) rxqueue.push_back(std::vector<uint8_t>(buf,buf+len));
			return;
		}
		receiving = true;
		if (!rx_on() || ring_room(len)) rx_waited = 0;
		else if (rx_waited < RTL_RX_WAIT_STEPS) {
			/* A driver that stops with frames in the ring counts on the next one for an interrupt (Linux). */
			if (rx_waited++ % RTL_RX_WAIT_IRQ == 0) interrupt(INT_ROK);
			rxqueue.push_front(std::vector<uint8_t>(buf,buf+len));
			PIC_AddEvent(RTL8139_RxEvent,RTL_RX_WAIT_STEP);
			return;
		}
		PIC_AddEvent(RTL8139_RxEvent,wire_time(len));
		receive(buf,len);
	}
	void rx_next(void) {
		receiving = false;
		if (rxqueue.empty()) return;
		const std::vector<uint8_t> f = std::move(rxqueue.front());
		rxqueue.pop_front();
		arrive(f.data(),f.size());
	}
	void receive(const uint8_t *buf,size_t len) {
		if (!rx_on() || len < 14 || len > RTL_FRAME_MAX) return;

		uint32_t status = RSR_ROK;
		if (!memcmp(buf,"\xFF\xFF\xFF\xFF\xFF\xFF",6)) {
			if (!(rcr & (RCR_AB | RCR_AAP))) return;
			status |= RSR_BAR;
		}
		else if (buf[0] & 1u) {
			const unsigned int b = mcast_bit(buf);
			const bool match = (rcr & RCR_AM) && ((mar[b >> 5u] >> (b & 31u)) & 1u);
			if (!match && !(rcr & RCR_AAP)) return;
			status |= RSR_MAR;
		}
		else {
			const bool own = !memcmp(buf,idr,6);
			if (!(own && (rcr & RCR_APM)) && !(rcr & RCR_AAP)) return;
			if (own) status |= RSR_PAM;
		}

		if (CaptureState & CAPTURE_NETWORK) Capture_WritePacket(false/*send*/,buf,len);

		const size_t flen = std::max(len,(size_t)60);
		const uint32_t total = ring_need(len);
		const uint32_t size = ring_size();

		if (!ring_room(len)) {
			mpc = (mpc + 1u) & 0xFFFFFFu;
			interrupt(INT_RXOVW);
			return;
		}

		std::vector<uint8_t> f(total,0);
		host_writed(&f[0],status | ((uint32_t)(flen + 4u) << 16u));
		memcpy(&f[4],buf,len);
		host_writed(&f[4u + flen],ether_crc(&f[4],flen));

		const uint32_t pos = cbr & (size - 1u);
		/* the WRAP bit has no function with the 64 KB ring */
		const uint32_t first = ((rcr & RCR_WRAP) && size < 65536u) ? total : std::min(total,size - pos);
		dma_write(rbstart + pos,&f[0],first);
		if (first < total) dma_write(rbstart,&f[first],total - first);
		cbr = (uint16_t)((pos + total) & (size - 1u));
		interrupt(INT_ROK);
	}

	static void dma_read(uint32_t a,uint8_t *p,size_t n) {
		while (n > 0) {
			if (!(a & 3u) && n >= 4) { host_writed(p,phys_readd(a)); a += 4; p += 4; n -= 4; }
			else { *p++ = phys_readb(a++); n--; }
		}
	}
	static void dma_write(uint32_t a,const uint8_t *p,size_t n) {
		while (n > 0) {
			if (!(a & 3u) && n >= 4) { phys_writed(a,host_readd(p)); a += 4; p += 4; n -= 4; }
			else { phys_writeb(a++,*p++); n--; }
		}
	}

	/* ---- timer ---- */

	uint32_t tctr(void) const {
		return (uint32_t)(uint64_t)std::max(0.0,(double)(PIC_FullIndex() - tctr_start) * RTL_CLOCKS_PER_MS);
	}
	void schedule_timer(void) {
		PIC_RemoveEvents(RTL8139_TimerEvent);
		if (timerint == 0) return;
		uint32_t n = timerint - tctr();
		PIC_AddEvent(RTL8139_TimerEvent,(float)((n != 0 ? (double)n : 4294967296.0) / RTL_CLOCKS_PER_MS));
	}
	/* the counter goes on; it has the same value again after 2^32 clocks */
	void timer_event(void) {
		interrupt(INT_TIMEOUT);
		PIC_AddEvent(RTL8139_TimerEvent,(float)(4294967296.0 / RTL_CLOCKS_PER_MS));
	}

	/* ---- link ---- */

	void update_link(bool up) {
		if (up == link) return;
		link = up;
		link_changed = true;
		if (!up && dis != 0xFFFF) dis++;
		interrupt(INT_LINKCHG);
	}

	/* ---- registers, 32 bits at a time ----
	 * m has the bytes that the access covers, v is 0 in the others */

	uint32_t read(unsigned int reg,uint32_t m) {
		switch (reg) {
			case 0x00: return host_readd(idr);
			case 0x04: return host_readw(idr+4);
			case 0x08: case 0x0C: return mar[(reg >> 2u) & 1u];
			case 0x10: case 0x14: case 0x18: case 0x1C: return tsd[(reg >> 2u) & 3u];
			case 0x20: case 0x24: case 0x28: case 0x2C: return tsad[(reg >> 2u) & 3u];
			case 0x30: return rbstart;
			case 0x34: return (uint32_t)(cr | (ring_used() == 0 ? CR_BUFE : 0u)) << 24u;
			case 0x38: return capr | ((uint32_t)cbr << 16u);
			case 0x3C: return imr | ((uint32_t)isr << 16u);
			case 0x40: return tcr | TCR_HWVERID;
			case 0x44: return rcr;
			case 0x48: return tctr();
			case 0x4C: return mpc;
			case 0x50: return (uint32_t)eecr | (((eecr & 0xC0u) == 0x80u && eeprom.DataOut()) ? 1u : 0u) |
				((uint32_t)config0 << 8u) | ((uint32_t)config1 << 16u);
			case 0x54: return timerint;
			case 0x58: return (uint32_t)msr | 0x10u/*auxiliary power*/ | (link ? 0u : 0x04u) | (fast() ? 0u : 0x08u) |
				((uint32_t)config3 << 8u) | ((uint32_t)config4 << 16u);
			case 0x5C: return mulint | 0x100000u/*revision*/;
			case 0x60: return tsad_status() | ((uint32_t)bmcr_read() << 16u);
			case 0x64: return (0x7809u | (link ? 0x0024u : 0u)) | ((uint32_t)anar << 16u);
			case 0x68: return link ? (partner() | ((bmcr & BMCR_ANE) ? 0x00010000u : 0u)) : 0u;
			case 0x6C: {
				const uint32_t r = dis;
				if (m & 0xFFFFu) dis = 0;	/* cleared by reading */
				return r;
			}
			case 0x70: return nwaytr;
			case 0x74: {
				/* The data sheet does not describe bits 10 and 11, but the driver of Linux needs them: the link is
				 * good, and the link has changed since this was read last. */
				const uint32_t r = cscr | (link ? 0x0408u : 0u) | (link_changed ? 0x0800u : 0u);
				if (m & 0xFF00u) link_changed = false;
				return r;
			}
			case 0x78: case 0x7C: return phy[(reg - 0x78u) >> 2u];
			case 0x80: return phy[2] & 0xFFu;
			case 0xD4: return 0xFF000000u;		/* no flash memory */
			case 0xD8: return config5;
			default: break;
		}
		if (reg >= 0x84 && reg < 0xD4) return wake[(reg - 0x84u) >> 2u];
		return 0;
	}

	uint16_t tsad_status(void) const {
		unsigned int r = 0;
		for (unsigned int i=0;i < 4;i++) {
			if (tsd[i] & TSD_OWN) r |= 0x0001u << i;
			if (tsd[i] & TSD_TABT) r |= 0x0010u << i;
			if (tsd[i] & TSD_TOK) r |= 0x1000u << i;
		}
		return (uint16_t)r;
	}
	uint16_t bmcr_read(void) const {
		if (!(bmcr & BMCR_ANE)) return bmcr;
		/* what was negotiated */
		return (uint16_t)(BMCR_ANE | (fast() ? BMCR_SPD : 0u) | ((anar & (fast() ? 0x0100u : 0x0040u)) ? BMCR_FDX : 0u));
	}
	/* what the other end can do: everything, or 10 Mbit/s if the link has that speed */
	uint16_t partner(void) const {
		const uint32_t l = (ethernet != NULL) ? ethernet->GetLinkSpeed() : 0;
		return (l != 0 && l <= 10000000u) ? 0x4061 : 0x41E1;
	}

	void write(unsigned int reg,uint32_t v,uint32_t m) {
		const bool unlocked = (eecr & 0xC0u) == 0xC0u;		/* for the configuration registers */

		switch (reg) {
			case 0x00:
				if (unlocked) host_writed(idr,(host_readd(idr) & ~m) | v);
				return;
			case 0x04:
				if (unlocked) host_writew(idr+4,(uint16_t)((host_readw(idr+4) & ~m) | v));
				return;
			case 0x08: case 0x0C: {
				uint32_t &r = mar[(reg >> 2u) & 1u];
				r = (r & ~m) | v;
				return;
			}
			case 0x10: case 0x14: case 0x18: case 0x1C: {
				const unsigned int n = (reg >> 2u) & 3u;
				if (m & TSD_OWN) write_tsd(n,(tsd[n] & ~m) | v);
				else tsd[n] = (tsd[n] & ~(m & (TSD_SIZE | TSD_ERTXTH))) | (v & (TSD_SIZE | TSD_ERTXTH));
				return;
			}
			case 0x20: case 0x24: case 0x28: case 0x2C: {
				uint32_t &r = tsad[(reg >> 2u) & 3u];
				r = (r & ~m) | v;
				return;
			}
			case 0x30:
				rbstart = (rbstart & ~m) | v;
				return;
			case 0x34:
				if (m >> 24u) write_cr((uint8_t)(v >> 24u));
				return;
			case 0x38:
				capr = (uint16_t)((capr & ~m) | (v & 0xFFFFu));
				return;
			case 0x3C:
				imr = (uint16_t)(((imr & ~m) | v) & INT_ALL);
				isr &= (uint16_t)~(v >> 16u);
				update_irq();
				return;
			case 0x40:
				tcr = ((tcr & ~m) | v) & TCR_WRITABLE;
				if (v & TCR_CLRABT) for (uint32_t &t : tsd) t &= ~(uint32_t)TSD_TABT;
				return;
			case 0x44:
				rcr = ((rcr & ~m) | v) & RCR_WRITABLE;
				return;
			case 0x48:
				tctr_start = PIC_FullIndex();		/* any value sets it to 0 */
				schedule_timer();
				return;
			case 0x4C:
				mpc = 0;
				return;
			case 0x50:
				if (m & 0xFFu) write_eecr((uint8_t)v);
				if ((m & 0xFF0000u) && unlocked)
					config1 = (uint8_t)(((v >> 16u) & 0xF3u) | 0x0Cu);
				return;
			case 0x54:
				timerint = (timerint & ~m) | v;
				schedule_timer();
				return;
			case 0x58:
				if (!unlocked) return;
				if (m & 0xFFu) msr = (uint8_t)(v & 0xC0u);
				if (m & 0xFF00u) config3 = (uint8_t)((config3 & 0x8Fu) | ((v >> 8u) & 0x70u));
				if (m & 0xFF0000u) config4 = (uint8_t)((v >> 16u) & 0xF5u);
				return;
			case 0x5C:
				mulint = (uint16_t)(((mulint & ~m) | v) & 0x0FFCu);
				return;
			case 0x60:
				if (m >> 16u) {
					const uint16_t b = (uint16_t)(((bmcr & ~(m >> 16u)) | (v >> 16u)));
					if (b & BMCR_RESET) phy_reset();
					else bmcr = b & (BMCR_SPD | BMCR_ANE | BMCR_FDX);	/* negotiation takes no time */
				}
				return;
			case 0x64:
				if (m >> 16u) anar = (uint16_t)((((anar & ~(m >> 16u)) | (v >> 16u)) & 0x21FFu) | (anar & 0x0400u));
				return;
			case 0x70:
				nwaytr = (uint16_t)(((nwaytr & ~m) | v) & 0x0088u);
				return;
			case 0x74:
				cscr = (uint16_t)(((cscr & ~m) | v) & 0x03E5u);
				return;
			case 0x78: case 0x7C: case 0x80:
				if (unlocked && !(config3 & 0x40u)) {
					uint32_t &r = phy[(reg - 0x78u) >> 2u];
					r = (r & ~m) | v;
				}
				return;
			case 0xD8:
				if (m & 0xFFu) config5 = (uint8_t)(v & 0x7Fu);
				return;
			default:
				break;
		}
		if (reg >= 0x84 && reg < 0xD4) {
			uint32_t &r = wake[(reg - 0x84u) >> 2u];
			r = (r & ~m) | v;
		}
	}

	void write_cr(uint8_t v) {
		if (v & CR_RST) {
			soft_reset();	/* done at once, the bit reads 0 */
			return;
		}
		const uint8_t old = cr;
		cr = v & (CR_RE | CR_TE);
		/* Drivers stop the receiver and start it again to get out of an overflow, and expect an empty ring. */
		if ((cr & ~old) & CR_RE) reset_ring();
		if ((old & ~cr) & CR_TE) stop_tx();
	}

	/* 9346CR: bits 7-6 are the mode: 0 normal, 1 load the settings from the EEPROM, 2 the pins of the EEPROM, 3 the
	 * configuration registers can be written */
	void write_eecr(uint8_t v) {
		eecr = v & 0xCEu;
		if ((eecr & 0xC0u) == 0x80u) {
			eeprom.SetPins((v & 0x08u) != 0,(v & 0x04u) != 0,(v & 0x02u) != 0);
			return;
		}
		eeprom.SetPins(false,false,false);
		if ((eecr & 0xC0u) == 0x40u) {
			autoload();
			eecr = 0;
		}
	}

	/* ---- the bus ---- */

	/* any size and alignment, by the 32-bit registers that it touches */
	uint32_t bus_read(unsigned int off,unsigned int len) {
		uint32_t r = 0;
		if (sleeping) return 0xFFFFFFFFu;
		for (unsigned int i=0;i < len;) {
			const unsigned int o = (off + i) & (RTL_BAR_SIZE - 1u),sh = (o & 3u) * 8u;
			const unsigned int n = std::min(4u - (o & 3u),len - i);
			const uint32_t mask = (n == 4u) ? 0xFFFFFFFFu : ((1u << (n * 8u)) - 1u);
			r |= ((read(o & ~3u,mask << sh) >> sh) & mask) << (i * 8u);
			i += n;
		}
		return r;
	}
	void bus_write(unsigned int off,uint32_t v,unsigned int len) {
		if (sleeping) return;
		for (unsigned int i=0;i < len;) {
			const unsigned int o = (off + i) & (RTL_BAR_SIZE - 1u),sh = (o & 3u) * 8u;
			const unsigned int n = std::min(4u - (o & 3u),len - i);
			const uint32_t mask = (n == 4u) ? 0xFFFFFFFFu : ((1u << (n * 8u)) - 1u);
			write(o & ~3u,((v >> (i * 8u)) & mask) << sh,mask << sh);
			i += n;
		}
	}

	void map(bool io,bool mem,uint32_t newio,uint32_t newmem);
};

static RTL8139 *rtl = NULL;

static void RTL8139_TxEvent(Bitu val) {
	(void)val;
	if (rtl != NULL) rtl->tx_done();
}

static void RTL8139_RxEvent(Bitu val) {
	(void)val;
	if (rtl != NULL) rtl->rx_next();
}

static void RTL8139_TimerEvent(Bitu val) {
	(void)val;
	if (rtl != NULL) rtl->timer_event();
}

void *RTL8139_TxEvent_PIC_Event = (void*)((uintptr_t)RTL8139_TxEvent);
void *RTL8139_RxEvent_PIC_Event = (void*)((uintptr_t)RTL8139_RxEvent);
void *RTL8139_TimerEvent_PIC_Event = (void*)((uintptr_t)RTL8139_TimerEvent);

static Bitu rtl_io_read(Bitu port,Bitu len) {
	return (rtl != NULL) ? rtl->bus_read((unsigned int)(port - rtl->iobase),(unsigned int)len) : ~(Bitu)0;
}

static void rtl_io_write(Bitu port,Bitu val,Bitu len) {
	if (rtl != NULL) rtl->bus_write((unsigned int)(port - rtl->iobase),(uint32_t)val,(unsigned int)len);
}

class RTL_PageHandler : public PageHandler {
public:
	RTL_PageHandler() : PageHandler(PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override { return (uint8_t)rd(addr,1); }
	uint16_t readw(PhysPt addr) override { return (uint16_t)rd(addr,2); }
	uint32_t readd(PhysPt addr) override { return rd(addr,4); }
	void writeb(PhysPt addr,uint8_t val) override { wr(addr,val,1); }
	void writew(PhysPt addr,uint16_t val) override { wr(addr,val,2); }
	void writed(PhysPt addr,uint32_t val) override { wr(addr,val,4); }
private:
	/* the registers are only a part of the page */
	static bool inside(uint32_t off) { return rtl != NULL && off < RTL_BAR_SIZE; }
	static uint32_t offset(PhysPt addr) {
		return (uint32_t)PAGING_GetPhysicalAddress(addr) - (rtl != NULL ? rtl->membase : 0u);
	}
	static uint32_t rd(PhysPt addr,unsigned int len) {
		const uint32_t off = offset(addr);
		return inside(off) ? rtl->bus_read(off,len) : 0xFFFFFFFFu;
	}
	static void wr(PhysPt addr,uint32_t v,unsigned int len) {
		const uint32_t off = offset(addr);
		if (inside(off)) rtl->bus_write(off,v,len);
	}
};

static RTL_PageHandler rtl_page_handler;

static PageHandler *RTL_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return (rtl != NULL) ? &rtl_page_handler : NULL;
}

/* address 0 is none */
void RTL8139::map(bool io,bool mem,uint32_t newio,uint32_t newmem) {
	if (!io || newio > 0xFF00u) newio = 0;
	if (!mem) newmem = 0;

	if (newio != io_mapped_at) {
		if (io_mapped_at != 0) {
			io_read.Uninstall();
			io_write.Uninstall();
		}
		io_mapped_at = iobase = newio;
		if (newio != 0) {
			io_read.Install(newio,rtl_io_read,IO_MA,RTL_BAR_SIZE);
			io_write.Install(newio,rtl_io_write,IO_MA,RTL_BAR_SIZE);
		}
	}
	if (newmem != membase) {
		membase = newmem;
		if (mem_cb == MEM_Callout_t_none) mem_cb = MEM_AllocateCallout(MEM_TYPE_PCI);
		if (mem_cb == MEM_Callout_t_none) return;
		MEM_CalloutObject *cb = MEM_GetCallout(mem_cb);
		if (cb == NULL) return;
		cb->Uninstall();
		if (newmem != 0) cb->Install(newmem >> 12u,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(1)),RTL_MemCallout);
		MEM_PutCallout(cb);
		PAGING_ClearTLB();
	}
}

/* ---- PCI ---- */

class PCI_RTL8139_Device : public PCI_Device {
public:
	PCI_RTL8139_Device() : PCI_Device(0x10EC,0x8139) {
		host_writew(config+0x06,0x0290);	/* fast back-to-back, DEVSEL timing 01b, capabilities */
		config[0x08] = 0x10;			/* revision */
		config[0x09] = 0x00;			/* class 020000h: Ethernet controller */
		config[0x0A] = 0x00;
		config[0x0B] = 0x02;
		config[0x0E] = 0x00;			/* header type */
		host_writew(config_writemask+0x04,0x0147); /* I/O, memory, bus master, parity errors, SERR# */
		config_writemask[0x0D] = 0xFF;		/* latency timer */
		host_writed(config_writemask+0x10,~(uint32_t)(RTL_BAR_SIZE - 1u)); /* BAR0: I/O space */
		host_writed(config_writemask+0x14,~(uint32_t)(RTL_BAR_SIZE - 1u)); /* BAR1: memory space */
		host_writew(config+0x2C,0x10EC);	/* subsystem vendor */
		host_writew(config+0x2E,0x8139);	/* subsystem */
		config[0x34] = 0x50;			/* capabilities */
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x01;			/* INTA# */
		config[0x3E] = 0x20;			/* minimum grant, maximum latency */
		config[0x3F] = 0x40;
		config[0x50] = 0x01;			/* power management, the last capability */
		host_writew(config+0x52,0x0602);	/* PMC: version 1.1, D1, D2, no PME# */
		config_writemask[0x54] = 0x03;		/* PMCSR: power state */
	}
	~PCI_RTL8139_Device();
	/* as a BIOS leaves it */
	void BIOSConfigure(uint32_t iobase,uint32_t membase,unsigned int irq) {
		host_writew(config+0x04,0x0007);	/* I/O and memory space and bus master enabled */
		host_writed(config+0x10,iobase | 0x01u);
		host_writed(config+0x14,membase);
		config[0x3C] = (uint8_t)irq;		/* interrupt line, as the BIOS routed INTA# */
		config[0x54] = 0;			/* D0 */
		config_changed();
	}
	bool config_saved_elsewhere() const override { return true; } /* component "RTL8139" */
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		if (iolen != 1) {
			PCI_Device::config_write(regnum,iolen,value); /* byte by byte */
			return;
		}
		PCI_Device::config_write(regnum,iolen,value);
		/* a base address takes effect with the last byte, not half written */
		if (regnum == 0x04 || regnum == 0x13 || regnum == 0x17 || regnum == 0x54) config_changed();
	}
	void config_changed(void) {
		if (rtl == NULL) return;
		const bool sleep = (config[0x54] & 3u) != 0;

		if (sleep != rtl->sleeping) {
			rtl->sleeping = sleep;
			/* D0 comes with a reset, the driver sets everything up again */
			rtl->soft_reset();
		}
		rtl->bm_enabled = (config[0x04] & 0x04) != 0;
		rtl->map((config[0x04] & 0x01) != 0,(config[0x04] & 0x02) != 0,
			host_readd(config+0x10) & ~(uint32_t)(RTL_BAR_SIZE - 1u),host_readd(config+0x14) & ~(uint32_t)(RTL_BAR_SIZE - 1u));
		rtl->start_tx();
	}
};

/* the PCI bus owns it */
static PCI_RTL8139_Device *rtl_pci = NULL;

PCI_RTL8139_Device::~PCI_RTL8139_Device() {
	rtl_pci = NULL;
}

/* ---- for ne2000.cpp ---- */

bool RTL8139_Create(uint32_t iobase,uint32_t membase,unsigned int irq,const unsigned char *mac) {
	RTL8139_Destroy();

	rtl_pci = new PCI_RTL8139_Device();
	if (RegisterPCIDevice(rtl_pci,0,13) < 0 && RegisterPCIDevice(rtl_pci,-1,-1) < 0) {
		LOG_MSG("RTL8139: No free PCI slot");
		delete rtl_pci;
		return false;
	}
	rtl = new RTL8139();
	rtl->irq = irq;

	uint16_t *e = rtl->eeprom.data;
	for (unsigned int i=0;i < 64;i++) e[i] = 0xFFFF;
	e[0] = 0x8129;			/* ID of a valid EEPROM */
	e[1] = 0x10EC; e[2] = 0x8139;	/* PCI vendor, device, */
	e[3] = 0x10EC; e[4] = 0x8139;	/* subsystem, */
	e[5] = 0x4020;			/* minimum grant, maximum latency */
	e[6] = 0x4012;			/* CONFIG3; auto negotiation, no flow control */
	for (unsigned int i=0;i < 3;i++) e[7u+i] = host_readw(mac+i*2u);
	e[10] = 0x4C00;			/* CONFIG1, CONFIG0 */
	e[11] = 0x0602;			/* PMC */
	e[12] = 0x8000;			/* CONFIG4 */
	e[15] = 0x0000;			/* Config5 */

	RTL8139_Reset(iobase,membase);
	return true;
}

void RTL8139_Destroy(void) {
	if (rtl != NULL) {
		delete rtl;
		rtl = NULL;
	}
}

/* power on or the reset button: the guest may have moved it or left it running */
void RTL8139_Reset(uint32_t iobase,uint32_t membase) {
	if (rtl == NULL) return;
	rtl->hard_reset();
	if (rtl_pci != NULL) rtl_pci->BIOSConfigure(iobase,membase,rtl->irq);
}

bool RTL8139_Running(void) {
	return rtl != NULL && !rtl->sleeping && (rtl->cr & (CR_RE | CR_TE)) != 0;
}

void RTL8139_UpdateLink(bool up) {
	if (rtl != NULL) rtl->update_link(up);
}

unsigned int RTL8139_GetIOBase(void) {
	return (rtl != NULL) ? (unsigned int)rtl->iobase : 0u;
}

void RTL8139_ReceiveFrame(const unsigned char *buf,unsigned int len) {
	/* in loopback mode it does not listen to the network */
	if (rtl != NULL && (rtl->tcr & TCR_LBK) != TCR_LBK) rtl->arrive(buf,len);
}

/* save states: an optional component, so states saved without it still load. The IRQ line level is in the PIC's state,
 * the events are in the event queue. */
namespace {
class SerializeRTL8139 : public SerializeGlobalPOD {
public:
	SerializeRTL8139() : SerializeGlobalPOD("RTL8139") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	template <class S,class T> static void v(S &s,T &x) { s(&x,sizeof(x)); }
	template <class S> static void flag(S &s,bool &x) {
		uint8_t b = x ? 1 : 0;
		s(&b,sizeof(b));
		x = b != 0;
	}

	/* the state after the version and present bytes, in one direction or the other */
	template <class S> static void state(S &s) {
		RTL8139 &r = *rtl;
		double timer = (double)(PIC_FullIndex() - r.tctr_start);
		uint32_t txlen = (uint32_t)r.txbuf.size();

		s(rtl_pci->config,256);
		r.eeprom.State(s);
		v(s,r.idr); v(s,r.mar); v(s,r.tsd); v(s,r.tsad); v(s,r.rbstart); v(s,r.cr); v(s,r.capr); v(s,r.cbr);
		v(s,r.imr); v(s,r.isr); v(s,r.tcr); v(s,r.rcr); v(s,timer); v(s,r.mpc); v(s,r.eecr);
		r.tctr_start = PIC_FullIndex() - timer;
		v(s,r.config0); v(s,r.config1); v(s,r.config3); v(s,r.config4); v(s,r.config5); v(s,r.msr);
		v(s,r.timerint); v(s,r.mulint); v(s,r.bmcr); v(s,r.anar); v(s,r.dis); v(s,r.nwaytr); v(s,r.cscr);
		v(s,r.phy); v(s,r.wake);
		flag(s,r.link); flag(s,r.link_changed); flag(s,r.irq_raised); flag(s,r.sending);
		v(s,r.queue); v(s,r.queued);
		v(s,txlen);
		r.txbuf.resize(std::min(txlen,(uint32_t)RTL_SEND_MAX));
		if (!r.txbuf.empty()) s(r.txbuf.data(),r.txbuf.size());
	}
	struct Out {
		std::ostream &f;
		void operator()(const void *p,size_t n) { f.write(static_cast<const char*>(p),(std::streamsize)n); }
	};
	struct In {
		std::istream &f;
		void operator()(void *p,size_t n) { f.read(static_cast<char*>(p),(std::streamsize)n); }
	};

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t head[2] = { version, (uint8_t)((rtl != NULL && rtl_pci != NULL) ? 1 : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (!head[1]) return;
		Out o = { stream };
		state(o);
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[2] = { 0, 0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (head[0] != version) {
			LOG_MSG("RTL8139: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			return;
		}
		if (!head[1]) return;
		if (rtl == NULL || rtl_pci == NULL) {
			LOG_MSG("RTL8139: the save state has the card but this machine does not, state not loaded");
			return;
		}
		In i = { stream };
		state(i);
		PIC_RemoveEvents(RTL8139_RxEvent);	/* frames on the wire are lost */
		rtl->rxqueue.clear();
		rtl->receiving = false;
		rtl->rx_waited = 0;
		if (rtl->queued > 4) rtl->queued = 0;
		if (rtl->queued == 0) rtl->sending = false;
		for (uint8_t &q : rtl->queue) q &= 3u;
		/* from the configuration space, without the reset of config_changed() */
		rtl->sleeping = (rtl_pci->config[0x54] & 3u) != 0;
		PIC_RestoreIRQLine(rtl->irq,PIC_LINE_NE2000,rtl->irq_raised);
		rtl_pci->config_changed();
	}
} dummy_rtl8139;
}
