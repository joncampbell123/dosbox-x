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

/* SCSI host adapters. The CD-ROM drives on the bus are those of ide.cpp (see scsi.h).
 *
 * Adaptec AHA-1542B (ISA). Windows NT from 3.1, Windows 95/98 and OS/2 come with a driver for it, for DOS there is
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
 * arbitrates the bus: the driver programs it for cascade mode, here transfers do not depend on that. */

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

extern int bootdrive;
extern bool bootguest, bootvm, use_quick_reboot;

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

/* SCSI status of a target */
enum { SCSI_GOOD = 0x00, SCSI_CHECK_CONDITION = 0x02 };

#define AHA_MAX_SEGMENTS	17u
#define AHA_SCSI_ID		7u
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
	enum Kind { None = 0, Drive, Answer, NoTarget };

	uint32_t	kind = None;
	uint32_t	ccb = 0;		/* address */
	uint8_t		op = 0,ctrl = 0,cdblen = 0,senselen = 0;
	uint32_t	total = 0,moved = 0;	/* bytes of the host's buffer, bytes moved */
	uint8_t		overrun = 0;		/* the target had more data than the buffer */
	uint8_t		moving = 0;		/* the data phase waits for the end of the transfer */
	std::vector<AHA_Segment> seg;
	/* Answer: the card or a logical unit that does not exist answers, not the drive */
	std::vector<uint8_t> answer;
	uint8_t		status = SCSI_GOOD;
	std::vector<uint8_t> sense;
};

struct AHA_Answer {
	uint32_t	ccb;
	uint8_t		code;
};

static void AHA_Event(Bitu val);

class AHA1542 : public SCSIHost {
public:
	uint16_t	base;
	uint8_t		irq,dma;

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
	uint8_t		attention = 0;		/* bit mask of targets that have a unit attention (reset) to report */

	IO_ReadHandleObject  rh;
	IO_WriteHandleObject wh;

	AHA1542(uint16_t base_,uint8_t irq_,uint8_t dma_) : base(base_),irq(irq_),dma(dma_) {
		power_on();
	}
	~AHA1542() {
		PIC_RemoveEvents(AHA_Event);
		PIC_DeActivateIRQ(irq);
	}

	void install(void);
	void power_on(void);
	void reset(bool hard);
	void bus_reset(void);
	void event(unsigned int v);
	uint8_t read(unsigned int reg);
	void write(unsigned int reg,uint8_t v);

	void TargetReady(unsigned int id) override { schedule(id,AHA_COMMAND_MS); }

	template <class S> void state(S &s);

private:
	static void schedule(unsigned int v,double ms) {
		PIC_RemoveSpecificEvents(AHA_Event,v);
		PIC_AddEvent(AHA_Event,ms,v);
	}
	void interrupt(uint8_t reason);
	void clear_interrupt(void);
	void forget_commands(void);

	bool command_start(uint8_t c);
	void command_run(void);
	void command_end(void);
	void command_invalid(void);

	void scan_mailboxes(void);
	void start(uint32_t ccb);
	void execute(unsigned int id,const uint8_t *cdb);
	void abort(uint32_t ccb);
	void go_on(unsigned int id);
	void finish(unsigned int id,uint8_t host,uint8_t target);
	void return_ccb(uint32_t ccb,uint8_t code);
	void flush_answers(void);
	void start_waiting(void);
	size_t move(AHA_Command &c,uint8_t *p,size_t len,bool to_host);
};

static AHA1542 *aha = NULL;

static uint32_t addr3(PhysPt p) {
	return ((uint32_t)phys_readb(p) << 16u) | ((uint32_t)phys_readb(p + 1u) << 8u) | phys_readb(p + 2u);
}

static void write_guest(uint32_t a,uint8_t v) {
	phys_writeb((PhysPt)(a & 0xFFFFFFu),v);
}

static uint8_t read_guest(uint32_t a) {
	return phys_readb((PhysPt)(a & 0xFFFFFFu));
}

/* ------------------------------------------------------------------------------------------
 * Interrupt, reset
 * ------------------------------------------------------------------------------------------ */

void AHA1542::interrupt(uint8_t reason) {
	if (intr != 0 || !intr_wait.empty()) {
		intr_wait.push_back(reason);
		return;
	}
	intr = (uint8_t)(AHA_ANYINTR | reason);
	PIC_ActivateIRQ(irq);
}

void AHA1542::clear_interrupt(void) {
	status &= (uint8_t)~AHA_INVDCMD;
	if (intr == 0) return;
	intr = 0;
	PIC_DeActivateIRQ(irq);
	if (!intr_wait.empty()) schedule(AHA_EV_INTERRUPT,0.01);
}

void AHA1542::forget_commands(void) {
	for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) {
		if (active[i].kind == AHA_Command::Drive) IDE_SCSI_Abort(i);
		active[i] = AHA_Command();
	}
	waiting.clear();
	answers.clear();
	PIC_RemoveEvents(AHA_Event);
}

void AHA1542::bus_reset(void) {
	for (unsigned int i=0;i < SCSI_MAX_TARGETS;i++) IDE_SCSI_ResetDrive(i);
	attention = 0xFF;
}

void AHA1542::power_on(void) {
	reset(true);
	PIC_RemoveEvents(AHA_Event);
	attention = 0;
	status = AHA_INIT | AHA_IDLE;
}

void AHA1542::reset(bool hard) {
	forget_commands();
	intr_wait.clear();
	intr = 0;
	PIC_DeActivateIRQ(irq);
	cmd_active = false;
	cmd_need = 0;
	param.clear();
	out.clear();
	mb_count = mb_addr = mbo_pos = mbi_pos = 0;
	mbo_interrupt = false;
	selto_on = true;
	selto_ms = 250;
	bus_on = 11;
	bus_off = 4;
	speed = 0;
	if (hard) {
		bus_reset();
		status = AHA_STST;
		schedule(AHA_EV_RESET_DONE,AHA_RESET_MS);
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
	if (cmd != 0x05) interrupt(AHA_HACC);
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
			status &= (uint8_t)~AHA_INIT;
			LOG(LOG_MISC,LOG_DEBUG)("SCSI: %u mailboxes at %06Xh",(unsigned int)mb_count,(unsigned int)mb_addr);
			break;
		case 0x04:
			/* board ID 41h = AHA-1540B/1542B, standard options, firmware revision. (Drivers do without scatter/gather
			 * if the revision is 33h, which had a fault, or if command 21h is missing.) */
			out = { 0x41,0x30,0x32,0x30 };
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
			out.push_back(AHA_SCSI_ID);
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
		if (v & AHA_SCRST) { forget_commands(); bus_reset(); }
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
		LOG(LOG_MISC,LOG_DEBUG)("SCSI: the AHA-1542B does not have adapter command %02Xh",v);
		command_invalid();
	}
	else if (cmd_need == 0) command_run();
}

/* ------------------------------------------------------------------------------------------
 * Mailboxes and CCBs
 * ------------------------------------------------------------------------------------------ */

void AHA1542::scan_mailboxes(void) {
	for (uint32_t n=0;n < mb_count;n++) {
		const uint32_t box = mb_addr + mbo_pos * 4u;
		const uint8_t code = read_guest(box);
		if (code != 0) {
			const uint32_t ccb = addr3((PhysPt)((box + 1u) & 0xFFFFFFu));
			write_guest(box,0);
			if (mbo_interrupt) interrupt(AHA_MBOA);
			if (code == 1) start(ccb);
			else if (code == 2) abort(ccb);
			else {
				write_guest(ccb + 14u,AHA_HS_BADMBO);
				return_ccb(ccb,4);
			}
		}
		mbo_pos = (mbo_pos + 1u) % mb_count;
	}
}

void AHA1542::return_ccb(uint32_t ccb,uint8_t code) {
	answers.push_back({ ccb,code });
	flush_answers();
}

void AHA1542::flush_answers(void) {
	while (!answers.empty() && mb_count != 0) {
		const uint32_t box = mb_addr + (mb_count + mbi_pos) * 4u;
		if (read_guest(box) != 0) {
			/* the guest has not emptied it yet */
			schedule(AHA_EV_MAILBOX_IN,1.0);
			return;
		}
		const AHA_Answer a = answers.front();
		answers.pop_front();
		write_guest(box + 1u,(uint8_t)(a.ccb >> 16u));
		write_guest(box + 2u,(uint8_t)(a.ccb >> 8u));
		write_guest(box + 3u,(uint8_t)a.ccb);
		write_guest(box,a.code);
		mbi_pos = (mbi_pos + 1u) % mb_count;
		interrupt(AHA_MBIF);
	}
}

void AHA1542::start(uint32_t ccb) {
	const unsigned int id = read_guest(ccb + 1u) >> 5u;

	if (active[id].kind != AHA_Command::None) {
		waiting.push_back(ccb);
		return;
	}

	AHA_Command &c = active[id];
	c = AHA_Command();
	c.kind = AHA_Command::Answer;
	c.ccb = ccb;
	c.op = read_guest(ccb);
	c.ctrl = read_guest(ccb + 1u);
	c.cdblen = read_guest(ccb + 2u);
	c.senselen = read_guest(ccb + 3u);

	const bool list = c.op == 2 || c.op == 4;
	const uint32_t len = addr3((PhysPt)((ccb + 4u) & 0xFFFFFFu)),data = addr3((PhysPt)((ccb + 7u) & 0xFFFFFFu));

	if (c.op == 0x81) { /* bus device reset */
		if (!IDE_SCSI_Present(id)) c.kind = AHA_Command::NoTarget;
		else {
			IDE_SCSI_ResetDrive(id);
			attention |= (uint8_t)(1u << id);
		}
		schedule(id,c.kind == AHA_Command::NoTarget ? (double)selto_ms : AHA_COMMAND_MS);
		return;
	}
	if (c.op != 0 && !list && c.op != 3) {
		finish(id,AHA_HS_BADOP,SCSI_GOOD);
		return;
	}
	if (c.cdblen == 0 || c.cdblen > 12 || (list && (len % 6u != 0 || len > AHA_MAX_SEGMENTS * 6u))) {
		finish(id,AHA_HS_BADCCB,SCSI_GOOD);
		return;
	}
	/* both direction bits: no data are moved */
	if ((c.ctrl & 0x18) != 0x18) {
		if (list) {
			for (uint32_t i=0;i < len / 6u;i++) {
				AHA_Segment s;
				s.len = addr3((PhysPt)((data + i * 6u) & 0xFFFFFFu));
				s.addr = addr3((PhysPt)((data + i * 6u + 3u) & 0xFFFFFFu));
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
	if (id == AHA_SCSI_ID || !IDE_SCSI_Present(id)) {
		c.kind = AHA_Command::NoTarget;
		schedule(id,(selto_on && selto_ms != 0) ? (double)selto_ms : 250.0);
		return;
	}

	uint8_t cdb[12] = {};
	for (unsigned int i=0;i < c.cdblen;i++) cdb[i] = read_guest(ccb + 18u + i);
	execute(id,cdb);
}

/* the target has the command */
void AHA1542::execute(unsigned int id,const uint8_t *in) {
	AHA_Command &c = active[id];
	const uint8_t op = in[0];
	const unsigned int lun = c.ctrl & 7u;
	uint8_t cdb[12];

	memcpy(cdb,in,sizeof(cdb));

	/* the drive is logical unit 0. SCSI-2: INQUIRY of another unit says that there is none, REQUEST SENSE too */
	if (lun != 0) {
		if (op == 0x12) {
			c.answer.assign(36,0x20);
			c.answer[0] = 0x7F;
			c.answer[1] = 0x00;
			c.answer[2] = c.answer[3] = 0x02;
			c.answer[4] = 31;
			c.answer[5] = c.answer[6] = c.answer[7] = 0x00;
			if (c.answer.size() > cdb[4]) c.answer.resize(cdb[4]);
		}
		else {
			std::vector<uint8_t> s(18,0);
			s[0] = 0x70;
			s[2] = 0x05;	/* illegal request */
			s[7] = 10;
			s[12] = 0x25;	/* logical unit not supported */
			if (op == 0x03) {
				c.answer = s;
				if (c.answer.size() > cdb[4]) c.answer.resize(cdb[4]);
			}
			else {
				c.sense = s;
				c.status = SCSI_CHECK_CONDITION;
			}
		}
		schedule(id,AHA_COMMAND_MS);
		return;
	}

	/* after a reset the first command other than INQUIRY gets a unit attention, or REQUEST SENSE returns it */
	if ((attention & (1u << id)) && op != 0x12) {
		attention &= (uint8_t)~(1u << id);
		IDE_SCSI_SetSense(id,0x06,0x29,0x00);
		if (op != 0x03) {
			c.status = SCSI_CHECK_CONDITION; /* the drive has the sense data */
			schedule(id,AHA_COMMAND_MS);
			return;
		}
	}

	switch (op) {
		case 0x16: /* RESERVE */
		case 0x17: /* RELEASE */
			schedule(id,AHA_COMMAND_MS);
			return;
		case 0x08: /* READ(6) */
			cdb[0] = 0x28;
			cdb[1] = 0;
			cdb[2] = 0;
			cdb[3] = in[1] & 0x1F;
			cdb[4] = in[2];
			cdb[5] = in[3];
			cdb[6] = 0;
			cdb[7] = in[4] == 0 ? 1 : 0;
			cdb[8] = in[4];
			cdb[9] = 0;
			break;
		case 0x0B: /* SEEK(6) */
			cdb[0] = 0x2B;
			cdb[1] = 0;
			cdb[2] = 0;
			cdb[3] = in[1] & 0x1F;
			cdb[4] = in[2];
			cdb[5] = in[3];
			break;
		default:
			cdb[1] &= 0x1F; /* SCSI-1 and 2 have the logical unit in the command too */
			break;
	}

	c.kind = AHA_Command::Drive;
	IDE_SCSI_Command(id,cdb);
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
			MEM_CodeWritten((PhysPt)(a & 0xFFFFFFu),k); /* code may have been loaded here */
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
		case AHA_Command::Answer:
			if (!c.answer.empty()) move(c,c.answer.data(),c.answer.size(),true);
			finish(id,AHA_HS_OK,c.status);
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
	const SCSIPhase ph = IDE_SCSI_Phase(id,p,len);

	if (ph == SCSIPhase::Busy) return;
	if (ph == SCSIPhase::Status) {
		finish(id,AHA_HS_OK,IDE_SCSI_CheckCondition(id) ? SCSI_CHECK_CONDITION : SCSI_GOOD);
		return;
	}

	const bool to_host = ph == SCSIPhase::DataIn;
	if (c.total != 0 && (c.ctrl & (to_host ? 0x10 : 0x08)) != 0) {
		IDE_SCSI_Abort(id);
		finish(id,AHA_HS_BADDIR,SCSI_GOOD);
		return;
	}
	if (!c.moving) {
		/* it takes as long as the bus does: 5 MB/s, both the SCSI bus and the card's default DMA speed */
		c.moving = 1;
		schedule(id,(double)len / 5000.0);
		return;
	}
	c.moving = 0;
	const size_t k = move(c,p,len,to_host);
	if (!to_host && k < len) memset(p + k,0,len - k);
	IDE_SCSI_DataDone(id); /* TargetReady() follows */
}

void AHA1542::finish(unsigned int id,uint8_t host,uint8_t target) {
	AHA_Command c;
	std::swap(c,active[id]);
	PIC_RemoveSpecificEvents(AHA_Event,id);

	const uint32_t left = c.total - c.moved;

	if (target == SCSI_CHECK_CONDITION && c.senselen != 1) {
		/* automatic REQUEST SENSE, to the room after the SCSI command */
		uint8_t s[256];
		size_t n = c.senselen != 0 ? c.senselen : 14u;
		if (!c.sense.empty()) {
			n = (std::min)(n,c.sense.size());
			memcpy(s,c.sense.data(),n);
		}
		else n = IDE_SCSI_TakeSense(id,s,n);
		for (size_t i=0;i < n;i++) write_guest(c.ccb + 18u + c.cdblen + (uint32_t)i,s[i]);
	}

	if (c.op == 3 || c.op == 4) {
		write_guest(c.ccb + 4u,(uint8_t)(left >> 16u));
		write_guest(c.ccb + 5u,(uint8_t)(left >> 8u));
		write_guest(c.ccb + 6u,(uint8_t)left);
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
		if (active[read_guest(ccb + 1u) >> 5u].kind != AHA_Command::None) { i++; continue; }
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
		if (active[i].kind == AHA_Command::Drive) IDE_SCSI_Abort(i);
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
		PIC_ActivateIRQ(irq);
	}
}

static void AHA_Event(Bitu val) {
	if (aha != NULL) aha->event((unsigned int)val);
}

static Bitu AHA_Read(Bitu port,Bitu iolen) {
	(void)iolen;
	return aha != NULL ? aha->read((unsigned int)(port - aha->base)) : 0xFF;
}

static void AHA_Write(Bitu port,Bitu val,Bitu iolen) {
	(void)iolen;
	if (aha != NULL) aha->write((unsigned int)(port - aha->base),(uint8_t)val);
}

void AHA1542::install(void) {
	rh.Install(base,AHA_Read,IO_MB,4);
	wh.Install(base,AHA_Write,IO_MB,4);
}

/* ------------------------------------------------------------------------------------------
 * Configuration
 * ------------------------------------------------------------------------------------------ */

bool SCSI_AdapterPresent(void) {
	return aha != NULL;
}

bool SCSI_ValidDriveID(int id) {
	return id >= 0 && id < SCSI_MAX_TARGETS && id != (int)AHA_SCSI_ID;
}

int SCSI_ParseID(const std::string &s) {
	return (s.size() == 1 && s[0] >= '0' && s[0] <= '7' && SCSI_ValidDriveID(s[0] - '0')) ? s[0] - '0' : -1;
}

static void SCSI_Destroy(void) {
	if (aha == NULL) return;
	IDE_SCSI_DestroyBus();
	delete aha;
	aha = NULL;
}

/* like the IDE controllers: set up again at a reset, but a guest system that is booted or reboots keeps its drives */
static void SCSI_OnReset(Section *sec) {
	(void)sec;
	if ((bootguest || (use_quick_reboot && !bootvm)) && bootdrive >= 0) {
		if (aha != NULL) aha->power_on();
		return;
	}
	SCSI_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("scsi"));
	if (section == NULL || std::string(section->Get_string("type")) != "aha1542b") return;
	if (IS_PC98_ARCH) {
		LOG_MSG("SCSI: the AHA-1542B is an ISA card, not available in PC-98 mode");
		return;
	}
	const uint16_t base = (uint16_t)section->Get_hex("iobase");
	const uint8_t irq = (uint8_t)section->Get_int("irq"),dma = (uint8_t)section->Get_int("dma");

	aha = new AHA1542(base,irq,dma);
	aha->install();
	IDE_SCSI_CreateBus(section,aha);
	LOG_MSG("SCSI: Adaptec AHA-1542B at I/O %03Xh IRQ %u DMA %u",base,irq,dma);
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

static bool aha_state_loaded = false;

/* the events in the loaded PIC state belong to the card of the state */
void SCSI_RestoreEvents(void) {
	if (!aha_state_loaded) PIC_RemoveEvents(AHA_Event);
	aha_state_loaded = false;
}

template <class S> void AHA1542::state(S &s) {
	s(status); s(intr); s.list(intr_wait);
	s(cmd); s(cmd_need); s(cmd_active); s.list(param); s.list(out);
	s(mb_count); s(mb_addr); s(mbo_pos); s(mbi_pos); s(mbo_interrupt); s.list(answers);
	s(selto_on); s(selto_ms); s(bus_on); s(bus_off); s(speed); s(ram); s(fifo);
	for (AHA_Command &c : active) {
		s(c.kind); s(c.ccb); s(c.op); s(c.ctrl); s(c.cdblen); s(c.senselen);
		s(c.total); s(c.moved); s(c.overrun); s(c.moving);
		s.list(c.seg); s.list(c.answer); s(c.status); s.list(c.sense);
	}
	s.list(waiting);
	s(signature); s(attention);
}

namespace {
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

class SerializeSCSI : public SerializeGlobalPOD {
public:
	SerializeSCSI() : SerializeGlobalPOD("SCSI") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t head[2] = { version,(uint8_t)(aha != NULL ? 1 : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (aha == NULL) return;
		SCSIStateOut o = { stream };
		aha->state(o);
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		aha_state_loaded = false;
		uint8_t head[2] = { 0,0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (!stream || head[0] != version) {
			LOG_MSG("SCSI: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			return;
		}
		if (!head[1]) return;
		if (aha == NULL) {
			LOG_MSG("SCSI: the save state has the host adapter but this machine does not, state not loaded");
			return;
		}
		SCSIStateIn i = { stream };
		aha->state(i);
		if (!stream) {
			LOG_MSG("SCSI: the save state is damaged, the host adapter is reset");
			aha->power_on();
			return;
		}
		aha_state_loaded = true;
	}
} dummy_scsi;
}
