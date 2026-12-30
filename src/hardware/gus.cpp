/*
 *  Copyright (C) 2002-2021  The DOSBox Team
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

#ifdef _MSC_VER
#define _USE_MATH_DEFINES
#include <cmath>
#endif

#include <assert.h>
#include <string.h>
#include <iomanip>
#include <sstream>
#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "mixer.h"
#include "dma.h"
#include "bios.h"
#include "pic.h"
#include "control.h"
#include "setup.h"
#include "shell.h"
#include "bitop.h"
#include "math.h"
#include "regs.h"
#include "cpu.h"
#include "cs4231.h"
#include "gusmax.h"
#include "mic_input_win32.h"
using namespace std;

#if defined(_MSC_VER)
# pragma warning(disable:4244) /* const fmath::local::uint64_t to double possible loss of data */
#endif

enum GUSType {
	GUS_CLASSIC=0,
	GUS_MAX,
	GUS_INTERWAVE
};

//Extra bits of precision over normal gus
#define WAVE_FRACT 9
#define WAVE_FRACT_MASK ((1 << WAVE_FRACT)-1)
#define WAVE_MSWMASK ((1 << 16)-1)
#define WAVE_LSWMASK (0xffffffff ^ WAVE_MSWMASK)

//Amount of precision the volume has
#define RAMP_FRACT (10)
#define RAMP_FRACT_MASK ((1 << RAMP_FRACT)-1)

#define GUS_BASE myGUS.portbase
#define GUS_RATE myGUS.rate
#define LOG_GUS 0

#define VOL_SHIFT 14

#define WCTRL_STOPPED           0x01
#define WCTRL_STOP              0x02
#define WCTRL_16BIT             0x04
#define WCTRL_LOOP              0x08
#define WCTRL_BIDIRECTIONAL     0x10
#define WCTRL_IRQENABLED        0x20
#define WCTRL_DECREASING        0x40
#define WCTRL_IRQPENDING        0x80

// fixed panning table (avx)
static uint16_t const pantablePDF[16] = { 0, 13, 26, 41, 57, 72, 94, 116, 141, 169, 203, 244, 297, 372, 500, 4095 };
static bool gus_fixed_table = false;

uint8_t adlib_commandreg;
static MixerChannel * gus_chan;
static uint8_t const irqtable[8] = { 0/*invalid*/, 2, 5, 3, 7, 11, 12, 15 };
static uint8_t const dmatable[8] = { 0/*NO DMA*/, 1, 3, 5, 6, 7, 0/*invalid*/, 0/*invalid*/ };
static int32_t AutoAmp = 512;
static bool unmask_irq = false;
static bool enable_autoamp = false;
static bool startup_ultrinit = false;
static bool ignore_active_channel_write_while_active = false;
static bool warn_out_of_bounds_dram_access = false;
static bool dma_enable_on_dma_control_polling = false;
static uint16_t vol16bit[4096];
static uint32_t pantable[16];
static enum GUSType gus_type = GUS_CLASSIC;
static bool gus_ics_mixer = false;
static bool gus_warn_irq_conflict = false;
static bool gus_warn_dma_conflict = false;

static IO_Callout_t gus_iocallout = IO_Callout_t_none;
static IO_Callout_t gus_iocallout2 = IO_Callout_t_none;

const char *sbGetSectionName(const size_t ci);

/* An IRQ another enabled ISA card in the configuration uses (Sound Blaster, WSS, NE2000); 2 and 9 are one line */
static bool GUS_IRQUsedElsewhere(int irq) {
	auto same = [](int a, int b) { if (a == 2) a = 9; if (b == 2) b = 9; return a == b; };
	const char *name;
	for (size_t ci = 0; (name = sbGetSectionName(ci)) != NULL; ci++) {
		Section_prop *sb = static_cast<Section_prop *>(control->GetSection(name));
		if (sb && strcmp(sb->Get_string("sbtype"), "none") != 0 && same(sb->Get_int("irq"), irq)) return true;
	}
	Section_prop *wss = static_cast<Section_prop *>(control->GetSection("wss"));
	if (wss && wss->Get_bool("wss") && same(wss->Get_int("irq"), irq)) return true;
	Section_prop *ne = static_cast<Section_prop *>(control->GetSection("ne2000"));
	if (ne && ne->Get_bool("ne2000") && same(ne->Get_int("nicirq"), irq)) return true;
	return false;
}

/* "gus midi irq" auto: a line of its own. With the GF1 and MIDI IRQs the same, SBOS calls the program's
 * Sound Blaster IRQ handler from inside its own GF1 handler ("call mode"), which breaks programs that probe
 * IRQs or chain to the old vector; on a line of its own SBOS raises the Sound Blaster IRQ with the DMA latch
 * Extra Interrupt. SBOS's Sound Blaster IRQ is the MIDI IRQ, so 7 (the usual Sound Blaster IRQ) comes first. */
static int GUS_AutoMidiIRQ(int gf1_irq) {
	static const int cand[] = { 7, 11, 12, 15, 3 };
	for (int c : cand) {
		if (c == gf1_irq || (c == 9 && gf1_irq == 2) || (c == 2 && gf1_irq == 9)) continue;
		if (!GUS_IRQUsedElsewhere(c)) return c;
	}
	return gf1_irq; /* nothing free: share the GF1 IRQ as before */
}

struct GFGus {
	uint8_t gRegSelectData;		// what is read back from 3X3. not necessarily the index selected, but
	// apparently the last byte read OR written to ports 3X3-3X5 as seen
	// on actual GUS hardware.
	uint8_t gRegSelect;
	uint16_t gRegData;
	uint32_t gDramAddr;
	uint32_t gDramAddrMask;
	uint32_t gDramVoiceMask;
	uint16_t gCurChannel;

	uint8_t gUltraMAXControl;
	uint16_t DMAControl; /* NTS: bit 8 for DMA TC IRQ status. Only bits [7:0] exist on real hardware.
				We're taking the DOSBox SVN approach here (https://sourceforge.net/p/dosbox/code-0/4387/#diff-2) */
	uint16_t dmaAddr;
	uint8_t dmaAddrOffset; /* bits 0-3 of the addr */
	uint8_t TimerControl;
	uint8_t SampControl;	// 49h sampling control (bit 6, TC pending, kept in sampTC)
	uint8_t SampFreq;	// 48h sampling frequency: rate = 9878400 / (16 * (SampFreq + 2))
	bool sampTC;		// sampling DMA terminal count IRQ pending (49h read bit 6)
	uint8_t mixControl;
	uint8_t ActiveChannels;
	uint8_t ActiveChannelsUser; /* what the guest wrote */
	uint8_t gRegControl;	// 2XF Register Control (InterWave URCR): bits 2-0 select the 2XB register
	uint8_t regStatus;	// 2XF read (InterWave USRR): bit 7 a read of 2XE raised the interrupt
	uint32_t basefreq;

	struct GusTimer {
		float delay;
		uint8_t value;
		bool reached;
		bool raiseirq;
		bool masked;
		bool running;
	} timers[2];

	uint32_t rate;
	Bitu portbase;
	uint32_t memsize;
	uint8_t dma1;
	uint8_t dma2;

	uint8_t irq1;		// GF1 IRQ
	uint8_t irq2;		// MIDI IRQ

	uint8_t midiControl;	// 3X0 write, 6850 style: 03h = master reset, bits 6-5 = 01 transmit IRQ, bit 7 receive IRQ
	uint8_t midiStatus;	// 3X0 read: bit 0 receive full, bit 1 transmit empty, bit 7 IRQ pending
	uint8_t midiData;	// 3X1 read: last byte received (loopback only)

	/* Sound Blaster/AdLib capture used by SBOS and MEGA-EM: the guest's writes to 2X6, 2XC and 2X9 (389h)
	 * raise an NMI, or the GF1 IRQ, and the emulator leaves its answers in latches the guest reads back */
	uint8_t emuStatus;	// bit 0 AdLib data (2X9) written, bit 3 2X6 written, bit 4 2XC written
	uint8_t emuData;	// last AdLib data byte, read back at 2X9
	uint8_t sb2xa;		// written at 2XA, read at 2X8/388h while GF1 register 45h bit 0 is set
	uint8_t sb2xc;		// written at 2XC/2XD, read at 2XC
	uint8_t sb2xe;		// written and read at 2XE
	bool nmiEnable;		// IRQ latch bit 7: captures raise an NMI instead of the GF1 IRQ
	uint8_t irqExtra;	// IRQ latch channel 2 field while the channels are combined: the line DMA latch bit 7 drives
	bool extraIRQ;		// DMA latch bit 7 ("Extra Interrupt"), as last written

	/* InterWave (Programmer's Guide chapter 12) */
	uint8_t iwUICI, iwUDCI;	// 2XB index 0: Interrupt Control, DMA Channel Control (read back, follow the PnP settings)
	uint8_t iwIVERI;	// GF1 5Bh: bits 7-4 die version (read-only, 1 = rev B), bit 3 URCR/UADR/GMCR read back, bit 1 MIDI data/control swap (MPU-401 order)
	uint8_t iwCMPTI;	// GF1 59h ICMPTI: bits 3-2/1-0 general purpose register 2/1 address bits 9-8
	uint8_t iwEMUA;		// GF1 5Ch IEMUAI: read/write enables of the emulation addresses and the UART
	uint8_t iwEMUB;		// GF1 5Dh IEMUBI: emulation interrupt enables (active low), status bit 7/6 sources
	uint8_t iwEIRQ;		// GF1 60h IEIRQI: bit 1 MPU-401 IRQ line, bit 0 Sound Blaster IRQ line
	uint8_t iwGPIn[2];	// UGP1I/UGP2I IN: written at the emulation address, read at 2XB index 1/2
	uint8_t iwGPOut[2];	// UGP1I/UGP2I OUT: written at 2XB index 1/2, read at the emulation address
	uint8_t iwGPA[2];	// UGPA1I/UGPA2I: emulation address bits 7-0 (2XB index 3/4)
	uint8_t iwDSR, iwDRR;	// MPU-401 status emulation: 80h no data to read (DSR), 40h not ready to receive (DRR)
	uint16_t iwLMCFI;	// GF1 52h LMC Configuration: bits 7-5 ROM bank size, 3-0 DRAM configuration
	uint8_t iwLMCI;		// GF1 53h LMC Control: bit 1 LMBDR accesses ROM, bit 0 LMBDR auto-increment
	uint8_t iwSGMI;		// GF1 19h/99h Synthesizer Global Mode: bit 0 enhanced mode, bit 1 LFOs enabled
	uint16_t iwLFOBase;	// GF1 1Ah/9Ah SLFOBI: LFO parameter block address bits 23-10
	uint32_t iwFrame;	// synthesizer frame counter: one LFO per frame, one LFO depth ramp every 8 frames
	int32_t iwEffCarry[8];	// effects accumulators fed by effects processor voices, for the next frame

	bool irqenabled;
	bool ChangeIRQDMA;
	bool initUnmaskDMA;
	bool force_master_irq_enable;
	bool fixed_sample_rate_output;
	bool clearTCIfPollingIRQStatus;
	bool globalread80alias;
	double lastIRQStatusPollAt;
	int lastIRQStatusPollRapidCount;
	// IRQ status register values
	uint8_t IRQStatus;
	uint32_t ActiveMask;
	uint8_t IRQChan;
	uint32_t RampIRQ;
	uint32_t WaveIRQ;
	double masterVolume;    /* decibels */
	int32_t masterVolumeMul; /* 1<<9 fixed */
	uint8_t GUS_reset_reg;
	uint8_t* GUSRam;

	void updateMasterVolume(void);

	INLINE uint32_t VoiceAddr8(const uint32_t addr) const {
		return addr & gDramVoiceMask;
	}

	INLINE uint32_t VoiceAddr16(const uint32_t addr) const {
		const uint32_t maddr = addr & gDramVoiceMask;
		const uint32_t bank_a = maddr & 0xC0000u;
		const uint32_t bank_o = (maddr & 0x1FFFFu) << 1u;
		return bank_a + bank_o;
	}

	INLINE int32_t LoadSample8(const uint32_t addr/*memory address without fractional bits*/) const {
		return (int8_t)GUSRam[VoiceAddr8(addr)] << int32_t(8); /* typecast to sign extend 8-bit value */
	}

	INLINE int32_t LoadSample16(const uint32_t addr/*memory address without fractional bits*/) const {
		return (int16_t)host_readw(GUSRam + VoiceAddr16(addr));/* typecast to sign extend 16-bit value */
	}

	INLINE int32_t InterpolateSample(const int32_t w1,const int32_t w2,const uint32_t scale) const {
		return w1 + (((w2 - w1) * int32_t(scale)) >> WAVE_FRACT);
	}

	INLINE int32_t GetSample8(const uint32_t WaveAddr) const {
		const uint32_t useAddr = WaveAddr >> WAVE_FRACT;
		return InterpolateSample(LoadSample8(useAddr),LoadSample8(useAddr+1u),WaveAddr & WAVE_FRACT_MASK);
	}

	INLINE int32_t GetSample16(const uint32_t WaveAddr) const {
		const uint32_t useAddr = WaveAddr >> WAVE_FRACT;
		return InterpolateSample(LoadSample16(useAddr),LoadSample16(useAddr+1u),WaveAddr & WAVE_FRACT_MASK);
	}

};

static void CheckVoiceIrq(void);
Bitu DEBUG_EnableDebugger(void);

static inline uint8_t read_GF1_mapping_control(const unsigned int ch);

void GFGus::updateMasterVolume(void) {
	double vol = masterVolume;
	if (vol > 6) vol = 6; // allow some amplification but don't let it overflow
	masterVolumeMul = (int32_t)((1 << 9) * pow(10.0,vol / 20.0));
	if (AutoAmp > masterVolumeMul) AutoAmp = masterVolumeMul;
}

static GFGus myGUS;

static uint8_t gus_iw_rom_byte(uint32_t addr);

/* InterWave enhanced mode sample fetch (Programmer's Guide table 8-6): the voice address is the 22-bit
 * integer address with SUAI as bits 23-22. 8-bit data is at that address, 16-bit data at twice it
 * (bits 22-0 shifted left). SMSI[7] fetches from the ROM, SMSI[6] decodes 8-bit u-law. */
static inline uint8_t gus_iw_mem_byte(const uint32_t rla,const bool rom) {
	if (rom) return gus_iw_rom_byte(rla);
	const uint32_t a = rla & myGUS.gDramAddrMask;
	return (a < myGUS.memsize) ? myGUS.GUSRam[a] : 0;
}

static inline int32_t gus_iw_ulaw(uint8_t u) {
	u = (uint8_t)~u;
	const int32_t t = ((int32_t)((u & 0x0F) << 3) + 0x84) << ((u >> 4) & 7);
	return (u & 0x80) ? (0x84 - t) : (t - 0x84);
}

static void gus_iw_store(uint32_t rla,uint8_t v);

static inline int32_t gus_iw_load(const uint32_t a/*SUAI:22-bit address*/,const uint8_t mode,const bool is16) {
	const bool rom = (mode & 0x80) != 0;
	if (is16) {
		const uint32_t rla = (a << 1u) & 0xFFFFFEu;
		return (int16_t)(gus_iw_mem_byte(rla,rom) | (gus_iw_mem_byte(rla + 1u,rom) << 8u));
	}
	const uint8_t b = gus_iw_mem_byte(a & 0xFFFFFFu,rom);
	if (mode & 0x40) return gus_iw_ulaw(b);
	return (int32_t)(int8_t)b << 8;
}

class GUSChannel {
	public:
		uint32_t WaveStart = 0;
		uint32_t WaveEnd = 0;
		uint32_t WaveAddr = 0;
		uint32_t WaveAdd = 0;
		uint8_t  WaveCtrl = 0;
		uint16_t WaveFreq = 0;
		uint8_t  IWUpper = 0;		/* InterWave SUAI (10h): address bits 23-22, enhanced mode only */
		uint8_t  IWMode = 0x02;		/* InterWave SMSI (15h): bit 7 ROM, 6 u-law, 1 voice off; enhanced mode only */
		uint8_t  IWFrac0 = 0;		/* InterWave SFCI bit 0 (enhanced mode): half of a 1/512 step per frame */
		uint8_t  IWFracPhase = 0;	/* alternates, adding the extra step every other frame */
		uint16_t IWROff = 0x070, IWLOff = 0;		/* InterWave SROI/SLOI (0Ch/13h) bits 15-4: current offsets */
		uint16_t IWROffFinal = 0x070, IWLOffFinal = 0;	/* SROFI/SLOFI (1Bh/1Ch): the offsets move 1 per frame toward these */
		int8_t   IWFreqLFO = 0;		/* SFLFOI (17h): vibrato, added to FC (units of SFCI bit 0) */
		int8_t   IWVolLFO = 0;		/* SVLFOI (18h): tremolo, added to the volume shifted left 2 */
		uint32_t IWEffAddr = 0;		/* SEAHI/SEALI (11h/12h): effects processor write address bits 21-0 */
		uint16_t IWEffVol = 0, IWEffVolFinal = 0;	/* SEVI/SEVFI (16h/1Dh) bits 15-4: effects volume, moves 1 per frame */
		uint8_t  IWEffSel = 0;		/* SEASI (14h): effects accumulators the voice's effects path feeds */
		int32_t  VolEff = 0;		/* linear effects path volume (EVOL, with SMSI[4] also VOL(L) and VOL(LFO)) */

		uint32_t RampStart = 0;
		uint32_t RampEnd = 0;
		uint32_t RampVol = 0;
		uint32_t RampAdd = 0;

		uint8_t RampRate = 0;
		uint8_t RampCtrl = 0;

		uint8_t PanPot = 0;
		uint8_t channum = 0;
		uint32_t irqmask = 0;
		uint32_t PanLeft = 0;
		uint32_t PanRight = 0;
		int32_t VolLeft = 0;
		int32_t VolRight = 0;

		GUSChannel(uint8_t num) { 
			channum = num;
			irqmask = 1u << num;
			WaveStart = 0;
			WaveEnd = 0;
			WaveAddr = 0;
			WaveAdd = 0;
			WaveFreq = 0;
			WaveCtrl = 3;
			RampRate = 0;
			RampStart = 0;
			RampEnd = 0;
			RampCtrl = 3;
			RampAdd = 0;
			RampVol = 0;
			VolLeft = 0;
			VolRight = 0;
			PanLeft = 0;
			PanRight = 0;
			PanPot = 0x7;
		}

		INLINE int32_t GetSampleIW(const bool is16) const {
			const uint32_t a = ((uint32_t)IWUpper << 22u) | (WaveAddr >> WAVE_FRACT);
			const uint32_t b = ((uint32_t)IWUpper << 22u) | (((WaveAddr >> WAVE_FRACT) + 1u) & 0x3FFFFFu);
			return myGUS.InterpolateSample(gus_iw_load(a,IWMode,is16),gus_iw_load(b,IWMode,is16),WaveAddr & WAVE_FRACT_MASK);
		}

		INLINE int32_t GetSample8() const {
			if (myGUS.iwSGMI & 1) return GetSampleIW(false);
			return myGUS.GetSample8(WaveAddr);
		}

		INLINE int32_t GetSample16() const {
			if (myGUS.iwSGMI & 1) return GetSampleIW(true);
			return myGUS.GetSample16(WaveAddr);
		}

		void WriteWaveFreq(uint16_t val) {
			WaveFreq = val;
			ApplyWaveFreq();
		}
		/* the frequency the voice runs at: FC, plus the vibrato LFO in enhanced mode */
		void ApplyWaveFreq(void) {
			uint16_t val = WaveFreq;
			if ((myGUS.iwSGMI & 1) && IWFreqLFO != 0) {
				const int32_t f = (int32_t)val + (int32_t)IWFreqLFO;
				val = (uint16_t)(f < 0 ? 0 : (f > 0xFFFF ? 0xFFFF : f));
			}
			if (myGUS.fixed_sample_rate_output) {
				double frameadd = double(val >> 1)/512.0;		//Samples / original gus frame
				double realadd = (frameadd*(double)myGUS.basefreq/(double)GUS_RATE) * (double)(1 << WAVE_FRACT);
				WaveAdd = (uint32_t)realadd;
			}
			else {
				WaveAdd = ((uint32_t)(val >> 1)) << ((uint32_t)(WAVE_FRACT-9));
			}
			IWFrac0 = (uint8_t)((myGUS.iwSGMI & 1) ? (val & 1) : 0);
		}
		void WriteWaveCtrl(uint8_t val) {
			uint8_t oldctrl = WaveCtrl;
			uint32_t oldirq=myGUS.WaveIRQ;
			WaveCtrl = val & 0x7f;

			if ((val & 0xa0)==0xa0) myGUS.WaveIRQ|=irqmask;
			else myGUS.WaveIRQ&=~irqmask;

			if (oldirq != myGUS.WaveIRQ) 
				CheckVoiceIrq();

			if ((oldctrl & (WCTRL_STOP | WCTRL_STOPPED)) != 0 &&
			    (WaveCtrl & (WCTRL_STOP | WCTRL_STOPPED)) == 0) {
				unsigned hz = (unsigned)(((double)(WaveFreq >> 1) * (double)myGUS.basefreq) / 512.0 + 0.5);
				LOG(LOG_MISC,LOG_DEBUG)("GUS: playing voice %u %s %s %uHz",
					(unsigned)channum,
					(WaveCtrl & WCTRL_16BIT) ? "16bit" : "8bit",
					(WaveCtrl & WCTRL_LOOP) ? "loop" : "oneshot",
					hz);
			}
		}
		INLINE uint8_t ReadWaveCtrl(void) {
			uint8_t ret=WaveCtrl;
			if (myGUS.WaveIRQ & irqmask) ret|=0x80;
			return ret;
		}
		void UpdateWaveRamp(void) { 
			WriteWaveFreq(WaveFreq);
			WriteRampRate(RampRate);
		}
		void WritePanPot(uint8_t val) {
			PanPot = val;
			PanLeft = pantable[val & 0xf];
			PanRight = pantable[0x0f-(val & 0xf)];
			UpdateVolumes();
		}
		uint8_t ReadPanPot(void) {
			return PanPot;
		}
		void WriteRampCtrl(uint8_t val) {
			uint32_t old=myGUS.RampIRQ;
			RampCtrl = val & 0x7f;
			//Manually set the irq
			if ((val & 0xa0) == 0xa0)
				myGUS.RampIRQ |= irqmask;
			else
				myGUS.RampIRQ &= ~irqmask;
			if (old != myGUS.RampIRQ)
				CheckVoiceIrq();
		}
		INLINE uint8_t ReadRampCtrl(void) {
			uint8_t ret=RampCtrl;
			if (myGUS.RampIRQ & irqmask) ret|=0x80;
			return ret;
		}
		void WriteRampRate(uint8_t val) {
			RampRate = val;
			if (myGUS.fixed_sample_rate_output) {
				double frameadd = (double)(RampRate & 63)/(double)(1 << (3*(val >> 6)));
				double realadd = (frameadd*(double)myGUS.basefreq/(double)GUS_RATE) * (double)(1 << RAMP_FRACT);
				RampAdd = (uint32_t)realadd;
			}
			else {
				/* NTS: Note RAMP_FRACT == 10, shift = 10 - (3*(val>>6)).
				 * From the upper two bits, the possible shift values for 0, 1, 2, 3 are: 10, 7, 4, 1 */
				RampAdd = ((uint32_t)(RampRate & 63)) << ((uint32_t)(RAMP_FRACT - (3*(val >> 6))));
#if 0//SET TO 1 TO CHECK YOUR MATH!
				double frameadd = (double)(RampRate & 63)/(double)(1 << (3*(val >> 6)));
				double realadd = frameadd * (double)(1 << RAMP_FRACT);
				uint32_t checkadd = (uint32_t)realadd;
				signed long error = (signed long)checkadd - (signed long)RampAdd;

				if (error < -1L || error > 1L)
					LOG_MSG("RampAdd nonfixed error %ld (%lu != %lu)",error,(unsigned long)checkadd,(unsigned long)RampAdd);
#endif
			}
		}
		INLINE void WaveUpdate(void) {
			bool endcondition;

			if ((WaveCtrl & (WCTRL_STOP | WCTRL_STOPPED)) == 0/*voice is running*/) {
				/* NTS: WaveAddr and WaveAdd are unsigned.
				 *      If WaveAddr <= WaveAdd going backwards, WaveAddr becomes negative, which as an unsigned integer,
				 *      means carrying down from the highest possible value of the integer type. Which means that if the
				 *      start position is less than WaveAdd the WaveAddr will skip over the start pointer and continue
				 *      playing downward from the top of the GUS memory, without stopping/looping as expected.
				 *
				 *      This "bug" was implemented on purpose because real Gravis Ultrasound hardware acts this way. */
				uint32_t WaveExtra = 0;
				uint32_t WaveAdd = this->WaveAdd;
				if (IWFrac0) { /* InterWave 10-bit frequency fraction */
					IWFracPhase ^= 1;
					if (!IWFracPhase) WaveAdd++;
				}
				if (WaveCtrl & WCTRL_DECREASING/*backwards (direction)*/) {
					/* unsigned int subtract, mask, compare. will miss start pointer if WaveStart <= WaveAdd.
					 * This bug is deliberate, accurate to real GUS hardware, do not fix. */
					WaveAddr -= WaveAdd;
					WaveAddr &= ((Bitu)1 << ((Bitu)WAVE_FRACT + (Bitu)((myGUS.iwSGMI & 1) ? 22/*InterWave enhanced, 4MB*/ : 20/*1MB*/))) - 1;
					endcondition = (WaveAddr < WaveStart)?true:false;
					if (endcondition) WaveExtra = WaveStart - WaveAddr;
				}
				else {
					WaveAddr += WaveAdd;
					endcondition = (WaveAddr > WaveEnd)?true:false;
					WaveAddr &= ((Bitu)1 << ((Bitu)WAVE_FRACT + (Bitu)((myGUS.iwSGMI & 1) ? 22/*InterWave enhanced, 4MB*/ : 20/*1MB*/))) - 1;
					if (endcondition) WaveExtra = WaveAddr - WaveEnd;
				}

				if (endcondition) {
					if (WaveCtrl & WCTRL_IRQENABLED) /* generate an IRQ if requested */
						myGUS.WaveIRQ |= irqmask;

					if ((RampCtrl & WCTRL_16BIT/*roll over*/) && !(WaveCtrl & WCTRL_LOOP)) {
						/* "3.11. Rollover feature
						 * 
						 * Each voice has a 'rollover' feature that allows an application to be notified when a voice's playback position passes
						 * over a particular place in DRAM.  This is very useful for getting seamless digital audio playback.  Basically, the GF1
						 * will generate an IRQ when a voice's current position is  equal to the end position.  However, instead of stopping or
						 * looping back to the start position, the voice will continue playing in the same direction.  This means that there will be
						 * no pause (or gap) in the playback.  Note that this feature is enabled/disabled through the voice's VOLUME control
						 * register (since there are no more bits available in the voice control registers).   A voice's loop enable bit takes
						 * precedence over the rollover.  This means that if a voice's loop enable is on, it will loop when it hits the end position,
						 * regardless of the state of the rollover enable."
						 *
						 * Despite the confusing description above, that means that looping takes precedence over rollover. If not looping, then
						 * rollover means to fire the IRQ but keep moving. If looping, then fire IRQ and carry out loop behavior. Gravis Ultrasound
						 * Windows 3.1 drivers expect this behavior, else Windows WAVE output will not work correctly. */
					}
					else {
						if (WaveCtrl & WCTRL_LOOP) {
							if (WaveCtrl & WCTRL_BIDIRECTIONAL) WaveCtrl ^= WCTRL_DECREASING/*change direction*/;
							WaveAddr = (WaveCtrl & WCTRL_DECREASING) ? (WaveEnd - WaveExtra) : (WaveStart + WaveExtra);
						} else {
							WaveCtrl |= 1; /* stop the channel */
							WaveAddr = (WaveCtrl & WCTRL_DECREASING) ? WaveStart : WaveEnd;
						}
					}
				}
			}
			else if (WaveCtrl & WCTRL_IRQENABLED) {
				/* Undocumented behavior observed on real GUS hardware: A stopped voice will still rapid-fire IRQs
				 * if IRQ enabled and current position <= start position OR current position >= end position */
				if (WaveCtrl & WCTRL_DECREASING/*backwards (direction)*/)
					endcondition = (WaveAddr <= WaveStart)?true:false;
				else
					endcondition = (WaveAddr >= WaveEnd)?true:false;

				if (endcondition)
					myGUS.WaveIRQ |= irqmask;
			}
		}
		INLINE bool IWOffsetMode(void) const {
			return (myGUS.iwSGMI & 1) && (IWMode & 0x20);
		}
		/* InterWave offset mode (SMSI[5]): the left and right offsets replace the pan table attenuation,
		 * in the same units as the volume (Programmer's Guide equations 7-2, 7-3) */
		INLINE void IWOffsetUpdate(void) {
			if (IWROff == IWROffFinal && IWLOff == IWLOffFinal) return;
			if (IWROff < IWROffFinal) IWROff++; else if (IWROff > IWROffFinal) IWROff--;
			if (IWLOff < IWLOffFinal) IWLOff++; else if (IWLOff > IWLOffFinal) IWLOff--;
			UpdateVolumes();
		}
		INLINE void UpdateVolumes(void) {
			const int32_t panl = IWOffsetMode() ? (int32_t)((uint32_t)IWLOff << RAMP_FRACT) : (int32_t)PanLeft;
			const int32_t panr = IWOffsetMode() ? (int32_t)((uint32_t)IWROff << RAMP_FRACT) : (int32_t)PanRight;
			const int32_t trem = (int32_t)IWVolLFO * (int32_t)(4 << RAMP_FRACT);
			int32_t templeft=(int32_t)RampVol + trem - panl;
			templeft&=~(templeft >> 31); /* <- NTS: This is a rather elaborate way to clamp negative values to zero using negate and sign extend */
			int32_t tempright=(int32_t)RampVol + trem - panr;
			tempright&=~(tempright >> 31); /* <- NTS: This is a rather elaborate way to clamp negative values to zero using negate and sign extend */
			if (templeft > ((4096 << RAMP_FRACT) - 1)) templeft = (4096 << RAMP_FRACT) - 1;	/* tremolo can add */
			if (tempright > ((4096 << RAMP_FRACT) - 1)) tempright = (4096 << RAMP_FRACT) - 1;
			VolLeft=vol16bit[templeft >> RAMP_FRACT];
			VolRight=vol16bit[tempright >> RAMP_FRACT];
			if (IWEffSel) {
				/* logarithmic attenuations add: EVOL alone splits off after interpolation, with SMSI[4]
				 * after the looping volume and the tremolo LFO */
				int32_t ei = (int32_t)IWEffVol;
				if (IWMode & 0x10) {
					int32_t vi = ((int32_t)RampVol + trem) >> RAMP_FRACT;
					if (vi < 0) vi = 0; else if (vi > 4095) vi = 4095;
					ei += vi - 4095;
				}
				if (ei < 0) ei = 0;
				VolEff = vol16bit[ei];
			}
		}
		/* per frame in enhanced mode: offsets (offset mode) and the effects volume move toward their final values */
		INLINE void IWEnhancedUpdate(void) {
			if (IWOffsetMode()) IWOffsetUpdate();
			if (IWEffVol != IWEffVolFinal) {
				if (IWEffVol < IWEffVolFinal) IWEffVol++; else IWEffVol--;
				UpdateVolumes();
			}
		}
		/* one frame of an enhanced mode voice that uses effects: the output, plus the effects path into the
		 * selected effects accumulators acc[0-7] */
		INLINE void generateFrameFx(int32_t* sp,int32_t* acc) {
			const int32_t tmpsamp = (WaveCtrl & WCTRL_16BIT) ? GetSample16() : GetSample8();
			if ((myGUS.GUS_reset_reg & 0x02/*DAC enable*/) == 0x02) {
				sp[0] += tmpsamp * VolLeft;
				sp[1] += tmpsamp * VolRight;
				if (IWEffSel) {
					const int32_t e = (tmpsamp * VolEff) >> 13; /* vol16bit[4095] = 1 << 13 */
					for (unsigned k = 0; k < 8; k++) if (IWEffSel & (1u << k)) acc[k] += e;
				}
				WaveUpdate();
				RampUpdate();
				IWEnhancedUpdate();
			}
		}
		void generateSamplesFx(int32_t* stream,int32_t (*acc)[8],uint32_t len) {
			for (uint32_t i = 0; i < len; i++) generateFrameFx(stream + (i << 1),acc[i]);
		}
		/* an effects processor voice (SMSI[0]) writes its effects accumulator to local memory at the effects
		 * address before reading; the write address moves 1 per frame, looping forward between START and END */
		INLINE void IWEffectsWrite(int32_t v) {
			if ((WaveCtrl & (WCTRL_STOP | WCTRL_STOPPED)) != 0 || (myGUS.GUS_reset_reg & 0x02) == 0) return;
			if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
			if (!(IWMode & 0x80)) { /* not the ROM */
				const uint32_t a = ((uint32_t)IWUpper << 22u) | IWEffAddr;
				if (WaveCtrl & WCTRL_16BIT) {
					const uint32_t rla = (a << 1u) & 0xFFFFFEu;
					gus_iw_store(rla,(uint8_t)v);
					gus_iw_store(rla + 1u,(uint8_t)(v >> 8));
				}
				else {
					gus_iw_store(a & 0xFFFFFFu,(uint8_t)(v >> 8));
				}
			}
			const uint32_t start = WaveStart >> WAVE_FRACT, end = WaveEnd >> WAVE_FRACT;
			IWEffAddr = (IWEffAddr + 1u) & 0x3FFFFFu;
			if (IWEffAddr > end) IWEffAddr = start + (IWEffAddr - end);
		}
		INLINE void RampUpdate(void) {
			if (RampCtrl & 0x3) return; /* if the ramping is turned off, then don't change the ramp */

			int32_t RampLeft;
			if (RampCtrl & 0x40) {
				RampVol-=RampAdd;
				if ((int32_t)RampVol < (int32_t)0) RampVol=0;
				RampLeft=(int32_t)RampStart-(int32_t)RampVol;
			} else {
				RampVol+=RampAdd;
				if (RampVol > ((4096 << RAMP_FRACT)-1)) RampVol=((4096 << RAMP_FRACT)-1);
				RampLeft=(int32_t)RampVol-(int32_t)RampEnd;
			}
			if (RampLeft<0) {
				UpdateVolumes();
				return;
			}
			/* Generate an IRQ if needed */
			if (RampCtrl & 0x20) {
				myGUS.RampIRQ|=irqmask;
			}
			/* Check for looping */
			if (RampCtrl & 0x08) {
				/* Bi-directional looping */
				if (RampCtrl & 0x10) RampCtrl^=0x40;
				RampVol = (RampCtrl & 0x40) ? (uint32_t)((int32_t)RampEnd-(int32_t)RampLeft) : (uint32_t)((int32_t)RampStart+(int32_t)RampLeft);
			} else {
				RampCtrl|=1;	//Stop the channel
				RampVol = (RampCtrl & 0x40) ? RampStart : RampEnd;
			}
			if ((int32_t)RampVol < (int32_t)0) RampVol=0;
			if (RampVol > ((4096 << RAMP_FRACT)-1)) RampVol=((4096 << RAMP_FRACT)-1);
			UpdateVolumes();
		}

		void generateSamples(int32_t* stream, uint32_t len) {
			int32_t tmpsamp;
			int i;

			/* InterWave enhanced mode: SMSI[1] deactivates the voice, it is not processed at all */
			if ((myGUS.iwSGMI & 1) && (IWMode & 0x02)) return;

			/* NTS: The GUS is *always* rendering the audio sample at the current position,
			 *      even if the voice is stopped. This can be confirmed using DOSLIB, loading
			 *      the Ultrasound test program, loading a WAV file into memory, then using
			 *      the Ultrasound test program's voice control dialog to single-step the
			 *      voice through RAM (abruptly change the current position) while the voice
			 *      is stopped. You will hear "popping" noises come out the GUS audio output
			 *      as the current position changes and the piece of the sample rendered
			 *      abruptly changes as well. */
			if (gus_ics_mixer) {
				const unsigned char Lc = read_GF1_mapping_control(0);
				const unsigned char Rc = read_GF1_mapping_control(1);

				// output mapped through ICS mixer including channel remapping
				for (i = 0; i < (int)len; i++) {
					// Get sample
					if (WaveCtrl & WCTRL_16BIT)
						tmpsamp = GetSample16();
					else
						tmpsamp = GetSample8();
					// Output stereo sample if DAC enable on
					if ((myGUS.GUS_reset_reg & 0x02/*DAC enable*/) == 0x02) {
						int32_t* const sp = stream + (i << 1);
						const int32_t L = tmpsamp * VolLeft;
						const int32_t R = tmpsamp * VolRight;

						if (Lc & 1) sp[0] += L;
						if (Lc & 2) sp[1] += L;
						if (Rc & 1) sp[0] += R;
						if (Rc & 2) sp[1] += R;

						WaveUpdate();
						RampUpdate();
						if (myGUS.iwSGMI & 1) IWEnhancedUpdate();
					}
				}
			}
			else {
				// normal output
				for (i = 0; i < (int)len; i++) {
					// Get sample
					if (WaveCtrl & WCTRL_16BIT)
						tmpsamp = GetSample16();
					else
						tmpsamp = GetSample8();

					// Output stereo sample if DAC enable on
					if ((myGUS.GUS_reset_reg & 0x02/*DAC enable*/) == 0x02) {
						stream[i << 1] += tmpsamp * VolLeft;
						stream[(i << 1) + 1] += tmpsamp * VolRight;

						WaveUpdate();
						RampUpdate();
						if (myGUS.iwSGMI & 1) IWEnhancedUpdate();
					}
				}
			}
		}
};

static GUSChannel *guschan[32] = {NULL};
static GUSChannel *curchan = NULL;

#if C_DEBUG
void DEBUG_PrintGUS() { //debugger "GUS" command
	LOG_MSG("GUS regsel=%02x regseld=%02x regdata=%02x DRAMaddr=%06x/%06x VoiceMask=%06x memsz=%06x curch=%02x MAXctrl=%02x regctl=%02x",
			myGUS.gRegSelect,
			myGUS.gRegSelectData,
			myGUS.gRegData,
			myGUS.gDramAddr,
			myGUS.gDramAddrMask,
			myGUS.gDramVoiceMask,
			myGUS.memsize,
			myGUS.gCurChannel,
			myGUS.gUltraMAXControl,
			myGUS.gRegControl);
	LOG_MSG("DMActrl=%02x (TC=%u) dmaAddr=%04x%01x timerctl=%02x sampctl=%02x mixctl=%02x activech=%u (want=%u) DACrate=%uHz",
			myGUS.DMAControl&0xFF,
			(myGUS.DMAControl&0x100)?1:0,
			myGUS.dmaAddr,
			myGUS.dmaAddrOffset,
			myGUS.TimerControl,
			myGUS.SampControl,
			myGUS.mixControl,
			myGUS.ActiveChannels,
			myGUS.ActiveChannelsUser,
			myGUS.basefreq);
	LOG_MSG("IRQen=%u IRQstat=%02x IRQchan=%04x RampIRQ=%04x WaveIRQ=%04x",
			myGUS.irqenabled,
			myGUS.IRQStatus,
			myGUS.IRQChan,
			myGUS.RampIRQ,
			myGUS.WaveIRQ);
	for (size_t t=0;t < 2;t++) {
		LOG_MSG("Timer %u: delay=%.3fms value=%02x reached=%u raiseirq=%u masked=%u running=%u\n",
				(unsigned int)t + 1u,
				myGUS.timers[t].delay,
				myGUS.timers[t].value,
				myGUS.timers[t].reached,
				myGUS.timers[t].raiseirq,
				myGUS.timers[t].masked,
				myGUS.timers[t].running);
	}
	for (size_t t=0;t < (size_t)myGUS.ActiveChannels;t++) {
		GUSChannel *ch = guschan[t];
		if (ch == NULL) continue;

		std::string line;

		switch (ch->WaveCtrl & 3) {
			case 0:				line += " RUN  "; break;
			case WCTRL_STOPPED:		line += " STOPD"; break;
			case WCTRL_STOP:		line += " STOPN"; break;
			case WCTRL_STOPPED|WCTRL_STOP:	line += " STOP!"; break;
		}

		if (ch->WaveCtrl & WCTRL_LOOP)
			line += " LOOP";
		else if (ch->RampCtrl & WCTRL_16BIT/*roll over*/) /* !loop and (rampctl & 4) == rollover */
			line += " ROLLOVER";

		if (ch->WaveCtrl & WCTRL_16BIT)
			line += " PCM16";
		if (ch->WaveCtrl & WCTRL_BIDIRECTIONAL)
			line += " BIDI";
		if (ch->WaveCtrl & WCTRL_IRQENABLED)
			line += " IRQEN";
		if (ch->WaveCtrl & WCTRL_DECREASING)
			line += " REV";
		if (ch->WaveCtrl & WCTRL_IRQPENDING)
			line += " IRQP";

		LOG_MSG("Voice %u: start=%05x.%03x end=%05x.%03x addr=%05x.%03x add=%05x.%03x ctl=%02x rampctl=%02x%s",
				(unsigned int)t + 1u,
				ch->WaveStart>>WAVE_FRACT,
				(ch->WaveStart&WAVE_FRACT_MASK)<<(12-WAVE_FRACT),//current WAVE_FRACT == 9
				ch->WaveEnd>>WAVE_FRACT,
				(ch->WaveEnd&WAVE_FRACT_MASK)<<(12-WAVE_FRACT),//current WAVE_FRACT == 9
				ch->WaveAddr>>WAVE_FRACT,
				(ch->WaveAddr&WAVE_FRACT_MASK)<<(12-WAVE_FRACT),//current WAVE_FRACT == 9
				ch->WaveAdd>>WAVE_FRACT,
				(ch->WaveAdd&WAVE_FRACT_MASK)<<(12-WAVE_FRACT),//current WAVE_FRACT == 9
				ch->WaveCtrl,
				ch->RampCtrl,
				line.c_str());
		LOG_MSG("    Ramp start=%05x.%03x end=%05x.%03x vol=%05x.%03x add=%05x.%03x pan=%x",
				ch->RampStart>>RAMP_FRACT,
				(ch->RampStart&RAMP_FRACT_MASK)<<(12-RAMP_FRACT),//current RAMP_FRACT == 10
				ch->RampEnd>>RAMP_FRACT,
				(ch->RampEnd&RAMP_FRACT_MASK)<<(12-RAMP_FRACT),//current RAMP_FRACT == 10
				ch->RampVol>>RAMP_FRACT,
				(ch->RampVol&RAMP_FRACT_MASK)<<(12-RAMP_FRACT),//current RAMP_FRACT == 10
				ch->RampAdd>>RAMP_FRACT,
				(ch->RampAdd&RAMP_FRACT_MASK)<<(12-RAMP_FRACT),//current RAMP_FRACT == 10
				ch->PanPot);
	}
}
#endif

static INLINE void GUS_CheckIRQ(void);

static void GUS_TimerEvent(Bitu val);

static void GUS_DMA_Callback(DmaChannel * chan,DMAEvent event);

void GUS_StopDMA();
void GUS_StartDMA();
void GUS_Update_DMA_Event_transfer();
static void GUS_StopSampling();
static void GUS_StartSampling();

static void GUSReset(void) {
	unsigned char p_GUS_reset_reg = myGUS.GUS_reset_reg;

	/* NTS: From the Ultrasound SDK:
	 *
	 *      Global Data Low (3X4) is either a 16-bit transfer, or the low half of a 16-bit transfer with 8-bit I/O.
	 *
	 *      Global Data High (3X5) is either an 8-bit transfer for one of the GF registers or the high part of a 16-bit wide register with 8-bit I/O.
	 *
	 *      Prior to 2015/12/29 DOSBox and DOSBox-X contained a programming error here where reset and master IRQ enable were handled from the
	 *      LOWER 8 bits, when the code should have been checking the UPPER 8 bits. Programming error #2 was the mis-interpretation of bit 0 (bit 8 of
	 *      the gRegData). According to the SDK, clearing bit 0 triggers RESET, setting bit 0 starts the card running again. The original code had
	 *      it backwards. */
	myGUS.GUS_reset_reg = (myGUS.gRegData >> 8) & 7;

	if ((myGUS.gRegData & 0x400) != 0x000 || myGUS.force_master_irq_enable)
		myGUS.irqenabled = true;
	else
		myGUS.irqenabled = false;

	if (myGUS.GUS_reset_reg ^ p_GUS_reset_reg)
		LOG(LOG_MISC,LOG_DEBUG)("GUS reset with 0x%04X",myGUS.gRegData);

	if ((myGUS.gRegData & 0x100) == 0x000) {
		// Stop all channels
		int i;
		for(i=0;i<32;i++) {
			guschan[i]->RampVol=0;
			guschan[i]->WriteWaveCtrl(0x1);
			guschan[i]->WriteRampCtrl(0x1);
			guschan[i]->WritePanPot(0x7);
		}

		// Stop DMA
		GUS_StopDMA();

		// Reset
		adlib_commandreg = 85;
		myGUS.IRQStatus = 0;
		myGUS.emuStatus = 0;
		myGUS.extraIRQ = false;
		myGUS.RampIRQ = 0;
		myGUS.WaveIRQ = 0;
		myGUS.IRQChan = 0;

		myGUS.timers[0].delay = 0.080f;
		myGUS.timers[1].delay = 0.320f;
		myGUS.timers[0].value = 0xff;
		myGUS.timers[1].value = 0xff;
		myGUS.timers[0].masked = false;
		myGUS.timers[1].masked = false;
		myGUS.timers[0].raiseirq = false;
		myGUS.timers[1].raiseirq = false;
		myGUS.timers[0].reached = true;
		myGUS.timers[1].reached = true;
		myGUS.timers[0].running = false;
		myGUS.timers[1].running = false;

		PIC_RemoveEvents(GUS_TimerEvent);

		myGUS.ChangeIRQDMA = false;
		myGUS.DMAControl = 0x00;
		myGUS.mixControl = 0x0b;	// latches enabled by default LINEs disabled
		myGUS.TimerControl = 0x00;
		myGUS.SampControl = 0x00;
		myGUS.sampTC = false;
		GUS_StopSampling();
		myGUS.ActiveChannels = 14;
		myGUS.ActiveChannelsUser = 14;
		myGUS.ActiveMask=0xffffffffU >> (32-myGUS.ActiveChannels);
		myGUS.basefreq = (uint32_t)((float)1000000/(1.619695497*(float)(myGUS.ActiveChannels)));
		if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1)) { myGUS.ActiveChannels = 32; myGUS.ActiveMask = 0xffffffffU; myGUS.basefreq = 44100; }

		gus_chan->FillUp();
		if (!myGUS.fixed_sample_rate_output)	gus_chan->SetFreq(myGUS.basefreq);
		else					gus_chan->SetFreq(GUS_RATE);

		myGUS.gCurChannel = 0;
		curchan = guschan[myGUS.gCurChannel];

		myGUS.dmaAddr = 0;
		myGUS.irqenabled = 0;
		myGUS.gRegControl = 0;
		myGUS.regStatus = 0;
		myGUS.dmaAddrOffset = 0;
		myGUS.gDramAddr = 0;
		myGUS.gRegData = 0;

		GUS_Update_DMA_Event_transfer();
	}

	/* if the card was just put into reset, or the card WAS in reset, bits 1-2 are cleared */
	if ((myGUS.GUS_reset_reg & 1) == 0 || (p_GUS_reset_reg & 1) == 0) {
		/* GUS classic observed behavior: resetting the card, or even coming out of reset, clears bits 1-2.
		 * That means, if you write any value to GUS RESET with bit 0 == 0, bits 1-2 become zero as well.
		 * And if you take the card out of reset, bits 1-2 are zeroed.
		 *
		 * test 1:
		 * outb(0x3X3,0x4C); outb(0x3X5,0x00);
		 * outb(0x3X3,0x4C); c = inb(0x3X5);      <- you'll get 0x00 as expected
		 * outb(0x3X3,0x4C); outb(0x3X5,0x07);
		 * outb(0x3X3,0x4C); c = inb(0x3X5);      <- you'll get 0x01, not 0x07
		 *
		 * test 2:
		 * outb(0x3X3,0x4C); outb(0x3X5,0x00);
		 * outb(0x3X3,0x4C); c = inb(0x3X5);      <- you'll get 0x00 as expected
		 * outb(0x3X3,0x4C); outb(0x3X5,0x01);
		 * outb(0x3X3,0x4C); c = inb(0x3X5);      <- you'll get 0x01 as expected, card taken out of reset
		 * outb(0x3X3,0x4C); outb(0x3X5,0x07);
		 * outb(0x3X3,0x4C); c = inb(0x3X5);      <- you'll get 0x07 as expected
		 * outb(0x3X3,0x4C); outb(0x3X5,0x06);    <- bit 0 == 0, we're trying to set bits 1-2
		 * outb(0x3X3,0x4C); c = inb(0x3X5);      <- you'll get 0x00, not 0x06, card is in reset state */
		myGUS.irqenabled = myGUS.force_master_irq_enable; // IRQ enable resets, unless user specified we force it on
		myGUS.GUS_reset_reg &= 1;
	}

	GUS_CheckIRQ();
}

static uint8_t GUS_EffectiveIRQStatus(void) {
	uint8_t ret = 0;

	/* Behavior observed on real GUS hardware: Master IRQ enable bit 2 of the reset register affects only voice/wave
	 * IRQ signals from the GF1. It does not affect the DMA terminal count interrupt nor does it affect the Adlib timers.
	 * This is how "Juice" by Psychic Link is able to play music by GUS timer even though the demo never enables the
	 * Master IRQ Enable bit. */

	/* DMA */
	if (myGUS.DMAControl & 0x20/*DMA IRQ Enable*/)
		ret |= (myGUS.IRQStatus & 0x80/*DMA TC IRQ*/);

	/* Sampling DMA terminal count, enabled by 49h bit 5. It shares bit 7 of 2X6 with the DRAM DMA */
	if ((myGUS.SampControl & 0x20) && myGUS.sampTC)
		ret |= 0x80;

	/* Timer 1 & 2 */
	ret |= (myGUS.IRQStatus/*Timer 1&2 IRQ*/ & myGUS.TimerControl/*Timer 1&2 IRQ Enable*/ & 0x0C);

	/* Voice IRQ */
	if (myGUS.irqenabled)
		ret |= (myGUS.IRQStatus & 0x60/*Wave/Ramp IRQ*/);

	/* TODO: MIDI IRQ? */

	return ret;
}

static uint8_t gus_prev_effective_irqstat = 0;

static INLINE void GUS_CheckIRQ(void) {
	if (myGUS.mixControl & 0x08/*Enable latches*/) {
		uint8_t irqstat = GUS_EffectiveIRQStatus();

		if (irqstat != 0) {
			/* The GUS fires an IRQ, then waits for the interrupt service routine to
			 * clear all pending interrupt events before firing another one. if you
			 * don't service all events, then you don't get another interrupt. */
			if (gus_prev_effective_irqstat == 0) {
				PIC_ActivateIRQ(myGUS.irq1);

				if (gus_warn_irq_conflict)
					LOG(LOG_MISC,LOG_WARN)(
							"GUS warning: Both IRQs set to the same signal line WITHOUT combining! "
							"This is documented to cause bus conflicts on real hardware");
			}
		}

		gus_prev_effective_irqstat = irqstat;
	}
}

void MIDI_RawOutByte(uint8_t data);
bool MIDI_Available(void);

/* MIDI port IRQ reasons as reported in 2X6: bit 0 transmit, bit 1 receive */
static uint8_t GUS_MidiIRQStatus(void) {
	uint8_t ret = 0;
	if ((myGUS.midiControl & 0x60) == 0x20 && (myGUS.midiStatus & 0x02)) ret |= 0x01;
	if ((myGUS.midiControl & 0x80) && (myGUS.midiStatus & 0x01)) ret |= 0x02;
	return ret;
}

static void GUS_MidiCheckIRQ(void) {
	const bool was_pending = (myGUS.midiStatus & 0x80) != 0;

	if (GUS_MidiIRQStatus()) myGUS.midiStatus |= 0x80;
	else myGUS.midiStatus &= ~0x80;

	/* like the GF1, fire once when an IRQ reason appears. 2X0 bit 4 combines the MIDI IRQ into the GF1 IRQ */
	if (!was_pending && (myGUS.midiStatus & 0x80) && (myGUS.mixControl & 0x08/*Enable latches*/))
		PIC_ActivateIRQ((myGUS.mixControl & 0x10) ? myGUS.irq1 : myGUS.irq2);
}

/* a captured Sound Blaster/AdLib write for SBOS or MEGA-EM */
static void GUS_EmulationEvent(void) {
	if (myGUS.nmiEnable) CPU_Raise_NMI();
	else PIC_ActivateIRQ(myGUS.irq1);
}

/* undocumented 2X6 bit 4: a capture enabled in GF1 register 45h is pending. SBOS checks it */
static uint8_t GUS_EmulationIRQStatus(void) {
	if ((myGUS.emuStatus & 0x18) && (myGUS.TimerControl & 0x20)) return 0x10;
	if ((myGUS.emuStatus & 0x01) && (myGUS.TimerControl & 0x02)) return 0x10;
	return 0;
}

/* a byte written to 3X1 has left the UART: 10 bits at 31250 baud */
static void GUS_MidiTxDone(Bitu val) {
	if (myGUS.mixControl & 0x20/*MIDI loopback, TxD to RxD*/) {
		myGUS.midiData = (uint8_t)val;
		myGUS.midiStatus |= 0x01;
	}
	else if (MIDI_Available()) {
		MIDI_RawOutByte((uint8_t)val);
	}

	myGUS.midiStatus |= 0x02;
	GUS_MidiCheckIRQ();
}

static void CheckVoiceIrq(void) {
	Bitu totalmask=(myGUS.RampIRQ|myGUS.WaveIRQ) & myGUS.ActiveMask;

	/* 2X6 bits 6 (volume) and 5 (wave) follow the voices' pending interrupts. They also clear when a
	 * program acknowledges through the voice and volume control registers (bit 7 Low) instead of
	 * reading SVII (8Fh): InterWave IWSBOS 1.43 reads SVIRI (9Fh), which clears nothing, writes the
	 * voice's control registers, and loops for as long as 2X6 shows either bit. */
	myGUS.IRQStatus&=0x9f;
	if (myGUS.RampIRQ & myGUS.ActiveMask) myGUS.IRQStatus|=0x40;
	if (myGUS.WaveIRQ & myGUS.ActiveMask) myGUS.IRQStatus|=0x20;
	GUS_CheckIRQ();
	if (!totalmask) return;
	for (;;) {
		uint32_t check=(1u << myGUS.IRQChan);
		if (totalmask & check) return;
		myGUS.IRQChan++;
		if (myGUS.IRQChan>=myGUS.ActiveChannels) myGUS.IRQChan=0;
	}
}

static void gus_iw_gp_map(void);
static void gus_iw_eirq_write(uint8_t val);
static void gus_iw_leave_enhanced(void);

/* InterWave wavetable ROM ("gus rom file"): up to four banks, each a 4MB window of the 24-bit local
 * memory address (bits 23-22), each as large as LMCFI[7:5] says (128Kx16 << n); the address wraps
 * within the bank. The image holds the banks one after another. A ROM smaller than the bank repeats
 * in it (a real GUS PnP's 1 MB ROM dumped with 4 MB banks reads four times over).
 *
 * A bank with no ROM on a real GUS PnP reads as address bits 18-3 of the offset in the bank, as a
 * big-endian 16-bit value (byte n = high byte of (n >> 3) for even n, low byte for odd n), not FFh.
 * Dumped with IWROMDMP from banks 1-3 of a card with one ROM, over the whole 4 MB window. */
static std::vector<uint8_t> gus_iw_rom;
static uint8_t gus_iw_rom_byte(uint32_t addr) {
	const unsigned cfg = (myGUS.iwLMCFI >> 5) & 7u;
	if (cfg > 4) return 0xFF;
	const uint32_t banksize = 0x40000u << cfg;
	const size_t bankstart = (size_t)((addr >> 22) & 3u) * banksize;
	if (bankstart < gus_iw_rom.size()) {
		const size_t len = std::min((size_t)banksize,gus_iw_rom.size() - bankstart);
		return gus_iw_rom[bankstart + ((addr & (banksize - 1u)) % len)];
	}
	const uint16_t open_bus = (uint16_t)((addr & 0x3FFFFFu) >> 3u);
	return (uint8_t)((addr & 1u) ? open_bus : (open_bus >> 8u));
}

/* InterWave LMSBAI (51h): 16-bit access to local memory (ROM with LMCI[1]) at the I/O address with bit 0
 * Low, adding 2 with LMCI[0]. The access takes place on a word access to 3X4 or a byte access to 3X5. */
static uint16_t gus_iw_lmsbai_read(void) {
	const uint32_t a = myGUS.gDramAddr & 0xFFFFFEu;
	uint16_t v;
	if (myGUS.iwLMCI & 0x02) v = (uint16_t)(gus_iw_rom_byte(a) | (gus_iw_rom_byte(a + 1u) << 8u));
	else v = (uint16_t)(gus_iw_mem_byte(a,false) | (gus_iw_mem_byte(a + 1u,false) << 8u));
	if (myGUS.iwLMCI & 0x01) myGUS.gDramAddr = (a + 2u) & 0xFFFFFFu;
	return v;
}
static void gus_iw_lmsbai_write(const uint16_t v) {
	const uint32_t a = myGUS.gDramAddr & 0xFFFFFEu;
	if (!(myGUS.iwLMCI & 0x02)) { /* ROM cycles write nothing */
		for (unsigned i = 0; i < 2; i++) {
			const uint32_t m = (a + i) & myGUS.gDramAddrMask;
			if (m < myGUS.memsize) myGUS.GUSRam[m] = (uint8_t)(v >> (8u * i));
		}
	}
	if (myGUS.iwLMCI & 0x01) myGUS.gDramAddr = (a + 2u) & 0xFFFFFFu;
}

static uint16_t ExecuteReadRegister(void) {
	uint8_t tmpreg,effective = myGUS.gRegSelect;

	/* 1997 demo "Out of Control" by Contract GUS support behavior
	 * suggests that ALL GUS registers here, not just the voice
	 * registers, have both the register at N and an alias at (N|0x80).
	 *
	 * Specificially, this demo initiates GUS reset through register 4Ch
	 * such that the low 3 bits are set (0x7) and then reads those bits
	 * back to comfirm the value is 0x7, but it does it by setting the
	 * register index to CCh (4Ch+80h) instead of 4Ch. GUS detection
	 * in the demo fails if the readback is not 0x7.
	 *
	 * According to official GUS documentation, only the voice registers
	 * 0x0-0xF should have these 0x80-0x8F readback aliases, which is
	 * why those registers are often listed as i.e. 0x00 / 0x80,
	 * 0x01 / 0x81, etc.
	 *
	 * TODO: Verify this behavior on real GUS MAX hardware. Does 4Ch
	 *       have a CCh readback alias? Does any other register have an
	 *       N|0x80 alias?
	 *
	 * TODO: Does the Interwave emulate this behavior or does it enforce
	 *       registers as documented, and therefore "Out of Control"
	 *       would not work on the Interwave? */
	if (myGUS.globalread80alias && effective > 0x8F) effective &= 0x7F;

	//	LOG_MSG("Read global reg %x",myGUS.gRegSelect,effective);

	switch (effective) {
		case 0x8E:  // read active channel register
			// NTS: The GUS SDK documents the active channel count as bits 5-0, which is wrong. it's bits 4-0. bits 7-5 are always 1 on real hardware.
			return ((uint16_t)(0xE0 | (myGUS.ActiveChannelsUser - 1))) << 8;
		case 0x41: // Dma control register - read acknowledges DMA IRQ
			if (dma_enable_on_dma_control_polling) {
				if (!GetDMAChannel(myGUS.dma1)->masked && !(myGUS.DMAControl & 0x01) && !(myGUS.IRQStatus & 0x80)) {
					LOG(LOG_MISC,LOG_DEBUG)("GUS: As instructed, switching on DMA ENABLE upon polling DMA control register (HACK) as workaround");
					myGUS.DMAControl |= 0x01;
					GUS_StartDMA();
				}
			}

			tmpreg = myGUS.DMAControl & 0xbf;
			tmpreg |= (myGUS.DMAControl & 0x100) >> 2; /* Bit 6 on read is the DMA terminal count IRQ status */
			myGUS.DMAControl&=0xff; /* clear TC IRQ status */
			if (!myGUS.sampTC) myGUS.IRQStatus&=0x7f;
			GUS_CheckIRQ();
			return (uint16_t)(tmpreg << 8);
		case 0x42:  // Dma address register
			return myGUS.dmaAddr;
		case 0x45:  // Timer control register.  Identical in operation to Adlib's timer
			return (uint16_t)(myGUS.TimerControl << 8);
			break;
		case 0x49:  // Sampling control register - read acknowledges the sampling DMA IRQ
			tmpreg = (myGUS.SampControl & 0xbf) | (myGUS.sampTC ? 0x40 : 0x00); /* Bit 6 on read is the sampling terminal count IRQ status */
			myGUS.sampTC = false;
			if (!(myGUS.DMAControl & 0x100)) myGUS.IRQStatus&=0x7f;
			GUS_CheckIRQ();
			return (uint16_t)(tmpreg << 8);
		case 0x4c:  // GUS reset register
			tmpreg = (myGUS.GUS_reset_reg & ~0x4) | (myGUS.irqenabled ? 0x4 : 0x0);
			/* GUS Classic observed behavior: You can read Register 4Ch from both 3X4 and 3X5 and get the same 8-bit contents */
			return ((uint16_t)(tmpreg << 8) | (uint16_t)tmpreg);
		case 0x80: // Channel voice control read register
			if (curchan) return curchan->ReadWaveCtrl() << 8;
			else return 0x0300;
		case 0x81:  // Channel frequency control register
			if(curchan) return (uint16_t)(curchan->WaveFreq);
			else return 0x0000;
		case 0x82: // Channel MSB start address register
			if (curchan) return (uint16_t)(curchan->WaveStart >> 16);
			else return 0x0000;
		case 0x83: // Channel LSW start address register
			if (curchan) return (uint16_t)(curchan->WaveStart);
			else return 0x0000;
		case 0x84: // Channel MSB end address register
			if (curchan) return (uint16_t)(curchan->WaveEnd >> 16);
			else return 0x0000;
		case 0x85: // Channel LSW end address register
			if (curchan) return (uint16_t)(curchan->WaveEnd);
			else return 0x0000;

		case 0x89: // Channel volume register
			if (curchan) return (uint16_t)((curchan->RampVol >> RAMP_FRACT) << 4);
			else return 0x0000;
		case 0x8a: // Channel MSB current address register
			if (curchan) return (uint16_t)(curchan->WaveAddr >> 16);
			else return 0x0000;
		case 0x8b: // Channel LSW current address register
			if (curchan) return (uint16_t)(curchan->WaveAddr);
			else return 0x0000;
		case 0x8c: // Channel pan pot register; InterWave enhanced mode: SROI
			if (curchan && gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1)) return (uint16_t)(curchan->IWROff << 4);
			if (curchan) return (uint16_t)(curchan->PanPot << 8);
			else return 0x0800;
		case 0x97: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? ((uint8_t)curchan->IWFreqLFO << 8) : 0); return myGUS.gRegData;
		case 0x98: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? ((uint8_t)curchan->IWVolLFO << 8) : 0); return myGUS.gRegData;
		case 0x9a: if (gus_type == GUS_INTERWAVE) return myGUS.iwLFOBase; return myGUS.gRegData;
		case 0x91: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? ((curchan->IWEffAddr >> 7) & 0x7FFF) : 0); return myGUS.gRegData;
		case 0x92: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? ((curchan->IWEffAddr & 0x7F) << 9) : 0); return myGUS.gRegData;
		case 0x94: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWEffSel << 8) : 0); return myGUS.gRegData;
		case 0x96: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWEffVol << 4) : 0); return myGUS.gRegData;
		case 0x9d: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWEffVolFinal << 4) : 0); return myGUS.gRegData;
		case 0x93: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWLOff << 4) : 0); return myGUS.gRegData;
		case 0x9b: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWROffFinal << 4) : 0x0700); return myGUS.gRegData;
		case 0x9c: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWLOffFinal << 4) : 0); return myGUS.gRegData;
		case 0x8d: // Channel volume control register
			if (curchan) return curchan->ReadRampCtrl() << 8;
			else return 0x0300;
		case 0x9f: // InterWave SVIRI: SVII without clearing the interrupt conditions
			if (gus_type == GUS_INTERWAVE) {
				const uint32_t mask = 1u << myGUS.IRQChan;
				tmpreg = myGUS.IRQChan | 0x20;
				if (!(myGUS.RampIRQ & mask)) tmpreg |= 0x40;
				if (!(myGUS.WaveIRQ & mask)) tmpreg |= 0x80;
				return (uint16_t)(tmpreg << 8);
			}
			return myGUS.gRegData;
		case 0x8f: // General channel IRQ status register
			tmpreg=myGUS.IRQChan|0x20;
			uint32_t mask;
			mask=1u << myGUS.IRQChan;
			if (!(myGUS.RampIRQ & mask)) tmpreg|=0x40;
			if (!(myGUS.WaveIRQ & mask)) tmpreg|=0x80;
			myGUS.RampIRQ&=~mask;
			myGUS.WaveIRQ&=~mask;
			myGUS.IRQStatus&=0x9f;
			CheckVoiceIrq();
			return (uint16_t)(tmpreg << 8);
		case 0x52: if (gus_type == GUS_INTERWAVE) return myGUS.iwLMCFI; return myGUS.gRegData;
		case 0x99: if (gus_type == GUS_INTERWAVE) return (uint16_t)(myGUS.iwSGMI << 8); return myGUS.gRegData;
		case 0x90: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWUpper << 8) : 0); return myGUS.gRegData;
		case 0x95: if (gus_type == GUS_INTERWAVE) return (uint16_t)(((myGUS.iwSGMI & 1) && curchan) ? (curchan->IWMode << 8) : 0x0200); return myGUS.gRegData;
		case 0x53: if (gus_type == GUS_INTERWAVE) return (uint16_t)(myGUS.iwLMCI << 8); return myGUS.gRegData;
		case 0x59: if (gus_type == GUS_INTERWAVE) return (uint16_t)(myGUS.iwCMPTI << 8); return myGUS.gRegData;
		case 0x5b: if (gus_type == GUS_INTERWAVE) return (uint16_t)(myGUS.iwIVERI << 8); return myGUS.gRegData;
		case 0x5c: if (gus_type == GUS_INTERWAVE) return (uint16_t)(myGUS.iwEMUA << 8); return myGUS.gRegData;
		case 0x5d: if (gus_type == GUS_INTERWAVE) return (uint16_t)(myGUS.iwEMUB << 8); return myGUS.gRegData;
		case 0x60: if (gus_type == GUS_INTERWAVE) return (uint16_t)((myGUS.iwEIRQ & 0x83) << 8); return myGUS.gRegData; /* bit 6 Low: 10-bit decode */
		default:
#if LOG_GUS
			LOG_MSG("Read Register num 0x%x", myGUS.gRegSelect);
#endif
			return myGUS.gRegData;
	}
}

static void GUS_TimerEvent(Bitu val) {
	if (!myGUS.timers[val].masked) myGUS.timers[val].reached=true;
	if (myGUS.timers[val].raiseirq) {
		myGUS.IRQStatus|=0x4 << val;
		GUS_CheckIRQ();
	}
	if (myGUS.timers[val].running) 
		PIC_AddEvent(GUS_TimerEvent,myGUS.timers[val].delay,val);
}


/* the number of voices processed and the frame rate, from SAVI (0Eh); the InterWave in enhanced mode
 * (SGMI[0]) always processes all 32 voices at 44.1kHz and SAVI has no effect */
static void GUS_ApplyActiveChannels(void) {
	if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1)) {
		myGUS.ActiveChannels = 32;
		myGUS.basefreq = 44100;
	}
	else {
		myGUS.ActiveChannels = myGUS.ActiveChannelsUser;

		if (gus_type < GUS_INTERWAVE) {
			// GUS MAX behavior seen on real hardware
			if(myGUS.ActiveChannels < 3) myGUS.ActiveChannels += 2;
			if(myGUS.ActiveChannels > 32) myGUS.ActiveChannels = 32;
		}
		else {
			// Interwave PnP behavior seen on real hardware
			if(myGUS.ActiveChannels < 14) myGUS.ActiveChannels = 14;
			if(myGUS.ActiveChannels > 32) myGUS.ActiveChannels = 32;
		}

		myGUS.basefreq = (uint32_t)(0.5 + 1000000.0 / (1.619695497 * (double)(myGUS.ActiveChannels)));
	}

	myGUS.ActiveMask=0xffffffffU >> (32-myGUS.ActiveChannels);

	if (!myGUS.fixed_sample_rate_output)	gus_chan->SetFreq(myGUS.basefreq);
	else					gus_chan->SetFreq(GUS_RATE);

#if LOG_GUS
	LOG_MSG("GUS set to %d channels fixed=%u freq=%luHz", myGUS.ActiveChannels,myGUS.fixed_sample_rate_output,(unsigned long)myGUS.basefreq);
#endif
	for (Bitu i=0;i<myGUS.ActiveChannels;i++) guschan[i]->UpdateWaveRamp();
}

static void ExecuteGlobRegister(void) {
	//	if (myGUS.gRegSelect|1!=0x44) LOG_MSG("write global register %x with %x", myGUS.gRegSelect, myGUS.gRegData);
	switch(myGUS.gRegSelect) {
		case 0x0:  // Channel voice control register
			gus_chan->FillUp();
			if(curchan) curchan->WriteWaveCtrl((uint16_t)myGUS.gRegData>>8);
			break;
		case 0x1:  // Channel frequency control register
			gus_chan->FillUp();
			if(curchan) curchan->WriteWaveFreq(myGUS.gRegData);
			break;
		case 0x2:  // Channel MSW start address register
			if (curchan) {
				uint32_t tmpaddr = (uint32_t)(myGUS.gRegData & ((myGUS.iwSGMI & 1) ? 0x7fff : 0x1fff)) << 16; /* upper 13 bits of integer portion (InterWave enhanced mode: 15, bits 21-7) */
				curchan->WaveStart = (curchan->WaveStart & WAVE_MSWMASK) | tmpaddr;
			}
			break;
		case 0x3:  // Channel LSW start address register
			if(curchan != NULL) {
				uint32_t tmpaddr = (uint32_t)(myGUS.gRegData & 0xffe0); /* lower 7 bits of integer portion, and all 4 bits of fractional portion. bits 4-0 of the incoming 16-bit WORD are not used */
				curchan->WaveStart = (curchan->WaveStart & WAVE_LSWMASK) | tmpaddr;
			}
			break;
		case 0x4:  // Channel MSW end address register
			if(curchan != NULL) {
				uint32_t tmpaddr = (uint32_t)(myGUS.gRegData & ((myGUS.iwSGMI & 1) ? 0x7fff : 0x1fff)) << 16; /* upper 13 bits of integer portion (InterWave enhanced mode: 15, bits 21-7) */
				curchan->WaveEnd = (curchan->WaveEnd & WAVE_MSWMASK) | tmpaddr;
			}
			break;
		case 0x5:  // Channel MSW end address register
			if(curchan != NULL) {
				uint32_t tmpaddr = (uint32_t)(myGUS.gRegData & 0xffe0); /* lower 7 bits of integer portion, and all 4 bits of fractional portion. bits 4-0 of the incoming 16-bit WORD are not used */
				curchan->WaveEnd = (curchan->WaveEnd & WAVE_LSWMASK) | tmpaddr;
			}
			break;
		case 0x6:  // Channel volume ramp rate register
			gus_chan->FillUp();
			if(curchan != NULL) {
				uint8_t tmpdata = (uint16_t)myGUS.gRegData>>8;
				curchan->WriteRampRate(tmpdata);
			}
			break;
		case 0x7:  // Channel volume ramp start register  EEEEMMMM
			if(curchan != NULL) {
				uint8_t tmpdata = (uint16_t)myGUS.gRegData >> 8;
				curchan->RampStart = (uint32_t)(tmpdata << (4+RAMP_FRACT));
			}
			break;
		case 0x8:  // Channel volume ramp end register  EEEEMMMM
			if(curchan != NULL) {
				uint8_t tmpdata = (uint16_t)myGUS.gRegData >> 8;
				curchan->RampEnd = (uint32_t)(tmpdata << (4+RAMP_FRACT));
			}
			break;
		case 0x9:  // Channel current volume register
			gus_chan->FillUp();
			if(curchan != NULL) {
				uint16_t tmpdata = (uint16_t)myGUS.gRegData >> 4;
				curchan->RampVol = (uint32_t)(tmpdata << RAMP_FRACT);
				curchan->UpdateVolumes();
			}
			break;
		case 0xA:  // Channel MSW current address register
			gus_chan->FillUp();
			if(curchan != NULL) {
				uint32_t tmpaddr = (uint32_t)(myGUS.gRegData & ((myGUS.iwSGMI & 1) ? 0x7fff : 0x1fff)) << 16; /* upper 13 bits of integer portion (InterWave enhanced mode: 15, bits 21-7) */
				curchan->WaveAddr = (curchan->WaveAddr & WAVE_MSWMASK) | tmpaddr;
			}
			break;
		case 0xB:  // Channel LSW current address register
			gus_chan->FillUp();
			if(curchan != NULL) {
				uint32_t tmpaddr = (uint32_t)(myGUS.gRegData & 0xffff); /* lower 7 bits of integer portion, and all 9 bits of fractional portion */
				curchan->WaveAddr = (curchan->WaveAddr & WAVE_LSWMASK) | tmpaddr;
			}
			break;
		case 0xC:  // Channel pan pot register; InterWave enhanced mode: SROI bits 15-4 (pan in bits 11-8)
			gus_chan->FillUp();
			if (curchan && gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1)) curchan->IWROff = (uint16_t)((myGUS.gRegData >> 4) & 0xFFF);
			if(curchan) curchan->WritePanPot((uint16_t)myGUS.gRegData>>8);
			break;
		case 0x17:  // InterWave SFLFOI
		case 0x18:  // InterWave SVLFOI
			if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1) && curchan != NULL) {
				gus_chan->FillUp();
				if (myGUS.gRegSelect == 0x17) { curchan->IWFreqLFO = (int8_t)(myGUS.gRegData >> 8); curchan->ApplyWaveFreq(); }
				else { curchan->IWVolLFO = (int8_t)(myGUS.gRegData >> 8); curchan->UpdateVolumes(); }
			}
			break;
		case 0x11:  // InterWave SEAHI: effects address bits 21-7
		case 0x12:  // InterWave SEALI: effects address bits 6-0
		case 0x14:  // InterWave SEASI
		case 0x16:  // InterWave SEVI
		case 0x1D:  // InterWave SEVFI
			if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1) && curchan != NULL) {
				gus_chan->FillUp();
				switch (myGUS.gRegSelect) {
					case 0x11: curchan->IWEffAddr = (curchan->IWEffAddr & 0x7Fu) | ((uint32_t)(myGUS.gRegData & 0x7FFF) << 7u); break;
					case 0x12: curchan->IWEffAddr = (curchan->IWEffAddr & ~0x7Fu) | ((uint32_t)(myGUS.gRegData >> 9) & 0x7Fu); break;
					case 0x14: curchan->IWEffSel = (uint8_t)(myGUS.gRegData >> 8); break;
					case 0x16: curchan->IWEffVol = (uint16_t)(myGUS.gRegData >> 4); break;
					case 0x1D: curchan->IWEffVolFinal = (uint16_t)(myGUS.gRegData >> 4); break;
				}
				curchan->UpdateVolumes();
			}
			break;
		case 0x1A:  // InterWave SLFOBI
			if (gus_type == GUS_INTERWAVE) myGUS.iwLFOBase = (uint16_t)(myGUS.gRegData & 0x3FFF);
			break;
		case 0x13:  // InterWave SLOI
		case 0x1B:  // InterWave SROFI
		case 0x1C:  // InterWave SLOFI
			if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1) && curchan != NULL) {
				const uint16_t v = (uint16_t)((myGUS.gRegData >> 4) & 0xFFF);
				gus_chan->FillUp();
				if (myGUS.gRegSelect == 0x13) curchan->IWLOff = v;
				else if (myGUS.gRegSelect == 0x1B) curchan->IWROffFinal = v;
				else curchan->IWLOffFinal = v;
				curchan->UpdateVolumes();
			}
			break;
		case 0xD:  // Channel volume control register
			gus_chan->FillUp();
			if(curchan) curchan->WriteRampCtrl((uint16_t)myGUS.gRegData>>8);
			break;
		case 0xE:  // Set active channel register
			/* Hack for "Ice Fever" demoscene production:
			 * If the DAC is active (bit 1 of GUS reset is set), ignore writes to this register.
			 * The demo resets the GUS with 14 channels, then after reset changes it to 16 for some reason.
			 * Without this hack, music will sound slowed down and wrong.
			 * As far as I know, real hardware will accept the change immediately and produce the same
			 * slowed down sound music. --J.C. */
			if (ignore_active_channel_write_while_active) {
				if (myGUS.GUS_reset_reg & 0x02/*DAC enable*/) {
					LOG_MSG("GUS: Attempt to change active channel count while DAC active rejected");
					break;
				}
			}

			gus_chan->FillUp();
			myGUS.gRegSelect = myGUS.gRegData>>8;		//JAZZ Jackrabbit seems to assume this?
			myGUS.ActiveChannelsUser = 1+((myGUS.gRegData>>8) & 31); // NTS: The GUS SDK documents this field as bits 5-0, which is wrong, it's bits 4-0. 5-0 would imply 64 channels.

			/* The GUS SDK claims that if a channel count less than 14 is written, then it caps to 14.
			 * That's not true. Perhaps what the SDK is doing, but the actual hardware acts differently.
			 * This implementation is based on what the Gravis Ultrasound MAX actually does with this
			 * register. You can apparently achieve higher than 44.1KHz sample rates by programming less
			 * than 14 channels, and the sample rate scale ramps up appropriately, except that values
			 * 0 and 1 have the same effect as writing 2 and 3. Very useful undocumented behavior!
			 * If Gravis were smart, they would have been able to claim 48KHz sample rates by allowing
			 * less than 14 channels in their SDK! Not sure why they would cap it like that, unless
			 * there are undocumented chipset instabilities with running at higher rates.
			 *
			 * So far only verified on a Gravis Ultrasound MAX.
			 *
			 * Does anyone out there have a Gravis Ultrasound Classic (original 1992 version) they can
			 * test for this behavior?
			 *
			 * NOTED: Gravis Ultrasound Plug & Play (interwave) cards *do* enforce the 14-channel minimum.
			 *        You can write less than 14 channels to this register, but unlike the Classic and Max
			 *        cards they will not run faster than 44.1KHz. */
			GUS_ApplyActiveChannels();
			break;
		case 0x10:  // Undocumented register used in Fast Tracker 2; InterWave SUAI (enhanced mode)
			if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1) && curchan != NULL) {
				gus_chan->FillUp();
				curchan->IWUpper = (uint8_t)((myGUS.gRegData >> 8) & 3);
			}
			break;
		case 0x15:  // InterWave SMSI (enhanced mode)
			if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1) && curchan != NULL) {
				gus_chan->FillUp();
				curchan->IWMode = (uint8_t)((myGUS.gRegData >> 8) & 0xF3);
				curchan->UpdateVolumes(); /* SMSI[5] offset mode */
			}
			break;
		case 0x19:  // InterWave SGMI
			if (gus_type == GUS_INTERWAVE) {
				const uint8_t v = (uint8_t)((myGUS.gRegData >> 8) & 0x03);
				gus_chan->FillUp();
				if ((myGUS.iwSGMI & 1) && !(v & 1)) gus_iw_leave_enhanced();
				const bool modechange = ((myGUS.iwSGMI ^ v) & 1) != 0;
				myGUS.iwSGMI = v;
				if (modechange) {
					GUS_ApplyActiveChannels();
					for (Bitu c=0;c<32;c++) guschan[c]->WriteWaveFreq(guschan[c]->WaveFreq); /* SFCI bit 0 */
				}
			}
			break;
		case 0x41:  // Dma control register
			myGUS.DMAControl &= ~0xFFu; // FIXME: Does writing DMA Control clear the DMA TC IRQ?
			myGUS.DMAControl |= (uint8_t)(myGUS.gRegData>>8);
			GUS_Update_DMA_Event_transfer();
			if (myGUS.DMAControl & 1) GUS_StartDMA();
			else GUS_StopDMA();
			break;
		case 0x42:  // Gravis DRAM DMA address register
			myGUS.dmaAddr = myGUS.gRegData;
			myGUS.dmaAddrOffset = 0;
			break;
		case 0x43:  // LSB Peek/poke DRAM position
			myGUS.gDramAddr = (0xff0000 & myGUS.gDramAddr) | ((uint32_t)myGUS.gRegData);
			break;
		case 0x44:  // MSW Peek/poke DRAM position
			myGUS.gDramAddr = (0xffff & myGUS.gDramAddr) | ((uint32_t)myGUS.gRegData>>8) << 16;
			break;
		case 0x45:  // Timer control register.  Identical in operation to Adlib's timer
			myGUS.TimerControl = (uint8_t)(myGUS.gRegData>>8);
			myGUS.timers[0].raiseirq=(myGUS.TimerControl & 0x04)>0;
			if (!myGUS.timers[0].raiseirq) myGUS.IRQStatus&=~0x04;
			myGUS.timers[1].raiseirq=(myGUS.TimerControl & 0x08)>0;
			if (!myGUS.timers[1].raiseirq) myGUS.IRQStatus&=~0x08;
			if (!(myGUS.TimerControl & 0x20)) myGUS.emuStatus &= ~0x18; // bit 5: capture 2X6/2XC
			if (!(myGUS.TimerControl & 0x02)) myGUS.emuStatus &= ~0x01; // bit 1: capture AdLib data
			GUS_CheckIRQ();
			break;
		case 0x46:  // Timer 1 control
			myGUS.timers[0].value = (uint8_t)(myGUS.gRegData>>8);
			myGUS.timers[0].delay = (0x100 - myGUS.timers[0].value) * 0.080f;
			break;
		case 0x47:  // Timer 2 control
			myGUS.timers[1].value = (uint8_t)(myGUS.gRegData>>8);
			myGUS.timers[1].delay = (0x100 - myGUS.timers[1].value) * 0.320f;
			break;
		case 0x48:  // Sampling frequency
			myGUS.SampFreq = (uint8_t)(myGUS.gRegData>>8);
			break;
		case 0x49:  // DMA sampling control register
			myGUS.SampControl = (uint8_t)(myGUS.gRegData>>8) & 0xbf;
			if (myGUS.DMAControl & 1) GUS_StartDMA();
			else GUS_StopDMA();
			if (myGUS.SampControl & 1) GUS_StartSampling();
			else GUS_StopSampling();
			GUS_CheckIRQ();
			break;
		case 0x4c:  // GUS reset register
			GUSReset();
			break;
		case 0x5b:  // InterWave IVERI: bit 3 makes URCR, UADR and GMCR readable, bit 1 swaps 3X0 and 3X1
			/* bits 7-4 are read-only: Mega-Em detects the InterWave by writing IVERI XOR F2h and expecting
			 * only bit 1 to change */
			if (gus_type == GUS_INTERWAVE) myGUS.iwIVERI = (uint8_t)(0x10 | ((myGUS.gRegData >> 8) & 0x0F));
			break;
		case 0x51:  // InterWave LMSBAI
			if (gus_type == GUS_INTERWAVE) gus_iw_lmsbai_write(myGUS.gRegData);
			break;
		case 0x52:  // InterWave LMCFI (16-bit)
			if (gus_type == GUS_INTERWAVE) myGUS.iwLMCFI = myGUS.gRegData;
			break;
		case 0x53:  // InterWave LMCI
			if (gus_type == GUS_INTERWAVE) myGUS.iwLMCI = (uint8_t)((myGUS.gRegData >> 8) & 0x0F);
			break;
		case 0x59:  // InterWave ICMPTI
			if (gus_type == GUS_INTERWAVE) { myGUS.iwCMPTI = (uint8_t)(myGUS.gRegData >> 8); gus_iw_gp_map(); }
			break;
		case 0x5c:  // InterWave IEMUAI
			if (gus_type == GUS_INTERWAVE) myGUS.iwEMUA = (uint8_t)(myGUS.gRegData >> 8);
			break;
		case 0x5d:  // InterWave IEMUBI
			if (gus_type == GUS_INTERWAVE) myGUS.iwEMUB = (uint8_t)(myGUS.gRegData >> 8);
			break;
		case 0x60:  // InterWave IEIRQI
			if (gus_type == GUS_INTERWAVE) gus_iw_eirq_write((uint8_t)(myGUS.gRegData >> 8));
			break;
		default:
#if LOG_GUS
			LOG_MSG("Unimplemented global register %x -- %x", myGUS.gRegSelect, myGUS.gRegData);
#endif
			break;
	}
	return;
}

/* Gravis Ultrasound ICS-2101 Digitally Controlled Audio Mixer emulation */
/* NTS: This was written and tested only through Ultrasound software and emulation.
 *      I do not have a Gravis Ultrasound card with this type of mixer to test against. --J.C. */
struct gus_ICS2101 {
	public:
		// ICS2101 and how Gravis wired up the input pairs when using it, according to some BSD and Linux kernel sources
		//
		// From the header file:
		//
		//   Register defs for Integrated Circuit Systems, Inc. ICS-2101 mixer
		//   chip, used on Gravis UltraSound cards.
		//
		//   Block diagram:
		//                                    port #
		//                                       0 +----+
		//    Mic in (Right/Left)        -->--->---|    |
		//                                       1 |    |          amp --->---- amp out
		//    Line in (Right/Left)       -->--->---|    |           |
		//                                       2 |    |           |
		//    CD in (Right/Left)         -->--->---|    |--->---+---+----->---- line out
		//                                       3 |    |       |
		//    GF1 Out (Right/Left)       -->--->---|    |       |
		//                                       4 |    |       |
		//    Unused (Right/Left)        -->--->---|    |       |
		//                                         +----+       v
		//                                       ICS 2101       |
		//                                                      |
		//               To GF1 Sample Input ---<---------------+
		//
		//    Master output volume: mixer channel #5
		enum {
			MIC_IN_PORT=0,
			LINE_IN_PORT=1,
			CD_IN_PORT=2,
			GF1_OUT_PORT=3,
			UNUSED_PORT=4,
			MASTER_OUTPUT_PORT=5
		};
	public:
		gus_ICS2101() {
		}
	public:
		void addressWrite(uint8_t addr) {
			addr_attenuator = (addr >> 3) & 7;
			addr_control = addr & 7;
		}
		void dataWrite(uint8_t val) {
			LOG(LOG_MISC,LOG_DEBUG)("GUS ICS-2101 Mixer Data Write val=%02xh to attensel=%u(%s) ctrlsel=%u(%s)",
					(int)val,
					addr_attenuator,attenuatorName(addr_attenuator),
					addr_control,controlName(addr_control));

			if (addr_control & 2) { // attenuator NTS: Only because an existing ICS patch for DOSBox does it this way... does hardware do it this way?
				mixpair[addr_attenuator].setAttenuation(addr_control&1,val);
				mixpair[addr_attenuator].debugPrintMixer(attenuatorName(addr_attenuator));
				updateVolPair(addr_attenuator);
			}
			else if (addr_control & 4) { // pan/balance
				mixpair[addr_attenuator].Panning = val & 0xF;
				// FIXME: Does the panning take effect immediately, or does the chip require the DOS program
				//        to write attenuation again to apply the panning?
			}
			else {
				mixpair[addr_attenuator].setControl(addr_control&1,val);
			}
		}
		const char *attenuatorName(const uint8_t c) const {
			switch (c) {
				case 0:	return "Mic in";
				case 1:	return "Line in";
				case 2:	return "CD in";
				case 3:	return "GF1 out";
				case 4:	return "Pair 5, unused";
				case 5:	return "Master output";
			}

			return "?";
		}
		const char *controlName(const uint8_t c) const {
			switch (c) {
				case 0:	return "Control Left";		// 000
				case 1:	return "Control Right";		// 001
				case 2:	return "Attenuator Left";	// 010
				case 3:	return "Attenuator Right";	// 011
				case 4: case 5:				// 10x
					return "Pan/Balance";
			}

			return "?";
		}
		void updateVolPair(unsigned int pair) {
			if (pair >= MASTER_OUTPUT_PORT) {
				// master volume changes everyone else. do it, through 1 level of recursion.
				for (unsigned int i=0;i < MASTER_OUTPUT_PORT;i++)
					updateVolPair(i);
			}
			else {
				float m[2];

				assert(gus_chan != NULL);

				// copy not just attenuation but modify according to master volume
				for (unsigned int ch=0;ch < 2;ch++) {
					volpair[pair].AttenDb[ch] = mixpair[pair].AttenDb[ch] + mixpair[MASTER_OUTPUT_PORT].AttenDb[ch];
					m[ch] = powf(10.0f,volpair[pair].AttenDb[ch]/20.0f);
				}

				if (pair == GF1_OUT_PORT)
					gus_chan->SetVolume(m[0],m[1]);
			}
		}
	public:
		struct mixcontrol {
			public:
				mixcontrol() {
					Panning = 8;
					Control[0] = 0x01;
					Control[1] = 0x02;
					MapControl[0] = 0x01;
					MapControl[1] = 0x02;
					setAttenuation(0,0x7F); // FIXME: Because we want DOSBox to come up as if ULTRINIT/ULTRAMIX were run to configure the mixer
					setAttenuation(1,0x7F);
				}
			public:
				// gain() taken from an existing patch
				float gain(uint8_t val) {  // in 0-127, out -90 to 0db, min to max
					float gain=(127-val)*-0.5;
					if(val<16) for(int i=0;i<(16-val);i++) gain+=-0.5-.13603*(i+1); // increasing rate of change, based on datasheet graph 
					return gain;
				}
				// end borrow
				void setControl(const unsigned int channel,const uint8_t val) {
					Control[channel] = val;
					updateMapControl();
				}
				void updateMapControl() {
					/* control mode according to Left control register, according to datasheet */
					switch (Control[0]&0xE) {
						case 0: case 2: // normal mode
							MapControl[0] = Control[0]&3;
							MapControl[1] = Control[1]&3;
							break;
						case 4: // stereo (normal or reversed)
							MapControl[0] = (Control[0]&1) ? 1 : 2;	// left -> left or left -> right if swapped
							MapControl[1] = (Control[0]&1) ? 2 : 1; // right -> right or right -> left if swapped
							break;
						case 6: // Mono
							MapControl[0] = 1; // Is this right??
							MapControl[1] = 2; // Is this right??
							break;
						case 8: case 12: // Balance
							MapControl[0] = (Control[0]&1) ? 1 : 2;	// left -> left or left -> right if swapped
							MapControl[1] = (Control[0]&1) ? 2 : 1; // right -> right or right -> left if swapped
							// fixme: Do we update attenuation to reflect panning? or does the ICS chip need the
							// DOS program to write the attenuation registers again for the chip to apply balance/panning?
							break;
						case 10: case 14: // Pan
							MapControl[0] = (Control[0]&1) ? 1 : 2;	// left -> left or left -> right if swapped
							MapControl[1] = (Control[0]&1) ? 2 : 1; // right -> right or right -> left if swapped
							// fixme: Do we update attenuation to reflect panning? or does the ICS chip need the
							// DOS program to write the attenuation registers again for the chip to apply balance/panning?
							break;
					}
				}
				void setAttenuation(const unsigned int channel,const uint8_t val) {
					// FIXME: I am only able to test the "normal" mode since that's the only mode used by Gravis's DOS and Windows drivers.
					//        The code below has not been tested in "Stereo" and "Pan/Balance" mode. If any DOS drivers use it, please direct
					//        me to them so I or anyone else can test! ---J.C.

					if ((Control[0]&0xC) == 0) {
						Attenuation[channel] = val & 0x7F;
						AttenDb[channel] = gain(Attenuation[channel]);
					}
					else {
						// "stereo & balance use left control & gain, copies to right regs" says the Vogons patch I'm studying...
						Attenuation[0] = Attenuation[1] = val & 0x7F;
						AttenDb[0] = gain(Attenuation[0]);
						AttenDb[1] = AttenDb[0];

						// taken from the same Vogons patch, except potential access past array fixed
						if ((Control[0]&0xC) == 8/*Balance/pan mode*/) {
							static const float pan[16+1] = {-9,-9, -8.5, -6.5,-5.5,-4.5, -3.5,-3,-2.5,-2,-1.5,-1,-.5, 0,0,0,0};
							AttenDb[0] += pan[Panning];
							AttenDb[1] += pan[16-Panning];
						}

					}
				}
				void debugPrintMixer(const char *name) {
					LOG(LOG_MISC,LOG_DEBUG)("GUS ICS control '%s': %.3fdB %.3fdB",name,AttenDb[0],AttenDb[1]);
				}
			public:
				uint8_t		Panning;
				uint8_t		Control[2];
				uint8_t		MapControl[2];
				uint8_t		Attenuation[2];		// 0x00-0x7F where 0x00 is mute (max atten) and 0x7F is full volume
				float		AttenDb[2];		// in decibels
		};
		struct volpair {
			public:
				volpair() {
					AttenDb[0] = AttenDb[1] = 0;
				}
			public:
				float		AttenDb[2];
				uint32_t	Fix1616Mult[2] = {};		// linear multiply to apply volume
		};
	public:
		struct mixcontrol	mixpair[8];		// pairs 1-5 and Master
		struct volpair		volpair[5] = {};	// pairs 1-5 scaled by master
		uint8_t			addr_attenuator = 0;	// which attenuator is selected
		uint8_t			addr_control = 0;		// which control is selected
} GUS_ICS2101;

static inline uint8_t read_GF1_mapping_control(const unsigned int ch) {
	return GUS_ICS2101.mixpair[gus_ICS2101::GF1_OUT_PORT].MapControl[ch];
}

static CS4231 gus_max_codec;
static MixerChannel *gus_max_chan = NULL;
static Bitu gus_max_codec_base = 0;
static Bitu gus_max_last_rate = 0;
static bool gus_max_present = false;
static IO_ReadHandleObject gus_max_codec_rh;
static IO_WriteHandleObject gus_max_codec_wh;

/* the board has a codec (gus_max_present: the MAX's CS4231 or the InterWave's own) and decodes it now: the MAX
 * when its 3X6 control register enables it, the InterWave at PCODAR while the audio device is active (the
 * handlers are removed when it is not) */
static bool gus_codec_decoded(void) {
	if (!gus_max_present) return false;
	if (gus_type == GUS_INTERWAVE) return true;
	return (myGUS.gUltraMAXControl & GUSMAX_CTRL_ENABLE) != 0;
}

static Bitu read_gus_cs4231(Bitu port,Bitu iolen) {
	(void)iolen;
	if (!gus_codec_decoded())
		return GUSMAX_OPEN_BUS;
	return gus_max_codec.ReadPort((uint8_t)((port - gus_max_codec_base) & GUSMAX_CODEC_PORT_MASK));
}

static void write_gus_cs4231(Bitu port,Bitu val,Bitu iolen) {
	(void)iolen;
	if (!gus_codec_decoded())
		return;
	gus_max_codec.WritePort((uint8_t)((port - gus_max_codec_base) & GUSMAX_CODEC_PORT_MASK), (uint8_t)val);
	Bitu r = gus_max_codec.SampleRate();
	if (r != gus_max_last_rate && r != 0 && gus_max_chan) {
		gus_max_last_rate = r;
		gus_max_chan->FillUp();
		gus_max_chan->SetFreq(r);
	}
}

static void GUS_MAX_CodecCallBack(Bitu len) {
	if (!gus_max_chan) return;
	if (!len) return;
	if (!gus_codec_decoded() || !gus_max_codec.PlaybackEnabled()) {
		gus_max_chan->AddSilence();
		return;
	}
	if (len * 4 > MIXER_BUFSIZE)
		len = MIXER_BUFSIZE / 4;
	int16_t *buf = (int16_t *)MixTemp;
	gus_max_codec.Generate(buf, len);
	gus_max_chan->AddSamples_s16(len, buf);
}

static void gus_max_map_codec(Bitu addr) {
	gus_max_codec_rh.Uninstall();
	gus_max_codec_wh.Uninstall();
	gus_max_codec_base = addr;
	if (!gus_max_present || addr == 0) return;
	gus_max_codec_rh.Install(addr, read_gus_cs4231, IO_MB, GUSMAX_CODEC_PORTS);
	gus_max_codec_wh.Install(addr, write_gus_cs4231, IO_MB, GUSMAX_CODEC_PORTS);
}

static bool gus_max_codec_port(Bitu port) {
	if (!gus_max_present) return false;
	Bitu p = port & 0x3FF;
	Bitu b = gus_max_codec_base & 0x3FF;
	return p >= b && p < (b + GUSMAX_CODEC_PORTS);
}

static Bitu read_gus(Bitu port,Bitu iolen) {
	uint16_t reg16;

	(void)iolen;//UNUSED
	//	LOG_MSG("read from gus port %x",port);

	/* 12-bit ISA decode (FIXME: Check GUS MAX ISA card to confirm)
	 *
	 * More than 10 bits must be decoded in order for GUS MAX extended registers at 7xx to work */
	port &= 0xFFF;

	/* Except for port 3x4 subdivide 16-bit I/O into two 8-bit reads.
	 * See write_gus() for explanation. */
	if (iolen == 2) {
		if ((port - GUS_BASE) != 0x304) {
			return (read_gus(port,1) & 0xFF) + (read_gus(port+1,1) << 8u);
		}
	}

	/* InterWave IVERI[1], MPU-401 order: data at 3X0, control and status at 3X1 */
	if (gus_type == GUS_INTERWAVE && (myGUS.iwIVERI & 0x02) && ((port - GUS_BASE) == 0x300 || (port - GUS_BASE) == 0x301))
		port ^= 1;

	switch(port - GUS_BASE) {
		case 0x200:
			/* InterWave UMCR reads back (bit 7 reserved); the older boards' Mix Control is write only */
			if (gus_type >= GUS_INTERWAVE) return myGUS.mixControl & 0x7F;
			return 0xff;
		case 0x206:
			if (myGUS.clearTCIfPollingIRQStatus) {
				double t = PIC_FullIndex();

				/* Hack: "Warcraft II" by Blizzard entertainment.
				 *
				 * If you configure the game to use the Gravis Ultrasound for both music and sound, the GUS support code for digital
				 * sound will cause the game to hang if music is playing at the same time within the main menu. The bug is that there
				 * is code (in real mode no less) that polls the IRQ status register (2X6) and handles each IRQ event to clear it,
				 * however there is no condition to handle clearing the DMA Terminal Count IRQ flag. The routine will not terminate
				 * until all bits are cleared, hence, the game hangs after starting a sound effect. Most often, this is visible to
				 * the user as causing the game to hang when you click on a button on the main menu.
				 *
				 * This hack attempts to detect the bug by looking for rapid polling of this register in a short period of time.
				 * If detected, we clear the DMA IRQ flag to help the loop terminate so the game continues to run. */
				if (t < (myGUS.lastIRQStatusPollAt + 0.1/*ms*/)) {
					myGUS.lastIRQStatusPollAt = t;
					myGUS.lastIRQStatusPollRapidCount++;
					if (myGUS.clearTCIfPollingIRQStatus && (myGUS.IRQStatus & 0x80) && myGUS.lastIRQStatusPollRapidCount >= 500) {
						LOG(LOG_MISC,LOG_DEBUG)("GUS: Clearing DMA TC IRQ status, DOS application appears to be stuck");
						myGUS.lastIRQStatusPollRapidCount = 0;
						myGUS.lastIRQStatusPollAt = t;
						myGUS.IRQStatus &= 0x7F;
						GUS_CheckIRQ();
					}
				}
				else {
					myGUS.lastIRQStatusPollAt = t;
					myGUS.lastIRQStatusPollRapidCount = 0;
				}
			}

			/* NTS: Contrary to some false impressions, GUS hardware does not report "one at a time", it really is a bitmask.
			 *      I had the funny idea you read this register "one at a time" just like reading the IRQ reason bits of the RS-232 port --J.C. */
			return GUS_EffectiveIRQStatus() | GUS_MidiIRQStatus() | GUS_EmulationIRQStatus();
		case 0x208:
			if (myGUS.TimerControl & 0x01) return myGUS.sb2xa; // AdLib status as left by SBOS
			uint8_t tmptime;
			tmptime = myGUS.emuStatus & 0x19; // which capture fired, for the SBOS NMI handler
			if (myGUS.timers[0].reached) tmptime |= (1 << 6);
			if (myGUS.timers[1].reached) tmptime |= (1 << 5);
			if (tmptime & 0x60) tmptime |= (1 << 7);
			if (myGUS.IRQStatus & 0x04) tmptime|=(1 << 2);
			if (myGUS.IRQStatus & 0x08) tmptime|=(1 << 1);
			return tmptime;
		case 0x209:
			myGUS.emuStatus &= ~0x01;
			return myGUS.emuData;
		case 0x20a:
			return adlib_commandreg;
		case 0x20c:
			tmptime = myGUS.sb2xc;
			/* InterWave URCR[5]: bit 7 toggles with each read. SBOS sets it so the emulated DSP write
			 * status alternates between busy and ready */
			if ((gus_type >= GUS_MAX || gus_ics_mixer) && (myGUS.gRegControl & 0x20))
				myGUS.sb2xc ^= 0x80;
			return tmptime;
		case 0x20b:
			/* InterWave: UICI and UDCI read back */
			if (gus_type == GUS_INTERWAVE) {
				switch (myGUS.gRegControl & 7) {
					case 0: return (myGUS.mixControl & 0x40) ? myGUS.iwUICI : myGUS.iwUDCI;
					case 1: return myGUS.iwGPIn[0];	/* back door: what the application wrote */
					case 2: return myGUS.iwGPIn[1];
					case 3: return myGUS.iwGPA[0];
					case 4: return myGUS.iwGPA[1];
					case 6: return 0x06;	/* UJMPI: MIDI and joystick enabled */
				}
			}
			return 0xff;
		case 0x20e:
			/* InterWave URCR[7]: a read of 2XE raises the Sound Blaster interrupt and sets USRR[7].
			 * SBOS uses it to hand out the second byte of the DSP version */
			if ((gus_type >= GUS_MAX || gus_ics_mixer) && (myGUS.gRegControl & 0x80)) {
				myGUS.regStatus |= 0x80;
				GUS_EmulationEvent();
			}
			return myGUS.sb2xe;
		case 0x20f:
			/* InterWave USRR. 02h is what a real GUS MAX returns; bit 7 is the 2XE read interrupt */
			if (gus_type == GUS_INTERWAVE && (myGUS.iwIVERI & 0x08))
				return myGUS.gRegControl;
			if (gus_type >= GUS_MAX || gus_ics_mixer)
				return 0x02 | myGUS.regStatus;
			return ~0ul; // should not happen
		case 0x300:
			return myGUS.midiStatus;
		case 0x301:
			if (gus_type == GUS_INTERWAVE && (myGUS.iwEMUA & 0x80)) return myGUS.midiData; /* IEMUAI[7]: read ignored internally */
			myGUS.midiStatus &= ~0x01;
			GUS_MidiCheckIRQ();
			return myGUS.midiData;
		case 0x302:
			return myGUS.gRegSelectData;
		case 0x303:
			return myGUS.gRegSelectData;
		case 0x304:
			if (gus_type == GUS_INTERWAVE && myGUS.gRegSelect == 0x51) {
				if (iolen == 2) return gus_iw_lmsbai_read();
				return (uint16_t)((gus_iw_mem_byte(myGUS.gDramAddr & 0xFFFFFEu,(myGUS.iwLMCI & 0x02) != 0)) & 0xFF); /* low byte, no access yet */
			}
			if (iolen==2) reg16 = ExecuteReadRegister() & 0xffff;
			else reg16 = ExecuteReadRegister() & 0xff;

			if (gus_type < GUS_INTERWAVE) // Versions prior to the Interwave will reflect last I/O to 3X2-3X5 when read back from 3X3
				myGUS.gRegSelectData = reg16 & 0xFF;

			return reg16;
		case 0x305:
			if (gus_type == GUS_INTERWAVE && myGUS.gRegSelect == 0x51) return gus_iw_lmsbai_read() >> 8;
			reg16 = ExecuteReadRegister() >> 8;

			if (gus_type < GUS_INTERWAVE) // Versions prior to the Interwave will reflect last I/O to 3X2-3X5 when read back from 3X3
				myGUS.gRegSelectData = reg16 & 0xFF;

			return reg16;
		case 0x307:
			if (gus_type == GUS_INTERWAVE && (myGUS.iwLMCI & 0x03)) {
				uint8_t v;
				if (myGUS.iwLMCI & 0x02) v = gus_iw_rom_byte(myGUS.gDramAddr);
				else v = ((myGUS.gDramAddr & myGUS.gDramAddrMask) < myGUS.memsize) ? myGUS.GUSRam[myGUS.gDramAddr & myGUS.gDramAddrMask] : 0;
				if (myGUS.iwLMCI & 0x01) myGUS.gDramAddr = (myGUS.gDramAddr + 1u) & 0xFFFFFFu;
				return v;
			}
			if (warn_out_of_bounds_dram_access && myGUS.gDramAddr >= myGUS.memsize)
				LOG(LOG_MISC,LOG_WARN)("GUS: out of bounds DRAM read %x",(unsigned int)myGUS.gDramAddr);

			if((myGUS.gDramAddr & myGUS.gDramAddrMask) < myGUS.memsize)
				return myGUS.GUSRam[myGUS.gDramAddr & myGUS.gDramAddrMask];
			else
				return 0;
		case 0x306:
		case 0x706:
			if (gus_type == GUS_MAX) {
				return GUSMAX_REV_ID;
			}
			else if (gus_type >= GUS_MAX)
				return 0x0B;
			else if (gus_ics_mixer)
				return 0x06; /* revision 3.7+ with ICS-2101 mixer */
			else
				return 0xFF;
			break;
		default:
#if LOG_GUS
			LOG_MSG("Read GUS at port 0x%x", port);
#endif
			break;
	}

	return 0xff;
}


static void write_gus(Bitu port,Bitu val,Bitu iolen) {
	//	LOG_MSG("Write gus port %x val %x",port,val);

	/* 12-bit ISA decode (FIXME: Check GUS MAX ISA card to confirm)
	 *
	 * More than 10 bits must be decoded in order for GUS MAX extended registers at 7xx to work */
	port &= 0xFFF;

	/* Ok, so get this: There's a demoscene entry, 1997 demo "Atlantis, Deep Like A Sea", with code
	 * that does a 16-bit I/O write to port 3x2. Why? Well, if you notice how this switch statement
	 * is done, and how DOSBox SVN registers I/O ports, most of these I/O ports are meant for 8-bit
	 * I/O access. The only exception to that is port 3x4 which allows writing 16 bits to a GF1
	 * register. So what happens if you do a 16-bit write to port 3x2?
	 *
	 * If the demo's behavior is any indication, the 16-bit write is handled like two 8-bit writes.
	 * The lower 8 bits go to port 3x2, the upper to 3x3. If you look at the register map, that's
	 * one 16-bit I/O write that writes both gCurChannel (current channel) and gRegSelect (current
	 * selected register) in one I/O cycle.
	 *
	 * If we do not split the I/O up as described, then the demo makes no sound except for popping
	 * noises because none of the voices are playing anything or moving at all.
	 *
	 * This trick happens to work in DOSBox SVN (and produce audible music) because DOSBox SVN GUS
	 * emulation installs I/O handlers only for bytewise (IO_MB) I/O, which then forces I/O emulation
	 * to subdivide the 16-bit I/O into two 8-bit I/O calls. The only exception is IO_MB|IO_MW for
	 * port 3x4 (gRegData and execute register).
	 *
	 * Demo link: [https://files.scene.org/get/mirrors/hornet/demos/1997/a/atl-mnsn.zip] */
	if (iolen == 2) {
		if ((port - GUS_BASE) != 0x304) {
			write_gus(port,  val&0xFF,1);
			write_gus(port+1,val>>8,  1);
			return;
		}
	}

	/* the 2XB latches are written only while every write since the 2X0 write went to 2XB: SBOS writes
	 * 2X0, then the DMA latch twice (41h, C1h), and counts on both reaching the latch. Writes to other
	 * devices in between, which the real lockout also sees, are not seen here. */
	if ((port - GUS_BASE) != 0x200 && (port - GUS_BASE) != 0x20b)
		myGUS.ChangeIRQDMA = false;

	/* InterWave IVERI[1], MPU-401 order: data at 3X0, control and status at 3X1 */
	if (gus_type == GUS_INTERWAVE && (myGUS.iwIVERI & 0x02) && ((port - GUS_BASE) == 0x300 || (port - GUS_BASE) == 0x301))
		port ^= 1;

	switch(port - GUS_BASE) {
		case 0x200:
			/* the 2XF register selection stays: SBOS selects register 5, then writes 2X0 and 2XB */
			myGUS.mixControl = (uint8_t)val;
			myGUS.ChangeIRQDMA = true;
			return;
		case 0x206: // Sound Blaster DSP reset at the GUS base
			myGUS.emuStatus |= 0x08;
			if (myGUS.TimerControl & 0x20) GUS_EmulationEvent();
			break;
		case 0x208:
			adlib_commandreg = (uint8_t)val;
			break;
		case 0x209:
			/* timer control only with AdLib register 4 selected; anything else is AdLib data for SBOS */
			if ((myGUS.TimerControl & 0x01) || adlib_commandreg != 4) {
				myGUS.emuData = (uint8_t)val;
				myGUS.emuStatus |= 0x01;
				if (myGUS.TimerControl & 0x02) GUS_EmulationEvent();
				break;
			}
			if (val & 0x80) {
				myGUS.timers[0].reached=false;
				myGUS.timers[1].reached=false;
				return;
			}
			myGUS.timers[0].masked=(val & 0x40)>0;
			myGUS.timers[1].masked=(val & 0x20)>0;
			if (val & 0x1) {
				if (!myGUS.timers[0].running) {
					PIC_AddEvent(GUS_TimerEvent,myGUS.timers[0].delay,0);
					myGUS.timers[0].running=true;
				}
			} else myGUS.timers[0].running=false;
			if (val & 0x2) {
				if (!myGUS.timers[1].running) {
					PIC_AddEvent(GUS_TimerEvent,myGUS.timers[1].delay,1);
					myGUS.timers[1].running=true;
				}
			} else myGUS.timers[1].running=false;
			break;
		case 0x20a:
			myGUS.sb2xa = (uint8_t)val;
			break;
		case 0x20c: // Sound Blaster DSP write at the GUS base
			myGUS.emuStatus |= 0x10;
			myGUS.sb2xc = (uint8_t)val;
			if (myGUS.TimerControl & 0x20) GUS_EmulationEvent();
			break;
		case 0x20d:
			myGUS.sb2xc = (uint8_t)val;
			break;
		case 0x20e:
			myGUS.sb2xe = (uint8_t)val;
			break;
		case 0x20b:
			if (!myGUS.ChangeIRQDMA) break;

			if ((myGUS.gRegControl & 7) == 6) {
				/* Jumper register:
				 *
				 * 7: reserved
				 * 6: reserved
				 * 5: reserved
				 * 4: reserved
				 * 3: reserved
				 * 2: enable joystick port decode
				 * 1: enable midi port address decode
				 * 0: reserved */
				/* TODO: */
				LOG(LOG_MISC,LOG_DEBUG)("GUS: DOS application wrote to 2XB register control number 0x06 (Jumper) val=%02xh",(int)val);
			}
			else if (gus_type == GUS_INTERWAVE && (myGUS.gRegControl & 7) >= 1 && (myGUS.gRegControl & 7) <= 4) {
				const unsigned r = myGUS.gRegControl & 7;
				if (r <= 2) {
					/* back door: what the application reads at the emulation address. A write to UGP1I OUT
					 * also sets the DSR and DRR flags (bits 7 and 6) */
					myGUS.iwGPOut[r - 1] = (uint8_t)val;
					if (r == 1) {
						myGUS.iwDSR = (uint8_t)(val & 0x80);
						myGUS.iwDRR = (uint8_t)(val & 0x40);
					}
				}
				else {
					myGUS.iwGPA[r - 3] = (uint8_t)val;
					gus_iw_gp_map();
				}
			}
			else if ((myGUS.gRegControl & 7) == 5) {
				/* "Write a 0 to clear IRQs on power-up" (SDK). InterWave UCLRII: any write clears the
				 * interrupts reported in USRR (2XF read) */
				myGUS.regStatus = 0;
			}
			else if ((myGUS.gRegControl & 7) == 0) {
				if (gus_type == GUS_INTERWAVE) {
					if (myGUS.mixControl & 0x40) myGUS.iwUICI = (uint8_t)val;
					else myGUS.iwUDCI = (uint8_t)val;
				}
				if (myGUS.mixControl & 0x40) {
					// GUS SDK: IRQ Control Register
					//     Channel 1 GF1 IRQ selector (bits 2-0)
					//       0=reserved, do not use
					//       1=IRQ2
					//       2=IRQ5
					//       3=IRQ3
					//       4=IRQ7
					//       5=IRQ11
					//       6=IRQ12
					//       7=IRQ15
					//     Channel 2 MIDI IRQ selector (bits 5-3)
					//       0=no interrupt
					//       1=IRQ2
					//       2=IRQ5
					//       3=IRQ3
					//       4=IRQ7
					//       5=IRQ11
					//       6=IRQ12
					//       7=IRQ15
					//     Combine both IRQs using channel 1 (bit 6)
					//     Reserved (bit 7) <- undocumented: Sound Blaster/AdLib captures raise an NMI (SBOS, MEGA-EM)
					//
					//     InterWave Programmer's Guide, UICI: bit 7 "AdLib-Sound Blaster to NMI", bit 6 "Combine
					//     Interrupt Channels". With bit 6 set, the channel 2 field still names a line: the one
					//     the DMA latch's Extra Interrupt bit drives (see below).
					//
					//     "If both channels are sharing an IRQ, channel 2's IRQ must be set to 0 and turn on bit 6. A
					//      bus conflict will occur if both latches are programmed with the same IRQ #."
					if (irqtable[val & 0x7] != 0)
						myGUS.irq1 = irqtable[val & 0x7];

					myGUS.nmiEnable = (val & 0x80) != 0;

					myGUS.irqExtra = (val & 0x40) ? irqtable[(val >> 3) & 0x7] : 0;

					if (val & 0x40) // "Combine both IRQs"
						myGUS.irq2 = myGUS.irq1;
					else if (((val >> 3) & 7) != 0)
						myGUS.irq2 = irqtable[(val >> 3) & 0x7];

					LOG(LOG_MISC,LOG_DEBUG)("GUS IRQ reprogrammed: GF1 IRQ %d, MIDI IRQ %d",(int)myGUS.irq1,(int)myGUS.irq2);

					if (gus_max_present)
						gus_max_codec.SetIRQ(myGUS.irq1);

					gus_warn_irq_conflict = (!(val & 0x40) && (val & 7) == ((val >> 3) & 7));
				} else {
					// GUS SDK: DMA Control Register
					//     Channel 1 (bits 2-0)
					//       0=NO DMA
					//       1=DMA1
					//       2=DMA3
					//       3=DMA5
					//       4=DMA6
					//       5=DMA7
					//       6=?
					//       7=?
					//     Channel 2 (bits 5-3)
					//       0=NO DMA
					//       1=DMA1
					//       2=DMA3
					//       3=DMA5
					//       4=DMA6
					//       5=DMA7
					//       6=?
					//       7=?
					//     Combine both DMA channels using channel 1 (bit 6)
					//     Reserved (bit 7) <- InterWave Programmer's Guide, UDCI bit 7 "Extra Interrupt": "When
					//         both interrupt sources are combined through the Combine Interrupt Channels field of
					//         the Interrupt Control register (UICI[6]), setting this bit High drives the IRQ line
					//         selected by the Channel 2 IRQ Selection field". SBOS raises the emulated Sound
					//         Blaster IRQ this way (DMA latch writes 41h/C1h) when it is not the GF1 IRQ.
					//
					//     "If both channels are sharing an DMA, channel 2's DMA must be set to 0 and turn on bit 6. A
					//      bus conflict will occur if both latches are programmed with the same DMA #."

					// NTS: This emulation does not use the second DMA channel... yet... which is why we do not bother
					//      unregistering and reregistering the second DMA channel.

					/* the Extra Interrupt: SBOS sometimes sets it and clears it again a few instructions later,
					 * with interrupts disabled, so the rising edge is taken as a request the PIC keeps (lowering
					 * the line would take the request back before the CPU could see it) */
					{
						const bool extra = (val & 0x80) != 0;
						if (extra && !myGUS.extraIRQ && myGUS.irqExtra != 0) {
							PIC_DeActivateIRQ(myGUS.irqExtra);
							PIC_ActivateIRQ(myGUS.irqExtra);
						}
						myGUS.extraIRQ = extra;
					}

					GetDMAChannel(myGUS.dma1)->Register_Callback(nullptr); // FIXME: On DMA conflict this could mean kicking other devices off!

					// NTS: Contrary to an earlier commit, DMA channel 0 is not a valid choice
					if (dmatable[val & 0x7] != 0)
						myGUS.dma1 = dmatable[val & 0x7];

					if (val & 0x40) // "Combine both DMA channels"
						myGUS.dma2 = myGUS.dma1;
					else if (dmatable[(val >> 3) & 0x7] != 0)
						myGUS.dma2 = dmatable[(val >> 3) & 0x7];

					GetDMAChannel(myGUS.dma1)->Register_Callback(GUS_DMA_Callback);

					LOG(LOG_MISC,LOG_DEBUG)("GUS DMA reprogrammed: DMA1 %d, DMA2 %d",(int)myGUS.dma1,(int)myGUS.dma2);

					if (gus_max_present) {
						/* as the Linux gusmax driver wires it: the codec plays on DMA 2 and records on DMA 1 */
						gus_max_codec.SetPlaybackDMA(myGUS.dma2);
						gus_max_codec.SetCaptureDMA(myGUS.dma1);
					}

					// NTS: The Windows 3.1 Gravis Ultrasound drivers will program the same DMA channel into both without setting the "combining" bit,
					//      even though their own SDK says not to, when Windows starts up. But it then immediately reprograms it normally, so no bus
					//      conflicts actually occur. Strange.
					gus_warn_dma_conflict = (!(val & 0x40) && (val & 7) == ((val >> 3) & 7));
				}
			}
			else {
				LOG(LOG_MISC,LOG_DEBUG)("GUS warning: Port 2XB register control %02xh written (unknown control reg) val=%02xh",(int)myGUS.gRegControl,(int)val);
			}
			break;
		case 0x20f:
			if (gus_type >= GUS_MAX || gus_ics_mixer) {
				const bool gp = ((myGUS.gRegControl ^ val) & 0x40) != 0;
				myGUS.gRegControl = val;
				myGUS.ChangeIRQDMA = true;
				if (gp && gus_type == GUS_INTERWAVE) gus_iw_gp_map(); /* URCR[6]: general purpose register access */
			}
			break;
		case 0x300:
			if (gus_type == GUS_INTERWAVE && (myGUS.iwEMUA & 0x04)) break; /* IEMUAI[2]: GMCR writes ignored */
			if ((val & 3) == 3) { // master reset
				PIC_RemoveEvents(GUS_MidiTxDone);
				myGUS.midiStatus = 0;
			}
			else if ((myGUS.midiControl & 3) == 3) {
				myGUS.midiStatus |= 0x02; // out of reset, transmit register empty
			}
			myGUS.midiControl = (uint8_t)val;
			GUS_MidiCheckIRQ();
			break;
		case 0x301:
			if (gus_type == GUS_INTERWAVE && (myGUS.iwEMUA & 0x08)) break; /* IEMUAI[3]: GMTDR writes ignored */
			if ((myGUS.midiControl & 3) == 3) break;
			myGUS.midiStatus &= ~0x02;
			GUS_MidiCheckIRQ();
			PIC_AddEvent(GUS_MidiTxDone,0.32,val);
			break;
		case 0x302:
			myGUS.gCurChannel = val & 31;
			if (gus_type < GUS_INTERWAVE) // Versions prior to the Interwave will reflect last I/O to 3X2-3X5 when read back from 3X3
				myGUS.gRegSelectData = (uint8_t)val;

			curchan = guschan[myGUS.gCurChannel];
			break;
		case 0x303:
			myGUS.gRegSelect = myGUS.gRegSelectData = (uint8_t)val;
			myGUS.gRegData = 0;
			break;
		case 0x304:
			if (iolen==2) {
				if (gus_type < GUS_INTERWAVE) // Versions prior to the Interwave will reflect last I/O to 3X2-3X5 when read back from 3X3
					myGUS.gRegSelectData = val & 0xFF;

				myGUS.gRegData=(uint16_t)val;
				ExecuteGlobRegister();
			} else {
				if (gus_type < GUS_INTERWAVE) // Versions prior to the Interwave will reflect last I/O to 3X2-3X5 when read back from 3X3
					myGUS.gRegSelectData = val;

				myGUS.gRegData = (uint16_t)val;
			}
			break;
		case 0x305:
			if (gus_type < GUS_INTERWAVE) // Versions prior to the Interwave will reflect last I/O to 3X2-3X5 when read back from 3X3
				myGUS.gRegSelectData = val;

			myGUS.gRegData = (uint16_t)((0x00ff & myGUS.gRegData) | val << 8);
			ExecuteGlobRegister();
			break;
		case 0x307:
			if (gus_type == GUS_INTERWAVE && (myGUS.iwLMCI & 0x03)) {
				/* ROM cycles write nothing */
				if (!(myGUS.iwLMCI & 0x02) && (myGUS.gDramAddr & myGUS.gDramAddrMask) < myGUS.memsize)
					myGUS.GUSRam[myGUS.gDramAddr & myGUS.gDramAddrMask] = (uint8_t)val;
				if (myGUS.iwLMCI & 0x01) myGUS.gDramAddr = (myGUS.gDramAddr + 1u) & 0xFFFFFFu;
				break;
			}
			if (warn_out_of_bounds_dram_access && myGUS.gDramAddr >= myGUS.memsize)
				LOG(LOG_MISC,LOG_WARN)("GUS: out of bounds DRAM write %x val %x",(unsigned int)myGUS.gDramAddr,(unsigned int)val & 0xffu);

			if ((myGUS.gDramAddr & myGUS.gDramAddrMask) < myGUS.memsize)
				myGUS.GUSRam[myGUS.gDramAddr & myGUS.gDramAddrMask] = (uint8_t)val;

			break;
		case 0x306:
		case 0x706:
			if (gus_type == GUS_MAX) {
				uint8_t v = (uint8_t)val;
				if (myGUS.dma1 >= GUSMAX_DMA16_MIN)
					v |= GUSMAX_CTRL_DMA1_16;
				if (myGUS.dma2 >= GUSMAX_DMA16_MIN)
					v |= GUSMAX_CTRL_DMA2_16;
				myGUS.gUltraMAXControl = v;
				if (v & GUSMAX_CTRL_ENABLE)
					gus_max_map_codec(GUSMAX_RELOC_BASE | ((Bitu)(v & GUSMAX_RELOC_NIBBLE) << GUSMAX_RELOC_SHIFT));
			}
			else if (gus_type >= GUS_MAX) {
				myGUS.gUltraMAXControl = val;
			}
			else if (gus_ics_mixer) {
				if ((port - GUS_BASE) == 0x306)
					GUS_ICS2101.dataWrite(val&0xFF);
				else if ((port - GUS_BASE) == 0x706)
					GUS_ICS2101.addressWrite(val&0xFF);
			}
			break;
		default:
#if LOG_GUS
			LOG_MSG("Write GUS at port 0x%x with %x", port, val);
#endif
			break;
	}
}

/* The GF1 also decodes AdLib ports 388h/389h as aliases of 2X8h/2X9h (the 4.11 install disk's CARDCHK.EXE and SBOS rely on it).
 * Called by whoever owns those ports: the OPL emulation, or the Sound Blaster code when there is none. */
void GUS_AdLibWrite(Bitu port,uint8_t val) {
	if (myGUS.GUSRam == NULL) return; // no GUS
	write_gus(GUS_BASE + 0x208 + (port & 1),val,1);
}

/* 388h read with no OPL: answered only while SBOS emulates an AdLib (45h bits 0-1), so a bare GUS does not pass AdLib detection.
 * 389h reads as 2X9h, the data the program last wrote to the AdLib data port: InterWave IWSBOS 1.43 reads the captured
 * byte there (and the register index at 2XAh); before, every byte it captured read as FFh and its FM emulation played
 * every operator at full attenuation. */
uint8_t GUS_AdLibRead(Bitu port) {
	if (myGUS.GUSRam == NULL) return 0xff;
	if (port & 1) return (uint8_t)read_gus(GUS_BASE + 0x209,1);
	if (!(myGUS.TimerControl & 0x03)) return 0xff;
	return (uint8_t)read_gus(GUS_BASE + 0x208,1);
}

static Bitu GUS_Master_Clock = 617400; /* NOTE: This is 1000000Hz / 1.619695497. Seems to be a common base rate within the hardware. */
static Bitu GUS_DMA_Event_transfer = 16; /* DMA words (8 or 16-bit) per interval */
static Bitu GUS_DMA_Events_per_sec = 44100 / 4; /* cheat a little, to improve emulation performance */
static double GUS_DMA_Event_interval = 1000.0 / GUS_DMA_Events_per_sec;
static double GUS_DMA_Event_interval_init = 1000.0 / 44100;
static bool GUS_DMA_Active = false;

void GUS_Update_DMA_Event_transfer() {
	/* NTS: From the GUS SDK, bits 3-4 of DMA Control divide the ISA DMA transfer rate down from "approx 650KHz".
	 *      Bits 3-4 are documented as "DMA Rate divisor" */
	GUS_DMA_Event_transfer = GUS_Master_Clock / GUS_DMA_Events_per_sec / (Bitu)(((Bitu)(myGUS.DMAControl >> 3u) & 3u) + 1u);
	GUS_DMA_Event_transfer &= ~1u; /* make sure it's word aligned in case of 16-bit PCM */
	if (GUS_DMA_Event_transfer == 0) GUS_DMA_Event_transfer = 2;
}

void GUS_DMA_Event_Transfer(DmaChannel *chan,Bitu dmawords) {
	Bitu dmaaddr = (Bitu)(myGUS.dmaAddr << 4ul) + (Bitu)myGUS.dmaAddrOffset;
	Bitu dmalimit = myGUS.memsize;
	unsigned int docount = 0;
	unsigned int step = 0;
	bool dma16xlate;
	Bitu holdAddr;

	// FIXME: What does the GUS do if the DMA address goes beyond the end of memory?

	/* is this a DMA transfer where the GUS memory address is to be translated for 16-bit PCM?
	 * Note that there is plenty of code out there that transfers 16-bit PCM with 8-bit DMA,
	 * and such transfers DO NOT involve the memory address translation.
	 *
	 * MODE    XLATE?    NOTE
	 * 0x00    NO        8-bit PCM, 8-bit DMA (Most DOS programs)
	 * 0x04    DEPENDS   8-bit PCM, 16-bit DMA (Star Control II, see comments below)
	 * 0x40    NO        16-bit PCM, 8-bit DMA (Windows 3.1, Quake, for 16-bit PCM over 8-bit DMA)
	 * 0x44    YES       16-bit PCM, 16-bit DMA (Windows 3.1, Quake, for 16-bit PCM over 16-bit DMA)
	 *
	 * Mode 0x04 is marked DEPENDS. It DEPENDS on whether the assigned DMA channel is 8-bit (NO) or 16-bit (YES).
	 * Mode 0x04 does not appear to be used by any other DOS application or Windows drivers, only by an erratic
	 * bug in Star Control II. FIXME: But, what does REAL hardware do? Drag out the old Pentium 100MHz with the
	 * GUS classic and test! --J.C.
	 *
	 * Star Control II has a bug where, if the GUS DMA channel is 8-bit (DMA channel 0-3), it will upload
	 * it's samples to GUS RAM, one DMA transfer per sample, and sometimes set bit 2. Setting bit 2 incorrectly
	 * tells the GUS it's a 16-bit wide DMA transfer when the DMA channel is 8-bit. But, if the DMA channel is
	 * 16-bit (DMA channel 5-7), Star Control II will correctly set bit 2 in all cases and samples will
	 * transfer correctly to GUS RAM.
	 * */

	/* FIXME: So, if the GUS DMA channel is 8-bit and Star Control II writes mode 0x04 (8-bit PCM, 16-bit DMA), what does the GF1 do?
	 *        I'm guessing so far that something happens within the GF1 to transfer as 8-bit anyway, clearly the developers of Star Control II
	 *        did not hear any audible sign that an invalid DMA control was being used. Perhaps the hardware engineers of the GF1 figured
	 *        out that case and put something in the silicon to ignore the invalid DMA control state. I won't have any answers until
	 *        I pull out an old Pentium box with a GUS classic and check. --J.C.
	 *
	 *        DMA transfers noted by Star Control II that are the reason for this hack (gusdma=1):
	 *
	 *        LOG:  157098507 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157098507 DEBUG MISC:GUS DMA transfer 1981 bytes, GUS RAM address 0x0 8-bit DMA 8-bit PCM (ctrl=0x21)
	 *        LOG:  157098507 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157100331 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157100331 DEBUG MISC:GUS DMA transfer 912 bytes, GUS RAM address 0x7c0 8-bit DMA 8-bit PCM (ctrl=0x21)
	 *        LOG:  157100331 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157100470 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x25
	 *        LOG:  157100470 DEBUG MISC:GUS DMA transfer 1053 bytes, GUS RAM address 0xb50 16-bit DMA 8-bit PCM (ctrl=0x25)    <-- What?
	 *        LOG:  157100470 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x25
	 *        LOG:  157102251 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157102251 DEBUG MISC:GUS DMA transfer 1597 bytes, GUS RAM address 0xf80 8-bit DMA 8-bit PCM (ctrl=0x21)
	 *        LOG:  157102251 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157104064 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *        LOG:  157104064 DEBUG MISC:GUS DMA transfer 2413 bytes, GUS RAM address 0x15c0 8-bit DMA 8-bit PCM (ctrl=0x21)
	 *        LOG:  157104064 DEBUG MISC:GUS DMA: terminal count reached. DMAControl=0x21
	 *
	 *        (end list)
	 *
	 *        Noted: Prior to this hack, the samples played by Star Control II sounded more random and often involved leftover
	 *               sample data in GUS RAM, where with this fix, the music now sounds identical to what is played when using
	 *               it's Sound Blaster support. */
	if (myGUS.dma1 < 4/*8-bit DMA channel*/ && (myGUS.DMAControl & 0x44) == 0x04/*8-bit PCM, 16-bit DMA*/)
		dma16xlate = false; /* Star Control II hack: 8-bit PCM, 8-bit DMA, ignore the bit that says it's 16-bit wide */
	else
		dma16xlate = (myGUS.DMAControl & 0x4) ? true : false;

	if (dma16xlate) {
		// 16-bit wide DMA. The GUS SDK specifically mentions that 16-bit DMA is translated
		// to GUS RAM the same way you translate the play pointer. Eugh. But this allows
		// older demos to work properly even if you set the GUS DMA to a 16-bit channel (5)
		// instead of the usual 8-bit channel (1).
		holdAddr = dmaaddr & 0xc0000L;
		dmaaddr = dmaaddr & 0x1ffffL;
		dmaaddr = dmaaddr << 1;
		dmaaddr = (holdAddr | dmaaddr);
		dmalimit = ((dmaaddr & 0xc0000L) | 0x3FFFFL) + 1;
	}

	if (dmaaddr < dmalimit)
		docount = (unsigned int)(dmalimit - dmaaddr);

	docount /= (chan->DMA16+1u);
	if (docount > (chan->currcnt+1u)) docount = chan->currcnt+1u;
	if ((Bitu)docount > dmawords) docount = dmawords;

	// hack: some programs especially Gravis Ultrasound MIDI playback like to upload by DMA but never clear the DMA TC flag on the DMA controller.
	bool saved_tcount = chan->tcount;
	chan->tcount = false;

	if (docount > 0) {
		if ((myGUS.DMAControl & 0x2) == 0) {
			Bitu read=(Bitu)chan->Read((Bitu)docount,&myGUS.GUSRam[dmaaddr]);
			//Check for 16 or 8bit channel
			read*=(chan->DMA16+1u);
			if((myGUS.DMAControl & 0x80) != 0) {
				//Invert the MSB to convert twos complement form
				Bitu i;
				if((myGUS.DMAControl & 0x40) == 0) {
					// 8-bit data
					for(i=dmaaddr;i<(dmaaddr+read);i++) myGUS.GUSRam[i] ^= 0x80;
				} else {
					// 16-bit data
					for(i=dmaaddr+1;i<(dmaaddr+read);i+=2) myGUS.GUSRam[i] ^= 0x80;
				}
			}

			step = read;
		} else {
			//Read data out of UltraSound
			Bitu wd = (Bitu)chan->Write((Bitu)docount,&myGUS.GUSRam[dmaaddr]);
			//Check for 16 or 8bit channel
			wd*=(chan->DMA16+1u);

			step = wd;
		}
	}

	LOG(LOG_MISC,LOG_DEBUG)("GUS DMA transfer %lu bytes, GUS RAM address 0x%lx %u-bit DMA %u-bit PCM (ctrl=0x%02x) tcount=%u",
			(unsigned long)step,(unsigned long)dmaaddr,(myGUS.DMAControl & 0x4) ? 16 : 8,(myGUS.DMAControl & 0x40) ? 16 : 8,myGUS.DMAControl,chan->tcount);

	if (step > 0) {
		dmaaddr += (unsigned int)step;

		if (dma16xlate) {
			holdAddr = dmaaddr & 0xc0000L;
			dmaaddr = dmaaddr & 0x3ffffL;
			dmaaddr = dmaaddr >> 1;
			dmaaddr = (holdAddr | dmaaddr);
		}

		myGUS.dmaAddr = dmaaddr >> 4;
		myGUS.dmaAddrOffset = dmaaddr & 0xF;
	}

	if (chan->tcount) {
		LOG(LOG_MISC,LOG_DEBUG)("GUS DMA transfer hit Terminal Count, setting DMA TC IRQ pending");

		/* Raise the TC irq, and stop DMA */
		myGUS.DMAControl |= 0x100u; /* NTS: DOSBox SVN approach: Use bit 8 for DMA TC IRQ */
		myGUS.IRQStatus |= 0x80;
		saved_tcount = true;
		GUS_CheckIRQ();
		GUS_StopDMA();
	}

	chan->tcount = saved_tcount;
}

void GUS_DMA_Event(Bitu val) {
	(void)val;//UNUSED
	DmaChannel *chan = GetDMAChannel(myGUS.dma1);
	if (chan == NULL) {
		LOG(LOG_MISC,LOG_DEBUG)("GUS DMA event: DMA channel no longer exists, stopping DMA transfer events");
		GUS_DMA_Active = false;
		return;
	}

	if (chan->masked) {
		LOG(LOG_MISC,LOG_DEBUG)("GUS: Stopping DMA transfer interval, DMA masked=%u",chan->masked?1:0);
		GUS_DMA_Active = false;
		return;
	}

	if (!(myGUS.DMAControl & 0x01/*DMA enable*/)) {
		LOG(LOG_MISC,LOG_DEBUG)("GUS DMA event: DMA control 'enable DMA' bit was reset, stopping DMA transfer events");
		GUS_DMA_Active = false;
		return;
	}

	LOG(LOG_MISC,LOG_DEBUG)("GUS DMA event: max %u DMA words. DMA: tc=%u mask=%u cnt=%u",
			(unsigned int)GUS_DMA_Event_transfer,
			chan->tcount?1:0,
			chan->masked?1:0,
			chan->currcnt+1);
	GUS_DMA_Event_Transfer(chan,GUS_DMA_Event_transfer);

	if (GUS_DMA_Active) {
		/* keep going */
		PIC_AddEvent(GUS_DMA_Event,GUS_DMA_Event_interval);
	}
}

void GUS_StopDMA() {
	if (GUS_DMA_Active)
		LOG(LOG_MISC,LOG_DEBUG)("GUS: Stopping DMA transfer interval");

	PIC_RemoveEvents(GUS_DMA_Event);
	GUS_DMA_Active = false;
}

void GUS_StartDMA() {
	if (!GUS_DMA_Active) {
		GUS_DMA_Active = true;
		LOG(LOG_MISC,LOG_DEBUG)("GUS: Starting DMA transfer interval");
		LOG(LOG_MISC,LOG_NORMAL)("GUS: DRAM DMA %s RAM %s addr=%05Xh",
			(myGUS.DMAControl & 2) ? "from" : "into",
			(myGUS.DMAControl & 0x40) ? "16bit" : "8bit",
			(unsigned)((myGUS.dmaAddr << 4) + myGUS.dmaAddrOffset));
		PIC_AddEvent(GUS_DMA_Event,GUS_DMA_Event_interval_init);

		if (GetDMAChannel(myGUS.dma1)->masked)
			LOG(LOG_MISC,LOG_WARN)("GUS: DMA transfer interval started when channel is masked");

		if (gus_warn_dma_conflict)
			LOG(LOG_MISC,LOG_WARN)(
					"GUS warning: Both DMA channels set to the same channel WITHOUT combining! "
					"This is documented to cause bus conflicts on real hardware");
	}
}

/* GF1 sampling (49h bit 0): the ADC sends 8-bit samples, mono or left/right pairs, at the 48h rate through the
 * record DMA channel (the second DMA channel of the DMA latch). The samples are two's complement unless 49h bit 7
 * inverts the MSB. There is no line in, so the input is what "recording source" in [gus] says. */
enum { GUS_REC_SILENCE=0, GUS_REC_HISS, GUS_REC_1KHZ_TONE, GUS_REC_MICROPHONE };
static unsigned int gus_recording_source = GUS_REC_SILENCE;
static MicClient gus_mic_client;
static bool GUS_Sampling_Active = false;
static double gus_samp_frac = 0;
static double gus_tone_angle = 0;
static uint32_t gus_hiss_rand = 1;
static const double GUS_Sampling_Event_interval = 1.0; /* ms */

static double GUS_SamplingRate(void) {
	return 9878400.0 / (16.0 * ((double)myGUS.SampFreq + 2.0));
}

static void GUS_GenerateInput(uint8_t *buf,unsigned int bytes,bool stereo) {
	const double rate = GUS_SamplingRate();
	const uint8_t flip = (myGUS.SampControl & 0x80) ? 0x80 : 0x00;

	switch (gus_recording_source) {
		case GUS_REC_HISS:
			for (unsigned int i=0;i < bytes;i++) {
				gus_hiss_rand = gus_hiss_rand * 1103515245u + 12345u;
				buf[i] = (uint8_t)((int)((gus_hiss_rand >> 16) & 3) - 2);
			}
			break;
		case GUS_REC_1KHZ_TONE:
			for (unsigned int i=0;i < bytes;) {
				const uint8_t v = (uint8_t)(int8_t)floor(sin(gus_tone_angle * 2.0 * M_PI * 1000.0 / rate) * 64.0 + 0.5);
				gus_tone_angle += 1.0;
				if (gus_tone_angle >= rate) gus_tone_angle -= rate; /* whole number of 1 kHz cycles per second */
				buf[i++] = v;
				if (stereo && i < bytes) buf[i++] = v;
			}
			break;
		case GUS_REC_MICROPHONE:
			MIC_GenerateInput(gus_mic_client,buf,bytes,rate,stereo,false); /* 8-bit unsigned */
			for (unsigned int i=0;i < bytes;i++) buf[i] ^= 0x80;
			break;
		default:
			memset(buf,0,bytes);
			break;
	}

	if (flip) {
		for (unsigned int i=0;i < bytes;i++) buf[i] ^= flip;
	}
}

static void GUS_Sampling_Event(Bitu val) {
	(void)val;//UNUSED
	DmaChannel *chan = GetDMAChannel(myGUS.dma2);
	if (chan == NULL || !(myGUS.SampControl & 1)) {
		GUS_Sampling_Active = false;
		return;
	}

	PIC_AddEvent(GUS_Sampling_Event,GUS_Sampling_Event_interval);

	/* The ADC keeps sampling, but nothing goes out until the DMA channel is unmasked */
	if (chan->masked) {
		gus_samp_frac = 0;
		return;
	}

	const bool stereo = (myGUS.SampControl & 2) != 0;
	const unsigned int unit = chan->DMA16 + 1u; /* a 16-bit channel carries two samples per transfer */
	gus_samp_frac += GUS_SamplingRate() * (stereo ? 2.0 : 1.0) * GUS_Sampling_Event_interval / 1000.0;

	uint8_t buf[1024];
	unsigned int bytes = (unsigned int)gus_samp_frac;
	if (bytes > sizeof(buf)) bytes = sizeof(buf);
	bytes -= bytes % unit;
	if (bytes == 0) return;
	gus_samp_frac -= bytes;

	GUS_GenerateInput(buf,bytes,stereo);

	const bool saved_tcount = chan->tcount;
	chan->tcount = false;
	chan->Write(bytes / unit,buf);
	if (chan->tcount) {
		myGUS.sampTC = true;
		myGUS.IRQStatus |= 0x80;
		GUS_CheckIRQ();
	}
	else {
		chan->tcount = saved_tcount;
	}
}

static void GUS_StartSampling() {
	if (!GUS_Sampling_Active) {
		GUS_Sampling_Active = true;
		gus_samp_frac = 0;
		LOG(LOG_MISC,LOG_NORMAL)("GUS: sampling %s at %.0f Hz, DMA %u",
			(myGUS.SampControl & 2) ? "stereo" : "mono",GUS_SamplingRate(),(unsigned)myGUS.dma2);
		PIC_AddEvent(GUS_Sampling_Event,GUS_Sampling_Event_interval);
	}
}

static void GUS_StopSampling() {
	PIC_RemoveEvents(GUS_Sampling_Event);
	GUS_Sampling_Active = false;
}

static void GUS_DMA_Callback(DmaChannel * chan,DMAEvent event) {
	(void)chan;//UNUSED
	if (event == DMA_UNMASKED) {
		LOG(LOG_MISC,LOG_DEBUG)("GUS: DMA unmasked");
		if (myGUS.DMAControl & 0x01/*DMA enable*/) GUS_StartDMA();
	}
	else if (event == DMA_MASKED) {
		LOG(LOG_MISC,LOG_DEBUG)("GUS: DMA masked. Perhaps it will stop the DMA transfer event.");
	}
}

/* InterWave LFOs (Programmer's Guide "LFOs for Tremolo and Vibrato"): 64 LFOs, two per voice, whose
 * parameters live in DRAM at SLFOBI[13:0]:voice:V/T:data (16 bytes each). The synthesizer runs one LFO
 * per frame (each at 689Hz) and one LFO's depth ramp every 8 frames (each at 86Hz). Words are little
 * endian: 0 CONTROL, 2 DEPTHFINAL, 3 DEPTHINC, 8 TWAVE[0], 10 DEPTH[0], 12 TWAVE[1], 14 DEPTH[1]. */
static inline uint32_t gus_iw_lfo_addr(unsigned lfo) {
	return ((uint32_t)(myGUS.iwLFOBase & 0x3FFFu) << 10u) | ((uint32_t)(lfo >> 1u) << 5u) | ((uint32_t)(lfo & 1u) << 4u);
}
static inline uint16_t gus_iw_rd16(uint32_t a) {
	return (uint16_t)(gus_iw_mem_byte(a,false) | (gus_iw_mem_byte(a + 1u,false) << 8u));
}
static void gus_iw_store(uint32_t rla,uint8_t v) {
	const uint32_t m = rla & myGUS.gDramAddrMask;
	if (m < myGUS.memsize) myGUS.GUSRam[m] = v;
}
static inline void gus_iw_wr16(uint32_t a,uint16_t v) {
	for (unsigned i = 0; i < 2; i++) {
		const uint32_t m = (a + i) & myGUS.gDramAddrMask;
		if (m < myGUS.memsize) myGUS.GUSRam[m] = (uint8_t)(v >> (8u * i));
	}
}

/* lfo = voice * 2 + V/T (1 vibrato, 0 tremolo) */
static void gus_iw_lfo_step(const unsigned lfo,const bool ramp) {
	GUSChannel *ch = guschan[lfo >> 1u];
	const uint32_t a = gus_iw_lfo_addr(lfo);
	const uint16_t ctrl = gus_iw_rd16(a);
	if (!(ctrl & 0x8000) || ch == NULL) return;

	const uint32_t ws = (ctrl & 0x4000) ? 4u : 0u;
	uint16_t twave = (uint16_t)(gus_iw_rd16(a + 8u + ws) + (ctrl & 0x7FF));
	uint16_t depth = gus_iw_rd16(a + 10u + ws) & 0x1FFF;
	gus_iw_wr16(a + 8u + ws,twave);

	if (ramp) {
		const uint16_t final = (uint16_t)(gus_iw_mem_byte(a + 2u,false) * 32u);
		const uint16_t inc = gus_iw_mem_byte(a + 3u,false);
		if (depth < final) depth = (uint16_t)(((uint32_t)depth + inc) < final ? depth + inc : final);
		else if (depth > final) depth = (uint16_t)((depth > inc && (uint32_t)(depth - inc) > final) ? depth - inc : final);
		gus_iw_wr16(a + 10u + ws,depth);
	}

	/* the triangle: without Shift +/-3FFFh, with Shift 0 to 7FFFh; Invert flips it */
	uint32_t mag; bool neg;
	if (!(ctrl & 0x2000)) {
		mag = (twave & 0x4000) ? (~twave & 0x3FFFu) : (twave & 0x3FFFu);
		neg = (((twave >> 15) ^ (ctrl >> 12)) & 1) != 0;
		mag = (mag * depth) >> 20;		/* 14 x 13 bits, the 7 most significant */
	}
	else {
		mag = (twave & 0x8000) ? (~twave & 0x7FFFu) : (twave & 0x7FFFu);
		neg = (ctrl & 0x1000) != 0;
		mag = (mag * depth) >> 21;
	}
	if (mag > 127) mag = 127;
	const int8_t v = (int8_t)(neg ? -(int)mag : (int)mag);

	if (lfo & 1) {
		if (ch->IWFreqLFO != v) { ch->IWFreqLFO = v; ch->ApplyWaveFreq(); }
	}
	else {
		if (ch->IWVolLFO != v) { ch->IWVolLFO = v; ch->UpdateVolumes(); }
	}
}

static void GUS_CallBack(Bitu len) {
	int32_t buffer[MIXER_BUFSIZE][2];
	memset(buffer, 0, len * sizeof(buffer[0]));

	if ((myGUS.GUS_reset_reg & 0x01/*!master reset*/) == 0x01) {
		const bool lfos = gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 3) == 3 && myGUS.GUSRam != NULL;
		Bitu done = 0;
		while (done < len) {
			/* with the LFOs on, render at most up to the next 64-frame boundary after running the
			 * LFO steps of those frames */
			Bitu n = len - done;
			if (lfos) {
				const Bitu left = 64u - (myGUS.iwFrame & 63u);
				if (n > left) n = left;
				for (Bitu f = 0; f < n; f++) {
					const uint32_t fr = myGUS.iwFrame + (uint32_t)f;
					gus_iw_lfo_step(fr & 63u,false);
					if ((fr & 7u) == 0) gus_iw_lfo_step((fr >> 3u) & 63u,true); /* the depth ramp of one LFO */
				}
			}
			myGUS.iwFrame += (uint32_t)n;

			/* enhanced mode effects: voices with SEASI set feed the 8 effects accumulators; each effects
			 * processor voice (SMSI[0]) takes accumulator (voice & 7), frame by frame after the signal
			 * voices. What effects voices feed back reaches the accumulators one frame later. */
			GUSChannel *fxv[32]; unsigned nfx = 0; bool fx = false;
			if (gus_type == GUS_INTERWAVE && (myGUS.iwSGMI & 1)) {
				for (Bitu i = 0; i < myGUS.ActiveChannels; i++) {
					GUSChannel *c = guschan[i];
					if (c->IWMode & 0x02) continue;
					if (c->IWMode & 0x01) fxv[nfx++] = c;
					if (c->IWEffSel) fx = true;
				}
				if (nfx) fx = true;
			}
			if (!fx) {
				for (Bitu i = 0; i < myGUS.ActiveChannels; i++) {
					guschan[i]->generateSamples(buffer[done],n);
				}
			}
			else {
				static int32_t acc[MIXER_BUFSIZE + 1][8];
				memset(acc,0,(n + 1) * sizeof(acc[0]));
				memcpy(acc[0],myGUS.iwEffCarry,sizeof(acc[0]));
				for (Bitu i = 0; i < myGUS.ActiveChannels; i++) {
					GUSChannel *c = guschan[i];
					if (c->IWMode & 0x03) continue; /* off, or an effects processor */
					if (c->IWEffSel) c->generateSamplesFx(buffer[done],acc,(uint32_t)n);
					else c->generateSamples(buffer[done],n);
				}
				for (Bitu f = 0; f < n; f++) {
					for (unsigned k = 0; k < nfx; k++) {
						fxv[k]->IWEffectsWrite(acc[f][fxv[k]->channum & 7u]);
						fxv[k]->generateFrameFx(buffer[done + f],acc[f + 1]);
					}
				}
				memcpy(myGUS.iwEffCarry,acc[n],sizeof(myGUS.iwEffCarry));
			}
			done += n;
		}
	}

	// FIXME: I wonder if the GF1 chip DAC had more than 16 bits precision
	//        to render louder than 100% volume without clipping, and if so,
	//        how many extra bits?
	//
	//        If not, then perhaps clipping and saturation were not a problem
	//        unless the volume was set to maximum?
	//
	//        Time to pull out the GUS MAX and test this theory: what happens
	//        if you play samples that would saturate at maximum volume at 16-bit
	//        precision? Does it audibly clip or is there some headroom like some
	//        sort of 17-bit DAC?
	//
	//        One way to test is to play a sample on one channel while another
	//        channel is set to play a single sample at maximum volume (to see
	//        if it makes the audio grungy like a waveform railed to one side).
	//
	//        Past experience with GUS cards says that at full volume their line
	//        out jacks can be quite loud when connected to a speaker.
	//
	//        While improving this code, a better audio compression function
	//        could be implemented that does proper envelope tracking and volume
	//        control for better results than this.
	//
	//        --J.C.

	for (Bitu i = 0; i < len; i++) {
		buffer[i][0] >>= (VOL_SHIFT * AutoAmp) >> 9;
		buffer[i][1] >>= (VOL_SHIFT * AutoAmp) >> 9;
		bool dampenedAutoAmp = false;

		if (buffer[i][0] > 32767) {
			buffer[i][0] = 32767;
			if (enable_autoamp) {
				AutoAmp -= 4; /* dampen faster than recovery */
				dampenedAutoAmp = true;
			}
		}
		else if (buffer[i][0] < -32768) {
			buffer[i][0] = -32768;
			if (enable_autoamp) {
				AutoAmp -= 4; /* dampen faster than recovery */
				dampenedAutoAmp = true;
			}
		}

		if (buffer[i][1] > 32767) {
			buffer[i][1] = 32767;
			if (enable_autoamp && !dampenedAutoAmp) {
				AutoAmp -= 4; /* dampen faster than recovery */
				dampenedAutoAmp = true;
			}
		}
		else if (buffer[i][1] < -32768) {
			buffer[i][1] = -32768;
			if (enable_autoamp && !dampenedAutoAmp) {
				AutoAmp -= 4; /* dampen faster than recovery */
				dampenedAutoAmp = true;
			}
		}

		if (AutoAmp < myGUS.masterVolumeMul && !dampenedAutoAmp) {
			AutoAmp++; /* recovery back to 100% normal volume */
		}
	}

	gus_chan->AddSamples_s32(len, buffer[0]);

	/* On a GUS MAX the GF1 output is the codec's AUX1 input, which the codec can record */
	if (gus_max_present) {
		int16_t tap[MIXER_BUFSIZE][2];
		for (Bitu i = 0; i < len; i++) {
			tap[i][0] = (int16_t)buffer[i][0];
			tap[i][1] = (int16_t)buffer[i][1];
		}
		gus_max_codec.LoopbackInput(CS4231_LOOP_AUX1, tap[0], len,
			myGUS.fixed_sample_rate_output ? (Bitu)GUS_RATE : (Bitu)myGUS.basefreq);
	}

	CheckVoiceIrq();
}

// Generate logarithmic to linear volume conversion tables
static void MakeTables(void) {
	int i;
	double out = (double)(1 << 13);
	for (i=4095;i>=0;i--) {
		vol16bit[i]=(uint16_t)((int16_t)out);
		out/=1.002709201;		/* 0.0235 dB Steps */
		//Original amplification routine in the hardware
		//vol16bit[i] = ((256 + i & 0xff) << VOL_SHIFT) / (1 << (24 - (i >> 8)));
	}
	/* FIX: DOSBox 0.74 had code here that produced a pantable which
	 *      had nothing to do with actual panning control variables.
	 *      Instead it seemed to generate a 16-element map that started
	 *      at 0, jumped sharply to unity and decayed to 0.
	 *      The unfortunate result was that stock builds of DOSBox
	 *      effectively locked Gravis Ultrasound capable programs
	 *      to monural audio.
	 *
	 *      This fix generates the table properly so that they correspond
	 *      to how much we attenuate the LEFT channel for any given
	 *      4-bit value of the Panning register (you attenuate the
	 *      RIGHT channel by looking at element 0xF - (val&0xF)).
	 *
	 *      Having made this fix I can finally enjoy old DOS demos
	 *      in GUS stereo instead of having everything mushed into
	 *      mono. */
	if (gus_fixed_table) {
		for (i=0;i < 16;i++)
			pantable[i] = pantablePDF[i] * 2048u;

		LOG(LOG_MISC,LOG_DEBUG)("GUS: using accurate (fixed) pantable");
	}
	else {
		for (i=0;i < 8;i++)
			pantable[i] = 0;
		for (i=8;i < 15;i++)
			pantable[i]=(uint32_t)(-128.0*(log((double)(15-i)/7.0)/log(2.0))*(double)(1 << RAMP_FRACT));

		/* if the program cranks the pan register all the way, ensure the
		 * opposite channel is crushed to silence */
		pantable[15] = 1UL << 30UL;

		LOG(LOG_MISC,LOG_DEBUG)("GUS: using old (naive) pantable");
	}

	LOG(LOG_MISC,LOG_DEBUG)("GUS pantable (attenuation, left to right in dB): hard left -%.3f, -%.3f, -%.3f, -%.3f, -%.3f, -%.3f, -%.3f, center(7) -%.3f, center(8) -%.3f, -%.3f, -%.3f, -%.3f, -%.3f, -%.3f, -%.3f, hard right -%.3f",
			((double)pantable[0]) / (1 << RAMP_FRACT),
			((double)pantable[1]) / (1 << RAMP_FRACT),
			((double)pantable[2]) / (1 << RAMP_FRACT),
			((double)pantable[3]) / (1 << RAMP_FRACT),
			((double)pantable[4]) / (1 << RAMP_FRACT),
			((double)pantable[5]) / (1 << RAMP_FRACT),
			((double)pantable[6]) / (1 << RAMP_FRACT),
			((double)pantable[7]) / (1 << RAMP_FRACT),
			((double)pantable[8]) / (1 << RAMP_FRACT),
			((double)pantable[9]) / (1 << RAMP_FRACT),
			((double)pantable[10]) / (1 << RAMP_FRACT),
			((double)pantable[11]) / (1 << RAMP_FRACT),
			((double)pantable[12]) / (1 << RAMP_FRACT),
			((double)pantable[13]) / (1 << RAMP_FRACT),
			((double)pantable[14]) / (1 << RAMP_FRACT),
			((double)pantable[15]) / (1 << RAMP_FRACT));
}

static IO_ReadHandler* gus_cb_port_r(IO_CalloutObject &co,Bitu port,Bitu iolen) {
	(void)co;
	(void)iolen;

	/* 10-bit ISA decode.
	 * NOTE that the I/O handlers still need more than 10 bits to handle GUS MAX/Interwave registers at 0x7xx. */
	if (gus_max_codec_port(port))
		return read_gus_cs4231;
	return read_gus;
}

static IO_WriteHandler* gus_cb_port_w(IO_CalloutObject &co,Bitu port,Bitu iolen) {
	(void)co;
	(void)iolen;

	/* 10-bit ISA decode.
	 * NOTE that the I/O handlers still need more than 10 bits to handle GUS MAX/Interwave registers at 0x7xx. */
	if (gus_max_codec_port(port))
		return write_gus_cs4231;
	return write_gus;
}

/* UltraSound Plug & Play (AMD InterWave), the ISA PnP side.
 *
 * The resource data is the serial EEPROM contents of a real card (card GRV0001, read through the PnP read data
 * port: the first 9 bytes are the serial identifier, and reading on repeats the 512 bytes). The logical devices
 * are the InterWave IC's (Programmer's Guide, "PIDXR, PNPWRP, and PNPRDP PNP Indexed Registers"):
 *   0 audio: P2XR (2X0-2XF), P3XR (3X0-3X7), PCODAR (codec), IRQ channels 1 and 2, DMA channels 1 and 2
 *   1 external device (CD-ROM) and 2 game port: "Disabled Device" on this card
 *   3 AdLib-Sound Blaster emulation: P388AR, IRQ
 *   4 MPU-401 emulation: P401AR, IRQ
 * Index F0h-F3h of the audio device are the InterWave's own (serial EEPROM, power mode, software reset). */
static const uint8_t gus_iw_pnp_rom[512] = {
	0x1e, 0x56, 0x00, 0x01, 0x74, 0x27, 0x00, 0x00, 0x96, 0x0a, 0x10, 0x12, 0x82, 0x16, 0x00, 0x55,
	0x6c, 0x74, 0x72, 0x61, 0x53, 0x6f, 0x75, 0x6e, 0x64, 0x20, 0x50, 0x6c, 0x75, 0x67, 0x20, 0x26,
	0x20, 0x50, 0x6c, 0x61, 0x79, 0x72, 0xf9, 0xff, 0x15, 0x1e, 0x56, 0x00, 0x00, 0x02, 0x82, 0x0d,
	0x00, 0x53, 0x79, 0x6e, 0x74, 0x68, 0x20, 0x26, 0x20, 0x43, 0x6f, 0x64, 0x65, 0x63, 0x31, 0x00,
	0x22, 0x00, 0x98, 0x2a, 0x20, 0x12, 0x2a, 0x80, 0x12, 0x47, 0x01, 0x20, 0x02, 0x20, 0x02, 0x01,
	0x10, 0x47, 0x01, 0x20, 0x03, 0x20, 0x03, 0x01, 0x08, 0x47, 0x01, 0x2c, 0x03, 0x2c, 0x03, 0x01,
	0x04, 0x31, 0x01, 0x22, 0xa0, 0x98, 0x2a, 0xea, 0x19, 0x2a, 0xea, 0x19, 0x47, 0x01, 0x20, 0x02,
	0x20, 0x02, 0x01, 0x10, 0x47, 0x01, 0x20, 0x03, 0x20, 0x03, 0x01, 0x08, 0x47, 0x01, 0x2c, 0x03,
	0x2c, 0x03, 0x01, 0x04, 0x31, 0x01, 0x22, 0x00, 0x98, 0x2a, 0x20, 0x12, 0x2a, 0x80, 0x12, 0x47,
	0x01, 0x40, 0x02, 0x40, 0x02, 0x01, 0x10, 0x47, 0x01, 0x40, 0x03, 0x40, 0x03, 0x01, 0x08, 0x47,
	0x01, 0x4c, 0x03, 0x4c, 0x03, 0x01, 0x04, 0x31, 0x01, 0x22, 0xa0, 0x98, 0x2a, 0xea, 0x19, 0x2a,
	0xea, 0x19, 0x47, 0x01, 0x40, 0x02, 0x40, 0x02, 0x01, 0x10, 0x47, 0x01, 0x40, 0x03, 0x40, 0x03,
	0x01, 0x08, 0x47, 0x01, 0x4c, 0x03, 0x4c, 0x03, 0x01, 0x04, 0x31, 0x01, 0x22, 0xa0, 0x98, 0x2a,
	0xea, 0x19, 0x2a, 0xea, 0x19, 0x47, 0x01, 0x30, 0x02, 0x30, 0x02, 0x01, 0x10, 0x47, 0x01, 0x30,
	0x03, 0x30, 0x03, 0x01, 0x08, 0x47, 0x01, 0x3c, 0x03, 0x3c, 0x03, 0x01, 0x04, 0x31, 0x01, 0x22,
	0xa0, 0x98, 0x2a, 0xea, 0x19, 0x2a, 0xea, 0x19, 0x47, 0x01, 0x50, 0x02, 0x50, 0x02, 0x01, 0x10,
	0x47, 0x01, 0x50, 0x03, 0x50, 0x03, 0x01, 0x08, 0x47, 0x01, 0x5c, 0x03, 0x5c, 0x03, 0x01, 0x04,
	0x31, 0x01, 0x22, 0xa0, 0x98, 0x2a, 0xea, 0x19, 0x2a, 0xea, 0x19, 0x47, 0x01, 0x60, 0x02, 0x60,
	0x02, 0x01, 0x10, 0x47, 0x01, 0x60, 0x03, 0x60, 0x03, 0x01, 0x08, 0x47, 0x01, 0x6c, 0x03, 0x6c,
	0x03, 0x01, 0x04, 0x38, 0x15, 0x1e, 0x56, 0x00, 0x11, 0x02, 0x82, 0x0f, 0x00, 0x44, 0x69, 0x73,
	0x61, 0x62, 0x6c, 0x65, 0x64, 0x20, 0x44, 0x65, 0x76, 0x69, 0x63, 0x65, 0x15, 0x1e, 0x56, 0x00,
	0x12, 0x02, 0x82, 0x0f, 0x00, 0x44, 0x69, 0x73, 0x61, 0x62, 0x6c, 0x65, 0x64, 0x20, 0x44, 0x65,
	0x76, 0x69, 0x63, 0x65, 0x15, 0x1e, 0x56, 0x00, 0x03, 0x02, 0x82, 0x13, 0x00, 0x53, 0x42, 0x20,
	0x43, 0x6f, 0x6d, 0x70, 0x61, 0x74, 0x69, 0x62, 0x6c, 0x65, 0x20, 0x41, 0x75, 0x64, 0x69, 0x6f,
	0x22, 0xa0, 0x00, 0x2a, 0x02, 0x08, 0x47, 0x01, 0x88, 0x03, 0x88, 0x03, 0x01, 0x02, 0x15, 0x1e,
	0x56, 0x00, 0x04, 0x02, 0x82, 0x10, 0x00, 0x4d, 0x50, 0x55, 0x2d, 0x34, 0x30, 0x31, 0x20, 0x47,
	0x4d, 0x20, 0x4d, 0x75, 0x73, 0x69, 0x63, 0x31, 0x00, 0x47, 0x01, 0x30, 0x03, 0x30, 0x03, 0x02,
	0x02, 0x31, 0x02, 0x47, 0x01, 0x00, 0x03, 0x40, 0x03, 0x10, 0x02, 0x38, 0x79, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* where 3X0-3X7 is decoded. read_gus() and write_gus() take it at GUS_BASE+300h, as on the classic cards,
 * where it is always 100h above 2X0; the InterWave can put it anywhere. */
static Bitu gus_p3xr = 0;
static bool gus_ports_mapped = false;

static Bitu read_gus_3x(Bitu port,Bitu iolen) {
	return read_gus((port - gus_p3xr + 0x300u + GUS_BASE) & 0xFFFu,iolen);
}

static void write_gus_3x(Bitu port,Bitu val,Bitu iolen) {
	write_gus((port - gus_p3xr + 0x300u + GUS_BASE) & 0xFFFu,val,iolen);
}

static IO_ReadHandler* gus_cb_port3_r(IO_CalloutObject &co,Bitu port,Bitu iolen) {
	(void)co;
	(void)iolen;
	if (gus_max_codec_port(port))
		return read_gus_cs4231;
	return read_gus_3x;
}

static IO_WriteHandler* gus_cb_port3_w(IO_CalloutObject &co,Bitu port,Bitu iolen) {
	(void)co;
	(void)iolen;
	if (gus_max_codec_port(port))
		return write_gus_cs4231;
	return write_gus_3x;
}

/* (re)install the 2X0 and 3X0 port callouts at GUS_BASE and gus_p3xr, or remove them */
static void gus_map_ports(bool on) {
	IO_CalloutObject *obj;

	if (gus_iocallout != IO_Callout_t_none && (obj = IO_GetCallout(gus_iocallout)) != NULL) {
		obj->Uninstall();
		if (on) obj->Install(0x200 + GUS_BASE,IOMASK_Combine(IOMASK_ISA_10BIT,IOMASK_Range(16)),gus_cb_port_r,gus_cb_port_w);
		IO_PutCallout(obj);
	}
	if (gus_iocallout2 != IO_Callout_t_none && (obj = IO_GetCallout(gus_iocallout2)) != NULL) {
		obj->Uninstall();
		/* the InterWave's P3XR is 8 ports, 8-aligned; the classic and MAX boards decode 16 (the MAX codec is at 3XC) */
		if (on) obj->Install(gus_p3xr,IOMASK_Combine(IOMASK_ISA_10BIT,IOMASK_Range(gus_type == GUS_INTERWAVE ? 8 : 16)),gus_cb_port3_r,gus_cb_port3_w);
		IO_PutCallout(obj);
	}
	gus_ports_mapped = on;
	gus_iw_gp_map();
}

/* InterWave general purpose registers (MPU-401 emulation, chapter 10): UGP1I and UGP2I are decoded at the
 * emulation addresses ICMPTI[1:0]:UGPA1I and ICMPTI[3:2]:UGPA2I while URCR[6] is set. What the application
 * writes there (IN) the emulation TSR reads at 2XB index 1/2; what the TSR writes at 2XB (OUT) the application
 * reads. Accesses can raise the emulation interrupt (USRR bits 6-3), which goes where the Sound Blaster/AdLib
 * captures go: NMI with UICI[7], the channel 1 IRQ otherwise. */
static IO_Callout_t gus_iw_gp_callout[2] = { IO_Callout_t_none, IO_Callout_t_none };
static Bitu gus_iw_gp_addr[2] = { 0, 0 };	/* where each is mapped, 0 = not */

/* SGMI[0] cleared: SUAI and SMSI are held at their defaults, address bits 21-20 held Low */
static void gus_iw_leave_enhanced(void) {
	for (unsigned c = 0; c < 32; c++) {
		if (guschan[c] == NULL) continue;
		guschan[c]->IWUpper = 0;
		guschan[c]->IWMode = 0x02;
		guschan[c]->IWFrac0 = 0;
		guschan[c]->IWFreqLFO = 0;
		guschan[c]->IWVolLFO = 0;
		guschan[c]->IWEffAddr = 0;
		guschan[c]->IWEffSel = 0;
		guschan[c]->IWEffVol = guschan[c]->IWEffVolFinal = 0;
		guschan[c]->ApplyWaveFreq();
		guschan[c]->IWLOff = guschan[c]->IWLOffFinal = 0;
		guschan[c]->IWROff = guschan[c]->IWROffFinal = (uint16_t)((guschan[c]->PanPot & 0xF) << 8);
		const uint32_t m = ((uint32_t)1u << (WAVE_FRACT + 20u)) - 1u;
		guschan[c]->WaveStart &= m;
		guschan[c]->WaveEnd &= m;
		guschan[c]->WaveAddr &= m;
		guschan[c]->UpdateVolumes();
	}
}

static void gus_iw_reset_regs(void) {
	myGUS.iwUICI = 0x07;
	myGUS.iwUDCI = 0x00;
	myGUS.iwIVERI = 0x10;	/* rev B silicon */
	myGUS.iwCMPTI = 0x1F;
	myGUS.iwEMUA = 0x00;
	myGUS.iwEMUB = 0x30;
	myGUS.iwEIRQ = 0x00;
	myGUS.iwGPIn[0] = myGUS.iwGPIn[1] = 0;
	myGUS.iwGPOut[0] = myGUS.iwGPOut[1] = 0;
	myGUS.iwGPA[0] = myGUS.iwGPA[1] = 0;
	myGUS.iwDSR = 0x80;
	myGUS.iwDRR = 0x00;
	myGUS.iwLMCFI = 0x0000;
	myGUS.iwLMCI = 0x00;
	if (myGUS.iwSGMI & 1) gus_iw_leave_enhanced();
	myGUS.iwSGMI = 0x00;
	myGUS.iwLFOBase = 0;
	memset(myGUS.iwEffCarry,0,sizeof(myGUS.iwEffCarry));
}

static unsigned gus_iw_gp_which(Bitu port) {
	return ((port & 0x3FFu) == gus_iw_gp_addr[0]) ? 0 : 1;
}

static void gus_iw_gp_event(uint8_t status_bit) {
	myGUS.regStatus |= status_bit;
	GUS_EmulationEvent();
}

static Bitu gus_iw_gp_read(Bitu port,Bitu iolen) {
	(void)iolen;
	const unsigned g = gus_iw_gp_which(port);
	uint8_t v = myGUS.iwGPOut[g];

	if (g == 0) {
		/* IEIRQI[5]/[4] Low: the hardware DSR and DRR flags instead of UGP1I OUT bits 7 and 6 */
		if (!(myGUS.iwEMUB & 0x20)) v = (uint8_t)((v & 0x7F) | myGUS.iwDSR);
		if (!(myGUS.iwEMUB & 0x10)) v = (uint8_t)((v & 0xBF) | myGUS.iwDRR);
	}
	if (!(myGUS.iwEMUA & (0x10u << g))) { /* IEMUAI[4]/[5] Low: the read counts */
		if (g == 1) myGUS.iwDSR = 0x80; /* the data was taken */
		if ((myGUS.gRegControl & (0x08u << g)) && !(myGUS.iwEMUB & (0x01u << g)))
			gus_iw_gp_event(g ? 0x40 : 0x10);
	}
	return v;
}

static void gus_iw_gp_write(Bitu port,Bitu val,Bitu iolen) {
	(void)iolen;
	const unsigned g = gus_iw_gp_which(port);

	if (myGUS.iwEMUA & (0x01u << g)) return; /* IEMUAI[0]/[1]: writes at the emulation address ignored */
	myGUS.iwGPIn[g] = (uint8_t)val;
	myGUS.iwDRR = 0x40; /* busy until the TSR takes it */
	if ((myGUS.gRegControl & (0x08u << g)) && !(myGUS.iwEMUB & (0x04u << g)))
		gus_iw_gp_event(g ? 0x20 : 0x08);
}

static IO_ReadHandler* gus_iw_gp_cb_r(IO_CalloutObject &co,Bitu port,Bitu iolen) {
	(void)co; (void)port; (void)iolen;
	return gus_iw_gp_read;
}

static IO_WriteHandler* gus_iw_gp_cb_w(IO_CalloutObject &co,Bitu port,Bitu iolen) {
	(void)co; (void)port; (void)iolen;
	return gus_iw_gp_write;
}

static void gus_iw_gp_map(void) {
	for (unsigned g = 0; g < 2; g++) {
		Bitu want = 0;
		if (gus_type == GUS_INTERWAVE && gus_ports_mapped && (myGUS.gRegControl & 0x40))
			want = ((Bitu)((myGUS.iwCMPTI >> (2u * g)) & 3u) << 8u) | myGUS.iwGPA[g];
		if (g == 1 && want == gus_iw_gp_addr[0] && want != 0) want = 0; /* one register per address */
		if (want == gus_iw_gp_addr[g]) continue;

		IO_CalloutObject *obj;
		if (gus_iw_gp_callout[g] == IO_Callout_t_none) gus_iw_gp_callout[g] = IO_AllocateCallout(IO_TYPE_ISA);
		if (gus_iw_gp_callout[g] == IO_Callout_t_none || (obj = IO_GetCallout(gus_iw_gp_callout[g])) == NULL) continue;
		obj->Uninstall();
		if (want != 0) obj->Install(want,IOMASK_Combine(IOMASK_ISA_10BIT,IOMASK_Range(1)),gus_iw_gp_cb_r,gus_iw_gp_cb_w);
		IO_PutCallout(obj);
		gus_iw_gp_addr[g] = want;
		LOG(LOG_MISC,LOG_DEBUG)("GUS InterWave: general purpose register %u %s %03Xh",g + 1u,want ? "at" : "off",(unsigned)want);
	}
}

/* InterWave UICI (2XB, UMCR[6]=1, URCR[2:0]=0) and UDCI (UMCR[6]=0): readable on the InterWave. Writes to the PnP
 * audio IRQ and DMA select registers modify their channel fields (Tables 12-5 and 12-9). IVERI (GF1 register 5Bh)
 * bit 3 makes URCR (2XF) read back what was written to it. */

static uint8_t gus_iw_uici_code(uint8_t irq) {
	switch (irq) {
		case 2: return 1; case 5: return 2; case 3: return 3; case 7: return 4;
		case 11: return 5; case 12: return 6; case 15: return 7;
		default: return 0;
	}
}

static uint8_t gus_iw_udci_code(uint8_t pnpdma) {
	switch (pnpdma & 7) {
		case 1: return 1; case 3: return 2; case 5: return 3; case 6: return 4; case 7: return 5;
		default: return 0; /* 0, 2 and 4 have no UDCI field value (4 = no DMA) */
	}
}

static uint8_t gus_iw_irq_from_pnp(uint8_t v,bool channel1);

static void gus_iw_latch_irq(unsigned ch,uint8_t pnpval) {
	if (ch == 0) {
		uint8_t c = gus_iw_uici_code(gus_iw_irq_from_pnp(pnpval,true));
		myGUS.iwUICI = (uint8_t)((myGUS.iwUICI & ~0x07) | (c ? c : 7));
	}
	else {
		myGUS.iwUICI = (uint8_t)((myGUS.iwUICI & ~0x38) | (gus_iw_uici_code(gus_iw_irq_from_pnp(pnpval,false)) << 3));
	}
}

static void gus_iw_latch_dma(unsigned ch,uint8_t pnpval) {
	const uint8_t c = gus_iw_udci_code(pnpval);
	if (ch == 0) myGUS.iwUDCI = (uint8_t)((myGUS.iwUDCI & ~0x07) | c);
	else myGUS.iwUDCI = (uint8_t)((myGUS.iwUDCI & ~0x38) | (c << 3));
}

static uint8_t gus_iw_irq_from_pnp(uint8_t v,bool channel1) {
	/* Table 12-5; IRQ 2 and 9 are one line. UICI has no field value for IRQ 4 and 10: a write of one of those to
	 * PUI1SI sets channel 1 to IRQ 15, to PUI2SI sets channel 2 to none. */
	switch (v & 0xF) {
		case 0x2: case 0x9: return 2;
		case 0x3: case 0x5: case 0x7: case 0xB: case 0xC: case 0xF: return v & 0xF;
		case 0x4: case 0xA: return channel1 ? 15 : 0;
		default: return 0;
	}
}

class GUS_IW_PnP : public ISAPnPDevice {
	public:
		enum { LDN_AUDIO = 0, LDN_EXT = 1, LDN_GAME = 2, LDN_SB = 3, LDN_MPU = 4, LDNS = 5 };
		uint8_t act[LDNS];          /* 30h activate */
		uint8_t rchk[LDNS];         /* 31h I/O range check */
		uint16_t io[LDNS][3];       /* 60h-65h I/O address descriptors */
		uint8_t irqsel[LDNS][2];    /* 70h, 72h */
		uint8_t dmasel[LDNS][2];    /* 74h, 75h */
		uint8_t psee = 0;           /* F0h serial EEPROM enable */
		uint8_t psec = 0;           /* F1h serial EEPROM control */
		uint8_t ppwr = 0x7F;        /* F2h power mode */

		GUS_IW_PnP() : ISAPnPDevice() {
			memcpy(ident,gus_iw_pnp_rom,9);
			alloc(sizeof(gus_iw_pnp_rom) - 9);
			if (alloc_res != NULL) {
				memcpy(alloc_res,gus_iw_pnp_rom + 9,sizeof(gus_iw_pnp_rom) - 9);
				resource_data = alloc_res;
				resource_data_len = alloc_sz;
				resource_data_pos = 0;
			}
			ResetRegisters();
		}
		void ResetRegisters() {
			memset(act,0,sizeof(act));
			memset(rchk,0,sizeof(rchk));
			memset(io,0,sizeof(io));
			memset(irqsel,0,sizeof(irqsel));
			memset(dmasel,4,sizeof(dmasel)); /* 4 = no DMA */
			psee = 0;
			psec = 0;
			ppwr = 0x7F;
			gus_iw_reset_regs();
		}
		/* the card as a PnP BIOS leaves it: the audio device active at the configured resources */
		void BIOSConfigure(Bitu p2xr,uint8_t irq1,uint8_t irq2,uint8_t dma1,uint8_t dma2) {
			io[LDN_AUDIO][0] = (uint16_t)p2xr;
			io[LDN_AUDIO][1] = (uint16_t)(p2xr + 0x100);
			io[LDN_AUDIO][2] = (uint16_t)(p2xr + 0x10C);
			irqsel[LDN_AUDIO][0] = irq1;
			irqsel[LDN_AUDIO][1] = (irq2 != irq1) ? irq2 : 0;
			dmasel[LDN_AUDIO][0] = dma1;
			dmasel[LDN_AUDIO][1] = (dma2 != dma1) ? dma2 : 4;
			act[LDN_AUDIO] = 1;
			io[LDN_SB][0] = 0x388;
			act[LDN_SB] = 1;
			gus_iw_latch_irq(0,irqsel[LDN_AUDIO][0]);
			gus_iw_latch_irq(1,irqsel[LDN_AUDIO][1]);
			gus_iw_latch_dma(0,dmasel[LDN_AUDIO][0]);
			gus_iw_latch_dma(1,dmasel[LDN_AUDIO][1]);
			if (irqsel[LDN_AUDIO][1] == 0) myGUS.iwUICI |= 0x40; /* one IRQ: combined, as IWINIT sets it */
			if (dmasel[LDN_AUDIO][1] == 4) myGUS.iwUDCI |= 0x40;
			ApplyAudio();
		}
		/* the audio logical device's registers -> where the GF1 decodes, its IRQs and DMA channels */
		void ApplyAudio() {
			const Bitu p2 = io[LDN_AUDIO][0] & 0x3F0u, p3 = io[LDN_AUDIO][1] & 0x3F8u;
			const bool on = (act[LDN_AUDIO] & 1) && p2 != 0;

			if (on) {
				myGUS.portbase = p2 - 0x200u;
				gus_p3xr = p3 ? p3 : (p2 + 0x100u);
			}
			gus_map_ports(on);

			const uint8_t i1 = gus_iw_irq_from_pnp(irqsel[LDN_AUDIO][0],true);
			const uint8_t i2 = gus_iw_irq_from_pnp(irqsel[LDN_AUDIO][1],false);
			if (i1 != 0) myGUS.irq1 = i1;
			myGUS.irq2 = (i2 != 0) ? i2 : myGUS.irq1;

			const uint8_t d1 = dmasel[LDN_AUDIO][0] & 7, d2 = dmasel[LDN_AUDIO][1] & 7;
			if (d1 != 0 && d1 != 2 && d1 != 4 && d1 != myGUS.dma1) {
				GetDMAChannel(myGUS.dma1)->Register_Callback(nullptr);
				myGUS.dma1 = d1;
				GetDMAChannel(myGUS.dma1)->Register_Callback(GUS_DMA_Callback);
			}
			myGUS.dma2 = (d2 != 0 && d2 != 2 && d2 != 4) ? d2 : myGUS.dma1;

			/* the codec: at PCODAR, its interrupt on channel 1, playback on DMA channel 2, record on channel 1 */
			if (gus_max_present) {
				const Bitu cod = io[LDN_AUDIO][2] & 0x3FCu;
				gus_max_map_codec((on && cod != 0) ? cod : 0);
				gus_max_codec.SetIRQ(myGUS.irq1);
				gus_max_codec.SetPlaybackDMA(myGUS.dma2);
				gus_max_codec.SetCaptureDMA(myGUS.dma1);
			}

			LOG(LOG_MISC,LOG_NORMAL)("GUS PnP: audio %s, 2X0 at %03Xh, 3X0 at %03Xh, codec at %03Xh, IRQ %u/%u, DMA %u/%u",
				on ? "active" : "inactive",(unsigned)p2,(unsigned)gus_p3xr,(unsigned)(io[LDN_AUDIO][2] & 0x3FCu),
				(unsigned)myGUS.irq1,(unsigned)myGUS.irq2,(unsigned)myGUS.dma1,(unsigned)myGUS.dma2);
		}
		void config(Bitu val) override {
			/* PCCCI bit 0: resets the IC except PSRPAI, the CSN and the PnP state */
			if (val & 1) {
				ResetRegisters();
				ApplyAudio();
			}
		}
		void select_logical_device(Bitu val) override {
			logical_device = (unsigned char)val;
		}
		uint8_t read(Bitu addr) override {
			const unsigned ld = logical_device;

			if (addr >= 0x08 && addr <= 0x2F) return 0x00; /* unimplemented: zero per the PnP spec */
			if (ld >= LDNS) return 0x00;
			switch (addr) {
				case 0x30: return act[ld];
				case 0x31: return rchk[ld];
				case 0x60: case 0x62: case 0x64: return (uint8_t)(io[ld][(addr - 0x60) >> 1] >> 8);
				case 0x61: case 0x63: case 0x65: return (uint8_t)io[ld][(addr - 0x61) >> 1];
				case 0x70: return irqsel[ld][0];
				case 0x72: return irqsel[ld][1];
				case 0x71: case 0x73: return 0x02; /* IRQ type: edge, high true */
				case 0x74: return dmasel[ld][0];
				case 0x75: return dmasel[ld][1];
				case 0xF0: return ld == LDN_AUDIO ? psee : 0x00;
				case 0xF1: return ld == LDN_AUDIO ? (uint8_t)(0x10/*5 V*/ | (psec & 0x0E)) : 0x00;
				case 0xF2: return ld == LDN_AUDIO ? ppwr : 0x00;
			}
			return 0x00;
		}
		void write(Bitu addr,Bitu val) override {
			const unsigned ld = logical_device;

			if (ld >= LDNS) return;
			switch (addr) {
				case 0x30: act[ld] = val & 1; break;
				case 0x31: rchk[ld] = val & 3; break;
				case 0x60: case 0x62: case 0x64: {
					/* the new base takes effect with the low byte, which software writes second: applying the
					 * half-written address would map the ports for a moment where they do not belong (moving
					 * 240h to 0 passes 040h, the PIT; back passes 200h, over the PnP read port at 20Bh), and
					 * moving an I/O callout away again drops the port handlers it covered */
					uint16_t &r = io[ld][(addr - 0x60) >> 1];
					r = (uint16_t)((r & 0xFF) | ((val & 3) << 8));
					return;
				}
				case 0x61: case 0x63: case 0x65: {
					uint16_t &r = io[ld][(addr - 0x61) >> 1];
					r = (uint16_t)((r & 0x300) | (val & 0xFF));
					break;
				}
				case 0x70: irqsel[ld][0] = val & 0xF; if (ld == LDN_AUDIO) gus_iw_latch_irq(0,irqsel[ld][0]); break;
				case 0x72: irqsel[ld][1] = val & 0xF; if (ld == LDN_AUDIO) gus_iw_latch_irq(1,irqsel[ld][1]); break;
				case 0x74: dmasel[ld][0] = val & 7; if (ld == LDN_AUDIO) gus_iw_latch_dma(0,dmasel[ld][0]); break;
				case 0x75: dmasel[ld][1] = val & 7; if (ld == LDN_AUDIO) gus_iw_latch_dma(1,dmasel[ld][1]); break;
				case 0xF0: if (ld == LDN_AUDIO) psee = val & 3; break;
				case 0xF1: if (ld == LDN_AUDIO) psec = val & 0x0E; break;
				case 0xF2: /* bit 7 is the value for each of bits 6-0 that is set */
					if (ld == LDN_AUDIO) {
						if (val & 0x80) ppwr |= (uint8_t)(val & 0x7F);
						else ppwr &= (uint8_t)~(val & 0x7F);
					}
					break;
				case 0xF3: /* PSRSTI: like PCCCI, for this card only */
					if (ld != LDN_AUDIO) break;
					if (val & 4) CSN = 0;
					if (val & 9) ResetRegisters();
					if (val & 2) LOG(LOG_MISC,LOG_WARN)("GUS PnP: PSRSTI wait-for-key for this card alone is not emulated");
					break;
				default:
					return;
			}
			if (ld == LDN_AUDIO) ApplyAudio();
		}
};

static GUS_IW_PnP *gus_iw_pnp = NULL;

static uint8_t gus_iw_pic_irq(uint8_t v) {
	v &= 0xF;
	return (v == 2) ? 9 : v; /* IRQ 2 is the AT's IRQ 9 */
}

/* IEIRQI bits 1 and 0 drive the IRQ lines of the MPU-401 (PMISI, LDN 4) and Sound Blaster (PSBISI, LDN 3)
 * logical devices: the emulation TSR interrupts the application with them */
static void gus_iw_eirq_write(uint8_t val) {
	const uint8_t old = myGUS.iwEIRQ;
	myGUS.iwEIRQ = val;
	if (gus_iw_pnp == NULL) return;
	for (unsigned b = 0; b < 2; b++) {
		const unsigned ldn = b ? GUS_IW_PnP::LDN_MPU : GUS_IW_PnP::LDN_SB;
		const uint8_t irq = gus_iw_pic_irq(gus_iw_pnp->irqsel[ldn][0]);
		if (irq == 0 || !(gus_iw_pnp->act[ldn] & 1) || !((old ^ val) & (1u << b))) continue; /* PMACTI/PSACTI[0] */
		if (val & (1u << b)) PIC_ActivateIRQ(irq);
		else PIC_DeActivateIRQ(irq);
	}
}

class GUS:public Module_base{
	private:
		//	IO_ReadHandleObject ReadHandler[12];
		//	IO_WriteHandleObject WriteHandler[12];
		//	IO_ReadHandleObject ReadCS4231Handler[4];
		//	IO_WriteHandleObject WriteCS4231Handler[4];
#if !defined(OSFREE)
		AutoexecObject autoexecline[3];
#endif
		MixerObject MixerChan;
		MixerObject MixerChanMax;
		bool gus_enable;
	public:
		GUS(Section* configuration):Module_base(configuration){
			int x;

			gus_enable = false;
			gus_max_present = false;
			gus_max_chan = NULL;
			if(!IS_EGAVGA_ARCH) return;
			Section_prop * section=static_cast<Section_prop *>(configuration);
			if(!section->Get_bool("gus")||control->opt_silent) return;

			gus_recording_source = MIC_SourceFromString(section->Get_string("recording source"));

			gus_enable = true;
			memset(&myGUS,0,sizeof(myGUS));
			myGUS.midiControl = 0x03; // the MIDI UART stays in reset until the guest releases it

			ignore_active_channel_write_while_active = section->Get_bool("ignore channel count while active");
			warn_out_of_bounds_dram_access = section->Get_bool("warn on out of bounds dram access");

			unmask_irq = section->Get_bool("pic unmask irq");
			enable_autoamp = section->Get_bool("autoamp");

			startup_ultrinit = section->Get_bool("startup initialized");

			dma_enable_on_dma_control_polling = section->Get_bool("dma enable on dma control polling");

			string s_pantable = section->Get_string("gus panning table");
			if (s_pantable == "default" || s_pantable == "" || s_pantable == "accurate")
				gus_fixed_table = true;
			else if (s_pantable == "old")
				gus_fixed_table = false;
			else
				gus_fixed_table = true;

			gus_ics_mixer = false;
			string s_gustype = section->Get_string("gustype");
			if (s_gustype == "classic") {
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Classic emulation");
				gus_type = GUS_CLASSIC;
			}
			else if (s_gustype == "classic37") {
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Classic emulation");
				gus_type = GUS_CLASSIC;
				gus_ics_mixer = true;
			}
			else if (s_gustype == "max") {
				// UltraMAX cards do not have the ICS mixer
				LOG(LOG_MISC,LOG_DEBUG)("GUS: MAX emulation");
				gus_type = GUS_MAX;
			}
			else if (s_gustype == "interwave") {
				// Neither do Interwave cards
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Interwave PnP emulation");
				gus_type = GUS_INTERWAVE;
			}
			else {
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Classic emulation by default");
				gus_type = GUS_CLASSIC;
			}

			gus_iw_rom.clear();
			if (gus_type == GUS_INTERWAVE) {
				const std::string romfile = section->Get_string("gus rom file");
				if (!romfile.empty()) {
					FILE *fp = fopen(romfile.c_str(),"rb");
					if (fp != NULL) {
						gus_iw_rom.resize(16u << 20u);
						gus_iw_rom.resize(fread(gus_iw_rom.data(),1,gus_iw_rom.size(),fp));
						fclose(fp);
						LOG_MSG("GUS InterWave: ROM image %s, %uKB",romfile.c_str(),(unsigned)(gus_iw_rom.size() >> 10u));
					}
					else {
						LOG_MSG("GUS InterWave: cannot open ROM image %s",romfile.c_str());
					}
				}
			}

			myGUS.clearTCIfPollingIRQStatus = section->Get_bool("clear dma tc irq if excess polling");
			if (myGUS.clearTCIfPollingIRQStatus)
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Will clear DMA TC IRQ if excess polling, as instructed");

			myGUS.gUltraMAXControl = 0;
			myGUS.lastIRQStatusPollRapidCount = 0;
			myGUS.lastIRQStatusPollAt = 0;

			myGUS.initUnmaskDMA = section->Get_bool("unmask dma");
			if (myGUS.initUnmaskDMA)
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Unmasking DMA at boot time as requested");

			myGUS.fixed_sample_rate_output = section->Get_bool("gus fixed render rate");
			LOG(LOG_MISC,LOG_DEBUG)("GUS: using %s sample rate output",myGUS.fixed_sample_rate_output?"fixed":"realistic");

			myGUS.force_master_irq_enable=section->Get_bool("force master irq enable");
			if (myGUS.force_master_irq_enable)
				LOG(LOG_MISC,LOG_DEBUG)("GUS: Master IRQ enable will be forced on as instructed");

			{
				const char *s = section->Get_string("global register read alias");

				if (!strcmp(s,"true") || !strcmp(s,"1"))
					myGUS.globalread80alias = true;
				else if (!strcmp(s,"false") || !strcmp(s,"0"))
					myGUS.globalread80alias = false;
				else /* auto */
					myGUS.globalread80alias = false; /* TODO: Test real hardware, which versions of the GUS behave like this? */
			}

			myGUS.rate=(unsigned int)section->Get_int("gusrate");

			ultradir = section->Get_string("ultradir");
			void ResolvePath(std::string& in);
			ResolvePath(ultradir);

			x = section->Get_int("gusmemsize");
			if (x >= 0) myGUS.memsize = (unsigned int)x*1024u;
			else myGUS.memsize = 1024u*1024u;

			if (myGUS.memsize > (8*1024u*1024u))
				myGUS.memsize = (8*1024u*1024u);

			if ((myGUS.memsize&((256u << 10u) - 1u)) != 0)
				LOG(LOG_MISC,LOG_WARN)("GUS emulation warning: %uKB onboard is an unusual value. Usually GUS cards have some multiple of 256KB RAM onboard",myGUS.memsize>>10);

			if (gus_type <= GUS_MAX && myGUS.memsize > (1024u*1024u))
				LOG(LOG_MISC,LOG_WARN)("GUS emulation warning: %uKB onboard is an unusually large (more than 1MB) value for the model of GUS to emulate.",myGUS.memsize>>10);

			assert(myGUS.GUSRam == NULL);
			{
				const unsigned int mask =
					myGUS.memsize != 0 ? bitop::rounduppow2mask(myGUS.memsize - 1) : 0;

				myGUS.gDramAddrMask = mask;
				myGUS.gDramVoiceMask = mask;
				LOG(LOG_MISC,LOG_DEBUG)("GUS emulation: %uKB onboard (mask 0x%x)",myGUS.memsize>>10,(unsigned int)mask);

				if (mask != 0) {
					myGUS.GUSRam = new unsigned char[mask + 1u + 16u/*safety margin*/];
					memset(myGUS.GUSRam,0xFF,mask + 1u + 16u);
				}
			}

			// some demoscene stuff has music that's way too loud if we render at full volume.
			// the GUS mixer emulation won't fix it because it changes the volume at the Mixer
			// level AFTER the code has rendered and clipped samples to 16-bit range.
			myGUS.masterVolume = section->Get_double("gus master volume");
			myGUS.updateMasterVolume();

			// FIXME: HUH?? Read the port number and subtract 0x200, then use GUS_BASE
			// in other parts of the code to compare against 0x200 and 0x300? That's confusing. Fix!
			myGUS.portbase = (unsigned int)section->Get_hex("gusbase") - 0x200u;

			// TODO: so, if the GUS ULTRASND variable actually mentions two DMA and two IRQ channels,
			//       shouldn't we offer the ability to specify them independently? especially when
			//       GUS NMI is completed to the extent that SBOS and MEGA-EM can run within DOSBox?
			int dma_val = section->Get_int("gusdma");
			if ((dma_val<0) || (dma_val>255)) dma_val = 3;	// sensible default

			int irq_val = section->Get_int("gusirq");
			if ((irq_val<0) || (irq_val>255)) irq_val = 5;	// sensible default

			if (irq_val > 0) {
				string s = section->Get_string("irq hack");
				if (!s.empty() && s != "none") {
					LOG(LOG_MISC,LOG_NORMAL)("GUS emulation: Assigning IRQ hack '%s' as instructed",s.c_str());
					PIC_Set_IRQ_hack(irq_val,PIC_parse_IRQ_hack_string(s.c_str()));
				}
			}

			int midi_irq = section->Get_int("gus midi irq");
			if (midi_irq <= 0 || midi_irq > 15) midi_irq = (irq_val > 0) ? GUS_AutoMidiIRQ(irq_val) : irq_val;

			myGUS.dma1 = (uint8_t)dma_val;
			myGUS.dma2 = (uint8_t)dma_val;
			myGUS.irq1 = (uint8_t)irq_val;
			myGUS.irq2 = (uint8_t)midi_irq;

			if (gus_iocallout != IO_Callout_t_none) {
				IO_FreeCallout(gus_iocallout);
				gus_iocallout = IO_Callout_t_none;
			}

			if (gus_iocallout2 != IO_Callout_t_none) {
				IO_FreeCallout(gus_iocallout2);
				gus_iocallout2 = IO_Callout_t_none;
			}

			if (gus_iocallout == IO_Callout_t_none)
				gus_iocallout = IO_AllocateCallout(IO_TYPE_ISA);
			if (gus_iocallout == IO_Callout_t_none)
				E_Exit("Failed to get GUS IO callout handle");

			if (gus_iocallout2 == IO_Callout_t_none)
				gus_iocallout2 = IO_AllocateCallout(IO_TYPE_ISA);
			if (gus_iocallout2 == IO_Callout_t_none)
				E_Exit("Failed to get GUS IO callout handle");

			gus_p3xr = 0x300 + GUS_BASE;
			gus_map_ports(true);

#if 0
			// We'll leave the MIDI interface to the MPU-401 
			// Ditto for the Joystick 
			// GF1 Synthesizer 
			ReadHandler[0].Install(0x302 + GUS_BASE,read_gus,IO_MB);
			WriteHandler[0].Install(0x302 + GUS_BASE,write_gus,IO_MB);

			WriteHandler[1].Install(0x303 + GUS_BASE,write_gus,IO_MB);
			ReadHandler[1].Install(0x303 + GUS_BASE,read_gus,IO_MB);

			WriteHandler[2].Install(0x304 + GUS_BASE,write_gus,IO_MB|IO_MW);
			ReadHandler[2].Install(0x304 + GUS_BASE,read_gus,IO_MB|IO_MW);

			WriteHandler[3].Install(0x305 + GUS_BASE,write_gus,IO_MB);
			ReadHandler[3].Install(0x305 + GUS_BASE,read_gus,IO_MB);

			ReadHandler[4].Install(0x206 + GUS_BASE,read_gus,IO_MB);

			WriteHandler[4].Install(0x208 + GUS_BASE,write_gus,IO_MB);
			ReadHandler[5].Install(0x208 + GUS_BASE,read_gus,IO_MB);

			WriteHandler[5].Install(0x209 + GUS_BASE,write_gus,IO_MB);

			WriteHandler[6].Install(0x307 + GUS_BASE,write_gus,IO_MB);
			ReadHandler[6].Install(0x307 + GUS_BASE,read_gus,IO_MB);

			// Board Only 

			WriteHandler[7].Install(0x200 + GUS_BASE,write_gus,IO_MB);
			ReadHandler[7].Install(0x20A + GUS_BASE,read_gus,IO_MB);
			WriteHandler[8].Install(0x20B + GUS_BASE,write_gus,IO_MB);

			if (gus_type >= GUS_MAX || gus_ics_mixer/*classic with 3.7 mixer*/) {
				/* "This register is only valid for UltraSound boards that are at or above revision 3.4. It is not valid for boards which
				 * have a prior revision number.
				 * On 3.4 and above boards, there is a bank of 6 registers that exist at location 2XB. Register 2XF is used to select
				 * which one is being talked to." */
				ReadHandler[9].Install(0x20F + GUS_BASE,read_gus,IO_MB);
				WriteHandler[9].Install(0x20F + GUS_BASE,write_gus,IO_MB);

				/* FIXME: I'm not so sure Interwave PnP cards have this */
				ReadHandler[10].Install(0x306 + GUS_BASE,read_gus,IO_MB); // Revision level
				ReadHandler[11].Install(0x706 + GUS_BASE,read_gus,IO_MB); // Revision level
				WriteHandler[10].Install(0x306 + GUS_BASE,write_gus,IO_MB); // Mixer control
				WriteHandler[11].Install(0x706 + GUS_BASE,write_gus,IO_MB); // Mixer data / GUS UltraMAX Control register
			}
#endif
			if (gus_type == GUS_MAX || gus_type == GUS_INTERWAVE) {
				gus_max_codec.SetInterWave(gus_type == GUS_INTERWAVE);
				gus_max_codec.Reset();
				gus_max_codec.SetIRQ(myGUS.irq1);
				gus_max_codec.SetPlaybackDMA(myGUS.dma2);
				gus_max_codec.SetCaptureDMA(myGUS.dma1);
				gus_max_codec.SetRecordingSource((CS4231RecSource)gus_recording_source);
				gus_max_codec.SetMixerShim(section->Get_bool("gusmixer"));
				gus_max_last_rate = gus_max_codec.SampleRate();
				gus_max_present = true;
				gus_max_map_codec((Bitu)section->Get_hex("gusbase") + GUSMAX_CODEC_OFFSET);
			}

			//	DmaChannels[myGUS.dma1]->Register_TC_Callback(GUS_DMA_TC_Callback);

			MakeTables();

			for (uint8_t chan_ct=0; chan_ct<32; chan_ct++) {
				guschan[chan_ct] = new GUSChannel(chan_ct);
			}
			// Register the Mixer CallBack 
			gus_chan=MixerChan.Install(GUS_CallBack,GUS_RATE,"GUS");
			if (gus_max_present) {
				gus_max_chan = MixerChanMax.Install(GUS_MAX_CodecCallBack, (unsigned int)gus_max_codec.SampleRate(), GUSMAX_MIXER_NAME);
				gus_max_chan->Enable(true);
				gus_max_codec.SetDacChannel(gus_max_chan);
				gus_max_codec.SetAux(0, CS4231_AUX_GUS);
				gus_max_codec.SetAux(1, CS4231_AUX_CD);
				LOG_MSG("%s: codec at %03Xh", gus_type == GUS_INTERWAVE ? "GUS InterWave" : "GUSMAX", (unsigned int)gus_max_codec_base);
			}

			// FIXME: Could we leave the card in reset state until a fake ULTRINIT runs?
			myGUS.gRegData=0x000/*reset*/;
			GUSReset();

			if (myGUS.initUnmaskDMA)
				GetDMAChannel(myGUS.dma1)->SetMask(false);
			if (unmask_irq) {
				PIC_SetIRQMask(myGUS.irq1,false);
				if (myGUS.irq2 != myGUS.irq1) PIC_SetIRQMask(myGUS.irq2,false);
			}

			gus_chan->Enable(true);

			GetDMAChannel(myGUS.dma1)->Register_Callback(GUS_DMA_Callback);

			/* the UltraSound Plug & Play is an ISA PnP card. It starts as a PnP BIOS leaves it, active at the
			 * configured resources; the InterWave software (IWINIT) moves it where IW.INI says. */
			if (gus_type == GUS_INTERWAVE && !IS_PC98_ARCH) {
				gus_iw_pnp = new GUS_IW_PnP();
				ISA_PNP_devreg(gus_iw_pnp); /* the ISA PnP code owns it from here */
				gus_iw_pnp->BIOSConfigure(0x200 + GUS_BASE,myGUS.irq1,myGUS.irq2,myGUS.dma1,myGUS.dma2);
			}

			LOG(LOG_MISC,LOG_NORMAL)("GUS: GF1 at %03Xh IRQ=%u MIDI IRQ=%u DMA=%u RAM=%uKB",
				(unsigned)(0x200 + GUS_BASE), (unsigned)myGUS.irq1, (unsigned)myGUS.irq2,
				(unsigned)myGUS.dma1, (unsigned)(myGUS.memsize >> 10));

			if (gus_ics_mixer) {
				// pre-set ourself as if ULTRINIT and ULTRAMIX had been run
				GUS_ICS2101.mixpair[gus_ICS2101::MIC_IN_PORT].setAttenuation(0,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::MIC_IN_PORT].setAttenuation(1,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::LINE_IN_PORT].setAttenuation(0,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::LINE_IN_PORT].setAttenuation(1,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::CD_IN_PORT].setAttenuation(0,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::CD_IN_PORT].setAttenuation(1,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::GF1_OUT_PORT].setAttenuation(0,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::GF1_OUT_PORT].setAttenuation(1,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::MASTER_OUTPUT_PORT].setAttenuation(0,0x7F);
				GUS_ICS2101.mixpair[gus_ICS2101::MASTER_OUTPUT_PORT].setAttenuation(1,0x7F);

				// master volume update, updates ALL pairs
				GUS_ICS2101.updateVolPair(gus_ICS2101::MASTER_OUTPUT_PORT);
			}

			// Default to GUS MAX 1MB maximum
			myGUS.gDramAddrMask = 0xFFFFF;
			myGUS.gDramVoiceMask = 0xFFFFF;

			// if instructed, configure the card as if ULTRINIT had been run
			if (startup_ultrinit) {
				myGUS.gRegData=0x700;
				GUSReset();

				myGUS.gRegData=0x700;
				GUSReset();
			}
		}

		void DOS_Startup() {
#if !defined(OSFREE)
			int portat = 0x200 + int(GUS_BASE);

			if (!gus_enable) return;

			// ULTRASND=Port,DMA1,DMA2,IRQ1,IRQ2
			// [GUS port], [GUS DMA (recording)], [GUS DMA (playback)], [GUS IRQ (playback)], [GUS IRQ (MIDI)]
			ostringstream temp;
			temp << "@SET ULTRASND=" << hex << setw(3) << portat << ","
				<< dec << (Bitu)myGUS.dma1 << "," << (Bitu)myGUS.dma2 << ","
				<< (Bitu)myGUS.irq1 << "," << (Bitu)myGUS.irq2 << ends;
			// Create autoexec.bat lines
			autoexecline[0].Install(temp.str());
			autoexecline[1].Install(std::string("@SET ULTRADIR=") + ultradir);

			if (gus_type == GUS_MAX) {
				ostringstream temp2;
				temp2 << "@SET ULTRA16=" << hex << setw(3) << (unsigned int)gus_max_codec_base << ",0,0,1,0" << ends;
				autoexecline[2].Install(temp2.str());
			}
#endif
		}

		std::string ultradir;

		void DOS_Shutdown() { /* very likely, we're booting into a guest OS where our environment variable has no meaning anymore */
#if !defined(OSFREE)
			autoexecline[0].Uninstall();
			autoexecline[1].Uninstall();
			autoexecline[2].Uninstall();
#endif
		}

		~GUS() {
			PIC_RemoveEvents(GUS_MidiTxDone);
			gus_max_present = false;
			gus_max_chan = NULL;
			gus_max_codec_rh.Uninstall();
			gus_max_codec_wh.Uninstall();
			gus_iw_pnp = NULL; /* still registered with the ISA PnP code, which frees it */
			gus_iw_rom.clear();
			gus_iw_rom.shrink_to_fit();
			for (unsigned g = 0; g < 2; g++) {
				if (gus_iw_gp_callout[g] != IO_Callout_t_none) {
					IO_FreeCallout(gus_iw_gp_callout[g]);
					gus_iw_gp_callout[g] = IO_Callout_t_none;
				}
				gus_iw_gp_addr[g] = 0;
			}
			if (gus_iocallout != IO_Callout_t_none) {
				IO_FreeCallout(gus_iocallout);
				gus_iocallout = IO_Callout_t_none;
			}

			if (gus_iocallout2 != IO_Callout_t_none) {
				IO_FreeCallout(gus_iocallout2);
				gus_iocallout2 = IO_Callout_t_none;
			}

			for (uint8_t chan_ct=0; chan_ct<32; chan_ct++) {
				if (guschan[chan_ct] != NULL) {
					delete guschan[chan_ct];
					guschan[chan_ct] = NULL;
				}
			}

			if (myGUS.GUSRam != NULL) {
				delete[] myGUS.GUSRam;
				myGUS.GUSRam = NULL;
			}

#if 0 // FIXME
			if(!IS_EGAVGA_ARCH) return;

			myGUS.gRegData=0x1;
			GUSReset();
			myGUS.gRegData=0x0;

			for(Bitu i=0;i<32;i++) {
				delete guschan[i];
			}

			memset(&myGUS,0,sizeof(myGUS));
			memset(GUSRam,0,1024*1024);
#endif
		}
};

static GUS* test = NULL;

void GUS_DOS_Shutdown() {
	if (test != NULL) test->DOS_Shutdown();
}

void GUS_ShutDown(Section* /*sec*/) {
	if (test != NULL) {
		delete test;	
		test = NULL;
	}
}

void GUS_OnReset(Section *sec) {
	(void)sec;//UNUSED
	if (test == NULL && !IS_PC98_ARCH) {
		LOG(LOG_MISC,LOG_DEBUG)("Allocating GUS emulation");
		test = new GUS(control->GetSection("gus"));
	}
}

void GUS_DOS_Exit(Section *sec) {
	(void)sec;//UNUSED
	GUS_DOS_Shutdown();
}

void GUS_DOS_Boot(Section *sec) {
	(void)sec;//UNUSED
	if (test != NULL) test->DOS_Startup();
}

/* the recording source can change at any time */
static void GUS_OnPropChange(Section *sec) {
	gus_recording_source = MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source"));
	if (gus_max_present) gus_max_codec.SetRecordingSource((CS4231RecSource)gus_recording_source);
}

void GUS_Init() {
	control->GetSection("gus")->onpropchange.push_back(&GUS_OnPropChange);
	LOG(LOG_MISC,LOG_DEBUG)("Initializing Gravis Ultrasound emulation");

	AddExitFunction(AddExitFunctionFuncPair(GUS_ShutDown),true);
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(GUS_OnReset));
	AddVMEventFunction(VM_EVENT_DOS_EXIT_BEGIN,AddVMEventFunctionFuncPair(GUS_DOS_Exit));
	AddVMEventFunction(VM_EVENT_DOS_SURPRISE_REBOOT,AddVMEventFunctionFuncPair(GUS_DOS_Exit));
	AddVMEventFunction(VM_EVENT_DOS_EXIT_REBOOT_BEGIN,AddVMEventFunctionFuncPair(GUS_DOS_Exit));
	AddVMEventFunction(VM_EVENT_DOS_INIT_SHELL_READY,AddVMEventFunctionFuncPair(GUS_DOS_Boot));
}

// save state support
void *GUS_TimerEvent_PIC_Event = (void*)((uintptr_t)GUS_TimerEvent);

/* After a save state load (the PIC's restore calls it): the DRAM DMA transfer and GF1 sampling events
 * are not in the PIC's table of saved events, so they are scheduled again from the restored registers */
void GUS_RestoreEvents(void) {
	if (!test || !gus_chan) return;
	GUS_StopDMA();
	if (myGUS.DMAControl & 0x01/*DMA enable*/) {
		DmaChannel *chan = GetDMAChannel(myGUS.dma1);
		if (chan && !chan->masked) GUS_StartDMA();
	}
	GUS_StopSampling();
	if (myGUS.SampControl & 0x01) GUS_StartSampling();
}

/* GUS MAX codec: appended to the mixer component after the older sound devices */
/* GUS RAM: appended to the mixer component after the older sound devices. A tag and the size, then the
 * bytes; a state saved before there was this record leaves GUS RAM as it is (and so did all of them before:
 * the RAM was not saved at all). */
void POD_Save_GUSRAM(std::ostream& stream) {
	char name[8] = "GUSRAM";
	const uint32_t size = (test && myGUS.GUSRam) ? myGUS.memsize : 0;
	stream.write(name, sizeof(name));
	stream.write(reinterpret_cast<const char*>(&size), sizeof(size));
	if (size) stream.write(reinterpret_cast<const char*>(myGUS.GUSRam), (std::streamsize)size);
}

void POD_Load_GUSRAM(std::istream& stream) {
	char name[8] = {0};
	uint32_t size = 0;
	stream.read(name, sizeof(name));
	stream.read(reinterpret_cast<char*>(&size), sizeof(size));
	if (!stream || strncmp(name, "GUSRAM", sizeof(name)) != 0 || size > (16u << 20)) {
		stream.clear();
		return;
	}
	std::vector<uint8_t> buf(size);
	if (size) stream.read(reinterpret_cast<char*>(buf.data()), (std::streamsize)size);
	if (!stream) { stream.clear(); return; }
	if (!test || !myGUS.GUSRam || size == 0) return;
	/* a GUS with another amount of RAM now: what fits, the rest as a reset leaves it */
	const uint32_t n = size < myGUS.memsize ? size : myGUS.memsize;
	memcpy(myGUS.GUSRam, buf.data(), n);
	if (n < myGUS.memsize) memset(myGUS.GUSRam + n, 0xFF, myGUS.memsize - n);
}

void POD_Save_GUSMAX(std::ostream& stream) {
	CS4231_SaveRecord(stream, "GUSMAX", (test && gus_max_present) ? &gus_max_codec : NULL);
}

void POD_Load_GUSMAX(std::istream& stream) {
	if (!CS4231_LoadRecord(stream, "GUSMAX", (test && gus_max_present) ? &gus_max_codec : NULL)) return;
	gus_max_last_rate = gus_max_codec.SampleRate();
	if (gus_max_chan) {
		gus_max_chan->FillUp();
		gus_max_chan->SetFreq(gus_max_last_rate);
	}
}
void *GUS_DMA_Callback_Func = (void*)((uintptr_t)GUS_DMA_Callback);


void POD_Save_GUS( std::ostream& stream )
{
const char pod_name[32] = "GUS";

	if( stream.fail() ) return;
	if( !test ) return;
	if( !gus_chan ) return;


	WRITE_POD( &pod_name, pod_name );

	//*******************************************
	//*******************************************
	//*******************************************

	uint8_t curchan_idx;

	curchan_idx = 0xff;
	for( int lcv=0; lcv<32; lcv++ ) {
		if( curchan == guschan[lcv] ) { curchan_idx = lcv; break; }
	}

	// *******************************************
	// *******************************************
	// *******************************************

	// - pure data
	WRITE_POD( &adlib_commandreg, adlib_commandreg );
	WRITE_POD( &vol16bit, vol16bit );
	WRITE_POD( &pantable, pantable );

	// - pure struct data
	WRITE_POD( &myGUS, myGUS );


	// - pure data
	for( int lcv=0; lcv<32; lcv++ ) {
		WRITE_POD( guschan[lcv], *guschan[lcv] );
	}

	// *******************************************
	// *******************************************
	// *******************************************

	// - reloc ptr
	WRITE_POD( &curchan_idx, curchan_idx );

	// *******************************************
	// *******************************************
	// *******************************************

	gus_chan->SaveState(stream);
}


void POD_Load_GUS( std::istream& stream )
{
	char pod_name[32] = {0};

	if( stream.fail() ) return;
	if( !test ) return;
	if( !gus_chan ) return;


	// error checking
	READ_POD( &pod_name, pod_name );
	if( strcmp( pod_name, "GUS" ) ) {
		stream.clear( std::istream::failbit | std::istream::badbit );
		return;
	}

	//************************************************
	//************************************************
	//************************************************

	uint8_t curchan_idx;

	//*******************************************
	//*******************************************
	//*******************************************

	// - pure data
	READ_POD( &adlib_commandreg, adlib_commandreg );
	READ_POD( &vol16bit, vol16bit );
	READ_POD( &pantable, pantable );

	/* the struct is saved as raw bytes: the RAM buffer and its size are this session's (configured, allocated
	 * at startup), not the saving session's, whose pointer means nothing here */
	{
		uint8_t *ram = myGUS.GUSRam;
		const uint32_t memsize = myGUS.memsize;
		READ_POD( &myGUS, myGUS );
		myGUS.GUSRam = ram;
		myGUS.memsize = memsize;
	}

	for( int lcv=0; lcv<32; lcv++ ) {
		if( !guschan[lcv] ) continue;

		READ_POD( guschan[lcv], *guschan[lcv] );
	}



	// - reloc ptr
	READ_POD( &curchan_idx, curchan_idx );

	//*******************************************
	//*******************************************
	//*******************************************

	curchan = NULL;
	if( curchan_idx != 0xff ) curchan = guschan[curchan_idx];

	gus_iw_gp_map(); /* the general purpose registers' emulation addresses */

	//*******************************************
	//*******************************************
	//*******************************************

	gus_chan->LoadState(stream);
}
