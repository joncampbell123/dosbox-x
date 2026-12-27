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

/* DOS driver for the Pro AudioSpectrum cards of pas.cpp, in place of Media Vision's MVSOUND.SYS. Many DOS games only find
 * the card through it: it tells them the IRQ and DMA channel. The interface is the one of the "Pro AudioSpectrum
 * Developer's Toolkit Reference" (chapters 20 to 22 and appendix F). Where that leaves something open, this does what
 * MVSOUND.SYS 3.24 does (src/tools/pastest compares them).
 *
 *   INT 2Fh AX=BC00h and up: is the driver there, version, IRQ and DMA channel, and the addresses of two tables.
 *   State table: the registers of the card cannot be read on the first card, so programs keep in this table what was
 *     last written to them. They set single bits of it, so it has to be right from the start: with 0 for the filter
 *     (B8Ah) there would be no sound.
 *   Function table: routines for mixer, volume, filter and so on, called with registers.
 *   Device MVPROAS: takes commands in words ("SET OUTPUT MIXER LEFT PCM TO 75%"). Reading it gives the answer.
 *
 * The routines work on the emulated card directly and not through the ports, so they do the same in a DOS window of
 * Windows 3.x.
 *
 * Unlike MVSOUND.SYS this does not turn down the volume when it starts, the card has the same volume as without a driver.
 * And a level of 50% is half the amplitude (-6 dB). MVSOUND.SYS takes 50% of the steps of the chip, which is -31 dB on the
 * mixer of the PAS 16, and a sound can go through three such controls. Games that set all of them, like Inca, would be
 * silent next to the other sound cards here. The levels that programs read back are the same as with MVSOUND.SYS.
 *
 * The volume keys (Ctrl+Alt+U, D, M) work like those of MVSOUND.SYS, after the INT 9 handler of the BIOS: a program that has
 * its own handler and does not call the old one gets them as normal keys. INT 2Fh AX=BC05h, the commands in binary form,
 * follows BINARY.H of the SDK. In MVSOUND.SYS 3.24 those for the mixer do not work. */

#include "config.h"

#if !defined(OSFREE)

#include <algorithm>
#include <string>
#include <vector>
#include <math.h>
#include <string.h>

#include "dosbox.h"
#include "bios.h"
#include "callback.h"
#include "control.h"
#include "cpu.h"
#include "dos_inc.h"
#include "inout.h"
#include "logging.h"
#include "mem.h"
#include "pas.h"
#include "regs.h"
#include "setup.h"
#include "timer.h"

namespace {

const uint16_t MV = 0x4D56;		/* "MV" */

/* The state table */
enum {
	ST_MIXER = 0x0C,		/* B88h */
	ST_FILTER = 0x0E,		/* B8Ah */
	ST_CROSS = 0x12,		/* F8Ah */
	ST_SIZE = 35
};

/* The functions of the table. MVSOUND.SYS 1.x had the first 4, the Toolkit documents 10. */
enum {
	FN_SETMIXER, FN_SETVOLUME, FN_SETFILTER, FN_SETCROSS, FN_GETMIXER, FN_GETVOLUME, FN_GETFILTER, FN_GETCROSS,
	FN_REALSOUND, FN_FMSPLIT, FN_NOTHING1, FN_NOTHING2, FN_SETCROSS2, FN_GETCROSS2, FUNCTIONS
};

/* The mixer for a source: CX in the functions */
enum { MIX_OUTPUT = 0x00, MIX_INPUT = 0x40 };

/* The sources: DX in the functions. 1-7 are left, 8-14 right in the same order, the Sound Blaster is 0 and 15. */
enum { SRC_SB, SRC_FM, SRC_IMIXER, SRC_EXT, SRC_INT, SRC_MIC, SRC_PCM, SRC_SPEAKER, SRC_RIGHT = 7, SOURCES = 16 };

/* The volume control: CX in the functions, 40h can be added */
enum { VOL_LOUDNESS, VOL_ENHANCED, VOL_BASS, VOL_TREBLE, VOL_LEFT, VOL_RIGHT, VOL_MODE,
	VOL_MUTED,			/* not one of the chip: the mute key was pressed */
	VOLUMES };

/* offsets in the segment of the driver */
enum {
	OFS_HEADER = 0x00,		/* device header */
	OFS_STRATEGY = 0x12,
	OFS_INTERRUPT = 0x1A,
	OFS_FUNCTIONS = 0x24,		/* one routine every 8 bytes */
	OFS_TABLE = 0x94,		/* their addresses */
	OFS_STATE = 0xCC,
	OFS_PATH = 0xF0,
	OFS_MESSAGE = 0xF4,
	DRIVER_SIZE = 0x150
};
static_assert(OFS_FUNCTIONS + FUNCTIONS * 8 <= OFS_TABLE && OFS_TABLE + FUNCTIONS * 4 <= OFS_STATE && OFS_STATE + ST_SIZE <= OFS_PATH,"PAS driver layout");

const char MSG_OKAY[] = "Okay",MSG_ERROR[] = "Stop, there is an error in that last command";

/* 0 (muted), voice 3 kHz, telephone 6 kHz, AM 9 kHz, FM 12 kHz, cassette 16 kHz, CD 18 kHz: the value for B8Ah and percent */
const uint8_t filter_code[7] = { 0x00,0x24,0x39,0x31,0x29,0x22,0x21 };
const uint8_t filter_percent[7] = { 0,17,34,50,67,84,100 };

/* The 12 levels of the serial mixer (LMC835), see pas.cpp. 0 is off. Bit 6 is for the input mixer. */
const uint8_t lmc835_code[13] = {
	0x00,0x20,0x10,0x08,0x04,0x02,0x12,0x2A,0x16,0x01,0x29,0x2D,0x2F
};

/* The sources on the MV508 (78Bh) */
const uint8_t mv508_source[SOURCES] = {
	0x37,0x30,0x31,0x32,0x33,0x34,0x35,0x36, 0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57
};
const uint8_t mv508_volume[6] = { 0x02,0x02,0x03,0x04,0x21,0x41 };

const unsigned int HELD_MAX = 16;

/* a change of a level, at once or over a time */
struct Change {
	uint8_t		volume;			/* 0: a source of the mixer, 1: the volume control */
	uint8_t		mixer;			/* MIX_OUTPUT, MIX_INPUT */
	uint8_t		channel;
	uint8_t		to;
	int16_t		from;			/* -1: as it is when the change starts */
	uint8_t		relative;		/* 1: up by "to", 2: down */
	uint8_t		started;
	uint32_t	time,elapsed;		/* in ms */
};

/* everything that is not in the memory of the guest. Goes into save states as it is. */
struct State {
	uint8_t		level[2][SOURCES];	/* the levels for the output and input mixer, in units of the chip */
	uint8_t		mixer[SOURCES];		/* where the source goes, MIX_... */
	uint8_t		volume[VOLUMES];	/* loudness and enhanced stereo are 0 or 1, bass and treble 0-12 */
	uint8_t		filter;			/* 0-6 */
	uint8_t		unmuted_filter;		/* the one that MUTE OFF brings back */
	uint16_t	hotkey[3];		/* INT 2Fh AX=BC0Ah */

	uint32_t	device_request;
	char		command[128];		/* the line that comes in */
	uint8_t		command_size;
	char		reply[64];		/* the answer to the last command, or "" */
	uint8_t		reply_pos;
	uint8_t		reading;		/* the reply is being read */
	uint8_t		line_feed;		/* the next read gives it */

	uint8_t		held;			/* HOLD: changes wait for RELEASE */
	uint8_t		running;		/* the changes in "change" are under way */
	uint8_t		changes;
	Change		change[HELD_MAX];
};

/* INT 2Fh AX=BC05h, DX:BX is the address of these words */
enum {
	BC_COMMAND,			/* reset, set, get, hold, release */
	BC_DEVICE,			/* cross channel, filter, mixer, real sound, volume */
	BC_SELECT,			/* the mixer, volume control or cross channel bits */
	BC_FROMFLAG, BC_FROMTYPE, BC_FROM,
	BC_TOFLAG,			/* -1: to, -2: up, -3: down */
	BC_TOTYPE,			/* 1: units of the chip, 2: percent */
	BC_TO,
	BC_RESERVED1,
	BC_LEFTFLAG, BC_LEFT,		/* the source */
	BC_RIGHTFLAG, BC_RIGHT,
	BC_SECONDSFLAG, BC_SECONDS,
	BC_RESERVED2,
	BC_ERROR,
	BC_MESSAGE			/* the address of the answer */
};

struct Token {
	std::string	word;			/* upper case, or one other character */
	int		number = -1;
};

class Parser;

class PASDriver {
public:
	PASDriver(const PASCard &c);
	~PASDriver();

	void Strategy(void) { st.device_request = RealMake(SegValue(es),reg_bx); }
	void Interrupt(void);
	void Function(unsigned int n);
	bool Multiplex(void);
	void Tick(void);
	void Loaded(const State &state);	/* from a save state */
	void Key(uint8_t scancode);

	State			st;

private:
	friend class Parser;

	PASCard			card;
	uint16_t		seg;
	CALLBACK_HandlerObject	cb_strategy,cb_interrupt,cb_function[FUNCTIONS];

	PhysPt Mem(unsigned int ofs) const { return PhysMake(seg,(uint16_t)ofs); }
	uint8_t Reg(unsigned int n) const { return phys_readb(Mem(OFS_STATE + n)); }
	void SetReg(unsigned int n,uint8_t v) { phys_writeb(Mem(OFS_STATE + n),v); }

	unsigned int MixerMax(void) const { return 31; }
	unsigned int VolumeMax(unsigned int device) const;
	static unsigned int FromPercent(unsigned int percent,unsigned int max) { return (std::min)(percent,100u) * max / 100u; }
	static unsigned int ToPercent(unsigned int v,unsigned int max);

	static unsigned int Steps(unsigned int v,unsigned int max,double db,unsigned int steps);

	void Reset(void);
	void SetSource(unsigned int channel,unsigned int mixer,unsigned int level);
	void SetVolume(unsigned int device,unsigned int v);
	void SetFilter(unsigned int n);
	void SetCross(unsigned int bits);
	void SetRealSound(bool on);
	void SetFMSplit(bool mono);
	uint16_t GetMixer(unsigned int mixer,unsigned int channel) const;
	uint16_t GetVolume(unsigned int device) const;

	std::string MixerText(unsigned int mixer_left,unsigned int mixer_right,unsigned int left,unsigned int right) const;
	std::string CrossText(void) const;
	bool Muted(void) const { return st.filter == 0 || st.volume[VOL_MUTED] != 0; }
	void MuteKey(bool on);
	void Block(PhysPt b);
	void SetReply(const std::string &s);
	uint16_t Message(const std::string &s);
	void Command(const std::string &line);
	void Write(PhysPt from,unsigned int size);
	void Read(PhysPt to,unsigned int size);
	const char *Status(void) const { return st.held ? "Hold" : (st.running ? "Busy" : "Idle"); }
	bool Add(const Change &c);
	void Run(Change &c,unsigned int ms);
};

PASDriver *driver = NULL;

Bitu PASDriver_Strategy(void)	{ if (driver) driver->Strategy(); return CBRET_NONE; }
Bitu PASDriver_Interrupt(void)	{ if (driver) driver->Interrupt(); return CBRET_NONE; }
template <unsigned int n> Bitu PASDriver_Function(void) { if (driver) driver->Function(n); return CBRET_NONE; }
bool PASDriver_Multiplex(void)	{ return driver != NULL && driver->Multiplex(); }
void PASDriver_Tick(void)	{ if (driver) driver->Tick(); }

const CallBack_Handler function_handler[FUNCTIONS] = {
	PASDriver_Function<0>, PASDriver_Function<1>, PASDriver_Function<2>, PASDriver_Function<3>, PASDriver_Function<4>,
	PASDriver_Function<5>, PASDriver_Function<6>, PASDriver_Function<7>, PASDriver_Function<8>, PASDriver_Function<9>,
	PASDriver_Function<10>, PASDriver_Function<11>, PASDriver_Function<12>, PASDriver_Function<13>
};

PASDriver::PASDriver(const PASCard &c) : card(c) {
	memset(&st,0,sizeof(st));

	cb_strategy.Allocate(PASDriver_Strategy,"MVPROAS strategy");
	cb_interrupt.Allocate(PASDriver_Interrupt,"MVPROAS interrupt");
	for (unsigned int i=0;i < FUNCTIONS;i++) cb_function[i].Allocate(function_handler[i],"Pro AudioSpectrum driver function");

	seg = DOS_GetMemory(DRIVER_SIZE / 16u,"Pro AudioSpectrum driver");
	for (unsigned int i=0;i < DRIVER_SIZE;i++) phys_writeb(Mem(i),0);

	const auto routine = [this](unsigned int ofs,unsigned int cb) {
		ofs += (unsigned int)CALLBACK_WriteInstr(Mem(ofs),cb);	/* 4 bytes, or 5 with the INT3 that the KVM core needs */
		phys_writeb(Mem(ofs),0xCB);				/* RETF */
	};
	routine(OFS_STRATEGY,cb_strategy.Get_callback());
	routine(OFS_INTERRUPT,cb_interrupt.Get_callback());
	for (unsigned int i=0;i < FUNCTIONS;i++) {
		routine(OFS_FUNCTIONS + i * 8u,cb_function[i].Get_callback());
		phys_writed(Mem(OFS_TABLE + i * 4u),RealMake(seg,(uint16_t)(OFS_FUNCTIONS + i * 8u)));
	}
	/* where programs keep their settings: MVSOUND.SYS gives the directory that it was loaded from */
	phys_writeb(Mem(OFS_PATH),'C'); phys_writeb(Mem(OFS_PATH + 1u),':');

	/* The device is the first one after NUL, as if CONFIG.SYS had loaded it. A driver that is loaded later comes before
	 * it, and programs find that one. */
	phys_writed(Mem(OFS_HEADER),dos_infoblock.GetDeviceChain());
	phys_writew(Mem(OFS_HEADER + 4u),DeviceAttributeFlags::CharacterDevice);
	phys_writew(Mem(OFS_HEADER + 6u),OFS_STRATEGY);
	phys_writew(Mem(OFS_HEADER + 8u),OFS_INTERRUPT);
	for (unsigned int i=0;i < 8;i++) phys_writeb(Mem(OFS_HEADER + 10u + i),(uint8_t)"MVPROAS "[i]);
	dos_infoblock.SetDeviceChainStart(RealMake(seg,OFS_HEADER));

	Reset();
	DOS_AddMultiplexHandler(PASDriver_Multiplex);
	TIMER_AddTickHandler(PASDriver_Tick);
	LOG_MSG("Pro AudioSpectrum: DOS driver installed, IRQ %d, DMA %d",card.irq,card.dma);
}

PASDriver::~PASDriver() {
	TIMER_DelTickHandler(PASDriver_Tick);
	DOS_DelMultiplexHandler(PASDriver_Multiplex);
}

/* ---- the card */

unsigned int PASDriver::VolumeMax(unsigned int device) const {
	switch (device) {
		case VOL_LOUDNESS: case VOL_ENHANCED: return 1;
		case VOL_BASS: case VOL_TREBLE: return 12;
		case VOL_LEFT: case VOL_RIGHT: return card.type == PAS_16 ? 63 : 40;
		default: return 6;
	}
}

/* rounded up, except 0. MVSOUND.SYS does it like this. */
unsigned int PASDriver::ToPercent(unsigned int v,unsigned int max) {
	const unsigned int r = v * 100u / max;
	return r > 0 && r < 100 ? r + 1 : r;
}

/* The part v / max of the full amplitude, for a control with this number of steps of so many dB: how many of them to go up from
 * the lowest one */
unsigned int PASDriver::Steps(unsigned int v,unsigned int max,double db,unsigned int steps) {
	if (v == 0) return 0;
	const double down = -20.0 * log10((double)v / max) / db + 0.5;
	return down >= steps ? 0 : steps - (unsigned int)down;
}

/* A source is on one of the mixers. The other one keeps the level that it had there, for programs that ask. */
void PASDriver::SetSource(unsigned int channel,unsigned int mixer,unsigned int level) {
	channel &= 15;
	level = (std::min)(level,MixerMax());
	st.mixer[channel] = (uint8_t)mixer;
	st.level[mixer ? 1 : 0][channel] = (uint8_t)level;

	if (card.type == PAS_16) {
		PAS_WritePort(0x78B,(uint8_t)(0x80u | mv508_source[channel]));
		PAS_WritePort(0x78B,(uint8_t)((mixer ? 0x20u : 0x00u) | Steps(level,MixerMax(),2.0,31)));
	}
	else if (channel != 0 && channel != 15) {	/* there is no input for the Sound Blaster */
		/* the inverse of what pas.cpp does for a step */
		unsigned int step = 0;
		if (level != 0) step = (std::max)(1u,(unsigned int)(20.0 * log10(1.0 + (double)level / MixerMax() * 2.981) + 0.5));
		PAS_SetSerialSource(channel,(uint8_t)(lmc835_code[(std::min)(step,12u)] | (mixer ? 0x40u : 0x00u)));
	}
}

void PASDriver::SetVolume(unsigned int device,unsigned int v) {
	if (device > VOL_RIGHT) return;
	st.volume[device] = (uint8_t)(v = (std::min)(v,VolumeMax(device)));
	if (device >= VOL_LEFT && st.volume[VOL_MUTED]) v = 0;

	const unsigned int switches = st.volume[VOL_LOUDNESS] | (st.volume[VOL_ENHANCED] << 1u);
	if (card.type == PAS_16) {
		/* loudness is bit 2, enhanced stereo bits 1-0 */
		if (device <= VOL_ENHANCED) v = ((switches & 1u) << 2u) | (switches & 2u);
		else if (device >= VOL_LEFT) v = Steps(v,VolumeMax(device),1.0,63);
		PAS_WritePort(0x78B,(uint8_t)(0x80u | mv508_volume[device]));
		PAS_WritePort(0x78B,(uint8_t)v);
	}
	else if (device <= VOL_ENHANCED) PAS_SetSerialVolume(1,(uint8_t)switches);
	else if (device <= VOL_TREBLE) PAS_SetSerialVolume(device,(uint8_t)v);
	else PAS_SetSerialVolume(device,(uint8_t)(40u - Steps(v,VolumeMax(device),2.0,40)));	/* an attenuation */
}

/* The mute key turns the volume off, but the level that programs read stays */
void PASDriver::MuteKey(bool on) {
	st.volume[VOL_MUTED] = on ? 1 : 0;
	SetVolume(VOL_LEFT,st.volume[VOL_LEFT]);
	SetVolume(VOL_RIGHT,st.volume[VOL_RIGHT]);
}

/* INT 9 may have put a key into the buffer of the BIOS: one of the three? Then take it out. */
void PASDriver::Key(uint8_t scancode) {
	const uint16_t tail = mem_readw(BIOS_KEYBOARD_BUFFER_TAIL);
	if (tail == mem_readw(BIOS_KEYBOARD_BUFFER_HEAD)) return;

	uint16_t start = mem_readw(BIOS_KEYBOARD_BUFFER_START),end = mem_readw(BIOS_KEYBOARD_BUFFER_END);
	if (machine == MCH_PCJR || machine == MCH_CGA || machine == MCH_OLIVETTI || machine == MCH_3270PC) { start = 0x1E; end = 0x3E; }
	const uint16_t last = (uint16_t)(tail <= start ? end - 2u : tail - 2u);
	const uint16_t code = (uint16_t)((real_readw(0x40,last) & 0xFF00u) | (mem_readb(BIOS_KEYBOARD_FLAGS1) & 0x0Fu));

	if ((code >> 8) != scancode) return;	/* an older one that nobody has read */
	if (code == st.hotkey[2]) {
		if (st.filter == 0) SetFilter(st.unmuted_filter);	/* it was SET MUTE ON */
		else MuteKey(!st.volume[VOL_MUTED]);
	}
	else if (code == st.hotkey[0] || code == st.hotkey[1]) {
		for (unsigned int d=VOL_LEFT;d <= VOL_RIGHT;d++) {
			const unsigned int v = st.volume[d];
			SetVolume(d,code == st.hotkey[1] ? v + 1u : (v != 0 ? v - 1u : 0));
		}
	}
	else return;
	mem_writew(BIOS_KEYBOARD_BUFFER_TAIL,last);
}

/* Bits 7 and 6 start the timers of the card, programs set them */
void PASDriver::SetFilter(unsigned int n) {
	if (n != 0 && st.volume[VOL_MUTED]) MuteKey(false);
	st.filter = (uint8_t)n;
	if (n != 0) st.unmuted_filter = st.filter;
	const uint8_t v = (uint8_t)((Reg(ST_FILTER) & 0xC0u) | filter_code[n]);
	SetReg(ST_FILTER,v);
	PAS_WritePort(0xB8A,v);
}

void PASDriver::SetCross(unsigned int bits) {
	const uint8_t v = (uint8_t)((Reg(ST_CROSS) & 0xF0u) | (bits & 0x0Fu));
	SetReg(ST_CROSS,v);
	PAS_WritePort(0xF8A,v);
}

void PASDriver::SetRealSound(bool on) {
	const uint8_t v = (uint8_t)((Reg(ST_MIXER) & ~0x40u) | (on ? 0x40u : 0x00u));
	SetReg(ST_MIXER,v);
	PAS_WritePort(0xB88,v);
}

/* The original card has two FM chips, and bit 7 has both play the same. The others have an OPL3, which plays in mono without
 * its new functions. */
void PASDriver::SetFMSplit(bool mono) {
	const uint8_t v = (uint8_t)((Reg(ST_MIXER) & ~0x80u) | (mono ? 0x80u : 0x00u));
	SetReg(ST_MIXER,v);
	if (card.type == PAS_ORIGINAL) PAS_WritePort(0xB88,v);
	else {
		IO_WriteB_Checked(card.base + 2u,0x05);		/* no I/O permission check */
		IO_WriteB_Checked(card.base + 3u,mono ? 0x00 : 0x01);
	}
}

/* AL = percent, AH = FFh if the source is on this mixer */
uint16_t PASDriver::GetMixer(unsigned int mixer,unsigned int channel) const {
	channel &= 15;
	return (uint16_t)(ToPercent(st.level[mixer ? 1 : 0][channel],MixerMax()) | (st.mixer[channel] == mixer ? 0xFF00u : 0));
}

uint16_t PASDriver::GetVolume(unsigned int device) const {
	return device > VOL_RIGHT ? 0 : (uint16_t)ToPercent(st.volume[device],VolumeMax(device));
}

/* When the driver starts, and the command RESET. The connections are those of MVSOUND.SYS: FM, CD, line input and microphone go
 * through the input mixer, so that they can be recorded, and with it to the output. */
void PASDriver::Reset(void) {
	st.changes = st.held = st.running = 0;
	st.hotkey[0] = 0x200C;		/* Ctrl+Alt+D, U, M */
	st.hotkey[1] = 0x160C;
	st.hotkey[2] = 0x320C;

	/* B88h: on the PAS 16 the chips are not held in reset. On the original card both FM chips play the same, for programs
	 * that know only one. */
	SetReg(ST_MIXER,card.type == PAS_ORIGINAL ? 0x80 : 0x17);
	SetRealSound(false);
	SetCross(0x09);			/* left to left, right to right */
	SetFilter(6);

	for (unsigned int c=0;c < SOURCES;c++) {
		const unsigned int side = c > SRC_RIGHT && c != 15 ? c - SRC_RIGHT : c;	/* the left one of the pair */
		const bool input = side == SRC_FM || side == SRC_EXT || side == SRC_INT || side == SRC_MIC;
		const unsigned int level = side == SRC_MIC ? 0 : MixerMax();
		SetSource(c,input ? MIX_OUTPUT : MIX_INPUT,level);
		SetSource(c,input ? MIX_INPUT : MIX_OUTPUT,level);
	}
	SetVolume(VOL_LOUDNESS,0); SetVolume(VOL_ENHANCED,0);
	SetVolume(VOL_BASS,6); SetVolume(VOL_TREBLE,6);
	SetVolume(VOL_LEFT,VolumeMax(VOL_LEFT)); SetVolume(VOL_RIGHT,VolumeMax(VOL_RIGHT));
}

/* ---- the functions of the table */

void PASDriver::Function(unsigned int n) {
	/* programs change the table too */
	switch (n) {
		case FN_SETMIXER:
			SetSource(reg_dx,reg_cl == MIX_INPUT ? MIX_INPUT : MIX_OUTPUT,FromPercent(reg_bl,MixerMax()));
			break;
		case FN_SETVOLUME: {
			const unsigned int device = reg_cl & 7u;
			SetVolume(device,device <= VOL_ENHANCED ? (reg_bx != 0) : FromPercent(reg_bl,VolumeMax(device)));
			break;
		}
		case FN_SETFILTER:
			SetFilter(FromPercent(reg_bl,6));
			break;
		case FN_SETCROSS: case FN_SETCROSS2:
			SetCross(reg_bx);
			break;
		case FN_GETMIXER:
			reg_bx = GetMixer(reg_cl == MIX_INPUT ? MIX_INPUT : MIX_OUTPUT,reg_dx);
			break;
		case FN_GETVOLUME:
			reg_bx = GetVolume(reg_cl & 7u);
			break;
		case FN_GETFILTER: {
			const uint8_t v = Reg(ST_FILTER);	/* a program can have changed it. With other bits set it is 100%. */
			unsigned int i = 6;
			if (!(v & 0x20)) i = 0;
			else for (unsigned int k=1;k < 6;k++) if ((v & 0x3F) == filter_code[k]) i = k;
			reg_bx = filter_percent[i];
			break;
		}
		case FN_GETCROSS: case FN_GETCROSS2:
			reg_bx = Reg(ST_CROSS) & 0x0F;
			break;
		case FN_REALSOUND:
			if (reg_cx != 0) SetRealSound(reg_bx != 0);
			else reg_bx = (Reg(ST_MIXER) & 0x40) ? 100 : 0;
			break;
		case FN_FMSPLIT:
			if (reg_cx != 0) SetFMSplit(reg_bx != 0);
			else reg_bx = (Reg(ST_MIXER) & 0x80) ? 100 : 0;
			break;
		default:
			break;
	}
}

/* ---- INT 2Fh */

bool PASDriver::Multiplex(void) {
	if (reg_ah != 0xBC) return false;

	switch (reg_al) {
		case 0x00: {
			if (reg_bx != 0x3F3F) return false;
			/* MVSOUND.SYS asks this before it installs itself, and stops if there is a driver. It is what the user wants
			 * to have then. The caller is on the stack, and a driver has its name at the start of its segment. */
			const uint16_t caller = real_readw(SegValue(ss),(uint16_t)(reg_sp + 2u));
			bool own = caller != seg;
			for (unsigned int i=0;i < 8 && own;i++) own = real_readb(caller,(uint16_t)(10u + i)) == (uint8_t)"MVPROAS "[i];
			if (own) {
				LOG_MSG("Pro AudioSpectrum: another DOS driver takes the place of the built-in one");
				return false;
			}
			reg_bx = 0x6D00; reg_cx = 0x0076; reg_dx = 0x2020;
			return true;
		}
		case 0x01:	/* version: the kind of the card, and that of MVSOUND.SYS */
			reg_bx = (uint16_t)(0x3030u + card.type);
			reg_cx = 0x3234;
			reg_dx = card.type == PAS_ORIGINAL ? 0 : 1;
			break;
		case 0x02:
			reg_dx = seg; reg_bx = OFS_STATE; reg_cx = ST_SIZE;
			break;
		case 0x03:
			reg_dx = seg; reg_bx = OFS_TABLE; reg_cx = FUNCTIONS;
			break;
		case 0x04:
			reg_bx = card.dma == 4 ? 0 : (uint16_t)card.dma;
			reg_cx = card.irq < 0 ? 0 : (uint16_t)card.irq;
			reg_dx = 0x65;
			break;
		case 0x05:
			Block(PhysMake(reg_dx,reg_bx));
			break;
		case 0x06:	/* the message that a read of the device would give */
			reg_dx = seg; reg_bx = Message(Status());
			break;
		case 0x07:	/* save the registers. A program can have changed them without the table. */
			if (card.type != PAS_ORIGINAL) {
				SetReg(ST_CROSS,PAS_ReadPort(0xF8A));
				SetReg(ST_FILTER,PAS_ReadPort(0xB8A));
			}
			if (card.type == PAS_16) SetReg(ST_MIXER,PAS_ReadPort(0xB88));
			reg_bl = Reg(ST_MIXER); reg_bh = Reg(ST_CROSS); reg_ch = Reg(ST_FILTER);
			break;
		case 0x08:	/* and restore them */
			SetReg(ST_CROSS,reg_bh); PAS_WritePort(0xF8A,reg_bh);
			SetReg(ST_MIXER,reg_bl); PAS_WritePort(0xB88,reg_bl);
			SetReg(ST_FILTER,reg_ch); PAS_WritePort(0xB8A,reg_ch);
			break;
		case 0x0A:	/* volume keys */
			if (reg_bx < 3) {
				const uint16_t old = st.hotkey[reg_bx];
				if (reg_cl != 0xFF) st.hotkey[reg_bx] = (uint16_t)(reg_cx & 0xFF0Fu);
				reg_cx = old;
			}
			break;
		case 0x0B:
			reg_dx = seg; reg_bx = OFS_PATH;
			break;
		case 0x0C:	/* what the card has, and its address XOR 388h */
			reg_bx = card.type == PAS_ORIGINAL ? 0x0008 :	/* SCSI */
				(card.type == PAS_PLUS ? 0x0690 : 0x06D1); /* MV101, OPL3, Sound Blaster, SCSI; 16 bit, MV508 */
			reg_cx = 0;
			reg_dx = (uint16_t)(card.base ^ 0x388u);
			break;
		case 0x0F: {	/* the functions, BX = number, CX = value, DL = channel, DH = mixer */
			const uint16_t value = reg_cx,what = reg_dx;
			switch (reg_bx & 15) {
				case 1:
					SetSource(what,(what & 0xFF00) ? MIX_INPUT : MIX_OUTPUT,FromPercent(value & 0xFF,MixerMax()));
					break;
				case 2: {
					const unsigned int device = what & 7u;
					SetVolume(device,device <= VOL_ENHANCED ? (value & 0xFF) != 0 : FromPercent(value & 0xFF,VolumeMax(device)));
					break;
				}
				case 3: reg_bx = GetMixer((what & 0xFF00) ? MIX_INPUT : MIX_OUTPUT,what); break;
				case 4: reg_bx = GetVolume(what & 7u); break;
				case 7: reg_cl = Reg(ST_CROSS); break;
				case 8: SetReg(ST_CROSS,reg_cl); PAS_WritePort(0xF8A,reg_cl); break;
				default: return true;
			}
			break;
		}
		case 0x10:	/* IRQ and DMA channel of the Sound Blaster, IRQ of the MPU-401 */
			reg_bx = card.type == PAS_ORIGINAL ? 1 : (uint16_t)card.sb_dma;
			reg_cx = card.type == PAS_ORIGINAL ? 5 : (uint16_t)card.sb_irq;
			reg_dx = 2;
			break;
		default:
			return true;		/* AX is not "MV" */
	}
	reg_ax = MV;
	return true;
}

/* ---- device MVPROAS */

void PASDriver::Interrupt(void) {
	const PhysPt req = Real2Phys(st.device_request);
	uint16_t status = 0x0100;	/* done */

	if (st.device_request == 0) return;
	switch (mem_readb(req + 2u)) {
		case 4:
			Read(Real2Phys(mem_readd(req + 14u)),mem_readw(req + 18u));
			break;
		case 5: {			/* look at the next character */
			const std::string next = st.line_feed ? "\n" : (st.reading ? st.reply + st.reply_pos : Status());
			mem_writeb(req + 13u,next.empty() ? 13 : (uint8_t)next[0]);
			break;
		}
		case 8: case 9:
			Write(Real2Phys(mem_readd(req + 14u)),mem_readw(req + 18u));
			break;
		case 7:
			st.reading = st.line_feed = 0;
			break;
		case 6: case 10: case 11: case 13: case 14:	/* status, open, close */
			break;
		default:
			status = 0x8103;	/* unknown command */
			break;
	}
	mem_writew(req + 3u,status);
}

/* One read gives a message up to the carriage return, the next one the line feed. The size stays the one that was asked for,
 * as MVSOUND.SYS does it: programs look for the end of the line. Programs read the answer in one piece or single characters. */
void PASDriver::Read(PhysPt to,unsigned int size) {
	if (size == 0) return;
	if (st.line_feed) {
		st.line_feed = 0;
		mem_writeb(to,'\n');
		return;
	}
	if (!st.reading) {
		if (st.reply[0] == 0) strcpy(st.reply,Status());
		st.reading = 1;
		st.reply_pos = 0;
	}
	while (size-- != 0) {
		const char c = st.reply[st.reply_pos];
		if (c == 0) {
			mem_writeb(to,'\r');
			st.reading = 0;
			st.reply[0] = 0;
			st.line_feed = 1;
			return;
		}
		mem_writeb(to++,(uint8_t)c);
		st.reply_pos++;
	}
}

/* A command ends with the line or with a period */
void PASDriver::Write(PhysPt from,unsigned int size) {
	while (size-- != 0) {
		const char c = (char)mem_readb(from++);
		if (c != '.' && c != '\r' && c != '\n' && c != 0) {
			if (st.command_size < sizeof(st.command)) st.command[st.command_size++] = c;
			continue;
		}
		const std::string line(st.command,st.command_size);
		st.command_size = 0;
		if (line.find_first_not_of(" \t") != std::string::npos) Command(line);
	}
}

/* ---- commands */

/* the answers to GET */
std::string PASDriver::MixerText(unsigned int mixer_left,unsigned int mixer_right,unsigned int left,unsigned int right) const {
	const uint16_t l = GetMixer(mixer_left,left),r = GetMixer(mixer_right,right);
	return std::to_string(l & 0xFF) + "\t" + ((l >> 8) ? "+" : "-") + "\t" + std::to_string(r & 0xFF) + "\t" + ((r >> 8) ? "+" : "-");
}

std::string PASDriver::CrossText(void) const {		/* always all four */
	std::string s;
	for (unsigned int i=0;i < 4;i++) s += std::string(i ? "\t" : "") + ((Reg(ST_CROSS) & (1u << i)) ? "+" : "-");
	return s;
}

/* what the next read of the device gives. The line feed of the last message still comes first, a message that nobody read is
 * gone. */
void PASDriver::SetReply(const std::string &s) {
	st.reading = 0;
	st.reply_pos = 0;
	strncpy(st.reply,s.c_str(),sizeof(st.reply) - 1);
}

/* a message in the memory of the driver, returns its offset */
uint16_t PASDriver::Message(const std::string &s) {
	unsigned int i = 0;
	for (;i < s.size() && OFS_MESSAGE + i < DRIVER_SIZE - 1u;i++) phys_writeb(Mem(OFS_MESSAGE + i),(uint8_t)s[i]);
	phys_writeb(Mem(OFS_MESSAGE + i),0);
	return OFS_MESSAGE;
}

/* INT 2Fh AX=BC05h. GET gives the answer as text, and in the words for the channels. A source has its level in the units of the
 * chip there, and the flag says whether it is on this mixer. For a switch it is in the flag of the left channel. */
void PASDriver::Block(PhysPt b) {
	const auto word = [b](unsigned int n) { return mem_readw(b + n * 2u); };
	const auto put = [b](unsigned int n,unsigned int v) { mem_writew(b + n * 2u,(uint16_t)v); };
	const unsigned int command = word(BC_COMMAND),device = word(BC_DEVICE);
	unsigned int select = word(BC_SELECT),left = word(BC_LEFT) & 15u,right = word(BC_RIGHT) & 15u;
	const bool on_left = word(BC_LEFTFLAG) != 0,on_right = word(BC_RIGHTFLAG) != 0;
	const uint16_t to = word(BC_TO);
	bool ok = true;
	std::string answer;

	/* the setting for a control with this many steps */
	Change c = Change();
	const auto setting = [&](unsigned int max) {
		const auto level = [max](unsigned int type,unsigned int v) { return type == 2 ? FromPercent(v,max) : (std::min)(v,max); };
		c.from = word(BC_FROMFLAG) != 0 ? (int16_t)level(word(BC_FROMTYPE),word(BC_FROM)) : (int16_t)-1;
		c.to = (uint8_t)level(word(BC_TOTYPE),to);
		c.relative = word(BC_TOFLAG) == 0xFFFE ? 1 : (word(BC_TOFLAG) == 0xFFFD ? 2 : 0);
		c.time = word(BC_SECONDSFLAG) != 0 ? word(BC_SECONDS) * 1000u : 0u;
	};

	if (command == 0) Reset();
	else if (command == 3) st.held = 1;
	else if (command == 4) {
		st.held = 0;
		st.running = st.changes != 0;
	}
	else if (command == 1) {
		switch (device) {
			case 0: {
				const unsigned int now = Reg(ST_CROSS) & 0x0Fu;
				SetCross(to != 0 ? (now | select) : (now & ~select));
				break;
			}
			case 1:
				if (word(BC_TOTYPE) == 2) SetFilter(FromPercent(to,6));
				else if (to <= 6) SetFilter(to);
				else ok = false;
				break;
			case 2:
				setting(MixerMax());
				for (const unsigned int channel : { on_left ? left : 255u,on_right ? right : 255u }) {
					if (channel == 255) continue;
					c.mixer = select == 0xFF ? st.mixer[channel] : (uint8_t)(select == MIX_INPUT ? MIX_INPUT : MIX_OUTPUT);
					c.channel = (uint8_t)channel;
					ok = Add(c) && ok;
				}
				break;
			case 3:
				SetRealSound(to != 0);
				break;
			case 4:
				if (select > VOL_RIGHT) { ok = false; break; }
				if (select <= VOL_ENHANCED) { SetVolume(select,to != 0 ? 1 : 0); break; }
				setting(VolumeMax(select));
				c.volume = 1;
				/* for the left volume the flags select the channels */
				for (unsigned int d=select;d <= (select == VOL_LEFT ? (unsigned int)VOL_RIGHT : select);d++) {
					if (select == VOL_LEFT && !(d == VOL_LEFT ? on_left : on_right)) continue;
					c.channel = (uint8_t)d;
					ok = Add(c) && ok;
				}
				break;
			default:
				ok = false;
				break;
		}
	}
	else if (command == 2) {
		switch (device) {
			case 0:
				put(BC_LEFTFLAG,Reg(ST_CROSS) & 0x0Fu);
				answer = CrossText();
				break;
			case 1:
				put(BC_LEFTFLAG,Muted() ? 0xFF : 0);
				answer = Muted() ? "+" : "-";
				break;
			case 2:
				if (select == 0xFF) select = st.mixer[on_left ? left : right];
				select = select == MIX_INPUT ? MIX_INPUT : MIX_OUTPUT;
				put(BC_LEFTFLAG,st.mixer[left] == select ? 0xFF : 0);
				put(BC_LEFT,st.level[select ? 1 : 0][left]);
				put(BC_RIGHTFLAG,st.mixer[right] == select ? 0xFF : 0);
				put(BC_RIGHT,st.level[select ? 1 : 0][right]);
				answer = MixerText(select,select,left,right);
				break;
			case 3: {
				const bool on = (Reg(ST_MIXER) & 0x40) != 0;
				put(BC_LEFTFLAG,on ? 0xFF : 0);
				answer = on ? "+" : "-";
				break;
			}
			case 4:
				if (select > VOL_RIGHT) { ok = false; break; }
				if (select == VOL_LEFT && on_right && !on_left) select = VOL_RIGHT;
				put(BC_LEFTFLAG,0xFF);
				put(BC_LEFT,st.volume[select]);
				answer = select <= VOL_ENHANCED ? std::string(st.volume[select] ? "+" : "-") : std::to_string((int)GetVolume(select));
				break;
			default:
				ok = false;
				break;
		}
	}
	else ok = false;

	if (!answer.empty()) SetReply(answer);
	put(BC_ERROR,ok ? 0 : 1);
	put(BC_MESSAGE,Message(!ok ? MSG_ERROR : (answer.empty() ? Status() : answer)));
	put(BC_MESSAGE + 1,seg);
}

/* The language of chapter 21 of the Toolkit Reference. THE, FOR, OF and punctuation may be anywhere. MVSOUND.SYS compares only the
 * first letters, this takes every beginning of a word with at least the letters that MVSOUND.SYS needs. */
class Parser {
public:
	Parser(PASDriver &driver,const std::string &line);
	bool Run(std::string &reply);

private:
	PASDriver		&d;
	std::vector<Token>	t;
	size_t			pos = 0;

	bool End(void) const { return pos >= t.size(); }
	bool Is(const char *word,size_t least);		/* takes the word */
	bool OnOff(bool &on);				/* [TO] ON | OFF */
	bool Number(int &v);
	bool Term(int &v,unsigned int max);
	bool Setting(Change &c,unsigned int max);
	bool Side(bool &left,bool &right);
	bool Mixer(std::string &reply,bool get);
	bool Volume(std::string &reply,bool get);
	bool Cross(std::string &reply,bool get);
	bool Mute(std::string &reply,bool get);
	bool RealSound(std::string &reply,bool get);
};

Parser::Parser(PASDriver &driver,const std::string &line) : d(driver) {
	for (size_t i=0;i < line.size();) {
		Token k;
		const unsigned char c = (unsigned char)line[i];
		if (isdigit(c)) {
			k.number = 0;
			while (i < line.size() && isdigit((unsigned char)line[i])) k.number = (std::min)(k.number * 10 + (line[i++] - '0'),30000);
		}
		else if (isalpha(c)) {
			while (i < line.size() && isalpha((unsigned char)line[i])) k.word += (char)toupper((unsigned char)line[i++]);
			if (k.word == "THE" || k.word == "FOR" || k.word == "OF" || k.word == "AN" || k.word == "A") continue;
		}
		else {
			i++;
			if (c <= ' ' || c == ',') continue;
			k.word = (char)c;
		}
		t.push_back(k);
	}
}

bool Parser::Is(const char *word,size_t least) {
	if (End()) return false;
	const std::string &w = t[pos].word;
	if (w.size() < least || std::string(word).compare(0,w.size(),w) != 0) return false;
	pos++;
	return true;
}

bool Parser::OnOff(bool &on) {
	Is("TO",2);
	if (Is("ON",2)) { on = true; return End(); }
	if (Is("OFF",2)) { on = false; return End(); }
	return false;
}

/* The operators are calculated from left to right */
bool Parser::Number(int &v) {
	if (End() || t[pos].number < 0) return false;
	v = t[pos++].number;
	while (!End() && t[pos].word.size() == 1 && strchr("+-*/",t[pos].word[0]) != NULL) {
		const char op = t[pos].word[0];
		if (++pos >= t.size() || t[pos].number < 0) return false;
		const int n = t[pos++].number;
		if (op == '+') v += n;
		else if (op == '-') v -= n;
		else if (op == '*') v *= n;
		else if (n != 0) v /= n;
		else return false;
		v = (std::max)(0,(std::min)(v,30000));
	}
	return true;
}

/* A number is in the units of the chip, with % or PERCENT behind it is part of the whole */
bool Parser::Term(int &v,unsigned int max) {
	if (!Number(v)) return false;
	if (Is("%",1) || Is("PERCENT",2)) v = (int)PASDriver::FromPercent((unsigned int)v,max);
	else v = (std::min)(v,(int)max);
	return true;
}

/* [FROM term] TO|UP|DOWN term [IN number SECONDS], in any order */
bool Parser::Setting(Change &c,unsigned int max) {
	bool to = false;
	int v;

	c.from = -1; c.relative = 0; c.time = 0;
	while (!End()) {
		if (Is("FROM",2)) {
			if (!Term(v,max)) return false;
			c.from = (int16_t)v;
		}
		else if (Is("IN",2)) {
			if (!Number(v) || !Is("SECONDS",2)) return false;
			c.time = (uint32_t)v * 1000u;
		}
		else {
			if (Is("TO",2)) c.relative = 0;
			else if (Is("UP",2)) c.relative = 1;
			else if (Is("DOWN",2)) c.relative = 2;
			else return false;
			if (to || !Term(v,max)) return false;
			c.to = (uint8_t)v;
			to = true;
		}
	}
	return to;
}

bool Parser::Side(bool &left,bool &right) {
	left = right = true;
	if (Is("LEFT",2)) right = false;
	else if (Is("RIGHT",2)) left = false;
	return true;
}

/* [INPUT | OUTPUT] MIXER [LEFT | RIGHT] source setting */
bool Parser::Mixer(std::string &reply,bool get) {
	static const struct { const char *word; size_t least; uint8_t left; } sources[] = {
		{ "FM",2,SRC_FM }, { "SYNTH",2,SRC_FM }, { "INPUT",3,SRC_IMIXER }, { "MIXER",3,SRC_IMIXER }, { "EXTERNAL",2,SRC_EXT },
		{ "INTERNAL",3,SRC_INT }, { "CD",2,SRC_INT }, { "MICROPHONE",3,SRC_MIC }, { "PCM",2,SRC_PCM }, { "SPEAKER",2,SRC_SPEAKER },
		{ "SB",2,SRC_SB }
	};
	bool left,right;
	int mixer = -1;
	unsigned int channel = SOURCES;

	if (Is("INPUT",2)) mixer = MIX_INPUT;
	else if (Is("OUTPUT",2)) mixer = MIX_OUTPUT;
	if (!Is("MIXER",2)) return false;
	Side(left,right);
	for (const auto &s : sources) {
		if (Is(s.word,s.least)) { channel = s.left; break; }
	}
	if (channel == SOURCES) return false;
	const unsigned int other = channel == SRC_SB ? 15u : channel + SRC_RIGHT;

	/* without INPUT or OUTPUT it is the one that the source is on */
	const uint8_t ml = mixer < 0 ? d.st.mixer[channel] : (uint8_t)mixer,mr = mixer < 0 ? d.st.mixer[other] : (uint8_t)mixer;

	if (get) {
		reply = d.MixerText(ml,mr,channel,other);
		return End();
	}
	Change c = Change();
	if (!Setting(c,d.MixerMax())) return false;
	c.mixer = ml; c.channel = (uint8_t)channel;
	if (left && !d.Add(c)) return false;
	c.mixer = mr; c.channel = (uint8_t)other;
	return !right || d.Add(c);
}

/* VOLUME [LEFT | RIGHT] [LEVEL | BASS | TREBLE] setting, VOLUME LOUDNESS | ENHANCED [BASS | TREBLE] [TO] ON | OFF */
bool Parser::Volume(std::string &reply,bool get) {
	bool left,right,on;
	unsigned int device = VOL_LEFT;

	Side(left,right);
	if (Is("LOUDNESS",2)) device = VOL_LOUDNESS;
	else if (Is("ENHANCED",2)) {		/* bass and treble are one switch each in the manual, but the chip has these two */
		device = VOL_ENHANCED;
		if (Is("BASS",2)) device = VOL_LOUDNESS;
		else Is("TREBLE",2);
	}
	else if (Is("BASS",2)) device = VOL_BASS;
	else if (Is("TREBLE",2)) device = VOL_TREBLE;
	else Is("LEVEL",2);

	if (device <= VOL_ENHANCED) {
		if (get) {
			reply = d.st.volume[device] ? "+" : "-";
			return End();
		}
		if (!OnOff(on)) return false;
		d.SetVolume(device,on ? 1 : 0);
		return true;
	}
	if (get) {
		reply = std::to_string((int)d.GetVolume(device == VOL_LEFT && !left ? (unsigned int)VOL_RIGHT : device));
		return End();
	}
	Change c = Change();
	if (!Setting(c,d.VolumeMax(device))) return false;
	c.volume = 1;
	c.channel = (uint8_t)device;
	if (device != VOL_LEFT) return d.Add(c);
	if (left && !d.Add(c)) return false;
	c.channel = VOL_RIGHT;
	return !right || d.Add(c);
}

/* CROSS [CHANNEL] [LEFT | RIGHT TO LEFT | RIGHT] [TO] ON | OFF */
bool Parser::Cross(std::string &reply,bool get) {
	unsigned int bits = 0x0F;		/* 1 right to right, 2 left to right, 4 right to left, 8 left to left */
	bool on,from_left,from_right,to_left,to_right;

	Is("CHANNEL",2);
	Side(from_left,from_right);
	if (from_left != from_right) {
		Is("TO",2);
		Side(to_left,to_right);
		if (to_left == to_right) return false;
		bits = from_left ? (to_left ? 8u : 2u) : (to_left ? 4u : 1u);
	}
	const unsigned int now = d.Reg(ST_CROSS) & 0x0Fu;
	if (get) {
		reply = d.CrossText();
		return End();
	}
	if (!OnOff(on)) return false;
	d.SetCross(on ? (now | bits) : (now & ~bits));
	return true;
}

bool Parser::Mute(std::string &reply,bool get) {
	bool on;

	if (get) {
		reply = d.Muted() ? "+" : "-";
		return End();
	}
	if (!OnOff(on)) return false;
	d.SetFilter(on ? 0 : d.st.unmuted_filter);
	return true;
}

bool Parser::RealSound(std::string &reply,bool get) {
	bool on;

	Is("SOUND",2);
	if (get) {
		reply = (d.Reg(ST_MIXER) & 0x40) ? "+" : "-";
		return End();
	}
	if (!OnOff(on)) return false;
	d.SetRealSound(on);
	return true;
}

bool Parser::Run(std::string &reply) {
	if (Is("RESET",3)) {
		if (!End()) return false;
		d.Reset();
		return true;
	}
	if (Is("HOLD",2)) {
		d.st.held = 1;
		return End();
	}
	if (Is("RELEASE",3)) {
		d.st.held = 0;
		d.st.running = d.st.changes != 0;
		return End();
	}

	const bool get = Is("GET",2);
	if (!get && !Is("SET",2) && !Is("TURN",2) && !Is("FADE",2)) return false;
	if (Is("VOLUME",2)) return Volume(reply,get);
	if (Is("CROSS",2)) return Cross(reply,get);
	if (Is("REALSOUND",2)) return RealSound(reply,get);
	if (Is("MUTE",2)) return Mute(reply,get);
	if (Is("FILTER",2)) return Is("MUTE",2) && Mute(reply,get);
	return Mixer(reply,get);
}

void PASDriver::Command(const std::string &line) {
	std::string reply = MSG_OKAY;

	Parser p(*this,line);
	std::string answer;
	if (!p.Run(answer)) reply = MSG_ERROR;
	else if (!answer.empty()) reply = answer;
	SetReply(reply);
}

/* A change takes place at once, over a time, or waits for RELEASE */
bool PASDriver::Add(const Change &c) {
	if (!st.held && c.time == 0) {
		Change now = c;
		Run(now,0);
		return true;
	}
	if (st.changes >= HELD_MAX) return false;
	st.change[st.changes++] = c;
	if (!st.held) st.running = 1;
	return true;
}

void PASDriver::Run(Change &c,unsigned int ms) {
	const int max = (int)(c.volume ? VolumeMax(c.channel) : MixerMax());

	if (!c.started) {
		if (c.from < 0) c.from = c.volume ? st.volume[c.channel] : st.level[c.mixer ? 1 : 0][c.channel];
		if (c.relative) c.to = (uint8_t)(std::max)(0,(std::min)(max,c.relative == 1 ? c.from + c.to : c.from - c.to));
		c.started = 1;
	}
	c.elapsed = (std::min)(c.elapsed + ms,c.time);

	const int v = c.time == 0 ? c.to : c.from + (int)((int64_t)(c.to - c.from) * c.elapsed / c.time);
	if (c.volume) { if (ms == 0 || v != st.volume[c.channel]) SetVolume(c.channel,(unsigned int)v); }
	else if (ms == 0 || v != st.level[c.mixer ? 1 : 0][c.channel] || st.mixer[c.channel] != c.mixer) SetSource(c.channel,c.mixer,(unsigned int)v);
}

/* every ms */
void PASDriver::Tick(void) {
	if (!st.running) return;

	bool busy = false;
	for (unsigned int i=0;i < st.changes;i++) {
		Run(st.change[i],1);
		if (st.change[i].elapsed < st.change[i].time) busy = true;
	}
	if (!busy) st.running = st.changes = 0;
}

/* The state of the card is loaded before this one. Its IRQ and DMA channel can be others than this session started with. */
void PASDriver::Loaded(const State &state) {
	PASCard c;

	st = state;
	if (PAS_GetCard(c)) card = c;
}

/* ---- */

void PASDriver_ShutDown(Section *) {
	delete driver;
	driver = NULL;
}

class SerializePASDriver : public SerializeGlobalPOD {
public:
	SerializePASDriver() : SerializeGlobalPOD("PASDriver") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream& stream) override {
		const uint8_t v = version,there = driver != NULL ? 1 : 0;

		SerializeGlobalPOD::getBytes(stream);
		stream.write(reinterpret_cast<const char*>(&v),1);
		stream.write(reinterpret_cast<const char*>(&there),1);
		if (driver != NULL) stream.write(reinterpret_cast<const char*>(&driver->st),sizeof(State));
	}

	void setBytes(std::istream& stream) override {
		uint8_t v = 0,there = 0;
		State st;

		SerializeGlobalPOD::setBytes(stream);
		stream.read(reinterpret_cast<char*>(&v),1);
		stream.read(reinterpret_cast<char*>(&there),1);
		if (!stream || v != version || (there != 0) != (driver != NULL)) {
			LOG_MSG("Pro AudioSpectrum: the DOS driver is not in the save state");
			return;
		}
		if (driver == NULL) return;
		stream.read(reinterpret_cast<char*>(&st),sizeof(st));
		/* these are used as indexes */
		if (!stream || st.command_size > sizeof(st.command) || st.reply_pos >= sizeof(st.reply) || st.changes > HELD_MAX || st.filter > 6 ||
			st.unmuted_filter > 6) return;
		st.reply[sizeof(st.reply) - 1] = 0;
		for (Change &c : st.change) c.channel &= c.volume ? 7 : 15;
		driver->Loaded(st);
	}
} dummy_pasdriver;

}

void PASDriver_Key(uint8_t scancode) {
	if (driver) driver->Key(scancode);
}

/* When the DOS kernel starts */
void PASDriver_Setup(void) {
	const Section_prop *section = static_cast<Section_prop*>(control->GetSection("sblaster"));
	PASCard card;

	if (driver != NULL || section == NULL) return;
	const std::string s = section->Get_string("pas driver");
	if (s == "false" || s == "0") return;
	if (!PAS_GetCard(card)) {
		if (s != "auto") LOG_MSG("Pro AudioSpectrum: no DOS driver, there is no such card ([sblaster] sbtype)");
		return;
	}
	driver = new PASDriver(card);
}

void PASDriver_Init(void) {
	AddExitFunction(AddExitFunctionFuncPair(PASDriver_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(PASDriver_ShutDown));
	/* a guest OS has its own drivers */
	AddVMEventFunction(VM_EVENT_DOS_EXIT_KERNEL,AddVMEventFunctionFuncPair(PASDriver_ShutDown));
	AddVMEventFunction(VM_EVENT_DOS_EXIT_REBOOT_KERNEL,AddVMEventFunctionFuncPair(PASDriver_ShutDown));
}

#endif // !defined(OSFREE)
