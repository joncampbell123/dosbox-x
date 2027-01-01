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

/* Serial ATA controller with the Advanced Host Controller Interface (AHCI 1.2), as in the Intel ICH9: PCI 8086h:2922h, [sata]
 * type=ich9.
 *
 * The registers are in memory (BAR5): those of the controller at 00h, those of each port at 100h + 80h * port. A port has a
 * command list in memory with 32 slots. A slot points to a command table: the frame with the ATA registers for the drive
 * (Register - Host to Device FIS), the packet of an ATAPI command, and the list of the memory areas for the data (PRDT). The
 * guest starts a command by setting the bit of the slot in PxCI. The controller writes the frames the drive sends back to
 * the received FIS area and interrupts. IDENTIFY and other PIO commands go the same way as DMA.
 *
 * Native Command Queuing: the drive takes up to 32 READ/WRITE FPDMA QUEUED commands. The bit in PxCI goes off when the drive
 * has the command, the one in PxSACT when it has carried it out. This drive does them in the order it got them.
 *
 * The drives are in ide.cpp, see ahci.h. Not there: power management of the link (the bits can be written), port
 * multipliers, command completion coalescing, enclosure management, and the index/data pair and the IDE mode of the real
 * chip. Message signaled interrupts: one message for all ports. */

#include <assert.h>
#include <string.h>
#include <algorithm>
#include <string>

#include "dosbox.h"
#include "control.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "pci_bus.h"
#include "setup.h"
#include "ahci.h"
#include "apic.h"

#include <istream>
#include <ostream>

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

extern int bootdrive;
extern bool bootguest, bootvm, use_quick_reboot;

bool SaveState_IsLoading(void);

#define AHCI_BAR_SIZE		4096u		/* the registers */
#define AHCI_SLOTS		32u
#define AHCI_PCI_SLOT		10

/* controller registers */
#define GHC_HR			0x00000001u	/* reset */
#define GHC_IE			0x00000002u	/* interrupts */
#define GHC_AE			0x80000000u	/* AHCI, not IDE: always */

/* PxCMD */
#define PCMD_ST			0x00000001u	/* run the command list */
#define PCMD_SUD		0x00000002u	/* spin up, always */
#define PCMD_POD		0x00000004u	/* power, always */
#define PCMD_CLO		0x00000008u	/* override BSY and DRQ */
#define PCMD_FRE		0x00000010u	/* write the received frames to memory */
#define PCMD_FR			0x00004000u
#define PCMD_CR			0x00008000u
#define PCMD_WRITABLE		0x0F000011u	/* with the bits that only describe: ATAPI, LED, link power management */

/* PxIS and PxIE */
#define PIS_DHRS		0x00000001u	/* Register - Device to Host */
#define PIS_PSS			0x00000002u	/* PIO Setup */
#define PIS_SDBS		0x00000008u	/* Set Device Bits */
#define PIS_DPS			0x00000020u	/* a PRD with its interrupt bit is done */
#define PIS_PCS			0x00000040u	/* PxSERR.DIAG.X */
#define PIS_PRCS		0x00400000u	/* PxSERR.DIAG.N */
#define PIS_OFS			0x01000000u	/* more data than the PRDT has room for */
#define PIS_IFS			0x08000000u	/* interface error */
#define PIS_TFES		0x40000000u	/* the drive reported an error */
#define PIS_WRITE_CLEARS	0xFD8000AFu
#define PIS_ENABLES		0xFDC000FFu

#define SERR_DIAG_N		0x00010000u	/* PhyRdy changed */
#define SERR_DIAG_X		0x04000000u	/* a drive was exchanged */

#define TFD_NO_DRIVE		0x0000007Fu

struct AHCI_Port {
	/* registers */
	uint32_t clb,clbu,fb,fbu,is,ie,cmd,tfd,sig,sctl,serr,sact,ci;
	uint32_t link;			/* PxSSTS.DET */
	/* the command that the drive works on, -1 = none */
	int32_t slot;
	bool queued;			/* it is a queued one */
	bool pio;			/* the last data block came by PIO */
	bool moving;			/* a data block is on its way until this time */
	double moved_at;
	uint32_t moving_len;
	uint32_t moving_is;		/* interrupts of its PRDs, for then */
	bool halted;			/* an error: nothing goes on until PxCMD.ST goes off */
	bool in_reset;			/* software reset */
	bool sig_frame;			/* the frame after the reset waits for PxCMD.FRE */
	/* its place in the PRDT */
	uint64_t table;
	uint32_t entries,entry,entry_pos,bytes;
	/* queued commands the drive has, in the order of their arrival */
	uint8_t queue[AHCI_SLOTS];
	uint32_t queue_len;
	uint8_t frame[AHCI_SLOTS][20];
	uint32_t next_slot;
};

static void AHCI_Event(Bitu port);

class AHCI : public SATAHost {
public:
	AHCI(uint32_t membase_,unsigned int irq_,unsigned int ports_) : membase(membase_),irq(irq_),ports(ports_) {
		memset(port,0,sizeof(port));
		install_mem();
	}
	~AHCI();

	void DriveReady(unsigned int n) override {
		if (n < ports && !in_pump) kick(n);
	}
	void DriveChanged(unsigned int n) override;

	void change_drive(unsigned int n);
	void state_loaded(void);
	void reset(bool power_on);
	uint32_t read(unsigned int off);
	void write(unsigned int off,uint32_t v,uint32_t mask);
	void event(unsigned int n);
	void update_irq(bool again = false);
	void install_mem(void);

	uint32_t membase;
	unsigned int irq;
	unsigned int ports;
	bool mem_enabled = true;
	bool bm_enabled = true;
	bool intx_enabled = true;
	bool irq_raised = false;
	bool msi = false;			/* messages instead of the interrupt line, the guest has turned them on */
	bool msi_sent = false;			/* the message for what is in IS */
	uint32_t msi_address = 0;
	uint16_t msi_data = 0;
	bool interrupting(void) const { return (ghc & GHC_IE) && is != 0; }
	uint32_t ghc = GHC_AE;
	uint32_t is = 0;
	AHCI_Port port[SATA_MAX_PORTS];

private:
	void kick(unsigned int n,double ms = 0.001) { PIC_AddEvent(AHCI_Event,ms < 0.001 ? 0.001 : ms,n); }
	void interrupt(AHCI_Port &p,uint32_t bits);
	uint32_t port_is(const AHCI_Port &p) const {
		return p.is | ((p.serr & SERR_DIAG_X) ? PIS_PCS : 0u) | ((p.serr & SERR_DIAG_N) ? PIS_PRCS : 0u);
	}
	uint32_t port_read(unsigned int n,unsigned int reg);
	void port_write(unsigned int n,unsigned int reg,uint32_t v,uint32_t mask);
	void stop(unsigned int n);
	void link_down(unsigned int n);
	void link_up(unsigned int n,bool hard);
	void signature(unsigned int n);
	void pump(unsigned int n);
	bool fetch(unsigned int n);
	void start(unsigned int n,unsigned int slot,const uint8_t *fis,bool queued);
	void finish(unsigned int n);
	void fail(AHCI_Port &p);
	void move(unsigned int n,uint8_t *buf,size_t len,bool to_memory);
	void post(AHCI_Port &p,unsigned int off,const uint8_t *fis,unsigned int len);
	void post_registers(unsigned int n,bool irq_bit);
	void post_accepted(AHCI_Port &p,const uint8_t *cmd);
	bool ready(const AHCI_Port &p) const { return (p.cmd & PCMD_ST) && p.link == 3 && (p.slot >= 0 || !(p.tfd & 0x88u)); }
	void post_pio(unsigned int n,bool to_host,bool irq_bit,size_t len,uint8_t status,uint8_t end_status);
	void post_bits(unsigned int n,uint32_t tags,uint8_t status,uint8_t error);

	static uint64_t header(const AHCI_Port &p,unsigned int slot) { return (((uint64_t)p.clbu << 32u) | p.clb) + slot * 32u; }

	bool in_pump = false;
	MEM_Callout_t mem_cb = MEM_Callout_t_none;
};

static AHCI *ahci = NULL;

/* ---- interrupts ---- */

/* A message is sent when a port gets its bit in IS, and once more (again) if there are bits left after the guest has cleared
 * some: there is no line that stays on. */
void AHCI::update_irq(bool again) {
	const uint32_t old = is;
	for (unsigned int n=0;n < ports;n++)
		if (port_is(port[n]) & port[n].ie) is |= 1u << n;

	const bool message = msi && bm_enabled && interrupting();
	if (message && (again || !msi_sent || (is & ~old) != 0)) APIC_MSI(msi_address,msi_data);
	msi_sent = message;

	const bool pending = !msi && intx_enabled && interrupting();
	if (pending != irq_raised) {
		PIC_SetIRQLine(irq,PIC_LINE_AHCI,pending);
		irq_raised = pending;
	}
}

void AHCI::interrupt(AHCI_Port &p,uint32_t bits) {
	p.is |= bits;
	update_irq();
}

/* ---- frames from the drive ---- */

void AHCI::post(AHCI_Port &p,unsigned int off,const uint8_t *fis,unsigned int len) {
	if (!(p.cmd & PCMD_FRE) || !bm_enabled) return;
	const uint64_t a = (((uint64_t)p.fbu << 32u) | p.fb) + off;
	for (unsigned int i=0;i < len;i += 4) physdev_writed((PhysPt64)(a + i),host_readd(fis + i));
}

static void frame_registers(uint8_t *f,const SATARegisters &r) {
	f[2] = r.status;
	f[3] = r.error;
	memcpy(f + 4,r.lba,3);
	f[7] = r.device;
	memcpy(f + 8,r.lba + 3,3);
	f[12] = r.count;
	f[13] = r.count_exp;
}

void AHCI::post_registers(unsigned int n,bool irq_bit) {
	AHCI_Port &p = port[n];
	SATARegisters r;
	uint8_t f[20] = { 0x34 };

	IDE_SATA_Registers(n,r);
	f[1] = irq_bit ? 0x40 : 0x00;
	frame_registers(f,r);
	p.tfd = ((uint32_t)r.error << 8u) | r.status;
	post(p,0x40,f,20);
}

void AHCI::post_pio(unsigned int n,bool to_host,bool irq_bit,size_t len,uint8_t status,uint8_t end_status) {
	AHCI_Port &p = port[n];
	SATARegisters r;
	uint8_t f[20] = { 0x5F };

	IDE_SATA_Registers(n,r);
	f[1] = (uint8_t)((to_host ? 0x20 : 0x00) | (irq_bit ? 0x40 : 0x00));
	frame_registers(f,r);
	f[2] = status;
	f[15] = end_status;
	f[16] = (uint8_t)((len + 1u) & 0xFEu);
	f[17] = (uint8_t)((len + 1u) >> 8u);
	p.tfd = ((uint32_t)r.error << 8u) | end_status;
	post(p,0x20,f,20);
}

/* the drive took a queued command and is ready for the next one */
void AHCI::post_accepted(AHCI_Port &p,const uint8_t *cmd) {
	uint8_t f[20] = { 0x34 };
	memcpy(f + 4,cmd + 4,10);
	f[2] = 0x40;
	f[11] = 0;
	p.tfd = 0x40;
	post(p,0x40,f,20);
}

/* Set Device Bits: these queued commands are done */
void AHCI::post_bits(unsigned int n,uint32_t tags,uint8_t status,uint8_t error) {
	AHCI_Port &p = port[n];
	uint8_t f[8] = { 0xA1,0x40,(uint8_t)(status & 0x77u),error };

	host_writed(f + 4,tags);
	p.sact &= ~tags;
	p.tfd = (p.tfd & 0x88u) | ((uint32_t)error << 8u) | (status & 0x77u);
	post(p,0x58,f,8);
}

/* ---- link, resets ---- */

void AHCI::stop(unsigned int n) {
	AHCI_Port &p = port[n];

	PIC_RemoveSpecificEvents(AHCI_Event,n);
	if (p.slot >= 0) {
		in_pump = true;
		IDE_SATA_Abort(n);
		in_pump = false;
	}
	p.slot = -1;
	p.queued = p.pio = p.moving = p.halted = false;
	p.queue_len = 0;
	p.next_slot = 0;
	p.ci = p.sact = 0;
}

void AHCI::link_down(unsigned int n) {
	AHCI_Port &p = port[n];
	stop(n);
	p.link = 0;
	p.in_reset = p.sig_frame = false;
	p.tfd = TFD_NO_DRIVE;
	p.sig = 0xFFFFFFFFu;
}

/* the drive identifies itself after a reset */
void AHCI::signature(unsigned int n) {
	AHCI_Port &p = port[n];
	SATARegisters r;

	IDE_SATA_Registers(n,r);
	p.sig = ((uint32_t)r.lba[2] << 24u) | ((uint32_t)r.lba[1] << 16u) | ((uint32_t)r.lba[0] << 8u) | r.count;
	/* the status is not seen before the port may receive frames */
	p.sig_frame = !(p.cmd & PCMD_FRE);
	if (p.sig_frame) p.tfd = 0x80;
	else post_registers(n,false);
}

void AHCI::link_up(unsigned int n,bool hard) {
	AHCI_Port &p = port[n];
	if (IDE_SATA_Type(n) == SATADrive::None || (p.sctl & 0xFu) != 0) return;
	in_pump = true;
	IDE_SATA_Reset(n,hard);
	in_pump = false;
	p.link = 3;
	p.serr |= SERR_DIAG_X | SERR_DIAG_N;
	signature(n);
}

void AHCI::DriveChanged(unsigned int n) {
	/* a save state attaches the images it was saved with, after it restored the ports: see AHCI_StateLoaded() */
	if (n >= ports || SaveState_IsLoading()) return;
	change_drive(n);
}

void AHCI::change_drive(unsigned int n) {
	AHCI_Port &p = port[n];
	const bool was = p.link == 3;
	link_down(n);
	link_up(n,false);
	if (was) p.serr |= SERR_DIAG_N;
	update_irq();
}

/* the ports are as the state has them. Only a drive that is not there any more, or another one, is a change */
void AHCI::state_loaded(void) {
	for (unsigned int n=0;n < ports;n++) {
		const bool drive = IDE_SATA_Type(n) != SATADrive::None;
		if ((port[n].sctl & 0xFu) == 0 && (drive != (port[n].link == 3) || (drive && !IDE_SATA_StateLoaded(n)))) change_drive(n);
	}
}

void AHCI_StateLoaded(void) {
	if (ahci != NULL) ahci->state_loaded();
}

/* power-on, GHC.HR: every port sends a COMRESET to its drive. The addresses stay with GHC.HR */
void AHCI::reset(bool power_on) {
	ghc = GHC_AE;
	is = 0;
	for (unsigned int n=0;n < ports;n++) {
		link_down(n);
		const AHCI_Port old = port[n];
		memset(&port[n],0,sizeof(port[n]));
		if (!power_on) {
			port[n].clb = old.clb;
			port[n].clbu = old.clbu;
			port[n].fb = old.fb;
			port[n].fbu = old.fbu;
		}
		port[n].slot = -1;
		port[n].tfd = TFD_NO_DRIVE;
		port[n].sig = 0xFFFFFFFFu;
		link_up(n,true);
	}
	update_irq();
}

/* ---- commands ---- */

/* data between the drive and the memory areas of the PRDT */
void AHCI::move(unsigned int n,uint8_t *buf,size_t len,bool to_memory) {
	AHCI_Port &p = port[n];
	uint32_t bits = 0;

	while (len != 0) {
		if (p.entry >= p.entries) {
			/* the rest is lost, the command goes on */
			if (!to_memory) memset(buf,0,len);
			bits |= PIS_OFS;
			break;
		}
		const uint64_t e = p.table + 0x80u + p.entry * 16u;
		const uint32_t w = physdev_readd((PhysPt64)(e + 12u));
		const uint32_t size = (w & 0x3FFFFFu) + 1u;
		uint64_t a = ((uint64_t)physdev_readd((PhysPt64)(e + 4u)) << 32u) | (physdev_readd((PhysPt64)e) & ~1u);
		a += p.entry_pos;

		uint32_t k = size - p.entry_pos;
		if (k > len) k = (uint32_t)len;
		uint32_t i = 0;
		if (to_memory) {
			for (;i + 4u <= k;i += 4) physdev_writed((PhysPt64)(a + i),host_readd(buf + i));
			for (;i < k;i++) physdev_writeb((PhysPt64)(a + i),buf[i]);
			if (a + k <= 0x100000000ull) MEM_CodeWritten((PhysPt)a,k); /* code may have been loaded here */
		}
		else {
			for (;i + 4u <= k;i += 4) host_writed(buf + i,physdev_readd((PhysPt64)(a + i)));
			for (;i < k;i++) buf[i] = physdev_readb((PhysPt64)(a + i));
		}
		buf += k;
		len -= k;
		p.bytes += k;
		p.entry_pos += k;
		if (p.entry_pos >= size) {
			p.entry_pos = 0;
			p.entry++;
			if (w & 0x80000000u) bits |= PIS_DPS;
		}
	}
	p.moving_is = bits;
}

/* the port has an error, the guest has to stop and restart it */
void AHCI::fail(AHCI_Port &p) {
	p.halted = true;
	p.slot = -1;
}

/* give the drive a command: a new one, or one from its queue */
void AHCI::start(unsigned int n,unsigned int slot,const uint8_t *fis,bool queued) {
	AHCI_Port &p = port[n];
	const uint64_t h = header(p,slot);

	p.slot = (int32_t)slot;
	p.queued = queued;
	p.pio = p.moving = false;
	p.table = ((uint64_t)physdev_readd((PhysPt64)(h + 12u)) << 32u) | (physdev_readd((PhysPt64)(h + 8u)) & ~0x7Fu);
	p.entries = physdev_readd((PhysPt64)h) >> 16u;
	p.entry = p.entry_pos = p.bytes = 0;
	if (!queued) p.tfd |= 0x80u;
	IDE_SATA_Command(n,fis);
}

/* the next command of the list. False if there is nothing to do */
bool AHCI::fetch(unsigned int n) {
	AHCI_Port &p = port[n];

	if (!ready(p) || p.halted || !bm_enabled) return false;

	if (p.ci != 0 && !(p.tfd & 0x88u)) {
		unsigned int slot = p.next_slot;
		while (!(p.ci & (1u << slot))) slot = (slot + 1u) % AHCI_SLOTS;

		const uint64_t h = header(p,slot);
		const uint32_t opt = physdev_readd((PhysPt64)h);
		const uint64_t t = ((uint64_t)physdev_readd((PhysPt64)(h + 12u)) << 32u) | (physdev_readd((PhysPt64)(h + 8u)) & ~0x7Fu);
		uint8_t fis[20];
		for (unsigned int i=0;i < 20;i += 4) host_writed(fis + i,physdev_readd((PhysPt64)(t + i)));

		if (fis[0] != 0x27 || (opt & 0x1Fu) < 2u) {
			LOG(LOG_MISC,LOG_WARN)("AHCI: port %u slot %u has no command frame (type %02Xh)",n,slot,fis[0]);
			interrupt(p,PIS_IFS);
			fail(p);
			return false;
		}

		if (fis[1] & 0x80u) {
			if (IDE_SATA_IsQueued(n,fis)) {
				/* the drive takes the command and can take the next one */
				p.next_slot = (slot + 1u) % AHCI_SLOTS;
				p.ci &= ~(1u << slot);
				p.sact |= 1u << slot;
				memcpy(p.frame[slot],fis,20);
				if (p.queue_len < AHCI_SLOTS) p.queue[p.queue_len++] = (uint8_t)slot;
				post_accepted(p,fis);
				return true;
			}
			if (p.queue_len == 0 && p.slot < 0) {
				p.next_slot = (slot + 1u) % AHCI_SLOTS;
				start(n,slot,fis,false);
				return true;
			}
			/* another command has to wait for the queued ones */
		}
		else if (p.slot < 0) {
			/* the Device Control register: software reset */
			p.next_slot = (slot + 1u) % AHCI_SLOTS;
			p.ci &= ~(1u << slot);
			if (fis[15] & 0x04u) p.in_reset = true;
			else if (p.in_reset) {
				p.in_reset = false;
				p.queue_len = 0;
				IDE_SATA_Reset(n,false);
				signature(n);
			}
			return true;
		}
	}

	if (p.queue_len != 0 && p.slot < 0) {
		const unsigned int slot = p.queue[0];
		p.queue_len--;
		memmove(p.queue,p.queue + 1,p.queue_len);
		start(n,slot,p.frame[slot],true);
		return true;
	}
	return false;
}

/* the drive is done with the command */
void AHCI::finish(unsigned int n) {
	AHCI_Port &p = port[n];
	const unsigned int slot = (unsigned int)p.slot;
	SATARegisters r;

	IDE_SATA_Registers(n,r);
	const bool error = (r.status & 0x21u) != 0;

	if (p.queued) {
		if (error) {
			IDE_SATA_QueuedError(n,slot);
			post_bits(n,0,r.status,r.error);
			fail(p);
			interrupt(p,PIS_TFES);
		}
		else {
			post_bits(n,1u << slot,r.status,0);
			p.slot = -1;
			interrupt(p,PIS_SDBS);
		}
		return;
	}

	physdev_writed((PhysPt64)(header(p,slot) + 4u),p.bytes);
	/* the last data block of a PIO command to the host was the end of it, there is no other frame */
	const bool quiet = p.pio && !error;
	if (!quiet) post_registers(n,true);
	if (error) {
		fail(p);
		interrupt(p,PIS_TFES);
	}
	else {
		p.ci &= ~(1u << slot);
		p.slot = -1;
		if (!quiet) interrupt(p,PIS_DHRS);
	}
}

void AHCI::pump(unsigned int n) {
	AHCI_Port &p = port[n];

	for (;;) {
		if (p.slot < 0) {
			if (!fetch(n)) return;
			continue;
		}
		if (p.queued) { while (fetch(n)) {} } /* the drive takes more of them meanwhile */

		uint8_t *buf;
		size_t len;
		SATAPhase phase = IDE_SATA_Phase(n,buf,len);

		if (p.moving) {
			const double left = p.moved_at - PIC_FullIndex();
			if (left > 0.0005) {
				kick(n,left); /* this event was for something else */
				return;
			}
			p.moving = false;
			SATARegisters r;
			IDE_SATA_Registers(n,r);
			const bool pio = !r.dma && !p.queued,in = phase == SATAPhase::DataIn;
			/* there is no interrupt for the first block to the drive */
			const bool irq_bit = in || p.bytes > p.moving_len;
			const uint8_t status = r.status;
			if (phase == SATAPhase::DataIn || phase == SATAPhase::DataOut) IDE_SATA_DataDone(n);
			if (p.moving_is != 0) interrupt(p,p.moving_is);
			if (pio) {
				const SATAPhase next = IDE_SATA_Phase(n,buf,len);
				IDE_SATA_Registers(n,r);
				/* between two blocks the drive is busy */
				post_pio(n,in,irq_bit,p.moving_len,status,next == SATAPhase::Idle ? r.status : 0x80);
				p.pio = in && next == SATAPhase::Idle && IDE_SATA_Type(n) == SATADrive::Disk;
				if (p.pio) {
					/* the command is over with this: the guest may look at PxCI in the interrupt */
					finish(n);
				}
				if (irq_bit) interrupt(p,PIS_PSS);
			}
			continue;
		}

		switch (phase) {
			case SATAPhase::Busy:
				return;
			case SATAPhase::Packet: {
				uint8_t cdb[12];
				for (unsigned int i=0;i < 12;i += 4) host_writed(cdb + i,physdev_readd((PhysPt64)(p.table + 0x40u + i)));
				post_pio(n,false,false,12,0x58,0x80);
				IDE_SATA_Packet(n,cdb);
				break;
			}
			case SATAPhase::DataIn:
			case SATAPhase::DataOut: {
				move(n,buf,len,phase == SATAPhase::DataIn);
				const double ms = IDE_SATA_TransferTime(n,len);
				p.moving = true;
				p.moving_len = (uint32_t)len;
				p.moved_at = PIC_FullIndex() + ms;
				kick(n,ms);
				return;
			}
			case SATAPhase::Idle:
				finish(n);
				break;
		}
	}
}

void AHCI::event(unsigned int n) {
	if (n >= ports || in_pump) return;
	in_pump = true;
	pump(n);
	in_pump = false;
}

static void AHCI_Event(Bitu n) {
	if (ahci != NULL) ahci->event((unsigned int)n);
}

/* ---- registers ---- */

uint32_t AHCI::port_read(unsigned int n,unsigned int reg) {
	const AHCI_Port &p = port[n];

	switch (reg) {
		case 0x00: return p.clb;
		case 0x04: return p.clbu;
		case 0x08: return p.fb;
		case 0x0C: return p.fbu;
		case 0x10: return port_is(p);
		case 0x14: return p.ie;
		case 0x18: return p.cmd | PCMD_SUD | PCMD_POD | ((p.cmd & PCMD_FRE) ? PCMD_FR : 0u) | (ready(p) ? PCMD_CR : 0u) |
				((p.slot >= 0 && !p.queued) ? ((uint32_t)p.slot << 8u) : (((p.next_slot + 31u) % AHCI_SLOTS) << 8u));
		case 0x20: return p.tfd;
		case 0x24: return p.sig;
		case 0x28: /* PxSSTS: link active at 3 Gbps, or the 1.5 Gbps the guest asked for */
			if (p.link == 3) return 0x103u | (((p.sctl & 0xF0u) == 0x10u) ? 0x10u : 0x20u);
			return (p.sctl & 0xFu) == 4u ? 4u : p.link;
		case 0x2C: return p.sctl;
		case 0x30: return p.serr;
		case 0x34: return p.sact;
		case 0x38: return p.ci;
		default: return 0;
	}
}

void AHCI::port_write(unsigned int n,unsigned int reg,uint32_t v,uint32_t mask) {
	AHCI_Port &p = port[n];
	const auto set = [&](uint32_t &r,uint32_t writable) { r = (r & ~(mask & writable)) | (v & mask & writable); };

	v &= mask;
	switch (reg) {
		case 0x00: set(p.clb,0xFFFFFC00u); break;
		case 0x04: set(p.clbu,0xFFFFFFFFu); break;
		case 0x08: set(p.fb,0xFFFFFF00u); break;
		case 0x0C: set(p.fbu,0xFFFFFFFFu); break;
		case 0x10: p.is &= ~(v & PIS_WRITE_CLEARS); break;
		case 0x14: set(p.ie,PIS_ENABLES); update_irq(); break;
		case 0x18: {
			const uint32_t old = p.cmd;
			set(p.cmd,PCMD_WRITABLE);
			if ((v & PCMD_CLO) && !(old & PCMD_ST)) p.tfd &= ~0x88u;
			if ((old & PCMD_ST) && !(p.cmd & PCMD_ST)) stop(n);
			if (!(old & PCMD_FRE) && (p.cmd & PCMD_FRE) && p.sig_frame) signature(n);
			if (!(old & PCMD_ST) && (p.cmd & PCMD_ST)) kick(n);
			break;
		}
		case 0x2C: {
			const uint32_t old = p.sctl & 0xFu;
			set(p.sctl,0x00000FFFu);
			const uint32_t det = p.sctl & 0xFu;
			if (det == old) break;
			if (det == 1 || det == 4) {
				if (p.link == 3) p.serr |= SERR_DIAG_N;
				link_down(n);
			}
			else if (det == 0) link_up(n,true);
			update_irq();
			break;
		}
		case 0x30: p.serr &= ~v; break;
		case 0x34: if (p.cmd & PCMD_ST) p.sact |= v; break;
		case 0x38:
			if (p.cmd & PCMD_ST) {
				p.ci |= v;
				kick(n);
			}
			break;
		default: break;
	}
}

uint32_t AHCI::read(unsigned int off) {
	if (off >= 0x100u) {
		const unsigned int n = (off - 0x100u) / 0x80u;
		return n < ports ? port_read(n,off & 0x7Fu) : 0;
	}
	switch (off) {
		case 0x00: /* CAP: 64-bit addresses, NCQ, command list override, AHCI only, 3 Gbps, PIO blocks, 32 slots */
			return 0xC1000000u | 0x00200000u | 0x00040000u | 0x00008000u | ((AHCI_SLOTS - 1u) << 8u) | (ports - 1u);
		case 0x04: return ghc;
		case 0x08: return is;
		case 0x0C: return (1u << ports) - 1u;
		case 0x10: return 0x00010200u;
		default: return 0;
	}
}

void AHCI::write(unsigned int off,uint32_t v,uint32_t mask) {
	if (off >= 0x100u) {
		const unsigned int n = (off - 0x100u) / 0x80u;
		if (n < ports) port_write(n,off & 0x7Fu,v,mask);
		return;
	}
	v &= mask;
	switch (off) {
		case 0x04:
			if (v & GHC_HR) {
				reset(false);
				return;
			}
			ghc = (ghc & ~(mask & GHC_IE)) | (v & GHC_IE);
			update_irq();
			break;
		case 0x08:
			is &= ~v;
			update_irq(true);
			break;
		default: break;
	}
}

/* ---- memory mapped I/O ---- */

class AHCI_PageHandler : public PageHandler {
public:
	AHCI_PageHandler() : PageHandler(PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override { return (uint8_t)rd(addr); }
	uint16_t readw(PhysPt addr) override {
		return (addr & 3u) == 3u ? (uint16_t)(readb(addr) | (readb(addr + 1u) << 8u)) : (uint16_t)rd(addr);
	}
	uint32_t readd(PhysPt addr) override {
		return (addr & 3u) ? (uint32_t)(readw(addr) | ((uint32_t)readw(addr + 2u) << 16u)) : rd(addr);
	}
	void writeb(PhysPt addr,uint8_t val) override { wr(addr,val,0xFFu); }
	void writew(PhysPt addr,uint16_t val) override {
		if ((addr & 3u) == 3u) { writeb(addr,(uint8_t)val); writeb(addr + 1u,(uint8_t)(val >> 8u)); }
		else wr(addr,val,0xFFFFu);
	}
	void writed(PhysPt addr,uint32_t val) override {
		if (addr & 3u) { writew(addr,(uint16_t)val); writew(addr + 2u,(uint16_t)(val >> 16u)); }
		else wr(addr,val,0xFFFFFFFFu);
	}
private:
	static uint32_t rd(PhysPt addr) {
		const unsigned int off = (unsigned int)addr & (AHCI_BAR_SIZE - 1u);
		return ahci != NULL ? (ahci->read(off & ~3u) >> ((off & 3u) * 8u)) : 0xFFFFFFFFu;
	}
	static void wr(PhysPt addr,uint32_t v,uint32_t mask) {
		const unsigned int off = (unsigned int)addr & (AHCI_BAR_SIZE - 1u),sh = (off & 3u) * 8u;
		if (ahci != NULL) ahci->write(off & ~3u,v << sh,mask << sh);
	}
};

static AHCI_PageHandler ahci_page_handler;

static PageHandler *AHCI_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return (ahci != NULL) ? &ahci_page_handler : NULL;
}

void AHCI::install_mem(void) {
	if (mem_cb == MEM_Callout_t_none) mem_cb = MEM_AllocateCallout(MEM_TYPE_PCI);
	if (mem_cb == MEM_Callout_t_none) return;

	MEM_CalloutObject *cb = MEM_GetCallout(mem_cb);
	if (cb == NULL) return;
	cb->Uninstall();
	if (mem_enabled && membase != 0)
		cb->Install(membase >> 12u,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(AHCI_BAR_SIZE >> 12u)),AHCI_MemCallout);
	MEM_PutCallout(cb);
	PAGING_ClearTLB();
}

AHCI::~AHCI() {
	PIC_RemoveEvents(AHCI_Event);
	if (irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AHCI,false);
	if (mem_cb != MEM_Callout_t_none) MEM_FreeCallout(mem_cb);
}

/* ---- PCI ---- */

class PCI_AHCI_Device : public PCI_Device {
public:
	PCI_AHCI_Device() : PCI_Device(0x8086,0x2922) {
		config[0x08] = 0x02;			/* revision */
		config[0x09] = 0x01;			/* class 010601h: Serial ATA, AHCI */
		config[0x0A] = 0x06;
		config[0x0B] = 0x01;
		config[0x0E] = 0x00;			/* header type */
		host_writew(config_writemask+0x04,0x0406);
		config_writemask[0x0C] = 0xFF;		/* cache line size, no function */
		host_writed(config_writemask+0x24,~(uint32_t)(AHCI_BAR_SIZE - 1u));
		host_writew(config+0x2C,0xD05B);	/* subsystem */
		host_writew(config+0x2E,0x0002);
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x01;			/* INTA# */
		config[0x90] = 0x40;			/* MAP: AHCI mode */
		config[0x06] = 0x10;			/* there is a list of capabilities */
		config[0x34] = 0x80;
		config[0x80] = 0x05;			/* message signaled interrupts: one message, 32-bit address */
		config_writemask[0x82] = 0x71;
		host_writed(config_writemask+0x84,0xFFFFFFFCu);
		host_writew(config_writemask+0x88,0xFFFF);
		host_writew(config_writemask+0x92,0x003F); /* PCS: port enables */
	}
	~PCI_AHCI_Device();
	/* as a BIOS leaves it */
	void BIOSConfigure(uint32_t membase,unsigned int irq,unsigned int ports) {
		host_writew(config+0x04,0x0006);	/* memory space and bus master enabled */
		host_writed(config+0x24,membase);
		config[0x3C] = (uint8_t)irq;		/* interrupt line, as the BIOS routed PIRQA# */
		config[0x82] = 0x00;			/* no messages */
		host_writed(config+0x84,0);
		host_writew(config+0x88,0);
		host_writew(config+0x92,(uint16_t)((1u << ports) - 1u));
		config_changed();
	}
	bool config_saved_elsewhere() const override { return true; } /* component "AHCI" */
	void config_written(uint8_t regnum,Bitu iolen) override {
		if (config_touches(regnum,iolen,0x04,0x05) || config_touches(regnum,iolen,0x24,0x27) ||
			config_touches(regnum,iolen,0x82,0x89)) config_changed();
	}
	bool has_msi(void) const { return (config[0x06] & 0x10) != 0 && (config[0x82] & 0x01) != 0; }
	void config_changed(void) {
		if (ahci == NULL) return;
		const uint32_t a = host_readd(config+0x24) & ~(uint32_t)(AHCI_BAR_SIZE - 1u);
		const bool mem = (config[0x04] & 0x02) != 0;
		const bool intx = (config[0x05] & 0x04) == 0;
		const bool bm = (config[0x04] & 0x04) != 0;
		const bool msi = has_msi();
		ahci->msi_address = host_readd(config+0x84);
		ahci->msi_data = host_readw(config+0x88);
		if (intx != ahci->intx_enabled || bm != ahci->bm_enabled || msi != ahci->msi) {
			ahci->intx_enabled = intx;
			ahci->bm_enabled = bm;
			if (msi != ahci->msi) LOG(LOG_PCI,LOG_DEBUG)("AHCI: message signaled interrupts %s",msi ? "on" : "off");
			ahci->msi = msi;
			ahci->update_irq();
		}
		if (a != ahci->membase || mem != ahci->mem_enabled) {
			ahci->membase = a;
			ahci->mem_enabled = mem;
			ahci->install_mem();
		}
	}
};

/* the PCI bus emulation owns it */
static PCI_AHCI_Device *ahci_pci = NULL;

PCI_AHCI_Device::~PCI_AHCI_Device() {
	ahci_pci = NULL;
}

/* ---- configuration ---- */

unsigned int SATA_Ports(void) {
	return ahci != NULL ? ahci->ports : 0;
}

int SATA_ParsePort(const std::string &s) {
	return (s.size() == 1 && s[0] >= '0' && s[0] < '0' + SATA_MAX_PORTS && (unsigned int)(s[0] - '0') < SATA_Ports()) ? s[0] - '0' : -1;
}

static void AHCI_Destroy(void) {
	if (ahci == NULL) return;
	IDE_SATA_DestroyPorts();
	delete ahci;
	ahci = NULL;
}

/* like the IDE and SCSI controllers: set up again at a reset, but a guest system that is booted or reboots keeps its drives */
static void AHCI_OnReset(Section *sec) {
	static uint32_t membase = 0;

	(void)sec;
	if ((bootguest || (use_quick_reboot && !bootvm)) && bootdrive >= 0) {
		if (ahci != NULL) {
			ahci->reset(true);
			/* the guest may have moved it */
			if (ahci_pci != NULL) ahci_pci->BIOSConfigure(membase,ahci->irq,ahci->ports);
		}
		return;
	}
	AHCI_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("sata"));
	if (section == NULL || std::string(section->Get_string("type")) != "ich9") return;
	if (IS_PC98_ARCH) {
		LOG_MSG("AHCI: the SATA controller is not available in PC-98 mode");
		return;
	}
	if (!has_pcibus_enable()) {
		LOG_MSG("AHCI: the SATA controller needs the PCI bus ([dosbox] enable pci bus=true)");
		return;
	}
	membase = (uint32_t)section->Get_hex("membase") & ~(uint32_t)(AHCI_BAR_SIZE - 1u);
	if (membase < 0x1000000u) {
		LOG_MSG("AHCI: membase is too low, using F0100000h");
		membase = 0xF0100000u;
	}
	membase = MEM_DeviceBaseOutsideRAM("AHCI",membase);
	const unsigned int irq = (unsigned int)section->Get_int("irq");
	const unsigned int ports = (std::min)((std::max)((unsigned int)section->Get_int("ports"),1u),(unsigned int)SATA_MAX_PORTS);

	if (ahci_pci == NULL) {
		PCI_AHCI_Device *d = new PCI_AHCI_Device();
		/* a slot of its own, see AC97_OnPowerOn() */
		if (RegisterPCIDevice(d,0,AHCI_PCI_SLOT) < 0) {
			delete d;
			return;
		}
		ahci_pci = d;
	}
	ahci = new AHCI(membase,irq,ports);
	IDE_SATA_CreatePorts(section,ahci,ports);
	ahci->reset(true);
	ahci_pci->BIOSConfigure(membase,irq,ports);
	LOG_MSG("AHCI: Intel ICH9 SATA controller with %u port%s at memory %08lXh IRQ %u",ports,ports == 1 ? "" : "s",(unsigned long)membase,irq);
}

static void AHCI_ShutDown(Section *sec) {
	(void)sec;
	AHCI_Destroy();
}

void AHCI_Init() {
	AddExitFunction(AddExitFunctionFuncPair(AHCI_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(AHCI_OnReset));
}

/* ---- save states: the controller. The drives are in the state of the IDE devices, the events and the IRQ line in the
 * PIC's. ---- */

void *AHCI_Event_PIC_Event = (void*)((uintptr_t)AHCI_Event);

namespace {
class SerializeAHCI : public SerializeGlobalPOD {
public:
	SerializeAHCI() : SerializeGlobalPOD("AHCI") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	template <class S,class T> static void v(S &s,T &x) { s(&x,sizeof(x)); }
	template <class S> static void flag(S &s,bool &x) {
		uint8_t b = x ? 1 : 0;
		s(&b,sizeof(b));
		x = b != 0;
	}
	template <class S> static void state(S &s) {
		s(ahci_pci->config,256);
		v(s,ahci->ghc); v(s,ahci->is);
		flag(s,ahci->irq_raised);
		for (unsigned int n=0;n < ahci->ports;n++) {
			AHCI_Port &p = ahci->port[n];
			v(s,p.clb); v(s,p.clbu); v(s,p.fb); v(s,p.fbu); v(s,p.is); v(s,p.ie); v(s,p.cmd); v(s,p.tfd); v(s,p.sig);
			v(s,p.sctl); v(s,p.serr); v(s,p.sact); v(s,p.ci); v(s,p.link);
			v(s,p.slot); flag(s,p.queued); flag(s,p.pio); flag(s,p.moving); v(s,p.moved_at); v(s,p.moving_len); v(s,p.moving_is); flag(s,p.halted);
			flag(s,p.in_reset); flag(s,p.sig_frame);
			v(s,p.table); v(s,p.entries); v(s,p.entry); v(s,p.entry_pos); v(s,p.bytes);
			v(s,p.queue); v(s,p.queue_len); v(s,p.frame); v(s,p.next_slot);
		}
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
		const uint8_t head[2] = { version, (uint8_t)((ahci != NULL && ahci_pci != NULL) ? ahci->ports : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (!head[1]) return;
		Out o = { stream };
		state(o);
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[2] = { 0, 0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (!stream || head[0] != version) {
			LOG_MSG("AHCI: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			return;
		}
		if (head[1] != ((ahci != NULL && ahci_pci != NULL) ? ahci->ports : 0)) {
			LOG_MSG("AHCI: the save state has a SATA controller with %u ports, this machine has %u. State not loaded",(unsigned int)head[1],SATA_Ports());
			return;
		}
		if (!head[1]) return;
		In i = { stream };
		state(i);
		for (unsigned int n=0;n < ahci->ports;n++) {
			AHCI_Port &p = ahci->port[n];
			if (p.slot >= (int32_t)AHCI_SLOTS || p.queue_len > AHCI_SLOTS) stream.setstate(std::ios::failbit);
			for (unsigned int q=0;q < AHCI_SLOTS;q++) p.queue[q] %= AHCI_SLOTS;
			p.next_slot %= AHCI_SLOTS;
		}
		if (!stream) {
			LOG_MSG("AHCI: the save state is damaged, the controller is reset");
			ahci->reset(true);
		}
		PIC_RestoreIRQLine(ahci->irq,PIC_LINE_AHCI,ahci->irq_raised);
		ahci->bm_enabled = (ahci_pci->config[0x04] & 0x04) != 0;
		ahci->msi = ahci_pci->has_msi();
		ahci->msi_sent = ahci->msi && ahci->bm_enabled && ahci->interrupting(); /* the message was sent before */
		ahci_pci->config_changed();
	}
} dummy_ahci;
}
