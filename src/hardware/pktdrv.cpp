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

/* Packet driver of the DOSBox-X DOS kernel
 *
 * DOS programs send and receive Ethernet packets with it, through the backend of the NE2000 emulation, without a
 * driver for the card. It follows the PC/TCP Packet Driver Specification, basic and extended functions, as of revision
 * 1.09 (the changes of the receiver upcall in 1.10 are for drivers with the high-performance functions only).
 *
 * Received packets are given to the program in the interrupt of the emulated card, like a real driver does. The
 * interrupt vector is only taken while a program has a handle open. */

#include "config.h"

#if !defined(OSFREE)

#include <string.h>

#include <deque>
#include <vector>

#include "dosbox.h"
#include "logging.h"
#include "callback.h"
#include "control.h"
#include "cpu.h"
#include "dos_inc.h"
#include "inout.h"
#include "mem.h"
#include "pic.h"
#include "regs.h"
#include "setup.h"
#include "dosnet.h"

namespace {

enum { /* error codes */
	BAD_HANDLE = 1,
	NO_CLASS = 2,
	NO_TYPE = 3,
	NO_NUMBER = 4,
	BAD_TYPE = 5,
	CANT_TERMINATE = 7,
	BAD_MODE = 8,
	NO_SPACE = 9,
	TYPE_INUSE = 10,
	BAD_COMMAND = 11,
	CANT_SEND = 12,
	CANT_SET = 13,
	BAD_ADDRESS = 14,
	CANT_RESET = 15,
	BAD_ARGUMENT = 17
};

const uint8_t		CLASS_ETHERNET = 1;	/* DEC/Intel/Xerox */
const uint8_t		CLASS_IEEE8023 = 11;	/* 802.3 with 802.2 header */
const uint16_t		TYPE_NE2000 = 54;
const uint16_t		DRIVER_VERSION = 11;	/* as the driver for the NE2000 of the Crynwr collection */

const unsigned int	MAX_HANDLES = 16;
const unsigned int	MAX_TYPE_LEN = 8;
const unsigned int	MAX_MULTICAST = 16;
const unsigned int	MAX_FRAME = DOSNET_MAX_FRAME;
const unsigned int	MIN_FRAME = DOSNET_MIN_FRAME;
const unsigned int	MAX_QUEUE = 32;

enum { /* receive modes */
	MODE_OFF = 1,
	MODE_DIRECT,
	MODE_BROADCAST,
	MODE_MULTICAST_LIST,
	MODE_MULTICAST_ALL,
	MODE_ALL
};

struct Handle {
	bool		used;
	uint8_t		if_class;
	uint8_t		typelen;
	uint8_t		type[MAX_TYPE_LEN];
	uint16_t	mode;
	uint16_t	recv_seg,recv_off;
};

struct Packet {
	unsigned int		handle;		/* index */
	std::vector<uint8_t>	data;
};

struct Statistics {
	uint32_t	packets_in,packets_out;
	uint32_t	bytes_in,bytes_out;
	uint32_t	errors_in,errors_out;
	uint32_t	packets_lost;
};

/* offsets in the segment of the driver */
const unsigned int	OFS_API = 0x00;		/* INT 60h */
const unsigned int	OFS_STATS = 0x14;
const unsigned int	OFS_NAME = 0x30;
const unsigned int	OFS_MULTICAST = 0x40;
const unsigned int	DRIVER_SIZE = OFS_MULTICAST + MAX_MULTICAST*6u;

class PacketDriver : public DOSNET_IRQClient {
public:
	PacketDriver(uint8_t intnum);
	~PacketDriver();

	void Receive(const uint8_t *buf,unsigned int len);

	void Call(void);
	bool IRQCall(RealPt &routine) override;
	void IRQReturn(void) override;

private:
	uint8_t			intnum;
	uint16_t		seg;
	RealPt			old_int = 0;
	CALLBACK_HandlerObject	cb_api;

	Handle			handles[MAX_HANDLES];
	uint8_t			mac[6];
	unsigned int		multicast_len = 0;
	uint8_t			multicast[MAX_MULTICAST*6u];
	Statistics		stats;
	double			tx_busy_until = 0;

	std::deque<Packet>	queue;
	Packet			current;		/* given to the receiver now */
	uint16_t		buf_seg = 0,buf_off = 0;	/* where the receiver wants it */
	enum { IDLE, ASKING, HAS_BUFFER, GIVING } upcall = IDLE;

	unsigned int open_handles(void) const;
	Handle *find_handle(uint16_t handle);
	void WriteStatistics(void);
	bool WantsAddress(const Handle &h,const uint8_t *dest) const;
	unsigned int AccessType(uint16_t &handle);
	unsigned int Send(void);
	unsigned int Function(void);
};

PacketDriver *pktdrv = NULL;

Bitu PKTDRV_API(void)	{ if (pktdrv) pktdrv->Call(); return CBRET_NONE; }

PacketDriver::PacketDriver(uint8_t _intnum) : intnum(_intnum) {
	memset(handles,0,sizeof(handles));
	memset(&stats,0,sizeof(stats));
	NE2K_GetHardwareAddress(mac);

	cb_api.Allocate(PKTDRV_API,"Packet driver");

	seg = DOS_GetMemory((uint16_t)((DRIVER_SIZE+15u)/16u),"Packet driver");

	const PhysPt base = PhysMake(seg,0);
	PhysPt p;
	const auto emit = [&p](std::initializer_list<unsigned int> bytes) {
		for (const unsigned int b : bytes) phys_writeb(p++,(uint8_t)b);
	};
	const auto emit_callback = [&p](unsigned int cb) {
		p += (PhysPt)CALLBACK_WriteInstr(p,cb);	/* 4 bytes, or 5 with the INT3 that the KVM core needs */
	};

	for (unsigned int i=0;i < DRIVER_SIZE;i++) phys_writeb(base+i,0);

	/* 3 bytes of code, then the signature that programs look for */
	p = base+OFS_API;
	emit({0xEB,0x0A,0x90});				/* JMP SHORT +0Ah, NOP */
	for (const char *s = "PKT DRVR";;s++) {
		emit({(unsigned char)*s});
		if (*s == 0) break;
	}
	emit_callback(cb_api.Get_callback());
	emit({0xCF});					/* IRET */

	p = base+OFS_NAME;
	for (const char *s = "NE2000";*s;s++) emit({(unsigned char)*s});

	old_int = RealGetVec(intnum);
	RealSetVec(intnum,RealMake(seg,OFS_API));

	LOG_MSG("Packet driver installed at INT %02Xh",intnum);
}

PacketDriver::~PacketDriver() {
	DOSNET_UnhookIRQ(this);
	if (RealGetVec(intnum) == RealMake(seg,OFS_API)) RealSetVec(intnum,old_int);
}

unsigned int PacketDriver::open_handles(void) const {
	unsigned int count = 0;

	for (const Handle &h : handles) {
		if (h.used) count++;
	}
	return count;
}

/* Handles are 1 and up, 0 and FFFFh are reserved */
Handle *PacketDriver::find_handle(uint16_t handle) {
	if (handle == 0 || handle > MAX_HANDLES || !handles[handle-1u].used) return NULL;
	return &handles[handle-1u];
}

void PacketDriver::WriteStatistics(void) {
	const PhysPt p = PhysMake(seg,OFS_STATS);

	phys_writed(p+0x00,stats.packets_in);
	phys_writed(p+0x04,stats.packets_out);
	phys_writed(p+0x08,stats.bytes_in);
	phys_writed(p+0x0C,stats.bytes_out);
	phys_writed(p+0x10,stats.errors_in);
	phys_writed(p+0x14,stats.errors_out);
	phys_writed(p+0x18,stats.packets_lost);
}

bool PacketDriver::WantsAddress(const Handle &h,const uint8_t *dest) const {
	if (h.mode == MODE_ALL) return true;
	if (h.mode < MODE_DIRECT) return false;
	if (!memcmp(dest,mac,6)) return true;
	if (!(dest[0] & 1) || h.mode < MODE_BROADCAST) return false;
	if (!memcmp(dest,"\xFF\xFF\xFF\xFF\xFF\xFF",6)) return true;
	if (h.mode == MODE_MULTICAST_ALL) return true;
	if (h.mode == MODE_MULTICAST_LIST) {
		for (unsigned int i=0;i < multicast_len;i += 6) {
			if (!memcmp(dest,multicast+i,6)) return true;
		}
	}
	return false;
}

/* Frame from the backend */
void PacketDriver::Receive(const uint8_t *buf,unsigned int len) {
	if (len < 14 || len > MAX_FRAME) return;
	if (!memcmp(buf+6,mac,6)) return; /* own packet, some backends give it back */

	/* The type is the EtherType, or the 802.2 header if that field is the length. A packet is for one handle only:
	 * the one that asked for the type, or else the one that asked for all packets. */
	const bool ieee = ((unsigned int)buf[12] << 8u | buf[13]) <= 1500u;
	const unsigned int typeofs = ieee ? 14 : 12;
	unsigned int best = MAX_HANDLES;

	for (unsigned int i=0;i < MAX_HANDLES;i++) {
		const Handle &h = handles[i];

		if (!h.used || !WantsAddress(h,buf)) continue;
		if (h.typelen != 0) {
			if (h.if_class != (ieee ? CLASS_IEEE8023 : CLASS_ETHERNET)) continue;
			if (typeofs+h.typelen > len || memcmp(buf+typeofs,h.type,h.typelen) != 0) continue;
			best = i;
			break;
		}
		if (best == MAX_HANDLES) best = i;
	}
	if (best == MAX_HANDLES) return;

	stats.packets_in++;
	stats.bytes_in += len;
	if (queue.size() >= MAX_QUEUE) {
		stats.packets_lost++;
		return;
	}

	queue.push_back(Packet());
	queue.back().handle = best;
	queue.back().data.assign(buf,buf+len);
	if (len < MIN_FRAME) queue.back().data.resize(MIN_FRAME,0);

	/* the interrupt takes the packets that arrive while it runs, too */
	if (upcall == IDLE) DOSNET_RaiseIRQ();
}

/* A packet takes two calls. In the first the program returns the buffer, in the second the packet is in it. */
bool PacketDriver::IRQCall(RealPt &routine) {
	if (upcall == HAS_BUFFER) {
		SegSet16(ds,buf_seg);
		reg_si = buf_off;
		reg_ax = 1;
		upcall = GIVING;
	}
	else {
		if (upcall != IDLE) return false; /* interrupted a call */
		do {
			if (queue.empty()) return false;
			current = std::move(queue.front());
			queue.pop_front();
		} while (!handles[current.handle].used);

		SegSet16(es,0);
		reg_di = 0;
		reg_dx = 0;	/* 1.10: no look-ahead data */
		reg_ax = 0;
		upcall = ASKING;
	}
	reg_bx = (uint16_t)(current.handle+1u);
	reg_cx = (uint16_t)current.data.size();
	routine = RealMake(handles[current.handle].recv_seg,handles[current.handle].recv_off);
	return true;
}

void PacketDriver::IRQReturn(void) {
	const bool has_buffer = upcall == ASKING && (SegValue(es) != 0 || reg_di != 0);

	if (upcall == ASKING && !has_buffer) stats.packets_lost++;
	upcall = IDLE;
	if (!has_buffer || !handles[current.handle].used) return;

	buf_seg = SegValue(es);
	buf_off = reg_di;
	for (unsigned int i=0;i < current.data.size();i++)
		mem_writeb(PhysMake(buf_seg,(uint16_t)(buf_off+i)),current.data[i]);
	upcall = HAS_BUFFER;
}

unsigned int PacketDriver::AccessType(uint16_t &handle) {
	if (reg_al != CLASS_ETHERNET && reg_al != CLASS_IEEE8023) return NO_CLASS;
	if (reg_bx != 0xFFFF && reg_bx != TYPE_NE2000) return NO_TYPE;
	if (reg_dl != 0) return NO_NUMBER;
	if (reg_cx > MAX_TYPE_LEN) return BAD_TYPE;

	Handle h;
	Handle *slot = NULL;

	memset(&h,0,sizeof(h));
	h.used = true;
	h.if_class = reg_al;
	h.typelen = (uint8_t)reg_cx;
	h.mode = MODE_BROADCAST;
	h.recv_seg = SegValue(es);
	h.recv_off = reg_di;
	for (unsigned int i=0;i < h.typelen;i++) h.type[i] = mem_readb(PhysMake(SegValue(ds),(uint16_t)(reg_si+i)));

	for (Handle &o : handles) {
		if (!o.used) {
			if (slot == NULL) slot = &o;
			continue;
		}
		/* One could get the packets of the other. A handle for all packets is allowed, it gets the rest. */
		if ((o.typelen == 0) != (h.typelen == 0)) continue;
		if (h.typelen != 0 && o.if_class != h.if_class) continue;
		if (!memcmp(o.type,h.type,o.typelen < h.typelen ? o.typelen : h.typelen)) return TYPE_INUSE;
	}
	if (slot == NULL) return NO_SPACE;

	if (open_handles() == 0) {
		/* a program can have ended in the middle of a call */
		upcall = IDLE;
		queue.clear();
		DOSNET_HookIRQ(this);
	}
	*slot = h;
	handle = (uint16_t)(slot-handles+1);
	return 0;
}

unsigned int PacketDriver::Send(void) {
	const unsigned int len = reg_cx;
	uint8_t frame[MAX_FRAME];

	if (len < 14 || len > MAX_FRAME) {
		stats.errors_out++;
		return CANT_SEND;
	}
	for (unsigned int i=0;i < len;i++) frame[i] = mem_readb(PhysMake(SegValue(ds),(uint16_t)(reg_si+i)));
	if (len < MIN_FRAME) memset(frame+len,0,MIN_FRAME-len);

	const unsigned int framelen = len < MIN_FRAME ? MIN_FRAME : len;

	/* A card sends one packet after the other. The driver waits until it can give this one to the card. */
	while (upcall == IDLE && PIC_FullIndex() < tx_busy_until) CALLBACK_Idle();

	if (!NE2K_SendPacket(frame,framelen)) {
		stats.errors_out++;
		return CANT_SEND;
	}
	tx_busy_until = PIC_FullIndex() + DOSNET_FrameTime(framelen);
	stats.packets_out++;
	stats.bytes_out += framelen;
	return 0;
}

/* Returns the error code, or 0 */
unsigned int PacketDriver::Function(void) {
	Handle *h;

	switch (reg_ah) {
		case 1: /* driver_info */
			reg_bx = DRIVER_VERSION;
			reg_cx = CLASS_ETHERNET << 8u;	/* CL=0: number */
			reg_dx = TYPE_NE2000;
			reg_al = 2;			/* basic and extended functions */
			SegSet16(ds,seg);
			reg_si = OFS_NAME;
			return 0;
		case 2: { /* access_type */
			uint16_t handle = 0;
			const unsigned int err = AccessType(handle);

			if (err == 0) reg_ax = handle;
			return err;
		}
		case 3: /* release_type */
			if ((h=find_handle(reg_bx)) == NULL) return BAD_HANDLE;
			h->used = false;
			if (open_handles() == 0) {
				DOSNET_UnhookIRQ(this);
				queue.clear();
			}
			return 0;
		case 4: /* send_pkt */
			return Send();
		case 5: /* terminate */
			return CANT_TERMINATE;
		case 6: /* get_address */
			if (reg_cx < 6) return NO_SPACE;
			for (unsigned int i=0;i < 6;i++) mem_writeb(PhysMake(SegValue(es),(uint16_t)(reg_di+i)),mac[i]);
			reg_cx = 6;
			return 0;
		case 7: /* reset_interface */
			if (open_handles() > 1) return CANT_RESET;
			NE2K_GetHardwareAddress(mac);
			multicast_len = 0;
			for (Handle &i : handles) i.mode = MODE_BROADCAST;
			return 0;
		case 20: /* set_rcv_mode, each handle has its own */
			if ((h=find_handle(reg_bx)) == NULL) return BAD_HANDLE;
			if (reg_cx < MODE_OFF || reg_cx > MODE_ALL) return BAD_MODE;
			h->mode = reg_cx;
			return 0;
		case 21: /* get_rcv_mode */
			if ((h=find_handle(reg_bx)) == NULL) return BAD_HANDLE;
			reg_ax = h->mode;
			return 0;
		case 22: /* set_multicast_list */
			if (reg_cx % 6u) return BAD_ADDRESS;
			if (reg_cx > sizeof(multicast)) return NO_SPACE;
			for (unsigned int i=0;i < reg_cx;i += 6) {
				if (!(mem_readb(PhysMake(SegValue(es),(uint16_t)(reg_di+i))) & 1)) return BAD_ADDRESS;
			}
			multicast_len = reg_cx;
			for (unsigned int i=0;i < multicast_len;i++) {
				multicast[i] = mem_readb(PhysMake(SegValue(es),(uint16_t)(reg_di+i)));
				phys_writeb(PhysMake(seg,(uint16_t)(OFS_MULTICAST+i)),multicast[i]);
			}
			return 0;
		case 23: /* get_multicast_list */
			SegSet16(es,seg);
			reg_di = OFS_MULTICAST;
			reg_cx = (uint16_t)multicast_len;
			return 0;
		case 30: /* get_structure */
			if (reg_bx != 1/*STRUCT_IO_STATS*/) return BAD_ARGUMENT;
			/* fall through */
		case 24: /* get_statistics */
			WriteStatistics();
			SegSet16(ds,seg);
			reg_si = OFS_STATS;
			return 0;
		case 25: { /* set_address */
			uint8_t addr[6];

			if (open_handles() > 1) return CANT_SET;
			if (reg_cx != 6) return BAD_ADDRESS;
			for (unsigned int i=0;i < 6;i++) addr[i] = mem_readb(PhysMake(SegValue(es),(uint16_t)(reg_di+i)));
			if (addr[0] & 1) return BAD_ADDRESS;
			memcpy(mac,addr,6);
			return 0;
		}
		default:
			return BAD_COMMAND;
	}
}

void PacketDriver::Call(void) {
	const unsigned int err = Function();

	if (err != 0) reg_dh = (uint8_t)err;
	CALLBACK_SCF(err != 0);
}

}

bool PKTDRV_IsActive(void) {
	return pktdrv != NULL;
}

void PKTDRV_Receive(const unsigned char *buf,unsigned int len) {
	if (pktdrv) pktdrv->Receive(buf,len);
}

uint32_t BIOS_get_PC98_INT_STUB(void);

static bool IntUnused(uint8_t intnum) {
	const RealPt vec = RealGetVec(intnum);

	if (!IS_PC98_ARCH) return vec == 0;

	/* No vector is 0. The unused ones point to a stub in the BIOS, or to the JMP to it in the DOS segment. */
	const PhysPt p = Real2Phys(vec);
	return vec == BIOS_get_PC98_INT_STUB() || (mem_readb(p) == 0xEA && mem_readd(p+1) == BIOS_get_PC98_INT_STUB());
}

/* dosnet.cpp calls these. True if there is a packet driver. */
bool PKTDRV_Setup(void) {
	const Section_prop *section = static_cast<Section_prop *>(control->GetSection("ne2000"));
	const unsigned int intnum = (unsigned int)section->Get_hex("packet driver interrupt");

	if (pktdrv != NULL || !section->Get_bool("packet driver")) return pktdrv != NULL;
	if (intnum < 0x60 || intnum > 0x7E || intnum == 0x67/*EMS*/ || intnum == 0x6F || (intnum >= 0x70 && intnum <= 0x77)/*IRQ 8-15*/) {
		LOG_MSG("Packet driver: INT %02Xh cannot be used, choose 60 to 66, 68 to 6E or 78 to 7E",intnum);
		return false;
	}
	if (intnum == 0x60 && IS_J3100) {
		LOG_MSG("Packet driver: INT 60h belongs to the J-3100 BIOS, choose another interrupt");
		return false;
	}
	if (!IntUnused((uint8_t)intnum)) {
		LOG_MSG("Packet driver: INT %02Xh is in use, choose another interrupt",intnum);
		return false;
	}
	pktdrv = new PacketDriver((uint8_t)intnum);
	return true;
}

void PKTDRV_ShutDown(void) {
	if (pktdrv != NULL) {
		delete pktdrv;
		pktdrv = NULL;
	}
}

#endif // !defined(OSFREE)
