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

/* Ensoniq AudioPCI (ES1370), a PCI bus master sound card, from the ENSONIQ AudioPCI ES1370 preliminary
 * specification (Rev 2.3, 1997-01-17).
 *
 * PCI configuration space: vendor 1274h, device 5000h, class 040100h (multimedia audio), subsystem
 * 4942h/4C4Ch, one I/O BAR of 64 bytes, INTA#. There is no PCI interrupt router in DOSBox-X: INTA# goes to
 * the IRQ of the configuration, which the interrupt line register (3Ch) reports as a BIOS would.
 *
 * I/O registers (BAR0 + offset):
 *   00h control: ADC_STOP, XCTL1, PCLKDIV (DAC2 clock), WTSRSEL (DAC1 rate), DAC_SYNC, CCB_INTRM, XCTL0,
 *       DAC1_EN, DAC2_EN, ADC_EN, UART_EN, JYSTK_EN, CDC_EN, SERR_DISABLE. Power on 00000001h.
 *   04h status: INTR (bit 31), CSTAT/CBUSY/CWRIP (the codec is never busy here), VC, MCCB, UART, DAC1,
 *       DAC2, ADC.
 *   08h UART data, 09h UART status (read: RXINT bit 7, TXINT bit 2, TXRDY bit 1, RXRDY bit 0) and control
 *       (write: RXINTEN bit 7, TXINTEN bits 6-5 = 01b, CNTRL bits 1-0 = 11b software reset), 0Ah test mode.
 *       MIDI out goes to the MIDI device of DOSBox-X; there is no MIDI in.
 *   0Ch memory page (bits 3-0) for the 16 bytes at 30h-3Fh.
 *   10h codec write: AK4531 register (bits 15-8) and value (bits 7-0). The values are kept; the AK4531
 *       mixer is not applied to the output yet.
 *   18h-1Fh legacy: not in the ES1370 document, emulated as the ES1371 document describes 18h, which is
 *       how Ensoniq's DOS driver (APINIT 2.37) programs the ES1370 (it writes 2Fh to 1Ah and 48h to 1Bh:
 *       Soundscape base 330h, codec 530h, Sound Blaster 220h, AdLib and master DMA captures, HIB).
 *       Upper word: JFAST, HIB, VSB, VMPU, VCDC, FIRQ and the capture enables of the Soundscape base
 *       (320h-357h by VMPU), codec (530h/E80h/F40h by VCDC), Sound Blaster (220h/240h by VSB), AdLib
 *       (388h-38Bh), master/slave PIC (20h-21h, A0h-A1h) and master/slave DMA controller (00h-0Fh,
 *       C0h-DFh). An access by the CPU to a captured port goes to whatever is there as usual (an empty
 *       port reads FFh), and the chip latches the event number (bits 10-8), address bits 4-0 (7-3) and
 *       read/write (bit 2) and clears INT# (bit 0), then asserts SERR#, which is the NMI, unless
 *       SERR_DISABLE (control bit 0) is set. The NMI comes after the I/O instruction: the driver's NMI
 *       handler emulates the access (for a read, by changing the saved AL). Bits 15-11 read 1. A write
 *       to the low byte sets INT# back to 1. While INT# is 0 no other event is latched. FIRQ forces the
 *       interrupt. JFAST and HIB are kept only.
 *   20h serial interface control: loop/stop mode, pause, interrupt enables (clearing one clears its
 *       interrupt), P1_SCT_RLD, P2_DAC_SEN, the formats (8/16 bit, mono/stereo), P2_ST_INC/P2_END_INC
 *       (not used).
 *   24h/28h/2Ch DAC1/DAC2/ADC sample count: bits 15-0 the number of sample frames minus one between
 *       interrupts, bits 31-16 the current count down.
 *   30h-3Fh internal memory, page 0Ch: DAC1 frame (PCI address, then buffer size in longwords minus one
 *       in bits 15-0 and the longwords transferred in bits 31-16), DAC2 frame; page 0Dh: ADC frame.
 *       Pages 0-0Bh (the sample caches) and 0Eh-0Fh (the UART FIFO) are plain storage.
 *
 * Playback: the channels read their buffer from guest memory as the mixer asks for samples (the real
 * chip fetches 8 longword bursts into its 64 byte caches ahead of time). DAC1 runs at the WTSRSEL rate
 * (5512.5, 11025, 22050, 44100 Hz), DAC2 at 1411200 / (PCLKDIV + 2) Hz. 8 bit samples are unsigned,
 * 16 bit samples signed; mono plays on both sides. The ADC records silence at the DAC2 rate (the codec
 * clocks the ADC from the DAC2 clock) into its buffer. Each channel counts the sample frames down from the
 * sample count; past zero it sets its interrupt (if enabled) and reloads, or stops in stop mode. */

#include <string.h>
#include <math.h>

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
#include "cpu.h"

void MIDI_RawOutByte(uint8_t data);
Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

enum {
	APCI_CTRL_ADC_STOP	= 1u << 31u,
	APCI_CTRL_CCB_INTRM	= 1u << 10u,
	APCI_CTRL_DAC1_EN	= 1u << 6u,
	APCI_CTRL_DAC2_EN	= 1u << 5u,
	APCI_CTRL_ADC_EN	= 1u << 4u,
	APCI_CTRL_UART_EN	= 1u << 3u,

	APCI_STAT_INTR		= 1u << 31u,
	APCI_STAT_UART		= 1u << 3u,
	APCI_STAT_DAC1		= 1u << 2u,
	APCI_STAT_DAC2		= 1u << 1u,
	APCI_STAT_ADC		= 1u << 0u,

	APCI_SCTRL_R1_LOOP_SEL	= 1u << 15u,
	APCI_SCTRL_P2_LOOP_SEL	= 1u << 14u,
	APCI_SCTRL_P1_LOOP_SEL	= 1u << 13u,
	APCI_SCTRL_P2_PAUSE	= 1u << 12u,
	APCI_SCTRL_P1_PAUSE	= 1u << 11u,
	APCI_SCTRL_R1_INT_EN	= 1u << 10u,
	APCI_SCTRL_P2_INTR_EN	= 1u << 9u,
	APCI_SCTRL_P1_INTR_EN	= 1u << 8u,
	APCI_SCTRL_P1_SCT_RLD	= 1u << 7u,
	APCI_SCTRL_P2_DAC_SEN	= 1u << 6u
};

class AudioPCI;
static AudioPCI *audiopci = NULL;

/* one of DAC1, DAC2, ADC */
struct AudioPCI_Channel {
	unsigned int	index = 0;		/* 0 DAC1, 1 DAC2, 2 ADC */
	bool		running = false;	/* enabled and not stopped (stop mode at the end of the count) */
	uint32_t	byte_pos = 0;		/* position in the buffer */
	uint16_t	curr_samp_ct = 0;	/* sample frames left until the interrupt */
	int16_t		last[2] = { 0, 0 };	/* last sample frame played, for pause and stop */
	MixerChannel	*chan = NULL;
	uint32_t	rate = 0;
};

class AudioPCI {
public:
	uint32_t	ctrl = 0x00000001;
	uint32_t	status = 0x00000060;
	uint8_t		uart_ctrl = 0;
	uint8_t		uart_test = 0;
	uint8_t		mem_page = 0;
	uint8_t		codec_reg[256] = {};
	uint16_t	codec_last = 0;
	uint32_t	legacy = 0;		/* 18h upper word: control */
	uint16_t	legacy_event = 0;	/* 18h bits 10-2 of the latched event */
	bool		legacy_int = false;	/* an event is latched (INT#, bit 0, reads 0) */
	uint32_t	sctrl = 0;
	uint16_t	samp_ct[3] = { 0, 0, 0 };
	uint8_t		mem[256] = {};		/* 16 pages of 16 bytes */

	AudioPCI_Channel ch[3];
	MixerObject	mixobj[2];

	uint16_t	base = 0;
	unsigned int	irq = 11;
	bool		io_enabled = true;
	bool		bm_enabled = true;
	bool		irq_raised = false;

	IO_ReadHandleObject	rh;
	IO_WriteHandleObject	wh;

	AudioPCI(uint16_t iobase,unsigned int irq_);
	~AudioPCI();

	void install_io(void);
	void reset(void);

	uint8_t readb(unsigned int off);
	void writeb(unsigned int off,uint8_t v);
	void commit(unsigned int off,unsigned int len,uint32_t old_ctrl,uint32_t old_sctrl);

	uint32_t frame_addr(unsigned int c) const;
	uint32_t frame_bytes(unsigned int c) const;
	void store_count(unsigned int c);
	void load_position(unsigned int c);
	void start_channel(unsigned int c);
	void update_rates(void);
	void update_irq(void);
	void count_frame(unsigned int c);
	void render(unsigned int c,Bitu len);
	void record(Bitu len);
	void uart_update(void);
	void legacy_update(void);
	void legacy_capture(Bitu port,bool write);
};

static uint32_t mem_rd32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

static void mem_wr32(uint8_t *p,uint32_t v) {
	p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u); p[2] = (uint8_t)(v >> 16u); p[3] = (uint8_t)(v >> 24u);
}

/* frame registers: page 0Ch DAC1 at +0/+4, DAC2 at +8/+0Ch, page 0Dh ADC at +0/+4 */
static unsigned int frame_offset(unsigned int c) {
	return (c == 2) ? 0xD0u : (0xC0u + c * 8u);
}

uint32_t AudioPCI::frame_addr(unsigned int c) const {
	return mem_rd32(mem + frame_offset(c));
}

uint32_t AudioPCI::frame_bytes(unsigned int c) const {
	return ((mem_rd32(mem + frame_offset(c) + 4u) & 0xFFFFu) + 1u) * 4u;
}

/* the longwords transferred, in frame register 2 bits 31-16 */
void AudioPCI::store_count(unsigned int c) {
	uint8_t *p = mem + frame_offset(c) + 4u;
	const uint32_t v = (mem_rd32(p) & 0xFFFFu) | ((ch[c].byte_pos >> 2u) << 16u);
	mem_wr32(p,v);
}

/* the driver wrote frame register 2: continue from the count it wrote */
void AudioPCI::load_position(unsigned int c) {
	const uint32_t count = mem_rd32(mem + frame_offset(c) + 4u) >> 16u;
	ch[c].byte_pos = (count * 4u) % frame_bytes(c);
}

void AudioPCI::start_channel(unsigned int c) {
	ch[c].running = true;
	ch[c].curr_samp_ct = samp_ct[c];
	load_position(c);
}

void AudioPCI::update_rates(void) {
	static const uint32_t dac1_rates[4] = { 5512, 11025, 22050, 44100 };
	const uint32_t r1 = dac1_rates[(ctrl >> 12u) & 3u];
	const uint32_t div = (ctrl >> 16u) & 0x1FFFu;
	uint32_t r2 = 1411200u / (div + 2u);
	if (r2 < 1000u) r2 = 1000u;
	if (r2 > 48000u) r2 = 48000u;
	const uint32_t rates[2] = { r1, r2 };
	for (unsigned int c=0;c < 2;c++) {
		if (ch[c].chan != NULL && ch[c].rate != rates[c]) {
			ch[c].chan->FillUp();
			ch[c].chan->SetFreq(rates[c]);
			ch[c].rate = rates[c];
		}
	}
	ch[2].rate = r2;
}

void AudioPCI::update_irq(void) {
	const bool pending = (status & (APCI_STAT_UART | APCI_STAT_DAC1 | APCI_STAT_DAC2 | APCI_STAT_ADC | 0x10u)) != 0;
	if (pending) status |= APCI_STAT_INTR; else status &= ~APCI_STAT_INTR;
	if (pending && !irq_raised) PIC_ActivateIRQ(irq);
	else if (!pending && irq_raised) PIC_DeActivateIRQ(irq);
	irq_raised = pending;
}

void AudioPCI::uart_update(void) {
	/* the transmitter is always ready (MIDI out has no delay here): TXINT whenever TXINTEN is 01b */
	if ((ctrl & APCI_CTRL_UART_EN) && (uart_ctrl & 0x60u) == 0x20u) status |= APCI_STAT_UART;
	else status &= ~APCI_STAT_UART;
	update_irq();
}

/* one sample frame done on channel c: count down, interrupt and reload or stop at the end */
void AudioPCI::count_frame(unsigned int c) {
	AudioPCI_Channel &h = ch[c];
	if (h.curr_samp_ct != 0) {
		h.curr_samp_ct--;
		return;
	}
	static const uint32_t int_en[3] = { APCI_SCTRL_P1_INTR_EN, APCI_SCTRL_P2_INTR_EN, APCI_SCTRL_R1_INT_EN };
	static const uint32_t stat[3] = { APCI_STAT_DAC1, APCI_STAT_DAC2, APCI_STAT_ADC };
	static const uint32_t loop_sel[3] = { APCI_SCTRL_P1_LOOP_SEL, APCI_SCTRL_P2_LOOP_SEL, APCI_SCTRL_R1_LOOP_SEL };
	if (sctrl & int_en[c]) {
		status |= stat[c];
		update_irq();
	}
	h.curr_samp_ct = samp_ct[c];
	if (sctrl & loop_sel[c]) h.running = false; /* stop mode */
}

void AudioPCI::render(unsigned int c,Bitu len) {
	AudioPCI_Channel &h = ch[c];
	static const uint32_t en[2] = { APCI_CTRL_DAC1_EN, APCI_CTRL_DAC2_EN };
	static const uint32_t pause[2] = { APCI_SCTRL_P1_PAUSE, APCI_SCTRL_P2_PAUSE };
	int16_t *out = (int16_t*)MixTemp;
	if (len > MIXER_BUFSIZE / 4u) len = MIXER_BUFSIZE / 4u;

	const unsigned int fmt = (sctrl >> (c * 2u)) & 3u;	/* bit 1: 16 bit, bit 0: stereo */
	const unsigned int bps = ((fmt & 2u) ? 2u : 1u) * ((fmt & 1u) ? 2u : 1u);
	const bool enabled = (ctrl & en[c]) != 0;

	for (Bitu i=0;i < len;i++) {
		if (enabled && h.running && bm_enabled && !(sctrl & pause[c])) {
			const uint32_t size = frame_bytes(c);
			const PhysPt a = (PhysPt)(frame_addr(c) + h.byte_pos);
			int16_t l,r;
			if (fmt & 2u) {
				l = (int16_t)phys_readw(a);
				r = (fmt & 1u) ? (int16_t)phys_readw(a + 2u) : l;
			}
			else {
				l = (int16_t)(((int)phys_readb(a) - 128) << 8);
				r = (fmt & 1u) ? (int16_t)(((int)phys_readb(a + 1u) - 128) << 8) : l;
			}
			h.byte_pos += bps;
			if (h.byte_pos >= size) h.byte_pos = 0;
			h.last[0] = l; h.last[1] = r;
			count_frame(c);
		}
		else if (!enabled && !(c == 1 && (sctrl & APCI_SCTRL_P2_DAC_SEN) && !h.running)) {
			/* a disabled channel plays zeros (DAC2 the last sample with P2_DAC_SEN, once stopped) */
			h.last[0] = h.last[1] = 0;
		}
		out[i*2u+0u] = h.last[0];
		out[i*2u+1u] = h.last[1];
	}
	store_count(c);
	h.chan->AddSamples_s16(len,out);
}

/* the ADC records silence at the DAC2 rate */
void AudioPCI::record(Bitu len) {
	AudioPCI_Channel &h = ch[2];
	if (!(ctrl & APCI_CTRL_ADC_EN) || (ctrl & APCI_CTRL_ADC_STOP) || !h.running || !bm_enabled) return;

	const unsigned int fmt = (sctrl >> 4u) & 3u;
	const unsigned int bps = ((fmt & 2u) ? 2u : 1u) * ((fmt & 1u) ? 2u : 1u);
	for (Bitu i=0;i < len && h.running;i++) {
		const PhysPt a = (PhysPt)(frame_addr(2) + h.byte_pos);
		for (unsigned int b=0;b < bps;b++)
			phys_writeb(a + b,(fmt & 2u) ? 0x00 : 0x80); /* 8 bit samples have the msb inverted */
		h.byte_pos += bps;
		if (h.byte_pos >= frame_bytes(2)) h.byte_pos = 0;
		count_frame(2);
	}
	store_count(2);
}

static void AudioPCI_DAC1_Callback(Bitu len) {
	if (audiopci != NULL) audiopci->render(0,len);
}

static void AudioPCI_DAC2_Callback(Bitu len) {
	if (audiopci == NULL) return;
	audiopci->render(1,len);
	audiopci->record(len);
}

uint8_t AudioPCI::readb(unsigned int off) {
	switch (off) {
		case 0x00: case 0x01: case 0x02: case 0x03:
			return (uint8_t)(ctrl >> ((off & 3u) * 8u));
		case 0x04: case 0x05: case 0x06: case 0x07:
			return (uint8_t)(status >> ((off & 3u) * 8u));
		case 0x08:
			return 0x00; /* no MIDI in */
		case 0x09:
			return (uint8_t)(0x02u | ((status & APCI_STAT_UART) ? 0x04u : 0x00u)); /* TXRDY, TXINT */
		case 0x0A:
			return uart_test;
		case 0x0B:
			return 0x00;
		case 0x0C:
			return mem_page;
		case 0x0D: case 0x0E: case 0x0F:
			return 0x00;
		case 0x10: case 0x11:
			return (uint8_t)(codec_last >> ((off & 1u) * 8u));
		case 0x18: case 0x19: case 0x1A: case 0x1B: {
			const uint32_t v = (legacy & 0xFFFF0000u) | 0xF800u | legacy_event | (legacy_int ? 0u : 1u);
			return (uint8_t)(v >> ((off & 3u) * 8u));
		}
		case 0x20: case 0x21: case 0x22: case 0x23:
			return (uint8_t)(sctrl >> ((off & 3u) * 8u));
		case 0x24: case 0x25: case 0x26: case 0x27:
		case 0x28: case 0x29: case 0x2A: case 0x2B:
		case 0x2C: case 0x2D: case 0x2E: case 0x2F: {
			const unsigned int c = (off - 0x24u) >> 2u;
			const uint32_t v = samp_ct[c] | ((uint32_t)ch[c].curr_samp_ct << 16u);
			return (uint8_t)(v >> ((off & 3u) * 8u));
		}
		default:
			if (off >= 0x30 && off < 0x40) return mem[mem_page * 16u + (off - 0x30u)];
			return 0xFF;
	}
}

void AudioPCI::writeb(unsigned int off,uint8_t v) {
	switch (off) {
		case 0x00: case 0x01: case 0x02: case 0x03: {
			const unsigned int sh = (off & 3u) * 8u;
			ctrl = (ctrl & ~(0xFFu << sh)) | ((uint32_t)v << sh);
			break;
		}
		case 0x08:
			if (ctrl & APCI_CTRL_UART_EN) MIDI_RawOutByte(v);
			break;
		case 0x09:
			uart_ctrl = v;
			if ((v & 3u) == 3u) uart_ctrl = 0; /* software reset */
			break;
		case 0x0A:
			uart_test = v & 1u;
			break;
		case 0x0C:
			mem_page = v & 0x0Fu;
			break;
		case 0x10: case 0x11: {
			const unsigned int sh = (off & 1u) * 8u;
			codec_last = (uint16_t)((codec_last & ~(0xFFu << sh)) | ((unsigned int)v << sh));
			break;
		}
		case 0x18:
			legacy_int = false; /* a write resets the legacy interrupt flag */
			break;
		case 0x1A: case 0x1B: {
			const unsigned int sh = (off & 3u) * 8u;
			legacy = (legacy & ~(0xFFu << sh)) | ((uint32_t)v << sh);
			break;
		}
		case 0x20: case 0x21: case 0x22: {
			const unsigned int sh = (off & 3u) * 8u;
			sctrl = (sctrl & ~(0xFFu << sh)) | ((uint32_t)v << sh);
			sctrl &= 0x003FFFFFu;
			break;
		}
		case 0x24: case 0x25: case 0x28: case 0x29: case 0x2C: case 0x2D: {
			const unsigned int c = (off - 0x24u) >> 2u;
			const unsigned int sh = (off & 1u) * 8u;
			samp_ct[c] = (uint16_t)((samp_ct[c] & ~(0xFFu << sh)) | ((unsigned int)v << sh));
			break;
		}
		default:
			if (off >= 0x30 && off < 0x40) mem[mem_page * 16u + (off - 0x30u)] = v;
			break;
	}
}

/* after a write of len bytes at off: act on what changed */
void AudioPCI::commit(unsigned int off,unsigned int len,uint32_t old_ctrl,uint32_t old_sctrl) {
	const unsigned int end = off + len;

	if (off < 0x04) {
		static const uint32_t en[3] = { APCI_CTRL_DAC1_EN, APCI_CTRL_DAC2_EN, APCI_CTRL_ADC_EN };
		for (unsigned int c=0;c < 3;c++) {
			if ((ctrl & en[c]) && !(old_ctrl & en[c])) start_channel(c);
			else if (!(ctrl & en[c])) ch[c].running = false;
		}
		update_rates();
		uart_update();
	}
	if (off <= 0x09 && end > 0x09) uart_update();
	if (off < 0x1C && end > 0x1A) legacy_update();
	if (off <= 0x11 && end > 0x11) {
		/* the codec takes the register and value when the address byte is written */
		codec_reg[codec_last >> 8u] = (uint8_t)codec_last;
	}
	if (off < 0x24 && end > 0x20) {
		/* clearing an interrupt enable clears the interrupt */
		if (!(sctrl & APCI_SCTRL_P1_INTR_EN)) status &= ~APCI_STAT_DAC1;
		if (!(sctrl & APCI_SCTRL_P2_INTR_EN)) status &= ~APCI_STAT_DAC2;
		if (!(sctrl & APCI_SCTRL_R1_INT_EN)) status &= ~APCI_STAT_ADC;
		/* P1_SCT_RLD: reload the DAC1 sample counter on the rising edge */
		if ((sctrl & APCI_SCTRL_P1_SCT_RLD) && !(old_sctrl & APCI_SCTRL_P1_SCT_RLD)) ch[0].curr_samp_ct = samp_ct[0];
		update_irq();
	}
	if (end > 0x30 && off < 0x40 && (mem_page == 0x0C || mem_page == 0x0D)) {
		/* frame register 2 written: continue from the count written */
		for (unsigned int c=0;c < 3;c++) {
			const unsigned int fo = frame_offset(c) + 4u;
			const unsigned int lo = mem_page * 16u + (off - 0x30u), hi = lo + len;
			if (lo < fo + 4u && hi > fo) load_position(c);
		}
	}
}

/* the legacy event capture watches the ports of other devices */
static void AudioPCI_Snoop(Bitu port,Bitu iolen,bool write) {
	(void)iolen;
	if (audiopci != NULL) audiopci->legacy_capture(port,write);
}

void AudioPCI::legacy_update(void) {
	io_snoop_handler = ((legacy & 0x00FF0000u) != 0) ? AudioPCI_Snoop : NULL;
	if (legacy & (1u << 24u)) { /* FIRQ: force the interrupt */
		legacy_int = true;
		if (!(ctrl & 1u)) CPU_Raise_NMI();
	}
}

void AudioPCI::legacy_capture(Bitu port,bool write) {
	unsigned int ev;
	static const uint16_t vmpu[4] = { 0x320, 0x330, 0x340, 0x350 };
	static const uint16_t vcdc[4] = { 0x530, 0x000, 0xE80, 0xF40 };
	const uint16_t sb = (legacy & (1u << 29u)) ? 0x240 : 0x220;
	if ((legacy & (1u << 16u)) && port >= vmpu[(legacy >> 27u) & 3u] && port < vmpu[(legacy >> 27u) & 3u] + 8u) ev = 0;
	else if ((legacy & (1u << 17u)) && vcdc[(legacy >> 25u) & 3u] != 0 && port >= vcdc[(legacy >> 25u) & 3u] &&
		port < vcdc[(legacy >> 25u) & 3u] + 8u) ev = 1;
	else if ((legacy & (1u << 18u)) && port >= sb && port < sb + 0x10u) ev = 2;
	else if ((legacy & (1u << 19u)) && port >= 0x388 && port <= 0x38B) ev = 3;
	else if ((legacy & (1u << 20u)) && (port == 0x20 || port == 0x21)) ev = 4;
	else if ((legacy & (1u << 21u)) && port <= 0x0F) ev = 5;
	else if ((legacy & (1u << 22u)) && (port == 0xA0 || port == 0xA1)) ev = 6;
	else if ((legacy & (1u << 23u)) && port >= 0xC0 && port <= 0xDF) ev = 7;
	else return;

	if (legacy_int) return; /* the previous event has not been acknowledged */
	legacy_event = (uint16_t)((ev << 8u) | ((port & 0x1Fu) << 3u) | (write ? 0x04u : 0x00u));
	legacy_int = true;
	if (!(ctrl & 1u)) CPU_Raise_NMI(); /* SERR# */
}

static Bitu AudioPCI_Read(Bitu port,Bitu iolen) {
	if (audiopci == NULL) return ~0u;
	const unsigned int off = (unsigned int)(port - audiopci->base) & 0x3Fu;
	uint32_t v = 0;
	for (unsigned int i=0;i < iolen;i++) v |= (uint32_t)audiopci->readb((off + i) & 0x3Fu) << (i * 8u);
	return v;
}

static void AudioPCI_Write(Bitu port,Bitu val,Bitu iolen) {
	if (audiopci == NULL) return;
	const unsigned int off = (unsigned int)(port - audiopci->base) & 0x3Fu;
	const uint32_t old_ctrl = audiopci->ctrl, old_sctrl = audiopci->sctrl;
	for (unsigned int i=0;i < iolen;i++) audiopci->writeb((off + i) & 0x3Fu,(uint8_t)(val >> (i * 8u)));
	audiopci->commit(off,(unsigned int)iolen,old_ctrl,old_sctrl);
}

void AudioPCI::install_io(void) {
	rh.Uninstall();
	wh.Uninstall();
	if (!io_enabled || base == 0) return;
	rh.Install(base,AudioPCI_Read,IO_MB|IO_MW|IO_MD,0x40);
	wh.Install(base,AudioPCI_Write,IO_MB|IO_MW|IO_MD,0x40);
}

void AudioPCI::reset(void) {
	ctrl = 0x00000001;
	status = 0x00000060;
	uart_ctrl = uart_test = mem_page = 0;
	codec_last = 0;
	legacy = 0;
	legacy_event = 0;
	legacy_int = false;
	legacy_update();
	sctrl = 0;
	for (unsigned int c=0;c < 3;c++) {
		samp_ct[c] = 0;
		ch[c].running = false;
		ch[c].byte_pos = 0;
		ch[c].curr_samp_ct = 0;
		ch[c].last[0] = ch[c].last[1] = 0;
	}
	update_rates();
	update_irq();
}

AudioPCI::AudioPCI(uint16_t iobase,unsigned int irq_) : base(iobase), irq(irq_) {
	for (unsigned int c=0;c < 3;c++) ch[c].index = c;
	ch[0].chan = mixobj[0].Install(AudioPCI_DAC1_Callback,22050,"AUDIOPCI-DAC1");
	ch[1].chan = mixobj[1].Install(AudioPCI_DAC2_Callback,22050,"AUDIOPCI-DAC2");
	ch[0].rate = ch[1].rate = 22050;
	for (unsigned int c=0;c < 2;c++) ch[c].chan->Enable(true);
	reset();
	install_io();
}

AudioPCI::~AudioPCI() {
	io_snoop_handler = NULL;
	if (irq_raised) PIC_DeActivateIRQ(irq);
	rh.Uninstall();
	wh.Uninstall();
}

/* the PCI configuration space */
class PCI_AudioPCI_Device : public PCI_Device {
public:
	PCI_AudioPCI_Device(uint16_t iobase,unsigned int irq) : PCI_Device(0x1274,0x5000) {
		config[0x08] = 0x00;			/* revision */
		config[0x09] = 0x00;			/* class 040100h: multimedia audio */
		config[0x0A] = 0x01;
		config[0x0B] = 0x04;
		config[0x0E] = 0x00;			/* header type */
		host_writew(config+0x04,0x0005);	/* I/O space and bus master enabled, as a BIOS leaves it */
		host_writew(config+0x06,0x0400);	/* DEVSEL timing 10b */
		host_writew(config_writemask+0x04,0x0105); /* I/O, bus master, SERR# enable */
		config_writemask[0x0D] = 0xF8;		/* latency timer */
		host_writed(config+0x10,(uint32_t)iobase | 0x01u); /* BAR0: 64 bytes of I/O space */
		host_writed(config_writemask+0x10,0x0000FFC0u);
		host_writew(config+0x2C,0x4942);	/* subsystem vendor */
		host_writew(config+0x2E,0x4C4C);	/* subsystem */
		config[0x3C] = (uint8_t)irq;		/* interrupt line, as the BIOS routed INTA# */
		config_writemask[0x3C] = 0x0F;
		config[0x3D] = 0x01;			/* INTA# */
		config[0x3E] = 0x0C;			/* Min_Gnt */
		config[0x3F] = 0x80;			/* Max_Lat */
	}
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		PCI_Device::config_write(regnum,iolen,value);
		if (audiopci == NULL) return;
		const uint16_t nb = (uint16_t)(host_readd(config+0x10) & 0xFFC0u);
		const bool io = (config[0x04] & 0x01) != 0;
		audiopci->bm_enabled = (config[0x04] & 0x04) != 0;
		if (nb != audiopci->base || io != audiopci->io_enabled) {
			audiopci->base = nb;
			audiopci->io_enabled = io;
			audiopci->install_io();
		}
	}
};

/* the card's PCI device, for save states (the PCI bus deletes it at power-on) */
static PCI_AudioPCI_Device *audiopci_pci = NULL;

static void AudioPCI_Destroy(void) {
	if (audiopci != NULL) {
		delete audiopci;
		audiopci = NULL;
	}
	audiopci_pci = NULL;
}

/* power-on: the PCI bus emulation has just been reset and has deleted its devices, the card goes back on
 * it */
static void AudioPCI_OnPowerOn(Section *sec) {
	(void)sec;
	AudioPCI_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("audiopci"));
	if (section == NULL || IS_PC98_ARCH || control->opt_silent) return;
	const std::string type = section->Get_string("type");
	if (type != "es1370") return;
	if (!has_pcibus_enable()) {
		LOG_MSG("AudioPCI: needs the PCI bus ([dosbox] enable pci bus=true)");
		return;
	}
	const uint16_t iobase = (uint16_t)(section->Get_hex("iobase") & 0xFFC0u);
	const unsigned int irq = (unsigned int)section->Get_int("irq");

	PCI_AudioPCI_Device *pci = new PCI_AudioPCI_Device(iobase,irq);
	if (RegisterPCIDevice(pci,-1,-1) < 0) {
		delete pci;
		return;
	}
	audiopci_pci = pci;
	audiopci = new AudioPCI(iobase,irq);
	LOG_MSG("AudioPCI: Ensoniq ES1370 at I/O %04Xh IRQ %u",iobase,irq);
}

/* hardware reset: the chip goes back to its power-on register values */
static void AudioPCI_OnReset(Section *sec) {
	(void)sec;
	if (audiopci != NULL) audiopci->reset();
}

static void AudioPCI_ShutDown(Section *sec) {
	(void)sec;
	AudioPCI_Destroy();
}

void AUDIOPCI_Init() {
	AddExitFunction(AddExitFunctionFuncPair(AudioPCI_ShutDown),true);
	AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(AudioPCI_OnPowerOn));
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(AudioPCI_OnReset));
}

/* save states: an optional component, so states saved without it still load. It keeps the PCI command
 * register and BAR0, the chip registers and the channel positions; the IRQ line level is in the PIC's
 * state. A state saved with the card loads only into a machine that has the card, and the other way
 * round the card keeps its state. */
namespace {
class SerializeAudioPCI : public SerializeGlobalPOD {
public:
	SerializeAudioPCI() : SerializeGlobalPOD("AudioPCI") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	struct Channel {
		uint8_t		running;
		uint32_t	byte_pos;
		uint16_t	curr_samp_ct;
		int16_t		last[2];
	};

	void getBytes(std::ostream& stream) override {
		SerializeGlobalPOD::getBytes(stream);
		const uint8_t v = version;
		WRITE_POD(&v,v);
		const uint8_t present = (audiopci != NULL && audiopci_pci != NULL) ? 1 : 0;
		WRITE_POD(&present,present);
		if (!present) return;
		AudioPCI &a = *audiopci;
		const uint16_t command = host_readw(audiopci_pci->config+0x04);
		const uint32_t bar0 = host_readd(audiopci_pci->config+0x10);
		const uint8_t line = audiopci_pci->config[0x3C];
		WRITE_POD(&command,command);
		WRITE_POD(&bar0,bar0);
		WRITE_POD(&line,line);
		WRITE_POD(&a.ctrl,a.ctrl);
		WRITE_POD(&a.status,a.status);
		WRITE_POD(&a.uart_ctrl,a.uart_ctrl);
		WRITE_POD(&a.uart_test,a.uart_test);
		WRITE_POD(&a.mem_page,a.mem_page);
		WRITE_POD(&a.codec_reg,a.codec_reg);
		WRITE_POD(&a.codec_last,a.codec_last);
		WRITE_POD(&a.legacy,a.legacy);
		WRITE_POD(&a.legacy_event,a.legacy_event);
		const uint8_t lint = a.legacy_int ? 1 : 0;
		WRITE_POD(&lint,lint);
		WRITE_POD(&a.sctrl,a.sctrl);
		WRITE_POD(&a.samp_ct,a.samp_ct);
		WRITE_POD(&a.mem,a.mem);
		const uint8_t raised = a.irq_raised ? 1 : 0;
		WRITE_POD(&raised,raised);
		for (unsigned int c=0;c < 3;c++) {
			Channel h;
			h.running = a.ch[c].running ? 1 : 0;
			h.byte_pos = a.ch[c].byte_pos;
			h.curr_samp_ct = a.ch[c].curr_samp_ct;
			h.last[0] = a.ch[c].last[0];
			h.last[1] = a.ch[c].last[1];
			WRITE_POD(&h.running,h.running);
			WRITE_POD(&h.byte_pos,h.byte_pos);
			WRITE_POD(&h.curr_samp_ct,h.curr_samp_ct);
			WRITE_POD(&h.last,h.last);
		}
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t v = 0, present = 0;
		READ_POD(&v,v);
		if (v != version) {
			LOG_MSG("AudioPCI: save state version %u not supported, card state not loaded",(unsigned int)v);
			return;
		}
		READ_POD(&present,present);
		if (!present) return;
		if (audiopci == NULL || audiopci_pci == NULL) {
			LOG_MSG("AudioPCI: the save state has the card but this machine does not, card state not loaded");
			return;
		}
		AudioPCI &a = *audiopci;
		uint16_t command = 0;
		uint32_t bar0 = 0;
		uint8_t line = 0, lint = 0, raised = 0;
		READ_POD(&command,command);
		READ_POD(&bar0,bar0);
		READ_POD(&line,line);
		READ_POD(&a.ctrl,a.ctrl);
		READ_POD(&a.status,a.status);
		READ_POD(&a.uart_ctrl,a.uart_ctrl);
		READ_POD(&a.uart_test,a.uart_test);
		READ_POD(&a.mem_page,a.mem_page);
		READ_POD(&a.codec_reg,a.codec_reg);
		READ_POD(&a.codec_last,a.codec_last);
		READ_POD(&a.legacy,a.legacy);
		READ_POD(&a.legacy_event,a.legacy_event);
		READ_POD(&lint,lint);
		READ_POD(&a.sctrl,a.sctrl);
		READ_POD(&a.samp_ct,a.samp_ct);
		READ_POD(&a.mem,a.mem);
		READ_POD(&raised,raised);
		for (unsigned int c=0;c < 3;c++) {
			Channel h;
			READ_POD(&h.running,h.running);
			READ_POD(&h.byte_pos,h.byte_pos);
			READ_POD(&h.curr_samp_ct,h.curr_samp_ct);
			READ_POD(&h.last,h.last);
			a.ch[c].running = h.running != 0;
			a.ch[c].byte_pos = h.byte_pos;
			a.ch[c].curr_samp_ct = h.curr_samp_ct;
			a.ch[c].last[0] = h.last[0];
			a.ch[c].last[1] = h.last[1];
		}
		a.legacy_int = lint != 0;
		a.irq_raised = raised != 0; /* the PIC state has the line level */

		host_writew(audiopci_pci->config+0x04,command);
		host_writed(audiopci_pci->config+0x10,bar0);
		audiopci_pci->config[0x3C] = line;
		a.base = (uint16_t)(bar0 & 0xFFC0u);
		a.io_enabled = (command & 0x01u) != 0;
		a.bm_enabled = (command & 0x04u) != 0;
		a.install_io();
		a.update_rates();
		/* the snoop hook only: FIRQ, if set, was taken before the state was saved */
		io_snoop_handler = ((a.legacy & 0x00FF0000u) != 0) ? AudioPCI_Snoop : NULL;
	}
} dummy_audiopci;
}
