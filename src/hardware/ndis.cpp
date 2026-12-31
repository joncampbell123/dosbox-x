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


/* Built-in Microsoft NDIS 2.0 interface of the DOSBox-X DOS kernel, on top of the NE2000 emulation: a Protocol Manager
 * (PROTMAN$) with a driver for the card (MAC). They take the place of PROTMAN.DOS and a driver such as NE2000.DOS.
 *
 * A protocol driver such as MSIPX.SYS opens PROTMAN$, gets PROTOCOL.INI as a parsed image, and registers its table of
 * characteristics. When a program asks for it (NETBIND), the Protocol Manager tells each protocol which card driver to
 * bind to. From then on protocol and card driver call each other directly.
 *
 * All calls use the Pascal calling convention: the parameters are on the stack, the last one is the data segment of the
 * called module, the called routine removes them, and the result is in AX.
 *
 * "3Com/Microsoft LAN Manager Network Driver Interface Specification". The details are as in PROTMAN.DOS 2.1 and
 * NE2000.DOS of Windows for Workgroups 3.1. */

#include "config.h"

#if !defined(OSFREE)

#include <algorithm>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "dosbox.h"
#include "callback.h"
#include "control.h"
#include "cpu.h"
#include "dos_inc.h"
#include "logging.h"
#include "mem.h"
#include "pic.h"
#include "programs.h"
#include "regs.h"
#include "setup.h"
#include "dosnet.h"

void VFILE_Remove(const char *name,const char *dir = "");

namespace {

enum {
	SUCCESS = 0x00,
	FRAME_NOT_RECOGNIZED = 0x03,
	FORWARD_FRAME = 0x05,
	OUT_OF_RESOURCE = 0x06,
	INVALID_PARAMETER = 0x07,
	INVALID_FUNCTION = 0x08,
	NOT_SUPPORTED = 0x09,
	BUFFER_TOO_SMALL = 0x0D,
	ALREADY_STARTED = 0x20,
	INCOMPLETE_BINDING = 0x21,
	NO_BINDING = 0x29,
	ALREADY_REGISTERED = 0x2C,
	INFO_NOT_FOUND = 0x2F,
	GENERAL_FAILURE = 0xFF
};

const unsigned int	NAME_SIZE = 16;
const unsigned int	MAX_MODULES = 16;
const unsigned int	MAX_MULTICAST = 16;
const unsigned int	MAX_IMMEDIATE = 64;
const unsigned int	MAX_BLOCKS = 8;
const unsigned int	MIN_LOOKAHEAD = 64;
const unsigned int	MAX_LOOKAHEAD = 256;
const unsigned int	TX_QUEUE = 16;
const unsigned int	RX_QUEUE = 32;
const unsigned int	IMAGE_SIZE = 4096;

/* common characteristics table */
enum {
	CCT_FUNCTION = 0x08,
	CCT_NAME = 0x0C,
	CCT_LEVEL = 0x1C,
	CCT_LOWER_LEVEL = 0x1E,
	CCT_ID = 0x20,
	CCT_DS = 0x22,
	CCT_SYSTEM = 0x24,
	CCT_SPECIFIC = 0x28,
	CCT_STATUS = 0x2C,
	CCT_UPPER = 0x30,
	CCT_LOWER = 0x34,
	CCT_SIZE = 0x40
};
const unsigned int	LEVEL_MAC = 1;
const unsigned int	BINDS_LOWER = 2;

/* lower dispatch table of a protocol */
enum {
	PROT_FLAGS = 0x04,
	PROT_LOOKAHEAD = 0x10,
	PROT_COMPLETE = 0x14,
	PROT_STATUS = 0x1C
};

/* system requests */
enum { SYS_INITIATE_BIND = 1, SYS_BIND, SYS_INITIATE_PREBIND, SYS_INITIATE_UNBIND, SYS_UNBIND };

/* status indications */
enum { STATUS_START_RESET = 3, STATUS_INTERRUPT, STATUS_END_RESET };

/* packet filter */
enum { FILTER_DIRECTED = 1, FILTER_BROADCAST = 2, FILTER_ALL = 4 };

/* status table of the card driver */
enum {
	STAT_FLAGS = 0x06,
	STAT_FILTER = 0x0A,
	STAT_CLEARED = 0x10,
	STAT_RX = 0x14,			/* the counters start here */
	STAT_RX_BYTES = 0x1C,
	STAT_RX_NO_BUFFER = 0x20,
	STAT_RX_MULTICAST = 0x24,
	STAT_RX_BROADCAST = 0x28,
	STAT_RX_MULTICAST_BYTES = 0x38,
	STAT_RX_BROADCAST_BYTES = 0x3C,
	STAT_TX = 0x44,
	STAT_TX_BYTES = 0x48,
	STAT_TX_MULTICAST = 0x4C,
	STAT_TX_BROADCAST = 0x50,
	STAT_TX_BROADCAST_BYTES = 0x54,
	STAT_TX_MULTICAST_BYTES = 0x58,
	STAT_TX_HARDWARE = 0x60,
	STAT_SIZE = 0x64
};
const uint32_t		FLAGS_OPERATIONAL = 7,FLAG_BOUND = 8,FLAG_OPEN = 0x10;

/* service-specific characteristics of the card driver */
enum {
	CHAR_CURRENT_ADDRESS = 0x24,
	CHAR_LINKSPEED = 0x3C,
	CHAR_SIZE = 0x60
};

/* entry points of the card driver, in the order of its upper dispatch table, and the bytes of parameters */
enum { MAC_REQUEST, MAC_TRANSMIT, MAC_TRANSFER, MAC_RELEASE, MAC_ON, MAC_OFF, MAC_SYSTEM, MAC_ENTRIES };
const uint8_t		mac_params[MAC_ENTRIES] = { 14, 10, 12, 4, 2, 2, 14 };

/* offsets in the segment of the drivers */
const unsigned int	OFS_HEADER = 0x00;		/* device driver header */
const unsigned int	OFS_INDICATE = 0x12;		/* a protocol clears this byte to leave indications disabled */
const unsigned int	OFS_STRATEGY = 0x14;
const unsigned int	OFS_INTERRUPT = 0x20;
const unsigned int	OFS_ENTRY = 0x4C;		/* requests without the device */
const unsigned int	OFS_MAC = 0x7C;
const unsigned int	MAC_ENTRY_SIZE = 0x0B;
const unsigned int	OFS_CCT = 0xD0;
const unsigned int	OFS_CHARACTERISTICS = OFS_CCT+CCT_SIZE;
const unsigned int	OFS_STATUS = OFS_CHARACTERISTICS+CHAR_SIZE;
const unsigned int	OFS_DISPATCH = OFS_STATUS+STAT_SIZE;
const unsigned int	OFS_MULTICAST = OFS_DISPATCH+0x1C;
const unsigned int	OFS_NONAME = OFS_MULTICAST+4u+MAX_MULTICAST*16u;
const unsigned int	OFS_LOOKAHEAD = OFS_NONAME+4u;
const unsigned int	OFS_BLOCK = OFS_LOOKAHEAD+MAX_LOOKAHEAD; /* for the NETBIND command: routine, request block, two names */
const unsigned int	BLOCK_REQUEST = 0x10;
const unsigned int	BLOCK_NAMES = 0x20;
const unsigned int	OFS_IMAGE = OFS_BLOCK+BLOCK_NAMES+2u*NAME_SIZE;
const unsigned int	DRIVER_SIZE = OFS_IMAGE+IMAGE_SIZE;

PhysPt Phys(RealPt p,unsigned int ofs = 0) {
	return PhysMake(RealSeg(p),(uint16_t)(RealOff(p)+ofs));
}

RealPt ReadPtr(PhysPt p) {
	return (RealPt)mem_readd(p);
}

std::string Upper(std::string s) {
	for (char &c : s) c = (char)toupper((unsigned char)c);
	return s;
}

/* Names are in 16 byte fields, in upper case */
std::string ReadName(PhysPt p) {
	std::string s;

	for (unsigned int i=0;i < NAME_SIZE;i++) {
		const char c = (char)mem_readb(p+i);

		if (c == 0) break;
		s += c;
	}
	return Upper(s);
}

void WriteName(PhysPt p,const std::string &s) {
	for (unsigned int i=0;i < NAME_SIZE;i++) mem_writeb(p+i,(uint8_t)(i < s.size() && i < NAME_SIZE-1u ? s[i] : 0));
}

struct Module {
	RealPt				cct;
	std::string			name;
	std::vector<std::string>	bindings;
	bool				bound;
};

/* A call of the Protocol Manager to a protocol */
struct Step {
	RealPt		protocol;		/* tables */
	RealPt		lower;
	bool		last;
};

/* A request to the Protocol Manager. A protocol can make another one while it is bound. */
struct Request {
	RealPt			block;
	bool			device;		/* through the device driver */
	uint16_t		opcode;
	uint16_t		status;
	std::deque<Step>	steps;		/* what is left to do */
	Step			current;
};

struct Protocol {				/* bound to the card driver */
	RealPt		cct;
	uint16_t	filter;
	bool		complete;		/* has to get an IndicationComplete */
	bool		interrupt;		/* has asked for a status indication */
};

struct Upcall {					/* call to a protocol that has not returned */
	enum Kind { LOOKAHEAD, COMPLETE, STATUS } kind;
	RealPt		protocol;
};

class NDIS : public DOSNET_IRQClient {
public:
	NDIS(const std::string &inipath);
	~NDIS();

	void Receive(const uint8_t *buf,unsigned int len);

	void RequestStrategy(void) { device_request = RealMake(SegValue(es),reg_bx); }
	void RequestStart(void);
	void RequestNext(void);
	void RequestReturn(void);
	void MACCall(void);
	void TransmitEvent(void);

	unsigned int Bind(std::string &upper,std::string &lower);

	bool IRQCall(RealPt &routine) override;
	void IRQReturn(void) override;

private:
	uint16_t			seg;
	uint16_t			return_ofs[2];	/* where the protocols return to: device, direct entry point */
	std::string			inipath;
	CALLBACK_HandlerObject		cb_strategy,cb_start,cb_next,cb_return,cb_mac;

	/* Protocol Manager */
	RealPt				device_request = 0;
	std::vector<Request>		requests;
	std::vector<Module>		modules;
	RealPt				image = 0;	/* given by a program, or 0 */

	/* card driver */
	uint8_t				mac[6];
	std::vector<Protocol>		protocols;
	std::vector<Upcall>		upcalls;
	bool				open = true;
	unsigned int			lookahead = MIN_LOOKAHEAD;
	unsigned int			indications_off = 0;
	std::deque<std::vector<uint8_t>> rx_queue;
	std::vector<uint8_t>		frame;		/* the one that the protocols see now */
	size_t				frame_next = 0;	/* protocol to ask next */
	std::deque<unsigned int>	statuses;	/* status indications for all protocols */
	std::vector<RealPt>		status_to;	/* who gets the current one */
	std::deque<std::vector<uint8_t>> tx_queue;
	double				tx_busy_until = 0;
	bool				tx_event = false;

	RealPt Ptr(unsigned int ofs) const { return RealMake(seg,(uint16_t)ofs); }
	PhysPt Mem(unsigned int ofs) const { return PhysMake(seg,(uint16_t)ofs); }
	void Count(unsigned int counter,unsigned int value = 1) { phys_writed(Mem(OFS_STATUS+counter),phys_readd(Mem(OFS_STATUS+counter))+value); }
	void PushPtr(RealPt p) const { CPU_Push16(RealSeg(p)); CPU_Push16(RealOff(p)); }
	uint16_t Param(unsigned int ofs) const { return mem_readw(PhysMake(SegValue(ss),(uint16_t)(reg_sp+4u+ofs))); }
	RealPt ParamPtr(unsigned int ofs) const { return RealMake(Param(ofs+2u),Param(ofs)); }

	unsigned int ReadIni(void);
	Module *FindModule(const std::string &name);
	unsigned int Register(PhysPt block);
	unsigned int PrepareBind(Request &r);
	unsigned int PrepareUnbind(Request &r);
	unsigned int StartRequest(Request &r);
	void SetFailing(const Request &r,const std::string &upper,const std::string &lower) const;

	std::vector<Protocol>::iterator FindProtocol(RealPt cct);
	void RemoveProtocol(RealPt cct);
	void UpdateStatus(void);
	bool Wants(const Protocol &p,const std::vector<uint8_t> &f) const;
	bool Pending(void) const;
	void Kick(void) { if (Pending()) DOSNET_RaiseIRQ(); }
	unsigned int GeneralRequest(void);
	unsigned int Transmit(void);
	unsigned int Transfer(void);
	unsigned int System(void);
	void PumpTransmit(void);
};

NDIS *ndis = NULL;

Bitu NDIS_Strategy(void)	{ if (ndis) ndis->RequestStrategy(); return CBRET_NONE; }
Bitu NDIS_Start(void)		{ if (ndis) ndis->RequestStart(); return CBRET_NONE; }
Bitu NDIS_Next(void)		{ if (ndis) ndis->RequestNext(); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu NDIS_Return(void)		{ if (ndis) ndis->RequestReturn(); return CBRET_NONE; }
Bitu NDIS_MAC(void)		{ if (ndis) ndis->MACCall(); return CBRET_NONE; }
void NDIS_TransmitEvent(Bitu)	{ if (ndis) ndis->TransmitEvent(); }

NDIS::NDIS(const std::string &_inipath) : inipath(_inipath) {
	NE2K_GetHardwareAddress(mac);

	cb_strategy.Allocate(NDIS_Strategy,"NDIS PROTMAN$ strategy");
	cb_start.Allocate(NDIS_Start,"NDIS Protocol Manager request");
	cb_next.Allocate(NDIS_Next,"NDIS Protocol Manager next call");
	cb_return.Allocate(NDIS_Return,"NDIS Protocol Manager return");
	cb_mac.Allocate(NDIS_MAC,"NDIS card driver");

	seg = DOS_GetMemory((uint16_t)((DRIVER_SIZE+15u)/16u),"NDIS");

	PhysPt p;
	const auto emit = [&p](std::initializer_list<unsigned int> bytes) {
		for (const unsigned int b : bytes) phys_writeb(p++,(uint8_t)b);
	};
	const auto emit_callback = [&p](unsigned int cb) {
		p += (PhysPt)CALLBACK_WriteInstr(p,cb);	/* 4 bytes, or 5 with the INT3 that the KVM core needs */
	};
	const auto put_name = [this](unsigned int ofs,const char *s) {
		for (unsigned int i=0;s[i] != 0;i++) phys_writeb(Mem(ofs+i),(uint8_t)s[i]);
	};

	for (unsigned int i=0;i < DRIVER_SIZE;i++) phys_writeb(Mem(i),0);

	p = Mem(OFS_STRATEGY); emit_callback(cb_strategy.Get_callback()); emit({0xCB}); /* RETF */

	/* The same for the interrupt routine of the device and for the direct entry point */
	for (unsigned int direct=0;direct < 2;direct++) {
		p = Mem(direct ? OFS_ENTRY : OFS_INTERRUPT);
		emit({0x50,0x53,0x51,0x52,0x56,0x57,0x55,0x1E,0x06}); /* PUSH AX BX CX DX SI DI BP DS ES */
		emit({0xB8,direct,0x00});			/* MOV AX,direct */
		emit_callback(cb_start.Get_callback());
		const PhysPt loop = p;
		emit({0xFC});					/* CLD */
		emit_callback(cb_next.Get_callback());		/* ZF=1: done. Else pushes the call. */
		emit({0x74,3u + (unsigned int)CALLBACK_InstrLength()}); /* JZ done */
		emit({0xCB});					/* RETF: call the protocol */
		return_ofs[direct] = (uint16_t)(p-Mem(0));
		emit_callback(cb_return.Get_callback());
		emit({0xEB,(unsigned int)(loop-(p+2u)) & 0xFFu}); /* JMP loop */
		/* done: */
		emit({0x07,0x1F,0x5D,0x5F,0x5E,0x5A,0x59,0x5B,0x58}); /* POP ES DS BP DI SI DX CX BX AX */
		if (direct) emit({0xCA,0x06,0x00});		/* RETF 6 */
		else emit({0xCB});				/* RETF */
		if (p > Mem(direct ? OFS_MAC : OFS_ENTRY)) E_Exit("NDIS: code too large");
	}
	for (unsigned int i=0;i < MAC_ENTRIES;i++) {
		p = Mem(OFS_MAC+i*MAC_ENTRY_SIZE);
		emit({0xB8,i,0x00});				/* MOV AX,entry */
		emit_callback(cb_mac.Get_callback());
		emit({0xCA,mac_params[i],0x00});		/* RETF params */
	}

	p = Mem(OFS_BLOCK);
	emit({0x0E,0x68,(OFS_BLOCK+BLOCK_REQUEST) & 0xFFu,(OFS_BLOCK+BLOCK_REQUEST) >> 8u}); /* PUSH CS, PUSH block */
	emit({0x0E,0x0E,0xE8});					/* PUSH CS, PUSH CS, CALL entry */
	const unsigned int to_entry = OFS_ENTRY-(OFS_BLOCK+9u);
	emit({to_entry & 0xFFu,(to_entry >> 8u) & 0xFFu,0xCB});	/* RETF */

	/* Card driver. It gets the name of its section in PROTOCOL.INI when a protocol is bound to it. */
	p = Mem(OFS_CCT);
	phys_writew(p+0x00,CCT_SIZE);
	phys_writeb(p+0x02,2);					/* NDIS 2.0 */
	phys_writeb(p+0x06,1);					/* version of the driver */
	phys_writed(p+CCT_FUNCTION,1);				/* binds at the upper boundary */
	put_name(OFS_CCT+CCT_NAME,"MS$NE2CLONE");		/* as in the configuration file of Windows for Workgroups */
	phys_writeb(p+CCT_LEVEL,LEVEL_MAC);
	phys_writeb(p+CCT_LEVEL+1u,1);
	phys_writew(p+CCT_ID,1);
	phys_writew(p+CCT_DS,seg);
	phys_writed(p+CCT_SYSTEM,Ptr(OFS_MAC+MAC_SYSTEM*MAC_ENTRY_SIZE));
	phys_writed(p+CCT_SPECIFIC,Ptr(OFS_CHARACTERISTICS));
	phys_writed(p+CCT_STATUS,Ptr(OFS_STATUS));
	phys_writed(p+CCT_UPPER,Ptr(OFS_DISPATCH));

	p = Mem(OFS_CHARACTERISTICS);
	phys_writew(p+0x00,CHAR_SIZE);
	put_name(OFS_CHARACTERISTICS+0x02,"DIX+802.3");
	phys_writew(p+0x12,6);
	for (unsigned int i=0;i < 6;i++) {
		phys_writeb(p+0x14+i,mac[i]);
		phys_writeb(p+CHAR_CURRENT_ADDRESS+i,mac[i]);
	}
	phys_writed(p+0x38,Ptr(OFS_MULTICAST));
	/* broadcast, multicast, promiscuous, station address, statistics always current, reset, open and close, interrupt
	 * request, several TransferData for a frame */
	phys_writed(p+0x40,0x9C3B);
	phys_writew(p+0x44,DOSNET_MAX_FRAME);
	phys_writed(p+0x46,TX_QUEUE*DOSNET_MAX_FRAME);
	phys_writew(p+0x4A,DOSNET_MAX_FRAME);
	phys_writed(p+0x4C,RX_QUEUE*DOSNET_MAX_FRAME);
	phys_writew(p+0x50,DOSNET_MAX_FRAME);
	for (unsigned int i=0;i < 3;i++) phys_writeb(p+0x52+i,mac[i]);
	phys_writed(p+0x56,Ptr(OFS_NONAME));
	phys_writew(p+0x5A,(uint16_t)NE2K_GetIRQ());
	phys_writew(p+0x5C,TX_QUEUE);
	phys_writew(p+0x5E,MAX_BLOCKS);

	p = Mem(OFS_STATUS);
	phys_writew(p+0x00,STAT_SIZE);
	phys_writed(p+0x02,0xFFFFFFFFu);			/* diagnostics have not run */
	phys_writed(p+STAT_CLEARED,0xFFFFFFFFu);
	UpdateStatus();

	phys_writed(Mem(OFS_DISPATCH),Ptr(OFS_CCT));
	for (unsigned int i=0;i < MAC_SYSTEM;i++) phys_writed(Mem(OFS_DISPATCH+4u+i*4u),Ptr(OFS_MAC+i*MAC_ENTRY_SIZE));

	phys_writew(Mem(OFS_MULTICAST),MAX_MULTICAST);

	Module m;
	m.cct = Ptr(OFS_CCT);
	m.bound = true;
	modules.push_back(m);

	/* The device is the first one after NUL, as if CONFIG.SYS had loaded it */
	phys_writed(Mem(OFS_HEADER),dos_infoblock.GetDeviceChain());
	phys_writew(Mem(OFS_HEADER+4u),DeviceAttributeFlags::CharacterDevice | DeviceAttributeFlags::SupportsIoctl);
	phys_writew(Mem(OFS_HEADER+6u),OFS_STRATEGY);
	phys_writew(Mem(OFS_HEADER+8u),OFS_INTERRUPT);
	put_name(OFS_HEADER+10u,"PROTMAN$");
	dos_infoblock.SetDeviceChainStart(Ptr(OFS_HEADER));

	LOG_MSG("NDIS Protocol Manager and NE2000 driver installed, configuration file %s",inipath.c_str());
}

NDIS::~NDIS() {
	DOSNET_UnhookIRQ(this);
	PIC_RemoveEvents(NDIS_TransmitEvent);
}

/* ---- PROTOCOL.INI */

/* Parse it into the image: a list of sections, each with a list of keywords, each with parameters */
unsigned int NDIS::ReadIni(void) {
	const char * const file = inipath.c_str();
	std::vector<uint8_t> out;
	std::string text,line;
	uint16_t handle;
	unsigned int number = 0;
	size_t section = 0,keyword = 0;			/* offset+1 of the last one, or 0 */
	bool in_section = false;

	const auto put = [&out](unsigned int value,unsigned int bytes) {
		for (unsigned int i=0;i < bytes;i++) out.push_back((uint8_t)(value >> (i*8u)));
	};
	const auto put_name = [&out](const std::string &s) {
		for (unsigned int i=0;i < NAME_SIZE;i++) out.push_back((uint8_t)(i < s.size() && i < NAME_SIZE-1u ? s[i] : 0));
	};
	const auto pointer = [this](size_t entry) -> uint32_t {
		return entry == 0 ? 0u : (uint32_t)Ptr(OFS_IMAGE+(unsigned int)entry-1u);
	};
	/* a new entry, linked with the last one of its kind */
	const auto link = [&out,&put,&pointer](size_t &last) {
		const size_t entry = out.size()+1u;

		if (last != 0) {
			const uint32_t to = pointer(entry);
			for (unsigned int i=0;i < 4;i++) out[last-1u+i] = (uint8_t)(to >> (i*8u));
		}
		put(0,4);
		put(pointer(last),4);
		last = entry;
	};
	const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\f' || c == '\r'; };

	if (!DOS_OpenFile(file,OPEN_READ,&handle)) {
		LOG_MSG("NDIS: cannot open %s",file);
		return INFO_NOT_FOUND;
	}
	while (true) {
		uint8_t buf[512];
		uint16_t size = sizeof(buf);

		if (!DOS_ReadFile(handle,buf,&size) || size == 0) break;
		text.append((const char *)buf,size);
		if (text.size() > 65536) break;
	}
	DOS_CloseFile(handle);
	text = text.substr(0,text.find('\x1A'));

	for (size_t pos=0;pos < text.size();) {
		const size_t end = text.find('\n',pos);
		line = text.substr(pos,end == std::string::npos ? end : end-pos);
		pos = end == std::string::npos ? text.size() : end+1u;
		number++;

		size_t i = 0;
		while (i < line.size() && space(line[i])) i++;
		if (i == line.size() || line[i] == ';') continue;

		if (line[i] == '[') {
			const size_t close = line.find(']',i);

			if (close == std::string::npos) {
				LOG_MSG("NDIS: %s line %u: ']' is missing",file,number);
				return GENERAL_FAILURE;
			}
			link(section);
			put_name(Upper(line.substr(i+1u,close-i-1u)));
			keyword = 0;
			in_section = true;
			continue;
		}
		if (!in_section) {
			LOG_MSG("NDIS: %s line %u is not in a section",file,number);
			return GENERAL_FAILURE;
		}

		size_t start = i;
		while (i < line.size() && !space(line[i]) && line[i] != '=' && line[i] != ';') i++;
		link(keyword);
		put_name(Upper(line.substr(start,i-start)));

		const size_t count_at = out.size();
		unsigned int count = 0;
		put(0,2);
		while (i < line.size() && space(line[i])) i++;
		if (i < line.size() && line[i] == '=') {
			for (i++;;) {
				while (i < line.size() && (space(line[i]) || line[i] == ',')) i++;
				if (i >= line.size() || line[i] == ';') break;

				std::string value;
				bool quoted = line[i] == '"';
				if (quoted) {
					const size_t close = line.find('"',i+1u);

					if (close == std::string::npos) {
						LOG_MSG("NDIS: %s line %u: the string has no end",file,number);
						return GENERAL_FAILURE;
					}
					value = line.substr(i+1u,close-i-1u);
					i = close+1u;
				}
				else {
					start = i;
					while (i < line.size() && !space(line[i]) && line[i] != ',' && line[i] != ';') i++;
					value = line.substr(start,i-start);
				}

				const size_t digits = value.size() > 0 && (value[0] == '+' || value[0] == '-') ? 1u : 0u;
				if (!quoted && value.size() > digits && isdigit((unsigned char)value[digits])) {
					const bool hex = value.size() > digits+2u && value[digits] == '0' && toupper((unsigned char)value[digits+1u]) == 'X';
					char *rest = NULL;
					const unsigned long long n = strtoull(value.c_str()+digits+(hex ? 2u : 0u),&rest,hex ? 16 : 10);

					if (*rest != 0 || n > 0xFFFFFFFFull) {
						LOG_MSG("NDIS: %s line %u: '%s' is not a number, use quotation marks for a string",file,number,value.c_str());
						return GENERAL_FAILURE;
					}
					put(0,2);
					put(4,2);
					put(value[0] == '-' ? 0u-(uint32_t)n : (uint32_t)n,4);
				}
				else {
					put(1,2);
					put((unsigned int)value.size()+1u,2);
					for (const char c : value) out.push_back((uint8_t)c);
					out.push_back(0);
				}
				count++;
			}
		}
		out[count_at] = (uint8_t)count;
		out[count_at+1u] = (uint8_t)(count >> 8u);
	}

	if (section == 0) {
		LOG_MSG("NDIS: %s has no section",file);
		return INFO_NOT_FOUND;
	}
	out.resize(out.size()+0x1Au,0);				/* if the last section is empty */
	if (out.size() > IMAGE_SIZE) {
		LOG_MSG("NDIS: %s is too large",file);
		return GENERAL_FAILURE;
	}
	for (size_t i=0;i < out.size();i++) phys_writeb(Mem(OFS_IMAGE+(unsigned int)i),out[i]);
	return SUCCESS;
}

/* ---- Protocol Manager */

Module *NDIS::FindModule(const std::string &name) {
	for (Module &m : modules) {
		if (!m.name.empty() && m.name == name) return &m;
	}
	return NULL;
}

unsigned int NDIS::Register(PhysPt block) {
	const RealPt cct = ReadPtr(block+4),list = ReadPtr(block+8);
	Module m;

	if (cct == 0) return INVALID_PARAMETER;
	m.cct = cct;
	m.name = ReadName(Phys(cct,CCT_NAME));
	m.bound = false;
	if (FindModule(m.name) != NULL) return ALREADY_REGISTERED;
	if (modules.size() >= MAX_MODULES) return GENERAL_FAILURE;
	if (list != 0) {
		const unsigned int count = mem_readw(Phys(list));

		for (unsigned int i=0;i < count && i < MAX_MODULES;i++) m.bindings.push_back(ReadName(Phys(list,2u+i*NAME_SIZE)));
	}

	/* the lowest free number */
	uint16_t id = 1;
	for (size_t i=0;i < modules.size();) {
		if (mem_readw(Phys(modules[i].cct,CCT_ID)) == id) {
			id++;
			i = 0;
		}
		else i++;
	}
	mem_writew(Phys(cct,CCT_ID),id);
	modules.push_back(m);
	LOG(LOG_MISC,LOG_DEBUG)("NDIS: module %s registered",m.name.c_str());
	return SUCCESS;
}

void NDIS::SetFailing(const Request &r,const std::string &upper,const std::string &lower) const {
	const RealPt p = ReadPtr(Phys(r.block,4));

	if (p == 0) return;
	WriteName(Phys(p),upper);
	WriteName(Phys(p,NAME_SIZE),lower);
}

/* Find out what to bind, from the lowest level to the highest one. Modules that have been bound before stay so. */
unsigned int NDIS::PrepareBind(Request &r) {
	std::vector<Module *> order;

	for (Module &m : modules) {
		if (!m.bound) order.push_back(&m);
	}
	if (order.empty()) return protocols.empty() ? NO_BINDING : ALREADY_STARTED;
	std::stable_sort(order.begin(),order.end(),[](const Module *a,const Module *b) {
		return mem_readb(Phys(a->cct,CCT_LEVEL)) < mem_readb(Phys(b->cct,CCT_LEVEL));
	});

	for (Module *m : order) {
		std::vector<RealPt> lower;

		if (mem_readb(Phys(m->cct,CCT_LEVEL)) == LEVEL_MAC) { /* driver of another card */
			m->bound = true;
			continue;
		}
		for (const std::string &name : m->bindings) {
			Module *l = FindModule(name);

			/* the built-in card driver is the first one that nobody else has registered */
			if (l == NULL && modules[0].name.empty()) {
				l = &modules[0];
				l->name = name;
				WriteName(Phys(l->cct,CCT_NAME),name);
			}
			if (l == NULL) {
				LOG_MSG("NDIS: %s wants to bind to %s, which does not exist",m->name.c_str(),name.c_str());
				SetFailing(r,m->name,name);
				r.steps.clear();
				return INCOMPLETE_BINDING;
			}
			lower.push_back(l->cct);
		}
		if (m->bindings.empty() && (mem_readd(Phys(m->cct,CCT_FUNCTION)) & BINDS_LOWER) &&
			mem_readb(Phys(m->cct,CCT_LOWER_LEVEL)) == LEVEL_MAC)
			lower.push_back(modules[0].cct); /* without a list there is only one card */
		if (lower.empty()) lower.push_back(0);
		for (size_t i=0;i < lower.size();i++) r.steps.push_back({m->cct,lower[i],i+1u == lower.size()});
	}
	return r.steps.empty() ? (unsigned int)NO_BINDING : (unsigned int)SUCCESS;
}

unsigned int NDIS::PrepareUnbind(Request &r) {
	const RealPt name = ReadPtr(Phys(r.block,8));
	const std::string which = name != 0 ? ReadName(Phys(name)) : std::string();

	for (size_t i=modules.size();i-- > 1;) {		/* the highest level first */
		const Module &m = modules[i];

		if (!m.bound || (name != 0 && m.name != which)) continue;
		r.steps.push_back({m.cct,0,true});
	}
	return r.steps.empty() ? (unsigned int)INVALID_FUNCTION : (unsigned int)SUCCESS;
}

/* What can be done at once. The others leave steps to do. */
unsigned int NDIS::StartRequest(Request &r) {
	const PhysPt block = Phys(r.block);

	switch (r.opcode) {
		case 1: { /* GetProtocolManagerInfo */
			unsigned int result = SUCCESS;
			RealPt p = image;

			if (p == 0) {
				result = ReadIni();
				if (result == SUCCESS) p = Ptr(OFS_IMAGE);
			}
			mem_writed(block+4,p);
			mem_writew(block+12,0x0102);	/* 2.01 */
			return result;
		}
		case 2: /* RegisterModule */
			return Register(block);
		case 3: /* BindAndStart */
			SetFailing(r,"","");
			return PrepareBind(r);
		case 4: /* GetProtocolManagerLinkage */
			mem_writed(block+4,Ptr(OFS_ENTRY));
			mem_writed(block+8,0);
			mem_writew(block+12,seg);
			return SUCCESS;
		case 5: { /* GetProtocolIniPath */
			const RealPt to = ReadPtr(block+4);

			if (to == 0) return INVALID_PARAMETER;
			if (mem_readw(block+12) < inipath.size()+1u) return BUFFER_TOO_SMALL;
			for (unsigned int i=0;i <= inipath.size();i++) mem_writeb(Phys(to,i),(uint8_t)inipath.c_str()[i]);
			return SUCCESS;
		}
		case 6: /* RegisterProtocolManagerInfo */
			image = ReadPtr(block+4);
			return SUCCESS;
		case 8: /* UnbindAndStop */
			SetFailing(r,"","");
			return PrepareUnbind(r);
		case 10: { /* RegisterStatus */
			const RealPt name = ReadPtr(block+8);

			if (name == 0) return INVALID_PARAMETER;
			return FindModule(ReadName(Phys(name))) != NULL ? (unsigned int)ALREADY_REGISTERED : (unsigned int)SUCCESS;
		}
		default: /* 7, InitAndRegister, is for OS/2. 9, BindStatus, is optional. */
			return INVALID_FUNCTION;
	}
}

/* AX: 0 for the interrupt routine of the device, 1 for the direct entry point */
void NDIS::RequestStart(void) {
	Request r;

	r.device = reg_ax == 0;
	r.block = 0;
	r.opcode = 0;
	r.status = SUCCESS;
	if (r.device) {
		const PhysPt req = Phys(device_request);
		uint16_t status = 0x0100;	/* done */

		switch (mem_readb(req+2)) {
			case DEVFUNC_IOCTL_READ:
				if (mem_readw(req+18) >= 14) r.block = ReadPtr(req+14);
				else status = 0x8105;	/* bad request structure length */
				break;
			case 0x0D: /* open and close */
			case 0x0E:
				break;
			default:
				status = 0x8103;	/* unknown command */
				break;
		}
		mem_writew(req+3,status);
	}
	else {
		/* the registers on the stack, the return address and the data segment are above */
		const PhysPt p = PhysMake(SegValue(ss),(uint16_t)(reg_sp+9u*2u+4u+2u));

		r.block = ReadPtr(p);
	}
	if (r.block != 0) {
		r.opcode = mem_readw(Phys(r.block));
		r.status = (uint16_t)StartRequest(r);
	}
	requests.push_back(r);
}

void NDIS::RequestNext(void) {
	SETFLAGBIT(ZF,true);
	if (requests.empty()) return;

	Request &r = requests.back();

	if (!r.steps.empty()) {
		const Step s = r.steps.front();
		const uint16_t ds = mem_readw(Phys(s.protocol,CCT_DS));
		const RealPt routine = ReadPtr(Phys(s.protocol,CCT_SYSTEM));

		r.steps.pop_front();
		r.current = s;
		PushPtr(0);
		PushPtr(r.opcode == 3 ? s.lower : (protocols.empty() ? 0 : Ptr(OFS_CCT)));
		CPU_Push16(s.last ? 1 : 0);
		CPU_Push16(r.opcode == 3 ? SYS_INITIATE_BIND : SYS_INITIATE_UNBIND);
		CPU_Push16(ds);
		PushPtr(Ptr(return_ofs[r.device ? 0 : 1]));
		PushPtr(routine);
		SETFLAGBIT(ZF,false);
		return;
	}

	if (r.block != 0) mem_writew(Phys(r.block,2),r.status);
	/* the result of the direct entry point is in AX, too: change it on the stack */
	if (!r.device) mem_writew(PhysMake(SegValue(ss),(uint16_t)(reg_sp+8u*2u)),r.status);
	requests.pop_back();
}

void NDIS::RequestReturn(void) {
	if (requests.empty()) return;

	Request &r = requests.back();
	const auto m = std::find_if(modules.begin(),modules.end(),[&r](const Module &o) { return o.cct == r.current.protocol; });

	if (m == modules.end()) return;
	if (r.opcode == 3) {
		if (reg_ax != SUCCESS) {
			std::string lower;

			if (r.current.lower != 0) lower = ReadName(Phys(r.current.lower,CCT_NAME));
			LOG_MSG("NDIS: %s cannot bind to %s, error %02Xh",m->name.c_str(),lower.c_str(),reg_ax);
			r.status = reg_ax;
			SetFailing(r,m->name,lower);
			r.steps.clear();
		}
		else if (r.current.last) {
			m->bound = true;
			LOG(LOG_MISC,LOG_DEBUG)("NDIS: module %s bound",m->name.c_str());
		}
	}
	else {
		if (reg_ax != SUCCESS) {
			r.status = reg_ax;
			SetFailing(r,m->name,"");
			r.steps.clear();
			return;
		}
		RemoveProtocol(m->cct); /* it should have asked for that itself */
		modules.erase(m);
	}
}

/* For the NETBIND command, with the names of the two modules that failed to bind */
unsigned int NDIS::Bind(std::string &upper,std::string &lower) {
	const PhysPt block = Mem(OFS_BLOCK+BLOCK_REQUEST);

	for (unsigned int i=0;i < 14;i++) mem_writeb(block+i,0);
	mem_writew(block,3);
	mem_writed(block+4,Ptr(OFS_BLOCK+BLOCK_NAMES));
	CALLBACK_RunRealFar(seg,OFS_BLOCK);
	upper = ReadName(Mem(OFS_BLOCK+BLOCK_NAMES));
	lower = ReadName(Mem(OFS_BLOCK+BLOCK_NAMES+NAME_SIZE));
	return mem_readw(block+2);
}

/* ---- Card driver: calls to the protocols */

std::vector<Protocol>::iterator NDIS::FindProtocol(RealPt cct) {
	return std::find_if(protocols.begin(),protocols.end(),[cct](const Protocol &p) { return Real2Phys(p.cct) == Real2Phys(cct); });
}

void NDIS::RemoveProtocol(RealPt cct) {
	const auto p = FindProtocol(cct);

	if (p == protocols.end()) return;
	if ((size_t)(p-protocols.begin()) < frame_next) frame_next--;
	protocols.erase(p);
	if (protocols.empty()) {
		DOSNET_UnhookIRQ(this);
		upcalls.clear();
		statuses.clear();
		rx_queue.clear();
		frame.clear();
		indications_off = 0;
	}
	UpdateStatus();
}

void NDIS::UpdateStatus(void) {
	const PhysPt p = Mem(OFS_STATUS);
	unsigned int filter = 0;

	for (const Protocol &o : protocols) filter |= o.filter;
	phys_writed(p+STAT_FLAGS,FLAGS_OPERATIONAL | (protocols.empty() ? 0u : FLAG_BOUND) | (open ? FLAG_OPEN : 0u));
	phys_writew(p+STAT_FILTER,(uint16_t)filter);
	phys_writed(Mem(OFS_CHARACTERISTICS+CHAR_LINKSPEED),NE2K_GetSpeed());
}

bool NDIS::Wants(const Protocol &p,const std::vector<uint8_t> &f) const {
	if (p.filter & FILTER_ALL) return true;
	if (!(f[0] & 1)) {
		if (!(p.filter & FILTER_DIRECTED)) return false;
		for (unsigned int i=0;i < 6;i++) {
			if (f[i] != phys_readb(Mem(OFS_CHARACTERISTICS+CHAR_CURRENT_ADDRESS+i))) return false;
		}
		return true;
	}
	if (!memcmp(f.data(),"\xFF\xFF\xFF\xFF\xFF\xFF",6)) return (p.filter & FILTER_BROADCAST) != 0;
	if (!(p.filter & FILTER_DIRECTED)) return false;

	const unsigned int count = phys_readw(Mem(OFS_MULTICAST+2u));
	for (unsigned int i=0;i < count;i++) {
		unsigned int b;

		for (b=0;b < 6 && f[b] == phys_readb(Mem(OFS_MULTICAST+4u+i*16u+b));b++);
		if (b == 6) return true;
	}
	return false;
}

/* Frame from the backend */
void NDIS::Receive(const uint8_t *buf,unsigned int len) {
	if (len < 14 || len > DOSNET_MAX_FRAME || protocols.empty() || !open) return;
	if (!memcmp(buf+6,mac,6)) return; /* own frame, some backends give it back */

	std::vector<uint8_t> f(buf,buf+len);

	if (std::none_of(protocols.begin(),protocols.end(),[this,&f](const Protocol &p) { return Wants(p,f); })) return;
	if (rx_queue.size() >= RX_QUEUE) {
		Count(STAT_RX_NO_BUFFER);
		return;
	}
	if (f.size() < DOSNET_MIN_FRAME) f.resize(DOSNET_MIN_FRAME,0);

	Count(STAT_RX);
	Count(STAT_RX_BYTES,(unsigned int)f.size());
	if (f[0] & 1) {
		const bool broadcast = !memcmp(f.data(),"\xFF\xFF\xFF\xFF\xFF\xFF",6);

		Count(broadcast ? STAT_RX_BROADCAST : STAT_RX_MULTICAST);
		Count(broadcast ? STAT_RX_BROADCAST_BYTES : STAT_RX_MULTICAST_BYTES,(unsigned int)f.size());
	}
	rx_queue.push_back(std::move(f));
	Kick();
}

bool NDIS::Pending(void) const {
	for (const Protocol &p : protocols) {
		if (p.complete || (p.interrupt && indications_off == 0)) return true;
	}
	return indications_off == 0 && (!rx_queue.empty() || !statuses.empty() || !status_to.empty());
}

/* The next call to a protocol, in the interrupt of the card */
bool NDIS::IRQCall(RealPt &routine) {
	const auto dispatch = [](const Protocol &p,unsigned int entry) -> RealPt {
		return ReadPtr(Phys(ReadPtr(Phys(p.cct,CCT_LOWER)),entry));
	};
	const uint16_t id = phys_readw(Mem(OFS_CCT+CCT_ID));
	const auto call = [this](Upcall::Kind kind,const Protocol &p) {
		const uint16_t protocol_ds = mem_readw(Phys(p.cct,CCT_DS));

		CPU_Push16(protocol_ds);
		SegSet16(ds,protocol_ds);
		upcalls.push_back({kind,p.cct});
	};

	if (upcalls.size() > 64) return false; /* they do not return */

	/* A frame is for the first protocol that takes it. It can be called again only when it has returned. */
	while (!frame.empty() || (indications_off == 0 && statuses.empty() && status_to.empty() && !rx_queue.empty())) {
		if (frame.empty()) {
			frame = std::move(rx_queue.front());
			rx_queue.pop_front();
			frame_next = 0;
		}
		else if (!upcalls.empty() && std::any_of(upcalls.begin(),upcalls.end(),[](const Upcall &u) { return u.kind == Upcall::LOOKAHEAD; })) {
			break; /* it has enabled interrupts in the handler */
		}

		while (frame_next < protocols.size() && !Wants(protocols[frame_next],frame)) frame_next++;
		if (frame_next >= protocols.size()) {
			frame.clear();
			continue;
		}

		Protocol &p = protocols[frame_next++];
		const unsigned int avail = std::min((unsigned int)frame.size(),lookahead);

		for (unsigned int i=0;i < avail;i++) phys_writeb(Mem(OFS_LOOKAHEAD+i),frame[i]);
		phys_writeb(Mem(OFS_INDICATE),0xFF);
		routine = dispatch(p,PROT_LOOKAHEAD);
		CPU_Push16(id);
		CPU_Push16((uint16_t)frame.size());
		CPU_Push16((uint16_t)avail);
		PushPtr(Ptr(OFS_LOOKAHEAD));
		PushPtr(Ptr(OFS_INDICATE));
		indications_off++;
		p.complete = true;
		call(Upcall::LOOKAHEAD,p);
		return true;
	}

	/* After the indications, and with interrupts enabled */
	if (frame.empty() && (upcalls.empty() || upcalls.back().kind == Upcall::COMPLETE)) {
		for (Protocol &p : protocols) {
			if (!p.complete) continue;
			p.complete = false;
			routine = dispatch(p,PROT_COMPLETE);
			CPU_Push16(id);
			SETFLAGBIT(IF,true);
			call(Upcall::COMPLETE,p);
			return true;
		}
	}

	if (indications_off != 0) return false;

	unsigned int status = 0;
	Protocol *to = NULL;

	if (status_to.empty() && !statuses.empty()) {
		for (const Protocol &p : protocols) status_to.push_back(p.cct);
	}
	while (!status_to.empty() && to == NULL) {
		const auto p = FindProtocol(status_to.front());

		status = statuses.front();
		status_to.erase(status_to.begin());
		if (status_to.empty()) statuses.pop_front();
		if (p != protocols.end()) to = &*p;
	}
	if (to == NULL) {
		for (Protocol &p : protocols) {
			if (!p.interrupt) continue;
			p.interrupt = false;
			status = STATUS_INTERRUPT;
			to = &p;
			break;
		}
	}
	if (to == NULL) return false;

	phys_writeb(Mem(OFS_INDICATE),0xFF);
	routine = dispatch(*to,PROT_STATUS);
	CPU_Push16(id);
	CPU_Push16(0);
	PushPtr(Ptr(OFS_INDICATE));
	CPU_Push16((uint16_t)status);
	indications_off++;
	to->complete = true;
	call(Upcall::STATUS,*to);
	return true;
}

void NDIS::IRQReturn(void) {
	if (upcalls.empty()) return;

	const Upcall u = upcalls.back();

	upcalls.pop_back();
	if (u.kind == Upcall::COMPLETE) return;

	if (u.kind == Upcall::LOOKAHEAD && reg_ax != FRAME_NOT_RECOGNIZED && reg_ax != FORWARD_FRAME) frame.clear();
	/* if the protocol has cleared the byte, it calls IndicationOn itself */
	if (phys_readb(Mem(OFS_INDICATE)) != 0 && indications_off != 0) indications_off--;
}

/* ---- Card driver: calls from the protocols */

unsigned int NDIS::GeneralRequest(void) {
	const uint16_t opcode = Param(2),value = Param(8),id = Param(12);
	const PhysPt address = Phys(ParamPtr(4));
	const PhysPt list = Mem(OFS_MULTICAST);
	const auto p = std::find_if(protocols.begin(),protocols.end(),[id](const Protocol &o) { return mem_readw(Phys(o.cct,CCT_ID)) == id; });

	if (opcode < 1 || opcode > 14) return INVALID_PARAMETER;
	if (opcode == 13) return NOT_SUPPORTED;		/* SetFunctionalAddress, for Token Ring */
	if (!open && opcode != 3 && opcode != 4 && opcode != 6 && opcode != 14) return INVALID_FUNCTION;

	switch (opcode) {
		case 3: /* SetStationAddress */
			if (mem_readb(address) & 1) return INVALID_PARAMETER;
			for (unsigned int i=0;i < 6;i++) phys_writeb(Mem(OFS_CHARACTERISTICS+CHAR_CURRENT_ADDRESS+i),mem_readb(address+i));
			return SUCCESS;
		case 4: /* OpenAdapter */
			open = true;
			UpdateStatus();
			return SUCCESS;
		case 5: /* CloseAdapter */
			open = false;
			phys_writew(list+2,0);
			rx_queue.clear();
			UpdateStatus();
			return SUCCESS;
		case 6: /* ResetMAC */
			indications_off = 0;
			statuses.push_back(STATUS_START_RESET);
			statuses.push_back(STATUS_END_RESET);
			Kick();
			return SUCCESS;
		case 7: /* SetPacketFilter */
			if (value > 7) return GENERAL_FAILURE;	/* source routing does not exist here */
			if (p != protocols.end()) p->filter = value;
			else for (Protocol &o : protocols) o.filter = value;
			UpdateStatus();
			return SUCCESS;
		case 8: /* AddMulticastAddress */
		case 9: { /* DeleteMulticastAddress */
			const unsigned int count = phys_readw(list+2);
			unsigned int i,b;

			if (!(mem_readb(address) & 1)) return INVALID_PARAMETER;
			for (i=0;i < count;i++) {
				for (b=0;b < 6 && phys_readb(list+4+i*16u+b) == mem_readb(address+b);b++);
				if (b == 6) break;
			}
			if (opcode == 8) {
				if (i < count) return INVALID_PARAMETER;
				if (count >= MAX_MULTICAST) return OUT_OF_RESOURCE;
				for (b=0;b < 6;b++) phys_writeb(list+4+count*16u+b,mem_readb(address+b));
				phys_writew(list+2,(uint16_t)(count+1u));
			}
			else {
				if (i >= count) return INVALID_PARAMETER;
				for (;i+1u < count;i++) {
					for (b=0;b < 16;b++) phys_writeb(list+4+i*16u+b,phys_readb(list+4+(i+1u)*16u+b));
				}
				phys_writew(list+2,(uint16_t)(count-1u));
			}
			return SUCCESS;
		}
		case 10: /* UpdateStatistics */
			return SUCCESS;
		case 11: /* ClearStatistics */
			for (unsigned int i=STAT_RX;i < STAT_SIZE;i += 4) phys_writed(Mem(OFS_STATUS+i),0);
			return SUCCESS;
		case 12: /* Interrupt */
			if (p == protocols.end()) return INVALID_PARAMETER;
			p->interrupt = true;
			Kick();
			return SUCCESS;
		case 14: /* SetLookahead */
			if (value < MIN_LOOKAHEAD || value > MAX_LOOKAHEAD) return INVALID_PARAMETER;
			if (lookahead < value) lookahead = value;
			return SUCCESS;
		default: /* InitiateDiagnostics, ReadErrorLog */
			return INVALID_FUNCTION;
	}
}

/* The frame is copied, so there is never a TransmitConfirm */
unsigned int NDIS::Transmit(void) {
	const RealPt desc = ParamPtr(2);
	const unsigned int immediate = mem_readw(Phys(desc)),blocks = mem_readw(Phys(desc,6));
	std::vector<uint8_t> f;
	const auto add = [&f](RealPt from,unsigned int len) {
		if (f.size()+len > DOSNET_MAX_FRAME) return false;
		for (unsigned int i=0;i < len;i++) f.push_back(mem_readb(Phys(from,i)));
		return true;
	};

	if (!open) return INVALID_FUNCTION;
	if (immediate > MAX_IMMEDIATE || blocks > MAX_BLOCKS) return INVALID_PARAMETER;
	if (!add(ReadPtr(Phys(desc,2)),immediate)) return INVALID_PARAMETER;
	for (unsigned int i=0;i < blocks;i++) {
		if (!add(ReadPtr(Phys(desc,8u+i*8u+4u)),mem_readw(Phys(desc,8u+i*8u+2u)))) return INVALID_PARAMETER;
	}
	if (f.size() < 14) return INVALID_PARAMETER;
	if (tx_queue.size() >= TX_QUEUE) return OUT_OF_RESOURCE;
	if (f.size() < DOSNET_MIN_FRAME) f.resize(DOSNET_MIN_FRAME,0);

	tx_queue.push_back(std::move(f));
	PumpTransmit();
	return SUCCESS;
}

/* Send what the speed of the link allows. The card has room for one frame besides the one that it sends. */
void NDIS::PumpTransmit(void) {
	const double now = PIC_FullIndex(),max = DOSNET_FrameTime(DOSNET_MAX_FRAME);

	while (!tx_queue.empty() && tx_busy_until-now <= max+DOSNET_TIME_ERROR) {
		const std::vector<uint8_t> f = std::move(tx_queue.front());
		const unsigned int size = (unsigned int)f.size();

		tx_queue.pop_front();
		if (!NE2K_SendPacket(f.data(),size)) {
			Count(STAT_TX_HARDWARE);
			continue;
		}
		if (tx_busy_until < now) tx_busy_until = now;
		tx_busy_until += DOSNET_FrameTime(size);
		Count(STAT_TX);
		Count(STAT_TX_BYTES,size);
		if (f[0] & 1) {
			const bool broadcast = !memcmp(f.data(),"\xFF\xFF\xFF\xFF\xFF\xFF",6);

			Count(broadcast ? STAT_TX_BROADCAST : STAT_TX_MULTICAST);
			Count(broadcast ? STAT_TX_BROADCAST_BYTES : STAT_TX_MULTICAST_BYTES,size);
		}
	}
	if (!tx_queue.empty() && !tx_event) {
		tx_event = true;
		PIC_AddEvent(NDIS_TransmitEvent,(float)(tx_busy_until-now-max));
	}
}

void NDIS::TransmitEvent(void) {
	tx_event = false;
	PumpTransmit();
}

unsigned int NDIS::Transfer(void) {
	const RealPt desc = ParamPtr(2),result = ParamPtr(8);
	const unsigned int offset = Param(6),blocks = mem_readw(Phys(desc));
	size_t at = offset;

	mem_writew(Phys(result),0);
	if (frame.empty()) return INVALID_FUNCTION;	/* only in ReceiveLookahead */
	if (offset > frame.size() || blocks > MAX_BLOCKS) return INVALID_PARAMETER;
	for (unsigned int b=0;b < blocks;b++) {
		const unsigned int len = mem_readw(Phys(desc,2u+b*8u+2u));
		const RealPt to = ReadPtr(Phys(desc,2u+b*8u+4u));

		for (unsigned int i=0;i < len && at < frame.size();i++) mem_writeb(Phys(to,i),frame[at++]);
	}
	mem_writew(Phys(result),(uint16_t)(at-offset));
	return SUCCESS;
}

unsigned int NDIS::System(void) {
	const RealPt cct = ParamPtr(10),result = ParamPtr(6);

	switch (Param(2)) {
		case SYS_BIND: {
			if (cct == 0 || ReadPtr(Phys(cct,CCT_LOWER)) == 0) return INVALID_PARAMETER;
			if (result != 0) mem_writed(Phys(result),Ptr(OFS_CCT));
			if (FindProtocol(cct) != protocols.end()) return SUCCESS;

			/* Frames go to the protocols for frames without 802.2 header first, then to those for certain SAPs. */
			const auto order = [](RealPt c) {
				const uint32_t flags = mem_readd(Phys(ReadPtr(Phys(c,CCT_LOWER)),PROT_FLAGS));

				return (flags & 1) ? 0 : (flags & 2) ? 1 : 2;
			};
			const auto before = std::find_if(protocols.begin(),protocols.end(),[&order,cct](const Protocol &o) { return order(o.cct) > order(cct); });

			protocols.insert(before,{cct,0,false,false});
			UpdateStatus();
			DOSNET_HookIRQ(this);
			return SUCCESS;
		}
		case SYS_UNBIND:
			if (FindProtocol(cct) == protocols.end()) return INVALID_PARAMETER;
			RemoveProtocol(cct);
			return SUCCESS;
		default:
			return INVALID_FUNCTION;
	}
}

/* The parameters are above the return address, the last one first */
void NDIS::MACCall(void) {
	unsigned int result = SUCCESS;

	switch (reg_ax) {
		case MAC_REQUEST:	result = GeneralRequest(); break;
		case MAC_TRANSMIT:	result = Transmit(); break;
		case MAC_TRANSFER:	result = Transfer(); break;
		case MAC_RELEASE:	result = NOT_SUPPORTED; break;	/* for ReceiveChain, which is not used */
		case MAC_ON:
			if (indications_off != 0) indications_off--;
			SETFLAGBIT(IF,false);
			Kick();	/* after the caller has enabled interrupts */
			break;
		case MAC_OFF:
			indications_off++;
			SETFLAGBIT(IF,false);
			break;
		case MAC_SYSTEM:	result = System(); break;
		default:		result = INVALID_FUNCTION; break;
	}
	reg_ax = (uint16_t)result;
}

/* Does what NETBIND.EXE does with PROTMAN.DOS */
class NETBIND : public Program {
public:
	void Run(void) override {
		std::string upper,lower;

		if (cmd->FindExist("/?",false) || cmd->FindExist("-?",false)) {
			WriteOut(MSG_Get("PROGRAM_NETBIND_HELP"));
			return;
		}
		if (ndis == NULL) return;

		const unsigned int result = ndis->Bind(upper,lower);

		if (result == SUCCESS) WriteOut(MSG_Get("PROGRAM_NETBIND_DONE"));
		else if (result == ALREADY_STARTED) WriteOut(MSG_Get("PROGRAM_NETBIND_ALREADY"));
		else if (result == NO_BINDING) WriteOut(MSG_Get("PROGRAM_NETBIND_NONE"));
		else if (result == INCOMPLETE_BINDING) WriteOut(MSG_Get("PROGRAM_NETBIND_MISSING"),upper.c_str(),lower.c_str());
		else WriteOut(MSG_Get("PROGRAM_NETBIND_FAILED"),upper.c_str(),lower.c_str(),result);
		dos.return_code = result == SUCCESS || result == ALREADY_STARTED ? 0 : 1;
	}
};

}

void NETBIND_ProgramStart(Program * * make) {
	*make = new NETBIND;
}

bool NDIS_IsActive(void) {
	return ndis != NULL;
}

void NDIS_Receive(const unsigned char *buf,unsigned int len) {
	if (ndis) ndis->Receive(buf,len);
}

/* dosnet.cpp calls these. True if the interface is there. */
bool NDIS_Setup(void) {
	const Section_prop *section = static_cast<Section_prop *>(control->GetSection("ne2000"));

	if (ndis == NULL && section->Get_bool("ndis")) {
		ndis = new NDIS(section->Get_string("ndis protocol.ini"));

		MSG_Add("PROGRAM_NETBIND_HELP","Binds the loaded NDIS protocol drivers to the built-in driver of the network card.\n\n\033[32;1mNETBIND\033[0m\n\n"
			"Load the protocol drivers with the DEVICE command first.\n");
		MSG_Add("PROGRAM_NETBIND_DONE","The protocol drivers are bound.\n");
		MSG_Add("PROGRAM_NETBIND_ALREADY","The protocol drivers are already bound.\n");
		MSG_Add("PROGRAM_NETBIND_NONE","No protocol driver is loaded.\n");
		MSG_Add("PROGRAM_NETBIND_MISSING","%s cannot be bound: %s does not exist.\n");
		MSG_Add("PROGRAM_NETBIND_FAILED","%s cannot be bound to %s: error %02Xh.\n");
	}
	return ndis != NULL;
}

void NDIS_ShutDown(void) {
	if (ndis != NULL) {
		delete ndis;
		ndis = NULL;
		VFILE_Remove("NETBIND.COM","SYSTEM");
	}
}

#endif // !defined(OSFREE)
