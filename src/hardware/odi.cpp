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

/* Novell ODI (Open Data-Link Interface) of the DOSBox-X DOS kernel
 *
 * This is the Link Support Layer (LSL.COM) together with the driver of the network card (MLID), which sends and
 * receives with the backend of the NE2000 emulation. Protocol stacks such as Novell's IPXODI.COM load on top of it.
 * It follows the "ODI Specification: NetWare 16-Bit DOS Protocol Stacks and MLIDs" 4.00, and LSL 2.11 where the
 * specification says less.
 *
 * Every frame type is a logical board. A stack gets a received packet in two steps: its receive handler sees the
 * start of the packet and returns an event control block (ECB) with buffers, and the event service routine (ESR) of
 * the ECB is called when the packet is in there. The LSL calls the ESRs from the interrupt of the card, and at the end
 * of the functions that can complete an ECB. */

#include "config.h"

#if !defined(OSFREE)

#include <string.h>

#include <deque>
#include <string>
#include <vector>

#include "dosbox.h"
#include "logging.h"
#include "callback.h"
#include "control.h"
#include "cpu.h"
#include "dos_inc.h"
#include "mem.h"
#include "pic.h"
#include "regs.h"
#include "setup.h"
#include "dosnet.h"

namespace {

enum { /* completion codes */
	SUCCESSFUL = 0,
	OUT_OF_RESOURCES = 0x8001,
	BAD_PARAMETER = 0x8002,
	NO_MORE_ITEMS = 0x8003,
	ITEM_NOT_PRESENT = 0x8004,
	FAIL = 0x8005,
	RX_OVERFLOW = 0x8006,
	CANCELLED = 0x8007,
	BAD_COMMAND = 0x8008,
	DUPLICATE_ENTRY = 0x8009,
	MLID_SHUTDOWN = 0x800B
};

enum { /* frame type IDs */
	FRAME_ETHERNET_II = 2,
	FRAME_ETHERNET_802_2 = 3,
	FRAME_ETHERNET_802_3 = 5,
	FRAME_ETHERNET_SNAP = 10
};

enum { /* event control block */
	ECB_NEXT = 0x00,
	ECB_PREV = 0x04,
	ECB_STATUS = 0x08,
	ECB_ESR = 0x0A,
	ECB_STACK = 0x0E,
	ECB_PROTID = 0x10,
	ECB_BOARD = 0x16,
	ECB_ADDRESS = 0x18,
	ECB_DRIVER = 0x1E,
	ECB_PROTOCOL = 0x22,
	ECB_DATALEN = 0x2A,
	ECB_FRAGMENTS = 0x2C,
	ECB_FRAGMENT = 0x2E,
	ECB_SIZE = 0x34		/* with one fragment */
};

enum { /* event control block of the event scheduler (AES) */
	AES_NEXT = 0x00,
	AES_MSECONDS = 0x04,
	AES_STATUS = 0x08,
	AES_ESR = 0x0A
};

enum { /* StackChainStruc */
	CHAIN_NEXT = 0x00,
	CHAIN_BOARD = 0x04,
	CHAIN_POSITION = 0x06,
	CHAIN_HANDLER = 0x08,
	CHAIN_CONTROL = 0x0C,
	CHAIN_ID = 0x10,
	CHAIN_MASK = 0x12,
	CHAIN_SIZE = 0x18
};

enum { /* LookAheadStruc */
	LOOK_HEADER = 0x00,
	LOOK_DATA = 0x04,
	LOOK_LENGTH = 0x08,
	LOOK_PROTID = 0x0A,
	LOOK_BOARD = 0x10,
	LOOK_DATASIZE = 0x12,
	LOOK_ADDRESS = 0x14,
	LOOK_ATTRIB = 0x1A,
	LOOK_DESTTYPE = 0x1C,
	LOOK_OFFSET = 0x1E,
	LOOK_SIZE = 0x24
};

enum { /* kind of destination address, and the filter mask of a stack */
	DEST_MULTICAST = 0x0001,
	DEST_BROADCAST = 0x0002,
	DEST_REMOTE_UNICAST = 0x0004,
	DEST_DIRECT = 0x0080,
	RX_8022_TYPE1 = 0x0100,
	RX_8022_TYPE2 = 0x0200,
	DEST_DEFAULT = DEST_MULTICAST|DEST_BROADCAST|DEST_DIRECT
};

enum { /* MLID configuration table */
	CFG_MAC = 0x1C,
	CFG_MODEFLAGS = 0x22,
	CFG_BOARD = 0x24,
	CFG_INSTANCE = 0x26,
	CFG_MAXPACKET = 0x28,
	CFG_BESTDATA = 0x2A,
	CFG_WORSTDATA = 0x2C,
	CFG_LONGNAME = 0x2E,
	CFG_SHORTNAME = 0x32,
	CFG_FRAMENAME = 0x36,
	CFG_FRAMEID = 0x3C,
	CFG_TRANSPORTTIME = 0x3E,
	CFG_LOOKAHEAD = 0x44,
	CFG_LINESPEED = 0x46,
	CFG_VERSION = 0x50,
	CFG_RETRIES = 0x54,
	CFG_SHARING = 0x5A,
	CFG_IOADDRESS = 0x5E,
	CFG_IORANGE = 0x60,
	CFG_IRQ = 0x72,
	CFG_SIZE = 0x76
};

/* counters of the statistics tables */
enum { LSL_TX, LSL_GETECB, LSL_GETECB_FAILED, LSL_AES, LSL_POSTPONED, LSL_CANCEL_FAILED, LSL_REUSED, LSL_CANCELLED, LSL_RX, LSL_UNCLAIMED, LSL_COUNTERS };
enum { MLID_TX, MLID_RX, MLID_NO_ECB, MLID_TX_BIG, MLID_TX_SMALL, MLID_RX_OVERFLOW, MLID_RX_BIG, MLID_RX_SMALL, MLID_TX_ERROR, MLID_RX_ERROR, MLID_COUNTERS=14 };

const unsigned int	MAX_BOARDS = 4;		/* a board for each frame type */
const unsigned int	MAX_STACKS = 16;
const unsigned int	MAX_PIDS = 64;
const unsigned int	MAX_NAME = 15;
const unsigned int	MAX_FRAGMENTS = 16;
const unsigned int	MAX_MULTICAST = 16;
const unsigned int	MAX_LOOKAHEAD = 128;
const unsigned int	MAX_HEADER = 22;	/* SNAP */
const unsigned int	MAX_QUEUE = 32;
const unsigned int	BUFFER_DATA = 1514;	/* data size of the ECBs of the LSL */

/* offsets in the segment of the driver */
const unsigned int	OFS_SIGNATURE = 0x00;
const unsigned int	OFS_TARGET = 0x08;	/* far pointer to the ESR or the general service to call */
const unsigned int	OFS_INIT = 0x0C;	/* entry points */
const unsigned int	OFS_CONTROL = 0x14;
const unsigned int	OFS_MLIDSUP = 0x1C;
const unsigned int	OFS_GENERAL = 0x24;
const unsigned int	OFS_PROTOCOL = 0x34;
const unsigned int	OFS_CHAINS = 0x68;	/* first StackChainStruc of the boards: default, prescan receive, prescan transmit */
const unsigned int	OFS_SERVICES = OFS_CHAINS + 3*4*MAX_BOARDS;
const unsigned int	OFS_LSLCONFIG = OFS_SERVICES + 4;
const unsigned int	OFS_LSLSTAT = OFS_LSLCONFIG + 0x1C;
const unsigned int	OFS_MLIDSTAT = OFS_LSLSTAT + 8 + 4*LSL_COUNTERS + 2;
const unsigned int	OFS_CONFIG = OFS_MLIDSTAT + 8 + 4*MLID_COUNTERS + 2;
const unsigned int	OFS_MULTICAST = OFS_CONFIG + MAX_BOARDS*CFG_SIZE;
const unsigned int	OFS_NETCFG = OFS_MULTICAST + MAX_MULTICAST*8;
const unsigned int	OFS_LOOKAHEAD = OFS_NETCFG + 8;
const unsigned int	OFS_ROMCHAINS = OFS_LOOKAHEAD + MAX_HEADER + MAX_LOOKAHEAD;	/* of the functions without a StackChainStruc */
const unsigned int	OFS_NAMES = OFS_ROMCHAINS + 2*MAX_BOARDS*CHAIN_SIZE;
const unsigned int	NAMES_SIZE = 0x70;
const unsigned int	DRIVER_SIZE = OFS_NAMES + NAMES_SIZE;

enum ChainKind { CHAIN_DEFAULT, CHAIN_PRESCAN_RX, CHAIN_PRESCAN_TX };
const uint16_t		chain_id[3] = { 0x1000, 0x2000, 0x8000 };

const uint8_t		MULTIPLEX = 0xC0;	/* AH of INT 2Fh, stacks look for the signature from here on */

PhysPt Phys(RealPt p,unsigned int ofs=0) {
	return PhysMake(RealSeg(p),(uint16_t)(RealOff(p)+ofs));
}

RealPt ReadPtr(PhysPt p) {
	return (RealPt)mem_readd(p);
}

/* The registers of the caller, for a call from a function to a routine of a stack */
class SavedRegs {
public:
	SavedRegs() : ax(reg_ax),bx(reg_bx),cx(reg_cx),dx(reg_dx),si(reg_si),di(reg_di),bp(reg_bp),
		ds_seg(SegValue(ds)),es_seg(SegValue(es)),flags(reg_flags) {
		SETFLAGBIT(IF,false);
		SETFLAGBIT(DF,false);
	}
	~SavedRegs() {
		reg_ax = ax; reg_bx = bx; reg_cx = cx; reg_dx = dx;
		reg_si = si; reg_di = di; reg_bp = bp;
		SegSet16(ds,ds_seg);
		SegSet16(es,es_seg);
		SETFLAGBIT(IF,(flags & FLAG_IF) != 0);
		SETFLAGBIT(DF,(flags & FLAG_DF) != 0);
	}
private:
	uint16_t ax,bx,cx,dx,si,di,bp,ds_seg,es_seg;
	uint32_t flags;
};

struct Board {
	uint16_t	frame;			/* frame type ID */
	const char	*name;
	unsigned int	header,header_max;	/* smallest and largest size of the header */
};

struct Stack {
	bool		named = false;		/* a protocol ID can be there before the stack */
	bool		registered = false;
	std::string	name;
	RealPt		receive = 0,control = 0;
	bool		bound[MAX_BOARDS] = {};
};

struct ProtocolID {
	uint16_t	frame;
	unsigned int	stack;
	uint8_t		pid[6];
	uint16_t	mask[MAX_BOARDS];
};

/* received packet */
struct Packet {
	unsigned int		board;
	unsigned int		header;		/* size of the header */
	unsigned int		length;		/* of the data */
	uint16_t		desttype;
	uint8_t			pid[6];
	std::vector<uint8_t>	frame;
};

struct Transmit {
	RealPt			ecb;
	std::vector<uint8_t>	frame;
};

struct Timer {
	unsigned int	id;
	RealPt		ecb;
	bool		due;
};

struct Block {				/* of the memory pool, in paragraphs */
	uint16_t	seg,size;
	bool		used;
	uint16_t	bytes;
};

class ODI : public DOSNET_IRQClient {
public:
	ODI(const std::vector<Board> &boards,unsigned int buffers,unsigned int pool);
	~ODI();

	bool Multiplex(void);
	void InitCall(void);
	void ProtocolCall(void);
	void GeneralCall(void);
	void ControlCall(void);
	void NextEvent(void);
	void TransmitEvent(void);
	void TimerEvent(unsigned int id);

	bool IRQCall(RealPt &routine) override;
	void IRQReturn(void) override {}

	void Receive(const uint8_t *buf,unsigned int len);

private:
	uint16_t			seg;
	CALLBACK_HandlerObject		cb_init,cb_protocol,cb_event,cb_general,cb_mlidsup,cb_control;
	std::vector<Board>		boards;
	uint8_t				mac[6];
	bool				shutdown = false;
	bool				promiscuous = false;
	double				start;

	Stack				stacks[MAX_STACKS];
	std::vector<ProtocolID>		pids;
	uint8_t				chain_counter = 0;

	std::deque<RealPt>		events;			/* ECBs with an ESR to call */
	unsigned int			critical = 0;		/* no ESR while this is not 0 */
	std::vector<Timer>		timers;
	unsigned int			timer_id = 0;

	std::deque<Packet>		rx_queue;
	bool				in_receive = false;
	std::deque<Transmit>		tx_queue;
	double				tx_busy_until = 0;
	bool				tx_event = false;

	std::vector<RealPt>		buffers;		/* free ECBs */
	unsigned int			num_buffers = 0;
	uint16_t			buffer_seg = 0,buffer_seg_end = 0;
	std::vector<RealPt>		held;			/* ECBs in the hold queue */
	std::vector<Block>		pool;

	RealPt Ptr(unsigned int ofs) const { return RealMake(seg,(uint16_t)ofs); }
	PhysPt Config(unsigned int board) const { return PhysMake(seg,(uint16_t)(OFS_CONFIG+board*CFG_SIZE)); }
	PhysPt Head(ChainKind kind,unsigned int board) const { return PhysMake(seg,(uint16_t)(OFS_CHAINS+(kind*MAX_BOARDS+board)*4u)); }
	void Count(unsigned int table,unsigned int counter);
	void CountLSL(unsigned int counter) { Count(OFS_LSLSTAT,counter); }
	void CountMLID(unsigned int counter) { Count(OFS_MLIDSTAT,counter); }
	uint16_t AllocateMemory(unsigned int paras,const char *what);
	void AddPool(uint16_t segment,uint16_t paras);

	unsigned int LSLFunction(bool &run_events);
	unsigned int GeneralFunction(void);
	unsigned int ControlFunction(void);

	bool ReadName(PhysPt p,std::string &name) const;
	unsigned int FindStack(const std::string &name) const;
	ProtocolID *FindPID(unsigned int stack,uint16_t frame);
	void ReleaseIRQ(void);

	unsigned int RegisterStack(void);
	unsigned int AddProtocolID(void);
	unsigned int ModifyFilter(void);
	unsigned int RegisterChain(ChainKind kind,RealPt entry);
	unsigned int DeregisterChain(ChainKind kind,RealPt entry);
	unsigned int RegisterROM(ChainKind kind);
	unsigned int DeregisterROM(ChainKind kind);
	unsigned int Defragment(void);
	unsigned int CancelEvent(void);
	unsigned int FindHeld(bool remove);

	void Complete(RealPt ecb,uint16_t status);
	void Send(RealPt ecb,bool resubmitted);
	void MLIDSend(RealPt ecb);
	void PumpTransmit(void);
	bool OfferChain(ChainKind kind,unsigned int board,RealPt after,PhysPt look,RealPt &ecb);
	bool OfferPacket(PhysPt look,RealPt &ecb);
	unsigned int Resubmit(ChainKind kind);
	void Deliver(const Packet &packet);
	void WriteLineSpeed(void);
};

ODI *odi = NULL;

Bitu ODI_InitCall(void)		{ if (odi) odi->InitCall(); return CBRET_NONE; }
Bitu ODI_ProtocolCall(void)	{ SETFLAGBIT(CF,false); if (odi) odi->ProtocolCall(); return CBRET_NONE; }
Bitu ODI_GeneralCall(void)	{ SETFLAGBIT(CF,false); if (odi) odi->GeneralCall(); return CBRET_NONE; }
Bitu ODI_ControlCall(void)	{ if (odi) odi->ControlCall(); return CBRET_NONE; }
Bitu ODI_MLIDSupport(void)	{ reg_ax = BAD_COMMAND; SETFLAGBIT(ZF,false); return CBRET_NONE; } /* there is no other driver */
Bitu ODI_NextEvent(void)	{ SETFLAGBIT(ZF,true); if (odi) odi->NextEvent(); return CBRET_NONE; }
bool ODI_Multiplex(void)	{ return odi != NULL && odi->Multiplex(); }
void ODI_TransmitEvent(Bitu)	{ if (odi) odi->TransmitEvent(); }
void ODI_TimerEvent(Bitu id)	{ if (odi) odi->TimerEvent((unsigned int)id); }

ODI::ODI(const std::vector<Board> &_boards,unsigned int buffer_count,unsigned int pool_size) : boards(_boards) {
	NE2K_GetHardwareAddress(mac);
	start = PIC_FullIndex();

	cb_init.Allocate(ODI_InitCall,"ODI LSL initialization");
	cb_protocol.Allocate(ODI_ProtocolCall,"ODI LSL protocol support");
	cb_event.Allocate(ODI_NextEvent,"ODI LSL next event");
	cb_general.Allocate(ODI_GeneralCall,"ODI LSL general services");
	cb_mlidsup.Allocate(ODI_MLIDSupport,"ODI LSL MLID support");
	cb_control.Allocate(ODI_ControlCall,"ODI MLID control");

	seg = DOS_GetMemory((uint16_t)((DRIVER_SIZE+15u)/16u),"Novell ODI");

	const PhysPt base = PhysMake(seg,0);
	PhysPt p;
	const auto emit = [&p](std::initializer_list<unsigned int> bytes) {
		for (const unsigned int b : bytes) phys_writeb(p++,(uint8_t)b);
	};
	const auto emit_callback = [&emit](unsigned int cb) {
		emit({0xFE,0x38,cb & 0xFFu,cb >> 8u});
	};

	for (unsigned int i=0;i < DRIVER_SIZE;i++) phys_writeb(base+i,0);

	p = base+OFS_SIGNATURE;
	for (const char *s = "LINKSUP$";*s;s++) emit({(unsigned char)*s});

	p = base+OFS_NETCFG;
	for (const char *s = "NET.CFG";*s;s++) emit({(unsigned char)*s});

	p = base+OFS_INIT;	emit_callback(cb_init.Get_callback()); emit({0xCB});	/* RETF */
	p = base+OFS_CONTROL;	emit_callback(cb_control.Get_callback()); emit({0xCB});
	p = base+OFS_MLIDSUP;	emit_callback(cb_mlidsup.Get_callback()); emit({0xCB});

	p = base+OFS_GENERAL;
	emit_callback(cb_general.Get_callback());
	emit({0x72,0x01,0xCB});					/* JC +1, RETF */
	emit({0x2E,0xFF,0x2E,OFS_TARGET,0x00});			/* JMP FAR [CS:target], a service of a program */

	p = base+OFS_PROTOCOL;
	emit_callback(cb_protocol.Get_callback());
	emit({0x72,0x01,0xCB});					/* JC +1: call the ESRs. RETF */
	emit({0x9C,0x50,0x53,0x51,0x52,0x56,0x57,0x55,0x1E,0x06}); /* PUSHF, PUSH AX BX CX DX SI DI BP DS ES */
	const PhysPt loop = p;
	emit({0xFA,0xFC});					/* CLI, CLD */
	emit_callback(cb_event.Get_callback());			/* ZF=1: no event */
	emit({0x74,0x07});					/* JZ done */
	emit({0x2E,0xFF,0x1E,OFS_TARGET,0x00});			/* CALL FAR [CS:target] */
	emit({0xEB,(unsigned int)(loop-(p+2u)) & 0xFFu});	/* JMP loop */
	/* done: */
	emit({0x07,0x1F,0x5D,0x5F,0x5E,0x5A,0x59,0x5B,0x58,0x9D}); /* POP ES DS BP DI SI DX CX BX AX, POPF */
	emit({0x0B,0xC0,0xCB});					/* OR AX,AX, RETF */
	if (p > base+OFS_CHAINS) E_Exit("ODI: code too large");

	/* Tables */
	if (buffer_count != 0) {
		const unsigned int paras = (ECB_SIZE+BUFFER_DATA+15u)/16u;

		if ((buffer_seg=AllocateMemory(buffer_count*paras,"buffers")) != 0) {
			buffer_seg_end = (uint16_t)(buffer_seg+buffer_count*paras);
			num_buffers = buffer_count;
			for (unsigned int i=0;i < buffer_count;i++) buffers.push_back(RealMake((uint16_t)(buffer_seg+i*paras),0));
		}
	}
	if (pool_size != 0) {
		const uint16_t s = AllocateMemory(pool_size*64u,"memory pool");

		if (s != 0) AddPool(s,(uint16_t)(pool_size*64u));
	}

	p = base+OFS_LSLCONFIG;
	phys_writeb(p+0x00,1);		/* table version 1.11 */
	phys_writeb(p+0x01,11);
	phys_writew(p+0x02,(uint16_t)num_buffers);
	if (num_buffers != 0) phys_writew(p+0x06,BUFFER_DATA);
	phys_writeb(p+0x0A,2);		/* LSL version 2.11 */
	phys_writeb(p+0x0B,11);
	phys_writew(p+0x0C,MAX_BOARDS);
	phys_writew(p+0x0E,MAX_STACKS);

	p = base+OFS_LSLSTAT;
	phys_writeb(p+0x00,1);		/* table version 1.01 */
	phys_writeb(p+0x01,1);
	phys_writew(p+0x02,LSL_COUNTERS);
	phys_writed(p+0x04,0x013FFFFF);	/* the unused counters */

	p = base+OFS_MLIDSTAT;
	phys_writeb(p+0x00,1);		/* table version 1.01 */
	phys_writeb(p+0x01,1);
	phys_writew(p+0x02,MLID_COUNTERS);
	phys_writed(p+0x04,0x0003FFFF);

	PhysPt name = base+OFS_NAMES;
	const auto put_name = [&name,base,this](const char *s) {
		const RealPt r = Ptr((unsigned int)(name-base));

		phys_writeb(name++,(uint8_t)strlen(s));
		do phys_writeb(name++,(uint8_t)*s); while (*s++);
		return r;
	};
	const RealPt long_name = put_name("DOSBox-X NE2000 Ethernet");
	const RealPt short_name = put_name("NE2000");
	const Section_prop *section = static_cast<Section_prop *>(control->GetSection("ne2000"));

	for (unsigned int i=0;i < boards.size();i++) {
		p = Config(i);
		for (const char *s = "HardwareDriverMLID        ";*s;s++) phys_writeb(p++,(uint8_t)*s);
		phys_writeb(p++,1);	/* table version 1.12, with IEEE 802.2 Type II */
		phys_writeb(p++,12);
		p = Config(i);
		for (unsigned int b=0;b < 6;b++) phys_writeb(p+CFG_MAC+b,mac[b]);
		phys_writew(p+CFG_MODEFLAGS,0xA0C9);	/* multicast, raw send, promiscuous, canonical address */
		phys_writew(p+CFG_BOARD,(uint16_t)i);
		phys_writew(p+CFG_INSTANCE,(uint16_t)i);
		phys_writew(p+CFG_MAXPACKET,DOSNET_MAX_FRAME);
		phys_writew(p+CFG_BESTDATA,(uint16_t)(DOSNET_MAX_FRAME-boards[i].header));
		phys_writew(p+CFG_WORSTDATA,(uint16_t)(DOSNET_MAX_FRAME-boards[i].header_max));
		phys_writed(p+CFG_LONGNAME,long_name);
		phys_writed(p+CFG_SHORTNAME,short_name);
		phys_writed(p+CFG_FRAMENAME,put_name(boards[i].name));
		phys_writew(p+CFG_FRAMEID,boards[i].frame);
		phys_writew(p+CFG_LOOKAHEAD,18);
		phys_writeb(p+CFG_VERSION,1);
		phys_writew(p+CFG_RETRIES,10);
		phys_writew(p+CFG_IOADDRESS,(uint16_t)section->Get_hex("nicbase"));
		phys_writew(p+CFG_IORANGE,0x20);
		phys_writeb(p+CFG_IRQ,(uint8_t)NE2K_GetIRQ());
		for (unsigned int b=1;b < 4;b++) phys_writeb(p+CFG_IRQ+b,0xFF);
	}
	if (name > base+DRIVER_SIZE) E_Exit("ODI: names too long");
	WriteLineSpeed();

	DOS_AddMultiplexHandler(ODI_Multiplex);

	std::string list;
	for (const Board &b : boards) list += std::string(list.empty() ? "" : ", ") + b.name;
	LOG_MSG("Novell ODI: LSL and NE2000 driver installed, %s",list.c_str());
}

ODI::~ODI() {
	DOSNET_UnhookIRQ(this);
	DOS_DelMultiplexHandler(ODI_Multiplex);
	PIC_RemoveEvents(ODI_TransmitEvent);
	PIC_RemoveEvents(ODI_TimerEvent);
}

void ODI::Count(unsigned int table,unsigned int counter) {
	const PhysPt p = PhysMake(seg,(uint16_t)(table+8u+counter*4u));

	phys_writed(p,phys_readd(p)+1u);
}

/* conventional memory that belongs to DOS */
uint16_t ODI::AllocateMemory(unsigned int paras,const char *what) {
	const uint16_t old_psp = dos.psp();
	uint16_t segment = 0,size = (uint16_t)paras;

	dos.psp(8);
	const bool ok = paras < 0xA000u && DOS_AllocateMemory(&segment,&size);
	dos.psp(old_psp);

	if (!ok) {
		LOG_MSG("Novell ODI: not enough conventional memory for the %s",what);
		return 0;
	}
	return segment;
}

void ODI::WriteLineSpeed(void) {
	const uint32_t speed = NE2K_GetSpeed();
	const double time = DOSNET_FrameTime(586);

	for (unsigned int i=0;i < boards.size();i++) {
		phys_writew(Config(i)+CFG_LINESPEED,(uint16_t)(speed % 1000000u == 0 ? speed/1000000u : 0x8000u | (speed/1000u)));
		phys_writew(Config(i)+CFG_TRANSPORTTIME,(uint16_t)(time < 1 ? 1 : time > 65535 ? 65535 : time));
	}
}

bool ODI::Multiplex(void) {
	if (reg_ah != MULTIPLEX || reg_al != 0) return false;
	reg_al = 0xFF;
	SegSet16(es,seg);
	reg_si = OFS_SIGNATURE;
	reg_dx = seg;
	reg_bx = OFS_INIT;
	return true;
}

void ODI::InitCall(void) {
	const PhysPt p = PhysMake(SegValue(es),reg_si);

	switch (reg_bx) {
		case 1: /* RegisterMLID */
			LOG_MSG("Novell ODI: cannot add another network card driver to the built-in LSL");
			reg_ax = OUT_OF_RESOURCES;
			SETFLAGBIT(ZF,false);
			SETFLAGBIT(CF,false);
			break;
		case 4: /* GetEntryPoints */
			mem_writed(p+8,Ptr(OFS_MLIDSUP));
			/* fall through */
		case 2: /* GetProtocolSupportEntry */
			mem_writed(p,Ptr(OFS_PROTOCOL));
			mem_writed(p+4,Ptr(OFS_GENERAL));
			break;
		case 3: /* GetMLIDSupportEntry */
			SegSet16(es,seg);
			reg_si = OFS_MLIDSUP;
			break;
	}
}

/* ---- Protocol stacks */

/* Length byte and characters */
bool ODI::ReadName(PhysPt p,std::string &name) const {
	const unsigned int len = mem_readb(p);

	name.clear();
	if (len == 0 || len > MAX_NAME) return false;
	for (unsigned int i=1;i <= len;i++) {
		const char c = (char)mem_readb(p+i);
		name += (c >= 'a' && c <= 'z') ? (char)(c-32) : c;
	}
	return true;
}

unsigned int ODI::FindStack(const std::string &name) const {
	unsigned int i;

	for (i=0;i < MAX_STACKS;i++) {
		if (stacks[i].named && stacks[i].name == name) break;
	}
	return i;
}

ProtocolID *ODI::FindPID(unsigned int stack,uint16_t frame) {
	for (ProtocolID &p : pids) {
		if (p.stack == stack && p.frame == frame) return &p;
	}
	return NULL;
}

/* The interrupt is only taken while somebody uses it */
void ODI::ReleaseIRQ(void) {
	for (const Stack &s : stacks) {
		if (s.registered) return;
	}
	for (unsigned int i=0;i < 3*MAX_BOARDS;i++) {
		if (phys_readd(PhysMake(seg,(uint16_t)(OFS_CHAINS+i*4u))) != 0) return;
	}
	if (!timers.empty() || !tx_queue.empty() || !events.empty()) return;
	DOSNET_UnhookIRQ(this);
	rx_queue.clear();
	in_receive = false;
	critical = 0;
}

unsigned int ODI::RegisterStack(void) {
	const PhysPt p = PhysMake(SegValue(es),reg_si);
	std::string name;

	if (!ReadName(Phys(ReadPtr(p)),name)) return BAD_PARAMETER;

	unsigned int i = FindStack(name);

	if (i < MAX_STACKS && stacks[i].registered) return DUPLICATE_ENTRY;
	if (i == MAX_STACKS) {
		for (i=0;i < MAX_STACKS && stacks[i].named;i++);
		if (i == MAX_STACKS) return OUT_OF_RESOURCES;
	}
	stacks[i] = Stack();
	stacks[i].named = stacks[i].registered = true;
	stacks[i].name = name;
	stacks[i].receive = ReadPtr(p+4);
	stacks[i].control = ReadPtr(p+8);
	reg_bx = (uint16_t)i;
	DOSNET_HookIRQ(this);
	return SUCCESSFUL;
}

unsigned int ODI::AddProtocolID(void) {
	const PhysPt p = PhysMake(SegValue(es),reg_si);
	std::string name;
	ProtocolID entry;

	if (!ReadName(PhysMake(reg_cx,reg_di),name)) return BAD_PARAMETER;

	unsigned int i = FindStack(name);

	if (i < MAX_STACKS && FindPID(i,reg_ax) != NULL) return DUPLICATE_ENTRY;
	if (pids.size() >= MAX_PIDS) return OUT_OF_RESOURCES;
	if (i == MAX_STACKS) {
		for (i=0;i < MAX_STACKS && stacks[i].named;i++);
		if (i == MAX_STACKS) return OUT_OF_RESOURCES;
		stacks[i].named = true;
		stacks[i].name = name;
	}
	entry.frame = reg_ax;
	entry.stack = i;
	for (unsigned int b=0;b < 6;b++) entry.pid[b] = mem_readb(p+b);
	for (uint16_t &m : entry.mask) m = DEST_DEFAULT;
	pids.push_back(entry);
	return SUCCESSFUL;
}

unsigned int ODI::ModifyFilter(void) {
	if (reg_ax >= boards.size()) return BAD_PARAMETER;

	if (reg_cx < 0x1000) {
		ProtocolID * const p = FindPID(reg_cx,boards[reg_ax].frame);

		if (p == NULL) return ITEM_NOT_PRESENT;
		if (reg_dx != 0) p->mask[reg_ax] = reg_dx;
		reg_dx = p->mask[reg_ax];
		return SUCCESSFUL;
	}
	for (unsigned int kind=0;kind < 3;kind++) {
		if (!(reg_cx & chain_id[kind])) continue;
		for (RealPt e = phys_readd(Head((ChainKind)kind,reg_ax));e != 0;e = ReadPtr(Phys(e))) {
			if (mem_readw(Phys(e,CHAIN_ID)) != reg_cx) continue;
			if (reg_dx != 0) mem_writew(Phys(e,CHAIN_MASK),reg_dx);
			reg_dx = mem_readw(Phys(e,CHAIN_MASK));
			return SUCCESSFUL;
		}
		break;
	}
	return ITEM_NOT_PRESENT;
}

/* Position 0 is the first and 4 the last of a chain, only one stack can have each of them. Of the others 1 are at the
 * front in the order they are loaded, 3 at the end in the opposite order, and 2 between them. The chain for sending
 * has these in the opposite order of the one for receiving, so that a pair of stacks undoes what it has done. */
unsigned int ODI::RegisterChain(ChainKind kind,RealPt entry) {
	const unsigned int board = mem_readw(Phys(entry,CHAIN_BOARD));
	const unsigned int position = mem_readw(Phys(entry,CHAIN_POSITION));
	const bool before = position == 3 || (position == 2 && kind == CHAIN_PRESCAN_TX);
	RealPt prev = 0,next;

	if (board >= boards.size() || position > 4) return BAD_PARAMETER;

	for (next=phys_readd(Head(kind,board));next != 0;next=ReadPtr(Phys(next))) {
		if (next == entry) return DUPLICATE_ENTRY;
		if ((position == 0 || position == 4) && mem_readw(Phys(next,CHAIN_POSITION)) == position) return DUPLICATE_ENTRY;
	}
	for (next=phys_readd(Head(kind,board));next != 0;prev=next,next=ReadPtr(Phys(next))) {
		const unsigned int other = mem_readw(Phys(next,CHAIN_POSITION));

		if (before ? other >= position : other > position) break;
	}
	mem_writed(Phys(entry,CHAIN_NEXT),next);
	mem_writew(Phys(entry,CHAIN_ID),(uint16_t)(chain_id[kind] | chain_counter++));
	mem_writew(Phys(entry,CHAIN_MASK),DEST_DEFAULT);
	if (prev != 0) mem_writed(Phys(prev,CHAIN_NEXT),entry);
	else phys_writed(Head(kind,board),entry);
	DOSNET_HookIRQ(this);
	return SUCCESSFUL;
}

unsigned int ODI::DeregisterChain(ChainKind kind,RealPt entry) {
	const unsigned int board = mem_readw(Phys(entry,CHAIN_BOARD));
	RealPt prev = 0,e;

	if (board >= boards.size()) return BAD_PARAMETER;
	for (e=phys_readd(Head(kind,board));e != 0 && e != entry;e=ReadPtr(Phys(e))) prev = e;
	if (e == 0) return ITEM_NOT_PRESENT;
	if (prev != 0) mem_writed(Phys(prev,CHAIN_NEXT),mem_readd(Phys(entry,CHAIN_NEXT)));
	else phys_writed(Head(kind,board),mem_readd(Phys(entry,CHAIN_NEXT)));
	ReleaseIRQ();
	return SUCCESSFUL;
}

/* RegisterRPLBootROM, and the same function for the prescan chain that older versions of the specification have. The
 * caller has only the addresses of the handlers, the StackChainStruc is in the memory of the driver. */
unsigned int ODI::RegisterROM(ChainKind kind) {
	const PhysPt p = PhysMake(SegValue(es),reg_si);
	const RealPt entry = Ptr(OFS_ROMCHAINS+((kind == CHAIN_DEFAULT ? 0 : MAX_BOARDS)+reg_ax)*CHAIN_SIZE);

	if (reg_ax >= boards.size()) return BAD_PARAMETER;
	if (phys_readw(Phys(entry,CHAIN_ID)) != 0) return DUPLICATE_ENTRY;

	phys_writew(Phys(entry,CHAIN_BOARD),reg_ax);
	phys_writew(Phys(entry,CHAIN_POSITION),kind == CHAIN_DEFAULT ? 4 : 2);
	phys_writed(Phys(entry,CHAIN_HANDLER),mem_readd(p));
	phys_writed(Phys(entry,CHAIN_CONTROL),mem_readd(p+4));
	return RegisterChain(kind,entry);
}

unsigned int ODI::DeregisterROM(ChainKind kind) {
	const RealPt entry = Ptr(OFS_ROMCHAINS+((kind == CHAIN_DEFAULT ? 0 : MAX_BOARDS)+reg_ax)*CHAIN_SIZE);

	if (reg_ax >= boards.size()) return BAD_PARAMETER;
	if (phys_readw(Phys(entry,CHAIN_ID)) == 0) return ITEM_NOT_PRESENT;

	const unsigned int err = DeregisterChain(kind,entry);

	phys_writew(Phys(entry,CHAIN_ID),0);
	return err;
}

/* Copy the data of an ECB, and the ECB itself unless AX is FFFFh, to one buffer */
unsigned int ODI::Defragment(void) {
	const RealPt src = RealMake(reg_cx,reg_di),dst = RealMake(SegValue(es),reg_si);
	const unsigned int count = mem_readw(Phys(src,ECB_FRAGMENTS));
	unsigned int ofs = 0;

	if (count > MAX_FRAGMENTS) return BAD_PARAMETER;
	if (reg_ax != 0xFFFF) {
		ofs = ECB_SIZE+reg_ax;
		for (unsigned int i=0;i < ECB_FRAGMENTS;i++) mem_writeb(Phys(dst,i),mem_readb(Phys(src,i)));
		mem_writew(Phys(dst,ECB_FRAGMENTS),1);
		mem_writed(Phys(dst,ECB_FRAGMENT),RealMake(RealSeg(dst),(uint16_t)(RealOff(dst)+ofs)));
		mem_writew(Phys(dst,ECB_FRAGMENT+4),mem_readw(Phys(src,ECB_DATALEN)));
	}
	for (unsigned int f=0;f < count;f++) {
		const RealPt from = ReadPtr(Phys(src,ECB_FRAGMENT+f*6u));
		const unsigned int len = mem_readw(Phys(src,ECB_FRAGMENT+f*6u+4u));

		for (unsigned int i=0;i < len;i++) mem_writeb(Phys(dst,ofs++),mem_readb(Phys(from,i)));
	}
	return SUCCESSFUL;
}

unsigned int ODI::CancelEvent(void) {
	const RealPt ecb = RealMake(SegValue(es),reg_si);

	for (size_t i=0;i < timers.size();i++) {
		if (timers[i].ecb != ecb) continue;
		timers.erase(timers.begin()+(std::ptrdiff_t)i);
		mem_writew(Phys(ecb,AES_STATUS),CANCELLED);
		return SUCCESSFUL;
	}
	for (size_t i=0;i < events.size();i++) {
		if (events[i] != ecb) continue;
		events.erase(events.begin()+(std::ptrdiff_t)i);
		CountLSL(LSL_CANCELLED);
		return SUCCESSFUL;
	}
	CountLSL(LSL_CANCEL_FAILED);
	return ITEM_NOT_PRESENT;
}

/* ScanPacket and GetHeldPacket, in the queue of HoldPacket */
unsigned int ODI::FindHeld(bool remove) {
	const RealPt from = RealMake(SegValue(es),reg_si);
	size_t i = 0;

	if (num_buffers == 0) return BAD_COMMAND;
	if (from != 0) {
		while (i < held.size() && held[i] != from) i++;
		if (!remove) i++; /* continue a search */
	}
	for (;i < held.size();i++) {
		const RealPt ecb = held[i];

		if (!(remove && from != 0)) {
			if (mem_readw(Phys(ecb,ECB_STACK)) != reg_ax) continue;
			if (reg_cx != 0xFFFF && mem_readw(Phys(ecb,ECB_PROTOCOL)) != reg_cx) continue;
		}
		if (remove) held.erase(held.begin()+(std::ptrdiff_t)i);
		SegSet16(es,RealSeg(ecb));
		reg_si = RealOff(ecb);
		return SUCCESSFUL;
	}
	return remove ? ITEM_NOT_PRESENT : NO_MORE_ITEMS;
}

/* Returns the completion code. run_events: call the ESRs before the function returns. */
unsigned int ODI::LSLFunction(bool &run_events) {
	const RealPt es_si = RealMake(SegValue(es),reg_si);
	const PhysPt es_si_phys = PhysMake(SegValue(es),reg_si);

	switch (reg_bx) {
		case 0: { /* GetECB */
			if (num_buffers == 0) return BAD_COMMAND;
			CountLSL(LSL_GETECB);
			if (buffers.empty()) {
				CountLSL(LSL_GETECB_FAILED);
				return OUT_OF_RESOURCES;
			}
			const RealPt ecb = buffers.back();
			buffers.pop_back();
			for (unsigned int i=0;i < ECB_SIZE;i += 2) mem_writew(Phys(ecb,i),0);
			mem_writew(Phys(ecb,ECB_FRAGMENTS),1);
			mem_writed(Phys(ecb,ECB_FRAGMENT),RealMake(RealSeg(ecb),ECB_SIZE));
			mem_writew(Phys(ecb,ECB_FRAGMENT+4),BUFFER_DATA);
			SegSet16(es,RealSeg(ecb));
			reg_si = RealOff(ecb);
			return SUCCESSFUL;
		}
		case 1: /* ReturnECB */
			if (num_buffers == 0) return BAD_COMMAND;
			if (SegValue(es) < buffer_seg || SegValue(es) >= buffer_seg_end) return BAD_PARAMETER;
			for (const RealPt b : buffers) {
				if (b == es_si) return BAD_PARAMETER;
			}
			buffers.push_back(es_si);
			return SUCCESSFUL;
		case 2: /* DefragmentECB */
			return Defragment();
		case 3: { /* ScheduleAESEvent */
			Timer t;

			t.ecb = es_si;
			t.id = ++timer_id;
			t.due = false;
			for (const Timer &o : timers) {
				if (o.ecb == es_si) return DUPLICATE_ENTRY;
			}
			timers.push_back(t);
			mem_writew(es_si_phys+AES_STATUS,1);
			PIC_AddEvent(ODI_TimerEvent,(float)mem_readd(es_si_phys+AES_MSECONDS),t.id);
			DOSNET_HookIRQ(this);
			return SUCCESSFUL;
		}
		case 4: /* CancelAESEvent */
			return CancelEvent();
		case 6: /* RegisterStack */
			return RegisterStack();
		case 7: /* DeregisterStack */
			if (reg_ax >= MAX_STACKS || !stacks[reg_ax].registered) return ITEM_NOT_PRESENT;
			stacks[reg_ax].registered = false;
			memset(stacks[reg_ax].bound,0,sizeof(stacks[reg_ax].bound));
			ReleaseIRQ();
			return SUCCESSFUL;
		case 8: /* RegisterRPLBootROM */
			return RegisterROM(CHAIN_DEFAULT);
		case 9: /* DeregisterRPLBootROM */
			return DeregisterROM(CHAIN_DEFAULT);
		case 10: /* the same for a prescan stack */
			return RegisterROM(CHAIN_PRESCAN_RX);
		case 11:
			return DeregisterROM(CHAIN_PRESCAN_RX);
		case 12: /* SendPacket */
			DOSNET_HookIRQ(this);
			Send(es_si,false);
			run_events = true;
			return SUCCESSFUL;
		case 13: /* HoldPacket */
			if (num_buffers == 0) return BAD_COMMAND;
			held.push_back(es_si);
			return SUCCESSFUL;
		case 14: /* GetHeldPacket */
			return FindHeld(true);
		case 15: /* ScanPacket */
			return FindHeld(false);
		case 16: { /* GetStackIDFromName */
			std::string name;

			if (!ReadName(es_si_phys,name)) return BAD_PARAMETER;
			const unsigned int i = FindStack(name);
			if (i == MAX_STACKS || !stacks[i].registered) return ITEM_NOT_PRESENT;
			reg_bx = (uint16_t)i;
			return SUCCESSFUL;
		}
		case 17: { /* GetPIDFromStackIDBoard */
			if (reg_ax >= MAX_STACKS || !stacks[reg_ax].registered || reg_cx >= boards.size()) return BAD_PARAMETER;
			const ProtocolID * const pid = FindPID(reg_ax,boards[reg_cx].frame);
			if (pid == NULL) return ITEM_NOT_PRESENT;
			for (unsigned int i=0;i < 6;i++) mem_writeb(es_si_phys+i,pid->pid[i]);
			return SUCCESSFUL;
		}
		case 18: /* GetMLIDControlEntry */
			if (reg_ax >= boards.size()) return NO_MORE_ITEMS;
			SegSet16(es,seg);
			reg_si = OFS_CONTROL;
			return SUCCESSFUL;
		case 19: /* GetProtocolControlEntry */
			if (reg_ax >= MAX_STACKS) return NO_MORE_ITEMS;
			if (!stacks[reg_ax].registered) return ITEM_NOT_PRESENT;
			SegSet16(es,RealSeg(stacks[reg_ax].control));
			reg_si = RealOff(stacks[reg_ax].control);
			return SUCCESSFUL;
		case 20: /* GetLSLStatistics */
			SegSet16(es,seg);
			reg_si = OFS_LSLSTAT;
			return SUCCESSFUL;
		case 21: /* BindStack */
		case 22: { /* UnbindStack */
			const bool bind = reg_bx == 21;

			if (reg_ax >= MAX_STACKS || !stacks[reg_ax].registered || reg_cx >= boards.size()) return BAD_PARAMETER;
			if (stacks[reg_ax].bound[reg_cx] == bind) return bind ? DUPLICATE_ENTRY : ITEM_NOT_PRESENT;
			stacks[reg_ax].bound[reg_cx] = bind;
			return SUCCESSFUL;
		}
		case 23: /* AddProtocolID */
			return AddProtocolID();
		case 24: /* RelinquishControl */
			PumpTransmit();
			run_events = true;
			return SUCCESSFUL;
		case 25: /* GetLSLConfiguration */
			SegSet16(es,seg);
			reg_si = OFS_LSLCONFIG;
			return SUCCESSFUL;
		case 27: /* RegisterDefaultStackChain */
			return RegisterChain(CHAIN_DEFAULT,es_si);
		case 28: /* RegisterPrescanRxChain */
			return RegisterChain(CHAIN_PRESCAN_RX,es_si);
		case 29: /* RegisterPrescanTxChain */
			return RegisterChain(CHAIN_PRESCAN_TX,es_si);
		case 30: /* DeregisterDefaultStackChain */
			return DeregisterChain(CHAIN_DEFAULT,es_si);
		case 31: /* DeregisterPrescanRxChain */
			return DeregisterChain(CHAIN_PRESCAN_RX,es_si);
		case 32: /* DeregisterPrescanTxChain */
			return DeregisterChain(CHAIN_PRESCAN_TX,es_si);
		case 33: /* GetStartOfChain */
			if (reg_cx >= boards.size()) return BAD_PARAMETER;
			SegSet16(es,seg);
			reg_bx = (uint16_t)(OFS_CHAINS+(CHAIN_DEFAULT*MAX_BOARDS+reg_cx)*4u);
			reg_si = (uint16_t)(OFS_CHAINS+(CHAIN_PRESCAN_RX*MAX_BOARDS+reg_cx)*4u);
			reg_di = (uint16_t)(OFS_CHAINS+(CHAIN_PRESCAN_TX*MAX_BOARDS+reg_cx)*4u);
			return SUCCESSFUL;
		case 34: /* ResubmitDefault */
			return Resubmit(CHAIN_DEFAULT);
		case 35: /* ResubmitPrescanRx */
			return Resubmit(CHAIN_PRESCAN_RX);
		case 36: /* ResubmitPrescanTx */
			if (mem_readw(es_si_phys+ECB_BOARD) >= boards.size()) return BAD_PARAMETER;
			Send(es_si,true);
			run_events = true;
			return SUCCESSFUL;
		case 37: /* HoldEvent */
			mem_writed(es_si_phys+ECB_NEXT,0);
			events.push_back(es_si);
			return SUCCESSFUL;
		case 39: /* EndCriticalSection */
			if (critical != 0) critical--;
			run_events = true;
			return SUCCESSFUL;
		case 41: /* ServiceEvents */
			run_events = true;
			return SUCCESSFUL;
		case 42: { /* GetBoundBoardInfo */
			uint16_t mask = 0;

			if (reg_ax >= boards.size()) return BAD_PARAMETER;
			for (unsigned int i=0;i < MAX_STACKS;i++) {
				if (stacks[i].bound[reg_ax]) mask |= (uint16_t)(1u << i);
			}
			reg_bx = mask;
			reg_dx = 0;
			return SUCCESSFUL;
		}
		case 43: /* ModifyStackFilter */
			return ModifyFilter();
		default:
			return BAD_COMMAND;
	}
}

void ODI::ProtocolCall(void) {
	switch (reg_bx) { /* without a completion code */
		case 5: { /* GetIntervalMarker */
			const uint32_t ms = (uint32_t)(uint64_t)(PIC_FullIndex()-start);

			reg_ax = (uint16_t)ms;
			reg_dx = (uint16_t)(ms >> 16u);
			return;
		}
		case 26: /* GetTickMarker */
			reg_ax = (uint16_t)((PIC_FullIndex()-start)*(1193182.0/65536/1000));
			return;
		case 38: /* StartCriticalSection */
			critical++;
			return;
		case 40: /* GetCriticalSectionStatus */
			reg_bx = (uint16_t)critical;
			return;
	}

	bool run_events = false;

	/* SendPacket, EndCriticalSection and ServiceEvents return with interrupts disabled */
	if (reg_bx == 12 || reg_bx == 39 || reg_bx == 41) {
		SETFLAGBIT(IF,false);
	}

	reg_ax = (uint16_t)LSLFunction(run_events);
	SETFLAGBIT(ZF,reg_ax == 0);
	SETFLAGBIT(CF,run_events);
}

/* ---- Events */

void ODI::Complete(RealPt ecb,uint16_t status) {
	mem_writew(Phys(ecb,ECB_STATUS),status);
	mem_writed(Phys(ecb,ECB_NEXT),0);
	events.push_back(ecb);
}

void ODI::TimerEvent(unsigned int id) {
	for (Timer &t : timers) {
		if (t.id == id) {
			t.due = true;
			DOSNET_RaiseIRQ();
			break;
		}
	}
}

/* The next ESR to call. Interrupts are disabled. */
bool ODI::IRQCall(RealPt &routine) {
	/* a stack can enable interrupts in its receive handler */
	while (!in_receive && !rx_queue.empty() && (events.empty() || critical != 0)) {
		const Packet packet = std::move(rx_queue.front());

		rx_queue.pop_front();
		in_receive = true;
		Deliver(packet);
		in_receive = false;
	}

	if (critical != 0) {
		if (!events.empty()) CountLSL(LSL_POSTPONED);
		return false;
	}

	RealPt ecb = 0;

	for (size_t i=0;i < timers.size();i++) {
		if (!timers[i].due) continue;
		ecb = timers[i].ecb;
		timers.erase(timers.begin()+(std::ptrdiff_t)i);
		mem_writed(Phys(ecb,AES_NEXT),0);
		mem_writed(Phys(ecb,AES_MSECONDS),0);
		mem_writew(Phys(ecb,AES_STATUS),0);
		CountLSL(LSL_AES);
		routine = ReadPtr(Phys(ecb,AES_ESR));
		break;
	}
	if (ecb == 0) {
		if (events.empty()) return false;
		ecb = events.front();
		events.pop_front();
		routine = ReadPtr(Phys(ecb,ECB_ESR));
	}
	SegSet16(es,RealSeg(ecb));
	reg_si = RealOff(ecb);
	return true;
}

/* The same outside of the interrupt */
void ODI::NextEvent(void) {
	RealPt routine;

	if (!IRQCall(routine)) return;
	phys_writed(PhysMake(seg,OFS_TARGET),routine);
	SETFLAGBIT(ZF,false);
}

/* ---- Transmission */

/* resubmitted: from the prescan stack at DS:DI, which has taken the packet before */
void ODI::Send(RealPt ecb,bool resubmitted) {
	const unsigned int board = mem_readw(Phys(ecb,ECB_BOARD));
	RealPt e;

	if (!resubmitted) CountLSL(LSL_TX);
	if (board >= boards.size() || shutdown) {
		Complete(ecb,MLID_SHUTDOWN);
		return;
	}

	e = resubmitted ? ReadPtr(PhysMake(SegValue(ds),reg_di)) : phys_readd(Head(CHAIN_PRESCAN_TX,board));
	while (e != 0) {
		const RealPt next = ReadPtr(Phys(e)),handler = ReadPtr(Phys(e,CHAIN_HANDLER));
		bool consumed;
		{
			const SavedRegs saved;

			SegSet16(es,RealSeg(ecb));
			reg_si = RealOff(ecb);
			SegSet16(ds,RealSeg(e));
			reg_di = RealOff(e);
			CALLBACK_RunRealFar(RealSeg(handler),RealOff(handler));
			consumed = GETFLAG(ZF) != 0;
		}
		if (consumed) return;
		e = next;
	}
	MLIDSend(ecb);
}

void ODI::MLIDSend(RealPt ecb) {
	const Board &board = boards[mem_readw(Phys(ecb,ECB_BOARD))];
	const unsigned int stack = mem_readw(Phys(ecb,ECB_STACK));
	const unsigned int count = mem_readw(Phys(ecb,ECB_FRAGMENTS));
	const unsigned int datalen = mem_readw(Phys(ecb,ECB_DATALEN));
	Transmit tx;
	std::vector<uint8_t> &frame = tx.frame;
	uint8_t pid[6];

	tx.ecb = ecb;
	for (unsigned int i=0;i < 6;i++) pid[i] = mem_readb(Phys(ecb,ECB_PROTID+i));

	/* a stack ID of FFF8h or more: the first fragment has the header */
	if (stack < 0xFFF8) {
		for (unsigned int i=0;i < 6;i++) frame.push_back(mem_readb(Phys(ecb,ECB_ADDRESS+i)));
		frame.insert(frame.end(),mac,mac+6);
		frame.resize(14);
		switch (board.frame) {
			case FRAME_ETHERNET_II:
				frame[12] = pid[4];
				frame[13] = pid[5];
				break;
			case FRAME_ETHERNET_802_2:
				if (pid[0] == 0) { /* DSAP only */
					frame.push_back(pid[5]);
					frame.push_back(pid[5]);
					frame.push_back(0x03);
				}
				else { /* the last bytes are the 802.2 header */
					const unsigned int len = pid[0] < 5 ? pid[0]+1u : 5u;

					frame.insert(frame.end(),pid+6-len,pid+6);
				}
				break;
			case FRAME_ETHERNET_SNAP:
				frame.push_back(0xAA);
				frame.push_back(0xAA);
				frame.push_back(0x03);
				frame.insert(frame.end(),pid+1,pid+6);
				break;
		}
	}

	if (count == 0 || count > MAX_FRAGMENTS || frame.size()+datalen > DOSNET_MAX_FRAME || frame.size()+datalen < 14) {
		CountMLID(frame.size()+datalen > DOSNET_MAX_FRAME ? MLID_TX_BIG : MLID_TX_ERROR);
		Complete(ecb,BAD_PARAMETER);
		return;
	}

	const size_t end = frame.size()+datalen;
	for (unsigned int f=0;f < count;f++) {
		const RealPt from = ReadPtr(Phys(ecb,ECB_FRAGMENT+f*6u));
		const unsigned int len = mem_readw(Phys(ecb,ECB_FRAGMENT+f*6u+4u));

		for (unsigned int i=0;i < len && frame.size() < end;i++) frame.push_back(mem_readb(Phys(from,i)));
	}
	frame.resize(end,0);

	if (stack < 0xFFF8 && board.frame != FRAME_ETHERNET_II) {
		/* some old drivers cannot send an odd number of bytes, Novell's have an even length in these frames */
		if (board.frame == FRAME_ETHERNET_802_3 && (frame.size() & 1)) frame.push_back(0);
		frame[12] = (uint8_t)((frame.size()-14u) >> 8u);
		frame[13] = (uint8_t)(frame.size()-14u);
	}
	if (frame.size() < DOSNET_MIN_FRAME) frame.resize(DOSNET_MIN_FRAME,0);

	tx_queue.push_back(std::move(tx));
	PumpTransmit();
}

/* The card has room for the packet that it sends and for the next one, then the ECBs have to wait */
void ODI::PumpTransmit(void) {
	const double now = PIC_FullIndex(),max = DOSNET_FrameTime(DOSNET_MAX_FRAME);

	while (!tx_queue.empty() && tx_busy_until-now <= max) {
		const Transmit tx = std::move(tx_queue.front());

		tx_queue.pop_front();
		if (NE2K_SendPacket(tx.frame.data(),(unsigned int)tx.frame.size())) {
			if (tx_busy_until < now) tx_busy_until = now;
			tx_busy_until += DOSNET_FrameTime((unsigned int)tx.frame.size());
			CountMLID(MLID_TX);
			Complete(tx.ecb,SUCCESSFUL);
		}
		else { /* no link */
			CountMLID(MLID_TX_ERROR);
			Complete(tx.ecb,FAIL);
		}
	}
	if (!tx_queue.empty() && !tx_event) {
		tx_event = true;
		PIC_AddEvent(ODI_TransmitEvent,(float)(tx_busy_until-now-max));
	}
}

void ODI::TransmitEvent(void) {
	tx_event = false;
	PumpTransmit();
	if (!events.empty()) DOSNET_RaiseIRQ();
}

/* ---- Reception */

/* Frame from the backend */
void ODI::Receive(const uint8_t *buf,unsigned int len) {
	if (len < 14 || len > DOSNET_MAX_FRAME || shutdown) return;
	if (!memcmp(buf+6,mac,6)) return; /* own packet, some backends give it back */

	/* does somebody listen? */
	bool wanted = false;
	for (const Stack &s : stacks) {
		if (s.registered) wanted = true;
	}
	for (unsigned int i=0;i < 2*MAX_BOARDS;i++) {
		if (phys_readd(PhysMake(seg,(uint16_t)(OFS_CHAINS+i*4u))) != 0) wanted = true;
	}
	if (!wanted) return;

	Packet p;
	if (!memcmp(buf,mac,6)) p.desttype = DEST_DIRECT;
	else if (!memcmp(buf,"\xFF\xFF\xFF\xFF\xFF\xFF",6)) p.desttype = DEST_BROADCAST;
	else if (!(buf[0] & 1)) p.desttype = DEST_REMOTE_UNICAST;
	else {
		p.desttype = 0x0008;	/* a multicast address that is not enabled */
		for (unsigned int i=0;i < MAX_MULTICAST;i++) {
			const PhysPt m = PhysMake(seg,(uint16_t)(OFS_MULTICAST+i*8u));
			unsigned int b;

			if (phys_readw(m+6) == 0) continue;
			for (b=0;b < 6 && phys_readb(m+b) == buf[b];b++);
			if (b == 6) p.desttype = DEST_MULTICAST;
		}
	}
	if ((p.desttype & (DEST_REMOTE_UNICAST|0x0008)) && !promiscuous) return;

	/* The frame type selects the board */
	const unsigned int type = (unsigned int)buf[12] << 8u | buf[13];
	uint16_t frame;

	memset(p.pid,0,6);
	if (type > 1500) {
		frame = FRAME_ETHERNET_II;
		p.header = 14;
		p.length = len-14u;
		p.pid[4] = buf[12];
		p.pid[5] = buf[13];
	}
	else {
		if (type < 3 || type > len-14u) {
			CountMLID(MLID_RX_ERROR);
			return;
		}
		if (buf[14] == 0xFF && buf[15] == 0xFF) {
			frame = FRAME_ETHERNET_802_3;
			p.header = 14;
		}
		else if (buf[14] == 0xAA && buf[15] == 0xAA && buf[16] == 0x03 && type >= 8) {
			frame = FRAME_ETHERNET_SNAP;
			p.header = 22;
			memcpy(p.pid+1,buf+17,5);
		}
		else {
			const bool type1 = (buf[16] & 3) == 3; /* else the control field has two bytes */

			if (!type1 && type < 4) return;
			frame = FRAME_ETHERNET_802_2;
			p.header = type1 ? 17 : 18;
			p.desttype |= type1 ? RX_8022_TYPE1 : RX_8022_TYPE2;
			p.pid[5] = buf[14];
		}
		p.length = 14u+type-p.header;
	}
	for (p.board=0;p.board < boards.size() && boards[p.board].frame != frame;p.board++);
	if (p.board == boards.size()) return;

	if (rx_queue.size() >= MAX_QUEUE) {
		CountMLID(MLID_RX_OVERFLOW);
		return;
	}
	p.frame.assign(buf,buf+len);
	rx_queue.push_back(std::move(p));
	if (!in_receive) DOSNET_RaiseIRQ();
}

/* Ask the stacks of a chain. look: LookAheadStruc in memory of the program */
bool ODI::OfferChain(ChainKind kind,unsigned int board,RealPt after,PhysPt look,RealPt &ecb) {
	RealPt e = after != 0 ? ReadPtr(Phys(after)) : phys_readd(Head(kind,board));

	while (e != 0) {
		const RealPt next = ReadPtr(Phys(e)),handler = ReadPtr(Phys(e,CHAIN_HANDLER));

		if (mem_readw(Phys(e,CHAIN_MASK)) & mem_readw(look+LOOK_DESTTYPE)) {
			SegSet16(es,RealSeg(e));
			reg_si = RealOff(e);
			const uint16_t look_seg = SegValue(ds),look_ofs = reg_di;
			CALLBACK_RunRealFar(RealSeg(handler),RealOff(handler));
			SETFLAGBIT(IF,false);
			SETFLAGBIT(DF,false);
			SegSet16(ds,look_seg);
			reg_di = look_ofs;
			if (GETFLAG(ZF)) {
				ecb = RealMake(SegValue(es),reg_si);
				return true;
			}
		}
		e = next;
	}
	return false;
}

/* The bound stack, then the default stacks. DS:DI: LookAheadStruc */
bool ODI::OfferPacket(PhysPt look,RealPt &ecb) {
	const unsigned int board = mem_readw(look+LOOK_BOARD);
	const uint16_t desttype = mem_readw(look+LOOK_DESTTYPE);
	uint8_t pid[6];

	for (unsigned int i=0;i < 6;i++) pid[i] = mem_readb(look+LOOK_PROTID+i);
	for (const ProtocolID &p : pids) {
		const Stack &s = stacks[p.stack];

		if (p.frame != boards[board].frame || !s.registered || !s.bound[board] || memcmp(p.pid,pid,6)) continue;
		if (p.mask[board] & desttype) {
			const uint16_t look_seg = SegValue(ds),look_ofs = reg_di;
			const uint16_t id = (uint16_t)p.stack;

			CALLBACK_RunRealFar(RealSeg(s.receive),RealOff(s.receive));
			SETFLAGBIT(IF,false);
			SETFLAGBIT(DF,false);
			SegSet16(ds,look_seg);
			reg_di = look_ofs;
			if (GETFLAG(ZF)) {
				ecb = RealMake(SegValue(es),reg_si);
				mem_writew(Phys(ecb,ECB_STACK),id);
				return true;
			}
		}
		break;
	}
	return OfferChain(CHAIN_DEFAULT,board,0,look,ecb);
}

/* A stack gives a packet to those after it. ES:SI: its StackChainStruc, DS:DI: LookAheadStruc */
unsigned int ODI::Resubmit(ChainKind kind) {
	const RealPt after = RealMake(SegValue(es),reg_si);
	const PhysPt look = PhysMake(SegValue(ds),reg_di);
	const unsigned int board = mem_readw(look+LOOK_BOARD);
	RealPt ecb = 0;
	bool consumed;

	if (board >= boards.size()) return OUT_OF_RESOURCES;
	{
		const SavedRegs saved;

		consumed = OfferChain(kind,board,after,look,ecb);
		if (!consumed && kind == CHAIN_PRESCAN_RX) consumed = OfferPacket(look,ecb);
	}
	if (!consumed) return OUT_OF_RESOURCES;
	SegSet16(es,RealSeg(ecb));
	reg_si = RealOff(ecb);
	return SUCCESSFUL;
}

/* In the interrupt of the card */
void ODI::Deliver(const Packet &p) {
	const SavedRegs saved;
	const uint16_t old_sp = reg_sp;
	unsigned int look_ahead = phys_readw(Config(p.board)+CFG_LOOKAHEAD);
	RealPt ecb = 0;

	CountLSL(LSL_RX);

	/* The stack writes the offset of the data into the structure. The memory of the driver can be read-only for the
	 * guest, so it is on the stack of the interrupted program. */
	reg_sp = (uint16_t)(reg_sp-LOOK_SIZE);
	const PhysPt look = PhysMake(SegValue(ss),reg_sp);

	if (look_ahead > p.length) look_ahead = p.length;
	for (unsigned int i=0;i < p.header+look_ahead;i++) phys_writeb(PhysMake(seg,(uint16_t)(OFS_LOOKAHEAD+i)),p.frame[i]);

	for (unsigned int i=0;i < LOOK_SIZE;i += 2) mem_writew(look+i,0);
	mem_writed(look+LOOK_HEADER,Ptr(OFS_LOOKAHEAD));
	mem_writed(look+LOOK_DATA,Ptr(OFS_LOOKAHEAD+p.header));
	mem_writew(look+LOOK_LENGTH,(uint16_t)look_ahead);
	for (unsigned int i=0;i < 6;i++) mem_writeb(look+LOOK_PROTID+i,p.pid[i]);
	mem_writew(look+LOOK_BOARD,(uint16_t)p.board);
	mem_writew(look+LOOK_DATASIZE,(uint16_t)p.length);
	for (unsigned int i=0;i < 6;i++) mem_writeb(look+LOOK_ADDRESS+i,p.frame[6u+i]);
	mem_writew(look+LOOK_DESTTYPE,p.desttype);

	SegSet16(ds,SegValue(ss));
	reg_di = reg_sp;
	const bool consumed = OfferChain(CHAIN_PRESCAN_RX,p.board,0,look,ecb) || OfferPacket(look,ecb);
	unsigned int ofs = mem_readw(look+LOOK_OFFSET);

	reg_sp = old_sp;
	if (!consumed) {
		CountLSL(LSL_UNCLAIMED);
		CountMLID(MLID_NO_ECB);
		return;
	}

	if (ofs > p.length) ofs = p.length;
	const unsigned int size = p.length-ofs;
	const unsigned int count = mem_readw(Phys(ecb,ECB_FRAGMENTS));
	const uint8_t *data = p.frame.data()+p.header+ofs;
	unsigned int copied = 0;

	for (unsigned int f=0;f < count && f < MAX_FRAGMENTS && copied < size;f++) {
		const RealPt to = ReadPtr(Phys(ecb,ECB_FRAGMENT+f*6u));
		const unsigned int len = mem_readw(Phys(ecb,ECB_FRAGMENT+f*6u+4u));

		for (unsigned int i=0;i < len && copied < size;i++) mem_writeb(Phys(to,i),data[copied++]);
	}

	/* The length of the smallest packets can include padding, and that of an 802.3 packet can be rounded up. The real
	 * driver does not call it an overflow if only this is missing. */
	const bool overflow = copied+1u < size && size > DOSNET_MIN_FRAME-14u;

	mem_writed(Phys(ecb,ECB_PREV),0);
	mem_writew(Phys(ecb,ECB_DATALEN),(uint16_t)(overflow ? copied : size));
	for (unsigned int i=0;i < 6;i++) mem_writeb(Phys(ecb,ECB_ADDRESS+i),p.frame[6u+i]);
	for (unsigned int i=0;i < 6;i++) mem_writeb(Phys(ecb,ECB_PROTID+i),p.pid[i]);
	mem_writew(Phys(ecb,ECB_DRIVER),p.desttype);
	mem_writew(Phys(ecb,ECB_DRIVER+2),(uint16_t)p.length);
	CountMLID(overflow ? MLID_RX_OVERFLOW : MLID_RX);
	Complete(ecb,overflow ? RX_OVERFLOW : SUCCESSFUL);
}

/* ---- Driver of the card */

unsigned int ODI::ControlFunction(void) {
	const PhysPt addr = PhysMake(SegValue(es),reg_si);

	if (reg_ax >= boards.size()) return BAD_PARAMETER;

	switch (reg_bx) {
		case 0: /* GetMLIDConfiguration */
			WriteLineSpeed();
			SegSet16(es,seg);
			reg_si = (uint16_t)(OFS_CONFIG+reg_ax*CFG_SIZE);
			return SUCCESSFUL;
		case 1: /* GetMLIDStatistics */
			SegSet16(es,seg);
			reg_si = OFS_MLIDSTAT;
			return SUCCESSFUL;
		case 2: /* AddMulticastAddress */
		case 3: { /* DeleteMulticastAddress */
			PhysPt unused = 0;

			if (!(mem_readb(addr) & 1)) return BAD_PARAMETER;
			for (unsigned int i=0;i < MAX_MULTICAST;i++) {
				const PhysPt m = PhysMake(seg,(uint16_t)(OFS_MULTICAST+i*8u));
				const unsigned int uses = phys_readw(m+6);
				unsigned int b;

				if (uses == 0) {
					if (unused == 0) unused = m;
					continue;
				}
				for (b=0;b < 6 && phys_readb(m+b) == mem_readb(addr+b);b++);
				if (b < 6) continue;
				phys_writew(m+6,(uint16_t)(reg_bx == 2 ? uses+1u : uses-1u));
				return SUCCESSFUL;
			}
			if (reg_bx == 3) return ITEM_NOT_PRESENT;
			if (unused == 0) return OUT_OF_RESOURCES;
			for (unsigned int b=0;b < 6;b++) phys_writeb(unused+b,mem_readb(addr+b));
			phys_writew(unused+6,1);
			return SUCCESSFUL;
		}
		case 5: /* MLIDShutdown. The driver stays, MLIDReset is possible after a permanent one, too. */
		case 6: /* MLIDReset */
			shutdown = reg_bx == 5;
			for (unsigned int i=0;i < boards.size();i++) {
				const PhysPt p = Config(i)+CFG_SHARING;

				phys_writew(p,(uint16_t)((phys_readw(p) & ~1u) | (shutdown ? 1u : 0u)));
			}
			if (shutdown) {
				rx_queue.clear();
				while (!tx_queue.empty()) {
					Complete(tx_queue.front().ecb,FAIL);
					tx_queue.pop_front();
				}
				if (!events.empty()) DOSNET_RaiseIRQ();
			}
			return SUCCESSFUL;
		case 9: /* SetLookAheadSize */
			if (reg_cx > MAX_LOOKAHEAD) return BAD_PARAMETER;
			for (unsigned int i=0;i < boards.size();i++) {
				if (phys_readw(Config(i)+CFG_LOOKAHEAD) < reg_cx) phys_writew(Config(i)+CFG_LOOKAHEAD,reg_cx);
			}
			return SUCCESSFUL;
		case 10: /* PromiscuousChange */
			promiscuous = reg_cx != 0;
			return SUCCESSFUL;
		case 12: /* DriverPoll */
			return SUCCESSFUL;
		case 15: /* GetMulticastInfo */
			SegSet16(es,seg);
			reg_si = OFS_MULTICAST;
			reg_di = 0;		/* no functional addresses */
			reg_cx = MAX_MULTICAST;
			return SUCCESSFUL;
		default:
			return BAD_COMMAND;
	}
}

void ODI::ControlCall(void) {
	reg_ax = (uint16_t)ControlFunction();
	SETFLAGBIT(ZF,reg_ax == 0);
	SETFLAGBIT(CF,false);
}

/* ---- General services */

void ODI::AddPool(uint16_t segment,uint16_t paras) {
	Block b;
	size_t i;

	if (paras == 0) return;
	b.seg = segment;
	b.size = paras;
	b.used = false;
	b.bytes = 0;
	for (i=0;i < pool.size() && pool[i].seg < segment;i++);
	pool.insert(pool.begin()+(std::ptrdiff_t)i,b);
}

unsigned int ODI::GeneralFunction(void) {
	const PhysPt p = PhysMake(SegValue(es),reg_si);
	size_t i;

	if (reg_bx <= 2 && pool.empty()) return BAD_COMMAND;

	switch (reg_bx) {
		case 0: { /* AllocateMemory */
			const unsigned int paras = reg_cx == 0 ? 1u : (reg_cx+15u)/16u;

			if (reg_cx > 65516) return BAD_PARAMETER;
			for (i=0;i < pool.size() && (pool[i].used || pool[i].size < paras);i++);
			if (i == pool.size()) return OUT_OF_RESOURCES;

			const uint16_t segment = pool[i].seg,rest = (uint16_t)(pool[i].size-paras);

			pool[i].size = (uint16_t)paras;
			pool[i].used = true;
			pool[i].bytes = reg_cx;
			AddPool((uint16_t)(segment+paras),rest);
			SegSet16(es,segment);
			reg_si = 0;
			return SUCCESSFUL;
		}
		case 1: /* FreeMemory */
		case 2: /* ReallocateMemory */
			for (i=0;i < pool.size() && !(pool[i].used && pool[i].seg == SegValue(es) && reg_si == 0);i++);
			if (i == pool.size()) return BAD_PARAMETER;
			if (reg_bx == 2) {
				if (reg_cx == 0xFFFF) {
					reg_cx = pool[i].bytes;
					return SUCCESSFUL;
				}
				if (reg_cx == 0 || reg_cx > pool[i].bytes) return BAD_PARAMETER;

				const uint16_t paras = (uint16_t)((reg_cx+15u)/16u),rest = (uint16_t)(pool[i].size-paras);

				pool[i].size = paras;
				pool[i].bytes = reg_cx;
				AddPool((uint16_t)(pool[i].seg+paras),rest);
			}
			else {
				pool[i].used = false;
			}
			for (i=0;i+1 < pool.size();) { /* join free blocks */
				if (!pool[i].used && !pool[i+1].used && pool[i].seg+pool[i].size == pool[i+1].seg) {
					pool[i].size = (uint16_t)(pool[i].size+pool[i+1].size);
					pool.erase(pool.begin()+(std::ptrdiff_t)i+1);
				}
				else i++;
			}
			return SUCCESSFUL;
		case 3: { /* MemoryStatistics */
			unsigned int avail = 0,used = 0,largest = 0,blocks = 0;

			for (const Block &b : pool) {
				if (b.used) {
					used += b.size;
					continue;
				}
				avail += b.size;
				blocks++;
				if (largest < b.size) largest = b.size;
			}
			mem_writew(p+0,(uint16_t)avail);
			mem_writew(p+2,(uint16_t)used);
			mem_writew(p+4,(uint16_t)largest);
			mem_writew(p+6,(uint16_t)blocks);
			mem_writew(p+8,0);		/* bytes of overhead */
			mem_writew(p+10,16);		/* smallest allocation */
			return SUCCESSFUL;
		}
		case 4: /* AddMemoryToPool */
			AddPool(SegValue(es),reg_cx);
			return SUCCESSFUL;
		case 5: /* AddGeneralService */
		case 6: { /* RemoveGeneralService */
			const uint16_t command = mem_readw(p+8);
			const PhysPt head = PhysMake(seg,OFS_SERVICES);
			RealPt prev = 0,e;

			for (e=phys_readd(head);e != 0 && mem_readw(Phys(e,8)) != command;e=ReadPtr(Phys(e))) prev = e;
			if (reg_bx == 5) {
				if (e != 0 || command < 10) return DUPLICATE_ENTRY;
				mem_writed(p,phys_readd(head));
				phys_writed(head,RealMake(SegValue(es),reg_si));
				return SUCCESSFUL;
			}
			if (e == 0) return ITEM_NOT_PRESENT;
			if (prev != 0) mem_writed(Phys(prev),mem_readd(Phys(e)));
			else phys_writed(head,mem_readd(Phys(e)));
			SegSet16(es,RealSeg(e));
			reg_si = RealOff(e);
			return SUCCESSFUL;
		}
		case 8: /* reserved */
			return SUCCESSFUL;
		case 9: /* GetServiceChain */
			SegSet16(es,RealSeg(phys_readd(PhysMake(seg,OFS_SERVICES))));
			reg_bx = RealOff(phys_readd(PhysMake(seg,OFS_SERVICES)));
			return SUCCESSFUL;
		default:
			return BAD_COMMAND;
	}
}

void ODI::GeneralCall(void) {
	if (reg_bx == 7) { /* GetNETCFGPath: in the current directory */
		SegSet16(ds,seg);
		reg_dx = OFS_NETCFG;
	}
	else if (reg_bx >= 10) {
		for (RealPt e=phys_readd(PhysMake(seg,OFS_SERVICES));e != 0;e=ReadPtr(Phys(e))) {
			if (mem_readw(Phys(e,8)) != reg_bx) continue;
			phys_writed(PhysMake(seg,OFS_TARGET),mem_readd(Phys(e,4)));
			SETFLAGBIT(CF,true); /* jump there */
			return;
		}
	}
	reg_ax = reg_bx == 7 ? (uint16_t)SUCCESSFUL : (uint16_t)GeneralFunction();
	SETFLAGBIT(ZF,reg_ax == 0);
}

}

bool ODI_IsActive(void) {
	return odi != NULL;
}

void ODI_Receive(const unsigned char *buf,unsigned int len) {
	if (odi) odi->Receive(buf,len);
}

/* dosnet.cpp calls these. True if the interface is there. */
bool ODI_Setup(void) {
	const Section_prop *section = static_cast<Section_prop *>(control->GetSection("ne2000"));
	const std::string list = section->Get_string("odi frame types");
	std::vector<Board> boards;
	size_t i = 0;

	if (odi != NULL || !section->Get_bool("odi")) return odi != NULL;

	while (i < list.size()) {
		static const struct { const char *setting; Board board; } types[] = {
			{ "802.2",       { FRAME_ETHERNET_802_2, "ETHERNET_802.2", 17, 18 } },
			{ "802.3",       { FRAME_ETHERNET_802_3, "ETHERNET_802.3", 14, 14 } },
			{ "ethernet_ii", { FRAME_ETHERNET_II,    "ETHERNET_II",    14, 14 } },
			{ "snap",        { FRAME_ETHERNET_SNAP,  "ETHERNET_SNAP",  22, 22 } }
		};
		const size_t end = list.find_first_of(" ,",i);
		const std::string name = list.substr(i,end == std::string::npos ? end : end-i);
		bool known = name.empty();

		for (const auto &t : types) {
			if (strcasecmp(name.c_str(),t.setting)) continue;
			known = true;
			for (const Board &b : boards) {
				if (b.frame == t.board.frame) known = false;
			}
			if (known) boards.push_back(t.board);
		}
		if (!known) LOG_MSG("Novell ODI: unknown or repeated frame type '%s'",name.c_str());
		if (end == std::string::npos) break;
		i = end+1;
	}
	if (boards.empty()) {
		LOG_MSG("Novell ODI: no frame type");
		return false;
	}

	odi = new ODI(boards,(unsigned int)section->Get_int("odi buffers"),(unsigned int)section->Get_int("odi memory pool"));
	return true;
}

void ODI_ShutDown(void) {
	if (odi != NULL) {
		delete odi;
		odi = NULL;
	}
}

#endif // !defined(OSFREE)
