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

/* ASPI manager (Advanced SCSI Programming Interface) for DOS programs, in place of Adaptec's ASPI4DOS.SYS or
 * ASPI2DOS.SYS. The interface is the one of Adaptec's "ASPI for DOS Specification"; where that leaves something open,
 * this does what ASPI4DOS.SYS 3.22 does (src/tools/scsitest, --test aspi compares them).
 *
 * A program opens the device SCSIMGR$ and reads the address of the entry point with IOCTL. It calls that with the
 * address of a SCSI request block (SRB) on the stack. A SCSI command goes to the emulated drive without the registers of
 * the emulated card (scsi.cpp), so this works with every card, and the call returns at once. When the command is done,
 * its status is written into the SRB, and if the program wants it, its post routine is called from the interrupt of the
 * card.
 *
 * WINASPI.DLL, the interface for Windows 3.x programs, runs the code of the DOS driver in protected mode. That is not in the
 * specification, but the same in Adaptec's drivers:
 *   - IOCTL returns a fifth byte, the number of host adapters
 *   - SRB command 7Fh returns the offsets of routines for protected mode in the segment of the entry point: calls (with the
 *     SRB at ES:DI), interrupt (returns AX=0 if it was one of the card), start (SI:DI is a routine of the DLL that calls the
 *     post routines of the programs), end. The DLL has a code selector for the segment, and takes the interrupt itself.
 *   - when Windows starts, the driver gives it the path of VASPID.386, the virtual device driver for enhanced mode. It has
 *     the interrupt go to the virtual machine of the Windows programs.
 * In protected mode the addresses in the SRB are selectors and offsets.
 *
 * A DOS program in a window of Windows in enhanced mode has a virtual machine of its own, and the interrupt comes in the one
 * of the Windows programs. The post routine is called in the right one with INT 2Fh AX=1685h, as in Adaptec's drivers.
 *
 * The SRB and the data can be anywhere in the memory that the program sees (EMS, upper memory, a virtual machine of
 * Windows). They are written later, when other memory may be there: the physical addresses are taken at the time of the
 * call, as the drivers of bus master cards do. */

#include "config.h"

#if !defined(OSFREE)

#include <algorithm>
#include <deque>
#include <string>
#include <vector>

#include "dosbox.h"
#include "callback.h"
#include "control.h"
#include "cpu.h"
#include "dos_inc.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "regs.h"
#include "scsi.h"
#include "setup.h"


namespace {

enum {
	OFS_HEADER = 0x00,		/* device header */
	OFS_STRATEGY = 0x14,
	OFS_INTERRUPT = 0x1C,
	OFS_ENTRY = 0x24,		/* the entry point of ASPI */
	OFS_ISR = 0x44,			/* interrupt routine of the card */
	OFS_SWITCHED = 0x94,		/* called in another virtual machine */
	OFS_PM_ENTRY = 0xA0,		/* for WINASPI.DLL in protected mode: calls, interrupt, start, end */
	OFS_PM_ISR = 0xA8,
	OFS_PM_START = 0xE0,
	OFS_PM_END = 0xE8,
	OFS_CHAIN = 0xF0,		/* the interrupt routine that was there before */
	OFS_STARTUP = 0xF4,		/* Windows startup information */
	OFS_VXD = 0x110,		/* path of VASPID.386 */
	VXD_SIZE = 0x50,
	DRIVER_SIZE = 0x160
};

/* commands of an SRB */
enum { CMD_ADAPTER = 0,CMD_TYPE,CMD_EXECUTE,CMD_ABORT,CMD_RESET,CMD_PARAMETERS,CMD_DRIVE_INFO,CMD_PROTECTED_MODE = 0x7F };

/* SRB status */
enum {
	SS_PENDING = 0x00,
	SS_DONE = 0x01,
	SS_ABORTED = 0x02,
	SS_ERROR = 0x04,
	SS_INVALID = 0x80,
	SS_NO_ADAPTER = 0x81,
	SS_NO_DEVICE = 0x82
};

/* host adapter status */
enum { HS_OK = 0x00,HS_SELECTION_TIMEOUT = 0x11,HS_RUN = 0x12,HS_PHASE = 0x14 };

/* features in the extended host adapter inquiry. 01h would be scatter/gather: Adaptec's drivers for DOS do not have it. */
enum { FEATURE_RESIDUAL = 0x02 };

/* SRB flags */
enum { FLAG_POST = 0x01,FLAG_LINK = 0x02,FLAG_RESIDUAL = 0x04,FLAG_TO_HOST = 0x08,FLAG_TO_TARGET = 0x10,FLAG_NO_DATA = 0x18 };

const unsigned int	SRB_CDB = 0x40;
const unsigned int	MAX_CDB = 12;
const uint32_t		MAX_DATA = 0x100000;	/* what a real mode program can address */
const unsigned int	MAX_LINKED = 64;
const double		SELECTION_TIMEOUT_MS = 250.0;
const unsigned int	EVENT_IRQ = SCSI_MAX_TARGETS;	/* raise the interrupt again */

/* A piece of memory as the program sees it now, by its physical pages */
struct Memory {
	uint32_t		first = 0;	/* offset in the first page */
	uint32_t		len = 0;
	std::vector<uint32_t>	pages;		/* physical page numbers */

	/* reads from the memory: a page that is not present is brought in now */
	void Take(LinearPt at,uint32_t bytes) {
		first = at & 0xFFFu;
		len = bytes;
		pages.clear();
		if (bytes == 0) return;
		for (LinearPt p = at & ~0xFFFu;p <= at + bytes - 1u;p += 0x1000u) {
			mem_readb((std::max)(p,at));
			pages.push_back((uint32_t)(PAGING_GetPhysicalAddress64(p) >> 12u));
		}
	}
	PhysPt64 Address(uint32_t ofs) const {
		return ((PhysPt64)pages[(first + ofs) >> 12u] << 12u) | ((first + ofs) & 0xFFFu);
	}
	void Write(uint32_t ofs,const uint8_t *p,size_t n) const {
		while (n > 0 && ofs < len) {
			const PhysPt64 a = Address(ofs);
			const uint32_t k = (std::min)((uint32_t)(0x1000u - (a & 0xFFFu)),(uint32_t)(std::min)(n,(size_t)(len - ofs)));
			for (uint32_t i=0;i < k;i++) physdev_writeb(a + i,p[i]);
			MEM_CodeWritten((PhysPt)a,k); /* code may have been loaded there */
			ofs += k; p += k; n -= k;
		}
	}
	void Read(uint32_t ofs,uint8_t *p,size_t n) const {
		for (size_t i=0;i < n && ofs + i < len;i++) p[i] = physdev_readb(Address(ofs + (uint32_t)i));
	}
};

struct Request {
	RealPt		srb = 0;
	Memory		block;			/* the SRB, with the command and the sense data */
	uint8_t		cmd = 0,flags = 0,id = 0,lun = 0,senselen = 0,cdblen = 0;
	RealPt		post = 0;
	uint8_t		cdb[MAX_CDB] = {};
	Memory		data;
	uint32_t	moved = 0;
	uint8_t		overrun = 0;		/* the target had more data than there was room for */
	uint8_t		moving = 0;		/* waits for the time that the data need on the bus */
	uint8_t		no_target = 0;
	uint8_t		pm = 0;			/* from protected mode */
	uint16_t	vm = 0;			/* virtual machine of Windows, 0 without Windows */
};

struct Post {
	RealPt		srb;
	RealPt		routine;
	uint16_t	vm;			/* where the routine is */
	bool		asked;			/* Windows has been asked to switch to that virtual machine */
};

class ASPI : public SCSIDirectUser {
public:
	ASPI();
	~ASPI();

	void Strategy(void) { device_request = RealMake(SegValue(es),reg_bx); }
	void Interrupt(void);
	void Entry(void);
	void IRQEnter(bool pm);
	void IRQNext(bool pm);
	void PMEntry(void);
	void PMStart(void);
	void NeedVM(void);
	void Switched(void);
	bool Multiplex(void);
	void WindowsStart(bool enhanced);
	void Event(unsigned int id) override;

	bool Save(std::ostream &f);
	bool Load(std::istream &f);

private:
	uint16_t		seg;
	uint16_t		return_ofs;		/* where the post routines return to */
	uint16_t		pm_return_ofs;
	CALLBACK_HandlerObject	cb_strategy,cb_interrupt,cb_entry,cb_enter,cb_next,cb_pm_entry,cb_pm_enter,cb_pm_next,cb_pm_start,
				cb_need_vm,cb_switched;
	RealPt			device_request = 0;
	std::deque<Request>	queue[SCSI_MAX_TARGETS]; /* the first one is with the drive */
	std::deque<Post>	posts[2];		/* for real mode, protected mode */
	bool			windows = false;	/* in enhanced mode, with virtual machines */
	uint16_t		switch_vm = 0;		/* the last one that Windows was asked for */
	RealPt			pm_post = 0;		/* the routine of the DLL that calls post routines */
	PhysPt			out_a0[2];		/* OUT A0h,AL in the interrupt routines */
	bool			hooked = false;
	SCSIDirectCard		card;

	PhysPt Mem(unsigned int ofs) const { return PhysMake(seg,(uint16_t)ofs); }
	static LinearPt Linear(RealPt a,bool pm);
	void Call(RealPt srb,bool pm,uint16_t vm);
	bool Take(RealPt srb,Request &r,bool pm);
	void Queue(Request &r);
	void Start(unsigned int id);
	void Finish(unsigned int id,uint8_t status,uint8_t host,uint8_t target);
	void Done(Request &r,uint8_t status,uint8_t host,uint8_t target);
	void Abort(PhysPt64 srb);
	void HookIRQ(void);
	static uint8_t Vector(unsigned int irq) { return (uint8_t)(irq < 8 ? 0x08 + irq : 0x68 + irq); }
};

ASPI *aspi = NULL;

Bitu ASPI_Strategy(void)	{ if (aspi) aspi->Strategy(); return CBRET_NONE; }
Bitu ASPI_Interrupt(void)	{ if (aspi) aspi->Interrupt(); return CBRET_NONE; }
Bitu ASPI_Entry(void)		{ if (aspi) aspi->Entry(); return CBRET_NONE; }
Bitu ASPI_Enter(void)		{ if (aspi) aspi->IRQEnter(false); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu ASPI_Next(void)		{ if (aspi) aspi->IRQNext(false); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu ASPI_PMEntry(void)		{ if (aspi) aspi->PMEntry(); return CBRET_NONE; }
Bitu ASPI_PMEnter(void)		{ if (aspi) aspi->IRQEnter(true); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu ASPI_PMNext(void)		{ if (aspi) aspi->IRQNext(true); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu ASPI_PMStart(void)		{ if (aspi) aspi->PMStart(); return CBRET_NONE; }
Bitu ASPI_NeedVM(void)		{ if (aspi) aspi->NeedVM(); else SETFLAGBIT(ZF,true); return CBRET_NONE; }
Bitu ASPI_Switched(void)	{ if (aspi) aspi->Switched(); return CBRET_NONE; }
bool ASPI_Multiplex(void)	{ return aspi != NULL && aspi->Multiplex(); }

ASPI::ASPI() {
	card = SCSI_DirectCard();

	cb_strategy.Allocate(ASPI_Strategy,"ASPI SCSIMGR$ strategy");
	cb_interrupt.Allocate(ASPI_Interrupt,"ASPI SCSIMGR$ interrupt");
	cb_entry.Allocate(ASPI_Entry,"ASPI entry point");
	cb_enter.Allocate(ASPI_Enter,"ASPI SCSI card IRQ");
	cb_next.Allocate(ASPI_Next,"ASPI next post routine");
	cb_pm_entry.Allocate(ASPI_PMEntry,"ASPI protected mode entry point");
	cb_pm_enter.Allocate(ASPI_PMEnter,"ASPI protected mode SCSI card IRQ");
	cb_pm_next.Allocate(ASPI_PMNext,"ASPI protected mode next post routine");
	cb_pm_start.Allocate(ASPI_PMStart,"ASPI protected mode start");
	cb_need_vm.Allocate(ASPI_NeedVM,"ASPI virtual machine");
	cb_switched.Allocate(ASPI_Switched,"ASPI after a switch of virtual machines");

	seg = DOS_GetMemory(DRIVER_SIZE/16u,"ASPI");

	PhysPt p;
	const auto emit = [&p](std::initializer_list<unsigned int> bytes) {
		for (const unsigned int b : bytes) phys_writeb(p++,(uint8_t)b);
	};
	const auto emit_callback = [&p](unsigned int cb) {
		p += (PhysPt)CALLBACK_WriteInstr(p,cb);	/* 4 bytes, or 5 with the INT3 that the KVM core needs */
	};

	for (unsigned int i=0;i < DRIVER_SIZE;i++) phys_writeb(Mem(i),0);

	p = Mem(OFS_STRATEGY); emit_callback(cb_strategy.Get_callback()); emit({0xCB}); /* RETF */
	p = Mem(OFS_INTERRUPT); emit_callback(cb_interrupt.Get_callback()); emit({0xCB});

	/* BX = the virtual machine of Windows that runs, 0 without Windows. Changes AX. */
	const auto emit_vm = [&](void) {
		emit_callback(cb_need_vm.Get_callback());	/* ZF=1: there is no Windows, BX=0 */
		emit({0x74,0x07});				/* JZ over the rest */
		emit({0xB8,0x83,0x16,0x33,0xDB,0xCD,0x2F});	/* MOV AX,1683h, XOR BX,BX, INT 2Fh */
	};

	p = Mem(OFS_ENTRY);
	emit({0x50,0x53});					/* PUSH AX BX */
	emit_vm();
	emit_callback(cb_entry.Get_callback());
	emit({0x5B,0x58,0xCB});					/* POP BX AX, RETF: the caller removes the parameters */
	if (p > Mem(OFS_ISR)) E_Exit("ASPI: code too large");

	/* The interrupt is acknowledged with instructions of the guest: in enhanced mode Windows has a virtual interrupt
	 * controller that has to see it. */
	const auto emit_eoi = [&](unsigned int n) {
		emit({0xB0,0x20});				/* MOV AL,20h */
		out_a0[n] = p;
		emit({0xE6,0xA0,0xE6,0x20});			/* OUT 0A0h,AL, OUT 20h,AL */
	};

	p = Mem(OFS_ISR);
	emit_callback(cb_enter.Get_callback());			/* ZF=1: not an interrupt of this. The flags on the stack are the old ones. */
	emit({0x75,0x05});					/* JNZ ours */
	emit({0x2E,0xFF,0x2E,OFS_CHAIN,0x00});			/* JMP FAR [CS:chain] */
	/* ours: */
	emit({0x50,0x53,0x51,0x52,0x56,0x57,0x55,0x1E,0x06});	/* PUSH AX BX CX DX SI DI BP DS ES */
	emit_eoi(0);
	const PhysPt loop = p;
	const unsigned int cbl = (unsigned int)CALLBACK_InstrLength();
	emit({0xFA,0xFC});					/* CLI, CLD */
	emit_vm();
	emit_callback(cb_next.Get_callback());			/* ZF=1: nothing to call. CF=1: in another virtual machine. Else pushes the call. */
	emit({0x74,12u + cbl});					/* JZ done */
	emit({0x72,0x06});					/* JC switch */
	emit({0xCB});						/* RETF: call the post routine */
	return_ofs = (uint16_t)(p - Mem(0));
	emit({0x83,0xC4,0x04});					/* ADD SP,4: the address of the SRB */
	emit({0xEB,(unsigned int)(loop - (p + 2u)) & 0xFFu});	/* JMP loop */
	/* switch: */
	emit({0xCD,0x2F});					/* INT 2Fh, AX=1685h */
	emit_callback(cb_switched.Get_callback());
	emit({0xEB,(unsigned int)(loop - (p + 2u)) & 0xFFu});	/* JMP loop */
	/* done: */
	emit({0x07,0x1F,0x5D,0x5F,0x5E,0x5A,0x59,0x5B,0x58,0xCF}); /* POP ES DS BP DI SI DX CX BX AX, IRET */
	if (p > Mem(OFS_SWITCHED)) E_Exit("ASPI: code too large");

	p = Mem(OFS_SWITCHED);					/* like an interrupt, in the virtual machine that it is for */
	emit({0x50,0x53,0x51,0x52,0x56,0x57,0x55,0x1E,0x06});
	emit({0xEB,(unsigned int)(loop - (p + 2u)) & 0xFFu});	/* JMP loop */
	if (p > Mem(OFS_PM_ENTRY)) E_Exit("ASPI: code too large");

	p = Mem(OFS_PM_ENTRY); emit_callback(cb_pm_entry.Get_callback()); emit({0xCB});
	p = Mem(OFS_PM_START); emit_callback(cb_pm_start.Get_callback()); emit({0xCB});
	p = Mem(OFS_PM_END); emit({0xCB});

	p = Mem(OFS_PM_ISR);					/* a far call from the interrupt routine of WINASPI.DLL */
	emit_callback(cb_pm_enter.Get_callback());
	emit({0x75,0x04});					/* JNZ ours */
	emit({0xB8,0x01,0x00,0xCB});				/* MOV AX,1, RETF: not an interrupt of this */
	/* ours: */
	emit({0x60,0x1E,0x06});					/* PUSHA, PUSH DS ES */
	emit_eoi(1);
	const PhysPt pm_loop = p;
	emit({0xFC});						/* CLD */
	emit_callback(cb_pm_next.Get_callback());
	emit({0x74,0x06});					/* JZ done */
	emit({0xCB});						/* RETF: call the routine of the DLL */
	pm_return_ofs = (uint16_t)(p - Mem(0));
	emit({0x83,0xC4,0x04});					/* ADD SP,4 */
	emit({0xEB,(unsigned int)(pm_loop - (p + 2u)) & 0xFFu}); /* JMP loop */
	/* done: */
	emit({0x07,0x1F,0x61,0x33,0xC0,0xCB});			/* POP ES DS, POPA, XOR AX,AX, RETF */
	if (p > Mem(OFS_PM_START)) E_Exit("ASPI: code too large");

	/* The device is the first one after NUL, as if CONFIG.SYS had loaded it. A driver that is loaded later comes before
	 * it, and programs find that one. */
	phys_writed(Mem(OFS_HEADER),dos_infoblock.GetDeviceChain());
	phys_writew(Mem(OFS_HEADER + 4u),DeviceAttributeFlags::CharacterDevice | DeviceAttributeFlags::SupportsIoctl);
	phys_writew(Mem(OFS_HEADER + 6u),OFS_STRATEGY);
	phys_writew(Mem(OFS_HEADER + 8u),OFS_INTERRUPT);
	for (unsigned int i=0;i < 8;i++) phys_writeb(Mem(OFS_HEADER + 10u + i),(uint8_t)"SCSIMGR$"[i]);
	dos_infoblock.SetDeviceChainStart(RealMake(seg,OFS_HEADER));

	SCSI_DirectAttach(this);
	DOS_AddMultiplexHandler(ASPI_Multiplex);
	LOG_MSG("ASPI: manager for DOS installed, %s",card.name);
}

ASPI::~ASPI() {
	DOS_DelMultiplexHandler(ASPI_Multiplex);
	SCSI_DirectIRQ(false);
	SCSI_DirectDetach();
}

/* ---- device SCSIMGR$ */

void ASPI::Interrupt(void) {
	const PhysPt req = Real2Phys(device_request);
	uint16_t status = 0x0100;			/* done */

	if (device_request == 0) return;
	switch (mem_readb(req + 2u)) {
		case 3: { /* IOCTL input: the address of the entry point */
			const PhysPt to = Real2Phys(mem_readd(req + 14u));
			const uint16_t n = (std::min)(mem_readw(req + 18u),(uint16_t)5);
			const uint32_t entry = RealMake(seg,OFS_ENTRY);
			/* the fifth byte is the number of host adapters */
			for (unsigned int i=0;i < n;i++) mem_writeb(to + i,i < 4 ? (uint8_t)(entry >> (i * 8u)) : 1);
			mem_writew(req + 18u,n);
			HookIRQ();
			break;
		}
		case 5: case 6: case 7: case 10: case 11:	/* status, flush */
		case 13: case 14:				/* open, close */
			break;
		default:
			status = 0x8103;		/* unknown command */
			break;
	}
	mem_writew(req + 3u,status);
}

/* ---- calls */

/* The stack: BX, AX, return address, address of the SRB. BX is the virtual machine. WINASPI.DLL calls it in protected mode for
 * command 7Fh. */
void ASPI::Entry(void) {
	CPU_SyncState();
	const bool pm = cpu.pmode && !(reg_flags & FLAG_VM);
	const LinearPt sp = SegPhys(ss) + (cpu.stack.big && pm ? reg_esp : reg_sp);
	Call(mem_readd(sp + 8u),pm,reg_bx);
}

/* called by WINASPI.DLL with the SRB at ES:DI */
void ASPI::PMEntry(void) {
	CPU_SyncState();			/* the descriptor tables */
	Call(RealMake(SegValue(es),reg_di),true,0);
}

void ASPI::PMStart(void) {
	pm_post = RealMake(reg_si,reg_di);
}

/* a far address of a program */
LinearPt ASPI::Linear(RealPt a,bool pm) {
	if (!pm) return Real2Phys(a);

	Descriptor d;
	if ((RealSeg(a) & 0xFFFCu) == 0 || !cpu.gdt.GetDescriptor(RealSeg(a),d)) return 0;
	return (LinearPt)d.GetBase() + RealOff(a);
}

void ASPI::Call(RealPt srb,bool pm,uint16_t vm) {
	const LinearPt p = Linear(srb,pm);
	const uint8_t cmd = mem_readb(p);
	const auto put = [p](unsigned int ofs,const std::string &s,size_t n) {
		for (size_t i=0;i < n;i++) mem_writeb(p + ofs + (PhysPt)i,i < s.size() ? (uint8_t)s[i] : ' ');
	};

	if (cmd > CMD_DRIVE_INFO && cmd != CMD_PROTECTED_MODE) {
		mem_writeb(p + 1u,SS_INVALID);
		return;
	}
	if (cmd != CMD_ABORT && mem_readb(p + 2u) != 0) {
		mem_writeb(p + 1u,SS_NO_ADAPTER);
		return;
	}

	const uint8_t id = mem_readb(p + 8u),lun = mem_readb(p + 9u);
	const bool present = id < SCSI_MAX_TARGETS && id != card.id && IDE_SCSI_Present(id);

	switch (cmd) {
		case CMD_ADAPTER:
			mem_writeb(p + 8u,1);
			mem_writeb(p + 9u,card.id);
			put(10,"DOSBox-X ASPI",16);
			put(26,card.name,16);
			/* the unique parameters: I/O port and IRQ at the place where ASPI2DOS.SYS has them */
			for (unsigned int i=0;i < 16;i++) mem_writeb(p + 42u + i,0);
			mem_writew(p + 46u,card.base);
			mem_writeb(p + 48u,card.irq);
			/* The extended inquiry: the program asks with 55h AAh and the size of its buffer, the answer is AAh 55h and
			 * the number of bytes. The same 4 bytes as from ASPI4DOS.SYS 3.36 and ASPI8DOS.SYS 1.32. */
			if (mem_readw(p + 4u) == 0xAA55) {
				const uint8_t features[4] = { FEATURE_RESIDUAL,0,0,0 };	/* and no scatter/gather list */
				const uint16_t n = (std::min)(mem_readw(p + 6u),(uint16_t)sizeof(features)) & ~1u;

				for (unsigned int i=0;i < n;i++) mem_writeb(p + 58u + i,features[i]);
				mem_writew(p + 4u,0x55AA);
				mem_writew(p + 6u,n);
			}
			mem_writeb(p + 1u,SS_DONE);
			break;
		case CMD_TYPE:
			if (present && lun == 0) mem_writeb(p + 10u,IDE_SCSI_IsDisk(id) ? 0x00 : 0x05);
			mem_writeb(p + 1u,present && lun == 0 ? SS_DONE : SS_NO_DEVICE);
			break;
		case CMD_DRIVE_INFO: {
			const int drive = present ? IDE_SCSI_BIOSDrive(id) : -1;

			mem_writeb(p + 10u,drive >= 0 ? 0x01 : 0x00);	/* INT 13h has it, and DOS uses it */
			mem_writeb(p + 11u,drive >= 0 ? (uint8_t)drive : 0);
			mem_writeb(p + 12u,64);				/* the usual translation of SCSI disks */
			mem_writeb(p + 13u,32);
			mem_writeb(p + 1u,SS_DONE);
			break;
		}
		case CMD_PROTECTED_MODE:		/* for WINASPI.DLL and VASPID.386 */
			for (unsigned int i=8;i < 0x30;i++) mem_writeb(p + i,0);
			mem_writew(p + 0x08u,card.base);
			mem_writeb(p + 0x0Au,4);
			mem_writeb(p + 0x0Cu,card.irq);
			mem_writed(p + 0x10u,RealMake(seg,OFS_ENTRY));
			mem_writew(p + 0x18u,OFS_PM_ENTRY);
			mem_writew(p + 0x1Au,OFS_PM_ISR);
			mem_writew(p + 0x1Cu,OFS_PM_START);
			mem_writew(p + 0x1Eu,OFS_PM_END);
			mem_writeb(p + 1u,SS_DONE);
			break;
		case CMD_PARAMETERS:
			mem_writeb(p + 1u,SS_DONE);
			break;
		case CMD_ABORT: {
			Memory m;
			m.Take(Linear(mem_readd(p + 8u),pm),2);
			Abort(m.Address(0));
			mem_writeb(p + 1u,SS_DONE);	/* always. The other SRB tells what became of it. */
			break;
		}
		default: { /* execute, reset */
			std::vector<Request> chain;
			RealPt next = srb;

			/* the linked ones are taken now too, the memory may be another one later */
			do {
				Request r;
				if (!Take(next,r,pm)) return;
				r.vm = vm;
				chain.push_back(r);
				next = (r.cmd == CMD_EXECUTE && (r.flags & FLAG_LINK)) ? mem_readd(Linear(next,pm) + 0x13u) : 0;
			} while (next != 0 && chain.size() < MAX_LINKED);
			for (Request &r : chain) Queue(r);
			break;
		}
	}
}

/* what a command needs from the SRB. False if it cannot be done, the status says it. */
bool ASPI::Take(RealPt srb,Request &r,bool pm) {
	const LinearPt p = Linear(srb,pm);

	r.srb = srb;
	r.pm = pm ? 1 : 0;
	r.cmd = mem_readb(p);
	r.flags = mem_readb(p + 3u);
	r.id = mem_readb(p + 8u);
	r.lun = mem_readb(p + 9u);
	r.post = mem_readd(p + 0x1Au);
	if (r.cmd == CMD_EXECUTE) {
		uint32_t len = mem_readd(p + 0x0Au);

		r.senselen = mem_readb(p + 0x0Eu);
		r.cdblen = mem_readb(p + 0x17u);
		if ((r.flags & FLAG_NO_DATA) == FLAG_NO_DATA) len = 0;
		if (r.cdblen == 0 || r.cdblen > MAX_CDB || len > MAX_DATA) {
			mem_writeb(p + 1u,SS_INVALID);
			return false;
		}
		for (unsigned int i=0;i < r.cdblen;i++) r.cdb[i] = mem_readb(p + SRB_CDB + i);
		r.data.Take(len != 0 ? Linear(mem_readd(p + 0x0Fu),pm) : 0,len);
		r.block.Take(p,SRB_CDB + r.cdblen + r.senselen);
	}
	else if (r.cmd == CMD_RESET) {
		r.block.Take(p,0x20);
	}
	else {
		mem_writeb(p + 1u,SS_INVALID);
		return false;
	}
	if (r.id >= SCSI_MAX_TARGETS) {
		mem_writeb(p + 1u,SS_NO_DEVICE);
		return false;
	}
	mem_writeb(p + 1u,SS_PENDING);
	mem_writeb(p + 0x18u,HS_OK);
	mem_writeb(p + 0x19u,0);
	return true;
}

/* ---- commands */

void ASPI::Queue(Request &r) {
	const unsigned int id = r.id;

	queue[id].push_back(r);
	if (queue[id].size() == 1) Start(id);
}

/* the first command of the queue */
void ASPI::Start(unsigned int id) {
	Request &r = queue[id].front();

	if (id == card.id || !IDE_SCSI_Present(id)) {
		r.no_target = 1;
		SCSI_DirectSchedule(id,SELECTION_TIMEOUT_MS);
	}
	else if (r.cmd == CMD_RESET) {
		SCSI_DirectReset(id);
		SCSI_DirectSchedule(id,SCSI_DIRECT_COMMAND_MS);
	}
	else if (SCSI_DirectCommand(id,r.lun & 7u,r.cdb)) {
		SCSI_DirectSchedule(id,SCSI_DIRECT_COMMAND_MS);
	}
}

/* the command that a drive works on goes on */
void ASPI::Event(unsigned int id) {
	if (id == EVENT_IRQ && (!posts[0].empty() || !posts[1].empty())) SCSI_DirectIRQ(true);
	if (id >= SCSI_MAX_TARGETS || queue[id].empty()) return;
	Request &r = queue[id].front();

	if (r.no_target) { Finish(id,SS_ERROR,HS_SELECTION_TIMEOUT,0); return; }
	if (r.cmd == CMD_RESET) { Finish(id,SS_DONE,HS_OK,0); return; }
	if (!IDE_SCSI_Present(id)) { /* detached in the meantime */
		SCSI_DirectAbort(id);
		Finish(id,SS_ERROR,HS_SELECTION_TIMEOUT,0);
		return;
	}

	uint8_t *p;
	size_t len;
	const SCSIPhase ph = SCSI_DirectPhase(id,p,len);

	if (ph == SCSIPhase::Busy) return;
	if (ph == SCSIPhase::Status) {
		const uint8_t target = SCSI_DirectEnd(id);
		uint8_t host = HS_OK;

		if (target != 0 && r.senselen != 0) {
			uint8_t s[256];
			r.block.Write(SRB_CDB + r.cdblen,s,SCSI_DirectSense(id,s,r.senselen));
		}
		/* the length is only checked if the SRB has the direction. The residual length tells of too few data. */
		if (target == 0 && (r.flags & FLAG_NO_DATA) != 0 &&
			(r.overrun || (r.moved != r.data.len && !(r.flags & FLAG_RESIDUAL)))) host = HS_RUN;
		Finish(id,(target != 0 || host != HS_OK) ? SS_ERROR : SS_DONE,host,target);
		return;
	}

	const bool to_host = ph == SCSIPhase::DataIn;
	const uint8_t direction = r.flags & FLAG_NO_DATA;
	if (direction == (to_host ? FLAG_TO_TARGET : FLAG_TO_HOST)) {
		SCSI_DirectAbort(id);
		Finish(id,SS_ERROR,HS_PHASE,0);
		return;
	}
	if (!r.moving) {
		r.moving = 1;
		SCSI_DirectSchedule(id,(double)len / 5000.0);	/* 5 MB/s */
		return;
	}
	r.moving = 0;
	const size_t k = (std::min)(len,(size_t)(r.data.len - r.moved));
	if (to_host) {
		r.data.Write(r.moved,p,k);
	}
	else {
		r.data.Read(r.moved,p,k);
		if (k < len) memset(p + k,0,len - k);
	}
	if (k < len) r.overrun = 1;
	r.moved += (uint32_t)k;
	SCSI_DirectDataDone(id);
	SCSI_DirectSchedule(id,SCSI_DIRECT_COMMAND_MS);
}

/* the first command of the queue is over */
void ASPI::Finish(unsigned int id,uint8_t status,uint8_t host,uint8_t target) {
	Request r = queue[id].front();

	queue[id].pop_front();
	Done(r,status,host,target);
	/* an error breaks a chain of linked commands: the others of it never start */
	if (status != SS_DONE) {
		while ((r.flags & FLAG_LINK) && !queue[id].empty()) {
			r = queue[id].front();
			queue[id].pop_front();
			Done(r,SS_ABORTED,HS_OK,0);
		}
	}
	if (!queue[id].empty()) Start(id);
}

void ASPI::Done(Request &r,uint8_t status,uint8_t host,uint8_t target) {
	if (r.cmd == CMD_EXECUTE && (r.flags & FLAG_RESIDUAL)) { /* how much of the length was not used */
		const uint32_t left = r.data.len - r.moved;
		const uint8_t b[4] = { (uint8_t)left,(uint8_t)(left >> 8u),(uint8_t)(left >> 16u),(uint8_t)(left >> 24u) };
		r.block.Write(0x0A,b,4);
	}
	r.block.Write(0x18,&host,1);
	r.block.Write(0x19,&target,1);
	r.block.Write(0x01,&status,1);		/* the last one: a program may be waiting for it */
	if ((r.flags & FLAG_POST) && r.post != 0) {
		posts[r.pm].push_back({ r.srb,r.post,r.vm,false });
		SCSI_DirectIRQ(true);
	}
}

void ASPI::Abort(PhysPt64 srb) {
	for (unsigned int id=0;id < SCSI_MAX_TARGETS;id++) {
		for (size_t i=0;i < queue[id].size();i++) {
			if (queue[id][i].block.Address(0) != srb) continue;
			if (i == 0) {
				SCSI_DirectAbort(id);
				Finish(id,SS_ABORTED,HS_OK,0);
			}
			else {
				Request r = queue[id][i];
				queue[id].erase(queue[id].begin() + (std::ptrdiff_t)i);
				Done(r,SS_ABORTED,HS_OK,0);
			}
			return;
		}
	}
}

/* ---- post routines */

/* The vector is not taken before somebody asks for the entry point: most programs do not use ASPI, and some use the
 * registers of the card. */
void ASPI::HookIRQ(void) {
	if (hooked) return;
	hooked = true;
	card = SCSI_DirectCard();		/* the guest can move a Plug & Play or PCI card */
	for (const PhysPt a : out_a0) {		/* not for the first interrupt controller */
		phys_writeb(a,card.irq >= 8 ? 0xE6 : 0x90);
		phys_writeb(a + 1u,card.irq >= 8 ? 0xA0 : 0x90);
		MEM_CodeWritten(a,2);
	}
	phys_writed(Mem(OFS_CHAIN),RealGetVec(Vector(card.irq)));
	RealSetVec(Vector(card.irq),RealMake(seg,OFS_ISR));
	PIC_SetIRQMask(card.irq,false);
}

/* ZF=1 if the interrupt is not for this */
void ASPI::IRQEnter(bool pm) {
	const bool mine = !posts[pm].empty(),other = !posts[!pm].empty();

	if (mine || other) SCSI_DirectIRQ(false);
	/* the other mode has to get it: once more later */
	if (other) SCSI_DirectSchedule(EVENT_IRQ,1.0);
	SETFLAGBIT(ZF,!mine);
}

/* In real mode BX is the virtual machine that runs, and only the routines of that one can be called. For the others Windows
 * is asked to go there, where this comes again. */
void ASPI::IRQNext(bool pm) {
	std::deque<Post> &q = posts[pm];
	const uint16_t vm = reg_bx;
	const auto here = pm ? q.begin() : std::find_if(q.begin(),q.end(),[vm](const Post &p) { return p.vm == vm || p.vm == 0; });

	SETFLAGBIT(CF,false);
	if (here == q.end()) {
		const auto other = std::find_if(q.begin(),q.end(),[](const Post &p) { return !p.asked; });

		if (other == q.end()) {
			SETFLAGBIT(ZF,true);
			return;
		}
		switch_vm = other->vm;
		for (Post &p : q) if (p.vm == switch_vm) p.asked = true;
		reg_ax = 0x1685;		/* switch virtual machines and call back */
		reg_bx = switch_vm;
		reg_cx = 0;			/* do not wait for anything */
		reg_dx = 0x0000;		/* DX:SI: higher priority for it until the routine is done */
		reg_si = 0x1000;
		SegSet16(es,seg);
		reg_di = OFS_SWITCHED;
		SETFLAGBIT(ZF,false);
		SETFLAGBIT(CF,true);
		return;
	}
	const Post p = *here;
	q.erase(here);
	if (q.empty()) SCSI_DirectIRQ(false);	/* it can have come up again in the meantime */

	const RealPt routine = pm ? pm_post : p.routine;
	CPU_Push16(RealSeg(p.srb));
	CPU_Push16(RealOff(p.srb));
	CPU_Push16(pm ? SegValue(cs) : seg);
	CPU_Push16(pm ? pm_return_ofs : return_ofs);
	CPU_Push16(RealSeg(routine));
	CPU_Push16(RealOff(routine));
	SETFLAGBIT(ZF,false);
}

/* after INT 2Fh AX=1685h */
void ASPI::Switched(void) {
	if (!GETFLAG(CF)) return;
	/* the virtual machine is gone, and the program with it */
	std::deque<Post> &q = posts[0];
	for (size_t i=0;i < q.size();) {
		if (q[i].vm == switch_vm && q[i].asked) q.erase(q.begin() + (std::ptrdiff_t)i);
		else i++;
	}
}

/* ---- Windows 3.x */

void ASPI::NeedVM(void) {
	reg_bx = 0;
	SETFLAGBIT(ZF,!windows);
}

/* INT 2Fh */
bool ASPI::Multiplex(void) {
	switch (reg_ax) {
		case 0x4B02: case 0x4B03: case 0x4B05:
			/* A task switcher starts: that of Windows in standard mode, or DOSSHELL. Every DOS program gets the interrupt
			 * vectors that are there now. Windows calls AX=1605h only after that. */
			HookIRQ();
			break;
		case 0x1608:			/* Windows has started in enhanced mode: there are virtual machines from now on */
			windows = true;
			break;
		case 0x1606: case 0x1609:	/* it ends */
			if (!windows) break;
			windows = false;
			posts[0].clear();	/* the programs that they are for are gone */
			for (auto &q : queue) for (Request &r : q) r.flags &= (uint8_t)~FLAG_POST;
			break;
		default:
			break;
	}
	return false;				/* for the others too */
}

/* ASPI4DOS.SYS and ASPI2DOS.SYS give Windows the path of VASPID.386, the virtual device driver that WINASPI.DLL needs. It is
 * in the SYSTEM directory of the Windows that starts, whose path is in the environment variable "windir". */
void ASPI::WindowsStart(bool enhanced) {
	/* before Windows takes the interrupts, as the drivers do */
	HookIRQ();
	if (!enhanced) return;

	const PhysPt env = PhysMake(DOS_PSP(dos.psp()).GetEnvironment(),0);
	std::string path;

	for (PhysPt p = 0;p < 0x8000 && mem_readb(env + p) != 0;) {
		std::string s;
		for (uint8_t c;(c = mem_readb(env + p)) != 0 && p < 0x8000;p++) s += (char)c;
		p++;
		if (s.size() > 7 && !strcasecmp(s.substr(0,7).c_str(),"windir=")) path = s.substr(7);
	}
	if (path.empty()) return;
	if (path.back() != '\\') path += '\\';
	path += "SYSTEM\\VASPID.386";
	if (path.size() >= VXD_SIZE || !DOS_FileExists(path.c_str())) {
		LOG_MSG("ASPI: no %s, Windows programs cannot use ASPI in enhanced mode",path.c_str());
		return;
	}
	for (size_t i=0;i <= path.size();i++) phys_writeb(Mem(OFS_VXD + (unsigned int)i),(uint8_t)path.c_str()[i]);
	phys_writew(Mem(OFS_STARTUP),0x0003);				/* version 3.0 */
	phys_writed(Mem(OFS_STARTUP + 2u),RealMake(SegValue(es),reg_bx)); /* the next one */
	phys_writed(Mem(OFS_STARTUP + 6u),RealMake(seg,OFS_VXD));
	phys_writed(Mem(OFS_STARTUP + 10u),0);				/* no reference data, no instance data */
	phys_writed(Mem(OFS_STARTUP + 14u),0);
	SegSet16(es,seg);
	reg_bx = OFS_STARTUP;
	LOG_MSG("ASPI: Windows loads %s",path.c_str());
}

/* ---- save states: the commands that are under way. The code and the device are in the guest's memory. */

template <class T> void put(std::ostream &f,const T &v) { f.write(reinterpret_cast<const char*>(&v),sizeof(v)); }
template <class T> void get(std::istream &f,T &v) { f.read(reinterpret_cast<char*>(&v),sizeof(v)); }

void put(std::ostream &f,const Memory &m) {
	put(f,m.first); put(f,m.len); put(f,(uint32_t)m.pages.size());
	for (const uint32_t p : m.pages) put(f,p);
}

void get(std::istream &f,Memory &m) {
	uint32_t n = 0;
	get(f,m.first); get(f,m.len); get(f,n);
	if (!f || m.first > 0xFFFu || m.len > MAX_DATA || n != (m.len == 0 ? 0u : (m.first + m.len + 0xFFFu) >> 12u)) {
		f.setstate(std::ios::failbit);
		return;
	}
	m.pages.assign(n,0);
	for (uint32_t &p : m.pages) get(f,p);
}

bool ASPI::Save(std::ostream &f) {
	put(f,seg); put(f,hooked); put(f,card.irq); put(f,device_request); put(f,pm_post); put(f,windows); put(f,switch_vm);
	put(f,SCSI_DirectTargets());
	for (const auto &q : queue) {
		put(f,(uint32_t)q.size());
		for (const Request &r : q) {
			put(f,r.srb); put(f,r.cmd); put(f,r.flags); put(f,r.id); put(f,r.lun); put(f,r.senselen); put(f,r.cdblen);
			put(f,r.post); put(f,r.cdb); put(f,r.moved); put(f,r.overrun); put(f,r.moving); put(f,r.no_target); put(f,r.pm); put(f,r.vm);
			put(f,r.block); put(f,r.data);
		}
	}
	for (const auto &q : posts) {
		put(f,(uint32_t)q.size());
		for (const Post &p : q) put(f,p);
	}
	return true;
}

bool ASPI::Load(std::istream &f) {
	uint16_t s = 0;
	uint8_t targets = 0;
	uint32_t n = 0;

	get(f,s);
	if (!f || s != seg) return false;
	get(f,hooked); get(f,card.irq); get(f,device_request); get(f,pm_post); get(f,windows); get(f,switch_vm);
	get(f,targets);
	for (unsigned int id=0;id < SCSI_MAX_TARGETS;id++) {
		queue[id].clear();
		get(f,n);
		while (f && n-- != 0) {
			Request r;
			get(f,r.srb); get(f,r.cmd); get(f,r.flags); get(f,r.id); get(f,r.lun); get(f,r.senselen); get(f,r.cdblen);
			get(f,r.post); get(f,r.cdb); get(f,r.moved); get(f,r.overrun); get(f,r.moving); get(f,r.no_target); get(f,r.pm); get(f,r.vm);
			get(f,r.block); get(f,r.data);
			if (r.id != id || r.pm > 1 || r.cdblen > MAX_CDB || r.moved > r.data.len || r.block.len < 0x20) f.setstate(std::ios::failbit);
			else queue[id].push_back(r);
		}
	}
	for (auto &q : posts) {
		q.clear();
		get(f,n);
		while (f && n-- != 0) {
			Post p;
			get(f,p);
			q.push_back(p);
		}
	}
	if (!f) {
		for (auto &q : queue) q.clear();
		for (auto &q : posts) q.clear();
		targets = 0;
	}
	SCSI_DirectRestore(targets,!posts[0].empty() || !posts[1].empty());
	return !!f;
}

void ASPI_ShutDown(Section *) {
	delete aspi;
	aspi = NULL;
}

class SerializeASPI : public SerializeGlobalPOD {
public:
	SerializeASPI() : SerializeGlobalPOD("ASPI") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		put(stream,(uint8_t)version);
		put(stream,(uint8_t)(aspi != NULL ? 1 : 0));
		if (aspi != NULL) aspi->Save(stream);
	}

	void setBytes(std::istream& stream) override {
		uint8_t v = 0,there = 0;

		SerializeGlobalPOD::setBytes(stream);
		get(stream,v); get(stream,there);
		if (!stream || v != version || (there != 0) != (aspi != NULL) || (aspi != NULL && !aspi->Load(stream)))
			LOG_MSG("ASPI: the save state does not fit, commands under way are lost");
	}
} dummy_aspi;

}

void ASPI_WindowsStart(bool enhanced) {
	if (aspi != NULL) aspi->WindowsStart(enhanced);
}

/* When the DOS kernel starts */
void ASPI_Setup(void) {
	const Section_prop *section = static_cast<Section_prop*>(control->GetSection("scsi"));

	if (aspi != NULL || section == NULL) return;
	const std::string s = section->Get_string("aspi");
	if (s == "false" || s == "0") return;
	if (!SCSI_AdapterPresent()) {
		if (s != "auto") LOG_MSG("ASPI: there is no SCSI host adapter ([scsi] type)");
		return;
	}
	aspi = new ASPI();
}

void ASPI_Init(void) {
	AddExitFunction(AddExitFunctionFuncPair(ASPI_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(ASPI_ShutDown));
	/* a guest OS has its own drivers */
	AddVMEventFunction(VM_EVENT_DOS_EXIT_KERNEL,AddVMEventFunctionFuncPair(ASPI_ShutDown));
	AddVMEventFunction(VM_EVENT_DOS_EXIT_REBOOT_KERNEL,AddVMEventFunctionFuncPair(ASPI_ShutDown));
}

#endif // !defined(OSFREE)
