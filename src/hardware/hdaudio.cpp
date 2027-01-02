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


/* Intel High Definition Audio controller of the 82801FB (ICH6) with a codec of our own, from Intel's "High Definition
 * Audio Specification" 1.0a and the "ICH6 High Definition Audio / AC '97 Programmer's Reference Manual" (chapters 4 to
 * 6). Windows Vista and later come with a class driver for it (hdaudbus.sys, hdaudio.sys) that builds its devices from
 * what the codec says about itself.
 *
 * PCI configuration space: vendor 8086h, device 2668h, class 040300h, a 64-bit memory BAR of 16 KB, INTA#. There is no
 * PCI interrupt router in DOSBox-X: the interrupt goes to the IRQ of the configuration. The capabilities of the real one
 * (power management, MSI, PCI Express) are not there.
 *
 * Memory mapped registers: the global ones at 00h-7Fh, then 20h bytes for each stream descriptor, 4 input streams from
 * 80h and 4 output streams from 100h. From 2000h on the wall clock and the link positions are there again (2030h, 2084h
 * and every 20h bytes), as in the High Definition Audio specification.
 *
 *   Commands: the guest writes 32 bit commands ("verbs") for the codec to a ring in its memory (CORB), the controller
 *   writes the responses to another one (RIRB). Here the codec answers at once, all of them when CORBWP is written.
 *   There is also the immediate command register at 60h.
 *
 *   Streams: a cyclic buffer in guest memory made of up to 256 pieces (the buffer descriptor list, 16 bytes each:
 *   address, length, bit 0 of the last doubleword is "interrupt on completion"). A stream has a number (tag); the
 *   converters of the codec use the stream that has the number they are set to. The DMA engine of a stream runs at the
 *   rate of its format whether the codec uses it or not.
 *
 * The codec, vendor ID D05Bh (that of the DOSBox integrated device), so that no driver takes it for another one:
 *   node 1  audio function group
 *   node 2  output converter (stereo, volume and mute) -> node 5, line out
 *   node 6, line in -> node 3  input converter (stereo, gain and mute)
 *   node 7, microphone -> node 4  input converter, the same
 * All jacks report that something is plugged in, which never changes: there are no unsolicited responses.
 *
 * Playback: the streams move as the mixer asks for samples. The mixer channel has the rate of the stream that the output
 * converter plays, the other streams follow at their own rate. */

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
	HDA_INPUTS = 4,			/* input stream descriptors, which come first */
	HDA_STREAMS = 8,
	HDA_BAR_SIZE = 0x4000
};

enum {
	HDA_GCTL_CRST		= 1u << 0u,	/* 0: controller and link in reset */
	HDA_GCTL_FCNTRL		= 1u << 1u,
	HDA_GCTL_UNSOL		= 1u << 8u,

	HDA_INT_CIE		= 1u << 30u,	/* the same bits in INTSTS */
	HDA_INT_GIE		= 1u << 31u,

	HDA_CORBCTL_CMEIE	= 1u << 0u,
	HDA_CORBCTL_RUN		= 1u << 1u,

	HDA_RIRBCTL_RINTCTL	= 1u << 0u,
	HDA_RIRBCTL_RUN		= 1u << 1u,
	HDA_RIRBCTL_ROIC	= 1u << 2u,
	HDA_RIRBSTS_RINTFL	= 1u << 0u,
	HDA_RIRBSTS_ROIS	= 1u << 2u,

	HDA_ICS_ICB		= 1u << 0u,
	HDA_ICS_IRV		= 1u << 1u,

	/* stream descriptor control (24 bits) and status (the highest byte of the same doubleword) */
	HDA_SD_SRST		= 1u << 0u,
	HDA_SD_RUN		= 1u << 1u,
	HDA_SD_IOCE		= 1u << 2u,	/* the enables of the status bits, two bits lower than these */
	HDA_SD_FEIE		= 1u << 3u,
	HDA_SD_DEIE		= 1u << 4u,
	HDA_SD_TP		= 1u << 18u,	/* always 1 */
	HDA_SD_CTL_MASK		= 0x00F0001Eu,

	HDA_SDSTS_BCIS		= 1u << 2u,
	HDA_SDSTS_FIFOE		= 1u << 3u,
	HDA_SDSTS_DESE		= 1u << 4u,
	HDA_SDSTS_FIFORDY	= 1u << 5u
};

/* the nodes of the codec */
enum {
	NODE_ROOT = 0,
	NODE_AFG,
	NODE_DAC,
	NODE_ADC_LINE,
	NODE_ADC_MIC,
	NODE_PIN_OUT,
	NODE_PIN_LINE,
	NODE_PIN_MIC,
	NODE_COUNT
};

static const uint32_t HDA_CODEC_ID = 0xD05B0001u;	/* vendor, device */

/* what the converters can do: 8 to 96 kHz, 16, 20 and 24 bits */
static const uint32_t HDA_PCM_CAPS = 0x000E01FFu;

/* volume of the output converter: -74 to 0 dB in steps of 1 dB. Gain of the input converters: -22.5 to 6 dB in steps
 * of 1.5 dB. Both can mute. Bits 6-0 the step of 0 dB, 14-8 the highest step, 22-16 the size of a step in 0.25 dB less
 * 1. */
static const uint32_t HDA_AMP_OUT = 0x80034A4Au;
static const uint32_t HDA_AMP_IN = 0x8005130Fu;

struct HDA_Stream {
	uint32_t	ctl = 0;		/* 24 bits, without SDSTS */
	uint8_t		sts = 0;
	uint32_t	lpib = 0;
	uint32_t	cbl = 0;
	uint8_t		lvi = 0;
	uint8_t		fifow = 4;
	uint8_t		fifos = 0;
	uint16_t	fmt = 0;
	uint32_t	bdpl = 0,bdpu = 0;

	/* the descriptor in use */
	bool		loaded = false;
	uint8_t		index = 0;
	uint32_t	flags = 0;
	uint64_t	addr = 0;
	uint32_t	len = 0,pos = 0;

	uint32_t	acc = 0;		/* sample rate conversion against the mixer channel, in 1 / rate */
	int32_t		last[16] = {};		/* output streams: the last block, left justified */

	bool running(void) const { return (ctl & HDA_SD_RUN) != 0 && !(ctl & HDA_SD_SRST); }
	unsigned int tag(void) const { return (ctl >> 20u) & 0xFu; }
	unsigned int channels(void) const { return (fmt & 0xFu) + 1u; }
	unsigned int bytes(void) const {	/* of a sample in memory */
		const unsigned int b = (fmt >> 4u) & 7u;
		return b == 0 ? 1u : (b == 1 ? 2u : 4u);
	}
	uint32_t rate(void) const {
		const uint32_t mult = (std::min)(((uint32_t)fmt >> 11u) & 7u,3u) + 1u;
		return ((fmt & 0x4000u) ? 44100u : 48000u) * mult / ((((uint32_t)fmt >> 8u) & 7u) + 1u);
	}
};

/* the settings of a node; not every node has all of them */
struct HDA_Node {
	uint8_t		amp[2] = { 0, 0 };	/* left, right: bit 7 mute, bits 6-0 the step */
	uint16_t	fmt = 0;
	uint8_t		conv = 0;		/* stream in bits 7-4, lowest channel in bits 3-0 */
	uint8_t		pinctl = 0;		/* bit 6 output enabled, bit 5 input enabled, bits 2-0 microphone bias */
	uint8_t		unsol = 0;
	uint8_t		power = 0;
	uint32_t	config = 0;		/* pins: configuration default. Function group: subsystem ID */
};

class HDAudio;
static HDAudio *hda = NULL;

class HDAudio {
public:
	uint32_t	gctl = 0;
	uint16_t	wakeen = 0,statests = 0;
	uint16_t	gsts = 0;
	uint32_t	intctl = 0;
	uint32_t	ssync = 0;
	uint32_t	corbl = 0,corbu = 0;
	uint8_t		corbwp = 0,corbrp = 0;
	bool		corbrp_rst = false;
	uint8_t		corbctl = 0;
	uint32_t	rirbl = 0,rirbu = 0;
	uint8_t		rirbwp = 0;
	uint8_t		rintcnt = 0;
	uint8_t		rirbctl = 0,rirbsts = 0;
	uint32_t	icw = 0,irr = 0;
	uint8_t		ics = 0;
	uint32_t	dpl = 0,dpu = 0;
	pic_tickindex_t	clock_start = 0;	/* the wall clock is 0 here */

	HDA_Stream	st[HDA_STREAMS];
	HDA_Node	node[NODE_COUNT];

	/* what the line input and the microphone record ([hdaudio] recording source) */
	enum { REC_SILENCE = 0, REC_HISS, REC_1KHZ_TONE, REC_MICROPHONE };
	unsigned int	rec_source = REC_SILENCE;
	MicClient	mic_client;
	double		rec_tone = 0;		/* 1 kHz tone phase, 0 to 1 */
	uint32_t	rec_hiss = 1;
	double		rec_last[2] = { 0.0, 0.0 };	/* the last frame of the inputs */

	MixerObject	mixobj;
	MixerChannel	*chan = NULL;
	uint32_t	rate = 48000;		/* the mixer channel's rate */

	uint32_t	membase = 0;
	unsigned int	irq = 11;
	bool		mem_enabled = true;
	bool		bm_enabled = true;
	bool		intx_enabled = true;
	bool		irq_raised = false;
	MEM_Callout_t	mem_cb = MEM_Callout_t_none;

	HDAudio(uint32_t membase_,unsigned int irq_);
	~HDAudio();

	void install_mem(void);
	void power_on(void);
	void reset(void);
	void sync(void) { if (chan != NULL) chan->FillUp(); }
	uint32_t intsts(void) const;
	void update_irq(void);
	void update_rate(void);
	uint32_t wallclock(void) const;

	/* codec */
	void codec_reset(void);
	bool codec_command(uint32_t cmd,uint32_t &resp);
	uint32_t codec_parameter(unsigned int nid,unsigned int par) const;
	double gain(unsigned int nid,unsigned int side) const;

	/* controller */
	void run_corb(void);
	void stream_reset(unsigned int n);
	bool load(HDA_Stream &s);
	bool next(HDA_Stream &s,unsigned int n,PhysPt &addr);
	void advance(HDA_Stream &s,unsigned int n);
	void write_positions(void);
	uint32_t read(unsigned int off);
	void write(unsigned int off,uint32_t v,uint32_t m);
	uint32_t read_stream(unsigned int n,unsigned int off) const;
	void write_stream(unsigned int n,unsigned int off,uint32_t v,uint32_t m);

	int dac_stream(void) const;
	void play_block(HDA_Stream &s);
	void record_block(HDA_Stream &s,const double in[2]);
	void record_input(double in[2]);
	void render(Bitu len);
};

/* ---- the codec ---- */

/* The reset of the link or the RESET command. The configuration defaults and the subsystem ID stay as they are. */
void HDAudio::codec_reset(void) {
	for (unsigned int i=0;i < NODE_COUNT;i++) {
		const uint32_t c = node[i].config;
		node[i] = HDA_Node();
		node[i].config = c;
	}
	/* amplifiers: 0 dB, muted */
	node[NODE_DAC].amp[0] = node[NODE_DAC].amp[1] = 0x80u | (HDA_AMP_OUT & 0x7Fu);
	for (unsigned int i=NODE_ADC_LINE;i <= NODE_ADC_MIC;i++) node[i].amp[0] = node[i].amp[1] = 0x80u | (HDA_AMP_IN & 0x7Fu);
}

uint32_t HDAudio::codec_parameter(unsigned int nid,unsigned int par) const {
	switch (nid) {
		case NODE_ROOT:
			switch (par) {
				case 0x00: return HDA_CODEC_ID;
				case 0x02: return 0x00100100u;			/* made for version 1.0, revision 1 */
				case 0x04: return (NODE_AFG << 16u) | 1u;	/* one function group */
				default: return 0;
			}
		case NODE_AFG:
			switch (par) {
				case 0x04: return (NODE_DAC << 16u) | (NODE_COUNT - NODE_DAC);
				case 0x05: return 0x01;				/* audio function group */
				case 0x08: return 0x0101;			/* delay of input and output 1 sample, no beep generator */
				case 0x0A: return HDA_PCM_CAPS;
				case 0x0B: return 0x01;				/* PCM */
				case 0x0F: return 0x0F;				/* D0 to D3 */
				default: return 0;				/* no GPIO pins, no default amplifiers */
			}
		case NODE_DAC:
			switch (par) {
				case 0x09: return 0x0000001Du;	/* output, stereo, output amplifier and format of its own */
				case 0x0A: return HDA_PCM_CAPS;
				case 0x0B: return 0x01;
				case 0x12: return HDA_AMP_OUT;
				default: return 0;
			}
		case NODE_ADC_LINE: case NODE_ADC_MIC:
			switch (par) {
				case 0x09: return 0x0010011Bu;	/* input, stereo, input amplifier and format of its own, connections */
				case 0x0A: return HDA_PCM_CAPS;
				case 0x0B: return 0x01;
				case 0x0D: return HDA_AMP_IN;
				case 0x0E: return 1;
				default: return 0;
			}
		case NODE_PIN_OUT:
			switch (par) {
				case 0x09: return 0x00400181u;	/* pin, stereo, unsolicited responses, connections */
				case 0x0C: return 0x00000014u;	/* output, presence detect */
				case 0x0E: return 1;
				default: return 0;
			}
		case NODE_PIN_LINE: case NODE_PIN_MIC:
			switch (par) {
				case 0x09: return 0x00400081u;
				/* input, presence detect. Microphone: bias off, 50% and 80% */
				case 0x0C: return (nid == NODE_PIN_MIC) ? 0x00001324u : 0x00000024u;
				default: return 0;
			}
		default: return 0;
	}
}

/* a command: codec address in bits 31-28, node in 27-20, then either a verb of 4 bits and 16 bits of data or a verb of 12
 * bits and 8 bits of data. False if there is no response. */
bool HDAudio::codec_command(uint32_t cmd,uint32_t &resp) {
	const unsigned int nid = (cmd >> 20u) & 0xFFu;
	const unsigned int verb = (cmd >> 8u) & 0xFFFu;
	const uint16_t data = (uint16_t)cmd;

	resp = 0;
	/* no response to the NULL command. This is the only codec, address 0; 15 is all codecs */
	if (cmd == 0 || ((cmd >> 28u) != 0 && (cmd >> 28u) != 15u)) return false;
	if (nid >= NODE_COUNT) return true;

	HDA_Node &n = node[nid];
	const bool conv = nid >= NODE_DAC && nid <= NODE_ADC_MIC;
	const bool pin = nid >= NODE_PIN_OUT;

	switch (verb >> 8u) {
		case 0x2:	/* format */
			if (conv) n.fmt = data;
			return true;
		case 0x3:	/* amplifiers: bit 15 the output one, 14 the input one, 13 left, 12 right */
			if (conv && (data & (nid == NODE_DAC ? 0x8000u : 0x4000u))) {
				const uint8_t top = (uint8_t)(((nid == NODE_DAC ? HDA_AMP_OUT : HDA_AMP_IN) >> 8u) & 0x7Fu);
				const uint8_t v = (uint8_t)((data & 0x80u) | (std::min)((uint8_t)(data & 0x7Fu),top));
				if (data & 0x2000u) n.amp[0] = v;
				if (data & 0x1000u) n.amp[1] = v;
			}
			return true;
		case 0xA:
			if (conv) resp = n.fmt;
			return true;
		case 0xB:
			if (conv && ((data & 0x8000u) != 0) == (nid == NODE_DAC)) resp = n.amp[(data & 0x2000u) ? 0 : 1];
			return true;
		default:
			break;
	}

	const uint8_t d = (uint8_t)data;
	switch (verb) {
		case 0xF00: resp = codec_parameter(nid,d); break;
		case 0xF02:	/* connection list */
			if (d < 4) {
				if (nid == NODE_ADC_LINE) resp = NODE_PIN_LINE;
				else if (nid == NODE_ADC_MIC) resp = NODE_PIN_MIC;
				else if (nid == NODE_PIN_OUT) resp = NODE_DAC;
			}
			break;
		case 0xF05: if (nid == NODE_AFG) resp = n.power * 0x11u; break;		/* actual and set */
		case 0x705: if (nid == NODE_AFG) n.power = d & 3u; break;
		case 0xF06: if (conv) resp = n.conv; break;
		case 0x706: if (conv) n.conv = d; break;
		case 0xF07: if (pin) resp = n.pinctl; break;
		case 0x707:
			if (nid == NODE_PIN_OUT) n.pinctl = d & 0x40u;
			else if (nid == NODE_PIN_LINE) n.pinctl = d & 0x20u;
			else if (nid == NODE_PIN_MIC) n.pinctl = d & 0x27u;
			break;
		case 0xF08: if (pin) resp = n.unsol; break;
		case 0x708: if (pin) n.unsol = d & 0xBFu; break;
		case 0xF09: if (pin) resp = 0x80000000u; break;				/* something is plugged in */
		case 0xF1C: if (pin) resp = n.config; break;
		case 0x71C: case 0x71D: case 0x71E: case 0x71F:
			if (pin) {
				const unsigned int sh = (verb & 3u) * 8u;
				n.config = (n.config & ~(0xFFu << sh)) | ((uint32_t)d << sh);
			}
			break;
		case 0xF20: if (nid == NODE_AFG) resp = n.config; break;
		case 0x720: case 0x721: case 0x722: case 0x723:
			if (nid == NODE_AFG) {
				const unsigned int sh = (verb & 3u) * 8u;
				n.config = (n.config & ~(0xFFu << sh)) | ((uint32_t)d << sh);
			}
			break;
		case 0x7FF: if (nid == NODE_AFG) codec_reset(); break;
		default: break;								/* not there: the response is 0 */
	}
	return true;
}

/* the gain of a converter's amplifier, side 0 left 1 right, 0 if muted */
double HDAudio::gain(unsigned int nid,unsigned int side) const {
	const uint8_t v = node[nid].amp[side];
	const uint32_t cap = (nid == NODE_DAC) ? HDA_AMP_OUT : HDA_AMP_IN;
	if (v & 0x80u) return 0.0;
	const double db = ((double)(v & 0x7Fu) - (double)(cap & 0x7Fu)) * (double)(((cap >> 16u) & 0x7Fu) + 1u) * 0.25;
	return pow(10.0,db / 20.0);
}

/* ---- the controller ---- */

/* 24 MHz, the clock of the link */
uint32_t HDAudio::wallclock(void) const {
	if (!(gctl & HDA_GCTL_CRST)) return 0;
	const double t = (double)(PIC_FullIndex() - clock_start) * 24000.0;
	return (t > 0.0) ? (uint32_t)(uint64_t)t : 0u;
}

uint32_t HDAudio::intsts(void) const {
	uint32_t v = 0;
	for (unsigned int i=0;i < HDA_STREAMS;i++) {
		if (st[i].sts & st[i].ctl & (HDA_SD_IOCE | HDA_SD_FEIE | HDA_SD_DEIE)) v |= 1u << i;
	}
	if (((rirbsts & HDA_RIRBSTS_RINTFL) && (rirbctl & HDA_RIRBCTL_RINTCTL)) ||
		((rirbsts & HDA_RIRBSTS_ROIS) && (rirbctl & HDA_RIRBCTL_ROIC)) || (statests & wakeen)) v |= HDA_INT_CIE;
	if (v) v |= HDA_INT_GIE;
	return v;
}

void HDAudio::update_irq(void) {
	const bool pending = intx_enabled && (intctl & HDA_INT_GIE) && (intsts() & intctl & ~HDA_INT_GIE);
	if (pending && !irq_raised) PIC_SetIRQLine(irq,PIC_LINE_HDAUDIO,true);
	else if (!pending && irq_raised) PIC_SetIRQLine(irq,PIC_LINE_HDAUDIO,false);
	irq_raised = pending;
}

/* SRST: all registers of the stream, only SRST stays as written */
void HDAudio::stream_reset(unsigned int n) {
	st[n] = HDA_Stream();
	st[n].fifos = (n < HDA_INPUTS) ? 0x77 : 0xBF;
}

/* CRST = 0: everything but WAKEEN and STATESTS, and the codec with it */
void HDAudio::reset(void) {
	gctl = 0; gsts = 0; intctl = 0; ssync = 0;
	corbl = corbu = 0; corbwp = corbrp = 0; corbrp_rst = false; corbctl = 0;
	rirbl = rirbu = 0; rirbwp = 0; rintcnt = 0; rirbctl = rirbsts = 0;
	icw = irr = 0; ics = 0;
	dpl = dpu = 0;
	for (unsigned int i=0;i < HDA_STREAMS;i++) stream_reset(i);
	codec_reset();
	update_rate();
	update_irq();
}

void HDAudio::power_on(void) {
	wakeen = statests = 0;
	/* the jacks at the back: line out green, line in blue, microphone pink, each on its own */
	node[NODE_PIN_OUT].config = 0x01014010u;
	node[NODE_PIN_LINE].config = 0x01813020u;
	node[NODE_PIN_MIC].config = 0x01A19030u;
	node[NODE_AFG].config = HDA_CODEC_ID;
	reset();
}

/* the commands between CORBRP and CORBWP */
void HDAudio::run_corb(void) {
	bool any = false;
	if (!(gctl & HDA_GCTL_CRST) || !(corbctl & HDA_CORBCTL_RUN) || !bm_enabled || corbu != 0) return;
	if (corbrp != corbwp) sync(); /* what has been played has the old settings */
	while (corbrp != corbwp) {
		uint32_t r;
		corbrp++;
		if (!codec_command(phys_readd((PhysPt)(corbl + corbrp * 4u)),r)) continue;
		if (!(rirbctl & HDA_RIRBCTL_RUN) || rirbu != 0) continue;
		rirbwp++;
		phys_writed((PhysPt)(rirbl + rirbwp * 8u),r);
		phys_writed((PhysPt)(rirbl + rirbwp * 8u + 4u),0);	/* codec 0, solicited */
		any = true;
	}
	/* the interrupt comes after RINTCNT responses or when no response follows: here that is always now */
	if (any) rirbsts |= HDA_RIRBSTS_RINTFL;
	update_rate();
	update_irq();
}

/* read the next descriptor. Descriptors of length 0 are skipped, no more than one round of the list at a time. */
bool HDAudio::load(HDA_Stream &s) {
	if (s.bdpu != 0) return false;
	for (unsigned int i=0;i < 256;i++) {
		const PhysPt a = (PhysPt)(s.bdpl + s.index * 16u);
		s.addr = (uint64_t)phys_readd(a) | ((uint64_t)phys_readd(a + 4u) << 32u);
		s.len = phys_readd(a + 8u);
		s.flags = phys_readd(a + 12u);
		s.pos = 0;
		if (s.len != 0) {
			s.loaded = true;
			return true;
		}
		s.index = (s.index == s.lvi) ? 0u : (uint8_t)(s.index + 1u);
	}
	return false;
}

/* the address of the next n bytes of the cyclic buffer, false if there is none */
bool HDAudio::next(HDA_Stream &s,unsigned int n,PhysPt &addr) {
	if (!s.loaded && !load(s)) return false;
	const uint64_t a = s.addr + s.pos;
	if (a + n > 0x100000000ull) return false;
	addr = (PhysPt)a;
	return true;
}

void HDAudio::advance(HDA_Stream &s,unsigned int n) {
	s.lpib += n;
	if (s.cbl != 0 && s.lpib >= s.cbl) s.lpib = 0;
	if (!s.loaded) return;
	s.pos += n;
	if (s.pos >= s.len) {
		if (s.flags & 1u) s.sts |= HDA_SDSTS_BCIS;
		s.index = (s.index == s.lvi) ? 0u : (uint8_t)(s.index + 1u);
		s.loaded = false;
	}
}

/* the DMA position buffer: 8 bytes for each stream, the first doubleword is the position */
void HDAudio::write_positions(void) {
	if (!(dpl & 1u) || dpu != 0 || !bm_enabled) return;
	for (unsigned int i=0;i < HDA_STREAMS;i++) phys_writed((PhysPt)((dpl & ~127u) + i * 8u),st[i].lpib);
}

uint32_t HDAudio::read_stream(unsigned int n,unsigned int off) const {
	const HDA_Stream &s = st[n];
	switch (off) {
		case 0x00: return s.ctl | HDA_SD_TP | ((uint32_t)(s.sts | (s.running() ? HDA_SDSTS_FIFORDY : 0u)) << 24u);
		case 0x04: return s.lpib;
		case 0x08: return s.cbl;
		case 0x0C: return s.lvi | ((uint32_t)s.fifow << 16u);
		case 0x10: return s.fifos | ((uint32_t)s.fmt << 16u);
		case 0x18: return s.bdpl;
		case 0x1C: return s.bdpu;
		default: return 0;
	}
}

/* a doubleword with the enabled bytes in m */
void HDAudio::write_stream(unsigned int n,unsigned int off,uint32_t v,uint32_t m) {
	HDA_Stream &s = st[n];

	if (off == 0x00) {
		s.sts &= (uint8_t)~((v >> 24u) & (HDA_SDSTS_BCIS | HDA_SDSTS_FIFOE | HDA_SDSTS_DESE));
		if (m & 0xFFu) {
			if (v & HDA_SD_SRST) {
				stream_reset(n);
				s.ctl = HDA_SD_SRST;
			}
			else s.ctl &= ~(uint32_t)HDA_SD_SRST;
		}
		if (!(s.ctl & HDA_SD_SRST)) {
			const bool was = s.running();
			s.ctl = (s.ctl & ~(m & HDA_SD_CTL_MASK)) | (v & HDA_SD_CTL_MASK);
			if (s.running() && !was) s.acc = 0;
			else if (was && !s.running()) memset(s.last,0,sizeof(s.last));
		}
		update_rate();
		update_irq();
		write_positions();
		return;
	}
	if (s.ctl & HDA_SD_SRST) return;
	switch (off) {
		case 0x08: s.cbl = (s.cbl & ~m) | v; break;
		case 0x0C:
			if (m & 0xFFu) s.lvi = (uint8_t)v;
			if (m & 0xFF0000u) {
				s.fifow = (v >> 16u) & 7u;
				if (s.fifow < 2u || s.fifow > 4u) s.fifow = 4;
			}
			break;
		case 0x10:
			if ((m & 0xFFu) && n >= HDA_INPUTS) {
				static const uint8_t sizes[] = { 0x0F, 0x1F, 0x3F, 0x7F, 0xBF, 0xFF };
				s.fifos = (std::find(sizes,sizes + 6,(uint8_t)v) != sizes + 6) ? (uint8_t)v : 0xBFu;
			}
			if (m & 0xFFFF0000u) {
				s.fmt = (uint16_t)(((s.fmt & ~(m >> 16u)) | (v >> 16u)) & 0x7F7Fu);
				const bool padded = ((s.fmt >> 4u) & 7u) == 2u || ((s.fmt >> 4u) & 7u) == 3u;	/* 20, 24 bits */
				if (n < HDA_INPUTS) s.fifos = padded ? 0x9F : 0x77;
				else s.fifos = padded ? 0xFF : 0xBF;
				update_rate();
			}
			break;
		case 0x18: s.bdpl = ((s.bdpl & ~m) | v) & ~127u; s.loaded = false; s.index = 0; break;
		case 0x1C: s.bdpu = (s.bdpu & ~m) | v; break;
		default: break;
	}
}

/* the doubleword at off */
uint32_t HDAudio::read(unsigned int off) {
	if (off >= 0x2000u) {
		/* the aliases */
		if (off == 0x2030u) return wallclock();
		if (off >= 0x2080u && off < 0x2080u + HDA_STREAMS * 0x20u && (off & 0x1Fu) == 4u) {
			sync();
			return st[(off - 0x2080u) >> 5u].lpib;
		}
		return 0;
	}
	if (off >= 0x80u && off < 0x80u + HDA_STREAMS * 0x20u) {
		/* the position and the status as of now, not of the last mixer call */
		if ((off & 0x1Fu) < 8u) sync();
		return read_stream((off - 0x80u) >> 5u,off & 0x1Fu);
	}
	switch (off) {
		case 0x00: return 0x01004401u;		/* 4 output, 4 input streams, 64 bit addresses; version 1.0 */
		case 0x04: return 0x001D003Cu;		/* payload of the link: input, output */
		case 0x08: return gctl;
		case 0x0C: return wakeen | ((uint32_t)statests << 16u);
		case 0x10: return gsts;
		case 0x20: return intctl;
		case 0x24: sync(); return intsts();
		case 0x30: return wallclock();
		case 0x34: case 0x38: return ssync;	/* 34h in the ICH6 manual, 38h in the specification */
		case 0x40: return corbl;
		case 0x44: return corbu;
		case 0x48: return corbwp | ((uint32_t)(corbrp | (corbrp_rst ? 0x8000u : 0u)) << 16u);
		case 0x4C: return corbctl | 0x00420000u;	/* 256 entries only */
		case 0x50: return rirbl;
		case 0x54: return rirbu;
		case 0x58: return rirbwp | ((uint32_t)rintcnt << 16u);
		case 0x5C: return rirbctl | ((uint32_t)rirbsts << 8u) | 0x00420000u;
		case 0x60: return icw;
		case 0x64: return irr;
		case 0x68: return ics;
		case 0x70: return dpl;
		case 0x74: return dpu;
		default: return 0;
	}
}

/* v goes to the doubleword at off, only the bytes with FFh in m; the others are 0 in v */
void HDAudio::write(unsigned int off,uint32_t v,uint32_t m) {
	if (off == 0x08) {
		const uint32_t n = (gctl & ~m) | v;
		if (!(n & HDA_GCTL_CRST)) {
			if (gctl & HDA_GCTL_CRST) reset();
			return;
		}
		if (!(gctl & HDA_GCTL_CRST)) {
			/* out of reset: the codec asks for an address, which is a status change */
			clock_start = PIC_FullIndex();
			statests |= 1u;
		}
		gctl = n & (HDA_GCTL_CRST | HDA_GCTL_UNSOL);
		if (n & HDA_GCTL_FCNTRL) gsts |= 2u; /* nothing to flush, done */
		update_irq();
		return;
	}
	if (!(gctl & HDA_GCTL_CRST)) return;
	if (off >= 0x80u && off < 0x80u + HDA_STREAMS * 0x20u) {
		write_stream((off - 0x80u) >> 5u,off & 0x1Fu,v,m);
		return;
	}
	switch (off) {
		case 0x0C:
			wakeen = (uint16_t)(((wakeen & ~m) | v) & 7u);
			statests &= (uint16_t)~(v >> 16u);
			update_irq();
			break;
		case 0x10: gsts &= (uint16_t)~(v & 2u); break;
		case 0x20:
			intctl = ((intctl & ~m) | v) & (HDA_INT_GIE | HDA_INT_CIE | ((1u << HDA_STREAMS) - 1u));
			update_irq();
			break;
		case 0x34: case 0x38: ssync = ((ssync & ~m) | v) & ((1u << HDA_STREAMS) - 1u); break;
		case 0x40: corbl = ((corbl & ~m) | v) & ~127u; break;
		case 0x44: corbu = (corbu & ~m) | v; break;
		case 0x48:
			if (m & 0xFF000000u) {
				corbrp_rst = (v & 0x80000000u) != 0;
				if (corbrp_rst) corbrp = 0;
			}
			if (m & 0xFFu) corbwp = (uint8_t)v;
			run_corb();
			break;
		case 0x4C:
			if (m & 0xFFu) corbctl = v & (HDA_CORBCTL_RUN | HDA_CORBCTL_CMEIE);
			run_corb();
			break;
		case 0x50: rirbl = ((rirbl & ~m) | v) & ~127u; break;
		case 0x54: rirbu = (rirbu & ~m) | v; break;
		case 0x58:
			if (v & 0x8000u) rirbwp = 0;
			if (m & 0xFF0000u) rintcnt = (uint8_t)(v >> 16u);
			break;
		case 0x5C:
			if (m & 0xFFu) rirbctl = v & (HDA_RIRBCTL_RINTCTL | HDA_RIRBCTL_RUN | HDA_RIRBCTL_ROIC);
			rirbsts &= (uint8_t)~((v >> 8u) & (HDA_RIRBSTS_RINTFL | HDA_RIRBSTS_ROIS));
			update_irq();
			break;
		case 0x60: icw = (icw & ~m) | v; break;
		case 0x68:
			if (v & HDA_ICS_IRV) ics &= (uint8_t)~HDA_ICS_IRV;
			if (v & HDA_ICS_ICB) {
				uint32_t r;
				sync();
				if (codec_command(icw,r)) {
					irr = r;
					ics |= HDA_ICS_IRV;
				}
				update_rate();
			}
			break;
		case 0x70: dpl = ((dpl & ~m) | v) & ~126u; write_positions(); break;
		case 0x74: dpu = (dpu & ~m) | v; break;
		default: break;
	}
}

/* ---- sound ---- */

/* the stream the output converter plays, -1 if none */
int HDAudio::dac_stream(void) const {
	const unsigned int tag = node[NODE_DAC].conv >> 4u;
	if (tag == 0 || node[NODE_AFG].power != 0) return -1;
	for (unsigned int i=HDA_INPUTS;i < HDA_STREAMS;i++) {
		if (st[i].running() && st[i].tag() == tag) return (int)i;
	}
	return -1;
}

/* the rate of what is played, else of what is recorded, else 48 kHz */
void HDAudio::update_rate(void) {
	int n = dac_stream();
	for (unsigned int i=0;n < 0 && i < HDA_INPUTS;i++) {
		if (st[i].running()) n = (int)i;
	}
	const uint32_t r = (n >= 0) ? st[n].rate() : 48000u;
	if (chan != NULL && rate != r) {
		chan->FillUp();
		rate = r;
		chan->SetFreq(rate);
		for (unsigned int i=0;i < HDA_STREAMS;i++) st[i].acc = 0;
	}
}

/* one block (a sample for each channel) of an output stream */
void HDAudio::play_block(HDA_Stream &s) {
	const unsigned int nch = s.channels(),n = s.bytes();
	for (unsigned int c=0;c < nch;c++) {
		PhysPt a;
		int32_t v = 0;
		if (next(s,n,a)) {
			if (n == 2) v = (int32_t)((uint32_t)phys_readw(a) << 16u);
			else if (n == 4) v = (int32_t)phys_readd(a);
			else v = (int32_t)((uint32_t)(phys_readb(a) ^ 0x80u) << 24u);
		}
		s.last[c] = v;
		advance(s,n);
	}
}

/* one block of an input stream: in is what the jacks get. Channels that no converter sends are 0. */
void HDAudio::record_block(HDA_Stream &s,const double in[2]) {
	const unsigned int nch = s.channels(),n = s.bytes(),tag = s.tag();
	double v[17] = {};
	for (unsigned int i=0;tag != 0 && i < 2;i++) {
		const HDA_Node &adc = node[NODE_ADC_LINE + i];
		if ((unsigned int)(adc.conv >> 4u) != tag || node[NODE_AFG].power != 0) continue;
		if (!(node[NODE_PIN_LINE + i].pinctl & 0x20u)) continue;
		for (unsigned int c=0;c < 2;c++) v[(adc.conv & 0xFu) + c] += in[c] * gain(NODE_ADC_LINE + i,c);
	}
	for (unsigned int c=0;c < nch;c++) {
		PhysPt a;
		if (next(s,n,a)) {
			const int32_t x = (int32_t)(std::max)(-2147483648.0,(std::min)(2147483647.0,v[c] * 2147483648.0));
			if (n == 2) phys_writew(a,(uint16_t)((uint32_t)x >> 16u));
			else if (n == 4) phys_writed(a,(uint32_t)x);
			else phys_writeb(a,(uint8_t)(((uint32_t)x >> 24u) ^ 0x80u));
		}
		advance(s,n);
	}
}

/* one frame of the line input and the microphone */
void HDAudio::record_input(double in[2]) {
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

/* len sample frames for the mixer */
void HDAudio::render(Bitu len) {
	int16_t *out = (int16_t*)MixTemp;
	unsigned int run[HDA_STREAMS],runs = 0;
	bool rec = false;

	if (len > MIXER_BUFSIZE / 4u) len = MIXER_BUFSIZE / 4u;
	for (unsigned int i=0;i < HDA_STREAMS;i++) {
		if (!st[i].running() || (ssync & (1u << i)) || !bm_enabled) continue;
		run[runs++] = i;
		if (i < HDA_INPUTS) rec = true;
	}
	if (runs == 0) {
		memset(out,0,len * 4u);
		chan->AddSamples_s16(len,out);
		return;
	}

	const int dac = dac_stream();
	const unsigned int c = node[NODE_DAC].conv & 0xFu;
	double vol[2] = { 0.0, 0.0 };
	if (dac >= 0 && (node[NODE_PIN_OUT].pinctl & 0x40u) && !(ssync & (1u << (unsigned int)dac))) {
		vol[0] = gain(NODE_DAC,0) / 65536.0;
		vol[1] = gain(NODE_DAC,1) / 65536.0;
	}
	static int16_t micbuf[MIXER_BUFSIZE / 2];
	const bool mic = rec && rec_source == REC_MICROPHONE;
	if (mic) MIC_GenerateInput(mic_client,(uint8_t*)micbuf,len * 4u,rate,true,true);

	for (Bitu i=0;i < len;i++) {
		double in[2] = { 0.0, 0.0 };
		const double before[2] = { rec_last[0], rec_last[1] };
		if (rec) {
			record_input(in);
			if (mic) { in[0] = (double)micbuf[i*2u] / 32768.0; in[1] = (double)micbuf[i*2u+1u] / 32768.0; }
			rec_last[0] = in[0];
			rec_last[1] = in[1];
		}
		for (unsigned int k=0;k < runs;k++) {
			HDA_Stream &s = st[run[k]];
			for (s.acc += s.rate();s.acc >= rate;s.acc -= rate) {
				if (run[k] < HDA_INPUTS) {
					/* another rate than that of the mixer channel: between the two frames of the input. What is left
					 * in acc after this block is how far its time is before that of the frame in[]. */
					const double b = (std::min)(1.0,(double)(s.acc - rate) / (double)s.rate());
					const double v[2] = { in[0] + (before[0] - in[0]) * b, in[1] + (before[1] - in[1]) * b };
					record_block(s,v);
				}
				else play_block(s);
			}
		}
		if (dac >= 0) {
			const HDA_Stream &s = st[dac];
			const double l = (double)s.last[c];
			const double r = (c + 1u < s.channels()) ? (double)s.last[c + 1u] : l;
			out[i*2u] = (int16_t)(l * vol[0]);
			out[i*2u+1u] = (int16_t)(r * vol[1]);
		}
		else out[i*2u] = out[i*2u+1u] = 0;
	}
	write_positions();
	update_irq();
	chan->AddSamples_s16(len,out);
}

static void HDA_CallBack(Bitu len) {
	if (hda != NULL) hda->render(len);
}

/* ---- memory mapped I/O ---- */

class HDA_PageHandler : public PageHandler {
public:
	HDA_PageHandler() : PageHandler(PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override { return (uint8_t)rd(addr,1); }
	uint16_t readw(PhysPt addr) override { return (uint16_t)rd(addr,2); }
	uint32_t readd(PhysPt addr) override { return rd(addr,4); }
	void writeb(PhysPt addr,uint8_t val) override { wr(addr,val,1); }
	void writew(PhysPt addr,uint16_t val) override { wr(addr,val,2); }
	void writed(PhysPt addr,uint32_t val) override { wr(addr,val,4); }
private:
	/* accesses are aligned to their size on the bus; anything else is split */
	static uint32_t rd(PhysPt addr,unsigned int len) {
		const unsigned int off = (unsigned int)PAGING_GetPhysicalAddress(addr) & (HDA_BAR_SIZE - 1u);
		if (hda == NULL) return 0xFFFFFFFFu;
		if ((off & 3u) + len > 4u) {
			uint32_t v = 0;
			for (unsigned int i=0;i < len;i++) {
				const unsigned int o = (off + i) & (HDA_BAR_SIZE - 1u);
				v |= ((hda->read(o & ~3u) >> ((o & 3u) * 8u)) & 0xFFu) << (i * 8u);
			}
			return v;
		}
		return hda->read(off & ~3u) >> ((off & 3u) * 8u);
	}
	static void wr(PhysPt addr,uint32_t v,unsigned int len) {
		const unsigned int off = (unsigned int)PAGING_GetPhysicalAddress(addr) & (HDA_BAR_SIZE - 1u);
		if (hda == NULL) return;
		if ((off & 3u) + len > 4u) {
			for (unsigned int i=0;i < len;i++) {
				const unsigned int o = (off + i) & (HDA_BAR_SIZE - 1u),sh = (o & 3u) * 8u;
				hda->write(o & ~3u,((v >> (i * 8u)) & 0xFFu) << sh,0xFFu << sh);
			}
			return;
		}
		const unsigned int sh = (off & 3u) * 8u;
		const uint32_t m = (len == 4u ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u)) << sh;
		if (off >= 0x80u) hda->sync();	/* a stream: up to now it has run as before */
		hda->write(off & ~3u,(v << sh) & m,m);
	}
};

static HDA_PageHandler hda_page_handler;

static PageHandler *HDA_MemCallout(MEM_CalloutObject &co,Bitu phys_page) {
	(void)co; (void)phys_page;
	return (hda != NULL) ? &hda_page_handler : NULL;
}

void HDAudio::install_mem(void) {
	if (mem_cb == MEM_Callout_t_none) mem_cb = MEM_AllocateCallout(MEM_TYPE_PCI);
	if (mem_cb == MEM_Callout_t_none) return;

	MEM_CalloutObject *cb = MEM_GetCallout(mem_cb);
	if (cb == NULL) return;
	cb->Uninstall();
	if (mem_enabled && membase != 0)
		cb->Install(membase >> 12u,MEMMASK_Combine(MEMMASK_FULL,MEMMASK_Range(HDA_BAR_SIZE >> 12u)),HDA_MemCallout);
	MEM_PutCallout(cb);
	PAGING_ClearTLB();
}

HDAudio::HDAudio(uint32_t membase_,unsigned int irq_) : membase(membase_), irq(irq_) {
	chan = mixobj.Install(HDA_CallBack,48000,"HDAUDIO");
	power_on();
	chan->Enable(true);
	install_mem();
}

HDAudio::~HDAudio() {
	if (irq_raised) PIC_SetIRQLine(irq,PIC_LINE_HDAUDIO,false);
	if (mem_cb != MEM_Callout_t_none) MEM_FreeCallout(mem_cb);
}

/* ---- PCI ---- */

class PCI_HDA_Device : public PCI_Device {
public:
	PCI_HDA_Device(uint32_t membase,unsigned int irq) : PCI_Device(0x8086,0x2668) {
		config[0x08] = 0x03;			/* revision */
		config[0x09] = 0x00;			/* class 040300h: High Definition Audio */
		config[0x0A] = 0x03;
		config[0x0B] = 0x04;
		config[0x0E] = 0x00;			/* header type */
		host_writew(config+0x04,0x0006);	/* memory space and bus master enabled, as a BIOS leaves it */
		host_writew(config+0x06,0x0000);
		host_writew(config_writemask+0x04,0x0406);
		config_writemask[0x0C] = 0xFF;		/* cache line size, no function */
		host_writed(config+0x10,membase | 0x04u); /* 16 KB of memory space, 64-bit address */
		host_writed(config_writemask+0x10,~(uint32_t)(HDA_BAR_SIZE - 1u));
		host_writed(config_writemask+0x14,0xFFFFFFFFu);
		host_writew(config+0x2C,0xD05B);	/* subsystem */
		host_writew(config+0x2E,0x0001);
		config[0x3C] = (uint8_t)irq;		/* interrupt line, as the BIOS routed PIRQA# */
		config_writemask[0x3C] = 0xFF;
		config[0x3D] = 0x01;			/* INTA# */
		config[0x40] = 0x01;			/* HDCTL: the link is High Definition Audio, not AC'97 */
		config_writemask[0x44] = 0x07;		/* TCSEL: traffic class, no function */
	}
	bool config_saved_elsewhere() const override { return true; } /* component "HDAudio" */
	void config_written(uint8_t regnum,Bitu iolen) override {
		if (hda != NULL && (config_touches(regnum,iolen,0x04,0x05) || config_touches(regnum,iolen,0x10,0x17))) config_changed();
	}
	void config_changed(void) {
		/* above 4 GB it is out of reach */
		const uint32_t a = (host_readd(config+0x14) == 0) ? (host_readd(config+0x10) & ~(uint32_t)(HDA_BAR_SIZE - 1u)) : 0u;
		const bool mem = (config[0x04] & 0x02) != 0;
		const bool bm = (config[0x04] & 0x04) != 0;
		const bool intx = (config[0x05] & 0x04) == 0;
		if (bm != hda->bm_enabled) {
			hda->sync();
			hda->bm_enabled = bm;
		}
		if (intx != hda->intx_enabled) {
			hda->intx_enabled = intx;
			hda->update_irq();
		}
		if (a != hda->membase || mem != hda->mem_enabled) {
			hda->membase = a;
			hda->mem_enabled = mem;
			hda->install_mem();
		}
	}
};

/* the PCI device, for save states (the PCI bus deletes it at power-on) */
static PCI_HDA_Device *hda_pci = NULL;

static void HDA_Destroy(void) {
	if (hda != NULL) {
		delete hda;
		hda = NULL;
	}
	hda_pci = NULL;
}

/* power-on: the PCI bus emulation has just been reset and has deleted its devices, this one goes back on it */
static void HDA_OnPowerOn(Section *sec) {
	(void)sec;
	HDA_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("hdaudio"));
	if (section == NULL || IS_PC98_ARCH || control->opt_silent) return;
	if (std::string(section->Get_string("type")) != "ich6") return;
	if (!has_pcibus_enable()) {
		LOG_MSG("HD Audio: needs the PCI bus ([dosbox] enable pci bus=true)");
		return;
	}
	uint32_t membase = (uint32_t)section->Get_hex("membase") & ~(uint32_t)(HDA_BAR_SIZE - 1u);
	if (membase < 0x1000000u) {
		LOG_MSG("HD Audio: membase is too low, using F0000000h");
		membase = 0xF0000000u;
	}
	membase = MEM_DeviceBaseOutsideRAM("HD Audio",membase);
	const unsigned int irq = (unsigned int)section->Get_int("irq");

	PCI_HDA_Device *pci = new PCI_HDA_Device(membase,irq);
	/* a slot of its own, see AC97_OnPowerOn() */
	if (RegisterPCIDevice(pci,0,15) < 0) {
		delete pci;
		return;
	}
	hda_pci = pci;
	hda = new HDAudio(membase,irq);
	hda->rec_source = MIC_SourceFromString(section->Get_string("recording source"));
	LOG_MSG("HD Audio: Intel ICH6 controller at memory %08lXh IRQ %u",(unsigned long)membase,irq);
}

static void HDA_OnReset(Section *sec) {
	(void)sec;
	if (hda != NULL) {
		hda->sync();
		hda->power_on();
	}
}

static void HDA_ShutDown(Section *sec) {
	(void)sec;
	HDA_Destroy();
}

/* the recording source can change at any time, the rest of the settings at power on */
static void HDAudio_OnPropChange(Section *sec) {
	if (hda != NULL) hda->rec_source = MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source"));
}

void HDAudio_Init() {
	control->GetSection("hdaudio")->onpropchange.push_back(&HDAudio_OnPropChange);
	AddExitFunction(AddExitFunctionFuncPair(HDA_ShutDown),true);
	AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(HDA_OnPowerOn));
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(HDA_OnReset));
}

/* save states: an optional component, so states saved without it still load. It keeps the PCI configuration space, the
 * registers, the codec and the stream positions; the IRQ line level is in the PIC's state. */
namespace {
class SerializeHDAudio : public SerializeGlobalPOD {
public:
	SerializeHDAudio() : SerializeGlobalPOD("HDAudio") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	template <class S,class T> static void v(S &s,T &x) { s(&x,sizeof(x)); }
	template <class S> static void flag(S &s,bool &x) {
		uint8_t b = x ? 1 : 0;
		s(&b,sizeof(b));
		x = b != 0;
	}

	/* the state after the version and present bytes, in one direction or the other */
	template <class S> static void state(S &s) {
		HDAudio &h = *hda;
		double clock = (double)(PIC_FullIndex() - h.clock_start);
		s(hda_pci->config,256);
		v(s,h.gctl); v(s,h.wakeen); v(s,h.statests); v(s,h.gsts); v(s,h.intctl); v(s,h.ssync);
		v(s,h.corbl); v(s,h.corbu); v(s,h.corbwp); v(s,h.corbrp); flag(s,h.corbrp_rst); v(s,h.corbctl);
		v(s,h.rirbl); v(s,h.rirbu); v(s,h.rirbwp); v(s,h.rintcnt); v(s,h.rirbctl); v(s,h.rirbsts);
		v(s,h.icw); v(s,h.irr); v(s,h.ics); v(s,h.dpl); v(s,h.dpu);
		v(s,clock);
		h.clock_start = PIC_FullIndex() - clock;
		for (unsigned int i=0;i < HDA_STREAMS;i++) {
			HDA_Stream &t = h.st[i];
			v(s,t.ctl); v(s,t.sts); v(s,t.lpib); v(s,t.cbl); v(s,t.lvi); v(s,t.fifow); v(s,t.fifos); v(s,t.fmt);
			v(s,t.bdpl); v(s,t.bdpu); flag(s,t.loaded); v(s,t.index); v(s,t.flags); v(s,t.addr); v(s,t.len); v(s,t.pos);
			v(s,t.acc); v(s,t.last);
		}
		for (unsigned int i=0;i < NODE_COUNT;i++) {
			HDA_Node &n = h.node[i];
			v(s,n.amp); v(s,n.fmt); v(s,n.conv); v(s,n.pinctl); v(s,n.unsol); v(s,n.power); v(s,n.config);
		}
		flag(s,h.irq_raised); /* the PIC state has the line level */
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
		const uint8_t head[2] = { version, (uint8_t)((hda != NULL && hda_pci != NULL) ? 1 : 0) };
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
			LOG_MSG("HD Audio: save state version %u not supported, state not loaded",(unsigned int)head[0]);
			return;
		}
		if (!head[1]) return;
		if (hda == NULL || hda_pci == NULL) {
			LOG_MSG("HD Audio: the save state has the device but this machine does not, state not loaded");
			return;
		}
		In i = { stream };
		state(i);
		PIC_RestoreIRQLine(hda->irq,PIC_LINE_HDAUDIO,hda->irq_raised);
		hda_pci->config_changed();
		{
			const int n = hda->dac_stream();
			hda->rate = (n >= 0) ? hda->st[n].rate() : 48000u;
			hda->chan->SetFreq(hda->rate);
		}
	}
} dummy_hdaudio;
}
