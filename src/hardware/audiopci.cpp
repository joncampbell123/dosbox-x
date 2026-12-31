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
 *   10h codec write: AK4531 register (bits 15-8) and value (bits 7-0). DAC1 is its "FM" DAC and DAC2 its
 *       "voice" DAC, see ak4531_out().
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
 * 16 bit samples signed; mono plays on both sides. The ADC records at the DAC2 rate (the codec clocks the
 * ADC from the DAC2 clock) into its buffer: "recording source" of the configuration is what the microphone
 * and the line input of the AK4531 hear, and it can record both DACs. The other inputs are silent. Each
 * channel counts the sample frames down from the sample count; past zero it sets its interrupt (if enabled) and
 * reloads, or stops in stop mode.
 *
 * ES1371 (AudioPCI 97) and ES1373, from the ES1371 (Rev 1.0) and ES1373 specifications: PCI 1274h:1371h,
 * revision 02h (ES1371) or 04h (ES1373), subsystem 1274h/1371h (on the ES1373 writable while config 40h
 * holds EAh), a PCI power management capability at DCh. The UART, memory page, legacy, serial interface,
 * sample count and frame registers are as on the ES1370, with these differences:
 *   00h control: bits 31-26 read 1 (ES1373: BYPASS_P1/P2/R, TEST_BIT, RECEN_B, SPDIFEN_B), JOY_ASEL,
 *       GPIO_IN/OUT, MSFMTSEL, SYNC_RES, ADC_STOP (bit 13), PWR_INTRM, M_CB, CCB_INTRM, PDLEV, BREQ,
 *       DAC1_EN, DAC2_EN, ADC_EN, UART_EN, JYSTK_EN, XTALCKDIS, PCICLKDIS. Power on FC0F0000h.
 *   04h status: bits 30-9 read 1 (ES1373: 30-24, 19, 11-9; 23-16 GPIO interrupt enables and the S/PDIF
 *       and test bits, kept).
 *   10h sample rate converter: RAM address (31-25), write enable (24), busy (23, never set here),
 *       SRC_DISABLE, DIS_P1, DIS_P2, DIS_REC (22-19), the converter's state (18-16, "undefined" in the
 *       specification, but Linux's driver waits for states 0 and 1), data (15-0). The 128 word RAM holds each channel's
 *       rate (VF) and the playback volumes; the DACs play at VF * 3000 / 32768 Hz (up to 48 kHz), the ADC
 *       records at 48000 * N * 32768 / VF Hz. The converter's output, and so DAC1 and DAC2 in the mixer,
 *       is 48 kHz; here it interpolates linearly where the chip has an FIR filter.
 *   14h AC'97 codec: write PIRD (23, 1 = read), address (22-16), data (15-0); read RDY (31), WIP (30, never
 *       set), PORD, address, data. The codec is an AK4540 (vendor ID 414Bh 4D00h); its master and PCM
 *       out volumes and mutes apply to the output, record select (the microphone and the line input have
 *       the "recording source", stereo and mono mix the DACs, all others are silent) and record gain to
 *       the ADC. The other registers are kept.
 *   1Ch (ES1373) S/PDIF channel status, kept. The S/PDIF output itself is not emulated.
 *   Legacy events assert SERR# (the NMI) when the PCI command register enables SERR#: these chips have
 *       no SERR_DISABLE bit. */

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
#include "mic_input.h"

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

enum AudioPCI_Model {
	APCI_ES1370 = 0,	/* AudioPCI: AK4531 codec, DAC rates from the control register */
	APCI_ES1371,		/* AudioPCI 97: AC'97 codec, sample rate converter, output at 48 kHz */
	APCI_ES1373		/* AudioPCI 97 with S/PDIF out, SRC bypass, settable subsystem ID */
};

/* ES1371/ES1373 sample rate converter RAM (register 10h): per channel registers at 70h (DAC1), 74h
 * (DAC2), 78h (ADC): +0 N and TRUNC_START, +1 VF.I (bits 15-10) and AC.I, +2 AC.F, +3 VF.F; volumes at
 * 6Ch/6Dh (ADC), 7Ch/7Dh (DAC1 left/right), 7Eh/7Fh (DAC2 left/right) with 1000h for unity gain */
enum {
	APCI_SRC_DAC1 = 0x70, APCI_SRC_DAC2 = 0x74, APCI_SRC_ADC = 0x78,
	APCI_SRC_VOL_DAC1 = 0x7C, APCI_SRC_VOL_DAC2 = 0x7E,
	APCI_SRC_STEP_ONE = 16u << 15u	/* VF for 48 kHz: one input sample per output sample */
};

class AudioPCI;
static AudioPCI *audiopci = NULL;

/* The channels transfer through caches of 64 bytes. The Windows 2000/XP driver of the ES1370 turns the bus master
 * off for about 10 microseconds whenever it reads the position, the cache keeps the sound going. Playback, which only
 * reads guest memory, may go on for 1024 bytes (6 ms at 44100 Hz stereo): the emulator's own work, a screen update for
 * example, can fall into that instant and make it milliseconds long, mostly with core=kvm */
#define APCI_CACHE_SIZE		64u
#define APCI_CACHE_SIZE_PLAY	1024u

/* one of DAC1, DAC2, ADC */
struct AudioPCI_Channel {
	unsigned int	index = 0;		/* 0 DAC1, 1 DAC2, 2 ADC */
	bool		running = false;	/* enabled and not stopped (stop mode at the end of the count) */
	uint32_t	byte_pos = 0;		/* position in the buffer */
	uint16_t	curr_samp_ct = 0;	/* sample frames left until the interrupt */
	int16_t		last[2] = { 0, 0 };	/* last sample frame played, for pause and stop */
	uint32_t	cached = 0;		/* bytes the channel can go on without the bus */
	MixerChannel	*chan = NULL;
	uint32_t	rate = 0;
	/* ES1371/ES1373: the sample rate converter's position between the last two input samples
	 * (in 1/APCI_SRC_STEP_ONE) and those two samples */
	uint32_t	acc = 0;
	int16_t		prev[2] = { 0, 0 };
};

/* What a DAC plays, for the ADC, which can record it. Frames are counted from the start (wr); rd is the place of the
 * ADC, which follows behind the newest frame. Not in save states: a few milliseconds of sound. */
#define APCI_TAP_FRAMES 16384u
struct AudioPCI_Tap {
	int16_t		buf[APCI_TAP_FRAMES][2];
	int64_t		wr = APCI_TAP_FRAMES;
	double		rd = 0.0;
	AudioPCI_Tap() { memset(buf,0,sizeof(buf)); }
	void put(int32_t l,int32_t r) {
		int16_t *p = buf[(size_t)(wr++ & (int64_t)(APCI_TAP_FRAMES - 1u))];
		p[0] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
		p[1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
	}
	void begin(double frames,double rate);
	void get(double step,double out[2]);
};

class AudioPCI {
public:
	AudioPCI_Model	model = APCI_ES1370;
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
	/* ES1371/ES1373 */
	uint16_t	src_ram[128] = {};	/* sample rate converter RAM */
	uint32_t	src_reg = 0;		/* 10h: bits 31-16 as written (SRC_RAM_BUSY 0), RAM data 15-0 */
	uint8_t		src_state = 0;		/* 10h: what bits 18-16 read, see readb() */
	uint16_t	ac97[64] = {};		/* AC'97 codec registers 00h-7Eh */
	uint32_t	codec_rd = 0;		/* 14h read: RDY, PORD, POADD, PODAT */
	uint32_t	cstat = 0;		/* ES1373 1Ch S/PDIF channel status */
	bool		serr_enable = false;	/* PCI command register bit 8 (ES1371/ES1373 legacy NMI) */

	AudioPCI_Channel ch[3];
	MixerObject	mixobj[2];

	RecordingInput	rec_in;
	AudioPCI_Tap	tap[2];		/* DAC1 and DAC2 */

	uint16_t	base = 0;
	unsigned int	irq = 11;
	bool		io_enabled = true;
	bool		bm_enabled = true;
	bool		irq_raised = false;

	IO_ReadHandleObject	rh;
	IO_WriteHandleObject	wh;

	AudioPCI(AudioPCI_Model model_,uint16_t iobase,unsigned int irq_);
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
	void sync(void);
	bool bus_ready(unsigned int c) const { return bm_enabled || ch[c].cached != 0; }
	void bus_transfer(unsigned int c,uint32_t bytes) {
		if (!bm_enabled) ch[c].cached -= (ch[c].cached < bytes) ? ch[c].cached : bytes;
	}
	void update_irq(void);
	void count_frame(unsigned int c);
	void render(unsigned int c,Bitu len);
	void record(Bitu len);
	void uart_update(void);
	void legacy_update(void);
	void legacy_capture(Bitu port,bool write);
	bool legacy_nmi_enabled(void) const;

	bool ac97_model(void) const { return model != APCI_ES1370; }
	bool adc_stopped(void) const;
	uint32_t src_step(unsigned int c) const;
	uint32_t src_rate(unsigned int c) const;
	int32_t out_gain(unsigned int c,unsigned int side) const;
	void ak4531_reset(void);
	void ak4531_write(uint8_t reg,uint8_t v);
	bool ak4531_running(void) const { return (codec_reg[0x16] & 3u) == 3u; } /* not reset, not powered down */
	double ak4531_gain(unsigned int reg) const;
	double ak4531_out(unsigned int c,unsigned int side) const;
	double tap_gain(unsigned int c,unsigned int side,unsigned int from) const;
	void ak4531_input(int16_t *buf,unsigned int frames) const;
	void ac97_reset(void);
	void ac97_write(unsigned int reg,uint16_t v);
	void fetch_frame(unsigned int c,int16_t out[2]);
	void render_src(unsigned int c,Bitu len);
	void record_input(int16_t *buf,unsigned int frames,double rate);
	void record_frames(Bitu frames,double rate);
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
	ch[c].acc = 0;
	ch[c].prev[0] = ch[c].prev[1] = 0;
	ch[c].curr_samp_ct = samp_ct[c];
	load_position(c);
}

/* play what is due up to now, before a write changes what the channels do: drivers pause the card or turn off the
 * bus master for an instant to read its position, which must not count for a whole millisecond of the mixer */
void AudioPCI::sync(void) {
	if (ch[0].chan != NULL) ch[0].chan->FillUp(); /* renders all channels */
}

void AudioPCI::update_rates(void) {
	if (ac97_model()) {
		/* the sample rate converter puts out 48 kHz on both playback channels */
		for (unsigned int c=0;c < 2;c++) {
			if (ch[c].chan != NULL && ch[c].rate != 48000u) {
				ch[c].chan->FillUp();
				ch[c].chan->SetFreq(48000);
				ch[c].rate = 48000;
			}
		}
		ch[2].rate = 48000;
		return;
	}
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
	if (pending && !irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AUDIOPCI,true);
	else if (!pending && irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AUDIOPCI,false);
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

/* read the next sample frame of playback channel c from its buffer and count it */
void AudioPCI::fetch_frame(unsigned int c,int16_t out[2]) {
	AudioPCI_Channel &h = ch[c];
	const unsigned int fmt = (sctrl >> (c * 2u)) & 3u;	/* bit 1: 16 bit, bit 0: stereo */
	const unsigned int bps = ((fmt & 2u) ? 2u : 1u) * ((fmt & 1u) ? 2u : 1u);
	const uint32_t size = frame_bytes(c);
	const PhysPt a = (PhysPt)(frame_addr(c) + h.byte_pos);
	if (fmt & 2u) {
		out[0] = (int16_t)phys_readw(a);
		out[1] = (fmt & 1u) ? (int16_t)phys_readw(a + 2u) : out[0];
	}
	else {
		out[0] = (int16_t)(((int)phys_readb(a) - 128) << 8);
		out[1] = (fmt & 1u) ? (int16_t)(((int)phys_readb(a + 1u) - 128) << 8) : out[0];
	}
	bus_transfer(c,bps);
	h.byte_pos += bps;
	if (h.byte_pos >= size) h.byte_pos = 0;
	count_frame(c);
}

void AudioPCI::render(unsigned int c,Bitu len) {
	if (ac97_model()) {
		render_src(c,len);
		return;
	}
	AudioPCI_Channel &h = ch[c];
	static const uint32_t en[2] = { APCI_CTRL_DAC1_EN, APCI_CTRL_DAC2_EN };
	static const uint32_t pause[2] = { APCI_SCTRL_P1_PAUSE, APCI_SCTRL_P2_PAUSE };
	int16_t *out = (int16_t*)MixTemp;
	const bool taped = (ctrl & APCI_CTRL_ADC_EN) != 0;
	if (len > MIXER_BUFSIZE / 4u) len = MIXER_BUFSIZE / 4u;

	const bool enabled = (ctrl & en[c]) != 0;
	const int32_t g[2] = { (int32_t)(ak4531_out(c,0) * 4096.0 + 0.5), (int32_t)(ak4531_out(c,1) * 4096.0 + 0.5) };
	for (Bitu i=0;i < len;i++) {
		if (enabled && h.running && bus_ready(c) && !(sctrl & pause[c])) {
			fetch_frame(c,h.last);
		}
		else if (!enabled && !(c == 1 && (sctrl & APCI_SCTRL_P2_DAC_SEN) && !h.running)) {
			/* a disabled channel plays zeros (DAC2 the last sample with P2_DAC_SEN, once stopped) */
			h.last[0] = h.last[1] = 0;
		}
		if (taped) tap[c].put(h.last[0],h.last[1]);
		for (unsigned int k=0;k < 2;k++) {
			const int32_t v = ((int32_t)h.last[k] * g[k]) / 4096; /* up to +12 dB, fits in 32 bits */
			out[i*2u+k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		}
	}
	store_count(c);
	h.chan->AddSamples_s16(len,out);
}

/* ES1371/ES1373: VF of channel c (0 DAC1, 1 DAC2, 2 ADC), the input samples per 48 kHz output sample in
 * 1/APCI_SRC_STEP_ONE, from VF.I (bits 15-10 of word +1) and VF.F (bits 14-0 of word +3). For the ADC the
 * converter runs the other way: VF is 48 kHz over the record rate times N, in 1/32768. The ES1373 bypass bits
 * (control bits 31-29) feed the codec directly at 48 kHz. */
uint32_t AudioPCI::src_step(unsigned int c) const {
	static const unsigned int base[3] = { APCI_SRC_DAC1, APCI_SRC_DAC2, APCI_SRC_ADC };
	if (model == APCI_ES1373 && (ctrl & (1u << (31u - c)))) return APCI_SRC_STEP_ONE;
	const uint32_t vf = ((uint32_t)(src_ram[base[c] + 1u] >> 10u) << 15u) | (src_ram[base[c] + 3u] & 0x7FFFu);
	if (c < 2) return vf > (uint32_t)APCI_SRC_STEP_ONE ? (uint32_t)APCI_SRC_STEP_ONE : vf; /* up to 48 kHz */
	unsigned int n = (src_ram[base[c]] >> 4u) & 0x1Fu;
	if (n == 0) n = 1;
	if (vf == 0) return 0;
	const uint64_t step = ((uint64_t)APCI_SRC_STEP_ONE * 32768u * n) / vf; /* VF in 1/32768 here */
	return step > (uint64_t)APCI_SRC_STEP_ONE ? (uint32_t)APCI_SRC_STEP_ONE : (uint32_t)step;
}

/* the sample rate of channel c in Hz */
uint32_t AudioPCI::src_rate(unsigned int c) const {
	return (uint32_t)(((uint64_t)src_step(c) * 48000u + APCI_SRC_STEP_ONE / 2u) / APCI_SRC_STEP_ONE);
}

/* gain of playback channel c, side 0 left 1 right, in 1/4096: the SRC volume word (1000h unity) and
 * the AC'97 PCM out (18h: +12 to -34.5 dB in 1.5 dB steps, 08h is 0 dB) and master (02h: 0 to -46.5 dB)
 * volumes with their mutes */
int32_t AudioPCI::out_gain(unsigned int c,unsigned int side) const {
	const uint16_t pcm = ac97[0x18 / 2], master = ac97[0x02 / 2];
	if ((pcm & 0x8000u) || (master & 0x8000u)) return 0;
	const unsigned int sh = side ? 0u : 8u;
	const double db = (8.0 - (double)((pcm >> sh) & 0x1Fu)) * 1.5 - (double)((master >> sh) & 0x1Fu) * 1.5;
	const double src = (double)(int16_t)src_ram[(c ? APCI_SRC_VOL_DAC2 : APCI_SRC_VOL_DAC1) + side] / 4096.0;
	return (int32_t)(4096.0 * src * pow(10.0,db / 20.0));
}

/* ES1371/ES1373: the sample rate converter takes input samples at the channel's rate and puts out
 * 48 kHz, interpolating between the last two input samples (the chip uses an FIR filter) */
void AudioPCI::render_src(unsigned int c,Bitu len) {
	AudioPCI_Channel &h = ch[c];
	static const uint32_t en[2] = { APCI_CTRL_DAC1_EN, APCI_CTRL_DAC2_EN };
	static const uint32_t pause[2] = { APCI_SCTRL_P1_PAUSE, APCI_SCTRL_P2_PAUSE };
	int16_t *out = (int16_t*)MixTemp;
	const bool taped = (ctrl & APCI_CTRL_ADC_EN) != 0;
	if (len > MIXER_BUFSIZE / 4u) len = MIXER_BUFSIZE / 4u;

	const bool enabled = (ctrl & en[c]) != 0;
	/* SRC_DISABLE (bit 22) or DIS_P1/DIS_P2 (bits 21/20) stop the channel's accumulator */
	const bool src_run = !(src_reg & (1u << 22u)) && !(src_reg & (1u << (21u - c)));
	const uint32_t step = src_step(c);
	const int32_t gl = out_gain(c,0), gr = out_gain(c,1);
	const int32_t sl = (int16_t)src_ram[c ? APCI_SRC_VOL_DAC2 : APCI_SRC_VOL_DAC1], sr = (int16_t)src_ram[(c ? APCI_SRC_VOL_DAC2 : APCI_SRC_VOL_DAC1) + 1];
	for (Bitu i=0;i < len;i++) {
		if (enabled && h.running && bus_ready(c) && src_run && !(sctrl & pause[c])) {
			h.acc += step;
			while (h.acc >= APCI_SRC_STEP_ONE && h.running && bus_ready(c)) {
				h.acc -= APCI_SRC_STEP_ONE;
				h.prev[0] = h.last[0];
				h.prev[1] = h.last[1];
				fetch_frame(c,h.last);
			}
			if (h.acc >= APCI_SRC_STEP_ONE) h.acc = 0; /* stopped in stop mode */
		}
		else if (!enabled && !(c == 1 && (sctrl & APCI_SCTRL_P2_DAC_SEN) && !h.running)) {
			h.last[0] = h.last[1] = h.prev[0] = h.prev[1] = 0;
			h.acc = 0;
		}
		int32_t v[2];
		for (unsigned int k=0;k < 2;k++) {
			const int32_t a = h.prev[k], b = h.last[k];
			v[k] = a + (int32_t)(((int64_t)(b - a) * h.acc) / APCI_SRC_STEP_ONE);
		}
		if (taped) tap[c].put((v[0] * sl) / 4096,(v[1] * sr) / 4096);
		int32_t l = (int32_t)(((int64_t)v[0] * gl) >> 12), r = (int32_t)(((int64_t)v[1] * gr) >> 12);
		if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
		if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
		out[i*2u+0u] = (int16_t)l;
		out[i*2u+1u] = (int16_t)r;
	}
	store_count(c);
	h.chan->AddSamples_s16(len,out);
}

bool AudioPCI::adc_stopped(void) const {
	return (ctrl & (ac97_model() ? (1u << 13u) : APCI_CTRL_ADC_STOP)) != 0;
}

/* the ADC is about to take the time of frames frames of the DAC, which plays rate frames per second: they are the newest
 * ones, or a little older, as the DACs are not rendered in step with the ADC */
void AudioPCI_Tap::begin(double frames,double rate) {
	const double behind = (double)wr - rd, spare = rate / 500.0 + 2.0;
	if (behind < frames + 1.0 || behind > frames + 8.0 * spare + 256.0) rd = (double)wr - frames - spare;
	if (rd < 0.0 || rd < (double)wr - (double)APCI_TAP_FRAMES + 2.0) rd = (double)wr;
}

/* the average of the next step frames (at least one, between two frames) */
void AudioPCI_Tap::get(double step,double out[2]) {
	const int64_t i = (int64_t)rd;
	const double f = rd - (double)i;
	const int16_t *a = buf[(size_t)(i & (int64_t)(APCI_TAP_FRAMES - 1u))], *b = buf[(size_t)((i + 1) & (int64_t)(APCI_TAP_FRAMES - 1u))];
	if (step <= 1.0) {
		for (unsigned int s=0;s < 2;s++) out[s] = (double)a[s] + ((double)b[s] - (double)a[s]) * f;
	}
	else {
		double left = step, at = rd;
		out[0] = out[1] = 0.0;
		while (left > 1e-9) {
			const int64_t n = (int64_t)at;
			double w = (double)(n + 1) - at;
			if (w > left) w = left;
			const int16_t *p = buf[(size_t)(n & (int64_t)(APCI_TAP_FRAMES - 1u))];
			out[0] += (double)p[0] * w;
			out[1] += (double)p[1] * w;
			at = (w < left) ? (double)(n + 1) : at + w;
			left -= w;
		}
		out[0] /= step;
		out[1] /= step;
	}
	rd += step;
}

/* from side from of DAC c to side side of the ADC */
double AudioPCI::tap_gain(unsigned int c,unsigned int side,unsigned int from) const {
	if (!ac97_model()) {
		if (!ak4531_running() || (codec_reg[0x18] & 1u)) return 0.0;
		if (c == 0) return (codec_reg[0x12u + side] & (0x40u >> from)) ? ak4531_gain(0x04u + from) : 0.0;
		return (side == from && (codec_reg[0x14u + side] & 0x04u)) ? ak4531_gain(0x02u + from) : 0.0;
	}
	/* record select 5 stereo mix, 6 mono mix: PCM out (18h) without the master volume */
	const uint16_t pcm = ac97[0x18 / 2], gain = ac97[0x1C / 2];
	const unsigned int sel = (ac97[0x1A / 2] >> (side ? 0u : 8u)) & 7u;
	if ((pcm & 0x8000u) || (gain & 0x8000u) || (sel != 5 && sel != 6) || (sel == 5 && side != from)) return 0.0;
	const double db = (8.0 - (double)((pcm >> (from ? 0u : 8u)) & 0x1Fu)) * 1.5 + (double)((gain >> (side ? 0u : 8u)) & 0xFu) * 1.5;
	return pow(10.0,db / 20.0) * (sel == 6 ? 0.5 : 1.0);
}

/* what the ADC hears: frames stereo sample frames at rate Hz */
void AudioPCI::record_input(int16_t *buf,unsigned int frames,double rate) {
	REC_GenerateInput(rec_in,buf,frames,rate);
	if (!ac97_model()) ak4531_input(buf,frames);
	else {
		/* record select 1Ah (0 microphone, 4 line in) and record gain 1Ch (mute, 0 to 22.5 dB), left in the high byte.
		 * The recording source is taken as 30 dB lower at the microphone input, as in ak4531_input(). The 20 dB boost
		 * (0Eh bit 6) and 15 dB of record gain, the defaults of the Windows 2000 driver, make it 5 dB louder. */
		for (unsigned int s=0;s < 2;s++) {
			const unsigned int sh = s ? 0u : 8u;
			const unsigned int sel = (ac97[0x1A/2] >> sh) & 7u;
			const unsigned int db = (ac97[0x1C/2] >> sh) & 0xFu;
			const bool on = !(ac97[0x1C/2] & 0x8000u) && (sel == 0 || sel == 4);
			if (on && db == 0 && sel == 4) continue;
			const double level = (sel == 4) ? 0.0 : (ac97[0x0E/2] & 0x40u) ? -10.0 : -30.0;
			const double g = on ? pow(10.0,(level + 1.5 * (double)db) / 20.0) : 0.0;
			for (unsigned int i=0;i < frames;i++) {
				const double v = (double)buf[i*2u+s] * g;
				buf[i*2u+s] = (int16_t)(v > 32767.0 ? 32767.0 : v < -32768.0 ? -32768.0 : v);
			}
		}
	}
	/* and the DACs */
	double g[2][2][2];
	bool any = false;
	for (unsigned int c=0;c < 2;c++) for (unsigned int side=0;side < 2;side++) for (unsigned int from=0;from < 2;from++) {
		g[c][side][from] = tap_gain(c,side,from);
		if (g[c][side][from] != 0.0) any = true;
	}
	for (unsigned int i=0;i < frames;i++) {
		double v[2] = { (double)buf[i*2u], (double)buf[i*2u+1u] };
		for (unsigned int c=0;c < 2;c++) {
			double t[2];
			tap[c].get((double)ch[c].rate / rate,t);
			for (unsigned int side=0;side < 2;side++) v[side] += t[0] * g[c][side][0] + t[1] * g[c][side][1];
		}
		if (any) for (unsigned int side=0;side < 2;side++)
			buf[i*2u+side] = (int16_t)(v[side] > 32767.0 ? 32767.0 : v[side] < -32768.0 ? -32768.0 : floor(v[side] + 0.5));
	}
}

/* the ADC records frames sample frames at rate Hz */
void AudioPCI::record_frames(Bitu frames,double rate) {
	AudioPCI_Channel &h = ch[2];
	if (!(ctrl & APCI_CTRL_ADC_EN) || adc_stopped() || !h.running || !bus_ready(2)) return;

	const unsigned int fmt = (sctrl >> 4u) & 3u;
	const unsigned int bps = ((fmt & 2u) ? 2u : 1u) * ((fmt & 1u) ? 2u : 1u);
	const unsigned int chans = (fmt & 1u) ? 2u : 1u;
	int16_t buf[256 * 2];
	for (unsigned int c=0;c < 2;c++) tap[c].begin((double)frames * ch[c].rate / rate,(double)ch[c].rate);
	for (Bitu i=0;i < frames && h.running && bus_ready(2);i++) {
		const unsigned int n = (unsigned int)(i & 255u);
		if (n == 0) record_input(buf,(unsigned int)((frames - i) < 256u ? (frames - i) : 256u),rate);
		const PhysPt a = (PhysPt)(frame_addr(2) + h.byte_pos);
		for (unsigned int s=0;s < chans;s++) {
			const int v = (chans == 2u) ? buf[n*2u+s] : ((int)buf[n*2u] + (int)buf[n*2u+1u]) / 2;
			if (fmt & 2u) phys_writew(a + s * 2u,(uint16_t)v);
			else phys_writeb(a + s,(uint8_t)((v >> 8) ^ 0x80)); /* 8 bit samples have the msb inverted */
		}
		bus_transfer(2,bps);
		h.byte_pos += bps;
		if (h.byte_pos >= frame_bytes(2)) h.byte_pos = 0;
		count_frame(2);
	}
	store_count(2);
}

/* the ADC, clocked with DAC2: len output samples of DAC2 (ES1370: the ADC runs at the DAC2 rate;
 * ES1371/ES1373: len 48 kHz samples, the ADC at the rate of the converter's record channel) */
void AudioPCI::record(Bitu len) {
	AudioPCI_Channel &h = ch[2];
	if (!ac97_model()) {
		record_frames(len,(double)h.rate);
		return;
	}
	if (!(ctrl & APCI_CTRL_ADC_EN) || adc_stopped() || !h.running || !bus_ready(2)) return;
	if ((src_reg & (1u << 22u)) || (src_reg & (1u << 19u))) return; /* SRC_DISABLE, DIS_REC */
	const uint64_t total = (uint64_t)h.acc + (uint64_t)src_step(2) * len;
	h.acc = (uint32_t)(total % APCI_SRC_STEP_ONE);
	record_frames((Bitu)(total / APCI_SRC_STEP_ONE),48000.0 * (double)src_step(2) / (double)APCI_SRC_STEP_ONE);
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
	if (ac97_model()) {
		uint32_t v;
		switch (off & ~3u) {
			case 0x00: v = ctrl; break;	/* GPIO_IN (23-20) reads 0 */
			case 0x04:
				/* ES1371: bits 30-9 read 1; ES1373: 30-24, 19 and 11-9 read 1, 23-20 and 18-16 are
				 * kept as written */
				if (model == APCI_ES1373) v = 0x7F080E00u | (status & 0x00F70000u) | (status & 0x800001FFu);
				else v = 0x7FFFFE00u | (status & 0x800001FFu);
				break;
			case 0x10:
				/* drivers wait for state 0 and then 1 before they access the codec; go on with each read */
				if (off == 0x12) src_state = (src_state + 1u) & 7u;
				v = (src_reg & 0xFFF8FFFFu) | ((uint32_t)src_state << 16u);
				break;
			case 0x14: v = codec_rd; break;
			case 0x1C: v = (model == APCI_ES1373) ? cstat : 0u; break;
			case 0x20: v = 0xFF800000u | sctrl; break;
			default: v = 0; break;
		}
		switch (off & ~3u) {
			case 0x00: case 0x04: case 0x10: case 0x14: case 0x1C: case 0x20:
				return (uint8_t)(v >> ((off & 3u) * 8u));
			default:
				break;
		}
	}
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
	if (ac97_model()) {
		const unsigned int sh = (off & 3u) * 8u;
		switch (off & ~3u) {
			case 0x00: {
				/* ES1371: bits 31-26 read 1, GPIO_IN read only; ES1373: 31-26 are BYPASS_P1/P2/R,
				 * TEST_BIT, RECEN_B and SPDIFEN_B */
				const uint32_t mask = ((model == APCI_ES1373) ? 0xFF0FFFFFu : 0x030FFFFFu) & (0xFFu << sh);
				ctrl = (ctrl & ~mask) | (((uint32_t)v << sh) & mask);
				return;
			}
			case 0x04:
				/* ES1373: GPIO interrupt enables, ENABLE_SPDIF, TEST_SPDIF, TEST_MODE */
				if (model == APCI_ES1373 && off == 0x06) status = (status & ~0x00F70000u) | (((uint32_t)v << 16u) & 0x00F70000u);
				return;
			case 0x10:
				src_reg = (src_reg & ~(0xFFu << sh)) | ((uint32_t)v << sh);
				return;
			case 0x14:
				codec_rd = (codec_rd & ~(0xFFu << sh)) | ((uint32_t)v << sh); /* taken in commit() */
				return;
			case 0x1C:
				if (model == APCI_ES1373) cstat = (cstat & ~(0xFFu << sh)) | ((uint32_t)v << sh);
				return;
			case 0x20:
				if (off < 0x23) {
					sctrl = (sctrl & ~(0xFFu << sh)) | ((uint32_t)v << sh);
					sctrl &= 0x007FFFFFu;
				}
				return;
			default:
				break;
		}
	}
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
	if (!ac97_model() && off <= 0x11 && end > 0x11) {
		/* the codec takes the register and value when the address byte is written */
		ak4531_write((uint8_t)(codec_last >> 8u),(uint8_t)codec_last);
	}
	if (ac97_model() && off < 0x14 && end > 0x12) {
		/* sample rate converter RAM access when the address/control half is written: SRC_RAM_WE
		 * writes the data, and either way bits 15-0 read the RAM at the address (never busy) */
		const unsigned int addr = (src_reg >> 25u) & 0x7Fu;
		if (src_reg & (1u << 24u)) src_ram[addr] = (uint16_t)src_reg;
		src_reg = (src_reg & 0xFF7F0000u) | src_ram[addr];
	}
	if (ac97_model() && off < 0x18 && end > 0x16) {
		/* AC'97 codec access: PIRD reads the register (RDY, PORD, address, data), else writes it */
		const unsigned int reg = (codec_rd >> 16u) & 0x7Fu;
		if (codec_rd & (1u << 23u)) {
			codec_rd = 0x80800000u | ((uint32_t)reg << 16u) | ac97[reg >> 1u];
		}
		else {
			ac97_write(reg,(uint16_t)codec_rd);
			codec_rd = ((uint32_t)reg << 16u) | ac97[reg >> 1u];
		}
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
	if (legacy_nmi_enabled()) CPU_Raise_NMI(); /* SERR# */
}

/* SERR# for legacy events: on the ES1370 unless SERR_DISABLE (control bit 0) is set; the ES1371/ES1373
 * have no such bit (bit 0 is PCICLKDIS) and assert SERR# as a PCI device does, when the PCI command
 * register's SERR# enable (bit 8) is set */
bool AudioPCI::legacy_nmi_enabled(void) const {
	if (ac97_model()) return serr_enable;
	return !(ctrl & 1u);
}

/* The AK4531 of the ES1370, after the AK4531A data sheet (M0003-E):
 *   00h/01h  master left/right: mute (bit 7), 0 to -62 dB in 2 dB steps (bits 4-0)
 *   02h-0Eh  voice (02h/03h), FM (04h/05h), CD, line (08h/09h), AUX, mono 1, mono 2, microphone (0Eh): mute,
 *            +12 to -50 dB in 2 dB steps, 06h is 0 dB
 *   0Fh      mono out (not used)
 *   10h/11h  switches of the output mixer: 10h FM left/right (bits 6, 5), line (4, 3), CD (2, 1), microphone (0),
 *            11h AUX (5, 4), voice (3, 2), mono 2 (1), mono 1 (0)
 *   12h-15h  switches of the input mixer, 12h/14h for the left and 13h/15h for the right side of the ADC: 12h/13h as
 *            10h, 14h/15h microphone past its volume (7), mono 1, mono 2 (6, 5), AUX (4, 3), voice (2), mono 2, mono 1
 *   16h      power down (bit 1) and reset (bit 0), both active low. The reset sets all other registers to their
 *            initial values and ignores writes to them. Powered down the registers keep their values.
 *   17h      clocks (not used)
 *   18h      bit 0: the ADC gets the AINL/AINR pins instead of the input mixer (silence here)
 *   19h      bit 0: the microphone amplifier has 30 dB instead of 0 dB
 * All volumes start at 0 dB and muted, all switches off. */
void AudioPCI::ak4531_reset(void) {
	memset(codec_reg,0,sizeof(codec_reg));
	codec_reg[0x00] = codec_reg[0x01] = codec_reg[0x0F] = 0x80;
	for (unsigned int i=0x02;i <= 0x0E;i++) codec_reg[i] = 0x86;
	codec_reg[0x16] = codec_reg[0x17] = 0x03;
}

void AudioPCI::ak4531_write(uint8_t reg,uint8_t v) {
	if (reg == 0x16) {
		if (!(v & 1u)) ak4531_reset();
	}
	else if (!(codec_reg[0x16] & 1u)) return;
	codec_reg[reg] = v;
}

/* one of the volumes 02h-0Eh as a factor */
double AudioPCI::ak4531_gain(unsigned int reg) const {
	const unsigned int v = codec_reg[reg];
	return (v & 0x80u) ? 0.0 : pow(10.0,(6.0 - (double)(v & 0x1Fu)) * 2.0 / 20.0);
}

/* from DAC c (0 DAC1, 1 DAC2) to the output, side 0 left 1 right, as a factor */
double AudioPCI::ak4531_out(unsigned int c,unsigned int side) const {
	const unsigned int master = codec_reg[side];
	const bool on = c ? (codec_reg[0x11] & (0x08u >> side)) != 0 : (codec_reg[0x10] & (0x40u >> side)) != 0;
	if (!ak4531_running() || !on || (master & 0x80u)) return 0.0;
	return ak4531_gain((c ? 0x02u : 0x04u) + side) * pow(10.0,-(double)(master & 0x1Fu) * 2.0 / 20.0);
}

/* The recording source goes through the input mixer to the ADC. It is connected to the microphone (both sides together,
 * the input is mono) and to the line input. A microphone gives much less than line level, which is what the 30 dB
 * amplifier is for, and Ensoniq's Windows driver always has it on. The recording source has line level already: it is
 * taken as 30 dB lower at the microphone input, so it has its own level with the amplifier on. If the guest has both
 * inputs on, only the microphone counts: on a card they would not be the same sound. */
void AudioPCI::ak4531_input(int16_t *buf,unsigned int frames) const {
	double m[2][2]; /* to side s of the ADC from the left and right side of the source */
	for (unsigned int s=0;s < 2;s++) {
		const unsigned int sw1 = codec_reg[0x12u + s], sw2 = codec_reg[0x14u + s];
		double mic = 0.0;
		m[s][0] = m[s][1] = 0.0;
		if (!ak4531_running() || (codec_reg[0x18] & 1u)) continue;
		if (sw1 & 0x01u) mic += ak4531_gain(0x0E);
		if (sw2 & 0x80u) mic += 1.0;
		if (!(codec_reg[0x19] & 1u)) mic *= pow(10.0,-30.0 / 20.0);
		if (mic > 0.0) m[s][0] = m[s][1] = mic / 2.0;
		else {
			if (sw1 & 0x10u) m[s][0] = ak4531_gain(0x08);
			if (sw1 & 0x08u) m[s][1] = ak4531_gain(0x09);
		}
	}
	for (unsigned int i=0;i < frames;i++) {
		const double l = buf[i*2u], r = buf[i*2u+1u];
		for (unsigned int s=0;s < 2;s++) {
			const double v = l * m[s][0] + r * m[s][1];
			buf[i*2u+s] = (int16_t)(v > 32767.0 ? 32767.0 : v < -32768.0 ? -32768.0 : v);
		}
	}
}

/* the AC'97 codec: an AC'97 1.0 codec with the registers of the AK4540 (vendor ID "AKM", 414Bh 4D00h),
 * 5 bit volumes. Power-on values: master, headphone and mono out muted at 0 dB, the inputs muted at 0 dB
 * gain, the power down register reporting all sections ready. */
void AudioPCI::ac97_reset(void) {
	memset(ac97,0,sizeof(ac97));
	ac97[0x02/2] = 0x8000; ac97[0x04/2] = 0x8000; ac97[0x06/2] = 0x8000;
	ac97[0x0C/2] = 0x8008; ac97[0x0E/2] = 0x8008;
	ac97[0x10/2] = 0x8808; ac97[0x12/2] = 0x8808; ac97[0x14/2] = 0x8808; ac97[0x16/2] = 0x8808;
	ac97[0x18/2] = 0x8808; ac97[0x1C/2] = 0x8000;
	ac97[0x26/2] = 0x000F;
	ac97[0x7C/2] = 0x414B; ac97[0x7E/2] = 0x4D00;
}

void AudioPCI::ac97_write(unsigned int reg,uint16_t v) {
	reg &= 0x7Eu;
	switch (reg) {
		case 0x00: ac97_reset(); return;		/* reset */
		case 0x02: case 0x04:				/* master, headphone: 5 bit, 6 bit writes saturate */
			if (v & 0x2000u) v = (uint16_t)((v & ~0x3F00u) | 0x1F00u);
			if (v & 0x0020u) v = (uint16_t)((v & ~0x003Fu) | 0x001Fu);
			v &= 0x9F1Fu;
			break;
		case 0x06: v &= 0x801Fu; break;			/* mono out */
		case 0x0A: v &= 0x801Eu; break;			/* PC beep */
		case 0x0C: case 0x0E: v &= 0x805Fu; break;	/* phone, mic (20 dB boost) */
		case 0x10: case 0x12: case 0x14: case 0x16: case 0x18: v &= 0x9F1Fu; break; /* inputs, PCM out */
		case 0x1A: v &= 0x0707u; break;			/* record select */
		case 0x1C: v &= 0x8F0Fu; break;			/* record gain */
		case 0x20: v &= 0xA380u; break;			/* general purpose */
		case 0x26: v = (uint16_t)((v & 0xFF00u) | 0x000Fu); break; /* power down, all ready */
		default: return;				/* read only or not there */
	}
	ac97[reg >> 1u] = v;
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
	/* control, serial interface control, the mixer of the ES1370 */
	if (off < 0x04u || (off >= 0x20u && off < 0x24u) || (!audiopci->ac97_model() && (off & 0x3Eu) == 0x10u)) audiopci->sync();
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
	ak4531_reset();
	legacy = 0;
	legacy_event = 0;
	legacy_int = false;
	legacy_update();
	sctrl = 0;
	if (ac97_model()) {
		/* ES1371/ES1373: control FC0F0000h (bits 31-26 1, GPIO out high), status VC 11b */
		ctrl = 0xFC0F0000u;
		status = 0x000000C0u;
		memset(src_ram,0,sizeof(src_ram));
		src_reg = 0;
		codec_rd = 0;
		cstat = 0xC0200004u;
		ac97_reset();
	}
	for (unsigned int c=0;c < 3;c++) {
		samp_ct[c] = 0;
		ch[c].running = false;
		ch[c].byte_pos = 0;
		ch[c].curr_samp_ct = 0;
		ch[c].last[0] = ch[c].last[1] = 0;
		ch[c].prev[0] = ch[c].prev[1] = 0;
		ch[c].acc = 0;
	}
	update_rates();
	update_irq();
}

AudioPCI::AudioPCI(AudioPCI_Model model_,uint16_t iobase,unsigned int irq_) : model(model_), base(iobase), irq(irq_) {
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
	if (irq_raised) PIC_SetIRQLine(irq,PIC_LINE_AUDIOPCI,false);
	rh.Uninstall();
	wh.Uninstall();
}

/* the PCI configuration space */
class PCI_AudioPCI_Device : public PCI_Device {
public:
	AudioPCI_Model	model;
	bool		subsys_wen = false;	/* ES1373: 40h was written with EAh */

	PCI_AudioPCI_Device(AudioPCI_Model model_,uint16_t iobase,unsigned int irq) :
		PCI_Device(0x1274,model_ == APCI_ES1370 ? 0x5000 : 0x1371), model(model_) {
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
		if (model != APCI_ES1370) {
			/* ES1371 revision 02h, ES1373 revision 04h; subsystem 1274h/1371h; capabilities list
			 * with PCI power management (1.0, D2, PME# from D0/D2/D3hot) at DCh */
			config[0x08] = (model == APCI_ES1373) ? 0x04 : 0x02;
			host_writew(config+0x06,0x0410);	/* DEVSEL timing 10b, capabilities list */
			host_writew(config+0x2C,0x1274);
			host_writew(config+0x2E,0x1371);
			config[0x34] = 0xDC;
			config[0xDC] = 0x01;			/* capability ID: power management */
			config[0xDD] = 0x00;			/* last one */
			host_writew(config+0xDE,0x6C31);	/* PMC */
			host_writew(config+0xE0,0x0000);	/* PMCSR: D0 */
			config_writemask[0xE0] = 0x03;		/* PowerState */
			config_writemask[0xE1] = 0x01;		/* PME_En (PME_Status is never set) */
			if (model == APCI_ES1373) config_writemask[0x40] = 0xFF; /* SubSysID_wen */
		}
	}
	bool config_saved_elsewhere() const override { return true; } /* component "AudioPCI" */
	void config_write(uint8_t regnum,Bitu iolen,uint32_t value) override {
		/* ES1373: the subsystem IDs can be written while 40h holds EAh (40h reads 00h) */
		if (model == APCI_ES1373) {
			const uint8_t m = subsys_wen ? 0xFF : 0x00;
			config_writemask[0x2C] = config_writemask[0x2D] = config_writemask[0x2E] = config_writemask[0x2F] = m;
		}
		PCI_Device::config_write(regnum,iolen,value);
		if (model == APCI_ES1373 && regnum <= 0x40 && regnum + iolen > 0x40) {
			subsys_wen = config[0x40] == 0xEA;
			config[0x40] = 0x00;
		}
	}
	void config_written(uint8_t regnum,Bitu iolen) override {
		(void)regnum; (void)iolen;
		if (audiopci == NULL) return;
		audiopci->serr_enable = (config[0x05] & 0x01) != 0;
		const uint16_t nb = (uint16_t)(host_readd(config+0x10) & 0xFFC0u);
		const bool io = (config[0x04] & 0x01) != 0;
		const bool bm = (config[0x04] & 0x04) != 0;
		if (bm != audiopci->bm_enabled) {
			audiopci->sync();
			audiopci->bm_enabled = bm;
			for (unsigned int c=0;c < 3;c++) audiopci->ch[c].cached = (c < 2) ? APCI_CACHE_SIZE_PLAY : APCI_CACHE_SIZE;
		}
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
	AudioPCI_Model model;
	if (type == "es1370") model = APCI_ES1370;
	else if (type == "es1371") model = APCI_ES1371;
	else if (type == "es1373") model = APCI_ES1373;
	else return;
	if (!has_pcibus_enable()) {
		LOG_MSG("AudioPCI: needs the PCI bus ([dosbox] enable pci bus=true)");
		return;
	}
	const uint16_t iobase = (uint16_t)(section->Get_hex("iobase") & 0xFFC0u);
	const unsigned int irq = (unsigned int)section->Get_int("irq");

	PCI_AudioPCI_Device *pci = new PCI_AudioPCI_Device(model,iobase,irq);
	if (RegisterPCIDevice(pci,-1,-1) < 0) {
		delete pci;
		return;
	}
	audiopci_pci = pci;
	audiopci = new AudioPCI(model,iobase,irq);
	audiopci->rec_in.source = MIC_SourceFromString(section->Get_string("recording source"));
	static const char *const names[3] = { "ES1370", "ES1371", "ES1373" };
	LOG_MSG("AudioPCI: Ensoniq %s at I/O %04Xh IRQ %u",names[model],iobase,irq);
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

/* the recording source can change at any time */
static void AudioPCI_OnPropChange(Section *sec) {
	if (audiopci != NULL) audiopci->rec_in.source = MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source"));
}

void AUDIOPCI_Init() {
	control->GetSection("audiopci")->onpropchange.push_back(&AudioPCI_OnPropChange);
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
	/* version 2 adds the model and the ES1371/ES1373 state; version 1 states (ES1370) still load */
	static const uint8_t version = 2;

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
		/* version 2 */
		const uint8_t model = (uint8_t)a.model;
		WRITE_POD(&model,model);
		WRITE_POD(&a.src_ram,a.src_ram);
		WRITE_POD(&a.src_reg,a.src_reg);
		WRITE_POD(&a.ac97,a.ac97);
		WRITE_POD(&a.codec_rd,a.codec_rd);
		WRITE_POD(&a.cstat,a.cstat);
		const uint8_t wen = audiopci_pci->subsys_wen ? 1 : 0;
		WRITE_POD(&wen,wen);
		const uint32_t subsys = host_readd(audiopci_pci->config+0x2C);
		WRITE_POD(&subsys,subsys);
		const uint16_t pmcsr = host_readw(audiopci_pci->config+0xE0);
		WRITE_POD(&pmcsr,pmcsr);
		for (unsigned int c=0;c < 3;c++) {
			WRITE_POD(&a.ch[c].acc,a.ch[c].acc);
			WRITE_POD(&a.ch[c].prev,a.ch[c].prev);
		}
	}

	void setBytes(std::istream& stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t v = 0, present = 0;
		READ_POD(&v,v);
		if (v != 1 && v != version) {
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
		if (v == 1 && a.model != APCI_ES1370) {
			LOG_MSG("AudioPCI: the save state is of an ES1370, card state not loaded");
			return;
		}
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
			a.ch[c].acc = 0;
			a.ch[c].prev[0] = a.ch[c].prev[1] = 0;
		}
		if (v >= 2) {
			/* the model comes after the version 1 fields: a state of another model has been read
			 * into the card by now, so the card is reset if they differ */
			uint8_t model = 0, wen = 0;
			uint32_t subsys = 0;
			uint16_t pmcsr = 0;
			READ_POD(&model,model);
			READ_POD(&a.src_ram,a.src_ram);
			READ_POD(&a.src_reg,a.src_reg);
			READ_POD(&a.ac97,a.ac97);
			READ_POD(&a.codec_rd,a.codec_rd);
			READ_POD(&a.cstat,a.cstat);
			READ_POD(&wen,wen);
			READ_POD(&subsys,subsys);
			READ_POD(&pmcsr,pmcsr);
			for (unsigned int c=0;c < 3;c++) {
				READ_POD(&a.ch[c].acc,a.ch[c].acc);
				READ_POD(&a.ch[c].prev,a.ch[c].prev);
			}
			if (model != (uint8_t)a.model) {
				LOG_MSG("AudioPCI: the save state is of another AudioPCI model, the card is reset");
				a.reset();
				return;
			}
			if (a.model != APCI_ES1370) {
				audiopci_pci->subsys_wen = wen != 0;
				host_writed(audiopci_pci->config+0x2C,subsys);
				host_writew(audiopci_pci->config+0xE0,pmcsr);
			}
		}
		/* states from before the mixer was emulated have 0 everywhere if the guest had not set it up */
		if (a.codec_reg[0x16] == 0 && a.codec_reg[0x02] == 0 && a.codec_reg[0x11] == 0) a.ak4531_reset();
		a.legacy_int = lint != 0;
		a.irq_raised = raised != 0; /* the PIC state has the line level */
		PIC_RestoreIRQLine(a.irq,PIC_LINE_AUDIOPCI,a.irq_raised);

		host_writew(audiopci_pci->config+0x04,command);
		host_writed(audiopci_pci->config+0x10,bar0);
		audiopci_pci->config[0x3C] = line;
		a.base = (uint16_t)(bar0 & 0xFFC0u);
		a.io_enabled = (command & 0x01u) != 0;
		a.bm_enabled = (command & 0x04u) != 0;
		a.serr_enable = (command & 0x100u) != 0;
		a.install_io();
		a.update_rates();
		/* the snoop hook only: FIRQ, if set, was taken before the state was saved */
		io_snoop_handler = ((a.legacy & 0x00FF0000u) != 0) ? AudioPCI_Snoop : NULL;
	}
} dummy_audiopci;
}
