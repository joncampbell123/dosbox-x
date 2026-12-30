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

/* AC'97 audio controller of the Intel 82801AA (ICH) with an AC'97 codec, from Intel's 82801AA/82801AB data sheet
 * (290655-003, chapter 12) and the "AC'97 Programmer's Reference Manual" of the same chips (298028-001). Windows XP
 * and Windows Vista come with a driver for it (wdma_int.inf, ac97intc.sys).
 *
 * PCI configuration space: vendor 8086h, device 2415h, class 040100h (multimedia audio), two I/O BARs, INTB#. Only the
 * audio function is here, as a device of its own, not the rest of the ICH (nor its modem function). There is no PCI
 * interrupt router in DOSBox-X: the interrupt goes to the IRQ of the configuration, which the interrupt line register
 * (3Ch) reports as a BIOS would. The subsystem ID is the codec's vendor ID, as Intel's manual has the BIOS set it.
 *
 * BAR0 (NAMBAR, 256 bytes): the registers of the primary codec at 00h-7Fh. There is no secondary codec: 80h-FFh read
 * FFFFh and set the read completion status bit of GLOB_STA.
 *
 * BAR1 (NABMBAR, 64 bytes): the bus master registers. PCM in at 00h, PCM out at 10h, microphone in at 20h, each with
 *   +00h BDBAR  address of the buffer descriptor list: 32 entries of 8 bytes, the buffer address, then the length in
 *               16 bit samples (bits 15-0), BUP (bit 30: play zeros, not the last sample, after the last buffer) and
 *               IOC (bit 31: interrupt on completion)
 *   +04h CIV    the descriptor being processed
 *   +05h LVI    the last valid descriptor
 *   +06h SR     DCH (bit 0, halted), CELV (1, the last valid buffer is done), LVBCI (2), BCIS (3), FIFOE (4, never set
 *               here); writing 1 clears bits 4-2
 *   +08h PICB   samples left in the current buffer
 *   +0Ah PIV    the next descriptor
 *   +0Bh CR     RPBM (bit 0, run), RR (1, reset the registers), LVBIE (2), FEIE (3), IOCE (4)
 * and 2Ch GLOB_CNT (bit 1 AC'97 cold reset#, bit 2 warm reset), 30h GLOB_STA (the interrupts of the channels, bit 8 the
 * primary codec is ready), 34h CAS (reading it sets it, an access to the codec clears it).
 *
 * A channel that finishes the last valid buffer halts; a write to LVI makes it go on with the next descriptor.
 *
 * The codec has the registers of a plain two channel AC'97 2.1 codec with variable rate audio (VRA) and the vendor ID
 * of a SigmaTel STAC9750 (8384h 7650h). The other features of that chip (headphone and S/PDIF outputs, 3D) are not
 * emulated and not reported. The master and PCM out volumes apply to the output, record select and record gain to the
 * recording. The volumes of the analog inputs are kept, the inputs are not mixed into the output.
 *
 * Playback: the PCM out channel reads its buffers from guest memory as the mixer asks for samples, at the rate of the
 * codec's DAC. The mixer channel clocks the recording as well: PCM in alone, or with a playback of the same rate, runs at
 * the rate of the codec's ADC. With two different rates, or with the microphone channel, the mixer channel runs at 48 kHz;
 * the playback and the recording are then interpolated here. */

#define _USE_MATH_DEFINES /* M_PI with Visual C++ */
#include <string.h>
#include <math.h>

#include <algorithm>

#include "dosbox.h"
#include "inout.h"
#include "mixer.h"
#include "pic.h"
#include "setup.h"
#include "control.h"
#include "mem.h"
#include "paging.h"
#include "pci_bus.h"
#include "logging.h"
#include "mic_input.h"

Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

enum {
	ICH_PI = 0,		/* PCM in */
	ICH_PO,			/* PCM out */
	ICH_MC,			/* microphone in */
	ICH_CHANNELS
};

enum {
	ICH_SR_DCH		= 1u << 0u,
	ICH_SR_CELV		= 1u << 1u,
	ICH_SR_LVBCI		= 1u << 2u,
	ICH_SR_BCIS		= 1u << 3u,
	ICH_SR_FIFOE		= 1u << 4u,

	ICH_CR_RPBM		= 1u << 0u,
	ICH_CR_RR		= 1u << 1u,
	ICH_CR_LVBIE		= 1u << 2u,
	ICH_CR_FEIE		= 1u << 3u,
	ICH_CR_IOCE		= 1u << 4u,

	ICH_BD_BUP		= 1u << 30u,
	ICH_BD_IOC		= 1u << 31u,

	ICH_GC_GIE		= 1u << 0u,
	ICH_GC_COLD		= 1u << 1u,	/* 0 resets */
	ICH_GC_WARM		= 1u << 2u,

	ICH_GS_PIINT		= 1u << 5u,
	ICH_GS_POINT		= 1u << 6u,
	ICH_GS_MINT		= 1u << 7u,
	ICH_GS_PCR		= 1u << 8u,
	ICH_GS_RCS		= 1u << 15u,
	ICH_GS_D3		= 3u << 16u	/* AD3, MD3: semaphores for the drivers */
};

/* one bus master channel */
struct AC97_Channel {
	uint32_t	bdbar = 0;
	uint8_t		civ = 0;
	uint8_t		lvi = 0;
	uint8_t		piv = 0;
	uint8_t		cr = 0;
	uint16_t	sr = ICH_SR_DCH;
	uint16_t	picb = 0;
	bool		loaded = false;	/* the descriptor at CIV has been read */
	uint32_t	addr = 0;	/* guest address of the next sample */
	uint32_t	flags = 0;	/* the second doubleword of the descriptor */
};

class AC97;
static AC97 *ac97 = NULL;

class AC97 {
public:
	AC97_Channel	ch[ICH_CHANNELS];
	uint32_t	glob_cnt = ICH_GC_COLD;
	uint32_t	glob_sta = 0;		/* the bits that are kept: RCS, AD3, MD3 */
	bool		cas = false;
	uint16_t	reg[64] = {};		/* codec registers 00h-7Eh */

	int16_t		last[2] = { 0, 0 };	/* the last sample frame played */
	int16_t		prev[2] = { 0, 0 };	/* the one before */
	uint32_t	play_acc = 0;		/* position between the two, in 1 / rate */
	uint32_t	rec_acc = 0;		/* PCM in: the same for the ADC */

	/* what the codec's microphone and line inputs record ([ac97] recording source) */
	enum { REC_SILENCE = 0, REC_HISS, REC_1KHZ_TONE, REC_MICROPHONE };
	unsigned int	rec_source = REC_SILENCE;
	MicClient	mic_client;
	double		rec_tone = 0;		/* 1 kHz tone phase, 0 to 1 */
	uint32_t	rec_hiss = 1;
	double		rec_last[2][2] = {};	/* the last frame of the inputs and of the mix */

	MixerObject	mixobj;
	MixerChannel	*chan = NULL;
	uint32_t	rate = 0;		/* the mixer channel's rate: render() runs once per frame */

	uint16_t	nam = 0,nabm = 0;	/* I/O bases */
	unsigned int	irq = 11;
	bool		io_enabled = true;
	bool		bm_enabled = true;
	bool		irq_raised = false;

	IO_ReadHandleObject	rh[2];
	IO_WriteHandleObject	wh[2];

	AC97(uint16_t nam_,uint16_t nabm_,unsigned int irq_);
	~AC97();

	void install_io(void);
	void reset(void);
	void sync(void) { if (chan != NULL) chan->FillUp(); }
	void update_irq(void);
	void update_rate(void);
	uint32_t status(void) const;

	/* codec */
	void codec_reset(void);
	void codec_write(unsigned int r,uint16_t v);
	uint32_t dac_rate(void) const { return reg[0x2C / 2]; }
	bool recording(void) const { return ((ch[ICH_PI].cr | ch[ICH_MC].cr) & ICH_CR_RPBM) != 0; }
	uint32_t adc_rate(void) const { return reg[0x32 / 2]; }
	uint32_t mixer_rate(void) const;
	double gain(unsigned int r,unsigned int side,double db0) const;

	/* bus master */
	void channel_reset(AC97_Channel &c);
	void load(AC97_Channel &c);
	void complete(AC97_Channel &c);
	bool ready(AC97_Channel &c);
	void advance(AC97_Channel &c,unsigned int samples);
	uint8_t readb(unsigned int off);
	void writeb(unsigned int off,uint8_t v);

	void record_input(double in[2]);
	void record(const double in[2],const double mix[2]);
	void render(Bitu len);
};

/* ---- the codec ---- */

/* 5 bit volumes, no tone controls, no headphone output, 16 bit converters. Power-on values: the outputs muted at 0 dB,
 * the inputs muted at 0 dB gain, everything powered and ready. */
void AC97::codec_reset(void) {
	memset(reg,0,sizeof(reg));
	reg[0x02/2] = 0x8000; reg[0x06/2] = 0x8000;
	reg[0x0C/2] = 0x8008; reg[0x0E/2] = 0x8008;
	reg[0x10/2] = 0x8808; reg[0x12/2] = 0x8808; reg[0x14/2] = 0x8808; reg[0x16/2] = 0x8808;
	reg[0x18/2] = 0x8808; reg[0x1C/2] = 0x8000;
	reg[0x26/2] = 0x000F;
	reg[0x28/2] = 0x0001;				/* primary codec, variable rate audio */
	reg[0x2C/2] = 48000; reg[0x32/2] = 48000;
	reg[0x7C/2] = 0x8384; reg[0x7E/2] = 0x7650;
}

void AC97::codec_write(unsigned int r,uint16_t v) {
	r &= 0x7Eu;
	switch (r) {
		case 0x00: codec_reset(); return;
		case 0x02:					/* master: 5 bit, 6 bit writes saturate */
			if (v & 0x2000u) v = (uint16_t)((v & ~0x3F00u) | 0x1F00u);
			if (v & 0x0020u) v = (uint16_t)((v & ~0x003Fu) | 0x001Fu);
			v &= 0x9F1Fu;
			break;
		case 0x06:					/* mono out */
			if (v & 0x0020u) v = (uint16_t)((v & ~0x003Fu) | 0x001Fu);
			v &= 0x801Fu;
			break;
		case 0x0A: v &= 0x801Eu; break;			/* PC beep */
		case 0x0C: v &= 0x801Fu; break;			/* phone */
		case 0x0E: v &= 0x805Fu; break;			/* microphone (20 dB boost) */
		case 0x10: case 0x12: case 0x14: case 0x16: case 0x18: v &= 0x9F1Fu; break; /* inputs, PCM out */
		case 0x1A: v &= 0x0707u; break;			/* record select */
		case 0x1C: v &= 0x8F0Fu; break;			/* record gain */
		case 0x20: v &= 0x0380u; break;			/* general purpose: MIX, MS, LPBK */
		case 0x26:					/* power down: a section turned off is not ready */
			v &= 0xFF00u;
			if (!(v & 0x0100u)) v |= 0x0001u;	/* PR0: ADC */
			if (!(v & 0x0200u)) v |= 0x0002u;	/* PR1: DAC */
			if (!(v & 0x0C00u)) v |= 0x0004u;	/* PR2, PR3: analog mixer */
			if (!(v & 0x0800u)) v |= 0x0008u;	/* PR3: Vref */
			break;
		case 0x2A:					/* extended audio control: VRA */
			v &= 0x0001u;
			if (!v) reg[0x2C/2] = reg[0x32/2] = 48000;
			break;
		case 0x2C: case 0x32:				/* DAC and ADC rate, fixed at 48 kHz without VRA */
			if (!(reg[0x2A/2] & 1u)) return;
			if (v < 4000u) v = 4000u;
			if (v > 48000u) v = 48000u;
			break;
		default: return;				/* read only or not there */
	}
	reg[r >> 1u] = v;
}

/* the gain of a volume register in 1.5 dB steps from db0 down, side 0 left 1 right, 0 if muted */
double AC97::gain(unsigned int r,unsigned int side,double db0) const {
	const uint16_t v = reg[r >> 1u];
	if (v & 0x8000u) return 0.0;
	return pow(10.0,(db0 - 1.5 * (double)((v >> (side ? 0u : 8u)) & 0x1Fu)) / 20.0);
}

/* ---- the bus master channels ---- */

/* the interrupts and the codec ready bit of GLOB_STA */
uint32_t AC97::status(void) const {
	static const uint32_t bit[ICH_CHANNELS] = { ICH_GS_PIINT, ICH_GS_POINT, ICH_GS_MINT };
	uint32_t v = glob_sta;
	for (unsigned int i=0;i < ICH_CHANNELS;i++) {
		const AC97_Channel &c = ch[i];
		if (((c.sr & ICH_SR_LVBCI) && (c.cr & ICH_CR_LVBIE)) || ((c.sr & ICH_SR_BCIS) && (c.cr & ICH_CR_IOCE)) ||
			((c.sr & ICH_SR_FIFOE) && (c.cr & ICH_CR_FEIE))) v |= bit[i];
	}
	if (glob_cnt & ICH_GC_COLD) v |= ICH_GS_PCR;
	return v;
}

void AC97::update_irq(void) {
	const bool pending = (status() & (ICH_GS_PIINT | ICH_GS_POINT | ICH_GS_MINT)) != 0;
	if (pending && !irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AC97,true);
	else if (!pending && irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AC97,false);
	irq_raised = pending;
}

/* RR: all registers except the interrupt enables */
void AC97::channel_reset(AC97_Channel &c) {
	const uint8_t en = c.cr & (ICH_CR_LVBIE | ICH_CR_FEIE | ICH_CR_IOCE);
	c = AC97_Channel();
	c.cr = en;
}

/* read the descriptor at CIV */
void AC97::load(AC97_Channel &c) {
	const PhysPt a = (PhysPt)(c.bdbar + c.civ * 8u);
	c.addr = phys_readd(a) & ~1u;
	c.flags = phys_readd(a + 4u);
	c.picb = (uint16_t)c.flags;
	c.piv = (c.civ + 1u) & 0x1Fu;
	c.loaded = true;
}

/* the current buffer is done: interrupt, then the next one, or halt after the last valid one */
void AC97::complete(AC97_Channel &c) {
	if (c.flags & ICH_BD_IOC) c.sr |= ICH_SR_BCIS;
	if (c.civ == c.lvi) {
		c.sr |= ICH_SR_LVBCI | ICH_SR_CELV | ICH_SR_DCH;
	}
	else {
		c.civ = c.piv;
		load(c); /* at once: CIV and PICB together are the position */
	}
	update_irq();
}

/* true if the channel runs and has a sample to transfer. Buffers of length 0 are skipped, no more than one round of the
 * list at a time. */
bool AC97::ready(AC97_Channel &c) {
	if (!(c.cr & ICH_CR_RPBM) || !bm_enabled) return false;
	for (unsigned int i=0;i < 32;i++) {
		if (c.sr & ICH_SR_CELV) return false;
		if (!c.loaded) load(c);
		if (c.picb != 0) return true;
		complete(c);
	}
	return false;
}

void AC97::advance(AC97_Channel &c,unsigned int samples) {
	c.addr += samples * 2u;
	c.picb = (c.picb > samples) ? (uint16_t)(c.picb - samples) : 0u;
	if (c.picb == 0) complete(c);
}

uint8_t AC97::readb(unsigned int off) {
	if (off < ICH_CHANNELS * 0x10u) {
		const AC97_Channel &c = ch[off >> 4u];
		switch (off & 0xFu) {
			case 0x0: case 0x1: case 0x2: case 0x3: return (uint8_t)(c.bdbar >> ((off & 3u) * 8u));
			case 0x4: return c.civ;
			case 0x5: return c.lvi;
			case 0x6: return (uint8_t)c.sr;
			case 0x8: return (uint8_t)c.picb;
			case 0x9: return (uint8_t)(c.picb >> 8u);
			case 0xA: return c.piv;
			case 0xB: return c.cr;
			default: break;
		}
	}
	const unsigned int sh = (off & 3u) * 8u;
	switch (off & ~3u) {
		case 0x2C: return (uint8_t)(glob_cnt >> sh);
		case 0x30: return (uint8_t)(status() >> sh);
		case 0x34:
			if (off == 0x34) {
				const uint8_t r = cas ? 1 : 0;
				cas = true;
				return r;
			}
			break;
		default: break;
	}
	return 0;
}

void AC97::writeb(unsigned int off,uint8_t v) {
	const unsigned int sh = (off & 3u) * 8u;
	if (off < ICH_CHANNELS * 0x10u && (off & ~3u) != 0x2C) {
		AC97_Channel &c = ch[off >> 4u];
		switch (off & 0xFu) {
			case 0x0: case 0x1: case 0x2: case 0x3:
				c.bdbar = ((c.bdbar & ~(0xFFu << sh)) | ((uint32_t)v << sh)) & ~7u;
				break;
			case 0x5:
				c.lvi = v & 0x1Fu;
				if (c.sr & ICH_SR_CELV) {
					/* halted after the last valid buffer: there are more now */
					c.sr &= ~ICH_SR_CELV;
					if (c.cr & ICH_CR_RPBM) c.sr &= ~ICH_SR_DCH;
					c.civ = c.piv;
					load(c);
				}
				break;
			case 0x6:
				c.sr &= ~(uint16_t)(v & (ICH_SR_LVBCI | ICH_SR_BCIS | ICH_SR_FIFOE));
				update_irq();
				break;
			default:
				break;
		}
		return;
	}
	if ((off & ~3u) == 0x2C) {
		glob_cnt = ((glob_cnt & ~(0xFFu << sh)) | ((uint32_t)v << sh)) & 0x3Fu;
		if (off != 0x2C) return;
		if (glob_cnt & ICH_GC_WARM) {
			/* wakes up the link and is over at once: the codec keeps its registers, PR4 (link off) is cleared */
			glob_cnt &= ~ICH_GC_WARM;
			reg[0x26/2] &= ~0x1000u;
		}
		if (!(glob_cnt & ICH_GC_COLD)) {
			for (unsigned int i=0;i < ICH_CHANNELS;i++) ch[i] = AC97_Channel();
			codec_reset();
			cas = false;
			update_irq();
		}
	}
	else if ((off & ~3u) == 0x30) {
		if (off == 0x31 && (v & 0x80u)) glob_sta &= ~ICH_GS_RCS;
		if (off == 0x32) glob_sta = (glob_sta & ~ICH_GS_D3) | (((uint32_t)v << 16u) & ICH_GS_D3);
	}
	else if (off == 0x34) {
		if (!(v & 1u)) cas = false;
	}
}

/* the control register, after the other bytes of the same write (LVI and BDBAR can come with it) */
static void AC97_WriteControl(AC97_Channel &c,uint8_t v) {
	if ((v & ICH_CR_RR) && !(v & ICH_CR_RPBM)) {
		c.cr = v & (ICH_CR_LVBIE | ICH_CR_FEIE | ICH_CR_IOCE);
		ac97->channel_reset(c);
	}
	else {
		c.cr = v & (ICH_CR_RPBM | ICH_CR_LVBIE | ICH_CR_FEIE | ICH_CR_IOCE);
		if (!(c.cr & ICH_CR_RPBM)) c.sr |= ICH_SR_DCH;
		else if (!(c.sr & ICH_SR_CELV)) {
			c.sr &= ~ICH_SR_DCH;
			if (!c.loaded) ac97->load(c);
		}
	}
	ac97->update_irq();
}

/* ---- sound ---- */

/* one frame of the codec's microphone and line inputs */
void AC97::record_input(double in[2]) {
	in[0] = in[1] = 0.0;
	switch (rec_source) {
		case REC_HISS:
			rec_hiss = rec_hiss * 1103515245u + 12345u;
			in[0] = in[1] = (double)((int)((rec_hiss >> 16) & 0x3FFu) - 512) / 32768.0;
			break;
		case REC_1KHZ_TONE:
			in[0] = in[1] = 0.5 * sin(2.0 * M_PI * rec_tone);
			rec_tone += 1000.0 / (double)rate;
			if (rec_tone >= 1.0) rec_tone -= 1.0;
			break;
		default: /* microphone: see render() */
			break;
	}
}

static uint16_t ac97_s16(double v) {
	return (uint16_t)(int16_t)std::max(-32768.0,std::min(32767.0,v * 32768.0));
}

/* the recording channels, for one frame of the mixer channel: in is the input, mix what the codec plays, before the master
 * volume. PCM in records what record select (1Ah) says, with the record gain (1Ch, up to 22.5 dB), at the ADC rate. */
void AC97::record(const double in[2],const double mix[2]) {
	AC97_Channel &pi = ch[ICH_PI], &mc = ch[ICH_MC];

	if ((pi.cr & ICH_CR_RPBM) && !(pi.sr & ICH_SR_CELV)) {
		rec_acc += adc_rate();
		if (rec_acc >= rate) {
			rec_acc -= rate;
			if (ready(pi)) {
				const uint16_t sel = reg[0x1A/2], rg = reg[0x1C/2];
				const bool on = !(rg & 0x8000u) && (reg[0x26/2] & 0x0001u);
				/* another rate than that of the mixer channel: between this frame and the one before. rec_acc is how
				 * far the time of the sample is before that of this frame. */
				const double b = (double)rec_acc / (double)adc_rate();
				double ip[2],mp[2];
				for (unsigned int s=0;s < 2;s++) {
					ip[s] = in[s] + (rec_last[0][s] - in[s]) * b;
					mp[s] = mix[s] + (rec_last[1][s] - mix[s]) * b;
				}
				for (unsigned int s=0;s < 2;s++) {
					double v;
					switch ((sel >> (s ? 0u : 8u)) & 7u) {
						case 0: case 4: v = ip[s]; break;			/* microphone, line in */
						case 5: v = mp[s]; break;				/* stereo mix */
						case 6: v = (mp[0] + mp[1]) / 2.0; break;		/* mono mix */
						default: v = 0.0; break;				/* CD, video, aux, phone */
					}
					if (on) v *= pow(10.0,1.5 * (double)((rg >> (s ? 0u : 8u)) & 0xFu) / 20.0);
					else v = 0.0;
					if (pi.picb > s) phys_writew((PhysPt)(pi.addr + s * 2u),ac97_s16(v));
				}
				advance(pi,2);
			}
		}
	}
	if ((mc.cr & ICH_CR_RPBM) && !(mc.sr & ICH_SR_CELV)) {
		/* the codec has no microphone ADC of its own, the channel gets the input at 48 kHz */
		if (ready(mc)) {
			phys_writew((PhysPt)mc.addr,ac97_s16(in[0]));
			advance(mc,1);
		}
	}
	for (unsigned int s=0;s < 2;s++) {
		rec_last[0][s] = in[s];
		rec_last[1][s] = mix[s];
	}
}

/* len sample frames for the mixer */
void AC97::render(Bitu len) {
	int16_t *out = (int16_t*)MixTemp;
	if (len > MIXER_BUFSIZE / 4u) len = MIXER_BUFSIZE / 4u;

	AC97_Channel &po = ch[ICH_PO];
	const bool on = (reg[0x26/2] & 0x0006u) == 0x0006u;	/* DAC and mixer have power */
	const double pcm[2] = { on ? gain(0x18,0,12.0) : 0.0, on ? gain(0x18,1,12.0) : 0.0 };
	const double mst[2] = { gain(0x02,0,0.0), gain(0x02,1,0.0) };
	const bool rec = recording();
	const uint32_t dac = dac_rate();
	static int16_t micbuf[MIXER_BUFSIZE / 2];
	const bool mic = rec && rec_source == REC_MICROPHONE;
	if (mic) MIC_GenerateInput(mic_client,(uint8_t*)micbuf,len * 4u,rate,true,true);

	for (Bitu i=0;i < len;i++) {
		play_acc += dac;
		if (play_acc >= rate) { /* always, unless recording */
			play_acc -= rate;
			prev[0] = last[0];
			prev[1] = last[1];
			if (ready(po)) {
				last[0] = (int16_t)phys_readw((PhysPt)po.addr);
				last[1] = (po.picb > 1u) ? (int16_t)phys_readw((PhysPt)(po.addr + 2u)) : last[0];
				advance(po,2);
			}
			else if (!(po.cr & ICH_CR_RPBM) || (po.flags & ICH_BD_BUP)) {
				/* paused, or after the last buffer with BUP: zeros, else the last sample goes on */
				last[0] = last[1] = 0;
			}
		}
		double mix[2];
		for (unsigned int s=0;s < 2;s++) {
			double v = (double)last[s];
			if (dac != rate) v = (double)prev[s] + (v - (double)prev[s]) * (double)play_acc / (double)rate;
			mix[s] = v / 32768.0 * pcm[s];
			out[i*2u+s] = (int16_t)ac97_s16(mix[s] * mst[s]);
		}
		if (rec) {
			double in[2];
			record_input(in);
			if (mic) { in[0] = (double)micbuf[i*2u] / 32768.0; in[1] = (double)micbuf[i*2u+1u] / 32768.0; }
			record(in,mix);
		}
	}
	chan->AddSamples_s16(len,out);
}

static void AC97_CallBack(Bitu len) {
	if (ac97 != NULL) ac97->render(len);
}

uint32_t AC97::mixer_rate(void) const {
	if (ch[ICH_MC].cr & ICH_CR_RPBM) return 48000u;
	if (!(ch[ICH_PI].cr & ICH_CR_RPBM)) return dac_rate();
	return (!(ch[ICH_PO].cr & ICH_CR_RPBM) || dac_rate() == adc_rate()) ? adc_rate() : 48000u;
}

void AC97::update_rate(void) {
	const uint32_t r = mixer_rate();
	if (chan != NULL && rate != r) {
		chan->FillUp();
		rate = r;
		chan->SetFreq(rate);
		play_acc = rec_acc = 0;
	}
}

/* ---- I/O ---- */

static Bitu AC97_ReadMixer(Bitu port,Bitu iolen) {
	if (ac97 == NULL) return ~0u;
	const unsigned int off = (unsigned int)(port - ac97->nam) & 0xFFu;
	uint32_t v = 0;
	ac97->cas = false;
	for (unsigned int i=0;i < iolen;i++) {
		const unsigned int o = off + i;
		uint8_t b = 0xFF;
		if (o < 0x80u && (ac97->glob_cnt & ICH_GC_COLD)) b = (uint8_t)(ac97->reg[o >> 1u] >> ((o & 1u) * 8u));
		else ac97->glob_sta |= ICH_GS_RCS;	/* no codec answers */
		v |= (uint32_t)b << (i * 8u);
	}
	return v;
}

static void AC97_WriteMixer(Bitu port,Bitu val,Bitu iolen) {
	if (ac97 == NULL) return;
	const unsigned int off = (unsigned int)(port - ac97->nam) & 0xFFu;
	ac97->cas = false;
	if (off >= 0x80u || !(ac97->glob_cnt & ICH_GC_COLD)) return;
	ac97->sync(); /* what has been played has the old volume and rate */
	if (iolen == 1) {
		/* the link carries words */
		const unsigned int sh = (off & 1u) * 8u;
		ac97->codec_write(off,(uint16_t)((ac97->reg[off >> 1u] & ~(0xFFu << sh)) | ((unsigned int)(val & 0xFFu) << sh)));
	}
	else {
		for (unsigned int i=0;i < iolen;i += 2) {
			if (off + i < 0x80u) ac97->codec_write(off + i,(uint16_t)(val >> (i * 8u)));
		}
	}
	ac97->update_rate();
}

static Bitu AC97_ReadBusMaster(Bitu port,Bitu iolen) {
	if (ac97 == NULL) return ~0u;
	const unsigned int off = (unsigned int)(port - ac97->nabm) & 0x3Fu;
	uint32_t v = 0;
	/* the position and the status as of now, not of the last mixer call */
	if (off < 0x2Cu || (off & ~3u) == 0x30u) ac97->sync();
	for (unsigned int i=0;i < iolen;i++) v |= (uint32_t)ac97->readb((off + i) & 0x3Fu) << (i * 8u);
	return v;
}

static void AC97_WriteBusMaster(Bitu port,Bitu val,Bitu iolen) {
	if (ac97 == NULL) return;
	const unsigned int off = (unsigned int)(port - ac97->nabm) & 0x3Fu;
	ac97->sync();
	for (unsigned int i=0;i < iolen;i++) {
		const unsigned int o = (off + i) & 0x3Fu;
		const uint8_t b = (uint8_t)(val >> (i * 8u));
		if (o < ICH_CHANNELS * 0x10u && (o & 0xFu) == 0xBu) AC97_WriteControl(ac97->ch[o >> 4u],b);
		else ac97->writeb(o,b);
	}
	ac97->update_rate(); /* recording started or stopped, or a cold reset */
}

void AC97::install_io(void) {
	for (unsigned int i=0;i < 2;i++) {
		rh[i].Uninstall();
		wh[i].Uninstall();
	}
	if (!io_enabled) return;
	if (nam != 0) {
		rh[0].Install(nam,AC97_ReadMixer,IO_MB|IO_MW|IO_MD,0x100);
		wh[0].Install(nam,AC97_WriteMixer,IO_MB|IO_MW|IO_MD,0x100);
	}
	if (nabm != 0) {
		rh[1].Install(nabm,AC97_ReadBusMaster,IO_MB|IO_MW|IO_MD,0x40);
		wh[1].Install(nabm,AC97_WriteBusMaster,IO_MB|IO_MW|IO_MD,0x40);
	}
}

/* power-on. GLOB_CNT is 0 (the link in reset) in the chip; a BIOS ends the reset to look for the codec. */
void AC97::reset(void) {
	for (unsigned int i=0;i < ICH_CHANNELS;i++) ch[i] = AC97_Channel();
	glob_cnt = ICH_GC_COLD;
	glob_sta = 0;
	cas = false;
	codec_reset();
	last[0] = last[1] = prev[0] = prev[1] = 0;
	play_acc = rec_acc = 0;
	update_rate();
	update_irq();
}

AC97::AC97(uint16_t nam_,uint16_t nabm_,unsigned int irq_) : nam(nam_), nabm(nabm_), irq(irq_) {
	chan = mixobj.Install(AC97_CallBack,48000,"AC97");
	rate = 48000;
	reset();
	chan->Enable(true);
	install_io();
}

AC97::~AC97() {
	if (irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AC97,false);
	for (unsigned int i=0;i < 2;i++) {
		rh[i].Uninstall();
		wh[i].Uninstall();
	}
}

/* ---- PCI ---- */

class PCI_AC97_Device : public PCI_Device {
public:
	PCI_AC97_Device(uint16_t nam,uint16_t nabm,unsigned int irq) : PCI_Device(0x8086,0x2415) {
		config[0x08] = 0x02;			/* revision */
		config[0x09] = 0x00;			/* class 040100h: multimedia audio */
		config[0x0A] = 0x01;
		config[0x0B] = 0x04;
		config[0x0E] = 0x00;			/* header type */
		host_writew(config+0x04,0x0005);	/* I/O space and bus master enabled, as a BIOS leaves it */
		host_writew(config+0x06,0x0280);	/* DEVSEL timing 01b, fast back to back */
		host_writew(config_writemask+0x04,0x0005);
		host_writed(config+0x10,(uint32_t)nam | 0x01u); /* NAMBAR: 256 bytes of I/O space */
		host_writed(config_writemask+0x10,0x0000FF00u);
		host_writed(config+0x14,(uint32_t)nabm | 0x01u); /* NABMBAR: 64 bytes of I/O space */
		host_writed(config_writemask+0x14,0x0000FFC0u);
		host_writew(config+0x2C,0x8384);	/* subsystem: the codec's vendor ID */
		host_writew(config+0x2E,0x7650);
		config[0x3C] = (uint8_t)irq;		/* interrupt line, as the BIOS routed PIRQB# */
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x02;			/* INTB# */
	}
	bool config_saved_elsewhere() const override { return true; } /* component "AC97" */
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		PCI_Device::config_write(regnum,iolen,value);
		if (ac97 != NULL) config_changed();
	}
	void config_changed(void) {
		const uint16_t a = (uint16_t)(host_readd(config+0x10) & 0xFF00u);
		const uint16_t b = (uint16_t)(host_readd(config+0x14) & 0xFFC0u);
		const bool io = (config[0x04] & 0x01) != 0;
		const bool bm = (config[0x04] & 0x04) != 0;
		if (bm != ac97->bm_enabled) {
			ac97->sync();
			ac97->bm_enabled = bm;
		}
		if (a != ac97->nam || b != ac97->nabm || io != ac97->io_enabled) {
			ac97->nam = a;
			ac97->nabm = b;
			ac97->io_enabled = io;
			ac97->install_io();
		}
	}
};

/* the PCI device, for save states (the PCI bus deletes it at power-on) */
static PCI_AC97_Device *ac97_pci = NULL;

static void AC97_Destroy(void) {
	if (ac97 != NULL) {
		delete ac97;
		ac97 = NULL;
	}
	ac97_pci = NULL;
}

/* power-on: the PCI bus emulation has just been reset and has deleted its devices, this one goes back on it */
static void AC97_OnPowerOn(Section *sec) {
	(void)sec;
	AC97_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("ac97"));
	if (section == NULL || IS_PC98_ARCH || control->opt_silent) return;
	if (std::string(section->Get_string("type")) != "ich") return;
	if (!has_pcibus_enable()) {
		LOG_MSG("AC'97: needs the PCI bus ([dosbox] enable pci bus=true)");
		return;
	}
	const uint16_t nam = (uint16_t)(section->Get_hex("mixer iobase") & 0xFF00u);
	const uint16_t nabm = (uint16_t)(section->Get_hex("iobase") & 0xFFC0u);
	const unsigned int irq = (unsigned int)section->Get_int("irq");

	PCI_AC97_Device *pci = new PCI_AC97_Device(nam,nabm,irq);
	/* a slot of its own, so that the cards registered later keep the slots they have without it: Windows sees a card
	 * in another slot as new hardware */
	if (RegisterPCIDevice(pci,0,14) < 0) {
		delete pci;
		return;
	}
	ac97_pci = pci;
	ac97 = new AC97(nam,nabm,irq);
	ac97->rec_source = MIC_SourceFromString(section->Get_string("recording source"));
	LOG_MSG("AC'97: Intel 82801AA audio at I/O %04Xh (mixer) and %04Xh (bus master) IRQ %u",nam,nabm,irq);
}

static void AC97_OnReset(Section *sec) {
	(void)sec;
	if (ac97 != NULL) ac97->reset();
}

static void AC97_ShutDown(Section *sec) {
	(void)sec;
	AC97_Destroy();
}

/* the recording source can change at any time, the rest of the settings at power on */
static void AC97_OnPropChange(Section *sec) {
	if (ac97 != NULL) ac97->rec_source = MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source"));
}

void AC97_Init() {
	control->GetSection("ac97")->onpropchange.push_back(&AC97_OnPropChange);
	AddExitFunction(AddExitFunctionFuncPair(AC97_ShutDown),true);
	AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(AC97_OnPowerOn));
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(AC97_OnReset));
}

/* save states: an optional component, so states saved without it still load. It keeps the PCI configuration space, the
 * registers and the channel positions; the IRQ line level is in the PIC's state. */
namespace {
class SerializeAC97 : public SerializeGlobalPOD {
public:
	SerializeAC97() : SerializeGlobalPOD("AC97") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	/* the state after the version and present bytes, in one direction or the other */
	template <class S> static void state(S &s) {
		AC97 &a = *ac97;
		s(ac97_pci->config,256);
		for (unsigned int i=0;i < ICH_CHANNELS;i++) {
			AC97_Channel &c = a.ch[i];
			s(&c.bdbar,sizeof(c.bdbar)); s(&c.civ,sizeof(c.civ)); s(&c.lvi,sizeof(c.lvi)); s(&c.piv,sizeof(c.piv));
			s(&c.cr,sizeof(c.cr)); s(&c.sr,sizeof(c.sr)); s(&c.picb,sizeof(c.picb));
			uint8_t l = c.loaded ? 1 : 0;
			s(&l,sizeof(l));
			c.loaded = l != 0;
			s(&c.addr,sizeof(c.addr)); s(&c.flags,sizeof(c.flags));
		}
		s(&a.glob_cnt,sizeof(a.glob_cnt)); s(&a.glob_sta,sizeof(a.glob_sta));
		uint8_t f = (uint8_t)((a.cas ? 1u : 0u) | (a.irq_raised ? 2u : 0u));
		s(&f,sizeof(f));
		a.cas = (f & 1u) != 0;
		a.irq_raised = (f & 2u) != 0; /* the PIC state has the line level */
		s(a.reg,sizeof(a.reg));
		s(a.last,sizeof(a.last)); s(a.prev,sizeof(a.prev));
		s(&a.play_acc,sizeof(a.play_acc)); s(&a.rec_acc,sizeof(a.rec_acc));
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
		const uint8_t head[2] = { version, (uint8_t)((ac97 != NULL && ac97_pci != NULL) ? 1 : 0) };
		stream.write(reinterpret_cast<const char*>(head),sizeof(head));
		if (!head[1]) return;
		Out o = { stream };
		state(o);
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[2] = { 0, 0 };
		stream.read(reinterpret_cast<char*>(head),sizeof(head));
		if (head[0] != version) {
			LOG_MSG("AC'97: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			return;
		}
		if (!head[1]) return;
		if (ac97 == NULL || ac97_pci == NULL) {
			LOG_MSG("AC'97: the save state has the device but this machine does not, state not loaded");
			return;
		}
		In i = { stream };
		state(i);
		PIC_RestoreIRQLine(ac97->irq,PIC_LINE_AC97,ac97->irq_raised);
		ac97_pci->config_changed();
		ac97->rate = ac97->mixer_rate();
		ac97->chan->SetFreq(ac97->rate);
	}
} dummy_ac97;
}
