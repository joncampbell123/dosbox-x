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

/* Creative Sound Blaster Live! (EMU10K1), a PCI sound card. There is no public data sheet; the register
 * layout here follows the Linux ALSA driver (include/sound/emu10k1.h). Plan and status: EMU10K1-TODO.md.
 *
 * PCI configuration space: vendor 1102h, device 0002h, revision 07h, class 040100h (multimedia audio),
 * subsystem 1102h/8061h (the CT4760 entry of Creative's Windows 9x INF), 32 bytes of I/O (BAR0), INTA#, a
 * PCI power management capability at DCh. It sits in slot (device) 12 of bus 0. The real chip has a second function, the game port (1102h:7002h);
 * the PCI bus emulation does not decode function numbers, so it is left out.
 *
 * I/O registers (BAR0 + offset):
 *   00h PTR: register number (bits 26-16) and channel (bits 5-0) of the indexed register DATA accesses.
 *   04h DATA: the indexed register. 00h-3Fh are per channel (64 channels), 40h-7Fh global, 100h-1FFh the
 *       DSP's general purpose registers, 200h-2FFh tank memory data, 300h-3FFh tank memory addresses,
 *       400h-7FFh the DSP microcode (two words per instruction). All are kept as written; CLIPL/CLIPH
 *       (5Ah/5Bh), the loop interrupts pending, clear the bits written as 1. The half loop registers
 *       (HLIEL/HLIEH/HLIPL/HLIPH, 66h-69h) read 0: they did not hold a bit on the card.
 *   08h IPR: interrupts pending; writing 1 clears a bit. The channel loop bit (6) and channel number
 *       (5-0, the highest channel) come from CLIP & CLIE and HLIP & HLIE; writing IPR with bit 6 set clears
 *       the loop and half loop interrupts of the channel number written (Creative's driver acknowledges
 *       them that way, the Linux driver through CLIP/HLIP). The MIDI transmit empty bit (8) is set at power on and
 *       each time the UART has sent a byte (at once), the receive bit (7) when a byte arrives; both stay
 *       set until cleared. Creative's Windows 9x driver (EMU10K1.VXD) acknowledges bit 8 and reads IPR
 *       again until it is 0, so it must not follow the UART status.
 *   0Ch INTE: interrupt enables (and the legacy capture settings, kept).
 *   10h WC: wall clock, the 48 kHz sample periods since power on (bits 25-6) and the channel being
 *       serviced (5-0, 1/64 of a sample period each), from emulated time. Drivers time short waits by it.
 *   14h HCFG: hardware configuration, kept (bit 21, the legacy interrupt, is cleared by writing 1).
 *   18h MUDATA, 19h MUSTAT/MUCMD: the MPU-401 UART. Bytes written to MUDATA go to the MIDI device. The
 *       reset command (FFh) and Enter UART mode (3Fh) answer with an ACK (FEh); outside UART mode MUDATA
 *       bytes are ignored. MUSTAT bit 7 is 0 when there is a byte to read, bit 6 is always 0 (ready).
 *   1Ah TIMER: interval timer, the interrupt period in 48 kHz sample periods (0 means 1024).
 *   1Ch AC97DATA, 1Eh AC97ADDRESS: the AC'97 codec, a SigmaTel STAC9721 by its vendor ID. Bit 7 of
 *       AC97ADDRESS reads 1 (codec ready).
 *
 * Each 48 kHz sample period the voices play into the FX buses (see voices_run), the DSP runs its program
 * on them (see dsp_run), and its AC'97 front outputs go to the mixer, scaled by the codec's master and
 * PCM out volumes, while HCFG bit 0 (audio enable) is set. */

#ifdef _MSC_VER
#define _USE_MATH_DEFINES
#include <cmath>
#endif

#include <string.h>
#include <math.h>
#include <string>
#include <algorithm>

#include "dosbox.h"
#include "mic_input.h"
#include "inout.h"
#include "pic.h"
#include "setup.h"
#include "control.h"
#include "mem.h"
#include "pci_bus.h"
#include "cpu.h"
#include "keyboard.h"
#include "logging.h"
#include "mixer.h"

void MIDI_RawOutByte(uint8_t data);
Bits RegisterPCIDevice(PCI_Device* device, Bits bus, Bits slot);

enum {
	EMU_PTR		= 0x00,
	EMU_DATA	= 0x04,
	EMU_IPR		= 0x08,
	EMU_INTE	= 0x0C,
	EMU_WC		= 0x10,
	EMU_HCFG	= 0x14,
	EMU_MUDATA	= 0x18,
	EMU_MUSTAT	= 0x19,
	EMU_TIMER	= 0x1A,
	EMU_AC97DATA	= 0x1C,
	EMU_AC97ADDR	= 0x1E
};

enum {
	IPR_INTERVALTIMER	= 0x00000200u,
	IPR_MIDITRANSBUFEMPTY	= 0x00000100u,
	IPR_MIDIRECVBUFEMPTY	= 0x00000080u,
	IPR_CHANNELLOOP		= 0x00000040u,
	IPR_CHANNELNUMBERMASK	= 0x0000003Fu,

	INTE_FORCEINT		= 0x00100000u,
	INTE_INTERVALTIMERENB	= 0x00000004u,
	INTE_MIDITXENABLE	= 0x00000002u,
	INTE_MIDIRXENABLE	= 0x00000001u,

	IPR_FXDSP		= 0x00800000u,
	INTE_FXDSPENABLE	= 0x00001000u,

	IPR_MICBUFFULL		= 0x00020000u,
	IPR_MICBUFHALFFULL	= 0x00010000u,
	IPR_ADCBUFFULL		= 0x00008000u,
	IPR_ADCBUFHALFFULL	= 0x00004000u,
	IPR_EFXBUFFULL		= 0x00002000u,
	IPR_EFXBUFHALFFULL	= 0x00001000u,
	INTE_MICBUFENABLE	= 0x00000080u,
	INTE_ADCBUFENABLE	= 0x00000040u,
	INTE_EFXBUFENABLE	= 0x00000020u,

	ADCCR_RCHANENABLE	= 0x00000010u,
	ADCCR_LCHANENABLE	= 0x00000008u,

	HCFG_LEGACYINT		= 0x00200000u,
	HCFG_LEGACYWRITE	= 0x00800000u,
	HCFG_LEGACYWORD		= 0x00400000u,
	HCFG_LEGACYMASK		= 0xFFE00000u,	/* function, address, write, word, event */

	INTE_VIRTUALSB_MASK	= 0xC0000000u,
	INTE_VIRTUALMPU_MASK	= 0x30000000u,
	INTE_MASTERDMAENABLE	= 0x08000000u,
	INTE_SLAVEDMAENABLE	= 0x04000000u,
	INTE_MASTERPICENABLE	= 0x02000000u,
	INTE_SLAVEPICENABLE	= 0x01000000u,
	INTE_VSBENABLE		= 0x00800000u,
	INTE_ADLIBENABLE	= 0x00400000u,
	INTE_MPUENABLE		= 0x00200000u,
	INTE_LEGACYMASK		= 0xFFE00000u,
	HCFG_AUDIOENABLE	= 0x00000001u
};

/* indexed registers */
enum {
	REG_CLIEL	= 0x58, REG_CLIEH = 0x59, REG_CLIPL = 0x5A, REG_CLIPH = 0x5B,
	REG_HLIEL	= 0x66, REG_HLIEH = 0x67, REG_HLIPL = 0x68, REG_HLIPH = 0x69,
	REG_TCB		= 0x41, REG_TCBS = 0x44, REG_DBG = 0x52, REG_PTB = 0x40,
	REG_SOLEL	= 0x5C, REG_SOLEH = 0x5D,
	REG_ADCCR	= 0x42, REG_FXWC = 0x43, REG_MICBA = 0x45, REG_ADCBA = 0x46, REG_FXBA = 0x47,
	REG_MICBS	= 0x49, REG_ADCBS = 0x4A, REG_FXBS = 0x4B,
	REG_MICIDX	= 0x63, REG_ADCIDX = 0x64, REG_FXIDX = 0x65
};

/* the capture buffers (ADC, microphone, FX): base, size code (1-31, 0 stops), index */
struct EMU10K1_Capture {
	uint32_t	idx = 0;		/* byte index of the next write */
	uint32_t	phase = 0;		/* sample rate conversion: accumulates the rate per 48 kHz frame */
	uint32_t	rate = 0;		/* the rate the filter is set up for */
	double		b[3] = { 1.0, 0.0, 0.0 }, a[2] = { 0.0, 0.0 };	/* anti alias lowpass, two of these */
	double		z[2][2][2] = {};	/* [channel][section][state] */
	double		prev[2] = { 0.0, 0.0 };	/* the previous filtered frame, for interpolation */
};

/* per channel registers */
enum {
	VR_CPF = 0x00, VR_PTRX = 0x01, VR_CVCF = 0x02, VR_VTFT = 0x03, VR_PSST = 0x06, VR_DSL = 0x07,
	VR_CCCA = 0x08, VR_CCR = 0x09, VR_FXRT = 0x0B, VR_ENVVOL = 0x10, VR_ATKHLDV = 0x11, VR_DCYSUSV = 0x12,
	VR_LFOVAL1 = 0x13, VR_ENVVAL = 0x14, VR_ATKHLDM = 0x15, VR_DCYSUSM = 0x16, VR_LFOVAL2 = 0x17,
	VR_IP = 0x18, VR_IFATN = 0x19, VR_PEFE = 0x1A, VR_FMMOD = 0x1B, VR_TREMFRQ = 0x1C, VR_FM2FRQ2 = 0x1D
};

enum {
	CPF_STEREO		= 0x00008000u,
	CPF_STOP		= 0x00004000u,
	CPF_FRAC		= 0x00003FFFu,
	CCCA_8BITSELECT		= 0x01000000u,
	DCYSUSV_CHANNELENABLE	= 0x00000080u,
	DCYSUS_PHASE1		= 0x00008000u,	/* release phase */
	HCFG_EXPANDED_MEM	= 0x00040000u
};

/* DSP (FX8010) */
enum {
	DSP_MACS = 0, DSP_MACS1, DSP_MACW, DSP_MACW1, DSP_MACINTS, DSP_MACINTW, DSP_ACC3, DSP_MACMV,
	DSP_ANDXOR, DSP_TSTNEG, DSP_LIMIT, DSP_LIMIT1, DSP_LOG, DSP_EXP, DSP_INTERP, DSP_SKIP
};

enum {
	DSP_CC_NORMALIZED	= 0x01u,
	DSP_CC_BORROW		= 0x02u,
	DSP_CC_MINUS		= 0x04u,
	DSP_CC_ZERO		= 0x08u,
	DSP_CC_SATURATE		= 0x10u,

	DBG_ZC			= 0x80000000u,	/* zero the tank memory counter */
	DBG_SINGLE_STEP		= 0x00008000u,	/* the DSP is stopped */

	TRAM_CLEAR		= 0x00800000u,
	TRAM_ALIGN		= 0x00400000u,
	TRAM_WRITE		= 0x00200000u,
	TRAM_READ		= 0x00100000u
};

static const unsigned int EMU_ITRAM_SIZE = 8192;	/* internal tank memory, in samples */

/* the hardware constants, operands 40h-55h */
static const uint32_t dsp_const[0x16] = {
	0x00000000u, 0x00000001u, 0x00000002u, 0x00000003u, 0x00000004u, 0x00000008u, 0x00000010u, 0x00000020u,
	0x00000100u, 0x00010000u, 0x00080000u, 0x10000000u, 0x20000000u, 0x40000000u, 0x80000000u, 0x7FFFFFFFu,
	0xFFFFFFFFu, 0xFFFFFFFEu, 0xC0000000u, 0x4F1BBCDCu, 0x5A7EF9DBu, 0x00100000u
};

struct EMU10K1_DSPInstr {
	uint8_t		op = DSP_SKIP;
	uint16_t	r = 0x40, a = 0x40, x = 0x40, y = 0x40;
};

/* an instruction as dsp_run() executes it (see dsp_prepare) */
struct EMU10K1_DSPOp {
	uint8_t		op = DSP_SKIP;
	bool		result_only = false;		/* nothing sees its accumulator and condition codes */
	uint16_t	r = 0x40, a = 0x40, x = 0x40, y = 0x40;
	const uint32_t	*pa = NULL, *px = NULL, *py = NULL;	/* the operands that are plain memory, else NULL */
	uint32_t	*pr = NULL;
};

/* the state of a voice's modulation engine (envelopes, LFOs, filter), not visible in registers */
enum { ENV_OFF = 0, ENV_DELAY, ENV_ATTACK, ENV_HOLD, ENV_DECAY, ENV_RELEASE };
struct EMU10K1_VoiceState {
	uint8_t		vph = ENV_OFF, mph = ENV_OFF;	/* volume and modulation envelope phases (ENVVOL/ENVVAL count) */
	bool		vconv = false, mconv = false;	/* released: the next tick turns the counter into a level */
	uint32_t	l1cnt = 0, l2cnt = 0;		/* LFO delays left, in ticks */
	double		l1ph = 0.0, l2ph = 0.0;		/* LFO phases, in cycles */
	unsigned int	tick = 0;			/* sample within the 32 sample control period */
	uint32_t	target = 0;			/* volume (31-16) and filter (15-0) CVCF ramps to */
	uint32_t	pitch = 0;
	bool		filter = false;			/* the lowpass filter is in (cutoff below FFh) */
	double		fb = 1.0, fa1 = 0.0, fa2 = 0.0, z1 = 0.0, z2 = 0.0;
	unsigned int	fkey = ~0u;			/* cutoff and Q the coefficients are for */
	uint32_t	pos = 0;			/* play address: CCCA is the cache fetch address, ahead by lead */
	uint32_t	lead = 0;			/* samples the play address trails CCCA by (from CCR) */
};

class EMU10K1 {
public:
	uint32_t	ptr = 0;
	uint32_t	ipr = 0;		/* the latched bits; see read_ipr() for the others */
	uint32_t	inte = 0;
	uint32_t	hcfg = 0;
	uint16_t	timer = 0;
	uint8_t		ac97_addr = 0;
	uint16_t	ac97[64] = {};

	uint32_t	chreg[64][0x40] = {};	/* per channel registers 00h-3Fh */
	EMU10K1_VoiceState vs[64];
	EMU10K1_Capture	cap_adc,cap_mic,cap_fx;

	/* what the AC'97 codec's input records ([sblive] recording source) */
	enum { REC_SILENCE = 0, REC_HISS, REC_1KHZ_TONE, REC_MICROPHONE };
	unsigned int	rec_source = REC_SILENCE;
	MicClient	mic_client;
	unsigned int	rec_tone = 0;		/* 1 kHz tone phase, in 48 kHz frames */
	uint32_t	rec_hiss = 1;
	uint32_t	glob[0x40] = {};	/* global registers 40h-7Fh */
	uint32_t	dsp[0x700] = {};	/* 100h-7FFh: GPRs, tank data and addresses, microcode */

	bool		uart_mode = false;
	uint8_t		rx_fifo[16] = {};
	unsigned int	rx_count = 0;

	pic_tickindex_t	wc_base = 0;		/* emulated time of wall clock zero, in ms */

	/* DSP */
	EMU10K1_DSPInstr code[512];
	unsigned int	code_len = 0;		/* instructions up to the last one that does something */
	EMU10K1_DSPOp	ops[512];		/* the program prepared for dsp_run() */
	unsigned int	ops_len = 0;
	bool		ops_dirty = true;	/* the microcode changed since */
	uint32_t	dsp_sink = 0;		/* takes the results written nowhere */
	uint8_t		tank_op[2][0xA0];	/* the tank registers that read or clear [0] and write [1] */
	unsigned int	tank_ops[2] = {};
	bool		tank_dirty = true;	/* the flags of the tank addresses changed since */
	uint32_t	io[0x40] = {};		/* FX buses, inputs, outputs, FX capture */
	int64_t		acc = 0;		/* the accumulator: the last result before saturation */
	uint32_t	ccr = 0;
	uint32_t	dbac = 0;		/* tank memory delay base address counter (20 bits) */
	uint32_t	noise = 0x12345678u;
	int32_t		itram[EMU_ITRAM_SIZE] = {};

	MixerObject	mixobj;
	MixerChannel	*chan = NULL;

	uint16_t	base = 0;
	unsigned int	irq = 11;
	bool		io_enabled = true;
	bool		irq_raised = false;
	bool		timer_running = false;

	IO_ReadHandleObject	rh;
	IO_WriteHandleObject	wh;

	EMU10K1(uint16_t iobase,unsigned int irq_);
	~EMU10K1();

	void install_io(void);
	void reset(void);

	uint32_t read(unsigned int off,unsigned int len);
	void write(unsigned int off,unsigned int len,uint32_t v);

	uint32_t ptr_read(unsigned int reg,unsigned int chn);
	void ptr_write(unsigned int reg,unsigned int chn,uint32_t v);

	uint32_t read_ipr(void) const;
	uint32_t wall_clock(void) const;
	void update_irq(void);
	void update_timer(void);
	void loop_schedule(void);
	void sync(void) { if (chan != NULL) chan->FillUp(); }
	void timer_tick(void);

	void ac97_reset(void);
	void ac97_write(unsigned int reg,uint16_t v);

	void uart_command(uint8_t cmd);
	void midi_int_enable(uint32_t en);
	void uart_rx_push(uint8_t b);
	uint8_t uart_rx_pop(void);

	void dsp_decode(unsigned int i);
	uint32_t dsp_rd(unsigned int o);
	void dsp_wr(unsigned int o,uint32_t v);
	void dsp_prepare(void);
	void dsp_run(void);
	void tram_prepare(void);
	void tram_step(void);
	int32_t out_gain(unsigned int side) const;
	void render(Bitu len);

	int32_t voice_sample(uint32_t addr,bool w8,bool stereo,unsigned int side);
	void voices_run(void);
	void voice_control(unsigned int v);
	void voice_filter(unsigned int v,unsigned int c);
	void capture_run(void);
	bool capture_write(EMU10K1_Capture &c,unsigned int bareg,unsigned int bsreg,uint16_t v,uint32_t ihalf,uint32_t ifull);
	void envelope_trigger(unsigned int v);
	void legacy_update(void);
	void legacy_capture(Bitu port,Bitu iolen,bool write);
};

static EMU10K1 *emu10k1 = NULL;
static void EMU10K1_Snoop(Bitu port,Bitu iolen,bool write);

/* the card runs up to the current emulated time before each access, as the real card runs on its own:
 * register reads see the current positions and writes act from the sample they are made at */
static Bitu EMU10K1_Read(Bitu port,Bitu iolen) {
	if (emu10k1 == NULL) return ~0ul;
	emu10k1->sync();
	return emu10k1->read((unsigned int)(port - emu10k1->base),(unsigned int)iolen);
}

static void EMU10K1_Write(Bitu port,Bitu val,Bitu iolen) {
	if (emu10k1 == NULL) return;
	emu10k1->sync();
	emu10k1->write((unsigned int)(port - emu10k1->base),(unsigned int)iolen,(uint32_t)val);
	emu10k1->loop_schedule();
}

/* at the sample a loop interrupt comes due (loop_schedule): run the card up to it */
static void EMU10K1_LoopEvent(Bitu val) {
	(void)val;
	if (emu10k1 == NULL) return;
	emu10k1->sync();
	emu10k1->loop_schedule();
}

static void EMU10K1_Callback(Bitu len) {
	if (emu10k1 != NULL) emu10k1->render(len);
}

static void EMU10K1_TimerEvent(Bitu val) {
	(void)val;
	if (emu10k1 != NULL) emu10k1->timer_tick();
}

static void emu_interp_init(void);

EMU10K1::EMU10K1(uint16_t iobase,unsigned int irq_) : base(iobase), irq(irq_) {
	emu_interp_init();
	reset();
	install_io();
	chan = mixobj.Install(EMU10K1_Callback,48000,"SBLIVE");
	chan->Enable(true);
}

EMU10K1::~EMU10K1() {
	if (io_snoop_handler == EMU10K1_Snoop) io_snoop_handler = NULL;
	PIC_RemoveEvents(EMU10K1_TimerEvent);
	PIC_RemoveEvents(EMU10K1_LoopEvent);
	if (irq_raised) PIC_SetIRQLine(irq,PIC_LINE_EMU10K1,false);
	rh.Uninstall();
	wh.Uninstall();
}

void EMU10K1::install_io(void) {
	rh.Uninstall();
	wh.Uninstall();
	if (!io_enabled || base == 0) return;
	rh.Install(base,EMU10K1_Read,IO_MB|IO_MW|IO_MD,0x20);
	wh.Install(base,EMU10K1_Write,IO_MB|IO_MW|IO_MD,0x20);
}

void EMU10K1::reset(void) {
	ptr = inte = hcfg = 0;
	legacy_update();
	ipr = 0;
	timer = 0;
	memset(chreg,0,sizeof(chreg));
	for (unsigned int v=0;v < 64;v++) vs[v] = EMU10K1_VoiceState();
	cap_adc = cap_mic = cap_fx = EMU10K1_Capture();
	memset(glob,0,sizeof(glob));
	memset(dsp,0,sizeof(dsp));
	for (unsigned int i=0;i < 512;i++) code[i] = EMU10K1_DSPInstr();
	code_len = 0;
	ops_dirty = tank_dirty = true;
	memset(io,0,sizeof(io));
	memset(itram,0,sizeof(itram));
	acc = 0;
	ccr = 0;
	dbac = 0;
	uart_mode = false;
	rx_count = 0;
	wc_base = PIC_FullIndex();
	ac97_reset();
	update_timer();
	update_irq();
}

/* the wall clock: 48 kHz sample periods in bits 25-6, the channel being serviced in bits 5-0 */
uint32_t EMU10K1::wall_clock(void) const {
	const double t = (double)(PIC_FullIndex() - wc_base) * 48.0 * 64.0; /* 1/64 sample periods */
	const uint64_t n = (t > 0) ? (uint64_t)t : 0u;
	return (uint32_t)(n & 0x03FFFFFFu);
}

uint32_t EMU10K1::read_ipr(void) const {
	uint32_t v = ipr & ~(IPR_CHANNELLOOP | IPR_CHANNELNUMBERMASK);
	const uint64_t loop = ((uint64_t)(glob[REG_CLIPL - 0x40] & glob[REG_CLIEL - 0x40])) |
		((uint64_t)(glob[REG_CLIPH - 0x40] & glob[REG_CLIEH - 0x40]) << 32u) |
		((uint64_t)(glob[REG_HLIPL - 0x40] & glob[REG_HLIEL - 0x40])) |
		((uint64_t)(glob[REG_HLIPH - 0x40] & glob[REG_HLIEH - 0x40]) << 32u);
	if (loop != 0) {
		unsigned int c = 63;	/* the highest channel */
		while (!(loop & ((uint64_t)1u << c))) c--;
		v |= IPR_CHANNELLOOP | c;
	}
	return v;
}

void EMU10K1::update_irq(void) {
	const uint32_t p = read_ipr();
	uint32_t mask = IPR_CHANNELLOOP;
	if (inte & INTE_FXDSPENABLE) mask |= IPR_FXDSP;
	if (inte & INTE_ADCBUFENABLE) mask |= IPR_ADCBUFFULL | IPR_ADCBUFHALFFULL;
	if (inte & INTE_MICBUFENABLE) mask |= IPR_MICBUFFULL | IPR_MICBUFHALFFULL;
	if (inte & INTE_EFXBUFENABLE) mask |= IPR_EFXBUFFULL | IPR_EFXBUFHALFFULL;
	if (inte & INTE_INTERVALTIMERENB) mask |= IPR_INTERVALTIMER;
	if (inte & INTE_MIDITXENABLE) mask |= IPR_MIDITRANSBUFEMPTY;
	if (inte & INTE_MIDIRXENABLE) mask |= IPR_MIDIRECVBUFEMPTY;
	const bool pending = (p & mask) != 0 || (inte & INTE_FORCEINT) != 0;
	if (pending && !irq_raised) PIC_SetIRQLine(irq,PIC_LINE_EMU10K1,true);
	else if (!pending && irq_raised) PIC_SetIRQLine(irq,PIC_LINE_EMU10K1,false);
	irq_raised = pending;
}

/* the interval timer runs while its interrupt is enabled */
void EMU10K1::update_timer(void) {
	const bool run = (inte & INTE_INTERVALTIMERENB) != 0;
	if (run && !timer_running) {
		const unsigned int n = (timer & 0x3FFu) ? (timer & 0x3FFu) : 1024u;
		PIC_AddEvent(EMU10K1_TimerEvent,(pic_tickindex_t)n / 48.0);
	}
	else if (!run && timer_running) {
		PIC_RemoveEvents(EMU10K1_TimerEvent);
	}
	timer_running = run;
}

/* the legacy event capture (Creative's DOS SB16 emulation): accesses to the ports INTE enables are
 * latched in HCFG (function, the address's low 5 bits, write, word) with the event bit, and assert
 * SERR# (the NMI) if the PCI command register enables it. The access itself goes on to whatever is
 * at the port (the DMA controllers and PICs are snooped, at the Sound Blaster ports there is
 * nothing); the driver's NMI handler emulates it. Another event while one is latched is lost. */
void EMU10K1::legacy_update(void) {
	if (inte & (INTE_MASTERDMAENABLE | INTE_SLAVEDMAENABLE | INTE_MASTERPICENABLE | INTE_SLAVEPICENABLE |
		INTE_VSBENABLE | INTE_ADLIBENABLE | INTE_MPUENABLE)) {
		if (io_snoop_handler == NULL || io_snoop_handler == EMU10K1_Snoop) io_snoop_handler = EMU10K1_Snoop;
		else LOG_MSG("SB Live!: another card captures legacy I/O; the SB Live!'s capture is off");
	}
	else if (io_snoop_handler == EMU10K1_Snoop) {
		io_snoop_handler = NULL;
	}
}

/* the next loop interrupt: the card is rendered in the mixer's blocks (1 ms) and up to the current
 * time on each access; a voice with its loop interrupt enabled gets an event at the sample its fetch
 * address passes the loop end (at its current pitch; the event looks again if the pitch moved), so
 * the interrupt comes at that sample as on the card, not at the end of the block */
void EMU10K1::loop_schedule(void) {
	PIC_RemoveEvents(EMU10K1_LoopEvent);
	double best = -1.0;
	for (unsigned int v=0;v < 64;v++) {
		const uint32_t en = glob[((v >= 32u) ? REG_CLIEH : REG_CLIEL) - 0x40];
		if (!(en & (1u << (v & 31u)))) continue;
		const uint32_t *r = chreg[v];
		if (r[VR_CPF] & CPF_STOP) continue;
		const uint32_t pitch = r[VR_CPF] >> 16u, target = r[VR_PTRX] >> 16u;
		const uint32_t p = (std::max)(pitch,target);	/* slewing up: the target is near; down: early is safe */
		if (p == 0) continue;
		const uint32_t ca = r[VR_CCCA] & 0xFFFFFFu, le = r[VR_DSL] & 0xFFFFFFu;
		if (ca >= le) continue;
		const double n = ((double)(le - ca) * 16384.0 - (double)(r[VR_CPF] & CPF_FRAC)) / (double)p;
		if (best < 0.0 || n < best) best = n;
	}
	if (best < 0.0) return;
	PIC_AddEvent(EMU10K1_LoopEvent,(pic_tickindex_t)(((std::max)(best,1.0) + 0.5) / 48.0));
}

void EMU10K1::timer_tick(void) {
	if (!timer_running) return;
	ipr |= IPR_INTERVALTIMER;
	update_irq();
	const unsigned int n = (timer & 0x3FFu) ? (timer & 0x3FFu) : 1024u;
	PIC_AddEvent(EMU10K1_TimerEvent,(pic_tickindex_t)n / 48.0);
}

/* the AC'97 codec at power on: SigmaTel STAC9721 by its ID, outputs muted */
void EMU10K1::ac97_reset(void) {
	memset(ac97,0,sizeof(ac97));
	ac97[0x00 / 2] = 0x0D40;	/* reset/capabilities: 18 bit DAC and ADC, SigmaTel 3D */
	ac97[0x02 / 2] = 0x8000;	/* master volume */
	ac97[0x04 / 2] = 0x8000;	/* headphone */
	ac97[0x06 / 2] = 0x8000;	/* mono out */
	ac97[0x0C / 2] = 0x8008;	/* phone */
	ac97[0x0E / 2] = 0x8008;	/* mic */
	ac97[0x10 / 2] = 0x8808;	/* line in */
	ac97[0x12 / 2] = 0x8808;	/* CD */
	ac97[0x14 / 2] = 0x8808;	/* video */
	ac97[0x16 / 2] = 0x8808;	/* aux */
	ac97[0x18 / 2] = 0x8808;	/* PCM out */
	ac97[0x1C / 2] = 0x8000;	/* record gain */
	ac97[0x26 / 2] = 0x000F;	/* powerdown status: ADC, DAC, analog mixer and Vref ready */
	ac97[0x7C / 2] = 0x8384;	/* vendor ID: SigmaTel STAC9721 */
	ac97[0x7E / 2] = 0x7609;
}

void EMU10K1::ac97_write(unsigned int reg,uint16_t v) {
	reg &= 0x7Eu;
	switch (reg) {
		case 0x00:
			ac97_reset();	/* any write resets the codec */
			return;
		case 0x26:
			ac97[reg / 2] = (uint16_t)((ac97[reg / 2] & 0x000Fu) | (v & 0xFF00u));
			return;
		case 0x28: case 0x7C: case 0x7E:
			return;		/* read only */
		default:
			ac97[reg / 2] = v;
			return;
	}
}

void EMU10K1::uart_rx_push(uint8_t b) {
	if (rx_count < sizeof(rx_fifo)) rx_fifo[rx_count++] = b;
	if (inte & INTE_MIDIRXENABLE) ipr |= IPR_MIDIRECVBUFEMPTY;
}

uint8_t EMU10K1::uart_rx_pop(void) {
	if (rx_count == 0) return 0xFF;
	const uint8_t b = rx_fifo[0];
	memmove(rx_fifo,rx_fifo + 1,--rx_count);
	if (rx_count == 0) ipr &= ~IPR_MIDIRECVBUFEMPTY;	/* XP's driver only reads the data */
	return b;
}

/* The MIDI bits of IPR are latched on the event, but only while their interrupt is enabled: XP's driver
 * (emu10k1m.sys) never enables them, and its handler takes an interrupt with one of them set as not its own,
 * even with its timer interrupt pending. The transmitter is always empty (en: the INTE bits just set). */
void EMU10K1::midi_int_enable(uint32_t en) {
	if (en & INTE_MIDITXENABLE) ipr |= IPR_MIDITRANSBUFEMPTY;
	if ((en & INTE_MIDIRXENABLE) && rx_count != 0) ipr |= IPR_MIDIRECVBUFEMPTY;
	if (!(inte & INTE_MIDITXENABLE)) ipr &= ~IPR_MIDITRANSBUFEMPTY;
	if (!(inte & INTE_MIDIRXENABLE)) ipr &= ~IPR_MIDIRECVBUFEMPTY;
}

void EMU10K1::uart_command(uint8_t cmd) {
	if (cmd == 0xFF) {		/* reset: back to intelligent mode */
		uart_mode = false;
		rx_count = 0;
		ipr &= ~IPR_MIDIRECVBUFEMPTY;
		uart_rx_push(0xFE);
	}
	else if (cmd == 0x3F) {		/* enter UART mode */
		if (!uart_mode) uart_rx_push(0xFE);
		uart_mode = true;
	}
	else if (!uart_mode) {
		uart_rx_push(0xFE);	/* the other commands are acknowledged and ignored */
	}
}

uint32_t EMU10K1::ptr_read(unsigned int reg,unsigned int chn) {
	if (reg < 0x40) return chreg[chn][reg];
	if (reg == REG_ADCIDX) return cap_adc.idx;
	if (reg == REG_MICIDX) return cap_mic.idx;
	if (reg == REG_FXIDX) return cap_fx.idx;
	if (reg < 0x80) return glob[reg - 0x40];
	if (reg >= 0x100 && reg < 0x800) return dsp[reg - 0x100];
	return 0;
}

void EMU10K1::ptr_write(unsigned int reg,unsigned int chn,uint32_t v) {
	if (reg < 0x40) {
		const uint32_t old = chreg[chn][reg];
		chreg[chn][reg] = v;
		if (reg == VR_DCYSUSV) {
			EMU10K1_VoiceState &e = vs[chn];
			if (!(v & DCYSUSV_CHANNELENABLE)) {
				e.vph = e.mph = ENV_OFF;
			}
			else if (v & DCYSUS_PHASE1) {
				if (e.vph == ENV_OFF) chreg[chn][VR_ENVVOL] = 0;
				else if (e.vph != ENV_RELEASE) { e.vconv = (e.vph != ENV_DECAY); e.vph = ENV_RELEASE; }
			}
			else if (!(old & DCYSUSV_CHANNELENABLE) || (old & DCYSUS_PHASE1) || e.vph == ENV_OFF) {
				envelope_trigger(chn);
			}
		}
		else if (reg == VR_DCYSUSM && (v & DCYSUS_PHASE1) && vs[chn].mph != ENV_OFF && vs[chn].mph != ENV_RELEASE) {
			vs[chn].mconv = (vs[chn].mph != ENV_DECAY);
			vs[chn].mph = ENV_RELEASE;
		}
		else if (reg == VR_CCCA || reg == VR_CCR) {	/* the play address trails the fetch address by the cache */
			EMU10K1_VoiceState &e = vs[chn];
			if (reg == VR_CCR) {
				/* the cache holds 64 bytes; the play address trails by CCR_CACHEINVALIDSIZE but at most
				 * by the samples in it less 3 (measured with mono voices: CIS 61 gives 29 with 16 bit
				 * samples, CIS 3Ch gives 3Ch with 8 bit). Stereo pairs are not measured; taken per voice
				 * like mono (as frames, Creative's DOS driver's stereo voices click) */
				const bool w8 = (chreg[chn][VR_CCCA] & CCCA_8BITSELECT) != 0;
				e.lead = (std::min<uint32_t>)(v >> 25u,(w8 ? 64u : 32u) - 3u);
			}
			e.pos = (chreg[chn][VR_CCCA] - e.lead) & 0xFFFFFFu;
		}
	}
	else if (reg < 0x80) {
		switch (reg) {
			case REG_CLIPL: case REG_CLIPH:
				glob[reg - 0x40] &= ~v;	/* write 1 to clear */
				break;
			case REG_HLIEL: case REG_HLIEH: case REG_HLIPL: case REG_HLIPH:
				break;	/* the half loop registers are not on the card (HLIEL reads back 0, measured) */
			case REG_ADCBS: case REG_MICBS: case REG_FXBS: {	/* a new size restarts at the start; 0 stops, */
				EMU10K1_Capture &c = (reg == REG_ADCBS) ? cap_adc : ((reg == REG_MICBS) ? cap_mic : cap_fx);
				glob[reg - 0x40] = v;	/* the index kept (measured) */
				if (v & 0x1Fu) {
					c.idx = 0;
					c.rate = 0;	/* restarts the rate converter */
				}
				break; }
			case REG_ADCCR:
				glob[reg - 0x40] = v;
				break;
			case REG_DBG:
				glob[reg - 0x40] = v;	/* the driver reads ZC back */
				if (v & DBG_ZC) dbac = 0;
				break;
			default:
				glob[reg - 0x40] = v;
				break;
		}
		update_irq();
	}
	else if (reg >= 0x100 && reg < 0x800) {
		dsp[reg - 0x100] = v;
		if (reg >= 0x400) dsp_decode((reg - 0x400u) >> 1u);
		else if (reg >= 0x300) tank_dirty = true;
	}
}

/* the DSP (FX8010). Each instruction is two words of microcode (400h + 2n: X in bits 19-10, Y in bits 9-0;
 * 401h + 2n: opcode in bits 23-20, R in bits 19-10, A in bits 9-0). The program runs once per 48 kHz
 * sample period, all 512 instructions, unless DBG bit 15 (single step) stops it. Operands:
 *   00h-0Fh FX buses (the voices' effects sends), 10h-1Fh inputs (AC'97 capture, S/PDIF, ...),
 *   20h-2Fh outputs (00h/01h AC'97 front left/right, 06h/07h headphones, 08h/09h rear, 0Ah/0Bh ADC
 *   capture, 0Ch mic capture), 30h-3Fh FX capture; 40h-55h constants; 56h the accumulator, 57h the
 *   condition codes, 58h/59h noise (bits 9-0 clear), 5Ah IRQ (writing bit 31 raises the FX DSP interrupt), 5Bh DBAC;
 *   100h-1FFh GPRs; 200h-29Fh tank memory data, 300h-39Fh tank memory addresses (00h-7Fh internal,
 *   80h-9Fh external). The tank data registers hold 20 bits: the host sees them in bits 19-0, the DSP
 *   in bits 31-12, negative values with bits 11-0 set (measured). Creative's microcode keeps volumes in
 *   the ones it does not use for tank memory.
 * Numbers are 32 bit signed, fractions with 31 bits after the point. The opcodes, following the Linux
 * driver and the as10k1 assembler's description, checked on an SB Live! (doslib's SLPROBE, 2026-12):
 *   MACS/MACS1 R = (A << 31 +/- X*Y) >> 31 (exact, then rounded down), saturated; MACW/MACW1 the same,
 *   wrapped around; MACINTS/MACINTW R = A + X*Y as integers, saturated / wrapped to 31 bits (the Linux
 *   driver computes tank addresses with it, Creative's microcode extracts a fraction with it); ACC3
 *   R = A + X + Y saturated; MACMV R = A, accumulator += X*Y; ANDXOR R = (A & X) ^ Y; TSTNEG
 *   R = A >= Y ? X : ~X; LIMIT R = A >= Y ? X : Y; LIMIT1 R = A < Y ? X : Y; INTERP R = A + X * (Y - A)
 *   saturated; LOG/EXP (see dsp_log); SKIP skips Y instructions if the condition codes pass test word X.
 * The accumulator keeps the whole product (67 bits on the chip; 64 here): the MAC instructions leave
 * A << 31 + X*Y in it, ACC3 its sum, TSTNEG/LIMIT/LIMIT1 A - Y, ANDXOR/LOG/EXP A << 31 + (X + 1) * Y. As
 * operand A of a MAC it adds at full precision; read otherwise it gives its integer part, saturated.
 * The condition codes (after every instruction but SKIP): zero 08h, minus 04h, normalized 01h (bits 31
 * and 30 differ; always after TSTNEG/LIMIT/LIMIT1, after LOG unless the result is 0), overflow 10h (also
 * for the wrapping MACW/MACW1/MACINTW), borrow 02h (set unless the 32 bit add of A and the product's
 * integer part, or of A and X for ACC3, carries; for the compares, A < Y). Read as an operand,
 * 57h gives 0 and writing it does nothing; only SKIP sees the condition codes, through A = 57h (another
 * A tests no flags set), and writes them to R.
 * SKIP's test word: three terms of 10 bits (low 5 bits flags that must be set, high 5 flags that must be
 * clear; an empty term is false), bits 31-30 the combination: bit 30 AND, else OR; within a term all
 * conditions must hold but in mode 1, where one is enough. So 7FFFFFFFh is
 * always and 3FFFFFFFh, FFFFFFFFh never, as measured; Linux uses 08h zero, 100h not zero, 04h minus.
 * Creative's Windows 9x microcode only has SKIPs that skip nothing.
 * Tank memory: after the program, each address register with READ or WRITE moves its data register
 * from or to tank memory at (address + DBAC) modulo the size; then DBAC counts down. The DSP sees the
 * addresses and DBAC shifted left by 11 (the 20 bit sample address above an 11 bit fraction); the host
 * sees the address in bits 19-0 with the flags above. Internal tank memory (8K samples, measured) and
 * external tank memory (TCB, TCBS, in guest memory) hold 16 bit floats (see tram_step for the format,
 * the delays, ALIGN and CLEAR). */
void EMU10K1::dsp_decode(unsigned int i) {
	const uint32_t lo = dsp[0x300u + i * 2u], hi = dsp[0x301u + i * 2u];
	EMU10K1_DSPInstr &d = code[i];
	d.op = (uint8_t)((hi >> 20u) & 0xFu);
	d.r = (uint16_t)((hi >> 10u) & 0x3FFu);
	d.a = (uint16_t)(hi & 0x3FFu);
	d.x = (uint16_t)((lo >> 10u) & 0x3FFu);
	d.y = (uint16_t)(lo & 0x3FFu);
	ops_dirty = true;
	/* the program ends after the last instruction that is not a SKIP of nothing */
	code_len = 0;
	for (unsigned int n=512;n > 0;n--) {
		const EMU10K1_DSPInstr &c = code[n - 1u];
		if (!(c.op == DSP_SKIP && c.y == 0x40)) {
			code_len = n;
			break;
		}
	}
}

uint32_t EMU10K1::dsp_rd(unsigned int o) {
	if (o < 0x40u) return io[o];
	if (o < 0x56u) return dsp_const[o - 0x40u];
	if (o < 0x100u) {
		switch (o) {
			case 0x56: {	/* the accumulator, saturated to 32 bits */
				const int64_t v = acc >> 31;
				return (v > 0x7FFFFFFF) ? 0x7FFFFFFFu : ((v < -(int64_t)0x80000000) ? 0x80000000u : (uint32_t)v);
			}
			case 0x57: return 0;	/* the condition codes read as 0 but in SKIP */
			case 0x58: case 0x59:	/* a new value every read; bits 9-0 always clear (measured) */
				noise = noise * 1664525u + 1013904223u;
				return noise & 0xFFFFFC00u;
			case 0x5B: return dbac << 11u;
			default: return 0;
		}
	}
	if (o < 0x200u) return dsp[o - 0x100u];				/* GPR */
	if (o < 0x2A0u) {	/* tank data, 20 bits; negative values read with bits 11-0 set (measured) */
		const uint32_t d = dsp[o - 0x100u] << 12u;
		return (d & 0x80000000u) ? (d | 0xFFFu) : d;
	}
	if (o >= 0x300u && o < 0x3A0u) return (dsp[o - 0x100u] & 0xFFFFFu) << 11u;	/* tank address */
	return 0;
}

void EMU10K1::dsp_wr(unsigned int o,uint32_t v) {
	if (o < 0x40u) {
		io[o] = v;
	}
	else if (o < 0x100u) {
		if (o == 0x57u) { /* writes to the condition codes do nothing (measured) */ }
		else if (o == 0x5Au && (v & 0x80000000u)) {
			ipr |= IPR_FXDSP;
			update_irq();
		}
	}
	else if (o < 0x200u) {
		dsp[o - 0x100u] = v;
	}
	else if (o < 0x2A0u) {
		dsp[o - 0x100u] = v >> 12u;	/* tank data keeps the top 20 bits */
	}
	else if (o >= 0x300u && o < 0x3A0u) {
		uint32_t &t = dsp[o - 0x100u];
		t = (t & 0xFFF00000u) | ((v >> 11u) & 0xFFFFFu);
	}
}

static inline uint32_t dsp_sat(int64_t r,uint32_t &cc) {
	if (r > (int64_t)0x7FFFFFFF) { cc |= DSP_CC_SATURATE; return 0x7FFFFFFFu; }
	if (r < -(int64_t)0x80000000) { cc |= DSP_CC_SATURATE; return 0x80000000u; }
	return (uint32_t)r;
}

/* LOG and EXP, as measured on an SB Live! (SLPROBE): X (bits 4-0) is the largest exponent; the exponent
 * field has as many bits as that needs (at least one) and sits below the sign; the mantissa follows
 * without its leading one. A negative input works on its one's complement. Y bits 1-0 give the sign of
 * the result: 0 that of the input, 1 positive, 2 negative, 3 the opposite of the input's (negative =
 * one's complement). */
static unsigned int dsp_ebits(uint32_t maxexp) {
	unsigned int e = 1;
	while ((1u << e) <= maxexp) e++;
	return e;
}
static uint32_t dsp_sign(uint32_t r,bool neg,uint32_t fmt) {
	bool inv;
	switch (fmt & 3u) {
		case 0: inv = neg; break;
		case 1: inv = false; break;
		case 2: inv = true; break;
		default: inv = !neg; break;
	}
	return inv ? ~r : r;
}
static uint32_t dsp_log(uint32_t a,uint32_t maxexp,uint32_t fmt) {
	maxexp &= 0x1Fu;
	const bool neg = (a & 0x80000000u) != 0;
	const uint32_t m0 = neg ? ~a : a;
	const unsigned int eb = dsp_ebits(maxexp);
	uint32_t m = m0, r;
	unsigned int sh = 0;
	while (sh < maxexp && !(m & 0x40000000u)) { m <<= 1u; sh++; }
	if (maxexp == 0)
		r = m0 >> 1u;
	else if ((m & 0x40000000u) && sh < maxexp)	/* normalized: exponent maxexp - shift */
		r = ((maxexp - sh) << (31u - eb)) | ((m & 0x3FFFFFFFu) >> (eb - 1u));
	else						/* exponent 0: the mantissa with its leading bit */
		r = (m0 << (maxexp - 1u)) >> (eb - 1u);
	return dsp_sign(r,neg,fmt);
}
static uint32_t dsp_exp(uint32_t v,uint32_t maxexp,uint32_t fmt) {
	maxexp &= 0x1Fu;
	const bool neg = (v & 0x80000000u) != 0;
	const uint32_t w = neg ? ~v : v;
	const unsigned int eb = dsp_ebits(maxexp);
	const uint32_t e = w >> (31u - eb), mant = w & ((1u << (31u - eb)) - 1u);
	uint32_t r;
	if (e == 0) {
		const int s = (int)maxexp - (int)eb;
		r = (s >= 0) ? (mant >> s) : (mant << -s);
	}
	else {
		const uint32_t m = 0x40000000u | (mant << (eb - 1u));
		const int s = (int)maxexp - (int)e;
		/* an exponent above maxexp (not one LOG makes): one above shifts left, more shift right by
		 * the difference modulo 32, as measured */
		r = (s >= 0) ? (m >> s) : ((s == -1) ? (m << 1u) : (m >> (s & 31)));
	}
	return dsp_sign(r,neg,fmt);
}

/* accumulator arithmetic: the hardware keeps 67 bits; here 64, clamped */
static inline int64_t acc_add(int64_t a,int64_t b) {
	if (b > 0 && a > (int64_t)0x7FFFFFFFFFFFFFFFLL - b) return (int64_t)0x7FFFFFFFFFFFFFFFLL;
	if (b < 0 && a < -(int64_t)0x7FFFFFFFFFFFFFFFLL - 1 - b) return -(int64_t)0x7FFFFFFFFFFFFFFFLL - 1;
	return a + b;
}
static inline uint32_t acc_sat(int64_t acc,uint32_t &cc) {
	return dsp_sat(acc >> 31,cc);
}

/* The program runs 48000 times a second, silence or not, so it is prepared after a change of the
 * microcode: operands that are plain memory get pointers, the SKIPs that skip nothing and store nothing
 * are left out if no SKIP can skip (it counts instructions), and an instruction is marked result_only if
 * the next one replaces the condition codes and the accumulator without reading them. A SKIP reads the
 * condition codes, and after an instruction other than SKIP the next one always runs. */
void EMU10K1::dsp_prepare(void) {
	ops_dirty = false;
	ops_len = 0;
	bool skips = false;
	for (unsigned int i=0;i < code_len;i++) {
		if (code[i].op == DSP_SKIP && code[i].y != 0x40) skips = true;
	}
	for (unsigned int i=0;i < code_len;i++) {
		const EMU10K1_DSPInstr &c = code[i];
		EMU10K1_DSPOp &d = ops[ops_len];
		d.op = c.op; d.r = c.r; d.a = c.a; d.x = c.x; d.y = c.y;
		const auto src = [this](unsigned int o) -> const uint32_t* {
			if (o < 0x40u) return &io[o];
			if (o < 0x56u) return &dsp_const[o - 0x40u];
			if (o >= 0x100u && o < 0x200u) return &dsp[o - 0x100u];
			return NULL;
		};
		d.pa = src(c.a); d.px = src(c.x); d.py = src(c.y);
		if (c.r < 0x40u) d.pr = &io[c.r];
		else if (c.r < 0x100u) d.pr = (c.r == 0x5Au) ? NULL : &dsp_sink;
		else if (c.r < 0x200u) d.pr = &dsp[c.r - 0x100u];
		else d.pr = NULL;
		/* (a noise operand gives a new value every read: such a SKIP stays) */
		if (c.op == DSP_SKIP && !skips && d.pr == &dsp_sink &&
			c.a != 0x58u && c.a != 0x59u && c.x != 0x58u && c.x != 0x59u) continue;
		d.result_only = false;
		ops_len++;
	}
	for (unsigned int i=0;i + 1u < ops_len;i++) {
		const EMU10K1_DSPOp &n = ops[i + 1u];
		ops[i].result_only = ops[i].op != DSP_SKIP && n.op != DSP_SKIP && n.op != DSP_MACMV &&
			n.a != 0x56u && n.x != 0x56u && n.y != 0x56u;
	}
}

void EMU10K1::dsp_run(void) {
	if (glob[REG_DBG - 0x40] & DBG_SINGLE_STEP) return;
	if (ops_dirty) dsp_prepare();
	for (unsigned int pc=0;pc < ops_len;pc++) {
		const EMU10K1_DSPOp &d = ops[pc];
		const uint32_t a = d.pa ? *d.pa : dsp_rd(d.a), x = d.px ? *d.px : dsp_rd(d.x), y = d.py ? *d.py : dsp_rd(d.y);
		const int64_t sa = (int32_t)a, sx = (int32_t)x, sy = (int32_t)y;
		if (d.result_only && d.a != 0x56u) {	/* the same results as below; the sums of 32 bit operands fit in 64 bits */
			uint32_t r, cc = 0;
			switch (d.op) {
				case DSP_MACS:		r = dsp_sat((sa * 2147483648LL + sx * sy) >> 31,cc); break;
				case DSP_MACS1:		r = dsp_sat((sa * 2147483648LL - sx * sy) >> 31,cc); break;
				case DSP_MACW:		r = (uint32_t)((sa * 2147483648LL + sx * sy) >> 31); break;
				case DSP_MACW1:		r = (uint32_t)((sa * 2147483648LL - sx * sy) >> 31); break;
				case DSP_MACINTS:	r = dsp_sat(sa + sx * sy,cc); break;
				case DSP_MACINTW:	r = (uint32_t)(sa + sx * sy) & 0x7FFFFFFFu; break;
				case DSP_ACC3:		r = dsp_sat(sa + sx + sy,cc); break;
				case DSP_MACMV:		r = a; break;
				case DSP_ANDXOR:	r = (a & x) ^ y; break;
				case DSP_TSTNEG:	r = (sa >= sy) ? x : ~x; break;
				case DSP_LIMIT:		r = (sa >= sy) ? x : y; break;
				case DSP_LIMIT1:	r = (sa < sy) ? x : y; break;
				case DSP_LOG:		r = dsp_log(a,x,y); break;
				case DSP_EXP:		r = dsp_exp(a,x,y); break;
				default:		r = acc_sat(acc_add(sa * 2147483648LL,sx * (sy - sa)),cc); break; /* INTERP */
			}
			if (d.pr) *d.pr = r;
			else dsp_wr(d.r,r);
			continue;
		}
		const int64_t p = sx * sy;
		/* A in the accumulator's scale (31 fraction bits below the integer part); the accumulator
		 * itself as operand A keeps its full precision */
		const int64_t aa = (d.a == 0x56u) ? acc : (sa * 2147483648LL);
		uint32_t r, cc = 0;
		uint32_t addend = 0;	/* the 32 bit add the borrow flag comes from: A + addend */
		bool cmpflags = false;
		bool ovf = false;
		switch (d.op) {
			case DSP_MACS: case DSP_MACW: case DSP_MACS1: case DSP_MACW1: {
				const bool sub = d.op == DSP_MACS1 || d.op == DSP_MACW1;
				const int64_t q = sub ? -p : p;
				acc = acc_add(aa,q);
				addend = (uint32_t)(q >> 31);
				const int64_t v = acc >> 31;
				ovf = v > 0x7FFFFFFF || v < -(int64_t)0x80000000;
				r = (d.op == DSP_MACS || d.op == DSP_MACS1) ? acc_sat(acc,cc) : (uint32_t)v;
				break; }
			case DSP_MACINTS: case DSP_MACINTW: {
				const int64_t v = sa + p;
				acc = acc_add(sa * 2147483648LL,p);
				addend = (uint32_t)p;
				ovf = v > 0x7FFFFFFF || v < -(int64_t)0x80000000;
				r = (d.op == DSP_MACINTS) ? dsp_sat(v,cc) : ((uint32_t)v & 0x7FFFFFFFu);
				break; }
			case DSP_ACC3: {	/* the sum has 34 bits; the accumulator keeps it, clamped here */
				const int64_t t = sa + sx + sy;
				acc = (std::max)((int64_t)-0xFFFFFFFFLL,(std::min)((int64_t)0xFFFFFFFFLL,t)) * 2147483648LL;
				addend = x;
				r = dsp_sat(t,cc);
				break; }
			case DSP_MACMV:	acc = acc_add(acc,p); r = a; break;
			/* TSTNEG and LIMIT compare A with Y: A - Y stays in the accumulator; ANDXOR, LOG and EXP
			 * leave A + (X + 1) * Y in it (measured; as if the multiplier rounded with Y) */
			case DSP_ANDXOR: r = (a & x) ^ y; acc = acc_add(sa * 2147483648LL,p + sy); break;
			/* the compares set normalized (01h) always and borrow when A < Y (measured) */
			case DSP_TSTNEG: r = (sa >= sy) ? x : ~x; acc = (sa - sy) * 2147483648LL; cmpflags = true; break;
			case DSP_LIMIT:	r = (sa >= sy) ? x : y; acc = (sa - sy) * 2147483648LL; cmpflags = true; break;
			case DSP_LIMIT1: r = (sa < sy) ? x : y; acc = (sa - sy) * 2147483648LL; cmpflags = true; break;
			case DSP_LOG:	/* normalized (01h) for any result but 0 (measured) */
				r = dsp_log(a,x,y); acc = acc_add(sa * 2147483648LL,p + sy);
				if (r != 0) cc |= DSP_CC_NORMALIZED;
				break;
			case DSP_EXP:	r = dsp_exp(a,x,y); acc = acc_add(sa * 2147483648LL,p + sy); break;
			case DSP_INTERP: acc = acc_add(sa * 2147483648LL,sx * (sy - sa)); r = acc_sat(acc,cc); break;
			default: {	/* SKIP: tests the condition codes when A is the CCR (57h), else no flag set */
				const uint32_t f = (d.a == 0x57u) ? ccr : 0u;
				const unsigned int mode = x >> 30u;
				/* measured: bit 30 combines the three terms with AND (else OR); within a term all
				 * its conditions must hold (low 5 bits: flag set, high 5: flag clear) but in mode 1,
				 * where one is enough (so 7FFFFFFFh is always); an empty term is false */
				const bool any = (mode == 1u);
				bool t[3];
				for (unsigned int k=0;k < 3;k++) {
					const uint32_t term = (x >> (k * 10u)) & 0x3FFu, set = term & 0x1Fu, clr = term >> 5u;
					if (term == 0) t[k] = false;
					else if (any) t[k] = (f & set) != 0 || (~f & clr) != 0;
					else t[k] = (f & set) == set && (f & clr) == 0;
				}
				const bool skip = (mode & 1u) ? (t[0] && t[1] && t[2]) : (t[0] || t[1] || t[2]);
				dsp_wr(d.r,f);
				if (skip) pc += (std::min)(y,ops_len - pc);	/* past the end: the end */
				continue;
			}
		}
		if (ovf) cc |= DSP_CC_SATURATE;
		/* borrow: set unless A + the addend carries out of 32 bits (measured for the MACs and
		 * ACC3; for the compares A < Y; for the others always set) */
		if (cmpflags) cc |= DSP_CC_NORMALIZED | ((sa < sy) ? DSP_CC_BORROW : 0u);
		else if ((uint64_t)a + (uint64_t)addend <= 0xFFFFFFFFull) cc |= DSP_CC_BORROW;
		if (r == 0) cc |= DSP_CC_ZERO;
		if (r & 0x80000000u) cc |= DSP_CC_MINUS;
		if ((r ^ (r << 1u)) & 0x80000000u) cc |= DSP_CC_NORMALIZED;
		ccr = cc;
		dsp_wr(d.r,r);
	}
	tram_step();
}

/* the tank memory's 16 bit samples (measured, internal and external): a float of sign, 3 bits exponent
 * and 12 bits mantissa over the 20 bit data. Exponent 0 holds magnitudes up to FFFh as they are,
 * exponent e (1-7) 1mmmmmmmmmmmm << (e - 1); negative values store the magnitude of their one's
 * complement with the mantissa bits inverted. So 13 significant bits, the dropped low bits of negative
 * values reading back set. */
static uint16_t emu_tram_encode(uint32_t x) {
	const bool neg = (x & 0x80000u) != 0;
	const uint32_t mag = (neg ? ~x : x) & 0x7FFFFu;
	unsigned int e = 0;
	uint32_t m = mag;
	if (mag >= 0x1000u) {
		unsigned int n = 13;
		while ((mag >> n) != 0) n++;	/* the bit length, 13-19 */
		e = n - 12u;
		m = (mag >> (e - 1u)) & 0xFFFu;
	}
	return (uint16_t)(neg ? (0x8000u | (e << 12u) | (~m & 0xFFFu)) : ((e << 12u) | m));
}
static uint32_t emu_tram_decode(uint16_t w) {
	const bool neg = (w & 0x8000u) != 0;
	const unsigned int e = (w >> 12u) & 7u;
	const uint32_t m = neg ? (~w & 0xFFFu) : (w & 0xFFFu);
	const uint32_t mag = (e == 0) ? m : ((0x1000u | m) << (e - 1u));
	return neg ? (~mag & 0xFFFFFu) : mag;
}

/* the tank engine, after each sample: the reads, then the writes (a read at the address being written
 * gets the old sample). Measured on the internal memory: register 0 works one sample behind the others
 * (as if done after DBAC counts down), so readers of a writer in register 0 get the sample written N + 1
 * samples before, of a writer in another register N; ALIGN swaps the two timings (an ALIGN writer in
 * register 0 gives N, an ALIGN reader of a register 0 writer N). The external memory gives N (writer
 * 80h; ALIGN there is not measured, not done). CLEAR clears the data register: a read with CLEAR reads
 * 0 (the memory kept), a write with CLEAR writes 0. Not emulated: the external memory's write latency
 * (very short delays sometimes read the previous lap on the card). */
void EMU10K1::tram_prepare(void) {	/* the program itself changes the addresses only, not the flags */
	tank_dirty = false;
	tank_ops[0] = tank_ops[1] = 0;
	for (unsigned int i=0;i < 0xA0u;i++) {
		const uint32_t t = dsp[0x200u + i];
		if (t & TRAM_WRITE) tank_op[1][tank_ops[1]++] = (uint8_t)i;
		else if (t & TRAM_READ) tank_op[0][tank_ops[0]++] = (uint8_t)i;
	}
}

void EMU10K1::tram_step(void) {
	if (tank_dirty) tram_prepare();
	const uint32_t tcb = glob[REG_TCB - 0x40] & 0xFFFFF000u;
	const uint32_t esize = (16384u << (glob[REG_TCBS - 0x40] & 7u)) / 2u; /* external, in 16 bit samples */
	for (unsigned int pass=0;pass < 2;pass++) {
		for (unsigned int k=0;k < tank_ops[pass];k++) {
			const unsigned int i = tank_op[pass][k];
			const uint32_t t = dsp[0x200u + i];
			if (pass == 0 && (t & TRAM_CLEAR)) { dsp[0x100u + i] = 0; continue; }
			uint32_t &data = dsp[0x100u + i];
			if (t & TRAM_CLEAR) data = 0;
			if (i < 0x80u) {
				const uint32_t late = ((i == 0) != ((t & TRAM_ALIGN) != 0)) ? 1u : 0u;
				const uint32_t pos = ((t & 0xFFFFFu) + dbac - late) & (EMU_ITRAM_SIZE - 1u);
				if (pass) itram[pos] = (int32_t)emu_tram_decode(emu_tram_encode(data));
				else data = (uint32_t)itram[pos];
			}
			else if (tcb != 0) {
				const PhysPt pos = (PhysPt)(tcb + (((t & 0xFFFFFu) + dbac) & (esize - 1u)) * 2u);
				if (pass) phys_writew(pos,emu_tram_encode(data));
				else data = emu_tram_decode(phys_readw(pos));
			}
		}
	}
	if (!(glob[REG_DBG - 0x40] & DBG_ZC)) dbac = (dbac - 1u) & 0xFFFFFu; /* ZC holds the counter at 0 */
}

/* gain of the AC'97 PCM out and master volumes, side 0 left 1 right, in 1/4096 */
int32_t EMU10K1::out_gain(unsigned int side) const {
	const uint16_t pcm = ac97[0x18 / 2], master = ac97[0x02 / 2];
	if ((pcm & 0x8000u) || (master & 0x8000u)) return 0;
	const unsigned int sh = side ? 0u : 8u;
	/* PCM out +12 to -34.5 dB (Creative's driver sets +4.5 dB), master 0 to -94.5 dB */
	double db = (8.0 - (double)((pcm >> sh) & 0x1Fu)) * 1.5;
	db -= (double)((master >> sh) & 0x3Fu) * 1.5;
	return (int32_t)(4096.0 * pow(10.0,db / 20.0));
}

/* capture buffer sizes in bytes for the size codes 1-31 (ADCBS, MICBS, FXBS) */
static const uint32_t emu_capture_size[31] = {
	384, 448, 512, 640, 384*2, 448*2, 512*2, 640*2, 384*4, 448*4, 512*4, 640*4, 384*8, 448*8, 512*8, 640*8,
	384*16, 448*16, 512*16, 640*16, 384*32, 448*32, 512*32, 640*32, 384*64, 448*64, 512*64, 640*64,
	384*128, 448*128, 512*128
};
/* ADC sample rates, ADCCR bits 2-0 */
static const uint32_t emu_adc_rate[8] = { 48000, 44100, 32000, 24000, 22050, 16000, 11025, 8000 };

static int16_t emu_cap16(double x) {
	if (x > 32767.0) return 32767;
	if (x < -32768.0) return -32768;
	return (int16_t)x;
}

/* sample rate conversion from 48 kHz for a capture path: a 4th order lowpass at 45% of the
 * rate (two biquads with Q 0.71, a little softer at the corner than Butterworth's 0.54 and 1.31),
 * then linear interpolation between frames. Returns the number of output samples (0 or 1) in out[]. */
static unsigned int emu_capture_src(EMU10K1_Capture &c,uint32_t rate,const double in[2],double out[2]) {
	if (rate >= 48000u) { out[0] = in[0]; out[1] = in[1]; return 1; }
	if (c.rate != rate) {
		const double w = 2.0 * M_PI * (0.45 * (double)rate) / 48000.0, al = sin(w) / (2.0 * 0.7071), cw = cos(w), a0 = 1.0 + al;
		c.b[0] = c.b[2] = (1.0 - cw) / 2.0 / a0; c.b[1] = (1.0 - cw) / a0;
		c.a[0] = -2.0 * cw / a0; c.a[1] = (1.0 - al) / a0;
		memset(c.z,0,sizeof(c.z)); c.prev[0] = c.prev[1] = 0.0; c.phase = 0; c.rate = rate;
	}
	double y[2];
	for (unsigned int ch=0;ch < 2;ch++) {
		double x = in[ch];
		for (unsigned int k=0;k < 2;k++) {
			double *z = c.z[ch][k];
			const double o = c.b[0] * x + z[0];
			z[0] = c.b[1] * x - c.a[0] * o + z[1];
			z[1] = c.b[2] * x - c.a[1] * o;
			x = o;
		}
		y[ch] = x;
	}
	/* an output sample falls between the previous frame and this one at fraction t */
	unsigned int n = 0;
	c.phase += rate;
	if (c.phase >= 48000u) {
		c.phase -= 48000u;
		/* the phase crossed 48000 at (48000 - old phase) / rate of the way from prev to this frame */
		const double u = 1.0 - (double)c.phase / (double)rate;
		out[0] = c.prev[0] + (y[0] - c.prev[0]) * u;
		out[1] = c.prev[1] + (y[1] - c.prev[1]) * u;
		n = 1;
	}
	c.prev[0] = y[0]; c.prev[1] = y[1];
	return n;
}

/* writes a 16 bit sample to a capture buffer in guest memory (bus master), setting the half full and
 * full interrupt bits as the index passes the middle and the end, where it wraps. False if stopped. */
bool EMU10K1::capture_write(EMU10K1_Capture &c,unsigned int bareg,unsigned int bsreg,uint16_t v,uint32_t ihalf,uint32_t ifull) {
	const uint32_t code = glob[bsreg - 0x40] & 0x1Fu;
	if (code == 0) return false;
	const uint32_t size = emu_capture_size[code - 1u];
	phys_writew((PhysPt)((glob[bareg - 0x40] & 0xFFFFF000u) + c.idx),v);
	c.idx += 2;
	if (c.idx == size / 2u) { ipr |= ihalf; update_irq(); }
	if (c.idx >= size) { c.idx = 0; ipr |= ifull; update_irq(); }
	return true;
}

/* the capture paths, once per 48 kHz frame after the DSP: the ADC buffer records the DSP's ADC
 * capture outputs (2Ah left, 2Bh right) at the ADCCR rate (the frames in between averaged), 16 bit,
 * the channels ADCCR enables; the microphone buffer records output 2Ch at 8 kHz, mono; the FX buffer
 * records the outputs FXWC selects (bit n = output 20h+n) at 48 kHz, 16 bit, interleaved. The DSP's
 * inputs from the AC'97 codec carry the [sblive] recording source (see render). */
void EMU10K1::capture_run(void) {
	const uint32_t adccr = glob[REG_ADCCR - 0x40];
	if ((glob[REG_ADCBS - 0x40] & 0x1Fu) && (adccr & (ADCCR_LCHANENABLE | ADCCR_RCHANENABLE))) {
		EMU10K1_Capture &c = cap_adc;
		const double in[2] = { (double)(int32_t)io[0x2A] / 65536.0, (double)(int32_t)io[0x2B] / 65536.0 };
		double o[2];
		if (emu_capture_src(c,emu_adc_rate[adccr & 7u],in,o)) {
			if (adccr & ADCCR_LCHANENABLE) capture_write(c,REG_ADCBA,REG_ADCBS,(uint16_t)emu_cap16(o[0]),IPR_ADCBUFHALFFULL,IPR_ADCBUFFULL);
			if (adccr & ADCCR_RCHANENABLE) capture_write(c,REG_ADCBA,REG_ADCBS,(uint16_t)emu_cap16(o[1]),IPR_ADCBUFHALFFULL,IPR_ADCBUFFULL);
		}
	}
	if (glob[REG_MICBS - 0x40] & 0x1Fu) {
		EMU10K1_Capture &c = cap_mic;
		const double in[2] = { (double)(int32_t)io[0x2C] / 65536.0, 0.0 };
		double o[2];
		if (emu_capture_src(c,8000u,in,o))
			capture_write(c,REG_MICBA,REG_MICBS,(uint16_t)emu_cap16(o[0]),IPR_MICBUFHALFFULL,IPR_MICBUFFULL);
	}
	const uint32_t fxwc = glob[REG_FXWC - 0x40];
	if ((glob[REG_FXBS - 0x40] & 0x1Fu) && fxwc != 0) {
		for (unsigned int b=0;b < 32;b++) {
			if (fxwc & (1u << b)) capture_write(cap_fx,REG_FXBA,REG_FXBS,(uint16_t)((int32_t)io[0x20u + b] >> 16),IPR_EFXBUFHALFFULL,IPR_EFXBUFFULL);
		}
	}
}

/* len sample frames at 48 kHz: the DSP runs once per frame, the AC'97 front outputs go to the mixer */
void EMU10K1::render(Bitu len) {
	int16_t *out = (int16_t*)MixTemp;
	if (len > MIXER_BUFSIZE / 4u) len = MIXER_BUFSIZE / 4u;
	const bool on = (hcfg & HCFG_AUDIOENABLE) != 0;
	const int32_t gl = out_gain(0), gr = out_gain(1);
	/* the codec input to the DSP (inputs 10h left, 11h right), after the AC'97 record gain (1Ch: bit 15
	 * mute, bits 11-8 left and 3-0 right, 1.5 dB steps); Creative's microcode records it (ADC capture
	 * outputs) and mixes it into the outputs for monitoring */
	const uint16_t rg = ac97[0x1C / 2];
	const double rgl = (rg & 0x8000u) ? 0.0 : pow(10.0,(double)((rg >> 8u) & 0xFu) * 1.5 / 20.0);
	const double rgr = (rg & 0x8000u) ? 0.0 : pow(10.0,(double)(rg & 0xFu) * 1.5 / 20.0);
	/* the microphone is open only while the guest records, not whenever its driver has started the card */
	static int16_t micbuf[MIXER_BUFSIZE / 2];
	const bool mic = (rec_source == REC_MICROPHONE) &&
		((glob[REG_ADCBS - 0x40] | glob[REG_MICBS - 0x40] | glob[REG_FXBS - 0x40]) & 0x1Fu);
	if (mic) MIC_GenerateInput(mic_client,(uint8_t*)micbuf,len * 4u,48000,true,true);
	for (Bitu i=0;i < len;i++) {
		double inl = 0.0, inr = 0.0;
		switch (rec_source) {
			case REC_HISS:
				rec_hiss = rec_hiss * 1103515245u + 12345u;
				inl = inr = (double)((int)((rec_hiss >> 16) & 0x3FFu) - 512) / 32768.0;
				break;
			case REC_1KHZ_TONE:
				inl = inr = 0.5 * sin(2.0 * M_PI * (double)rec_tone / 48.0);
				if (++rec_tone >= 48u) rec_tone = 0;
				break;
			case REC_MICROPHONE:
				if (mic) { inl = (double)micbuf[i*2u] / 32768.0; inr = (double)micbuf[i*2u+1u] / 32768.0; }
				break;
			default:
				break;
		}
		io[0x10] = (uint32_t)(int32_t)(std::max)(-2147483648.0,(std::min)(2147483647.0,inl * rgl * 2147483648.0));
		io[0x11] = (uint32_t)(int32_t)(std::max)(-2147483648.0,(std::min)(2147483647.0,inr * rgr * 2147483648.0));
		voices_run();
		dsp_run();
		capture_run();
		int32_t l = 0, r = 0;
		if (on) {
			l = (int32_t)(((int64_t)(int32_t)io[0x20] * gl) >> 28);
			r = (int32_t)(((int64_t)(int32_t)io[0x21] * gr) >> 28);
			if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
			if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
		}
		out[i*2u+0u] = (int16_t)l;
		out[i*2u+1u] = (int16_t)r;
	}
	chan->AddSamples_s16(len,out);
	loop_schedule();
}

/* the voices (sample playback channels), simplified: each sample period a voice whose current pitch or
 * pitch target is not 0 (CPF bits 31-16, 4000h = one sample per 48 kHz period; it moves 1/64 of the way
 * to the target in PTRX bits 31-16 every sample) and not stopped (CPF_STOP) reads its sample at its play address (in sample frames) with the
 * fraction in CPF bits 13-0, interpolating over 8 points (emu_interp), and advances. CCCA's
 * current address (bits 23-0) is the cache fetch address, ahead of the play address by the samples in
 * the cache (64 bytes): writing CCR or CCCA puts the play address at CCCA minus CCR_CACHEINVALIDSIZE
 * (bits 31-25) as last written, at most the cache's samples less 3 (measured: Creative's DOS driver's
 * CCCA = start + 3Ch with 3Ch plays 8 bit samples from the start; Linux's start + 61 with 61 plays 16
 * bit mono samples from start + 32). Sound memory is guest memory through the page table at PTB: 4 KB pages, entries
 * (address << 1) | index, or with HCFG_EXPANDED_MEM address | index. 16 bit samples are signed, 8 bit
 * samples (CCCA_8BITSELECT) unsigned. CPF_STEREO makes the even channel of a pair read interleaved
 * frames: it plays the left samples, the odd channel the right samples at the even channel's address.
 * Passing the loop end (DSL bits 23-0) returns to the loop start (PSST bits 23-0). The fetch address
 * passing it sets the channel's loop interrupt pending bit (CLIPL/CLIPH, with CLIEL/CLIEH on), ahead
 * of the playback as on the card;
 * with stop on loop end (SOLEL/SOLEH) the channel sets CPF_STOP as the fetch address passes the loop end,
 * leaving the cached samples unplayed (measured). A channel at pitch 0 or stopped still plays the sample
 * at its address.
 * The sample is scaled by the current volume (CVCF bits 31-16) and filtered at the current cutoff (CVCF
 * bits 15-8); CVCF moves 1/64 of the way to its target every sample, the target being VTFT or, with the
 * envelope engine on (DCYSUSV bit 7), what voice_control() sets. It goes to four FX buses (FXRT bits
 * 19-16, 23-20, 27-24, 31-28 for sends A-D) at the send amounts (PTRX bits 15-8 A, 7-0 B, PSST bits
 * 31-24 C, DSL bits 31-24 D, in 256ths). Not emulated: the cache contents and its other registers (the
 * lead stays as written), the interpolation ROMs. */
int32_t EMU10K1::voice_sample(uint32_t addr,bool w8,bool stereo,unsigned int side) {
	const uint32_t bps = w8 ? 1u : 2u;
	const uint32_t byte = (addr * (stereo ? 2u : 1u) + side) * bps;
	const uint32_t page = byte >> 12u;
	const uint32_t ptb = glob[REG_PTB - 0x40] & 0xFFFFF000u;
	uint32_t pte = phys_readd((PhysPt)(ptb + page * 4u));
	pte = (hcfg & HCFG_EXPANDED_MEM) ? (pte & 0xFFFFF000u) : ((pte >> 1u) & 0x7FFFF000u);
	const PhysPt pa = (PhysPt)(pte | (byte & 0xFFFu));
	if (w8) return (int32_t)(((uint32_t)phys_readb(pa) ^ 0x80u) << 24u) >> 16;
	return (int16_t)phys_readw(pa);
}

static const unsigned int EMU_TICK = 32;			/* samples per envelope/LFO step (666 us) */
static const double EMU_TICK_MS = 32.0 / 48.0;
static const double EMU_LFO_HZ = 0.042 * 48000.0 / 44100.0;	/* LFO frequency per unit */

/* the envelope engine, as measured on an SB Live! (SLPROBE 6, ENVVOL/ENVVAL read as they count, one
 * step per 32 samples). The envelope register counts through the phases:
 *   delay: below 8000h, +1 per tick up to 8000h;
 *   attack: 8000h up to C000h, + a for an attack rate a below 10h, else (16 + (a & 15)) << ((a >> 4) - 1)
 *     (7Fh: 7C0h, 9 ticks); attack 0 never ends;
 *   hold: from 10000h - (127 - h) * 80h up to FFFFh, + 1 per tick ((127 - h) * 128 ticks, none for 7Fh);
 *   decay: the level, from FFFFh down to the sustain level (s << 9), - (d + 1) for a decay rate d below
 *     10h, else (17 + (d & 15)) << ((d >> 4) - 1) (7Fh: 800h);
 *   release (DCYSUS bit 15 written): the level down to 0 at the rate in bits 6-0. The next tick turns a
 *     delay, attack or hold count into its level (the attack's by emu_attack_level), then it counts down.
 * The level L is a log one: the volume is 2^((L - 10000h) / 1000h) (6 dB per 1000h, so the sustain
 * steps of 200h are 0.75 dB), the modulation envelope L / 10000h. In the attack the level rises as
 * emu_attack_level, quickly at first. */
static uint32_t emu_attack_rate(uint32_t a) { a &= 0x7Fu; return (a < 0x10u) ? a : ((16u + (a & 15u)) << ((a >> 4u) - 1u)); }
static uint32_t emu_decay_rate(uint32_t d) { d &= 0x7Fu; return (d < 0x10u) ? (d + 1u) : ((17u + (d & 15u)) << ((d >> 4u) - 1u)); }
/* the level for an attack count (8000h-C000h): 10000h + g * 1000h, g piecewise linear in
 * k = (count - 8000h) / 100h through (0, -16), (4, -8), (8, -4), (16, -2), (32, -1), (64, 0) (measured
 * from the volume and the levels a release in the attack takes) */
static uint32_t emu_attack_level(uint32_t c) {
	static const double kx[7] = { 0.0, 4.0, 8.0, 16.0, 32.0, 64.0, 1e9 };
	static const double gy[7] = { -16.0, -8.0, -4.0, -2.0, -1.0, 0.0, 0.0 };
	const double k = (double)((c < 0x8000u) ? 0u : (c - 0x8000u)) / 256.0;
	unsigned int i = 0;
	while (i < 5 && k > kx[i + 1]) i++;
	const double g = (k >= 64.0) ? 0.0 : gy[i] + (gy[i + 1] - gy[i]) * (k - kx[i]) / (kx[i + 1] - kx[i]);
	return (uint32_t)(std::min)(65535.0,65536.0 + g * 4096.0);
}
static double emu_tri(double ph) { return (ph < 0.25) ? 4.0 * ph : ((ph < 0.75) ? 2.0 - 4.0 * ph : 4.0 * ph - 4.0); }
static uint32_t emu_delay_ticks(uint32_t r) { r &= 0xFFFFu; return (r < 0x8000u) ? (0x8000u - r) : 0u; }

/* one tick of an envelope: cnt is ENVVOL/ENVVAL, ah ATKHLDV/M, ds DCYSUSV/M; returns the level */
static uint32_t emu_env_tick(uint8_t &ph,bool &conv,uint32_t &cnt,uint32_t ah,uint32_t ds) {
	uint32_t c = cnt & 0xFFFFu;
	switch (ph) {
		case ENV_DELAY:
			if (c < 0x8000u) { cnt = c + 1u; return 0; }
			ph = ENV_ATTACK;
			/* fall through */
		case ENV_ATTACK:
			if (c < 0xC000u) {
				c += emu_attack_rate(ah);
				if (c < 0xC000u) { cnt = c; return emu_attack_level(c); }
			}
			{
				const uint32_t h = (ah >> 8u) & 0x7Fu;
				if (h < 0x7Fu) { ph = ENV_HOLD; cnt = 0x10000u - (127u - h) * 0x80u; }
				else { ph = ENV_DECAY; cnt = 0xFFFFu; }
			}
			return 0xFFFFu;
		case ENV_HOLD:
			if (c < 0xFFFFu) cnt = c + 1u;
			if (cnt >= 0xFFFFu) { cnt = 0xFFFFu; ph = ENV_DECAY; }
			return 0xFFFFu;
		case ENV_DECAY: {
			const uint32_t sus = ((ds >> 8u) & 0x7Fu) << 9u;
			if (c > sus) c = (c > sus + emu_decay_rate(ds)) ? (c - emu_decay_rate(ds)) : sus;
			cnt = c;
			return c; }
		case ENV_RELEASE:
			if (conv) {	/* from the count to the level, this tick */
				conv = false;
				if (c < 0x8000u) c = 0;
				else if (c < 0xC000u) c = emu_attack_level(c);
				else c = 0xFFFFu;
			}
			else {
				c = (c > emu_decay_rate(ds)) ? (c - emu_decay_rate(ds)) : 0u;
			}
			cnt = c;
			return c;
	}
	return 0;
}

/* the envelope engine starts a note: ENVVOL/ENVVAL below 8000h delay, from 8000h attack (Creative's
 * driver and Linux write BFFFh: the attack ends at the first tick). The LFOs start after their delays
 * (LFOVAL1/2). */
void EMU10K1::envelope_trigger(unsigned int v) {
	EMU10K1_VoiceState &e = vs[v];
	const uint32_t *r = chreg[v];
	e.vph = ((r[VR_ENVVOL] & 0xFFFFu) < 0x8000u) ? ENV_DELAY : ENV_ATTACK;
	e.mph = ((r[VR_ENVVAL] & 0xFFFFu) < 0x8000u) ? ENV_DELAY : ENV_ATTACK;
	e.vconv = e.mconv = false;
	e.l1cnt = emu_delay_ticks(r[VR_LFOVAL1]); e.l1ph = 0.0;
	e.l2cnt = emu_delay_ticks(r[VR_LFOVAL2]); e.l2ph = 0.0;
	e.tick = 0;
	e.z1 = e.z2 = 0.0;
}

/* one control period (32 samples) of a voice: with the envelope engine on (DCYSUSV bit 7), advance the
 * envelopes and LFOs and set the pitch, volume and filter targets from them; else the targets are the
 * registers (PTRX pitch, VTFT volume and filter). Then the filter coefficients. */
void EMU10K1::voice_control(unsigned int v) {
	EMU10K1_VoiceState &e = vs[v];
	uint32_t *r = chreg[v];
	const bool slave = (v & 1u) && (chreg[v - 1u][VR_CPF] & CPF_STEREO);
	const uint32_t *m = slave ? chreg[v - 1u] : r;
	unsigned int cutoff;	/* 16 bits, FFxxh open */
	if (r[VR_DCYSUSV] & DCYSUSV_CHANNELENABLE) {
		if (e.vph == ENV_OFF) envelope_trigger(v);	/* enabled without a trigger (registers written in another order) */
		const uint32_t vlev = emu_env_tick(e.vph,e.vconv,r[VR_ENVVOL],r[VR_ATKHLDV],r[VR_DCYSUSV]);
		const double mval = (double)emu_env_tick(e.mph,e.mconv,r[VR_ENVVAL],r[VR_ATKHLDM],r[VR_DCYSUSM]) / 65536.0;
		/* LFOs: triangles, 0.042 Hz per unit of frequency at 44.1 kHz as on the EMU8000, so 0.0457 Hz at
		 * 48 kHz (measured: frequency 40h, a period of 342 ms) */
		double l1 = 0.0, l2 = 0.0;
		if (e.l1cnt != 0) e.l1cnt--;
		else { l1 = emu_tri(e.l1ph); e.l1ph += (double)(r[VR_TREMFRQ] & 0xFFu) * EMU_LFO_HZ * EMU_TICK_MS / 1000.0; e.l1ph -= floor(e.l1ph); }
		if (e.l2cnt != 0) e.l2cnt--;
		else { l2 = emu_tri(e.l2ph); e.l2ph += (double)(r[VR_FM2FRQ2] & 0xFFu) * EMU_LFO_HZ * EMU_TICK_MS / 1000.0; e.l2ph -= floor(e.l2ph); }
		/* pitch: IP (exponential, E000h unity, 1000h per octave) plus the modulation envelope (PEFE bits
		 * 15-8) and the LFOs (FMMOD bits 15-8, FM2FRQ2 bits 15-8), signed, an octave at the extremes */
		const double ip = (double)(m[VR_IP] & 0xFFFFu) - 57344.0
			+ mval * (double)(int8_t)(r[VR_PEFE] >> 8u) * 32.0
			+ l1 * (double)(int8_t)(r[VR_FMMOD] >> 8u) * 32.0
			+ l2 * (double)(int8_t)(r[VR_FM2FRQ2] >> 8u) * 32.0;
		e.pitch = (uint32_t)(std::min)(65535.0,16384.0 * pow(2.0,ip / 4096.0) + 0.5);
		/* volume: the envelope level less the initial attenuation (IFATN bits 7-0, 0.375 dB = 100h) and
		 * the tremolo (TREMFRQ bits 15-8, signed, 12 dB at the extremes); level 0 is silence */
		const double lv = (double)vlev - (double)(r[VR_IFATN] & 0xFFu) * 256.0
			+ l1 * (double)(int8_t)(r[VR_TREMFRQ] >> 8u) * (12.0 / 128.0) * (4096.0 / 6.0206);
		const double g = (vlev == 0) ? 0.0 : pow(2.0,(lv - 65536.0) / 4096.0);
		/* filter cutoff, 16 bits, the IFATN cutoff (bits 15-8, 28.125 cents) << 8: plus the modulation
		 * envelope (PEFE bits 7-0, signed, 56.25 cents, six octaves at the extremes; measured) and the
		 * LFO 1 (FMMOD bits 7-0, signed, 28.125 cents, three octaves) */
		double c = (double)(r[VR_IFATN] & 0xFF00u) + mval * (double)(int8_t)(r[VR_PEFE] & 0xFFu) * 512.0
			+ l1 * (double)(int8_t)(r[VR_FMMOD] & 0xFFu) * 256.0;
		c = (std::max)(0.0,(std::min)(65535.0,c));
		const uint32_t vol = (uint32_t)(std::min)(65535.0,g * 65536.0);
		/* the engine writes its targets to VTFT and PTRX (measured) */
		e.target = (vol << 16u) | (uint32_t)c;
		r[VR_VTFT] = e.target;
		if (!slave) r[VR_PTRX] = (r[VR_PTRX] & 0x0000FFFFu) | (e.pitch << 16u);
	}
	else {
		e.pitch = m[VR_PTRX] >> 16u;
		e.target = r[VR_VTFT];
	}
	cutoff = r[VR_CVCF] & 0xFFFFu;	/* the current filter */
	voice_filter(v,cutoff >> 8u);
}

/* the filter, as measured on an SB Live! (step responses through the FX capture, SLPROBE): a two pole
 * lowpass without zeros, y = b x + a1 y[-1] + a2 y[-2], in the form of a state variable filter: b = F^2
 * times the Q gain, a1 = 2 - F^2 - F D, a2 = F D - 1. F and D (the damping) for Q 0 come from the fits
 * at cutoffs 40h, 80h, C0h, E0h, F8h and FEh (F doubles every 128/3 units, 28.125 cents; D rises to 1.4
 * at C0h and back to 1 at the top), interpolated; the Q (CCCA bits 31-28) divides D by 2^(q/4) and
 * scales the input by 1 - q/16 up to Q 8, then by 3/4 - q/32 (measured, also with the filter open).
 * Cutoff FFh is no filter, but the Q's gain still applies. */
void EMU10K1::voice_filter(unsigned int v,unsigned int c) {
	static const double fc[6] = { 64.0, 128.0, 192.0, 224.0, 248.0, 254.0 };
	static const double lf[6] = { -4.4650, -2.9673, -1.4674, -0.6855, -0.1293, -0.0170 };	/* log2 F */
	static const double ld[6] = { -0.4802, 0.0109, 0.4884, 0.2848, 0.0480, 0.0056 };	/* log2 D */
	EMU10K1_VoiceState &e = vs[v];
	const unsigned int q = chreg[v][VR_CCCA] >> 28u;
	const unsigned int key = c | (q << 8u);
	if (key == e.fkey) return;
	e.fkey = key;
	const double qgain = (q <= 8u) ? (1.0 - (double)q / 16.0) : (0.75 - (double)q / 32.0);
	e.filter = c < 0xFFu;
	if (!e.filter) {
		e.fb = qgain; e.fa1 = e.fa2 = 0.0;
		return;
	}
	const double x = (double)c;
	unsigned int k = 0;
	while (k < 4 && x > fc[k + 1]) k++;
	const double t = (x - fc[k]) / (fc[k + 1] - fc[k]);	/* below 40h: extrapolated */
	const double F = pow(2.0,lf[k] + (lf[k + 1] - lf[k]) * t);
	double FD = F * pow(2.0,ld[k] + (ld[k + 1] - ld[k]) * t - (double)q / 4.0);
	FD = (std::min)(FD,2.0 - F * F);	/* a1 >= 0: stable, no pole near the Nyquist frequency */
	e.fb = F * F * qgain;
	e.fa1 = 2.0 - F * F - FD;
	e.fa2 = FD - 1.0;
}

/* the interpolation: 8 points, 64 phases, one kernel per interpolation ROM (CCCA bits 27-25). ROM 0
 * passes the whole band: a Blackman windowed sinc over +/-4 samples matches the card within a few LSB,
 * and at a whole sample it gives the sample. ROMs 1-7 are the card's kernels as measured (step responses
 * at pitch 2000h through the FX capture, SLPROBE 4/5) at half sample steps from -4 to +4; the phases
 * between are cubic interpolations, each scaled to the ROM's DC gain. They filter at 1:1 too. Linux
 * picks ROM 0 at 1:1, 1 below, 6 to 2 above. */
static const float emu_rom_h[7][17] = {
	{ 0.0000f, -0.0076f, -0.0064f, 0.0419f, 0.0326f, -0.1277f, -0.0542f, 0.5443f, 0.9576f, 0.5445f, -0.0539f, -0.1277f, 0.0324f, 0.0419f, -0.0064f, -0.0078f, 0.0000f },
	{ 0.0000f, 0.0056f, 0.0272f, 0.0279f, -0.0566f, -0.1255f, 0.0863f, 0.5641f, 0.8306f, 0.5641f, 0.0863f, -0.1258f, -0.0569f, 0.0279f, 0.0272f, 0.0056f, 0.0000f },
	{ 0.0000f, 0.0005f, -0.0096f, -0.0454f, -0.0780f, -0.0142f, 0.2091f, 0.4967f, 0.6320f, 0.4969f, 0.2091f, -0.0145f, -0.0780f, -0.0454f, -0.0096f, 0.0005f, 0.0000f },
	{ 0.0000f, -0.0059f, -0.0262f, -0.0522f, -0.0427f, 0.0566f, 0.2515f, 0.4577f, 0.5469f, 0.4577f, 0.2515f, 0.0564f, -0.0427f, -0.0520f, -0.0262f, -0.0061f, 0.0000f },
	{ 0.0000f, -0.0051f, -0.0154f, -0.0177f, 0.0147f, 0.1074f, 0.2506f, 0.3876f, 0.4445f, 0.3876f, 0.2506f, 0.1071f, 0.0147f, -0.0177f, -0.0154f, -0.0051f, 0.0000f },
	{ 0.0000f, -0.0020f, -0.0010f, 0.0152f, 0.0596f, 0.1383f, 0.2366f, 0.3207f, 0.3538f, 0.3204f, 0.2366f, 0.1383f, 0.0596f, 0.0152f, -0.0010f, -0.0020f, 0.0000f },
	{ 0.0000f, 0.0047f, 0.0189f, 0.0476f, 0.0944f, 0.1552f, 0.2177f, 0.2648f, 0.2822f, 0.2645f, 0.2177f, 0.1552f, 0.0944f, 0.0476f, 0.0189f, 0.0047f, 0.0000f }
};
static const float emu_rom_gain[7] = { 0.9017f, 0.9441f, 0.8752f, 0.9122f, 0.9441f, 0.9441f, 0.9441f };
static float emu_interp[8][64][8];
static double emu_rom_at(const float *h,double t) {	/* Catmull-Rom on the half sample grid, 0 outside +/-4 */
	const double u = (t + 4.0) * 2.0;
	const int i = (int)floor(u);
	const double f = u - (double)i;
	double p[4];
	for (int k=0;k < 4;k++) { const int n = i - 1 + k; p[k] = (n >= 0 && n <= 16) ? (double)h[n] : 0.0; }
	return p[1] + 0.5 * f * (p[2] - p[0] + f * (2.0 * p[0] - 5.0 * p[1] + 4.0 * p[2] - p[3] + f * (3.0 * (p[1] - p[2]) + p[3] - p[0])));
}
static void emu_interp_init(void) {
	static bool done = false;
	if (done) return;
	done = true;
	for (unsigned int rom=0;rom < 8;rom++) {
		for (unsigned int ph=0;ph < 64;ph++) {
			double h[8], sum = 0.0;
			for (int k=0;k < 8;k++) {
				const double t = (double)(k - 3) - (double)ph / 64.0;
				if (rom == 0) {
					const double x = fabs(t) / 4.0, a = M_PI * t;
					const double sinc = (a == 0.0) ? 1.0 : sin(a) / a;
					const double w = (x >= 1.0) ? 0.0 : (0.42 + 0.5 * cos(M_PI * x) + 0.08 * cos(2.0 * M_PI * x));
					h[k] = sinc * w;
				}
				else {
					h[k] = emu_rom_at(emu_rom_h[rom - 1],t);
				}
				sum += h[k];
			}
			const double gain = (rom == 0) ? 1.0 : (double)emu_rom_gain[rom - 1];
			for (int k=0;k < 8;k++) emu_interp[rom][ph][k] = (float)(h[k] * gain / sum);
		}
	}
}

void EMU10K1::voices_run(void) {
	int64_t bus[16] = {};
	bool any = false;
	for (unsigned int v=0;v < 64;v++) {
		uint32_t *r = chreg[v];
		EMU10K1_VoiceState &e = vs[v];
		/* the odd channel of a stereo pair follows the even channel */
		const bool slave = (v & 1u) && (chreg[v - 1u][VR_CPF] & CPF_STEREO);
		uint32_t *m = slave ? chreg[v - 1u] : r;
		const bool stereo = (m[VR_CPF] & CPF_STEREO) != 0;
		/* a voice at pitch 0 or stopped still plays its current sample (measured) */
		const bool halted = ((m[VR_PTRX] >> 16u) == 0 && (m[VR_CPF] >> 16u) == 0) || (m[VR_CPF] & CPF_STOP) || (r[VR_CPF] & CPF_STOP);
		if (halted && (r[VR_CVCF] >> 16u) == 0 && (e.target >> 16u) == 0 && e.z1 == 0.0 && e.z2 == 0.0 &&
			!(r[VR_DCYSUSV] & DCYSUSV_CHANNELENABLE)) {
			e.target = r[VR_VTFT];
			continue;
		}
		if (e.tick == 0) voice_control(v);
		if (++e.tick >= EMU_TICK) e.tick = 0;
		/* CVCF (current volume and filter) moves 1/64 of the way to the target every sample (measured) */
		{
			const uint32_t cv = r[VR_CVCF];
			int32_t cvol = (int32_t)(cv >> 16u), cflt = (int32_t)(cv & 0xFFFFu);
			const int32_t dv = (int32_t)(e.target >> 16u) - cvol, df = (int32_t)(e.target & 0xFFFFu) - cflt;
			cvol += (dv > 0) ? ((dv + 63) >> 6) : -((-dv + 63) >> 6);
			cflt += (df > 0) ? ((df + 63) >> 6) : -((-df + 63) >> 6);
			r[VR_CVCF] = ((uint32_t)cvol << 16u) | (uint32_t)cflt;
			if ((uint32_t)(cflt >> 8) != (e.fkey & 0xFFu)) voice_filter(v,(unsigned int)cflt >> 8u);
		}
		const double gain = (double)(r[VR_CVCF] >> 16u) / 65536.0;
		const bool w8 = (r[VR_CCCA] & CCCA_8BITSELECT) != 0;
		const uint32_t addr = slave ? vs[v - 1u].pos : e.pos, frac = m[VR_CPF] & CPF_FRAC;
		if (gain > 0.0 || e.z1 != 0.0 || e.z2 != 0.0) {
			const unsigned int side = (stereo && slave) ? 1u : 0u;
			double x;
			const unsigned int rom = (m[VR_CCCA] >> 25u) & 7u;
			if (frac == 0 && rom == 0) {
				x = (double)voice_sample(addr,w8,stereo,side);
			}
			else {
				/* 8 points around the position; past the loop end from the loop start, and before the
				 * loop start from the loop end (the samples just played, as the card's cache has them) */
				const uint32_t mls = m[VR_PSST] & 0xFFFFFFu, mle = m[VR_DSL] & 0xFFFFFFu;
				const float *h = emu_interp[rom][frac >> 8u];
				x = 0.0;
				for (int k=0;k < 8;k++) {
					uint32_t a = (addr + (uint32_t)(k - 3)) & 0xFFFFFFu;
					if (k > 3 && mle > mls && a >= mle && addr < mle) a = mls + (a - mle);
					else if (k < 3 && mle > mls && addr >= mls && addr < mle && addr < mls + 3u && a < mls) a = mle - (mls - a);
					x += (double)h[k] * (double)voice_sample(a,w8,stereo,side);
				}
			}
			x *= gain;
			/* the filter (and the Q's gain) */
			{
				const double y = e.fb * x + e.fa1 * e.z1 + e.fa2 * e.z2;
				e.z2 = e.z1; e.z1 = y;
				if (fabs(e.z1) < 0.25 && fabs(e.z2) < 0.25 && gain == 0.0) e.z1 = e.z2 = 0.0;	/* below the bus LSB */
				x = y;
			}
			/* on the FX bus at 1/4 of full scale (Q31 >> 2), the send amounts in 256ths (measured: FFh
			 * gives 255/256) */
			const int64_t smp = (int64_t)(x * 16384.0);
			const uint32_t amt[4] = { (r[VR_PTRX] >> 8u) & 0xFFu, r[VR_PTRX] & 0xFFu, r[VR_PSST] >> 24u, r[VR_DSL] >> 24u };
			const uint32_t rt = r[VR_FXRT];
			for (unsigned int k=0;k < 4;k++) {
				if (amt[k] != 0) bus[(rt >> (16u + k * 4u)) & 0xFu] += (smp * (int64_t)amt[k]) >> 8;
			}
			any = true;
		}
		if (slave || halted) continue;	/* the even channel advances the pair */
		/* advance: the current pitch (CPF bits 31-16) moves 1/64 of the way to the target (PTRX bits
		 * 31-16) every sample, rounded away from the current pitch (measured), then the address */
		uint32_t pitch = r[VR_CPF] >> 16u;
		{
			const int32_t dp = (int32_t)(r[VR_PTRX] >> 16u) - (int32_t)pitch;
			pitch = (uint32_t)((int32_t)pitch + ((dp > 0) ? ((dp + 63) >> 6) : -((-dp + 63) >> 6)));
			r[VR_CPF] = (r[VR_CPF] & 0x0000FFFFu) | (pitch << 16u);
		}
		const uint32_t f = frac + pitch, step = f >> 14u;
		r[VR_CPF] = (r[VR_CPF] & ~CPF_FRAC) | (f & CPF_FRAC);
		const uint32_t ls = r[VR_PSST] & 0xFFFFFFu, le = r[VR_DSL] & 0xFFFFFFu;
		const uint32_t bit = 1u << (v & 31u);
		const unsigned int hi = (v >= 32u) ? 1u : 0u;
		/* the cache fetch address (CCCA) runs ahead of the play address by the samples in the cache, and
		 * the loop interrupts come when it passes the half way point and the loop end (as Linux notes) */
		bool stop = false;
		{
			const uint32_t ca = r[VR_CCCA] & 0xFFFFFFu;
			uint32_t nca = (ca + step) & 0xFFFFFFu;
			/* the pending bit is set only with the interrupt enabled (measured); there is no half loop
			 * interrupt (HLIEL/HLIPL do not hold bits on the card) */
			if (nca >= le && ca < le) {
				glob[REG_CLIPL - 0x40 + hi] |= bit & glob[REG_CLIEL - 0x40 + hi];
				nca = ls + (nca - le);
				/* stop on loop end: the channel stops at once, the cached samples unplayed, and
				 * keeps playing the sample at its address (measured) */
				if (glob[REG_SOLEL - 0x40 + hi] & bit) stop = true;
			}
			r[VR_CCCA] = (r[VR_CCCA] & 0xFF000000u) | (nca & 0xFFFFFFu);
		}
		if (stop) {
			r[VR_CPF] |= CPF_STOP;
			continue;
		}
		/* the play address loops the same way */
		uint32_t na = (addr + step) & 0xFFFFFFu;
		if (na >= le && addr < le) na = ls + (na - le);
		e.pos = na;
	}
	for (unsigned int b=0;b < 16;b++) {
		int64_t x = bus[b];
		if (x > 0x7FFFFFFF) x = 0x7FFFFFFF; else if (x < -(int64_t)0x80000000) x = -(int64_t)0x80000000;
		io[b] = (uint32_t)(int32_t)x;
	}
	if (any) update_irq();
}

uint32_t EMU10K1::read(unsigned int off,unsigned int len) {
	const unsigned int dw = off & ~3u, sh = (off & 3u) * 8u;
	const uint32_t lenmask = (len >= 4) ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u);
	uint32_t v;
	switch (dw) {
		case EMU_PTR:	v = ptr; break;
		case EMU_DATA:	v = ptr_read((ptr >> 16u) & 0x7FFu,ptr & 0x3Fu); break;
		case EMU_IPR:	v = read_ipr(); break;
		case EMU_INTE:	v = inte; break;
		case EMU_WC:	v = wall_clock(); break;
		case EMU_HCFG:	v = hcfg; break;
		case 0x18: {
			/* MUDATA (a read takes the byte), MUSTAT, TIMER */
			uint8_t data = 0xFF;
			if (off == EMU_MUDATA) {
				data = uart_rx_pop();
				update_irq();
			}
			const uint8_t stat = (rx_count != 0) ? 0x00u : 0x80u;
			v = data | ((uint32_t)stat << 8u) | ((uint32_t)timer << 16u);
			break;
		}
		case 0x1C:
			v = ac97[(ac97_addr & 0x7Eu) / 2u] | ((uint32_t)(0x80u | ac97_addr) << 16u);
			break;
		default:
			v = 0xFFFFFFFFu;
			break;
	}
	return (v >> sh) & lenmask;
}

void EMU10K1::write(unsigned int off,unsigned int len,uint32_t v) {
	const unsigned int dw = off & ~3u, sh = (off & 3u) * 8u;
	const uint32_t lenmask = (len >= 4) ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u);
	const uint32_t m = lenmask << sh;
	v = (v & lenmask) << sh;
	switch (dw) {
		case EMU_PTR:
			ptr = (ptr & ~m) | (v & m);
			break;
		case EMU_DATA: {
			const unsigned int reg = (ptr >> 16u) & 0x7FFu, chn = ptr & 0x3Fu;
			uint32_t d = v;
			if (m != 0xFFFFFFFFu) {
				d = (ptr_read(reg,chn) & ~m) | (v & m);
				/* write 1 to clear registers: only the bytes written count */
				if (reg == REG_CLIPL || reg == REG_CLIPH || reg == REG_HLIPL || reg == REG_HLIPH) d = v & m;
			}
			ptr_write(reg,chn,d);
			break;
		}
		case EMU_IPR:
			ipr &= ~(v & m);
			if (v & m & IPR_CHANNELLOOP) {
				/* clears the loop and half loop interrupts of the channel number written */
				const unsigned int c = v & IPR_CHANNELNUMBERMASK;
				const uint32_t bit = ~(1u << (c & 31u));
				glob[((c >= 32u) ? REG_CLIPH : REG_CLIPL) - 0x40] &= bit;
				glob[((c >= 32u) ? REG_HLIPH : REG_HLIPL) - 0x40] &= bit;
			}
			update_irq();
			break;
		case EMU_INTE: {
			const uint32_t old = inte;
			inte = (inte & ~m) | (v & m);
			midi_int_enable(inte & ~old);
			legacy_update();
			update_timer();
			update_irq();
			break;
		}
		case EMU_WC:
			break;
		case EMU_HCFG:
			/* the legacy event fields are read only, the event bit write 1 to clear */
			hcfg = (hcfg & ~(m & ~HCFG_LEGACYMASK)) | (v & m & ~HCFG_LEGACYMASK);
			if (v & m & HCFG_LEGACYINT) hcfg &= ~HCFG_LEGACYMASK;
			break;
		case 0x18:
			if (m & 0x000000FFu) {		/* MUDATA */
				if (uart_mode) MIDI_RawOutByte((uint8_t)v);
				if (inte & INTE_MIDITXENABLE) ipr |= IPR_MIDITRANSBUFEMPTY;	/* sent at once */
				update_irq();
			}
			if (m & 0x0000FF00u) {		/* MUCMD */
				uart_command((uint8_t)(v >> 8u));
				if (inte & INTE_MIDITXENABLE) ipr |= IPR_MIDITRANSBUFEMPTY;
				update_irq();
			}
			if (m & 0xFFFF0000u) {		/* TIMER */
				const uint32_t t = (((uint32_t)timer << 16u) & ~m) | (v & m);
				timer = (uint16_t)((t >> 16u) & 0x3FFu);
			}
			break;
		case 0x1C:
			if (m & 0x00FF0000u) ac97_addr = (uint8_t)((v >> 16u) & 0x7Fu);
			if (m & 0x0000FFFFu) {
				const uint16_t old = ac97[(ac97_addr & 0x7Eu) / 2u];
				const uint16_t d = (uint16_t)((old & ~m) | (v & m & 0xFFFFu));
				ac97_write(ac97_addr,d);
			}
			break;
		default:
			break;
	}
}

/* the PCI configuration space */
class PCI_EMU10K1_Device : public PCI_Device {
public:
	PCI_EMU10K1_Device(uint16_t iobase,unsigned int irq) : PCI_Device(0x1102,0x0002) {
		config[0x08] = 0x07;			/* revision */
		config[0x09] = 0x00;			/* class 040100h: multimedia audio */
		config[0x0A] = 0x01;
		config[0x0B] = 0x04;
		config[0x0E] = 0x00;			/* header type: single function */
		host_writew(config+0x04,0x0005);	/* I/O space and bus master enabled, as a BIOS leaves it */
		host_writew(config+0x06,0x0290);	/* capabilities list, fast back-to-back, DEVSEL medium */
		host_writew(config_writemask+0x04,0x0105); /* I/O, bus master, SERR# enable */
		config_writemask[0x0D] = 0xF8;		/* latency timer */
		host_writed(config+0x10,(uint32_t)iobase | 0x01u); /* BAR0: 32 bytes of I/O space */
		host_writed(config_writemask+0x10,0x0000FFE0u);
		host_writew(config+0x2C,0x1102);	/* subsystem vendor */
		host_writew(config+0x2E,0x8061);	/* subsystem */
		config[0x34] = 0xDC;
		config[0x3C] = (uint8_t)irq;		/* interrupt line, as the BIOS routed INTA# */
		config_writemask[0x3C] = 0x0F;
		config[0x3D] = 0x01;			/* INTA# */
		config[0x3E] = 0x02;			/* Min_Gnt */
		config[0x3F] = 0x14;			/* Max_Lat */
		config[0xDC] = 0x01;			/* capability: power management 1.1, D1 and D2 */
		config[0xDD] = 0x00;
		host_writew(config+0xDE,0x0622);
		host_writew(config+0xE0,0x0000);	/* PMCSR: D0 */
		config_writemask[0xE0] = 0x03;
	}
	bool config_saved_elsewhere() const override { return true; } /* with the card's own state */
	void config_written(uint8_t regnum,Bitu iolen) override {
		(void)regnum; (void)iolen;
		if (emu10k1 == NULL) return;
		const uint16_t nb = (uint16_t)(host_readd(config+0x10) & 0xFFE0u);
		const bool io = (config[0x04] & 0x01) != 0;
		if (nb != emu10k1->base || io != emu10k1->io_enabled) {
			emu10k1->base = nb;
			emu10k1->io_enabled = io;
			emu10k1->install_io();
		}
	}
};

static PCI_EMU10K1_Device *emu10k1_pci = NULL;	/* the bus owns it (and deletes it at power-on) */

static void EMU10K1_Destroy(void) {
	emu10k1_pci = NULL;
	if (emu10k1 != NULL) {
		delete emu10k1;
		emu10k1 = NULL;
	}
}

/* power-on: the PCI bus emulation has just been reset and has deleted its devices, the card goes back on
 * it */
static void EMU10K1_OnPowerOn(Section *sec) {
	(void)sec;
	EMU10K1_Destroy();

	Section_prop *section = static_cast<Section_prop*>(control->GetSection("sblive"));
	if (section == NULL || IS_PC98_ARCH || control->opt_silent) return;
	if (std::string(section->Get_string("type")) != "sblive") return;
	if (!has_pcibus_enable()) {
		LOG_MSG("SB Live!: needs the PCI bus ([dosbox] enable pci bus=true)");
		return;
	}
	const uint16_t iobase = (uint16_t)(section->Get_hex("iobase") & 0xFFE0u);
	const unsigned int irq = (unsigned int)section->Get_int("irq");

	PCI_EMU10K1_Device *pci = new PCI_EMU10K1_Device(iobase,irq);
	/* a slot of its own, so that the cards registered later (the S3, the Voodoo) keep the slots they
	 * have without it: Windows 98 sees a card in another slot as new hardware and installs it again */
	if (RegisterPCIDevice(pci,0,12) < 0) {
		delete pci;
		return;
	}
	emu10k1 = new EMU10K1(iobase,irq);
	emu10k1_pci = pci;
	emu10k1->rec_source = MIC_SourceFromString(section->Get_string("recording source"));
	LOG_MSG("SB Live!: EMU10K1 at I/O %04Xh IRQ %u",iobase,irq);
}

/* hardware reset: the chip goes back to its power-on register values */
static void EMU10K1_OnReset(Section *sec) {
	(void)sec;
	if (emu10k1 != NULL) emu10k1->reset();
}

static void EMU10K1_ShutDown(Section *sec) {
	(void)sec;
	EMU10K1_Destroy();
}

/* the recording source can change at any time, the rest of the settings at power on */
static void EMU10K1_OnPropChange(Section *sec) {
	if (emu10k1 != NULL) emu10k1->rec_source = MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source"));
}

void EMU10K1_Init() {
	control->GetSection("sblive")->onpropchange.push_back(&EMU10K1_OnPropChange);
	AddExitFunction(AddExitFunctionFuncPair(EMU10K1_ShutDown),true);
	AddVMEventFunction(VM_EVENT_POWERON,AddVMEventFunctionFuncPair(EMU10K1_OnPowerOn));
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(EMU10K1_OnReset));
}

/* save states: a record appended to the mixer component after the older sound devices, a tag and the
 * length, then the card's state (none without the card). The PCI configuration space goes in it too: the
 * PCI bus emulation does not save it. The decoded microcode, the I/O handlers and the interval timer event
 * are rebuilt from the registers. The layout is the raw structs of this build, as for the GUS, so a
 * record of another length (another version) is not loaded. */
static const uint32_t EMU10K1_STATE_VERSION = 4;	/* 2: play address and cache lead, 3: CVCF ramp and filter, 4: no held fetch */

/* the card's state, in one direction or the other: S is EMU10K1_Out or EMU10K1_In */
template <class S> static void emu_state(S &s,EMU10K1 &e,unsigned char *config) {
	uint32_t ver = EMU10K1_STATE_VERSION;
	s(&ver,sizeof(ver));
	s(config,256);
	s(&e.ptr,sizeof(e.ptr)); s(&e.ipr,sizeof(e.ipr)); s(&e.inte,sizeof(e.inte)); s(&e.hcfg,sizeof(e.hcfg));
	s(&e.timer,sizeof(e.timer)); s(&e.ac97_addr,sizeof(e.ac97_addr)); s(e.ac97,sizeof(e.ac97));
	s(e.chreg,sizeof(e.chreg)); s(e.vs,sizeof(e.vs));
	s(&e.cap_adc,sizeof(e.cap_adc)); s(&e.cap_mic,sizeof(e.cap_mic)); s(&e.cap_fx,sizeof(e.cap_fx));
	s(&e.rec_tone,sizeof(e.rec_tone)); s(&e.rec_hiss,sizeof(e.rec_hiss));
	s(e.glob,sizeof(e.glob)); s(e.dsp,sizeof(e.dsp));
	s(&e.uart_mode,sizeof(e.uart_mode)); s(e.rx_fifo,sizeof(e.rx_fifo)); s(&e.rx_count,sizeof(e.rx_count));
	s(&e.wc_base,sizeof(e.wc_base));
	s(e.io,sizeof(e.io)); s(&e.acc,sizeof(e.acc)); s(&e.ccr,sizeof(e.ccr)); s(&e.dbac,sizeof(e.dbac));
	s(&e.noise,sizeof(e.noise));
	s(e.itram,sizeof(e.itram));
	s(&e.irq_raised,sizeof(e.irq_raised));
}
struct EMU10K1_Out {
	std::string d;
	void operator()(const void *p,size_t n) { d.append(static_cast<const char*>(p),n); }
};
struct EMU10K1_In {
	const char *p;
	void operator()(void *q,size_t n) { memcpy(q,p,n); p += n; }
};

void POD_Save_EMU10K1(std::ostream& stream) {
	char name[8] = "SBLIVE";
	EMU10K1_Out o;
	if (emu10k1 != NULL && emu10k1_pci != NULL) emu_state(o,*emu10k1,emu10k1_pci->config);
	const uint32_t len = (uint32_t)o.d.size();
	stream.write(name,sizeof(name));
	stream.write(reinterpret_cast<const char*>(&len),sizeof(len));
	stream.write(o.d.data(),(std::streamsize)len);
}

void POD_Load_EMU10K1(std::istream& stream) {
	char name[8] = {0};
	uint32_t len = 0;
	stream.read(name,sizeof(name));
	stream.read(reinterpret_cast<char*>(&len),sizeof(len));
	if (!stream || strncmp(name,"SBLIVE",sizeof(name)) != 0 || len > (16u << 20)) {
		stream.clear();	/* a state saved before this record: the card stays as it is */
		return;
	}
	std::string data(len,'\0');
	if (len) stream.read(&data[0],(std::streamsize)len);
	if (!stream) { stream.clear(); return; }
	EMU10K1 *e = emu10k1;
	if (e == NULL || emu10k1_pci == NULL) {
		if (len) LOG_MSG("SB Live!: the save state has the card's state, but the card is not enabled");
		return;
	}
	if (len == 0) {
		LOG_MSG("SB Live!: the save state was made without the card; it stays as it is");
		return;
	}
	EMU10K1_Out size;
	emu_state(size,*e,emu10k1_pci->config);
	uint32_t ver = 0;
	if (len >= sizeof(ver)) memcpy(&ver,data.data(),sizeof(ver));
	if (len != size.d.size() || ver != EMU10K1_STATE_VERSION) {
		LOG_MSG("SB Live!: the save state's card state is from another version, not loaded");
		return;
	}
	EMU10K1_In in = { data.data() };
	emu_state(in,*e,emu10k1_pci->config);

	for (unsigned int i=0;i < 512;i++) e->dsp_decode(i);
	e->tank_dirty = true;
	e->base = (uint16_t)(host_readd(emu10k1_pci->config+0x10) & 0xFFE0u);
	e->io_enabled = (emu10k1_pci->config[0x04] & 0x01) != 0;
	e->install_io();
	e->legacy_update();
	e->midi_int_enable(0);	/* older states have the MIDI bits of IPR set always */
	PIC_RestoreIRQLine(e->irq,PIC_LINE_EMU10K1,e->irq_raised);
	/* irq_raised is as saved: the PIC restores its own request lines. The timer event is started by
	 * EMU10K1_RestoreEvents(). */
	e->timer_running = false;
}

/* after a save state load (the PIC's restore calls it): the interval timer event is not in the PIC's
 * table of saved events */
void EMU10K1_RestoreEvents(void) {
	if (emu10k1 == NULL) return;
	PIC_RemoveEvents(EMU10K1_TimerEvent);
	emu10k1->timer_running = false;
	emu10k1->update_timer();
	emu10k1->loop_schedule();
}

static void EMU10K1_Snoop(Bitu port,Bitu iolen,bool write) {
	if (emu10k1 != NULL) emu10k1->legacy_capture(port,iolen,write);
}

void EMU10K1::legacy_capture(Bitu port,Bitu iolen,bool write) {
	static const uint16_t sbbase[4] = { 0x220, 0x240, 0x260, 0x280 };
	static const uint16_t mpubase[4] = { 0x300, 0x310, 0x320, 0x330 };
	uint32_t fn;
	if ((inte & INTE_MPUENABLE) && port >= mpubase[(inte >> 28u) & 3u] && port <= mpubase[(inte >> 28u) & 3u] + 1u) fn = 0;
	else if ((inte & INTE_VSBENABLE) && port >= sbbase[inte >> 30u] && port <= sbbase[inte >> 30u] + 0xFu) fn = 2;
	else if ((inte & INTE_ADLIBENABLE) && port >= 0x388 && port <= 0x38B) fn = 3;
	else if ((inte & INTE_MASTERPICENABLE) && (port == 0x20 || port == 0x21)) fn = 4;
	else if ((inte & INTE_MASTERDMAENABLE) && port <= 0x0F) fn = 5;
	else if ((inte & INTE_SLAVEDMAENABLE) && port >= 0xC0 && port <= 0xDF) fn = 7;
	else if ((inte & INTE_SLAVEPICENABLE) && (port == 0xA0 || port == 0xA1)) fn = 6;
	else return;
	if (hcfg & HCFG_LEGACYINT) return;
	hcfg = (hcfg & ~HCFG_LEGACYMASK) | (fn << 29u) | (((uint32_t)port & 0x1Fu) << 24u) |
		(write ? HCFG_LEGACYWRITE : 0u) | (iolen >= 2u ? HCFG_LEGACYWORD : 0u) | HCFG_LEGACYINT;
	if (emu10k1_pci != NULL && (emu10k1_pci->config[0x05] & 0x01u)) KEYBOARD_PCI_SERR();	/* SERR# */
}
