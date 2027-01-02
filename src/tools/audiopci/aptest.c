/* APTEST: Ensoniq AudioPCI test under DOS, for DOSBox-X's [audiopci] type=es1370, es1371 and es1373.
 *
 *   - PCI BIOS (INT 1Ah B101h, B102h) finds vendor 1274h device 5000h (ES1370) or 1371h (ES1371,
 *     revision 02h; ES1373, revision 04h); BAR0 and the interrupt line are read through configuration
 *     mechanism #1 (CF8h/CFCh)
 *   - power-on register values: control 00000001h (ES1371/ES1373: FC0F0000h, status 7FFFFEC0h or
 *     7F080EC0h), legacy status (18h) low word F801h
 *   - ES1371/ES1373: the sample rate converter is set up as Linux's es1371 driver does (RAM cleared,
 *     DAC2 and ADC rates 22050 Hz, unity volumes), and through the AC'97 codec the master and PCM out
 *     volumes are set to 0 dB; the codec's vendor ID (7Ch) must read 414Bh
 *   - DAC2 plays a looping 16 bit stereo buffer at 22050 Hz (PCLKDIV 62): left 93 and right 46 sine
 *     cycles per 2048 sample frames (about 1001 and 495 Hz), with an interrupt every 1024 frames
 *   - the ADC records 8 bit mono at the same rate into a buffer filled with 55h, with an interrupt every
 *     4096 frames; it must become 80h (silence)
 *   - "aptest tone" and "aptest tone16", with [audiopci] recording source=1khz tone: the recording, 8 bit mono
 *     or 16 bit stereo, must be 1 kHz at half the full volume without noise. ES1371/ES1373: at first silence,
 *     as the record gain of the codec is muted
 *   - with the DOSBox-X integration device (port 28h) the playback is captured to a WAV file, which
 *     apcitest.py checks
 *   - "aptest mixer", ES1370 with recording source=1khz tone: the AK4531 mixer. DAC1 and DAC2 play all the time while
 *     the volumes, switches and the reset of the mixer change in steps of STEP_TICKS; apcitest.py checks the levels in the
 *     WAV file. The recording is checked here.
 *   - "aptest loop", with recording source=1khz tone: the ADC records what the DACs play. DAC2 plays 133 and 46 cycles
 *     per 2048 frames, DAC1 another tone at three rates, and the steps of loop70 (ES1370) or loop71 (ES1371/ES1373)
 *     change the mixer or the codec. The levels of all tones and of the rest are checked here.
 *
 * Writes APTEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 aptest.c (386 instructions for the 32 bit I/O)
 * Run: aptest [tone | tone16 | mixer | loop] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <conio.h>
#include <dos.h>
#include <malloc.h>

#define FRAMES		2048u
#define ADC_BYTES	4096u

/* 32 bit port I/O, which the 16 bit C library does not have */
unsigned long inpd(unsigned port);
#pragma aux inpd = "in eax,dx" "mov edx,eax" "shr edx,16" parm [dx] value [dx ax] modify exact [ax dx]
void outpd(unsigned port,unsigned long v);
#pragma aux outpd = "shl ecx,16" "mov cx,ax" "mov eax,ecx" "out dx,eax" parm [dx] [cx ax] modify exact [ax cx]

static FILE *lg;
static unsigned base;
static volatile unsigned dac2_irqs, adc_irqs, other_irqs;
static volatile unsigned long last_status;

static unsigned long cfg_read(unsigned bus,unsigned devfn,unsigned reg) {
	outpd(0xCF8,0x80000000UL | ((unsigned long)bus << 16) | ((unsigned long)devfn << 8) | (reg & 0xFC));
	return inpd(0xCFC);
}

static long now(void) {
	struct dostime_t t;
	_dos_gettime(&t);
	return (((long)t.hour * 60L + t.minute) * 60L + t.second) * 100L + t.hsecond;
}

static long since(long start) {
	long d = now() - start;
	if (d < 0) d += 24L * 60L * 60L * 100L;
	return d;
}

static unsigned long phys(void far *p) {
	return ((unsigned long)FP_SEG(p) << 4) + FP_OFF(p);
}

/* DOSBox-X integration device: write a register */
static void ig_write(unsigned long reg,unsigned long val) {
	int i;
	outp(0x2A,0x00);			/* reset latch */
	for (i = 0; i < 4; i++) outp(0x28,(unsigned)(reg >> (i * 8)) & 0xFF);
	for (i = 0; i < 4; i++) outp(0x29,(unsigned)(val >> (i * 8)) & 0xFF);
}

static void capture_wave_toggle(void) {
	ig_write(0x00C54010UL,4);
}

static int irq_line;
static int ac97;	/* ES1371/ES1373 */

/* ES1371 sample rate converter RAM */
static void src_wait(void) {
	unsigned i;
	for (i = 0; i < 10000u; i++) if (!(inpd(base + 0x10) & 0x00800000UL)) break;
}

static unsigned src_read(unsigned reg) {
	unsigned long keep;
	src_wait();
	keep = inpd(base + 0x10) & 0x00780000UL;	/* SRC_DISABLE, DIS_P1/P2/REC */
	outpd(base + 0x10,keep | ((unsigned long)reg << 25));
	src_wait();
	return (unsigned)(inpd(base + 0x10) & 0xFFFFUL);
}

static void src_write(unsigned reg,unsigned val) {
	unsigned long keep;
	src_wait();
	keep = inpd(base + 0x10) & 0x00780000UL;
	outpd(base + 0x10,keep | ((unsigned long)reg << 25) | 0x01000000UL | val);
}

/* AC'97 codec through 14h */
static void codec_write(unsigned reg,unsigned val) {
	unsigned i;
	for (i = 0; i < 10000u; i++) if (!(inpd(base + 0x14) & 0x40000000UL)) break;
	outpd(base + 0x14,((unsigned long)reg << 16) | val);
}

static unsigned codec_read(unsigned reg) {
	unsigned i;
	unsigned long v = 0;
	for (i = 0; i < 10000u; i++) if (!(inpd(base + 0x14) & 0x40000000UL)) break;
	outpd(base + 0x14,0x00800000UL | ((unsigned long)reg << 16));
	for (i = 0; i < 10000u; i++) if ((v = inpd(base + 0x14)) & 0x80000000UL) break;
	return (v & 0x80000000UL) ? (unsigned)(v & 0xFFFFUL) : 0xFFFFu;
}

/* rates as Linux's es1371 driver programs them */
static void src_dac_rate(unsigned reg,unsigned long rate) {
	unsigned long freq = ((rate << 15) + 1500UL) / 3000UL;
	src_write(reg + 1u,(src_read(reg + 1u) & 0x00FFu) | (unsigned)((freq >> 5) & 0xFC00UL));
	src_write(reg + 3u,(unsigned)(freq & 0x7FFFUL));
}

static void src_adc_rate(unsigned long rate) {
	unsigned n = (unsigned)(rate / 3000UL), truncm;
	unsigned long freq;
	if ((1u << n) & ((1u << 15) | (1u << 13) | (1u << 11) | (1u << 9))) n--;
	truncm = (21u * n - 1u) | 1u;
	freq = ((48000UL << 15) / rate) * n;
	if (truncm > 119u) truncm = 119u;
	src_write(0x78,0x8000u | (((119u - truncm) >> 1) << 9) | (n << 4));
	src_write(0x79,(src_read(0x79) & 0x00FFu) | (unsigned)((freq >> 5) & 0xFC00UL));
	src_write(0x7B,(unsigned)(freq & 0x7FFFUL));
	src_write(0x6C,n << 8);
	src_write(0x6D,n << 8);
}

/* AK4531 codec of the ES1370 through 10h */
static void ak(unsigned reg,unsigned val) {
	outpw(base + 0x10,(reg << 8) | val);
}

/* out of the reset, both DACs at 0 dB on their own sides, recording from the microphone at 0 dB */
static void ak_setup(void) {
	ak(0x16,0x00); ak(0x16,0x03); ak(0x17,0x00);
	ak(0x00,0x00); ak(0x01,0x00);			/* master 0 dB */
	ak(0x02,0x06); ak(0x03,0x06);			/* voice (DAC2) 0 dB */
	ak(0x04,0x06); ak(0x05,0x06);			/* FM (DAC1) 0 dB */
	ak(0x10,0x60); ak(0x11,0x0C);
	ak(0x19,0x01);					/* with the 30 dB amplifier */
	ak(0x0E,0x06); ak(0x12,0x01); ak(0x13,0x01);
}

static void ticks(unsigned n) {
	volatile unsigned long far *bios = (volatile unsigned long far *)MK_FP(0x40,0x6C);
	const unsigned long start = *bios;
	while (*bios - start < n);
}

/* The steps of the playback part, a list of register and value; 0FFh ends a step. Every step takes STEP_TICKS timer
 * ticks. MIXER_STEPS in apcitest.py has the levels to expect. */
#define STEP_TICKS	4
#define END		0xFF
static const unsigned char steps[] = {
	END,						/* as ak_setup() leaves it */
	0x10,0x00, END,					/* FM switches off */
	0x10,0x40, 0x11,0x04, END,			/* FM left, voice right */
	0x10,0x60, 0x11,0x0C, 0x00,0x03, 0x01,0x0A, END,	/* master -6 and -20 dB */
	0x00,0x00, 0x01,0x1F, END,			/* 0 and -62 dB */
	0x01,0x00, 0x02,0x03, 0x03,0x00, END,		/* voice +6 and +12 dB */
	0x02,0x0B, 0x03,0x1F, 0x04,0x10, 0x05,0x06, END,	/* voice -10 and -50 dB, FM -20 and 0 dB */
	0x02,0x06, 0x03,0x06, 0x04,0x06, 0x00,0x80, END,	/* master left muted */
	0x00,0x00, 0x03,0x86, 0x04,0x86, END,		/* voice right and FM left muted */
	0x03,0x06, 0x04,0x06, 0x16,0x01, END,		/* powered down */
	0x16,0x03, END,					/* and up: as before */
	0x16,0x02, 0x00,0x00, 0x01,0x00, END,		/* reset: silent, writes ignored */
	0x16,0x03, 0x02,0x06, 0x03,0x06, 0x11,0x0C, END,	/* still silent, the master is muted */
	0x00,0x00, 0x01,0x00, END			/* DAC2 only */
};

/* level of the 1 kHz tone on both sides of the newest 441 frames of a 16 bit stereo recording at 22050 Hz */
static void rec_level(const short far *adc,double amp[2]) {
	const unsigned frames = ADC_BYTES / 4u, n = 441u;
	unsigned pos, i, s;
	outpd(base + 0x0C,0x0D);
	pos = (unsigned)(inpd(base + 0x34) >> 16);
	for (s = 0; s < 2; s++) {
		double re = 0, im = 0;
		for (i = 0; i < n; i++) {
			const double w = 2.0 * 3.14159265358979 * 1000.0 * i / 22050.0;
			const double x = adc[((pos + frames - n - 8u + i) % frames) * 2u + s] / 32768.0;
			re += x * cos(w); im += x * sin(w);
		}
		amp[s] = sqrt(re * re + im * im) * 2.0 / n;
	}
}

/* the settings of the input mixer, the levels they give, for a source with 0.5 on both sides */
struct rec_step { const char *what; unsigned char w[16]; double l,r; };
static const struct rec_step rec_steps[] = {
	{ "microphone 0 dB",		{ END }, 0.5, 0.5 },
	{ "microphone -10 dB",		{ 0x0E,0x0B, END }, 0.15811, 0.15811 },
	{ "microphone muted",		{ 0x0E,0x86, END }, 0, 0 },
	{ "past its volume",		{ 0x14,0x80, END }, 0.5, 0 },
	{ "microphone left only",	{ 0x14,0x00, 0x0E,0x06, 0x13,0x00, END }, 0.5, 0 },
	{ "without the amplifier",	{ 0x19,0x00, 0x13,0x01, END }, 0.015811, 0.015811 },
	{ "line muted",			{ 0x12,0x10, 0x13,0x08, END }, 0, 0 },
	{ "line 0 and -20 dB",		{ 0x08,0x06, 0x09,0x10, END }, 0.5, 0.05 },
	{ "line, sides exchanged",	{ 0x12,0x08, 0x13,0x10, END }, 0.05, 0.5 },
	{ "AINL/AINR pins",		{ 0x18,0x01, END }, 0, 0 },
	{ "input mixer again",		{ 0x18,0x00, END }, 0.05, 0.5 },
	{ "powered down",		{ 0x16,0x01, END }, 0, 0 },
	{ "reset",			{ 0x16,0x03, 0x16,0x02, 0x16,0x03, END }, 0, 0 }
};

static int near_level(double v,double want) {
	return want == 0 ? v < 0.0001 : fabs(v - want) < want * 0.02;
}

/* "aptest loop": the ADC records what the DACs play, see loop_steps */
#define LOOP_BYTES	16384u		/* 4096 frames of 16 bit stereo */
#define LOOP_FRAMES	(LOOP_BYTES / 4u)

static short loop_copy[LOOP_FRAMES][2];

/* The recording must have the tones of DAC2 (left, right) and DAC1 (both sides), and the 1 kHz of the recording source,
 * with these amplitudes on the left and right side, and nothing else. dac1 is the rate of DAC1. */
struct loop_step { const char *what; unsigned char w[16]; unsigned long dac1; double a[4][2]; double rest; };
static const struct loop_step loop70[] = {
	{ "nothing",		{ 0x12,0x00, 0x13,0x00, END }, 22050, { {0,0},{0,0},{0,0},{0,0} }, 1 },
	{ "DAC2",		{ 0x14,0x04, 0x15,0x04, END }, 22050, { {6000,0},{0,6000},{0,0},{0,0} }, 2 },
	{ "DAC2, master muted",	{ 0x00,0x80, 0x01,0x80, 0x11,0x00, END }, 22050, { {6000,0},{0,6000},{0,0},{0,0} }, 2 },
	{ "DAC2 -6 and -20 dB",	{ 0x02,0x09, 0x03,0x10, END }, 22050, { {3007.1,0},{0,600},{0,0},{0,0} }, 2 },
	{ "DAC1",		{ 0x14,0x00, 0x15,0x00, 0x12,0x40, 0x13,0x20, END }, 22050, { {0,0},{0,0},{6000,6000},{0,0} }, 4 },
	{ "DAC1 at 44100 Hz",	{ END }, 44100, { {0,0},{0,0},{6000,6000},{0,0} }, 400 },
	{ "DAC1 at 11025 Hz",	{ END }, 11025, { {0,0},{0,0},{6000,6000},{0,0} }, 400 },
	{ "all, microphone",	{ 0x02,0x06, 0x03,0x06, 0x12,0x41, 0x13,0x21, 0x14,0x04, 0x15,0x04, END }, 22050,
		{ {6000,0},{0,6000},{6000,6000},{16384,16384} }, 6 },
	{ "powered down",	{ 0x16,0x01, END }, 22050, { {0,0},{0,0},{0,0},{0,0} }, 1 },
	{ NULL }
};
/* here the list is register, high byte, low byte */
static const struct loop_step loop71[] = {
	/* the recording source has 16384 at the line input, and is 30 dB lower at the microphone input (boost: 0Eh bit 6).
	 * The rest is the 0.001 % difference of the source's frequency. */
	{ "line input",		{ 0x1A,0x04,0x04, 0x1C,0x00,0x00, END }, 22050, { {0,0},{0,0},{0,0},{16384,16384} }, 50 },
	{ "microphone",		{ 0x1A,0x00,0x00, END }, 22050, { {0,0},{0,0},{0,0},{518.1,518.1} }, 2 },
	{ "microphone, boost and 15 dB",{ 0x0E,0x80,0x48, 0x1C,0x0A,0x0A, END }, 22050, { {0,0},{0,0},{0,0},{29135,29135} }, 90 },
	{ "stereo mix",		{ 0x1A,0x05,0x05, 0x1C,0x00,0x00, END }, 22050, { {6000,0},{0,6000},{6000,6000},{0,0} }, 400 },
	{ "master muted",	{ 0x02,0x80,0x00, END }, 22050, { {6000,0},{0,6000},{6000,6000},{0,0} }, 400 },
	{ "PCM out -6 dB",	{ 0x18,0x0C,0x0C, END }, 22050, { {3007.1,0},{0,3007.1},{3007.1,3007.1},{0,0} }, 200 },
	{ "record gain 6 dB",	{ 0x1C,0x04,0x04, END }, 22050, { {6000,0},{0,6000},{6000,6000},{0,0} }, 400 },
	{ "mono mix",		{ 0x1A,0x06,0x06, 0x1C,0x00,0x00, 0x18,0x08,0x08, END }, 22050, { {3000,3000},{3000,3000},{6000,6000},{0,0} }, 400 },
	{ "left mix, right line",{ 0x1A,0x05,0x04, END }, 22050, { {6000,0},{0,0},{6000,0},{0,16384} }, 400 },
	{ "record gain muted",	{ 0x1A,0x05,0x05, 0x1C,0x80,0x00, END }, 22050, { {0,0},{0,0},{0,0},{0,0} }, 1 },
	{ NULL }
};

static int loop_test(const short far *adc) {
	const struct loop_step *l = ac97 ? loop71 : loop70;
	const unsigned long on = inpd(base + 0x00), adcen = 0x10UL;
	int ok = 1;

	if (!ac97) ak_setup();
	for (; l->what != NULL; l++) {
		unsigned k, i, s, pos, bad = 0;
		double f[4], rest[2];

		if (!ac97) for (k = 0; l->w[k] != END; k += 2) ak(l->w[k],l->w[k + 1]);
		else for (k = 0; l->w[k] != END; k += 3) codec_write(l->w[k],((unsigned)l->w[k + 1] << 8) | l->w[k + 2]);
		if (!ac97) outpd(base + 0x00,(on & ~0x3000UL) | (l->dac1 == 44100UL ? 0x3000UL : l->dac1 == 22050UL ? 0x2000UL : 0x1000UL));
		ticks(6);
		outpd(base + 0x00,inpd(base + 0x00) & ~adcen);
		outpd(base + 0x0C,0x0D);
		pos = (unsigned)(inpd(base + 0x34) >> 16);
		for (i = 0; i < LOOP_FRAMES; i++) for (s = 0; s < 2; s++) loop_copy[i][s] = adc[((pos + i) % LOOP_FRAMES) * 2u + s];
		outpd(base + 0x00,inpd(base + 0x00) | adcen);
		f[0] = 133.0 / 2048.0; f[1] = 46.0 / 2048.0; f[2] = 201.0 / 2048.0 * l->dac1 / 22050.0; f[3] = 1000.0 / 22050.0;
		fprintf(lg,"%s:",l->what);
		for (s = 0; s < 2; s++) {
			double c[4], d[4], e = 0, w = 0;
			unsigned pass;
			/* the tones are not orthogonal in 4096 frames: a window, and subtract them one after the other, some times */
			for (k = 0; k < 4; k++) c[k] = d[k] = 0;
			for (pass = 0; pass < 3; pass++) for (k = 0; k < 4; k++) {
				double re = 0, im = 0, win = 0, hann;
				static double cs[4], sn[4];
				unsigned q;
				double cq[4], sq[4], t;
				for (q = 0; q < 4; q++) { cs[q] = cos(2 * 3.14159265358979 * f[q]); sn[q] = sin(2 * 3.14159265358979 * f[q]); cq[q] = 1; sq[q] = 0; }
				for (i = 0; i < LOOP_FRAMES; i++) {
					double x = loop_copy[i][s];
					hann = 0.5 - 0.5 * cos(2 * 3.14159265358979 * i / LOOP_FRAMES);
					for (q = 0; q < 4; q++) if (q != k) x -= c[q] * cq[q] + d[q] * sq[q];
					re += x * cq[k] * hann; im += x * sq[k] * hann; win += hann;
					if (pass == 2 && k == 3) { x -= c[k] * cq[k] + d[k] * sq[k]; e += x * x; if (fabs(x) > w) w = fabs(x); }
					for (q = 0; q < 4; q++) { t = cq[q] * cs[q] - sq[q] * sn[q]; sq[q] = sq[q] * cs[q] + cq[q] * sn[q]; cq[q] = t; }
				}
				c[k] = 2 * re / win; d[k] = 2 * im / win;
			}
			for (k = 0; k < 4; k++) {
				const double a = sqrt(c[k] * c[k] + d[k] * d[k]), want = l->a[k][s];
				if (want == 0 ? a > 3 : fabs(a - want) > want * 0.08) bad = 1;
				fprintf(lg," %.0f",a);
			}
			rest[s] = sqrt(e / LOOP_FRAMES);
			if (rest[s] > l->rest) bad = 1;
			fprintf(lg," (rest %.1f, most %.0f)%s",rest[s],w,s ? "" : " |");
		}
		fprintf(lg," %s\n",bad ? "FAIL" : "ok");
		fflush(lg);
		if (bad) ok = 0;
	}
	return ok;
}

static int mixer_test(const short far *adc) {
	unsigned i, k;
	int ok = 1;

	ak_setup();
	ticks(1); capture_wave_toggle();
	for (i = 0; i < sizeof(steps); i++) {
		if (steps[i] != END) { ak(steps[i],steps[i + 1]); i++; }
		else ticks(STEP_TICKS);
	}
	capture_wave_toggle();
	ak_setup();
	for (i = 0; i < sizeof(rec_steps) / sizeof(rec_steps[0]); i++) {
		double amp[2];
		for (k = 0; rec_steps[i].w[k] != END; k += 2) ak(rec_steps[i].w[k],rec_steps[i].w[k + 1]);
		ticks(3);
		rec_level(adc,amp);
		k = near_level(amp[0],rec_steps[i].l) && near_level(amp[1],rec_steps[i].r);
		if (!k) ok = 0;
		fprintf(lg,"%s recording, %s: %.5f %.5f, expected %.5f %.5f\n",k ? "ok  " : "FAIL",
			rec_steps[i].what,amp[0],amp[1],rec_steps[i].l,rec_steps[i].r);
	}
	return ok;
}

static void __interrupt __far apci_irq(void) {
	unsigned long st = inpd(base + 0x04);
	unsigned long sc = inpd(base + 0x20);
	last_status = st;
	if (st & 0x02) { dac2_irqs++; outpd(base + 0x20,sc & ~0x200UL); outpd(base + 0x20,sc); }
	if (st & 0x01) { adc_irqs++; outpd(base + 0x20,sc & ~0x400UL); outpd(base + 0x20,sc); }
	if (!(st & 0x03)) other_irqs++;
	if (irq_line >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* the newest 1764 sample frames (80 cycles of 1 kHz at 22050 Hz) before the frame at pos: the tone must have half the
 * full volume, and what is left without it is noise */
static int check_tone(const unsigned char far *adc,unsigned pos,int wide) {
	const unsigned frames = wide ? ADC_BYTES / 4u : ADC_BYTES, n = wide ? 882u : 1764u;
	double re = 0, im = 0, e = 0, dc = 0, amp, noise;
	unsigned i, differ = 0;
	for (i = 0; i < n; i++) {
		const unsigned f = (pos + frames - n - 8u + i) % frames;
		const double w = 2.0 * 3.14159265358979 * 1000.0 * i / 22050.0;
		const double x = wide ? ((const short far *)adc)[f * 2u] / 32768.0 : ((int)adc[f] - 128) / 128.0;
		if (wide && ((const short far *)adc)[f * 2u] != ((const short far *)adc)[f * 2u + 1u]) differ++;
		re += x * cos(w); im += x * sin(w); e += x * x; dc += x;
	}
	re *= 2.0 / n; im *= 2.0 / n; dc /= n;
	amp = sqrt(re * re + im * im);
	noise = e / n - amp * amp / 2.0 - dc * dc;
	noise = noise > 0 ? sqrt(noise) : 0;
	fprintf(lg,"recording: 1 kHz amplitude %.3f, noise %.5f, %u frames with different sides\n",amp,noise,differ);
	return amp > 0.49 && amp < 0.51 && noise < (wide ? 0.001 : 0.006) && differ == 0;
}

int main(int argc,char **argv) {
	const int loop = argc > 1 && !strcmp(argv[1],"loop"), mixer = loop || (argc > 1 && !strcmp(argv[1],"mixer"));
	const unsigned long adc_size = loop ? LOOP_BYTES : ADC_BYTES;
	const int tone = argc > 1 && !strncmp(argv[1],"tone",4), wide = mixer || (tone && !strcmp(argv[1],"tone16"));
	unsigned silent = 0;
	union REGS r;
	unsigned bus, devfn, i;
	unsigned long v, bar;
	int ok = 1;
	short far *dac;
	unsigned char far *adc;
	void (__interrupt __far *old)(void);
	int vec, mask_port, mask_bit, m1, m2;
	unsigned long cnt2, cnta, fr2, fra;
	long t;

	lg = fopen("APTEST.LOG","w");
	if (lg == NULL) return 2;

	r.x.ax = 0xB101; int86(0x1A,&r,&r);
	if (r.x.cflag || r.h.ah != 0) { fprintf(lg,"no PCI BIOS\nFAILED\n"); fclose(lg); return 1; }
	r.x.ax = 0xB102; r.x.cx = 0x5000; r.x.dx = 0x1274; r.x.si = 0; int86(0x1A,&r,&r);
	if (r.x.cflag || r.h.ah != 0) {
		r.x.ax = 0xB102; r.x.cx = 0x1371; r.x.dx = 0x1274; r.x.si = 0; int86(0x1A,&r,&r);
		ac97 = 1;
	}
	if (r.x.cflag || r.h.ah != 0) { fprintf(lg,"PCI BIOS: no 1274h:5000h or 1274h:1371h (AH=%02xh)\nFAILED\n",r.h.ah); fclose(lg); return 1; }
	bus = r.h.bh; devfn = r.h.bl;
	v = cfg_read(bus,devfn,0x08);
	bar = cfg_read(bus,devfn,0x10);
	irq_line = (int)(cfg_read(bus,devfn,0x3C) & 0xFF);
	fprintf(lg,"%s at bus %u device %u: class/revision %08lxh, BAR0 %08lxh, IRQ %d, subsystem %08lxh\n",
		!ac97 ? "ES1370" : (v & 0xFF) >= 4 ? "ES1373" : "ES1371",
		bus,devfn >> 3,v,bar,irq_line,cfg_read(bus,devfn,0x2C));
	if ((v >> 8) != 0x040100UL || !(bar & 1) || irq_line < 3 || irq_line > 15) ok = 0;
	base = (unsigned)(bar & 0xFFC0);

	v = inpd(base + 0x00);
	fprintf(lg,"control %08lxh, status %08lxh, legacy %08lxh\n",v,inpd(base + 0x04),inpd(base + 0x18));
	if ((inpd(base + 0x18) & 0xFFFFUL) != 0xF801UL) ok = 0;
	if (!ac97 && v != 1UL) ok = 0;
	if (ac97) {
		unsigned reg;
		unsigned long st = inpd(base + 0x04);
		if (v != 0xFC0F0000UL || (st != 0x7FFFFEC0UL && st != 0x7F080EC0UL)) ok = 0;
		/* sample rate converter: disabled while the RAM is set up */
		src_wait();
		outpd(base + 0x10,0x00400000UL);
		for (reg = 0; reg < 0x80u; reg++) src_write(reg,0);
		src_write(0x70,16u << 4); src_write(0x71,16u << 10);	/* DAC1 N, VF.I as Linux */
		src_write(0x74,16u << 4); src_write(0x75,16u << 10);
		src_write(0x7C,1u << 12); src_write(0x7D,1u << 12);	/* unity volumes */
		src_write(0x7E,1u << 12); src_write(0x7F,1u << 12);
		src_adc_rate(22050UL);
		src_dac_rate(0x70,22050UL);
		src_dac_rate(0x74,22050UL);
		src_wait();
		outpd(base + 0x10,0x00000000UL);
		fprintf(lg,"SRC DAC2 VF.I/VF.F %04xh %04xh\n",src_read(0x75),src_read(0x77));
		codec_write(0x00,0);				/* codec reset */
		codec_write(0x02,0x0000);			/* master 0 dB */
		codec_write(0x18,0x0808);			/* PCM out 0 dB */
		fprintf(lg,"AC'97: vendor %04xh %04xh, master %04xh, PCM out %04xh, power %04xh\n",
			codec_read(0x7C),codec_read(0x7E),codec_read(0x02),codec_read(0x18),codec_read(0x26));
		if (codec_read(0x7C) != 0x414Bu || codec_read(0x18) != 0x0808u) ok = 0;
	}

	else ak_setup();

	/* buffers: DAC2 8 KB, ADC 4 KB, not crossing anything that matters (bus master, any address) */
	dac = (short far *)_fmalloc(FRAMES * 4u);
	adc = (unsigned char far *)_fmalloc((unsigned)adc_size);
	if (dac == NULL || adc == NULL) { fprintf(lg,"out of memory\nFAILED\n"); fclose(lg); return 1; }
	for (i = 0; i < FRAMES; i++) {
		dac[i * 2u + 0u] = (short)(12000.0 * sin(2.0 * 3.14159265358979 * (loop ? 133.0 : 93.0) * i / FRAMES));
		dac[i * 2u + 1u] = (short)(12000.0 * sin(2.0 * 3.14159265358979 * 46.0 * i / FRAMES));
	}
	_fmemset(adc,0x55,ADC_BYTES);
	if (mixer) {
		/* DAC1, 16 bit mono at 22050 Hz: 201 cycles in 2048 frames, about 2164 Hz. All tones are quieter, for the +12 dB. */
		short far *dac1 = (short far *)_fmalloc(FRAMES * 2u);
		if ((ac97 && !loop) || dac1 == NULL) { fprintf(lg,"needs an ES1370\nFAILED\n"); fclose(lg); return 1; }
		for (i = 0; i < FRAMES; i++) dac1[i] = (short)(6000.0 * sin(2.0 * 3.14159265358979 * 201.0 * i / FRAMES));
		for (i = 0; i < FRAMES * 2u; i++) dac[i] /= 2;
		outpd(base + 0x0C,0x0C);
		outpd(base + 0x30,phys(dac1));
		outpd(base + 0x34,(FRAMES * 2UL / 4UL) - 1UL);
	}

	/* interrupt */
	vec = irq_line < 8 ? 0x08 + irq_line : 0x70 + irq_line - 8;
	mask_port = irq_line < 8 ? 0x21 : 0xA1;
	mask_bit = 1 << (irq_line & 7);
	old = _dos_getvect(vec);
	m1 = inp(0x21); m2 = inp(0xA1);
	_disable();
	_dos_setvect(vec,apci_irq);
	outp(mask_port,inp(mask_port) & ~mask_bit);
	if (irq_line >= 8) outp(0x21,inp(0x21) & ~0x04);
	_enable();

	/* DAC2 frame: page 0Ch, 38h address, 3Ch size in longwords - 1 (count 0) */
	outpd(base + 0x0C,0x0C);
	outpd(base + 0x38,phys(dac));
	outpd(base + 0x3C,(FRAMES * 4UL / 4UL) - 1UL);
	/* ADC frame: page 0Dh, 30h address, 34h size */
	outpd(base + 0x0C,0x0D);
	outpd(base + 0x30,phys(adc));
	outpd(base + 0x34,(adc_size / 4UL) - 1UL);
	outpd(base + 0x28,FRAMES / 2u - 1u);	/* DAC2: interrupt every 1024 frames */
	outpd(base + 0x2C,ADC_BYTES - 1u);	/* ADC: every 4096 frames, the whole buffer in 8 bit mono */
	/* serial control: DAC2 16 bit stereo (bits 3-2 = 11), ADC 8 bit mono (bits 5-4 = 00) or
	 * 16 bit stereo (11), DAC1 16 bit mono (bits 1-0 = 10) for the mixer test, interrupt enables */
	outpd(base + 0x20,mixer ? 0x0000063EUL : wide ? 0x0000063CUL : 0x0000060CUL);

	if (!mixer) capture_wave_toggle();
	/* control: PCLKDIV 62 (1411200 / 64 = 22050 Hz), DAC2_EN, ADC_EN, CDC_EN, SERR_DISABLE; ES1371/ES1373
	 * (rates from the SRC): DAC2_EN, ADC_EN */
	if (ac97) outpd(base + 0x00,loop ? 0x00000070UL : 0x00000030UL);
	else outpd(base + 0x00,(62UL << 16) | 0x20UL | 0x10UL | 0x02UL | 0x01UL |
		(mixer ? 0x40UL | 0x2000UL : 0UL));		/* DAC1_EN, WTSRSEL 22050 Hz */
	if (loop) { if (!loop_test((const short far *)adc)) ok = 0; }
	else if (mixer && !mixer_test((const short far *)adc)) ok = 0;
	t = now();
	if (tone && ac97) {
		while (since(t) < 100);
		for (i = 0; i < ADC_BYTES; i++) if (adc[i] == (wide ? 0x00 : 0x80)) silent++;
		codec_write(0x1A,0x0404);		/* record the line input */
		codec_write(0x1C,0x0000);		/* record gain 0 dB, not muted */
	}
	while (since(t) < 300);
	cnt2 = inpd(base + 0x28); cnta = inpd(base + 0x2C);
	outpd(base + 0x0C,0x0C); fr2 = inpd(base + 0x3C);
	outpd(base + 0x0C,0x0D); fra = inpd(base + 0x34);
	outpd(base + 0x00,ac97 ? 0x00000000UL : 0x00000001UL);	/* stop */
	if (!mixer) capture_wave_toggle();

	_disable();
	outp(0x21,m1); outp(0xA1,m2);
	_dos_setvect(vec,old);
	_enable();

	fprintf(lg,"3 s: DAC2 interrupts %u, ADC interrupts %u, other %u, last status %08lxh\n",dac2_irqs,adc_irqs,other_irqs,last_status);
	fprintf(lg,"DAC2 sample count %08lxh frame %08lxh, ADC sample count %08lxh frame %08lxh\n",cnt2,fr2,cnta,fra);
	/* 22050 Hz: 64.6 DAC2 interrupts and 16.2 ADC interrupts in 3 s (DOS time has 55 ms steps) */
	if (mixer) {
		fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
		fclose(lg);
		return ok ? 0 : 1;
	}
	if (dac2_irqs < 55 || dac2_irqs > 75) ok = 0;
	if (adc_irqs < 13 || adc_irqs > 19) ok = 0;
	if (tone) {
		if (ac97) {
			fprintf(lg,"record gain muted: %u of %u bytes are silent\n",silent,ADC_BYTES);
			if (silent != ADC_BYTES) ok = 0;
		}
		if (!check_tone(adc,(unsigned)(fra >> 16) * (wide ? 1u : 4u),wide)) ok = 0;
	}
	else {
		for (i = 0; i < ADC_BYTES; i++) if (adc[i] != 0x80) break;
		fprintf(lg,"ADC buffer: %u of %u bytes are 80h\n",i,ADC_BYTES);
		if (i != ADC_BYTES) ok = 0;
	}
	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return ok ? 0 : 1;
}
