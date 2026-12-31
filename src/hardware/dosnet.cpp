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

/* The interrupt of the network card, for the network drivers of the DOSBox-X DOS kernel. A card has one interrupt
 * handler only, while more than one of the drivers can be in use. */

#include "config.h"

#if !defined(OSFREE)

#include <algorithm>
#include <vector>

#include "dosbox.h"
#include "callback.h"
#include "cpu.h"
#include "dos_inc.h"
#include "inout.h"
#include "mem.h"
#include "pic.h"
#include "regs.h"
#include "setup.h"
#include "dosnet.h"

namespace {

const unsigned int	OFS_ISR = 0x00;
const unsigned int	HANDLER_SIZE = 0x40;

class CardIRQ {
public:
	CardIRQ();
	~CardIRQ();

	void Add(DOSNET_IRQClient *client);
	void Remove(DOSNET_IRQClient *client);
	bool empty(void) const { return clients.empty(); }
	void Raise(void) { if (hooked) PIC_ActivateIRQ(irq); }

	void Enter(void);
	void Next(void);
	void Return(void);

private:
	uint16_t		seg;
	uint16_t		return_ofs;	/* where the routines return to */
	CALLBACK_HandlerObject	cb_enter,cb_next,cb_return;
	struct Client {
		DOSNET_IRQClient	*client;
		uint16_t		id;		/* another one each time that the client is added */
	};
	std::vector<Client>	clients;
	uint16_t		last_id = 0;

	std::vector<Client>::iterator Find(DOSNET_IRQClient *client) {
		return std::find_if(clients.begin(),clients.end(),[client](const Client &c) { return c.client == client; });
	}

	bool			hooked = false;
	unsigned int		irq = 0;
	RealPt			old_vector = 0;
	bool			old_masked = false;

	uint8_t vector(void) const { return (uint8_t)((irq < 8 || IS_PC98_ARCH) ? 0x08+irq : 0x68+irq); }
};

CardIRQ *cardirq = NULL;

Bitu DOSNET_Enter(void)	{ if (cardirq) cardirq->Enter(); return CBRET_NONE; }
Bitu DOSNET_Next(void)	{ if (cardirq) cardirq->Next(); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu DOSNET_Return(void) { if (cardirq) cardirq->Return(); else reg_sp += 2; return CBRET_NONE; }

CardIRQ::CardIRQ() {
	cb_enter.Allocate(DOSNET_Enter,"Network card IRQ");
	cb_next.Allocate(DOSNET_Next,"Network card IRQ next routine");
	cb_return.Allocate(DOSNET_Return,"Network card IRQ return");

	seg = DOS_GetMemory(HANDLER_SIZE/16u,"Network card IRQ");

	PhysPt p = PhysMake(seg,OFS_ISR);
	const auto emit = [&p](std::initializer_list<unsigned int> bytes) {
		for (const unsigned int b : bytes) phys_writeb(p++,(uint8_t)b);
	};
	const auto emit_callback = [&p](unsigned int cb) {
		p += (PhysPt)CALLBACK_WriteInstr(p,cb);	/* 4 bytes, or 5 with the INT3 that the KVM core needs */
	};

	emit({0x50,0x53,0x51,0x52,0x56,0x57,0x55,0x1E,0x06}); /* PUSH AX BX CX DX SI DI BP DS ES */
	emit_callback(cb_enter.Get_callback());			/* EOI */
	const PhysPt loop = p;
	emit({0xFA,0xFC});					/* CLI, CLD */
	emit_callback(cb_next.Get_callback());			/* ZF=1: nothing to call. Else pushes the call. */
	emit({0x74,3u + (unsigned int)CALLBACK_InstrLength()});	/* JZ done */
	emit({0xCF});						/* IRET: call the routine */
	return_ofs = (uint16_t)(p-PhysMake(seg,0));
	emit_callback(cb_return.Get_callback());		/* pops the client */
	emit({0xEB,(unsigned int)(loop-(p+2u)) & 0xFFu});	/* JMP loop */
	/* done: */
	emit({0x07,0x1F,0x5D,0x5F,0x5E,0x5A,0x59,0x5B,0x58,0xCF}); /* POP ES DS BP DI SI DX CX BX AX, IRET */
}

CardIRQ::~CardIRQ() {
	while (!clients.empty()) Remove(clients.back().client);
}

void CardIRQ::Add(DOSNET_IRQClient *client) {
	if (Find(client) != clients.end()) return;
	clients.push_back({client,++last_id});
	if (hooked) return;

	irq = NE2K_GetIRQ();
	old_vector = RealGetVec(vector());
	RealSetVec(vector(),RealMake(seg,OFS_ISR));
	old_masked = (IO_ReadB(IS_PC98_ARCH ? (irq < 8 ? 0x02 : 0x0A) : (irq < 8 ? 0x21 : 0xA1)) & (1u << (irq & 7u))) != 0;
	PIC_SetIRQMask(irq,false);
	hooked = true;
}

void CardIRQ::Remove(DOSNET_IRQClient *client) {
	const auto i = Find(client);

	if (i == clients.end()) return;
	clients.erase(i);
	if (!clients.empty()) return;

	PIC_DeActivateIRQ(irq);
	/* not if another program has taken the vector since then */
	if (RealGetVec(vector()) == RealMake(seg,OFS_ISR)) {
		if (old_masked) PIC_SetIRQMask(irq,true);
		RealSetVec(vector(),old_vector);
	}
	hooked = false;
}

void CardIRQ::Enter(void) {
	PIC_DeActivateIRQ(irq);
	const io_port_t master = IS_PC98_ARCH ? 0x00 : 0x20;
	if (irq >= 8) {
		IO_WriteB(IS_PC98_ARCH ? 0x08 : 0xA0,(uint8_t)(0x60u+irq-8u));
		IO_WriteB(master,IS_PC98_ARCH ? 0x67 : 0x62); /* cascade */
	}
	else {
		IO_WriteB(master,(uint8_t)(0x60u+irq));
	}
}

void CardIRQ::Next(void) {
	for (size_t i=0;i < clients.size();i++) {
		const Client c = clients[i];
		RealPt routine = 0;

		CPU_Push16(c.id); /* the client can be gone when the routine returns */
		if (!c.client->IRQCall(routine)) {
			CPU_Pop16();
			continue;
		}

		/* All of the call is on the stack: if the routine wants interrupts enabled, another interrupt of the card can
		 * come at any time from then on. */
		CPU_Push16(seg);
		CPU_Push16(return_ofs);
		CPU_Push16((uint16_t)reg_flags);
		CPU_Push16(RealSeg(routine));
		CPU_Push16(RealOff(routine));
		SETFLAGBIT(IF,false);
		SETFLAGBIT(ZF,false);
		return;
	}
	SETFLAGBIT(ZF,true);
}

void CardIRQ::Return(void) {
	const uint16_t id = CPU_Pop16();

	for (const Client &c : clients) {
		if (c.id == id) {
			c.client->IRQReturn();
			break;
		}
	}
}

}

void DOSNET_HookIRQ(DOSNET_IRQClient *client) {
	if (cardirq != NULL) cardirq->Add(client);
}

void DOSNET_UnhookIRQ(DOSNET_IRQClient *client) {
	if (cardirq != NULL) cardirq->Remove(client);
}

void DOSNET_RaiseIRQ(void) {
	if (cardirq != NULL) cardirq->Raise();
}

double DOSNET_FrameTime(unsigned int len) {
	return ((64 + 96 + 4*8 + len*8) * 1000.0) / NE2K_GetSpeed();
}

bool PKTDRV_Setup(void);
bool PKTDRV_IsActive(void);
void PKTDRV_ShutDown(void);
void PKTDRV_Receive(const unsigned char *buf,unsigned int len);
bool ODI_Setup(void);
bool ODI_IsActive(void);
void ODI_ShutDown(void);
void ODI_Receive(const unsigned char *buf,unsigned int len);
bool NDIS_Setup(void);
bool NDIS_IsActive(void);
void NDIS_ShutDown(void);
void NDIS_Receive(const unsigned char *buf,unsigned int len);

/* The NE2000 emulation asks this to tell whether somebody uses the card */
bool DOSNET_IsActive(void) {
	return PKTDRV_IsActive() || ODI_IsActive() || NDIS_IsActive();
}

/* Frame from the backend of the NE2000 emulation */
void DOSNET_Receive(const unsigned char *buf,unsigned int len) {
	PKTDRV_Receive(buf,len);
	ODI_Receive(buf,len);
	NDIS_Receive(buf,len);
}

/* When the DOS kernel starts */
void DOSNET_Setup(void) {
	if (cardirq != NULL || !NE2K_IsInit()) return;

	const bool packet_driver = PKTDRV_Setup();
	const bool odi = ODI_Setup();
	const bool ndis = NDIS_Setup();

	if (packet_driver || odi || ndis) cardirq = new CardIRQ();
}

static void DOSNET_ShutDown(Section *) {
	PKTDRV_ShutDown();
	ODI_ShutDown();
	NDIS_ShutDown();
	if (cardirq != NULL) {
		delete cardirq;
		cardirq = NULL;
	}
}

void DOSNET_Init(void) {
	AddExitFunction(AddExitFunctionFuncPair(DOSNET_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(DOSNET_ShutDown));
	/* a guest OS has its own drivers */
	AddVMEventFunction(VM_EVENT_DOS_EXIT_KERNEL,AddVMEventFunctionFuncPair(DOSNET_ShutDown));
	AddVMEventFunction(VM_EVENT_DOS_EXIT_REBOOT_KERNEL,AddVMEventFunctionFuncPair(DOSNET_ShutDown));
}

#endif // !defined(OSFREE)
