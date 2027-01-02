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

/* SCSI host adapters. The drives on the bus are those of ide.cpp (see scsi.h).
 *
 * ---- Adaptec AHA-1542B (ISA) ----
 *
 * Windows NT from 3.1, Windows 95/98 and OS/2 come with a driver for it, for DOS there is
 * Adaptec's ASPI4DOS.SYS. The card is a bus master: the driver puts the address of a command control block (CCB) in a
 * mailbox, and the card carries out the whole SCSI command, moves the data and returns the CCB in another mailbox.
 *
 * Ports:
 *   +0 read   status: 80h self-test runs, 40h self-test failed, 20h the mailboxes are not set up, 10h idle, 08h the
 *             command port is full, 04h a byte can be read from the data port, 01h invalid command
 *   +0 write  control: 80h hard reset, 40h soft reset, 20h clear the interrupt, 10h reset the SCSI bus
 *   +1 read   data (answers of adapter commands), write adapter command, then its parameters
 *   +2 read   interrupt flags: 80h any, 08h SCSI reset seen, 04h adapter command done, 02h a mailbox out is free,
 *             01h a mailbox in was filled
 *   +3 read   the letters ADAP, the next one with each read (ASPI4DOS.SYS only takes a card that has them)
 *
 * Mailboxes: a table of 4 byte entries, first all for commands (1 = start, 2 = abort), then as many for answers (1 =
 * done, 2 = aborted, 3 = the CCB to abort was not found, 4 = done with an error), each with the address of the CCB.
 * Every address has 3 bytes, the highest first, so the card reaches the first 16 MB of memory.
 *
 * CCB: 0 operation (0 = command, 2 = with a scatter/gather list, 3 and 4 the same with the residual length returned,
 * 81h = bus device reset), 1 SCSI ID (bits 7-5), 10h data out, 08h data in, logical unit (bits 2-0), 2 length of the
 * SCSI command, 3 length of the room for sense data (0 = 14 bytes, 1 = no automatic REQUEST SENSE), 4-6 data length,
 * 7-9 data address, 10-12 link, 13 link ID, 14 host status, 15 target status, 16-17 zero, 18 the SCSI command, then the
 * room for sense data. An entry of a scatter/gather list has a length and an address of 3 bytes each.
 *
 * The interrupt reasons are reported one at a time. Drivers look for one of them and clear them all (NT's does not look
 * at the mailboxes if the flags say that an adapter command is done), so another reason waits until the guest cleared the
 * interrupt.
 *
 * Not emulated: the card's BIOS (INT 13h), target mode, linked commands, and the DMA channel, which on the real card only
 * arbitrates the bus: the driver programs it for cascade mode, here transfers do not depend on that.
 *
 * ---- Adaptec AHA-1520 (ISA) ----
 *
 * A card with little more than the AIC-6260 SCSI chip on it: the driver takes the bus through its phases (selection,
 * message out, command, data, status, message in) and moves the bytes. Windows NT from 3.1 (SPARROW.SYS), Windows 95/98
 * and Linux (aha152x) come with a driver for it, for DOS there is Adaptec's ASPI2DOS.SYS.
 *
 * Registers, from the base (340h or 140h):
 *   00 SCSISEQ    40h select a target, 08h with ATN, 10h take part in reselections, 01h reset the bus
 *   01 SXFRCTL0   80h SCSI FIFO on, 40h move data between SCSI and the FIFO, 20h channel 1, 10h clear the transfer
 *                 count, 08h programmed I/O (SCSIDAT), 02h clear the SCSI FIFO
 *   02 SXFRCTL1   80h bit bucket: throw data away, send zeros, 20h parity, 18h selection time-out, 04h time-out on
 *   03 SCSISIG    read the bus signals (80h C/D, 40h I/O, 20h MSG, 10h ATN, 08h SEL, 04h BSY, 02h REQ, 01h ACK),
 *                 write the phase the driver expects, 10h raises ATN
 *   04 SCSIRATE   synchronous transfers
 *   05 SCSIID     bits 6-4 own ID, 2-0 target
 *   06 SCSIDAT    data with REQ/ACK handshake, 07 SCSIBUS the data lines
 *   08-0A STCNT   bytes transferred on the SCSI bus
 *   0B SSTAT0     40h selection done, 20h reselected, 10h selection started, 08h STCNT wrapped, 04h done (only set
 *                 by writing 80h here), 02h SCSIDAT is ready
 *   0C SSTAT1     80h selection time-out, 20h bus reset, 10h not the expected phase, 08h bus free, 04h parity error,
 *                 02h the phase changed, 01h REQ
 *   0D SSTAT2     SCSI FIFO (10h empty), 0E SSTAT3, 0F SSTAT4 FIFO errors; writing SSTAT0, 1 and 4 clears bits
 *   10, 11        SIMODE0 and 1: which bits of SSTAT0 and 1 interrupt
 *   12 DMACNTRL0  80h data FIFO on, 40h byte transfers, 08h to the SCSI bus, 04h interrupts on, 02h clear the FIFO,
 *                 01h software interrupt
 *   13 DMACNTRL1  80h power down, 0-15 position in the stack
 *   14 DMASTAT    40h a word is there, 20h interrupt, 10h the FIFO (128 bytes) is full, 08h empty
 *   15 FIFOSTAT   bytes in the FIFO, 16 DATAPORT the FIFO
 *   1A, 1B        PORTA, PORTB: the jumpers of the card (AHA152x::read())
 *   1C REV        0 = AIC-6260, 1D STACK 16 bytes of memory for the driver
 *
 * Data go straight between the target and the 128 byte FIFO, the 8 byte SCSI FIFO before it is always empty. Targets do
 * not disconnect while they work, and refuse synchronous transfers (as SCSI allows). Not emulated: the card's BIOS (the
 * BIOS of DOSBox-X has the hard disks with an INT 13h number), DMA (the jumpers say programmed I/O), target mode, the
 * handshake by hand with SCSISIG.
 *
 * ---- AMD PCscsi Am53C974 (PCI 1022:2020) ----
 *
 * A PCI bus master with the SCSI core of the NCR 53C9x family. Windows 98, 2000 and XP come with a driver for it
 * (AMSINT), and so does Linux (am53c974). As with the AHA-1520 the driver takes the bus through its phases, but with one
 * command and one interrupt for each. The register descriptions are those of AMD's Am79C974 data sheet (18681), the same
 * SCSI controller together with an Ethernet one.
 *
 * SCSI registers, 4 bytes apart:
 *   00, 04, 38  transfer count (24 bits; 16 without the "features" bit 40h of control register two). Written: the count
 *               a DMA command starts with, read: what is left. 38 reads as the chip's ID (12h) until it is written
 *   08 FIFO     16 bytes
 *   0C command  80h = with DMA. 00 no operation, 01 clear the FIFO, 02 reset the chip, 03 reset the bus, 10 transfer in
 *               the current phase, 11 get status and message, 12 message accepted, 18 transfer padding, 1A and 1B set and
 *               clear ATN, 41, 42, 43 and 46 select (without ATN, with it, with it and stop after the first message
 *               byte, with 3 message bytes), 44 and 45 reselection on and off
 *   10 read     status: 80h interrupt, 40h illegal operation, 20h parity error, 10h the transfer count is 0, phase (04h
 *               MSG, 02h C/D, 01h I/O). Written: SCSI ID to select
 *   14 read     interrupt: 80h bus reset, 40h illegal command, 20h disconnected (or nobody answered), 10h bus service
 *               (the target asks for the next phase), 08h done, 04h reselected. Reading clears it. Written: selection
 *               time-out
 *   18 read     how far a selection command got, written: synchronous transfer period
 *   1C read     bytes in the FIFO, written: synchronous offset
 *   20 control register one: 40h no interrupt for a bus reset, 07h own ID. 24 clock factor, 2C, 30, 34 more control
 *
 * DMA registers, 32 bits:
 *   40 command  0 idle, 1 blast (write out the FIFO), 2 abort, 3 start, 80h to memory, 40h interrupt when done, 10h with
 *               a list of pages
 *   44 count, 48 address, 4C bytes left, 50 current address, 58 address of the page list, 5C position in it
 *   54 status   01h power down pin, 02h error, 04h aborted, 08h done, 10h SCSI interrupt, 20h blast complete
 *   70          of the later chips (revision 10h and up): 01000000h = reading 54 does not clear it. Not in the data sheet
 *
 * Bytes go straight between the target and memory, nothing waits in the FIFOs. The rest as with the AHA-1520: no
 * disconnection, no synchronous transfers, no BIOS. Not emulated: the interrupt after each page, power down, and the
 * EEPROM that some cards have (Tekram DC-390).
 *
 * ---- BusLogic BT-948 (PCI 104B:1040) ----
 *
 * A MultiMaster card: the interface of the AHA-1542 with more commands. Windows 98 and 2000 and Linux (BusLogic) come
 * with a driver for it, for DOS there is BTDOSM.SYS. It has the ports of the AHA-1542 at an address of the PCI bus (4 bytes of I/O space, and the same
 * registers in memory), and if iobase is set or the command 95h is used, also at an ISA address as the older cards of the
 * series. What differs:
 *   - port +3 reads the geometry the BIOS uses: 80h = translation for disks above 1 GB
 *   - a soft reset runs a short self-test too
 *   - command 81h sets up mailboxes of 8 bytes with addresses of 4 bytes, the lowest first. Out: address of the CCB, 3
 *     bytes, code. In: address, host status, target status, a byte, code. The CCB is another one then: 0 to 3 as above but
 *     without the SCSI ID, 4-7 data length, 8-11 data address, 14 host status, 15 target status, 16 SCSI ID, 17 logical
 *     unit, 18-29 SCSI command, 36-39 address of the sense data. The entries of a scatter/gather list have a length and an
 *     address of 4 bytes. After command 01h it works as the AHA-1542 does, with that card's structures
 *   - command 8Fh: the card only looks at the next mailbox out (strict round robin), not at all of them
 *   - commands 84h to 8Dh tell the firmware version, model, resources and settings, 90h and 91h access the card's memory
 *     with the settings of its setup program (AutoSCSI)
 *
 * The register interface is the one that the Linux driver uses. Not emulated: the BIOS of the card, target mode, SCAM,
 * loading of firmware, and commands 03h and 83h, which carry out a SCSI command without a mailbox. */

#include <string.h>

#include <algorithm>
#include <deque>
#include <vector>

#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "setup.h"
#include "control.h"
#include "scsi.h"
#include "bios.h"
#include "pci_bus.h"

extern int bootdrive;
extern bool bootguest, bootvm, use_quick_reboot;

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

/* SCSI status of a target */
enum { SCSI_GOOD = 0x00, SCSI_CHECK_CONDITION = 0x02 };

#define HOST_SCSI_ID		7u	/* the SCSI ID of the host adapters */

/* what a save state writes and reads: the same function describes both */
struct SCSIStateOut {
	std::ostream &f;
	template <class T> void operator()(T &v) { f.write(reinterpret_cast<const char*>(&v),sizeof(v)); }
	template <class L> void list(L &l) {
		uint32_t n = (uint32_t)l.size();
		(*this)(n);
		for (auto &v : l) (*this)(v);
	}
};
struct SCSIStateIn {
	std::istream &f;
	template <class T> void operator()(T &v) { f.read(reinterpret_cast<char*>(&v),sizeof(v)); }
	template <class L> void list(L &l) {
		uint32_t n = 0;
		(*this)(n);
		l.clear();
		if (n > 0x10000u) f.setstate(std::ios::failbit);
		while (f && n-- != 0) {
			typename L::value_type v;
			(*this)(v);
			l.push_back(v);
		}
	}
};

/* ------------------------------------------------------------------------------------------
 * The targets as the host adapters see them: the drives, and what is the same for every target
 * ------------------------------------------------------------------------------------------ */

class SCSIBus {
public:
	void reset(void) {
		for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) IDE_SCSI_ResetDrive(i);
		for (Local &l : local) l = Local();
		attention = 0xFF;
	}
	void power_on(void) {
		reset();
		attention = 0;
	}
	void reset_drive(unsigned int id) {
		IDE_SCSI_ResetDrive(id);
		local[id] = Local();
		attention |= (uint8_t)(1u << id);
	}
	void abort(unsigned int id) {
		IDE_SCSI_Abort(id);
		local[id] = Local();
	}
	/* give the target a command. True: the answer is there already. False: the drive calls TargetReady() */
	bool command(unsigned int id,unsigned int lun,const uint8_t *cdb);

	SCSIPhase phase(unsigned int id,uint8_t *&p,size_t &len) {
		Local &l = local[id];
		if (!l.active) return IDE_SCSI_Phase(id,p,len);
		p = l.answer.data();
		len = l.answer.size();
		return l.answer.empty() ? SCSIPhase::Status : SCSIPhase::DataIn;
	}
	void data_done(unsigned int id) {
		if (local[id].active) local[id].answer.clear();
		else IDE_SCSI_DataDone(id);
	}
	uint8_t status(unsigned int id) {
		if (local[id].active) return local[id].status;
		return IDE_SCSI_CheckCondition(id) ? SCSI_CHECK_CONDITION : SCSI_GOOD;
	}
	size_t take_sense(unsigned int id,uint8_t *p,size_t len) {
		std::vector<uint8_t> &s = local[id].sense;
		if (s.empty()) return IDE_SCSI_TakeSense(id,p,len);
		len = (std::min)(len,s.size());
		memcpy(p,s.data(),len);
		s.clear();
		return len;
	}
	template <class S> void state(S &s) {
		s(attention);
		for (Local &l : local) { s(l.active); s.list(l.answer); s(l.status); s.list(l.sense); }
	}
private:
	/* an answer that does not come from the drive */
	struct Local {
		uint8_t active = 0;
		std::vector<uint8_t> answer;
		uint8_t status = SCSI_GOOD;
		std::vector<uint8_t> sense;
	};
	Local local[SCSI_MAX_TARGETS];
	uint8_t attention = 0;		/* bit mask of targets that have a unit attention (reset) to report */
};

bool SCSIBus::command(unsigned int id,unsigned int lun,const uint8_t *in) {
	const uint8_t op = in[0];
	Local &l = local[id];

	l = Local();
	l.active = 1;

	/* the drive is logical unit 0. SCSI-2: INQUIRY of another unit says that there is none, REQUEST SENSE too */
	if (lun != 0) {
		if (op == 0x12) {
			l.answer.assign(36,0x20);
			l.answer[0] = 0x7F;
			l.answer[1] = 0x00;
			l.answer[2] = l.answer[3] = 0x02;
			l.answer[4] = 31;
			l.answer[5] = l.answer[6] = l.answer[7] = 0x00;
			if (l.answer.size() > in[4]) l.answer.resize(in[4]);
		}
		else {
			std::vector<uint8_t> s(18,0);
			s[0] = 0x70;
			s[2] = 0x05;	/* illegal request */
			s[7] = 10;
			s[12] = 0x25;	/* logical unit not supported */
			if (op == 0x03) {
				l.answer = s;
				if (l.answer.size() > in[4]) l.answer.resize(in[4]);
			}
			else {
				l.sense = s;
				l.status = SCSI_CHECK_CONDITION;
			}
		}
		return true;
	}

	/* after a reset the first command other than INQUIRY gets a unit attention, or REQUEST SENSE returns it */
	if ((attention & (1u << id)) && op != 0x12) {
		attention &= (uint8_t)~(1u << id);
		IDE_SCSI_SetSense(id,0x06,0x29,0x00);
		if (op != 0x03) {
			l.status = SCSI_CHECK_CONDITION; /* the drive has the sense data */
			return true;
		}
	}

	if (op == 0x16 || op == 0x17) return true; /* RESERVE, RELEASE: there is only one host */

	uint8_t cdb[12];
	memcpy(cdb,in,sizeof(cdb));
	cdb[1] &= 0x1F; /* SCSI-1 and 2 have the logical unit in the command too */
	l.active = 0;
	IDE_SCSI_Command(id,cdb);
	return false;
}

/* Who uses the bus without the registers of the card: the ASPI manager for DOS (aspi.cpp), or NULL. A target that works
 * on a command of it is in the bit mask. */
static SCSIDirectUser *direct_user = NULL;
static uint8_t direct_targets = 0;

/* event values 0-7 are the SCSI IDs, those from 100h on are SCSI IDs of the direct user, the others belong to the card */
static void AHA_Event(Bitu val);

class SCSIAdapter : public SCSIHost {
public:
	uint16_t	base;
	uint8_t		irq;
	SCSIBus		bus;

	SCSIAdapter(uint16_t base_,uint8_t irq_) : base(base_),irq(irq_) {}
	~SCSIAdapter() {
		PIC_RemoveEvents(AHA_Event);
		PIC_SetIRQLine(irq,PIC_LINE_SCSI,false);
	}
	virtual uint8_t kind(void) const = 0;		/* in the save state */
	const char *name(void) const {
		switch (kind()) {
			case 1: return "AHA-1542";
			case 2: case 3: return "AHA-1520";
			case 4: return "Am53C974";
			case 5: return "BT-948";
			case 6: return "AHA-1542CP";
			default: return "SCSI";
		}
	}
	virtual void install(void) = 0;
	virtual void power_on(void) = 0;
	virtual bool irq_level(void) const = 0;		/* whether it holds its IRQ line */
	virtual void event(unsigned int v) = 0;
	virtual void target_ready(unsigned int id) = 0;	/* TargetReady() for a command of the card */
	void TargetReady(unsigned int id) final {
		if (direct_targets & (1u << id)) SCSI_DirectSchedule(id,SCSI_DIRECT_COMMAND_MS);
		else target_ready(id);
	}
	virtual uint8_t read(unsigned int reg) = 0;
	virtual void write(unsigned int reg,uint8_t v) = 0;
	virtual void state(SCSIStateOut &s) = 0;
	virtual void state(SCSIStateIn &s) = 0;

protected:
	static void schedule(unsigned int v,double ms) {
		PIC_RemoveSpecificEvents(AHA_Event,v);
		PIC_AddEvent(AHA_Event,ms,v);
	}
	IO_ReadHandleObject  rh,rh_data;
	IO_WriteHandleObject wh,wh_data;
};

static SCSIAdapter *adapter = NULL;

static void AHA_Event(Bitu val) {
	if (val >= 0x100u) {
		if (direct_user != NULL) direct_user->Event((unsigned int)val - 0x100u);
	}
	else if (adapter != NULL) adapter->event((unsigned int)val);
}

static Bitu SCSI_Read(Bitu port,Bitu iolen) {
	(void)iolen;
	return adapter != NULL ? adapter->read((unsigned int)(port - adapter->base)) : 0xFF;
}

static void SCSI_Write(Bitu port,Bitu val,Bitu iolen) {
	(void)iolen;
	if (adapter != NULL) adapter->write((unsigned int)(port - adapter->base),(uint8_t)val);
}

/* ------------------------------------------------------------------------------------------
 * Adaptec AHA-1542B
 * ------------------------------------------------------------------------------------------ */

enum {
	/* status */
	AHA_STST = 0x80, AHA_INIT = 0x20, AHA_IDLE = 0x10, AHA_DF = 0x04, AHA_INVDCMD = 0x01,
	/* control */
	AHA_HRST = 0x80, AHA_SRST = 0x40, AHA_IRST = 0x20, AHA_SCRST = 0x10,
	/* interrupt flags */
	AHA_ANYINTR = 0x80, AHA_HACC = 0x04, AHA_MBOA = 0x02, AHA_MBIF = 0x01
};

/* host status of a CCB */
enum {
	AHA_HS_OK = 0x00, AHA_HS_SELTO = 0x11, AHA_HS_RUN = 0x12, AHA_HS_BADMBO = 0x15, AHA_HS_BADOP = 0x16,
	AHA_HS_BADDIR = 0x18, AHA_HS_BADCCB = 0x1A
};


#define AHA_MAX_SEGMENTS	17u
#define AHA_RESET_MS		50.0	/* self-test after a hard reset */
#define AHA_COMMAND_MS		0.05	/* the card takes a CCB, or returns one */

/* event values: 0-7 the command of this SCSI ID goes on, then */
#define AHA_EV_RESET_DONE	8u
#define AHA_EV_MAILBOX_IN	9u	/* a mailbox in was still in use */
#define AHA_EV_INTERRUPT	10u	/* the next interrupt reason */

struct AHA_Segment {
	uint32_t	addr = 0;
	uint32_t	len = 0;
};

/* the command that a SCSI ID works on */
struct AHA_Command {
	enum Kind { None = 0, Drive, Done, NoTarget };

	uint32_t	kind = None;
	uint32_t	ccb = 0;		/* address */
	uint8_t		op = 0,ctrl = 0,cdblen = 0,senselen = 0;
	uint32_t	total = 0,moved = 0;	/* bytes of the host's buffer, bytes moved */
	uint8_t		overrun = 0;		/* the target had more data than the buffer */
	uint8_t		moving = 0;		/* the data phase waits for the end of the transfer */
	std::vector<AHA_Segment> seg;
};

struct AHA_Answer {
	uint32_t	ccb;
	uint8_t		code;
};

class AHA1542 : public SCSIAdapter {
public:
	uint8_t		dma;

	uint8_t		status = 0;
	uint8_t		intr = 0;		/* interrupt flags the guest sees */
	std::deque<uint8_t> intr_wait;		/* reasons that wait for the guest to clear those */

	/* adapter command */
	uint8_t		cmd = 0;
	uint32_t	cmd_need = 0;		/* parameter bytes to come */
	bool		cmd_active = false;
	std::vector<uint8_t> param;
	std::deque<uint8_t> out;		/* answer bytes */

	/* mailboxes */
	uint32_t	mb_count = 0,mb_addr = 0,mbo_pos = 0,mbi_pos = 0;
	bool		mbo_interrupt = false;
	std::deque<AHA_Answer> answers;		/* CCBs to return */

	/* settings */
	bool		selto_on = true;
	uint32_t	selto_ms = 250;
	uint8_t		bus_on = 11,bus_off = 4,speed = 0;
	uint8_t		ram[64] = {};		/* channel 2 buffer */
	uint8_t		fifo[54] = {};

	AHA_Command	active[SCSI_MAX_TARGETS];
	std::deque<uint32_t> waiting;		/* CCBs whose target is busy */
	uint8_t		signature = 0;		/* next letter at port +3 */

	AHA1542(uint16_t base_,uint8_t irq_,uint8_t dma_) : SCSIAdapter(base_,irq_),dma(dma_) {
		AHA1542::power_on();
	}

	uint8_t kind(void) const override { return 1; }
	void install(void) override;
	bool irq_level(void) const override { return intr != 0 && irq_on; }
	void power_on(void) override;
	void reset(bool hard);
	void event(unsigned int v) override;
	uint8_t read(unsigned int reg) override;
	void write(unsigned int reg,uint8_t v) override;

	void target_ready(unsigned int id) override { schedule(id,AHA_COMMAND_MS); }

	void state(SCSIStateOut &s) override { fields(s); }
	void state(SCSIStateIn &s) override { fields(s); }

	virtual uint8_t board_id(void) const { return 0x41; } /* AHA-1540B/1542B */

protected:
	/* what the BusLogic cards have and the AHA-1542B does not */
	uint32_t	addr_mask = 0xFFFFFFu;	/* the address lines */
	uint32_t	max_segments = AHA_MAX_SEGMENTS;
	double		bytes_per_ms = 5000.0;	/* 5 MB/s, both the SCSI bus and the card's default DMA speed */
	double		soft_reset_ms = 0;	/* self-test after a soft reset */
	bool		irq_on = true;
	bool		mode32 = false;		/* mailboxes and CCBs with 32-bit addresses */
	bool		strict = false;		/* look at the next mailbox only */

	virtual bool command_start(uint8_t c);
	virtual void command_run(void);
	virtual bool command_quiet(void) const { return cmd == 0x05; }	/* no interrupt when it is done */
	void command_done(void);
	void command_invalid(void);

	void write_guest(uint32_t a,uint8_t v) const { phys_writeb((PhysPt)(a & addr_mask),v); }
	uint8_t read_guest(uint32_t a) const { return phys_readb((PhysPt)(a & addr_mask)); }
	uint32_t read_addr3(uint32_t a) const {
		return ((uint32_t)read_guest(a) << 16u) | ((uint32_t)read_guest(a + 1u) << 8u) | read_guest(a + 2u);
	}
	uint32_t read_addr4(uint32_t a) const {
		return read_guest(a) | ((uint32_t)read_guest(a + 1u) << 8u) | ((uint32_t)read_guest(a + 2u) << 16u) | ((uint32_t)read_guest(a + 3u) << 24u);
	}
	/* a length or an address of a CCB or a scatter/gather list */
	uint32_t read_value(uint32_t a) const { return mode32 ? read_addr4(a) : read_addr3(a); }
	unsigned int target_of(uint32_t ccb) const { return mode32 ? read_guest(ccb + 16u) : (read_guest(ccb + 1u) >> 5u); }

	template <class S> void fields(S &s);
	void update_irq(void) { PIC_SetIRQLine(irq,PIC_LINE_SCSI,irq_level()); }

private:
	void interrupt(uint8_t reason);
	void clear_interrupt(void);
	void forget_commands(void);

	void command_end(void);

	void scan_mailboxes(void);
	void start(uint32_t ccb);
	void abort(uint32_t ccb);
	void go_on(unsigned int id);
	void finish(unsigned int id,uint8_t host,uint8_t target);
	void return_ccb(uint32_t ccb,uint8_t code);
	void flush_answers(void);
	void start_waiting(void);
	size_t move(AHA_Command &c,uint8_t *p,size_t len,bool to_host);
};

/* ------------------------------------------------------------------------------------------
 * Interrupt, reset
 * ------------------------------------------------------------------------------------------ */

void AHA1542::interrupt(uint8_t reason) {
	if (intr != 0 || !intr_wait.empty()) {
		intr_wait.push_back(reason);
		return;
	}
	intr = (uint8_t)(AHA_ANYINTR | reason);
	update_irq();
}

void AHA1542::clear_interrupt(void) {
	status &= (uint8_t)~AHA_INVDCMD;
	if (intr == 0) return;
	intr = 0;
	update_irq();
	if (!intr_wait.empty()) schedule(AHA_EV_INTERRUPT,0.01);
}

void AHA1542::forget_commands(void) {
	for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) {
		if (active[i].kind == AHA_Command::Drive) bus.abort(i);
		active[i] = AHA_Command();
	}
	waiting.clear();
	answers.clear();
	PIC_RemoveEvents(AHA_Event);
}

void AHA1542::power_on(void) {
	reset(true);
	PIC_RemoveEvents(AHA_Event);
	bus.power_on();
	status = AHA_INIT | AHA_IDLE;
}

void AHA1542::reset(bool hard) {
	forget_commands();
	intr_wait.clear();
	intr = 0;
	irq_on = true;
	update_irq();
	cmd_active = false;
	cmd_need = 0;
	param.clear();
	out.clear();
	mb_count = mb_addr = mbo_pos = mbi_pos = 0;
	mbo_interrupt = false;
	mode32 = strict = false;
	selto_on = true;
	selto_ms = 250;
	bus_on = 11;
	bus_off = 4;
	speed = 0;
	if (hard) {
		bus.reset();
		status = AHA_STST;
		schedule(AHA_EV_RESET_DONE,AHA_RESET_MS);
	}
	else if (soft_reset_ms != 0) {
		status = AHA_STST;
		schedule(AHA_EV_RESET_DONE,soft_reset_ms);
	}
	else {
		status = AHA_INIT | AHA_IDLE;
	}
}

/* ------------------------------------------------------------------------------------------
 * Adapter commands
 * ------------------------------------------------------------------------------------------ */

/* a command byte: false if the card does not know it */
bool AHA1542::command_start(uint8_t c) {
	switch (c) {
		case 0x00: cmd_need = 0; break;		/* no operation */
		case 0x01: cmd_need = 4; break;		/* set up the mailboxes */
		case 0x04: cmd_need = 0; break;		/* inquiry */
		case 0x05: cmd_need = 1; break;		/* interrupt for a free mailbox out */
		case 0x06: cmd_need = 4; break;		/* selection time-out */
		case 0x07: cmd_need = 1; break;		/* bus-on time */
		case 0x08: cmd_need = 1; break;		/* bus-off time */
		case 0x09: cmd_need = 1; break;		/* DMA speed */
		case 0x0A: cmd_need = 0; break;		/* installed devices */
		case 0x0B: cmd_need = 0; break;		/* configuration */
		case 0x0D: cmd_need = 1; break;		/* setup data */
		case 0x1A: case 0x1B:			/* write, read the channel 2 buffer */
		case 0x1C: case 0x1D: cmd_need = 3; break; /* write, read the FIFO buffer */
		case 0x1F: cmd_need = 1; break;		/* echo */
		case 0x21: cmd_need = 1; break;		/* set options: a length, then as many bytes */
		default: return false;
	}
	return true;
}

void AHA1542::command_invalid(void) {
	cmd_active = false;
	status |= AHA_IDLE | AHA_INVDCMD;
	interrupt(AHA_HACC);
}

void AHA1542::command_end(void) {
	cmd_active = false;
	status |= AHA_IDLE;
	status &= (uint8_t)~AHA_DF;
	if (!command_quiet()) interrupt(AHA_HACC);
}

/* all the parameters are here */
void AHA1542::command_run(void) {
	const auto addr = [&](size_t i) { return ((uint32_t)param[i] << 16u) | ((uint32_t)param[i + 1] << 8u) | param[i + 2]; };

	switch (cmd) {
		case 0x01:
			if (param[0] == 0) { command_invalid(); return; }
			mb_count = param[0];
			mb_addr = addr(1);
			mbo_pos = mbi_pos = 0;
			mode32 = false;
			status &= (uint8_t)~AHA_INIT;
			LOG(LOG_MISC,LOG_DEBUG)("SCSI: %u mailboxes at %06Xh",(unsigned int)mb_count,(unsigned int)mb_addr);
			break;
		case 0x04:
			/* board ID, standard options, firmware revision. (Drivers do without scatter/gather if the revision of an
			 * AHA-1542B is 33h, which had a fault, or if command 21h is missing.) */
			out = { board_id(),0x30,0x32,0x30 };
			break;
		case 0x05:
			mbo_interrupt = param[0] != 0;
			break;
		case 0x06:
			selto_on = param[0] != 0;
			selto_ms = ((uint32_t)param[2] << 8u) | param[3];
			break;
		case 0x07: bus_on = param[0]; break;
		case 0x08: bus_off = param[0]; break;
		case 0x09: speed = param[0]; break;
		case 0x0A:
			for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) out.push_back(IDE_SCSI_Present(i) ? 0x01 : 0x00);
			break;
		case 0x0B:
			out.push_back((uint8_t)(1u << dma));
			out.push_back((uint8_t)(1u << (irq - 9u)));
			out.push_back(HOST_SCSI_ID);
			break;
		case 0x0D: {
			std::vector<uint8_t> d(256,0);
			d[1] = speed;
			d[2] = bus_on;
			d[3] = bus_off;
			d[4] = (uint8_t)mb_count;
			d[5] = (uint8_t)(mb_addr >> 16u);
			d[6] = (uint8_t)(mb_addr >> 8u);
			d[7] = (uint8_t)mb_addr;
			const size_t n = param[0] != 0 ? param[0] : 256u;
			out.assign(d.begin(),d.begin() + (std::ptrdiff_t)n);
			break;
		}
		case 0x1A: for (unsigned int i=0;i < sizeof(ram);i++) ram[i] = read_guest(addr(0) + i); break;
		case 0x1B:
			for (unsigned int i=0;i < sizeof(ram);i++) write_guest(addr(0) + i,ram[i]);
			MEM_CodeWritten((PhysPt)addr(0),sizeof(ram));
			break;
		case 0x1C: for (unsigned int i=0;i < sizeof(fifo);i++) fifo[i] = read_guest(addr(0) + i); break;
		case 0x1D:
			for (unsigned int i=0;i < sizeof(fifo);i++) write_guest(addr(0) + i,fifo[i]);
			MEM_CodeWritten((PhysPt)addr(0),sizeof(fifo));
			break;
		case 0x1F: out.push_back(param[0]); break;
		case 0x21:
			if (param.size() == 1 && param[0] != 0) { cmd_need = param[0]; return; }
			break;
		default: break;
	}

	command_done();
}

void AHA1542::command_done(void) {
	if (!out.empty()) status |= AHA_DF; /* ends when the guest has read it */
	else command_end();
}

uint8_t AHA1542::read(unsigned int reg) {
	switch (reg) {
		case 0: return status;
		case 1: {
			if (out.empty()) return 0x00;
			const uint8_t v = out.front();
			out.pop_front();
			if (out.empty()) command_end();
			return v;
		}
		case 2: return intr;
		case 3: {
			const uint8_t v = (uint8_t)"ADAP"[signature];
			signature = (uint8_t)((signature + 1u) & 3u);
			return v;
		}
		default: return 0xFF;
	}
}

void AHA1542::write(unsigned int reg,uint8_t v) {
	if (reg == 0) {
		if (v & (AHA_HRST | AHA_SRST)) { reset((v & AHA_HRST) != 0); return; }
		if (v & AHA_SCRST) { forget_commands(); bus.reset(); }
		if (v & AHA_IRST) clear_interrupt();
		return;
	}
	if (reg != 1 || (status & AHA_STST)) return;

	if (cmd_active) {
		if (cmd_need == 0) return; /* it waits for the guest to read the answer */
		param.push_back(v);
		if (--cmd_need == 0) command_run();
		return;
	}

	/* look at the mailboxes: the only command that is taken while the card works, it does not interrupt when done */
	if (v == 0x02 && !(status & AHA_INIT)) {
		scan_mailboxes();
		return;
	}

	cmd = v;
	param.clear();
	out.clear();
	status &= (uint8_t)~(AHA_IDLE | AHA_INVDCMD | AHA_DF);
	cmd_active = true;
	if (!command_start(v)) {
		LOG(LOG_MISC,LOG_DEBUG)("SCSI: the %s does not have adapter command %02Xh",name(),v);
		command_invalid();
	}
	else if (cmd_need == 0) command_run();
}

/* ------------------------------------------------------------------------------------------
 * Mailboxes and CCBs
 * ------------------------------------------------------------------------------------------ */

void AHA1542::scan_mailboxes(void) {
	const uint32_t first = mbo_pos;

	for (uint32_t n=0;n < mb_count;n++) {
		const uint32_t pos = (first + n) % mb_count,box = mb_addr + pos * (mode32 ? 8u : 4u);
		const uint32_t code_at = mode32 ? box + 7u : box;
		const uint8_t code = read_guest(code_at);
		if (code == 0 && strict) return;
		if (code != 0) {
			const uint32_t ccb = mode32 ? read_addr4(box) : read_addr3(box + 1u);
			write_guest(code_at,0);
			mbo_pos = (pos + 1u) % mb_count;	/* the next time it goes on after the last one that it found */
			if (mbo_interrupt) interrupt(AHA_MBOA);
			if (code == 1) start(ccb);
			else if (code == 2) abort(ccb);
			else {
				write_guest(ccb + 14u,AHA_HS_BADMBO);
				return_ccb(ccb,4);
			}
		}
	}
}

void AHA1542::return_ccb(uint32_t ccb,uint8_t code) {
	answers.push_back({ ccb,code });
	flush_answers();
}

void AHA1542::flush_answers(void) {
	while (!answers.empty() && mb_count != 0) {
		const uint32_t box = mb_addr + (mb_count + mbi_pos) * (mode32 ? 8u : 4u);
		const uint32_t code_at = mode32 ? box + 7u : box;
		if (read_guest(code_at) != 0) {
			/* the guest has not emptied it yet */
			schedule(AHA_EV_MAILBOX_IN,1.0);
			return;
		}
		const AHA_Answer a = answers.front();
		answers.pop_front();
		if (mode32) {
			for (unsigned int i=0;i < 4;i++) write_guest(box + i,(uint8_t)(a.ccb >> (i * 8u)));
			write_guest(box + 4u,read_guest(a.ccb + 14u));	/* host status */
			write_guest(box + 5u,read_guest(a.ccb + 15u));	/* target status */
		}
		else {
			write_guest(box + 1u,(uint8_t)(a.ccb >> 16u));
			write_guest(box + 2u,(uint8_t)(a.ccb >> 8u));
			write_guest(box + 3u,(uint8_t)a.ccb);
		}
		write_guest(code_at,a.code);
		mbi_pos = (mbi_pos + 1u) % mb_count;
		interrupt(AHA_MBIF);
	}
}

void AHA1542::start(uint32_t ccb) {
	const unsigned int id = target_of(ccb);

	if (id >= SCSI_MAX_TARGETS) { /* a wide SCSI ID on a narrow bus */
		write_guest(ccb + 14u,AHA_HS_SELTO);
		write_guest(ccb + 15u,SCSI_GOOD);
		return_ccb(ccb,4);
		return;
	}
	if (active[id].kind != AHA_Command::None) {
		waiting.push_back(ccb);
		return;
	}

	AHA_Command &c = active[id];
	c = AHA_Command();
	c.kind = AHA_Command::Done;
	c.ccb = ccb;
	c.op = read_guest(ccb);
	c.ctrl = read_guest(ccb + 1u);
	c.cdblen = read_guest(ccb + 2u);
	c.senselen = read_guest(ccb + 3u);

	const bool list = c.op == 2 || c.op == 4;
	const uint32_t len = read_value(ccb + 4u),data = read_value(ccb + (mode32 ? 8u : 7u));
	const uint32_t half = mode32 ? 4u : 3u,entry = half * 2u;	/* an entry of the list: length, address */

	if (c.op == 0x81) { /* bus device reset */
		if (!IDE_SCSI_Present(id)) c.kind = AHA_Command::NoTarget;
		else bus.reset_drive(id);
		schedule(id,c.kind == AHA_Command::NoTarget ? (double)selto_ms : AHA_COMMAND_MS);
		return;
	}
	if (c.op != 0 && !list && c.op != 3) {
		finish(id,AHA_HS_BADOP,SCSI_GOOD);
		return;
	}
	if (c.cdblen == 0 || c.cdblen > 12 || (list && (len % entry != 0 || len > max_segments * entry))) {
		finish(id,AHA_HS_BADCCB,SCSI_GOOD);
		return;
	}
	/* both direction bits: no data are moved */
	if ((c.ctrl & 0x18) != 0x18) {
		if (list) {
			for (uint32_t i=0;i < len / entry;i++) {
				AHA_Segment s;
				s.len = read_value(data + i * entry);
				s.addr = read_value(data + i * entry + half);
				c.total += s.len;
				c.seg.push_back(s);
			}
		}
		else if (len != 0) {
			AHA_Segment s;
			s.len = len;
			s.addr = data;
			c.total = len;
			c.seg.push_back(s);
		}
	}

	/* nobody answers the selection. (The card does not wait forever even if the time-out is turned off.) */
	if (id == HOST_SCSI_ID || !IDE_SCSI_Present(id)) {
		c.kind = AHA_Command::NoTarget;
		schedule(id,(selto_on && selto_ms != 0) ? (double)selto_ms : 250.0);
		return;
	}

	uint8_t cdb[12] = {};
	for (unsigned int i=0;i < c.cdblen;i++) cdb[i] = read_guest(ccb + 18u + i);
	c.kind = AHA_Command::Drive;
	if (bus.command(id,mode32 ? (read_guest(ccb + 17u) & 0x1Fu) : (c.ctrl & 7u),cdb)) schedule(id,AHA_COMMAND_MS);
}

/* move data between the target and the host's buffer, returns how many bytes */
size_t AHA1542::move(AHA_Command &c,uint8_t *p,size_t len,bool to_host) {
	size_t done = 0;
	uint32_t at = 0;

	for (const AHA_Segment &s : c.seg) {
		if (done >= len) break;
		if (c.moved >= at + s.len) { at += s.len; continue; }
		const uint32_t off = c.moved - at;
		const size_t k = (std::min)((size_t)(s.len - off),len - done);
		const uint32_t a = s.addr + off;
		if (to_host) {
			for (size_t i=0;i < k;i++) write_guest(a + (uint32_t)i,p[done + i]);
			MEM_CodeWritten((PhysPt)(a & addr_mask),k); /* code may have been loaded here */
		}
		else {
			for (size_t i=0;i < k;i++) p[done + i] = read_guest(a + (uint32_t)i);
		}
		c.moved += (uint32_t)k;
		done += k;
		at += s.len;
	}
	if (done < len) c.overrun = 1;
	return done;
}

/* the event of a SCSI ID: its command goes on */
void AHA1542::go_on(unsigned int id) {
	AHA_Command &c = active[id];

	switch (c.kind) {
		case AHA_Command::NoTarget:
			finish(id,AHA_HS_SELTO,SCSI_GOOD);
			return;
		case AHA_Command::Done:
			finish(id,AHA_HS_OK,SCSI_GOOD);
			return;
		case AHA_Command::Drive:
			break;
		default:
			return;
	}

	if (!IDE_SCSI_Present(id)) { /* detached in the meantime */
		finish(id,AHA_HS_SELTO,SCSI_GOOD);
		return;
	}

	uint8_t *p;
	size_t len;
	const SCSIPhase ph = bus.phase(id,p,len);

	if (ph == SCSIPhase::Busy) return;
	if (ph == SCSIPhase::Status) {
		finish(id,AHA_HS_OK,bus.status(id));
		return;
	}

	const bool to_host = ph == SCSIPhase::DataIn;
	if (c.total != 0 && (c.ctrl & (to_host ? 0x10 : 0x08)) != 0) {
		bus.abort(id);
		finish(id,AHA_HS_BADDIR,SCSI_GOOD);
		return;
	}
	if (!c.moving) {
		/* it takes as long as the bus does */
		c.moving = 1;
		schedule(id,(double)len / bytes_per_ms);
		return;
	}
	c.moving = 0;
	const size_t k = move(c,p,len,to_host);
	if (!to_host && k < len) memset(p + k,0,len - k);
	bus.data_done(id);
	schedule(id,AHA_COMMAND_MS);
}

void AHA1542::finish(unsigned int id,uint8_t host,uint8_t target) {
	AHA_Command c;
	std::swap(c,active[id]);
	PIC_RemoveSpecificEvents(AHA_Event,id);

	const uint32_t left = c.total - c.moved;

	if (target == SCSI_CHECK_CONDITION && c.senselen != 1) {
		/* automatic REQUEST SENSE, to the room after the SCSI command or where the CCB says */
		uint8_t s[256];
		const size_t n = bus.take_sense(id,s,c.senselen != 0 ? c.senselen : 14u);
		const uint32_t to = mode32 ? read_addr4(c.ccb + 36u) : (c.ccb + 18u + c.cdblen);
		for (size_t i=0;i < n;i++) write_guest(to + (uint32_t)i,s[i]);
	}

	if (c.op == 3 || c.op == 4) {
		if (mode32) {
			for (unsigned int i=0;i < 4;i++) write_guest(c.ccb + 4u + i,(uint8_t)(left >> (i * 8u)));
		}
		else {
			write_guest(c.ccb + 4u,(uint8_t)(left >> 16u));
			write_guest(c.ccb + 5u,(uint8_t)(left >> 8u));
			write_guest(c.ccb + 6u,(uint8_t)left);
		}
	}

	/* the length is only checked if the CCB has the direction. The residual length tells of too few data */
	if (host == AHA_HS_OK && target == SCSI_GOOD && (c.ctrl & 0x18) != 0) {
		if (c.overrun || (left != 0 && (c.op == 0 || c.op == 2))) host = AHA_HS_RUN;
	}

	write_guest(c.ccb + 14u,host);
	write_guest(c.ccb + 15u,target);
	return_ccb(c.ccb,(host == AHA_HS_OK && target == SCSI_GOOD) ? 1 : 4);
	start_waiting();
}

/* CCBs for targets that are free again, in the order they came */
void AHA1542::start_waiting(void) {
	for (size_t i=0;i < waiting.size();) {
		const uint32_t ccb = waiting[i];
		const unsigned int id = target_of(ccb);
		if (id < SCSI_MAX_TARGETS && active[id].kind != AHA_Command::None) { i++; continue; }
		waiting.erase(waiting.begin() + (std::ptrdiff_t)i);
		start(ccb);
		i = 0;
	}
}

void AHA1542::abort(uint32_t ccb) {
	const auto w = std::find(waiting.begin(),waiting.end(),ccb);
	if (w != waiting.end()) {
		waiting.erase(w);
		return_ccb(ccb,2);
		return;
	}
	for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) {
		if (active[i].kind == AHA_Command::None || active[i].ccb != ccb) continue;
		if (active[i].kind == AHA_Command::Drive) bus.abort(i);
		active[i] = AHA_Command();
		PIC_RemoveSpecificEvents(AHA_Event,i);
		return_ccb(ccb,2);
		start_waiting();
		return;
	}
	return_ccb(ccb,3);
}

void AHA1542::event(unsigned int v) {
	if (v < SCSI_MAX_TARGETS) go_on(v);
	else if (v == AHA_EV_RESET_DONE) status = AHA_INIT | AHA_IDLE;
	else if (v == AHA_EV_MAILBOX_IN) flush_answers();
	else if (v == AHA_EV_INTERRUPT && intr == 0 && !intr_wait.empty()) {
		intr = (uint8_t)(AHA_ANYINTR | intr_wait.front());
		intr_wait.pop_front();
		update_irq();
	}
}

void AHA1542::install(void) {
	rh.Install(base,SCSI_Read,IO_MB,4);
	wh.Install(base,SCSI_Write,IO_MB,4);
}

template <class S> void AHA1542::fields(S &s) {
	bus.state(s);
	s(status); s(intr); s.list(intr_wait);
	s(cmd); s(cmd_need); s(cmd_active); s.list(param); s.list(out);
	s(mb_count); s(mb_addr); s(mbo_pos); s(mbi_pos); s(mbo_interrupt); s.list(answers);
	s(selto_on); s(selto_ms); s(bus_on); s(bus_off); s(speed); s(ram); s(fifo);
	for (AHA_Command &c : active) {
		s(c.kind); s(c.ccb); s(c.op); s(c.ctrl); s(c.cdblen); s(c.senselen);
		s(c.total); s(c.moved); s(c.overrun); s(c.moving);
		s.list(c.seg);
	}
	s.list(waiting);
	s(signature);
}

/* ------------------------------------------------------------------------------------------
 * Adaptec AHA-1542CP: an AHA-1542 with ISA Plug & Play. From the AHA-1542C on the card's BIOS can lock the mailboxes,
 * so that a driver that does not know the BIOS' larger disk geometries fails to start (extended translation). Drivers read
 * the lock with command 28h and unlock the mailboxes with 29h. There is no BIOS here, so there is nothing to unlock.
 * Not emulated: the floppy controller, SCAM, and the commands for the EEPROM.
 * ------------------------------------------------------------------------------------------ */

class AHA1542CP : public AHA1542 {
public:
	AHA1542CP(uint16_t base_,uint8_t irq_,uint8_t dma_) : AHA1542(base_,irq_,dma_) {}

	uint8_t kind(void) const override { return 6; }
	uint8_t board_id(void) const override { return 0x46; } /* the firmware revision is not known, it is that of the 1542B */
	void install(void) override { configure(base,irq,dma,true); }
	bool irq_level(void) const override { return active_card && AHA1542::irq_level(); }

	void configure(uint16_t newbase,uint8_t newirq,uint8_t newdma,bool active) {
		if (newirq != irq) PIC_SetIRQLine(irq,PIC_LINE_SCSI,false);
		if (mapped) {
			rh.Uninstall();
			wh.Uninstall();
		}
		base = newbase;
		irq = newirq;
		dma = newdma;
		active_card = active;
		mapped = active && base != 0;
		if (mapped) AHA1542::install();
		update_irq();
	}
	/* from a save state: the IRQ line is in the state of the PIC, which is loaded already */
	void state_configure(uint16_t newbase,uint8_t newirq,uint8_t newdma,bool active) {
		intr = 0;
		configure(newbase,newirq,newdma,active);
	}

protected:
	bool command_start(uint8_t c) override {
		switch (c) {
			case 0x28: cmd_need = 0; return true;	/* extended BIOS information */
			case 0x29: cmd_need = 2; return true;	/* mailbox interface: 0, lock code */
			default: return AHA1542::command_start(c);
		}
	}
	void command_run(void) override {
		if (cmd == 0x28) {
			out = { 0x00,0x00 };	/* extended translation off, no lock */
			command_done();
		}
		else if (cmd == 0x29) command_done();
		else AHA1542::command_run();
	}

private:
	bool		mapped = false;
	bool		active_card = true;
};

/* ------------------------------------------------------------------------------------------
 * The SCSI bus with its phases, for the cards whose driver sees them: one target is connected, and asks for (or offers)
 * one byte after the other
 * ------------------------------------------------------------------------------------------ */

enum {
	/* 80h C/D, 40h I/O, 20h MSG, as in SCSISIG of the AIC-6260 */
	PH_DATAOUT = 0x00, PH_DATAIN = 0x40, PH_COMMAND = 0x80, PH_STATUS = 0xC0, PH_MSGOUT = 0xA0, PH_MSGIN = 0xE0,
	PH_MASK = 0xE0,
	PH_NONE = 0xFF		/* after the messages the target leaves the bus */
};

class SCSIPhaseAdapter : public SCSIAdapter {
public:
	SCSIPhaseAdapter(uint16_t base_,uint8_t irq_) : SCSIAdapter(base_,irq_) {}

	void target_ready(unsigned int id) override { schedule(id,0.001); }

protected:
	enum BusState { Free = 0, Arbitration, Selection, Connected };

	uint32_t	bstate = Free;
	uint8_t		target = 0,lun = 0;
	uint8_t		atn = 0,req = 0;
	uint8_t		phase = PH_DATAOUT;
	uint8_t		resume = PH_COMMAND;	/* the phase after the message */
	uint8_t		running = 0;		/* the target has a command */
	uint8_t		waiting = 0;		/* and works on it */
	uint32_t	done = 0;		/* bytes of its data that went over the bus */
	std::vector<uint8_t> msg_out,cdb;
	std::deque<uint8_t> msg_in;

	/* what the chip does then */
	virtual void bus_free(void) = 0;
	virtual void ask(void) { req = 1; }
	virtual void unask(void) { req = 0; }
	virtual void phase_changed(void) {}

	bool selectable(void) const { return target != HOST_SCSI_ID && IDE_SCSI_Present(target); }
	void connected(void);
	void enter(uint8_t p);
	void want(uint8_t p);
	void advance(void);
	void byte_out(uint8_t v);
	uint8_t byte_in(bool take);
	void data_moved(size_t len,size_t n = 1);
	void messages(void);
	void execute(void);
};

/* the length of a SCSI command is in its group */
static unsigned int cdb_length(uint8_t op) {
	switch (op >> 5u) {
		case 0: return 6;
		case 5: return 12;
		default: return 10;
	}
}

/* the target answered to the selection */
void SCSIPhaseAdapter::connected(void) {
	bstate = Connected;
	lun = 0;
	running = waiting = 0;
	cdb.clear();
	want(PH_COMMAND);
}

/* the target changes the phase and asks for the first byte */
void SCSIPhaseAdapter::enter(uint8_t p) {
	if (p == PH_NONE) { bus_free(); return; }
	if (p != phase) phase_changed();
	phase = p;
	ask();
}

/* the target would go to this phase, but if the initiator has a message (ATN) that comes first */
void SCSIPhaseAdapter::want(uint8_t p) {
	if (atn) {
		resume = p;
		msg_out.clear();
		enter(PH_MSGOUT);
	}
	else enter(p);
}

/* the command goes on */
void SCSIPhaseAdapter::advance(void) {
	uint8_t *p;
	size_t len;

	if (!IDE_SCSI_Present(target)) { bus_free(); return; } /* detached in the meantime */
	done = 0;
	waiting = 0;
	switch (bus.phase(target,p,len)) {
		case SCSIPhase::Busy: waiting = 1; break;
		case SCSIPhase::DataIn: want(PH_DATAIN); break;
		case SCSIPhase::DataOut: want(PH_DATAOUT); break;
		case SCSIPhase::Status: want(PH_STATUS); break;
	}
}

void SCSIPhaseAdapter::execute(void) {
	uint8_t c[12] = {};
	memcpy(c,cdb.data(),(std::min)(cdb.size(),sizeof(c)));
	running = waiting = 1;
	if (bus.command(target,lun != 0 ? lun : (c[1] >> 5u),c)) advance();
}

/* the initiator's messages, when it has no more */
void SCSIPhaseAdapter::messages(void) {
	bool reject = false;

	for (size_t i=0;i < msg_out.size();i++) {
		const uint8_t m = msg_out[i];
		if (m & 0x80) lun = m & 7u;		/* IDENTIFY */
		else if (m == 0x01) {			/* extended: transfer rate, width. Refused: asynchronous, 8 bits */
			i += i + 1u < msg_out.size() ? (msg_out[i + 1u] != 0 ? msg_out[i + 1u] : 256u) + 1u : 0u;
			reject = true;
		}
		else if (m >= 0x20 && m <= 0x2F) {	/* queue tag */
			i++;
			reject = true;
		}
		else if (m == 0x06 || m == 0x0D || m == 0x0E) { /* ABORT, ABORT TAG, CLEAR QUEUE */
			if (running) bus.abort(target);
			bus_free();
			return;
		}
		else if (m == 0x0C) {			/* BUS DEVICE RESET */
			bus.reset_drive(target);
			bus_free();
			return;
		}
		else if (m != 0x05 && m != 0x07 && m != 0x08 && m != 0x09) reject = true; /* (error, reject, no operation) */
	}
	msg_out.clear();
	if (reject) {
		msg_in = { 0x07 };			/* MESSAGE REJECT */
		enter(PH_MSGIN);
	}
	else enter(resume);
}

/* n bytes of the target's data, a part of len bytes, have moved: is the part complete */
void SCSIPhaseAdapter::data_moved(size_t len,size_t n) {
	done += (uint32_t)n;
	if (done < len) { ask(); return; }
	unask();
	bus.data_done(target);
	advance();
}

/* a byte from the initiator */
void SCSIPhaseAdapter::byte_out(uint8_t v) {
	uint8_t *p;
	size_t len;

	switch (phase) {
		case PH_MSGOUT:
			msg_out.push_back(v);
			if (atn && msg_out.size() < 256) ask();
			else { unask(); messages(); }
			break;
		case PH_COMMAND:
			cdb.push_back(v);
			if (cdb.size() < cdb_length(cdb[0])) ask();
			else { unask(); execute(); }
			break;
		case PH_DATAOUT:
			bus.phase(target,p,len);
			if (done < len) p[done] = v;
			data_moved(len);
			break;
		default:
			break;
	}
}

/* the byte on the bus from the target; take: with the handshake */
uint8_t SCSIPhaseAdapter::byte_in(bool take) {
	uint8_t *p,v = 0;
	size_t len;

	switch (phase) {
		case PH_DATAIN:
			bus.phase(target,p,len);
			if (done < len) v = p[done];
			if (take) data_moved(len);
			break;
		case PH_STATUS:
			v = bus.status(target);
			if (take) {
				unask();
				running = 0;
				resume = PH_NONE;
				msg_in = { 0x00 };	/* COMMAND COMPLETE */
				want(PH_MSGIN);
			}
			break;
		case PH_MSGIN:
			if (!msg_in.empty()) v = msg_in.front();
			if (take) {
				if (!msg_in.empty()) msg_in.pop_front();
				unask();
				if (!msg_in.empty()) ask();
				else want(resume);
			}
			break;
		default:
			break;
	}
	return v;
}

/* ------------------------------------------------------------------------------------------
 * Adaptec AHA-1520: AIC-6260
 * ------------------------------------------------------------------------------------------ */

enum {
	/* SCSISEQ */
	SEQ_ENSELO = 0x40, SEQ_ENAUTOATNO = 0x08, SEQ_SCSIRSTO = 0x01,
	/* SXFRCTL0, 1 */
	SX0_SCSIEN = 0x80, SX0_DMAEN = 0x40, SX0_CLRSTCNT = 0x10, SX0_SPIOEN = 0x08, SX0_CLRCH1 = 0x02,
	SX1_BITBUCKET = 0x80, SX1_ENSTIMER = 0x04,
	/* SSTAT0, 1 */
	ST0_SELDO = 0x40, ST0_SELINGO = 0x10, ST0_SWRAP = 0x08, ST0_SDONE = 0x04, ST0_SPIORDY = 0x02,
	ST1_SELTO = 0x80, ST1_ATN = 0x40, ST1_SCSIRSTI = 0x20, ST1_PHASEMIS = 0x10, ST1_BUSFREE = 0x08,
	ST1_PHASECHG = 0x02, ST1_REQINIT = 0x01,
	/* DMACNTRL0 */
	DC0_ENDMA = 0x80, DC0_DWORDPIO = 0x10, DC0_WRITE = 0x08, DC0_INTEN = 0x04, DC0_RSTFIFO = 0x02, DC0_SWINT = 0x01,
	/* DMACNTRL1 */
	DC1_ENSTK32 = 0x40,
	/* DMASTAT */
	DS_WORDRDY = 0x40, DS_INTSTAT = 0x20, DS_FULL = 0x10, DS_HALF = 0x04, DS_EMPTY = 0x08,
	DS_DWORDRDY = 0x02
};

#define AIC_FIFO_BYTES		128u
#define AIC_EV_SELECT		8u	/* event: the next step of a selection */
#define AIC_ARBITRATION_MS	0.003
#define AIC_SELECTION_MS	0.002

class AHA152x : public SCSIPhaseAdapter {
public:
	/* pnp: the Plug & Play card has the AIC-6360, the other one the AIC-6260 */
	AHA152x(uint16_t base_,uint8_t irq_,bool pnp) : SCSIPhaseAdapter(base_,irq_),aic6360(pnp) {
		AHA152x::power_on();
	}

	uint8_t kind(void) const override { return aic6360 ? 3 : 2; }
	void install(void) override;
	void configure(uint16_t newbase,uint8_t newirq,bool active);
	void state_configure(uint16_t newbase,uint8_t newirq,bool active);
	void power_on(void) override;
	void event(unsigned int v) override;
	uint8_t read(unsigned int reg) override;
	void write(unsigned int reg,uint8_t v) override;
	uint32_t data_read(unsigned int bytes);
	void data_write(uint32_t v,unsigned int bytes);

	void state(SCSIStateOut &s) override { fields(s); }
	void state(SCSIStateIn &s) override { fields(s); }

private:
	/* registers */
	uint8_t		scsiseq = 0,sxfrctl0 = 0,sxfrctl1 = 0,scsirate = 0,scsiid = 0,scsidat = 0;
	uint8_t		sigout = 0;		/* the phase the driver expects */
	uint8_t		sstat0 = 0,sstat1 = 0;	/* the bits that stay until they are cleared */
	uint8_t		simode0 = 0,simode1 = 0,dmacntrl0 = 0,dmacntrl1 = 0,brstcntrl = 0,test = 0;
	uint32_t	stcnt = 0;
	uint8_t		stack[32] = {};
	uint8_t		id_pos = 0;		/* the next byte of the ID register */
	std::deque<uint8_t> fifo;
	uint8_t		irq_on = 0;
	bool irq_level(void) const override { return irq_on != 0; }
	const bool	aic6360;
	bool		mapped = false;

	uint8_t		select_wanted = 0;	/* waits for a free bus */

	template <class S> void fields(S &s);

	bool phase_ok(void) const { return bstate == Connected && req && (sigout & PH_MASK) == phase; }
	uint8_t stat0(void) const {
		return (uint8_t)(sstat0 | (((sxfrctl0 & SX0_SPIOEN) && phase_ok()) ? ST0_SPIORDY : 0));
	}
	uint8_t stat1(void) const {
		return (uint8_t)(sstat1 | (bstate == Free ? ST1_BUSFREE : 0) |
			((bstate == Connected && req && (sigout & PH_MASK) != phase) ? ST1_PHASEMIS : 0));
	}
	bool intstat(void) const {
		return (stat0() & simode0) != 0 || (stat1() & simode1) != 0 || (dmacntrl0 & DC0_SWINT) != 0;
	}
	void update_irq(void);
	/* the AIC-6360 can have its data port at 18h-1Bh too, for 32-bit accesses */
	bool data_port32(void) const {
		return aic6360 && (dmacntrl0 & (DC0_DWORDPIO | DC0_ENDMA)) == (DC0_DWORDPIO | DC0_ENDMA);
	}
	uint8_t &stack_byte(void);

	void try_select(void);
	void bus_free(void) override;
	void bus_reset(void);
	void ask(void) override { req = 1; sstat1 |= ST1_REQINIT; }
	void unask(void) override { req = 0; sstat1 &= (uint8_t)~ST1_REQINIT; }
	void phase_changed(void) override { sstat1 |= ST1_PHASECHG; }
	void pump(void);
};

void AHA152x::update_irq(void) {
	const uint8_t on = (mapped && irq != 0 && (dmacntrl0 & DC0_INTEN) != 0 && intstat()) ? 1 : 0;
	if (on == irq_on) return;
	irq_on = on;
	if (on) PIC_SetIRQLine(irq,PIC_LINE_SCSI,true);
	else PIC_SetIRQLine(irq,PIC_LINE_SCSI,false);
}

void AHA152x::power_on(void) {
	PIC_RemoveEvents(AHA_Event);
	bus.power_on();
	scsiseq = sxfrctl0 = sxfrctl1 = scsirate = scsiid = scsidat = sigout = 0;
	sstat0 = sstat1 = simode0 = simode1 = dmacntrl0 = dmacntrl1 = brstcntrl = test = 0;
	stcnt = 0;
	id_pos = 0;
	memset(stack,0,sizeof(stack));
	fifo.clear();
	bstate = Free;
	select_wanted = running = waiting = atn = req = 0;
	phase = PH_DATAOUT;
	update_irq();
}

/* ---- the bus ---- */

void AHA152x::try_select(void) {
	if (!select_wanted || bstate != Free) return;
	select_wanted = 0;
	sstat0 &= (uint8_t)~(ST0_SELDO | ST0_SELINGO);
	bstate = Arbitration;
	schedule(AIC_EV_SELECT,AIC_ARBITRATION_MS);
}

void AHA152x::bus_free(void) {
	PIC_RemoveSpecificEvents(AHA_Event,AIC_EV_SELECT);
	bstate = Free;
	running = waiting = 0;
	atn = 0;
	unask();
	phase = PH_DATAOUT;
	sstat0 &= (uint8_t)~ST0_SELDO;
	sstat1 |= ST1_BUSFREE;
	try_select();
}

void AHA152x::bus_reset(void) {
	PIC_RemoveEvents(AHA_Event);
	bus.reset();
	select_wanted = 0;
	bus_free();
	sstat1 |= ST1_SCSIRSTI;
}

void AHA152x::event(unsigned int v) {
	if (v == AIC_EV_SELECT) {
		if (bstate == Arbitration) {
			bstate = Selection;
			sstat0 |= ST0_SELINGO;
			sstat1 &= (uint8_t)~ST1_BUSFREE;
			target = scsiid & 7u;
			if (scsiseq & SEQ_ENAUTOATNO) atn = 1;
			if (selectable()) schedule(AIC_EV_SELECT,AIC_SELECTION_MS);
			else if (sxfrctl1 & SX1_ENSTIMER) schedule(AIC_EV_SELECT,256.0 / (double)(1u << ((sxfrctl1 >> 3u) & 3u)));
		}
		else if (bstate == Selection) {
			if (selectable()) {
				sstat0 = (uint8_t)((sstat0 & ~ST0_SELINGO) | ST0_SELDO);
				connected();
			}
			else {
				bus_free();
				sstat1 |= ST1_SELTO;
			}
		}
	}
	else if (v < SCSI_MAX_TARGETS && bstate == Connected && waiting && v == target) {
		advance();
		pump();
	}
	update_irq();
}

/* between the bus and the FIFO, as far as it goes */
void AHA152x::pump(void) {
	while ((sxfrctl0 & (SX0_SCSIEN | SX0_DMAEN)) == (SX0_SCSIEN | SX0_DMAEN) && phase_ok()) {
		const bool bucket = (sxfrctl1 & SX1_BITBUCKET) != 0;
		if (phase & PH_DATAIN) { /* the I/O signal: from the target */
			if (!bucket && fifo.size() >= AIC_FIFO_BYTES) break;
			const uint8_t v = byte_in(true);
			if (!bucket) fifo.push_back(v);
		}
		else if (bucket) byte_out(0);
		else {
			if (fifo.empty()) break;
			const uint8_t v = fifo.front();
			fifo.pop_front();
			byte_out(v);
		}
		stcnt = (stcnt + 1u) & 0xFFFFFFu;
		if (stcnt == 0) sstat0 |= ST0_SWRAP;
	}
}

/* ---- registers ---- */

uint32_t AHA152x::data_read(unsigned int bytes) {
	uint32_t v = 0;
	for (unsigned int i=0;i < bytes;i++) {
		if (fifo.empty()) pump();
		if (fifo.empty()) break;
		v |= (uint32_t)fifo.front() << (i * 8u);
		fifo.pop_front();
	}
	pump();
	update_irq();
	return v;
}

void AHA152x::data_write(uint32_t v,unsigned int bytes) {
	for (unsigned int i=0;i < bytes;i++) {
		if (fifo.size() < AIC_FIFO_BYTES) fifo.push_back((uint8_t)(v >> (i * 8u)));
	}
	pump();
	update_irq();
}

/* the byte of the stack at its pointer, which moves on. The upper half is only on the AIC-6360, and has to be enabled. */
uint8_t &AHA152x::stack_byte(void) {
	const uint8_t mask = (aic6360 && (dmacntrl1 & DC1_ENSTK32)) ? 31 : 15;
	uint8_t &v = stack[dmacntrl1 & mask];
	dmacntrl1 = (uint8_t)((dmacntrl1 & ~mask) | ((dmacntrl1 + 1u) & mask));
	return v;
}

uint8_t AHA152x::read(unsigned int reg) {
	uint8_t v = 0;

	if (reg >= 0x18 && reg <= 0x1B && data_port32()) return (uint8_t)data_read(1);
	switch (reg) {
		case 0x00: return scsiseq;
		case 0x01: return sxfrctl0;
		case 0x02: return sxfrctl1;
		case 0x03:
			if (bstate == Connected) v = (uint8_t)(phase | 0x04 | (req ? 0x02 : 0));
			else if (bstate == Selection) v = 0x08;
			return (uint8_t)(v | (atn ? 0x10 : 0));
		case 0x04: return scsirate;
		case 0x05: return (uint8_t)(1u << HOST_SCSI_ID);	/* the IDs of a reselection */
		case 0x06:
			/* reading makes a handshake in the output phases too: ASPI2DOS.SYS writes the byte before it turns
			 * programmed I/O on, and then sends it with a read */
			if (stat0() & ST0_SPIORDY) {
				if (phase & PH_DATAIN) scsidat = byte_in(true);
				else byte_out(scsidat);
				update_irq();
			}
			/* without programmed I/O the byte that the target has on the bus, no handshake */
			else if (bstate == Connected && req && (phase & PH_DATAIN)) return byte_in(false);
			return scsidat;
		case 0x07: return (bstate == Connected && req && (phase & PH_DATAIN)) ? byte_in(false) : scsidat;
		case 0x08: return (uint8_t)stcnt;
		case 0x09: return (uint8_t)(stcnt >> 8u);
		case 0x0A: return (uint8_t)(stcnt >> 16u);
		/* writing the selection done bit clears its interrupt; it reads as set as long as the target is connected
		 * (ASPI2DOS.SYS acknowledges it and then looks whether the target is still there) */
		case 0x0B: return (uint8_t)(stat0() | (bstate == Connected ? ST0_SELDO : 0));
		case 0x0C: return stat1();
		case 0x0D: return 0x10;
		case 0x0E: case 0x0F: return 0x00;
		case 0x10: return simode0;
		case 0x11: return simode1;
		case 0x12: return dmacntrl0;
		case 0x13: return dmacntrl1;
		case 0x14:
			return (uint8_t)((fifo.size() >= 2 ? DS_WORDRDY : 0) | (intstat() ? DS_INTSTAT : 0) |
				(fifo.size() >= AIC_FIFO_BYTES / 2 ? DS_HALF : 0) |
				(fifo.size() >= AIC_FIFO_BYTES ? DS_FULL : 0) | (fifo.empty() ? DS_EMPTY : 0) |
				((data_port32() && ((dmacntrl0 & DC0_WRITE) ? AIC_FIFO_BYTES - fifo.size() : fifo.size()) >= 4) ?
					DS_DWORDRDY : 0));
		case 0x15: return (uint8_t)fifo.size();
		case 0x16: return (uint8_t)data_read(1);
		/* the bus terminators on later chips: ASPI2DOS.SYS takes 0 as a chip that cannot measure them */
		case 0x17: return 0x00;
		case 0x18: return brstcntrl;
		/* jumpers: SCSI ID, IRQ (9-12), DMA channel, parity on */
		case 0x1A: return (uint8_t)(HOST_SCSI_ID | (((irq - 9u) & 3u) << 3u) | 0x80u);
		/* no DMA, no synchronous transfers, no disconnection, the BIOS is off */
		case 0x1B: return 0x00;
		case 0x1C: return aic6360 ? 0x01 : 0x00;
		case 0x1D: return stack_byte();
		case 0x1E: return test;
		case 0x1F:
			if (!aic6360) return 0xFF;
			v = (uint8_t)("(C)1991ADAPTECAIC6360           "[id_pos & 31u]);
			id_pos = (id_pos + 1u) & 31u;
			return v;
		default: return 0xFF;
	}
}

void AHA152x::write(unsigned int reg,uint8_t v) {
	if (reg >= 0x18 && reg <= 0x1B && data_port32()) {
		data_write(v,1);
		return;
	}
	switch (reg) {
		case 0x00:
			if ((v & SEQ_SCSIRSTO) && !(scsiseq & SEQ_SCSIRSTO)) bus_reset();
			scsiseq = v;
			select_wanted = (v & SEQ_ENSELO) ? 1 : 0;
			if (!select_wanted && (bstate == Arbitration || bstate == Selection)) bus_free();
			else if (bstate == Free) try_select();
			else select_wanted = 0;
			break;
		case 0x01:
			if (v & SX0_CLRSTCNT) stcnt = 0;
			sxfrctl0 = v & (uint8_t)~(SX0_CLRSTCNT | SX0_CLRCH1);
			break;
		case 0x02: sxfrctl1 = v; break;
		case 0x03:
			sigout = v;
			/* only SSTAT1 takes ATN back */
			if ((v & 0x10) && bstate == Connected) atn = 1;
			break;
		case 0x04: scsirate = v; break;
		case 0x05: scsiid = v; break;
		case 0x06:
			scsidat = v;
			if ((stat0() & ST0_SPIORDY) && !(phase & PH_DATAIN)) byte_out(v);
			break;
		case 0x08: stcnt = (stcnt & 0xFFFF00u) | v; break;
		case 0x09: stcnt = (stcnt & 0xFF00FFu) | ((uint32_t)v << 8u); break;
		case 0x0A: stcnt = (stcnt & 0x00FFFFu) | ((uint32_t)v << 16u); break;
		case 0x0B:
			sstat0 &= (uint8_t)~(v & 0x7Fu);
			if (v & 0x80) sstat0 |= ST0_SDONE;	/* the self-test of ASPI2DOS.SYS wants to see it */
			break;
		case 0x0C:
			sstat1 &= (uint8_t)~v;
			if (v & ST1_ATN) atn = 0;
			break;
		case 0x10: simode0 = v; break;
		case 0x11: simode1 = v; break;
		case 0x12:
			if (v & DC0_RSTFIFO) fifo.clear();
			dmacntrl0 = v & (uint8_t)~DC0_RSTFIFO;
			break;
		case 0x13: dmacntrl1 = v; break;
		case 0x16: data_write(v,1); return;
		case 0x18: brstcntrl = v; break;
		case 0x1D: stack_byte() = v; break;
		case 0x1E: test = v; break;
		default: break;
	}
	pump();
	update_irq();
}

static Bitu AIC_DataRead(Bitu port,Bitu iolen) {
	(void)port;
	return static_cast<AHA152x*>(adapter)->data_read((unsigned int)iolen);
}

static void AIC_DataWrite(Bitu port,Bitu val,Bitu iolen) {
	(void)port;
	static_cast<AHA152x*>(adapter)->data_write((uint32_t)val,(unsigned int)iolen);
}

void AHA152x::install(void) {
	configure(base,irq,true);
}

/* the Plug & Play card can be moved, or turned off */
void AHA152x::configure(uint16_t newbase,uint8_t newirq,bool active) {
	if (irq_on && newirq != irq) {
		PIC_SetIRQLine(irq,PIC_LINE_SCSI,false);
		irq_on = 0;
	}
	irq = newirq;
	if (mapped) {
		rh.Uninstall();
		wh.Uninstall();
		rh_data.Uninstall();
		wh_data.Uninstall();
	}
	base = newbase;
	mapped = active && base != 0;
	if (mapped) {
		rh.Install(base,SCSI_Read,IO_MB,32);
		wh.Install(base,SCSI_Write,IO_MB,32);
		rh_data.Install(base + 0x16u,AIC_DataRead,IO_MW,1);
		wh_data.Install(base + 0x16u,AIC_DataWrite,IO_MW,1);
	}
	update_irq();
}

/* from a save state: the IRQ line is in the state of the PIC, which is loaded already */
void AHA152x::state_configure(uint16_t newbase,uint8_t newirq,bool active) {
	irq_on = 0;
	dmacntrl0 = 0;
	configure(newbase,newirq,active);
}

template <class S> void AHA152x::fields(S &s) {
	bus.state(s);
	s(scsiseq); s(sxfrctl0); s(sxfrctl1); s(scsirate); s(scsiid); s(scsidat); s(sigout); s(sstat0); s(sstat1);
	s(simode0); s(simode1); s(dmacntrl0); s(dmacntrl1); s(brstcntrl); s(test); s(stcnt); s(stack); s(id_pos); s.list(fifo); s(irq_on);
	s(bstate); s(select_wanted); s(target); s(lun); s(atn); s(req); s(phase); s(resume); s(running); s(waiting); s(done);
	s.list(msg_out); s.list(cdb); s.list(msg_in);
}

/* ------------------------------------------------------------------------------------------
 * type=aha1520pnp, aha1542cp: the ISA Plug & Play registers of the card, one logical device.
 * The I/O port and IRQ choices of the AHA-1520 are those of its jumpers, not a copy of the resource data of a real card.
 * Those of the AHA-1542CP are what FreeBSD 5.3 printed with a real one (lists.freebsd.org, i386/77477), without the memory
 * range of the BIOS, which is not emulated.
 * ------------------------------------------------------------------------------------------ */

class SCSI_PnP : public ISAPnPDevice {
public:
	struct Registers {
		uint8_t		act = 0;	/* 30h activate */
		uint8_t		rchk = 0;	/* 31h I/O range check */
		uint8_t		irqsel = 0;	/* 70h */
		uint16_t	io = 0;		/* 60h-61h */
		uint8_t		dma = 4;	/* 74h, 4 = none */

		template <class S> void state(S &s) { s(act); s(rchk); s(irqsel); s(io); }
	} regs;
	const bool master;	/* AHA-1542CP */

	SCSI_PnP(bool n_master) : ISAPnPDevice(),master(n_master) {
		resource_ident = 0;
		if (master) {
			host_writed(ident+0,ISAPNP_ID('A','D','P',0x1,0x5,0x4,0x2)); /* ADP1542 */
			host_writed(ident+4,0xFFFFFFFFUL);
			checksum_ident();

			alloc(256 - 9/*ident*/);
			begin_write_res();
			write_ISAPnP_version(/*version*/1,0,/*vendor*/0x10);
			write_Identifier_String("Adaptec AHA-1542CP");
			write_Logical_Device_ID('A','D','P',0x1,0x5,0x4,0x2); // ADP1542
			write_IRQ_Format(ISAPnPDevice::irq2mask(10,11,12,14,15));
			write_DMA_Format(
					ISAPnPDevice::dma2mask(5,6,7),
					DMATransferType_16bitOnly,
					true,/*bus master*/
					false,/*byte mode */
					false,/*word mode*/
					DMASpeedSupported_Compat);
			static const uint16_t ports[6] = { 0x330,0x334,0x234,0x230,0x134,0x130 };
			for (unsigned int i=0;i < 6;i++) {
				if (i == 0) write_Dependent_Function_Start(ISAPnPDevice::DependentFunctionConfig::PreferredDependentConfiguration);
				else if (i < 5) write_Dependent_Function_Start(ISAPnPDevice::DependentFunctionConfig::AcceptableDependentConfiguration,true);
				else write_Dependent_Function_Start(ISAPnPDevice::DependentFunctionConfig::SubOptimalDependentConfiguration);
				write_IO_Port(ports[i],ports[i],/*count*/4,/*align*/4);
			}
			write_End_Dependent_Functions();
			end_write_res();        // END
			return;
		}
		host_writed(ident+0,ISAPNP_ID('A','D','P',0x1,0x5,0x2,0x2)); /* ADP1522 */
		host_writed(ident+4,0xFFFFFFFFUL);
		checksum_ident();

		alloc(256 - 9/*ident*/);
		begin_write_res();
		write_ISAPnP_version(/*version*/1,0,/*vendor*/0x10);
		write_Identifier_String("Adaptec AHA-152X Plug and Play SCSI Host Adapter");
		write_Logical_Device_ID('A','D','P',0x1,0x5,0x2,0x2); // ADP1522
		write_IRQ_Format(ISAPnPDevice::irq2mask(9,10,11,12));
		write_Dependent_Function_Start(ISAPnPDevice::DependentFunctionConfig::PreferredDependentConfiguration);
		write_IO_Port(/*min*/0x340,/*max*/0x340,/*count*/0x20,/*align*/0x20);
		write_Dependent_Function_Start(ISAPnPDevice::DependentFunctionConfig::AcceptableDependentConfiguration,true);
		write_IO_Port(/*min*/0x140,/*max*/0x140,/*count*/0x20,/*align*/0x20);
		write_End_Dependent_Functions();
		end_write_res();        // END
	}
	~SCSI_PnP();
	/* as a PnP BIOS leaves the card: active at the configured resources */
	void BIOSConfigure(uint16_t base,uint8_t irq,uint8_t dma) {
		regs.io = base;
		regs.irqsel = irq;
		regs.dma = master ? dma : 4;
		regs.act = 1;
		regs.rchk = 0;
		Apply();
	}
	/* whether the host adapter is this card */
	bool present(void) const { return adapter != NULL && adapter->kind() == (master ? 6 : 3); }
	uint8_t irq(void) const { return regs.irqsel == 2 ? 9 : regs.irqsel; }
	void Apply(void) {
		/* the range check is for a card that is not active: its ports read as 55h or AAh */
		const bool check = !regs.act && (regs.rchk & 2) != 0 && regs.io != 0;

		if (checking) {
			rh_check.Uninstall();
			checking = false;
		}
		if (!present()) return;
		if (master) static_cast<AHA1542CP*>(adapter)->configure(regs.io,irq(),regs.dma,regs.act != 0);
		else static_cast<AHA152x*>(adapter)->configure(regs.io,irq(),regs.act != 0);
		if (check) {
			rh_check.Install(regs.io,(regs.rchk & 1) ? check_55 : check_AA,IO_MB,master ? 4 : 32);
			checking = true;
		}
		LOG(LOG_MISC,LOG_DEBUG)("SCSI PnP: %s, I/O %03Xh, IRQ %u",regs.act?"active":"inactive",(unsigned)regs.io,(unsigned)irq());
	}
	void config(Bitu val) override {
		if (val & 1) { /* reset the logical device */
			regs = Registers();
			if (present()) adapter->power_on();
			Apply();
		}
	}
	/* from a save state */
	template <class S> void state(S &s) {
		regs.state(s);
		if (master) s(regs.dma);
	}
	void state_apply(void) {
		if (master) static_cast<AHA1542CP*>(adapter)->state_configure(regs.io,irq(),regs.dma,regs.act != 0);
		else static_cast<AHA152x*>(adapter)->state_configure(regs.io,irq(),regs.act != 0);
	}
	void select_logical_device(Bitu val) override {
		logical_device = (unsigned char)val;
	}
	uint8_t read(Bitu addr) override {
		if (logical_device != 0) return 0x00;
		switch (addr) {
			case 0x30: return regs.act;
			case 0x31: return regs.rchk;
			case 0x60: return (uint8_t)(regs.io >> 8);
			case 0x61: return (uint8_t)regs.io;
			case 0x70: return regs.irqsel;
			case 0x71: return 0x02; /* edge, high */
			case 0x74: return regs.dma;
			case 0x75: return 0x04; /* no second DMA channel */
			default: return 0x00;
		}
	}
	void write(Bitu addr,Bitu val) override {
		if (logical_device != 0) return;
		switch (addr) {
			case 0x30: regs.act = val & 1; break;
			case 0x31: regs.rchk = val & 3; break;
			case 0x60: regs.io = (uint16_t)((regs.io & 0xFF) | ((val & 3) << 8)); return; /* takes effect with the low byte */
			case 0x61: regs.io = (uint16_t)((regs.io & 0x300) | (val & (master ? 0xFC : 0xE0))); break;
			case 0x70: regs.irqsel = val & 0xF; break;
			case 0x74: if (!master) return; regs.dma = val & 7; break;
			default: return;
		}
		Apply();
	}

private:
	static Bitu check_55(Bitu port,Bitu iolen) { (void)port; (void)iolen; return 0x55; }
	static Bitu check_AA(Bitu port,Bitu iolen) { (void)port; (void)iolen; return 0xAA; }

	IO_ReadHandleObject	rh_check;
	bool			checking = false;
};

/* the ISA PnP emulation owns it */
static SCSI_PnP *scsi_pnp = NULL;

SCSI_PnP::~SCSI_PnP() {
	scsi_pnp = NULL;
}

/* ------------------------------------------------------------------------------------------
 * AMD PCscsi Am53C974
 * ------------------------------------------------------------------------------------------ */

enum {
	/* status */
	PCS_INT = 0x80, PCS_ILLEGAL = 0x40, PCS_COUNT0 = 0x10,
	/* interrupt */
	PCN_RESET = 0x80, PCN_ILLEGAL = 0x40, PCN_DISCONNECT = 0x20, PCN_SERVICE = 0x10, PCN_DONE = 0x08,
	/* commands */
	PCC_NOP = 0x00, PCC_CLEARFIFO = 0x01, PCC_RESET = 0x02, PCC_BUSRESET = 0x03, PCC_TRANSFER = 0x10, PCC_COMPLETE = 0x11,
	PCC_ACCEPT = 0x12, PCC_PAD = 0x18, PCC_SETATN = 0x1A, PCC_CLEARATN = 0x1B, PCC_SELECT = 0x41, PCC_SELECT_ATN = 0x42,
	PCC_SELECT_STOP = 0x43, PCC_RESEL_ON = 0x44, PCC_RESEL_OFF = 0x45, PCC_SELECT_ATN3 = 0x46,
	/* DMA command, status */
	PCD_START = 0x03, PCD_LIST = 0x10, PCD_INTDONE = 0x40, PCD_TOMEM = 0x80,
	PCDS_ERROR = 0x02, PCDS_ABORT = 0x04, PCDS_DONE = 0x08, PCDS_SCSIINT = 0x10, PCDS_BLAST = 0x20
};

#define PCS_FIFO_BYTES		16u
#define PCS_CHIP_ID		0x12u
#define PCS_REVISION		0x10u
#define PCS_EV_SELECT		8u	/* event: the next step of a selection */
#define PCS_EV_INTERRUPT	9u	/* event: the command is done */
#define PCS_COMMAND_MS		0.001
#define PCS_BYTES_PER_MS	10000.0	/* Fast SCSI */
#define PCS_CLOCK_KHZ		40000.0
#define PCS_IOBASE		0xD800u

class AM53C974 : public SCSIPhaseAdapter {
public:
	AM53C974(uint16_t base_,uint8_t irq_) : SCSIPhaseAdapter(base_,irq_) {
		AM53C974::power_on();
	}

	uint8_t kind(void) const override { return 4; }
	void install(void) override {}		/* its PCI device does */
	void configure(uint16_t newbase,bool io,bool master);
	void power_on(void) override;
	void event(unsigned int v) override;
	uint8_t read(unsigned int reg) override;
	void write(unsigned int reg,uint8_t v) override;
	uint32_t dma_read(unsigned int reg);
	void dma_write(unsigned int reg,uint32_t v,uint32_t mask);

	void state(SCSIStateOut &s) override { fields(s); }
	void state(SCSIStateIn &s) override { fields(s); }

private:
	/* SCSI core */
	std::deque<uint8_t> fifo;
	uint8_t		cmdreg = 0;		/* as written last */
	uint8_t		cmd = 0;		/* the command in progress, 0 = none */
	uint8_t		cmd_next = 0;		/* and the one after it */
	uint8_t		in_reset = 0;		/* after a chip reset, until the next command */
	uint8_t		step = 0;		/* how far a command got */
	uint8_t		cmd_phase = PH_NONE;	/* phase of a transfer */
	uint32_t	moved = 0;		/* bytes this command has moved */
	uint8_t		ack = 0;		/* the last message byte is not acknowledged yet */
	uint32_t	count_start = 0,count = 0;
	uint8_t		show_id = 1;
	uint8_t		stat = 0,intr = 0,pending = 0;	/* pending: the interrupt that comes with the event */
	uint8_t		seqstep = 0,int_phase = 0;	/* the registers that belong to the interrupt */
	uint8_t		destid = 0,timeout = 0,period = 0,offset = 0,clock = 2;
	uint8_t		control[4] = {};
	uint32_t	cost = 0;		/* bytes that take time on the bus */
	/* DMA */
	uint8_t		dcmd = 0,dstat = 0;
	uint32_t	dcount = 0,daddr = 0,dleft = 0,dcur = 0,dlist = 0,dlistpos = 0,sbac = 0;

	uint8_t		irq_on = 0;
	bool irq_level(void) const override { return irq_on != 0; }
	bool		mapped = false,bus_master = true;

	template <class S> void fields(S &s);

	bool dma(void) const { return (cmd & 0x80) != 0; }
	uint8_t op(void) const { return cmd & 0x7F; }
	bool dma_ready(void) const { return bus_master && (dcmd & 3) == PCD_START && dleft != 0; }
	uint8_t phase_bits(void) const {
		if (bstate != Connected) return 0;
		return (uint8_t)(((phase & 0x80) >> 6u) | ((phase & 0x40) >> 6u) | ((phase & 0x20) >> 3u));
	}
	void update_irq(void);
	void bus_free(void) override;
	void chip_reset(void);
	void command(uint8_t v);
	void complete(uint8_t bits);
	void moved_count(uint32_t n);
	size_t dma_move(uint8_t *p,size_t n,bool to_memory);
	bool room(void) const { return dma() ? dma_ready() : fifo.size() < PCS_FIFO_BYTES; }
	void put(uint8_t v);
	bool exhausted(void) const { return dma() ? count == 0 : fifo.empty(); }
	bool get(uint8_t &v);
	bool step_select(void);
	bool step_transfer(void);
	bool step_complete(void);
	void pump(void);
};

void AM53C974::update_irq(void) {
	const bool dma_int = (dcmd & PCD_INTDONE) != 0 && (dstat & (PCDS_DONE | PCDS_ERROR)) != 0;
	const uint8_t on = (intr != 0 || dma_int) ? 1 : 0;
	if (on == irq_on) return;
	irq_on = on;
	if (on) PIC_SetIRQLine(irq,PIC_LINE_SCSI,true);
	else PIC_SetIRQLine(irq,PIC_LINE_SCSI,false);
}

/* reset of the SCSI core: pin, or command */
void AM53C974::chip_reset(void) {
	PIC_RemoveSpecificEvents(AHA_Event,PCS_EV_SELECT);
	PIC_RemoveSpecificEvents(AHA_Event,PCS_EV_INTERRUPT);
	if (running) bus.abort(target);
	bstate = Free;
	running = waiting = atn = req = 0;
	phase = PH_DATAOUT;
	fifo.clear();
	cmd = cmd_next = step = ack = 0;
	stat = intr = pending = seqstep = int_phase = 0;
	count_start = count = 0;
	show_id = 1;
	destid = timeout = period = offset = 0;
	clock = 2;
	memset(control,0,sizeof(control));
	cost = 0;
}

void AM53C974::power_on(void) {
	PIC_RemoveEvents(AHA_Event);
	bus.power_on();
	running = 0;
	chip_reset();
	cmdreg = in_reset = 0;
	dcmd = dstat = 0;
	dcount = daddr = dleft = dcur = dlist = dlistpos = sbac = 0;
	update_irq();
}

/* the command in progress is over, its interrupt comes when the bytes have passed over the bus */
void AM53C974::complete(uint8_t bits) {
	cmd = 0;
	pending |= bits;
	schedule(PCS_EV_INTERRUPT,PCS_COMMAND_MS + (double)cost / PCS_BYTES_PER_MS);
	cost = 0;
}

void AM53C974::bus_free(void) {
	PIC_RemoveSpecificEvents(AHA_Event,PCS_EV_SELECT);
	bstate = Free;
	running = waiting = 0;
	atn = ack = 0;
	unask();
	phase = PH_DATAOUT;
	cmd_next = 0;
	complete(PCN_DISCONNECT);
}

void AM53C974::event(unsigned int v) {
	if (v == PCS_EV_SELECT) {
		if (bstate == Arbitration) {
			bstate = Selection;
			target = destid & 7u;
			if (op() != PCC_SELECT) atn = 1;
			schedule(PCS_EV_SELECT,selectable() ? 0.002 :
				(std::max)(1u,(unsigned int)timeout) * 8192.0 * ((clock & 7u) ? (clock & 7u) : 8u) / PCS_CLOCK_KHZ);
		}
		else if (bstate == Selection) {
			if (selectable()) connected();
			else bus_free();
		}
	}
	else if (v == PCS_EV_INTERRUPT) {
		intr |= pending;
		pending = 0;
		int_phase = phase_bits();
		seqstep = step;
	}
	else if (v < SCSI_MAX_TARGETS && bstate == Connected && waiting && v == target) advance();
	pump();
	update_irq();
}

/* ---- data ---- */

/* bytes of a DMA command are done */
void AM53C974::moved_count(uint32_t n) {
	count -= (std::min)(n,count);
	if (count == 0) stat |= PCS_COUNT0;
}

/* as much as the DMA engine takes in one go (up to the end of a page) */
size_t AM53C974::dma_move(uint8_t *p,size_t n,bool to_memory) {
	if (!dma_ready()) return 0;
	n = (std::min)(n,(size_t)(std::min)(dleft,4096u - (dcur & 4095u)));
	if (to_memory) {
		for (size_t i=0;i < n;i++) phys_writeb((PhysPt)(dcur + i),p[i]);
		MEM_CodeWritten((PhysPt)dcur,n); /* code may have been loaded here */
	}
	else {
		for (size_t i=0;i < n;i++) p[i] = phys_readb((PhysPt)(dcur + i));
	}
	dcur += (uint32_t)n;
	dleft -= (uint32_t)n;
	if (dleft == 0) dstat |= PCDS_DONE;
	else if ((dcmd & PCD_LIST) && (dcur & 4095u) == 0) {
		dcur = phys_readd((PhysPt)dlistpos) & 0xFFFFF000u;
		dlistpos += 4u;
	}
	return n;
}

/* a byte from the target. There is room(). */
void AM53C974::put(uint8_t v) {
	if (dma()) {
		dma_move(&v,1,true);
		moved_count(1);
	}
	else fifo.push_back(v);
}

/* a byte for the target, false: none (yet, unless exhausted()) */
bool AM53C974::get(uint8_t &v) {
	if (!fifo.empty()) {
		v = fifo.front();
		fifo.pop_front();
	}
	else if (!dma() || count == 0 || dma_move(&v,1,false) == 0) return false;
	if (dma()) moved_count(1);
	return true;
}

/* ---- commands ---- */

/* the parts of a command, each is called while the target asks for a byte. False: nothing to do now. */

bool AM53C974::step_select(void) {
	uint8_t v = 0;

	if (step == 0) {	/* messages */
		const uint32_t n = op() == PCC_SELECT ? 0u : (op() == PCC_SELECT_ATN3 ? 3u : 1u);
		if (moved < n) {
			if (phase != PH_MSGOUT) { complete(PCN_DONE | PCN_SERVICE); return false; }
			if (exhausted()) { complete(PCN_DONE | PCN_SERVICE); return false; }
			if (!get(v)) return false;
			if (++moved == n && op() != PCC_SELECT_STOP) atn = 0;
			byte_out(v);
			return true;
		}
		if (op() == PCC_SELECT_STOP) {
			step = 1;
			complete(PCN_DONE | PCN_SERVICE);
			return false;
		}
		step = 2;
	}
	if (phase == PH_COMMAND) {
		if (exhausted()) { complete(PCN_DONE | PCN_SERVICE); return false; }
		if (!get(v)) return false;
		step = 3;
		byte_out(v);
		if (phase != PH_COMMAND || !req) step = 4;	/* the target has the whole command */
		return true;
	}
	complete(PCN_DONE | PCN_SERVICE);
	return false;
}

bool AM53C974::step_transfer(void) {
	const bool pad = op() == PCC_PAD;
	uint8_t v = 0;

	if (cmd_phase == PH_NONE) cmd_phase = phase;
	else if (phase != cmd_phase) { complete(PCN_SERVICE); return false; }

	if (phase == PH_DATAIN || phase == PH_DATAOUT) {
		if (dma() ? count == 0 : (phase == PH_DATAIN ? moved != 0 : (moved != 0 && fifo.empty()))) {
			complete(PCN_SERVICE);
			return false;
		}
		if (dma() && (pad || fifo.empty())) { /* all at once */
			uint8_t *p;
			size_t len;
			bus.phase(target,p,len);
			size_t n = (std::min)(len - (std::min)(len,(size_t)done),(size_t)count);
			if (pad) {
				if (phase == PH_DATAOUT) memset(p + done,0,n);
			}
			else {
				n = dma_move(p + done,n,phase == PH_DATAIN);
				if (n == 0) return false;
			}
			moved += (uint32_t)n;
			cost += (uint32_t)n;
			moved_count((uint32_t)n);
			data_moved(len,n);
			return true;
		}
	}

	if (phase & PH_DATAIN) {	/* the I/O signal: from the target */
		if (dma() ? count == 0 : moved != 0) { complete(PCN_SERVICE); return false; }
		if (!pad && !room()) return false;
		v = byte_in(false);
		if (pad) moved_count(1);
		else put(v);
		moved++;
		if (phase == PH_MSGIN && !pad && (!dma() || count == 0)) {
			ack = 1;	/* the driver looks at the message before it is acknowledged */
			complete(PCN_DONE);
			return false;
		}
		byte_in(true);
	}
	else {
		if (dma() ? count == 0 : fifo.empty()) { complete(PCN_SERVICE); return false; }
		if (pad) moved_count(1);
		else if (!get(v)) return false;
		moved++;
		if (phase == PH_MSGOUT && exhausted()) atn = 0;
		byte_out(v);
	}
	return true;
}

bool AM53C974::step_complete(void) {
	if (phase != (moved == 0 ? PH_STATUS : PH_MSGIN)) { complete(PCN_SERVICE); return false; }
	if (!room()) return false;
	put(byte_in(false));
	if (moved++ == 0) {
		byte_in(true);
		return true;
	}
	ack = 1;
	complete(PCN_DONE);
	return false;
}

/* go on with the command as far as it goes */
void AM53C974::pump(void) {
	for (;;) {
		if (cmd == 0) {
			/* the next command starts when the interrupt of the one before has been read */
			if (cmd_next == 0 || pending || intr) break;
			const uint8_t c = cmd_next;
			cmd_next = 0;
			command(c);
			continue;
		}
		if (bstate != Connected || !req || ack) break;
		bool go = false;
		switch (op()) {
			case PCC_SELECT: case PCC_SELECT_ATN: case PCC_SELECT_STOP: case PCC_SELECT_ATN3: go = step_select(); break;
			case PCC_TRANSFER: case PCC_PAD: go = step_transfer(); break;
			case PCC_COMPLETE: go = step_complete(); break;
			case PCC_ACCEPT: complete(PCN_SERVICE); break;
			default: cmd = 0; break;
		}
		if (!go && cmd != 0) break;
	}
}

void AM53C974::command(uint8_t v) {
	const uint8_t c = v & 0x7F;

	if (c == PCC_RESET) {
		chip_reset();
		in_reset = 1;
		return;
	}
	if (in_reset) { /* takes a no operation command */
		if (c != PCC_NOP) return;
		in_reset = 0;
	}

	/* these do not wait for the command in progress */
	switch (c) {
		case PCC_NOP: break;
		case PCC_CLEARFIFO: fifo.clear(); return;
		case PCC_BUSRESET:
			PIC_RemoveEvents(AHA_Event);
			bus.reset();
			running = 0;
			bus_free();
			PIC_RemoveSpecificEvents(AHA_Event,PCS_EV_INTERRUPT);
			fifo.clear();
			pending = (control[0] & 0x40) ? 0 : PCN_RESET;
			if (pending) schedule(PCS_EV_INTERRUPT,0.025);
			return;
		case PCC_SETATN: if (bstate == Connected) { atn = 1; return; } break;
		case PCC_CLEARATN: if (bstate == Connected) { atn = 0; return; } break;
		case PCC_RESEL_ON: return; /* no target disconnects, so none comes back */
		default: break;
	}
	if (cmd != 0 || pending) { cmd_next = v; return; }

	if (v & 0x80) {
		const uint32_t max = (control[1] & 0x40) ? 0x1000000u : 0x10000u;
		count = count_start & (max - 1u);
		if (count == 0) count = max;
		stat &= (uint8_t)~PCS_COUNT0;
	}
	if (c == PCC_NOP) return;

	bool ok = false;
	switch (c) {
		case PCC_TRANSFER: case PCC_COMPLETE: ok = bstate == Connected && !ack; break;
		case PCC_PAD: ok = bstate == Connected && !ack && (v & 0x80); break;
		case PCC_ACCEPT: ok = bstate == Connected && !(v & 0x80); break;
		case PCC_SELECT: case PCC_SELECT_ATN: case PCC_SELECT_STOP: case PCC_SELECT_ATN3: ok = bstate == Free; break;
		case PCC_RESEL_OFF: ok = bstate == Free; break;
		default: break;
	}
	if (!ok) {
		stat |= PCS_ILLEGAL;
		complete(PCN_ILLEGAL);
		return;
	}

	cmd = v;
	step = 0;
	moved = 0;
	cmd_phase = PH_NONE;
	switch (c) {
		case PCC_RESEL_OFF: complete(PCN_DONE); break;
		case PCC_ACCEPT:
			if (ack) {
				ack = 0;
				byte_in(true); /* the target may leave the bus now, which ends the command */
			}
			break;
		case PCC_SELECT: case PCC_SELECT_ATN: case PCC_SELECT_STOP: case PCC_SELECT_ATN3:
			bstate = Arbitration;
			schedule(PCS_EV_SELECT,0.003);
			break;
		default: break;
	}
}

/* ---- registers ---- */

uint8_t AM53C974::read(unsigned int reg) {
	uint8_t v = 0;

	switch (reg) {
		case 0x0: return (uint8_t)count;
		case 0x1: return (uint8_t)(count >> 8u);
		case 0x2:
			if (!fifo.empty()) {
				v = fifo.front();
				fifo.pop_front();
				pump();
				update_irq();
			}
			return v;
		case 0x3: return cmdreg;
		/* with the "features" bit the phase of the interrupt stays until the interrupt is read */
		case 0x4: return (uint8_t)(stat | (intr ? PCS_INT : 0) | ((intr && (control[1] & 0x40)) ? int_phase : phase_bits()));
		case 0x5:
			v = intr;
			intr = 0;
			stat &= (uint8_t)~PCS_ILLEGAL;
			seqstep = 0;
			pump();
			update_irq();
			return v;
		case 0x6: return seqstep;
		case 0x7: return (uint8_t)(fifo.size() | ((unsigned int)seqstep << 5u));
		case 0x8: return control[0];
		case 0xB: case 0xC: case 0xD: return control[reg - 0xA];
		case 0xE: return show_id ? PCS_CHIP_ID : (uint8_t)(count >> 16u);
		default: return 0x00;
	}
}

void AM53C974::write(unsigned int reg,uint8_t v) {
	switch (reg) {
		case 0x0: count_start = (count_start & 0xFFFF00u) | v; break;
		case 0x1: count_start = (count_start & 0xFF00FFu) | ((uint32_t)v << 8u); break;
		case 0x2: if (fifo.size() < PCS_FIFO_BYTES) fifo.push_back(v); break;
		case 0x3: cmdreg = v; command(v); break;
		case 0x4: destid = v; break;
		case 0x5: timeout = v; break;
		case 0x6: period = v; break;
		case 0x7: offset = v; break;
		case 0x8: control[0] = v; break;
		case 0x9: clock = v; break;
		case 0xB: case 0xC: case 0xD: control[reg - 0xA] = v; break;
		case 0xE:
			count_start = (count_start & 0x00FFFFu) | ((uint32_t)v << 16u);
			show_id = 0;
			break;
		default: break;
	}
	pump();
	update_irq();
}

uint32_t AM53C974::dma_read(unsigned int reg) {
	uint32_t v;

	switch (reg) {
		case 0x40: return dcmd;
		case 0x44: return dcount;
		case 0x48: return daddr;
		case 0x4C: return dleft;
		case 0x50: return dcur;
		case 0x54:
			v = (uint32_t)dstat | (intr ? (uint32_t)PCDS_SCSIINT : 0u);
			if (!(sbac & 0x01000000u)) dstat &= (uint8_t)~(PCDS_ERROR | PCDS_ABORT | PCDS_DONE);
			update_irq();
			return v;
		case 0x58: return dlist;
		case 0x5C: return dlistpos;
		case 0x70: return sbac | 0x00080000u;	/* the driver of Windows takes this bit as a 40 MHz clock */
		default: return 0;
	}
}

/* mask: the bytes of the register that are written */
void AM53C974::dma_write(unsigned int reg,uint32_t v,uint32_t mask) {
	v &= mask;
	switch (reg) {
		case 0x40:
			if (!(mask & 0xFFu)) break;
			switch (v & 3u) {
				case 1: dstat |= PCDS_BLAST; break;	/* the bytes are in memory already */
				case 2: if ((dcmd & 3u) == PCD_START) dstat |= PCDS_ABORT; break;
				case PCD_START:
					dstat &= (uint8_t)~(PCDS_ERROR | PCDS_ABORT | PCDS_DONE | PCDS_BLAST);
					dleft = dcount;
					dcur = daddr;
					if (v & PCD_LIST) {
						dcur = (phys_readd((PhysPt)dlist) & 0xFFFFF000u) | (daddr & 4095u);
						dlistpos = dlist + 4u;
					}
					break;
				default: break;
			}
			dcmd = (uint8_t)v;
			break;
		case 0x44: dcount = ((dcount & ~mask) | v) & 0xFFFFFFu; break;
		case 0x48: daddr = (daddr & ~mask) | v; break;
		case 0x54: if (sbac & 0x01000000u) dstat &= (uint8_t)~(v & (PCDS_ERROR | PCDS_ABORT | PCDS_DONE)); break;
		case 0x58: dlist = ((dlist & ~mask) | v) & ~3u; dlistpos = dlist; break;
		case 0x70: sbac = (sbac & ~mask) | v; break;
		default: break;
	}
	pump();
	update_irq();
}

static uint32_t PCscsi_Mask(Bitu iolen) {
	return iolen >= 4 ? 0xFFFFFFFFu : ((1u << (iolen * 8u)) - 1u);
}

static Bitu PCscsi_Read(Bitu port,Bitu iolen) {
	AM53C974 *c = static_cast<AM53C974*>(adapter);
	const unsigned int off = (unsigned int)(port - adapter->base),shift = (off & 3u) * 8u;
	if (off < 0x40) return shift ? 0u : c->read(off >> 2u);
	return (c->dma_read(off & ~3u) >> shift) & PCscsi_Mask(iolen);
}

static void PCscsi_Write(Bitu port,Bitu val,Bitu iolen) {
	AM53C974 *c = static_cast<AM53C974*>(adapter);
	const unsigned int off = (unsigned int)(port - adapter->base),shift = (off & 3u) * 8u;
	if (off < 0x40) { if (!shift) c->write(off >> 2u,(uint8_t)val); }
	else c->dma_write(off & ~3u,(uint32_t)val << shift,PCscsi_Mask(iolen) << shift);
}

/* from the PCI configuration space */
void AM53C974::configure(uint16_t newbase,bool io,bool master) {
	if (mapped) {
		rh.Uninstall();
		wh.Uninstall();
	}
	base = newbase;
	mapped = io && base != 0;
	if (mapped) {
		rh.Install(base,PCscsi_Read,IO_MA,128);
		wh.Install(base,PCscsi_Write,IO_MA,128);
	}
	bus_master = master;
}

template <class S> void AM53C974::fields(S &s) {
	bus.state(s);
	s.list(fifo); s(cmdreg); s(cmd); s(cmd_next); s(in_reset); s(step); s(cmd_phase); s(moved); s(ack);
	s(count_start); s(count); s(show_id); s(stat); s(intr); s(pending); s(seqstep); s(int_phase);
	s(destid); s(timeout); s(period); s(offset); s(clock); s(control); s(cost);
	s(dcmd); s(dstat); s(dcount); s(daddr); s(dleft); s(dcur); s(dlist); s(dlistpos); s(sbac); s(irq_on);
	s(bstate); s(target); s(lun); s(atn); s(req); s(phase); s(resume); s(running); s(waiting); s(done);
	s.list(msg_out); s.list(cdb); s.list(msg_in);
}

/* PCI configuration space. Its save state is the one of the PCI bus. */
class PCI_AM53C974_Device : public PCI_Device {
public:
	PCI_AM53C974_Device() : PCI_Device(0x1022,0x2020) {
		host_writew(config+0x06,0x0200);	/* DEVSEL timing 01b */
		config[0x08] = PCS_REVISION;
		config[0x09] = 0x00;			/* class 010000h: SCSI controller */
		config[0x0A] = 0x00;
		config[0x0B] = 0x01;
		config[0x0E] = 0x00;			/* header type */
		config_writemask[0x04] = 0x05;		/* I/O, bus master */
		host_writed(config_writemask+0x10,0xFFFFFF80u); /* BAR0: 128 bytes of I/O space */
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x01;			/* INTA# */
		memset(config_writemask+0x40,0xFF,16);	/* memory for the driver */
	}
	~PCI_AM53C974_Device();
	static AM53C974 *card(void) {
		return (adapter != NULL && adapter->kind() == 4) ? static_cast<AM53C974*>(adapter) : NULL;
	}
	/* as a BIOS leaves it */
	void BIOSConfigure(uint16_t base,uint8_t irq) {
		host_writew(config+0x04,0x0005);	/* I/O space and bus master enabled */
		host_writed(config+0x10,(uint32_t)base | 0x01u);
		config[0x3C] = irq;			/* interrupt line, as the BIOS routed INTA# */
		memset(config+0x40,0,16);
		Apply();
	}
	void Apply(void) {
		const uint32_t bar = host_readd(config+0x10) & 0xFFFFFF80u;
		if (card() != NULL) card()->configure((uint16_t)(bar <= 0xFF80u ? bar : 0),(config[0x04] & 1) != 0,(config[0x04] & 4) != 0);
	}
	void config_written(uint8_t regnum,Bitu iolen) override {
		if (config_touches(regnum,iolen,0x04,0x04) || config_touches(regnum,iolen,0x10,0x13)) Apply();
	}
	void config_loaded() override {
		Apply();
	}
};

/* the PCI bus emulation owns it */
static PCI_AM53C974_Device *scsi_pci = NULL;

PCI_AM53C974_Device::~PCI_AM53C974_Device() {
	scsi_pci = NULL;
}

/* ------------------------------------------------------------------------------------------
 * BusLogic BT-948
 * ------------------------------------------------------------------------------------------ */

#define BT_IOBASE		0xD900u
#define BT_MEMBASE		0xF0300000u
#define BT_MAX_SEGMENTS		8192u
#define BT_RESET_MS		2.0	/* self-test after a soft reset */
#define BT_BYTES_PER_MS		20000.0	/* Ultra SCSI, 8 bits */
#define BT_SYNC_PERIOD		5u	/* the same in units of 10 ns for each byte */
#define BT_SYNC_OFFSET		15u
#define BT_ISA_OFF		6u	/* no ISA address */
#define BT_AUTOSCSI		64u	/* the settings in the card's memory */
#define BT_AUTOSCSI_BYTES	64u

class BT948 : public AHA1542 {
public:
	BT948(uint8_t irq_,uint8_t isa_) : AHA1542(0,irq_,0),isa_setting(isa_) {
		addr_mask = 0xFFFFFFFFu;
		max_segments = BT_MAX_SEGMENTS;
		bytes_per_ms = BT_BYTES_PER_MS;
		soft_reset_ms = BT_RESET_MS;
		BT948::power_on();
	}
	~BT948() {
		if (mem_cb != MEM_Callout_t_none) MEM_FreeCallout(mem_cb);
	}
	static BT948 *card(void) {
		return (adapter != NULL && adapter->kind() == 5) ? static_cast<BT948*>(adapter) : NULL;
	}
	/* the ISA address: a number in the card's setup, command 95h and the answer of 86h */
	static uint16_t isa_base(uint8_t code) {
		static const uint16_t bases[BT_ISA_OFF] = { 0x330,0x334,0x230,0x234,0x130,0x134 };
		return code < BT_ISA_OFF ? bases[code] : 0;
	}
	static uint8_t isa_code(uint16_t b) {
		for (uint8_t i=0;i < BT_ISA_OFF;i++) if (isa_base(i) == b) return i;
		return BT_ISA_OFF;
	}

	uint8_t kind(void) const override { return 5; }
	void install(void) override {}		/* its PCI device does */
	void power_on(void) override;
	uint8_t read(unsigned int reg) override { return reg == 3 ? 0x80 : AHA1542::read(reg); }
	void configure(uint16_t newbase,uint32_t newmem);

	void state(SCSIStateOut &s) override { AHA1542::state(s); more(s); }
	void state(SCSIStateIn &s) override { AHA1542::state(s); more(s); isa_install(); }

protected:
	bool command_start(uint8_t c) override;
	void command_run(void) override;
	bool command_quiet(void) const override { return cmd == 0x05 || cmd == 0x95; }

private:
	uint8_t		isa_setting;		/* from the configuration */
	uint8_t		isa = BT_ISA_OFF;	/* now */
	uint8_t		local_ram[256] = {};
	uint32_t	membase = 0;
	MEM_Callout_t	mem_cb = MEM_Callout_t_none;

	void isa_install(void);
	void setup_ram(void);
	/* an answer whose length the guest asks for: longer than the data, the rest is 0 */
	void answer(std::vector<uint8_t> d) {
		d.resize(param[0] != 0 ? param[0] : 256u,0);
		out.assign(d.begin(),d.end());
	}
	template <class S> void more(S &s) { s(irq_on); s(mode32); s(strict); s(isa); s(local_ram); }
};

void BT948::power_on(void) {
	AHA1542::power_on();
	isa = isa_setting;
	isa_install();
	setup_ram();
}

/* the settings as the setup program of the card (AutoSCSI) stores them */
void BT948::setup_ram(void) {
	uint8_t *p = local_ram + BT_AUTOSCSI;
	memset(local_ram,0,sizeof(local_ram));
	p[0] = 'F';
	p[1] = 'A';
	p[2] = BT_AUTOSCSI_BYTES;
	memcpy(p + 3,"BT-948",6);
	p[10] = 0x04;			/* level-triggered interrupt */
	p[12] = irq;
	p[14] = HOST_SCSI_ID;
	p[15] = 0xB7;			/* terminated, parity, negotiates synchronous transfers, resets the bus, active negation */
	p[16] = 7;			/* bus-on and bus-off time */
	p[17] = 4;
	p[18] = 0x04;			/* translation for disks above 1 GB, no BIOS */
	/* SCSI IDs, 2 bytes each: devices that are used, fast and synchronous transfers, disconnection, START UNIT, Ultra */
	p[19] = p[23] = p[25] = p[27] = p[29] = p[34] = 0xFF;
	p[33] = 0x01;			/* INTA# */
	p[41] = 7;			/* the highest logical unit */
	uint16_t sum = 0;
	for (unsigned int i=0;i < BT_AUTOSCSI_BYTES - 2u;i++) sum = (uint16_t)(sum + p[i]);
	host_writew(p + 62,sum);
}

bool BT948::command_start(uint8_t c) {
	switch (c) {
		case 0x23: cmd_need = 0; break;		/* installed devices, SCSI IDs 8 to 15 */
		case 0x24: cmd_need = 0; break;		/* target devices, a bit for each */
		case 0x25: cmd_need = 1; break;		/* interrupt off or on */
		case 0x81: cmd_need = 5; break;		/* set up 32-bit mailboxes */
		case 0x84: cmd_need = 0; break;		/* third digit of the firmware version */
		case 0x85: cmd_need = 0; break;		/* letter of the firmware version */
		case 0x86: cmd_need = 0; break;		/* PCI card: ISA address, IRQ, termination */
		case 0x8B: cmd_need = 1; break;		/* model */
		case 0x8C: cmd_need = 1; break;		/* synchronous periods */
		case 0x8D: cmd_need = 1; break;		/* extended setup data */
		case 0x8F: cmd_need = 1; break;		/* strict round robin */
		case 0x90: cmd_need = 2; break;		/* write the card's memory: position, length, then the bytes */
		case 0x91: cmd_need = 2; break;		/* read it */
		case 0x95: cmd_need = 1; break;		/* set the ISA address */
		case 0x96: cmd_need = 1; break;		/* CCB format: where the logical unit and the tags are */
		default: return AHA1542::command_start(c);
	}
	return true;
}

void BT948::command_run(void) {
	switch (cmd) {
		case 0x04:
			out = { 'A','A','5','0' };	/* firmware 5.07B */
			break;
		case 0x0B:
			out = { 0,(uint8_t)(1u << (irq - 9u)),HOST_SCSI_ID };	/* no DMA channel */
			break;
		case 0x0D: {
			std::vector<uint8_t> d(34,0);
			d[0] = 0x03;		/* synchronous transfers, parity */
			d[1] = speed;
			d[2] = bus_on;
			d[3] = bus_off;
			d[4] = (uint8_t)mb_count;
			for (unsigned int i=0;i < 3;i++) d[5 + i] = (uint8_t)(mb_addr >> (16u - i * 8u));
			for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) if (IDE_SCSI_Present(i)) d[8 + i] = 0x80 | BT_SYNC_OFFSET;
			d[17] = 'B';
			d[18] = 'D';
			d[19] = 'F';		/* PCI */
			answer(d);
			break;
		}
		case 0x23:
			out.assign(8,0);
			break;
		case 0x24: {
			uint8_t bits = 0;
			for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) if (IDE_SCSI_Present(i)) bits |= (uint8_t)(1u << i);
			out = { bits,0 };
			break;
		}
		case 0x25:
			irq_on = param[0] != 0;
			update_irq();
			break;
		case 0x81:
			if (param[0] == 0) { command_invalid(); return; }
			mb_count = param[0];
			mb_addr = param[1] | ((uint32_t)param[2] << 8u) | ((uint32_t)param[3] << 16u) | ((uint32_t)param[4] << 24u);
			mbo_pos = mbi_pos = 0;
			mode32 = true;
			status &= (uint8_t)~AHA_INIT;
			LOG(LOG_MISC,LOG_DEBUG)("SCSI: %u mailboxes at %08Xh",(unsigned int)mb_count,(unsigned int)mb_addr);
			break;
		case 0x84: out = { '7' }; break;
		case 0x85: out = { 'B' }; break;
		case 0x86:
			out = { isa,irq,0x83,0 };	/* both halves of the bus are terminated */
			break;
		case 0x8B:
			answer({ '9','4','8',' ',' ' });
			break;
		case 0x8C: {
			std::vector<uint8_t> d(16,0);
			for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) if (IDE_SCSI_Present(i)) d[i] = BT_SYNC_PERIOD;
			answer(d);
			break;
		}
		case 0x8D: {
			std::vector<uint8_t> d(14,0);
			d[0] = 'E';		/* bus master with 32-bit addresses */
			d[2] = (uint8_t)BT_MAX_SEGMENTS;
			d[3] = (uint8_t)(BT_MAX_SEGMENTS >> 8u);
			d[4] = (uint8_t)mb_count;
			for (unsigned int i=0;i < 4;i++) d[5 + i] = (uint8_t)(mb_addr >> (i * 8u));
			d[9] = 0x40;		/* level-triggered interrupt */
			d[10] = '0';
			d[11] = '7';
			d[12] = 'B';
			d[13] = 0x18;		/* Ultra SCSI, automatic termination */
			answer(d);
			break;
		}
		case 0x8F: strict = param[0] != 0; break;
		case 0x90:
			if (param.size() == 2 && param[1] != 0) { cmd_need = param[1]; return; }
			for (size_t i=2;i < param.size();i++) local_ram[(uint8_t)(param[0] + i - 2u)] = param[i];
			break;
		case 0x91:
			for (unsigned int i=0;i < (param[1] != 0 ? param[1] : 256u);i++) out.push_back(local_ram[(uint8_t)(param[0] + i)]);
			break;
		case 0x95:
			if (param[0] > 7) { command_invalid(); return; }
			isa = (std::min)(param[0],(uint8_t)BT_ISA_OFF);
			isa_install();
			break;
		case 0x96: break;	/* the logical unit is where it was, and the tags do not matter */
		default:
			AHA1542::command_run();
			return;
	}
	command_done();
}

/* ports: single bytes on the ISA bus, the PCI bus splits larger accesses */
static Bitu BT948_ReadAt(unsigned int reg,Bitu iolen) {
	BT948 *c = BT948::card();
	Bitu v = 0;
	for (Bitu i=0;i < iolen;i++) v |= (Bitu)((c != NULL && reg + i < 4u) ? c->read((unsigned int)(reg + i)) : 0xFFu) << (i * 8u);
	return v;
}
static void BT948_WriteAt(unsigned int reg,Bitu val,Bitu iolen) {
	BT948 *c = BT948::card();
	for (Bitu i=0;i < iolen;i++) if (c != NULL && reg + i < 4u) c->write((unsigned int)(reg + i),(uint8_t)(val >> (i * 8u)));
}
static Bitu BT948_Read(Bitu port,Bitu iolen) { return BT948_ReadAt((unsigned int)port & 3u,iolen); }
static void BT948_Write(Bitu port,Bitu val,Bitu iolen) { BT948_WriteAt((unsigned int)port & 3u,val,iolen); }

class BT948_PageHandler : public PageHandler {
public:
	BT948_PageHandler() : PageHandler(PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override { return (uint8_t)BT948_ReadAt(reg(addr),1); }
	uint16_t readw(PhysPt addr) override { return (uint16_t)BT948_ReadAt(reg(addr),2); }
	uint32_t readd(PhysPt addr) override { return (uint32_t)BT948_ReadAt(reg(addr),4); }
	void writeb(PhysPt addr,uint8_t val) override { BT948_WriteAt(reg(addr),val,1); }
	void writew(PhysPt addr,uint16_t val) override { BT948_WriteAt(reg(addr),val,2); }
	void writed(PhysPt addr,uint32_t val) override { BT948_WriteAt(reg(addr),val,4); }
private:
	static unsigned int reg(PhysPt addr) { return (unsigned int)PAGING_GetPhysicalAddress(addr) & 4095u; }
};

static BT948_PageHandler bt948_page_handler;

static PageHandler *BT948_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return &bt948_page_handler;
}

void BT948::isa_install(void) {
	const uint16_t at = isa_base(isa);
	rh_data.Uninstall();
	wh_data.Uninstall();
	if (at == 0) return;
	rh_data.Install(at,BT948_Read,IO_MB,4);
	wh_data.Install(at,BT948_Write,IO_MB,4);
}

/* from the PCI configuration space, 0 = the card does not answer there */
void BT948::configure(uint16_t newbase,uint32_t newmem) {
	if (newbase != base) {
		rh.Uninstall();
		wh.Uninstall();
		base = newbase;
		if (base != 0) {
			rh.Install(base,BT948_Read,IO_MA,4);
			wh.Install(base,BT948_Write,IO_MA,4);
		}
	}
	if (newmem == membase) return;
	membase = newmem;
	if (mem_cb == MEM_Callout_t_none) mem_cb = MEM_AllocateCallout(MEM_TYPE_PCI);
	if (mem_cb == MEM_Callout_t_none) return;
	MEM_CalloutObject *cb = MEM_GetCallout(mem_cb);
	if (cb == NULL) return;
	cb->Uninstall();
	if (membase != 0) cb->Install(membase >> 12u,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(1)),BT948_MemCallout);
	MEM_PutCallout(cb);
	PAGING_ClearTLB();
}

/* PCI configuration space. Its save state is the one of the PCI bus. */
class PCI_BT948_Device : public PCI_Device {
public:
	PCI_BT948_Device() : PCI_Device(0x104B,0x1040) {
		host_writew(config+0x06,0x0200);	/* DEVSEL timing 01b */
		config[0x08] = 0x08;			/* revision */
		config[0x09] = 0x00;			/* class 010000h: SCSI controller */
		config[0x0A] = 0x00;
		config[0x0B] = 0x01;
		config[0x0E] = 0x00;			/* header type */
		config_writemask[0x04] = 0x07;		/* I/O, memory, bus master */
		config_writemask[0x0D] = 0xFF;		/* latency timer */
		host_writed(config+0x10,0x01u);
		host_writed(config_writemask+0x10,0xFFFFFFFCu); /* BAR0: 4 bytes of I/O space */
		host_writed(config_writemask+0x14,0xFFFFF000u); /* BAR1: the same registers in memory */
		host_writew(config+0x2C,0x104B);	/* subsystem */
		host_writew(config+0x2E,0x1040);
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x01;			/* INTA# */
	}
	~PCI_BT948_Device();
	/* as a BIOS leaves it */
	void BIOSConfigure(uint8_t irq) {
		host_writew(config+0x04,0x0007);	/* I/O and memory space and bus master enabled */
		host_writed(config+0x10,BT_IOBASE | 0x01u);
		host_writed(config+0x14,MEM_DeviceBaseOutsideRAM("BT-948",BT_MEMBASE));
		config[0x3C] = irq;			/* interrupt line, as the BIOS routed INTA# */
		Apply();
	}
	void Apply(void) {
		BT948 *c = BT948::card();
		if (c == NULL) return;
		const uint32_t io = host_readd(config+0x10) & 0xFFFFFFFCu;
		c->configure((uint16_t)(((config[0x04] & 1) != 0 && io <= 0xFFFCu) ? io : 0),
			(config[0x04] & 2) != 0 ? (host_readd(config+0x14) & 0xFFFFF000u) : 0);
	}
	void config_written(uint8_t regnum,Bitu iolen) override {
		if (config_touches(regnum,iolen,0x04,0x04) || config_touches(regnum,iolen,0x10,0x17)) Apply();
	}
	void config_loaded() override {
		Apply();
	}
};

/* the PCI bus emulation owns it */
static PCI_BT948_Device *bt_pci = NULL;

PCI_BT948_Device::~PCI_BT948_Device() {
	bt_pci = NULL;
}

/* ------------------------------------------------------------------------------------------
 * Configuration
 * ------------------------------------------------------------------------------------------ */

bool SCSI_AdapterPresent(void) {
	return adapter != NULL;
}

/* ------------------------------------------------------------------------------------------
 * The bus for the ASPI manager
 * ------------------------------------------------------------------------------------------ */

bool SCSI_DirectAttach(SCSIDirectUser *user) {
	if (adapter == NULL) return false;
	direct_user = user;
	direct_targets = 0;
	return true;
}

void SCSI_DirectDetach(void) {
	if (direct_user == NULL) return;
	for (unsigned int i=0;i <= SCSI_MAX_TARGETS;i++) { /* the last one is not a target */
		if (i < SCSI_MAX_TARGETS && (direct_targets & (1u << i))) SCSI_DirectAbort(i);
		PIC_RemoveSpecificEvents(AHA_Event,0x100u + i);
	}
	direct_user = NULL;
}

void SCSI_DirectSchedule(unsigned int id,double ms) {
	PIC_RemoveSpecificEvents(AHA_Event,0x100u + id);
	PIC_AddEvent(AHA_Event,ms,0x100u + id);
}

SCSIDirectCard SCSI_DirectCard(void) {
	SCSIDirectCard c;
	if (adapter == NULL) return c;
	c.base = adapter->base;
	c.irq = adapter->irq;
	c.id = HOST_SCSI_ID;
	c.name = adapter->name();
	return c;
}

bool SCSI_DirectCommand(unsigned int id,unsigned int lun,const uint8_t cdb[12]) {
	if (adapter == NULL) return true;
	direct_targets |= (uint8_t)(1u << id);
	return adapter->bus.command(id,lun,cdb);
}

SCSIPhase SCSI_DirectPhase(unsigned int id,uint8_t *&p,size_t &len) { return adapter->bus.phase(id,p,len); }
void SCSI_DirectDataDone(unsigned int id) { adapter->bus.data_done(id); }

uint8_t SCSI_DirectEnd(unsigned int id) {
	direct_targets &= (uint8_t)~(1u << id);
	return adapter->bus.status(id);
}

size_t SCSI_DirectSense(unsigned int id,uint8_t *p,size_t len) { return adapter->bus.take_sense(id,p,len); }

void SCSI_DirectAbort(unsigned int id) {
	direct_targets &= (uint8_t)~(1u << id);
	if (adapter != NULL) adapter->bus.abort(id);
}

void SCSI_DirectReset(unsigned int id) {
	direct_targets &= (uint8_t)~(1u << id);
	if (adapter != NULL) adapter->bus.reset_drive(id);
}

void SCSI_DirectIRQ(bool level) {
	if (adapter != NULL) PIC_SetIRQLine(adapter->irq,PIC_LINE_ASPI,level);
}

void SCSI_DirectRestore(uint8_t targets,bool level) {
	direct_targets = targets;
	if (adapter != NULL) PIC_RestoreIRQLine(adapter->irq,PIC_LINE_ASPI,level);
}

uint8_t SCSI_DirectTargets(void) { return direct_targets; }

bool SCSI_ValidDriveID(int id) {
	return id >= 0 && id < SCSI_MAX_TARGETS && id != (int)HOST_SCSI_ID;
}

int SCSI_ParseID(const std::string &s) {
	return (s.size() == 1 && s[0] >= '0' && s[0] <= '7' && SCSI_ValidDriveID(s[0] - '0')) ? s[0] - '0' : -1;
}

static void SCSI_Destroy(void) {
	if (adapter == NULL) return;
	IDE_SCSI_DestroyBus();
	delete adapter;
	adapter = NULL;
}

/* like the IDE controllers: set up again at a reset, but a guest system that is booted or reboots keeps its drives */
static void SCSI_OnReset(Section *sec) {
	static uint16_t base = 0;
	static uint8_t irq = 0,dma = 0;

	(void)sec;
	if ((bootguest || (use_quick_reboot && !bootvm)) && bootdrive >= 0) {
		if (adapter != NULL) adapter->power_on();
		/* the guest may have moved a Plug & Play or PCI card */
		if (scsi_pnp != NULL && scsi_pnp->present()) scsi_pnp->BIOSConfigure(base,irq,dma);
		if (scsi_pci != NULL && PCI_AM53C974_Device::card() != NULL) scsi_pci->BIOSConfigure(base,irq);
		if (bt_pci != NULL && BT948::card() != NULL) bt_pci->BIOSConfigure(irq);
		return;
	}
	SCSI_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("scsi"));
	const std::string type = section != NULL ? section->Get_string("type") : "none";
	const bool cp = type == "aha1542cp";
	const bool pnp = cp || type == "aha1520pnp";
	const bool small = (pnp && !cp) || type == "aha1520";
	const bool buslogic = type == "bt948";
	const bool pci = buslogic || type == "am53c974";
	if (!small && !pci && !cp && type != "aha1542b") return;
	const char *name = buslogic ? "BT-948" : pci ? "Am53C974" : cp ? "AHA-1542CP" : pnp ? "AHA-1520 Plug & Play" : (small ? "AHA-1520" : "AHA-1542B");
	if (IS_PC98_ARCH) {
		LOG_MSG("SCSI: the %s is not available in PC-98 mode",name);
		return;
	}
	if (pci && !has_pcibus_enable()) {
		LOG_MSG("SCSI: the %s needs the PCI bus ([dosbox] enable pci bus=true)",name);
		return;
	}
	base = (uint16_t)section->Get_hex("iobase");
	irq = (uint8_t)section->Get_int("irq");
	dma = (uint8_t)section->Get_int("dma");

	if (buslogic) {
		if (bt_pci == NULL) {
			PCI_BT948_Device *d = new PCI_BT948_Device();
			if (RegisterPCIDevice(d,0,11) < 0) {
				delete d;
				return;
			}
			bt_pci = d;
		}
		const uint8_t isa = BT948::isa_code(base);
		if (base != 0 && isa == BT_ISA_OFF) LOG_MSG("SCSI: the %s cannot be at ISA I/O %03Xh",name,base);
		adapter = new BT948(irq,isa);
		bt_pci->BIOSConfigure(irq);
		IDE_SCSI_CreateBus(section,adapter);
		if (isa == BT_ISA_OFF) LOG_MSG("SCSI: BusLogic %s (PCI) at I/O %04Xh IRQ %u",name,BT_IOBASE,irq);
		else LOG_MSG("SCSI: BusLogic %s (PCI) at I/O %04Xh and %03Xh IRQ %u",name,BT_IOBASE,base,irq);
		return;
	}
	if (pci) {
		if (scsi_pci == NULL) {
			PCI_AM53C974_Device *d = new PCI_AM53C974_Device();
			/* a slot of its own, see AC97_OnPowerOn() */
			if (RegisterPCIDevice(d,0,11) < 0) {
				delete d;
				return;
			}
			scsi_pci = d;
		}
		if (base != 0) LOG_MSG("SCSI: iobase does not apply to the %s",name);
		base = PCS_IOBASE;
		adapter = new AM53C974(base,irq);
		scsi_pci->BIOSConfigure(base,irq);
		IDE_SCSI_CreateBus(section,adapter);
		LOG_MSG("SCSI: AMD %s (PCI) at I/O %04Xh IRQ %u",name,base,irq);
		return;
	}

	/* each card has its own addresses, 0 = the default one */
	const bool fits = small ? (base == 0x340 || base == 0x140) : (base != 0x340 && base != 0x140);
	if (base == 0 || !fits) {
		if (base != 0) LOG_MSG("SCSI: the %s cannot be at I/O %03Xh",name,base);
		base = small ? 0x340 : 0x334;
	}
	if (small && (irq < 9 || irq > 12)) {
		LOG_MSG("SCSI: the %s cannot use IRQ %u",name,irq);
		irq = 11;
	}
	if (cp && irq == 9) {
		LOG_MSG("SCSI: the %s cannot use IRQ %u",name,irq);
		irq = 11;
	}
	if (cp && dma < 5) {
		LOG_MSG("SCSI: the %s cannot use DMA %u",name,dma);
		dma = 6;
	}

	if (small) adapter = new AHA152x(base,irq,pnp);
	else if (cp) adapter = new AHA1542CP(base,irq,dma);
	else adapter = new AHA1542(base,irq,dma);
	adapter->install();
	IDE_SCSI_CreateBus(section,adapter);
	if (pnp) {
		if (scsi_pnp != NULL && scsi_pnp->master != cp) ISA_PNP_devunreg(scsi_pnp); /* the other card */
		if (scsi_pnp == NULL) {
			scsi_pnp = new SCSI_PnP(cp);
			ISA_PNP_devreg(scsi_pnp);
		}
		scsi_pnp->BIOSConfigure(base,irq,dma);
	}
	if (small) LOG_MSG("SCSI: Adaptec %s at I/O %03Xh IRQ %u",name,base,irq);
	else LOG_MSG("SCSI: Adaptec %s at I/O %03Xh IRQ %u DMA %u",name,base,irq,dma);
}

static void SCSI_ShutDown(Section *sec) {
	(void)sec;
	SCSI_Destroy();
}

void SCSI_Init() {
	AddExitFunction(AddExitFunctionFuncPair(SCSI_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(SCSI_OnReset));
}

/* ------------------------------------------------------------------------------------------
 * Save states: the card. The drives are in the state of the IDE devices, the events and the IRQ line in the PIC's.
 * ------------------------------------------------------------------------------------------ */

void *AHA_Event_PIC_Event = (void*)((uintptr_t)AHA_Event);

namespace {
class SerializeSCSI : public SerializeGlobalPOD {
public:
	SerializeSCSI() : SerializeGlobalPOD("SCSI") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 3;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t head[2] = { version,(uint8_t)(adapter != NULL ? adapter->kind() : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (adapter == NULL) return;
		SCSIStateOut o = { stream };
		if (scsi_pnp != NULL && scsi_pnp->present()) scsi_pnp->state(o);
		adapter->state(o);
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		if (load(stream)) return;
		/* the PIC's state is loaded before this one: its events for the card belong to the card of the state */
		PIC_RemoveEvents(AHA_Event);
		if (adapter != NULL) adapter->power_on();
	}

	bool load(std::istream& stream) {
		uint8_t head[2] = { 0,0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (!stream || head[0] != version) {
			LOG_MSG("SCSI: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			return false;
		}
		if (!head[1]) return adapter == NULL;
		if (adapter == NULL || adapter->kind() != head[1]) {
			LOG_MSG("SCSI: the save state has a host adapter that this machine does not have, state not loaded");
			return false;
		}
		SCSIStateIn i = { stream };
		if (scsi_pnp != NULL && scsi_pnp->present()) {
			scsi_pnp->state(i);
			if (stream) scsi_pnp->state_apply();
		}
		adapter->state(i);
		if (!stream) {
			LOG_MSG("SCSI: the save state is damaged, the host adapter is reset");
			return false;
		}
		PIC_RestoreIRQLine(adapter->irq,PIC_LINE_SCSI,adapter->irq_level());
		return true;
	}
} dummy_scsi;
}
