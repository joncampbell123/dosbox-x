/* AC97TEST: test of the Intel 82801AA AC'97 audio controller under DOS, for DOSBox-X's [ac97] type=ich.
 *
 *   - the PCI BIOS finds 8086h:2415h; class, BARs and interrupt line are read through CF8h/CFCh
 *   - registers after a cold reset: channel status 0001h, codec ready, volumes, vendor ID; the codec access
 *     semaphore; the DAC rate is fixed without VRA (variable rate audio) and settable with it
 *   - a list of two buffers without interrupts: the position counts down, the channel halts after the last valid
 *     buffer (status DCH, CELV, LVBCI), a write to LVI makes it go on
 *   - plays 3 s of 16 bit stereo at 22050 Hz from a ring of 32 descriptors with an interrupt every 512 frames: left
 *     93 and right 46 sine cycles per 2048 frames (about 1001 and 495 Hz)
 *   - at the same time PCM in records at 44100 Hz, faster than the playback. With [ac97] recording source=1khz tone the recording must be 1 kHz
 *   - then PCM in records alone at 44100 Hz. Neither recording may have noise
 *   - with the DOSBox-X integration device (port 28h) the playback is captured to a WAV file for ac97test.py
 *
 * Writes AC97TEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 ac97test.c (386 instructions for the 32 bit I/O) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <conio.h>
#include <dos.h>
#include <malloc.h>

#define FRAMES		2048u		/* the playback buffer: 4 pieces of 512 frames */
#define PIECE		512u
#define REC_FRAMES	2048u

/* 32 bit port I/O, which the 16 bit C library does not have */
unsigned long inpd(unsigned port);
#pragma aux inpd = "in eax,dx" "mov edx,eax" "shr edx,16" parm [dx] value [dx ax] modify exact [ax dx]
void outpd(unsigned port,unsigned long v);
#pragma aux outpd = "shl ecx,16" "mov cx,ax" "mov eax,ecx" "out dx,eax" parm [dx] [cx ax] modify exact [ax cx]

struct bd { unsigned long addr, len; };	/* length in samples, bit 31 IOC, bit 30 BUP */

static FILE *lg;
static unsigned nam, nabm;
static int irq_line, ok = 1;
static volatile unsigned po_irqs, pi_irqs, other_irqs;

static unsigned long cfg_read(unsigned bus,unsigned devfn,unsigned reg) {
	outpd(0xCF8,0x80000000UL | ((unsigned long)bus << 16) | ((unsigned long)devfn << 8) | (reg & 0xFC));
	return inpd(0xCFC);
}

static unsigned long ticks(void) { /* 55 ms */
	return *((volatile unsigned long far *)MK_FP(0x40,0x6C));
}

static void wait_ticks(unsigned n) {
	unsigned long t = ticks();
	while (ticks() - t < n);
}

static unsigned long phys(void far *p) {
	return ((unsigned long)FP_SEG(p) << 4) + FP_OFF(p);
}

static void check(const char *what,unsigned long got,unsigned long want) {
	fprintf(lg,"%-34s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) ok = 0;
}

/* DOSBox-X integration device: write a register */
static void ig_write(unsigned long reg,unsigned long val) {
	int i;
	outp(0x2A,0x00);
	for (i = 0; i < 4; i++) outp(0x28,(unsigned)(reg >> (i * 8)) & 0xFF);
	for (i = 0; i < 4; i++) outp(0x29,(unsigned)(val >> (i * 8)) & 0xFF);
}

static void capture_wave_toggle(void) { ig_write(0x00C54010UL,4); }

static void __interrupt __far irq_handler(void) {
	unsigned long st = inpd(nabm + 0x30);
	if (st & 0x40) {	/* PCM out: one more buffer */
		po_irqs++;
		outpw(nabm + 0x16,0x1C);
		outp(nabm + 0x15,(inp(nabm + 0x14) - 1) & 0x1F);
	}
	if (st & 0x20) {
		pi_irqs++;
		outpw(nabm + 0x06,0x1C);
		outp(nabm + 0x05,(inp(nabm + 0x04) - 1) & 0x1F);
	}
	if (!(st & 0x60)) other_irqs++;
	if (irq_line >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* the newest 1764 frames (40 cycles) of the recording, 1 kHz at 44100 Hz: the tone must have half the full volume, and
 * everything else together may be at most max of it. A card that runs at 48000 Hz and takes the nearest sample has 0.038. */
static void check_noise(const char *what,short far *rec,double max) {
	const unsigned end = (inp(nabm + 0x04) & 3u) * PIECE + PIECE - inpw(nabm + 0x08) / 2u + REC_FRAMES;
	double re = 0,im = 0,all = 0,tone,noise;
	unsigned i;
	for (i = 0; i < 1764u; i++) {
		const double x = rec[((end - 1764u + i) % REC_FRAMES) * 2u] / 32768.0,a = 2.0 * 3.14159265358979 * 1000.0 * i / 44100.0;
		re += x * cos(a); im += x * sin(a); all += x * x;
	}
	tone = 2.0 * (re * re + im * im) / (1764.0 * 1764.0);	/* the power of the tone, and of everything else */
	noise = all / 1764.0 - tone;
	fprintf(lg,"%s: amplitude %.3f, noise %.6f of it\n",what,sqrt(2.0 * tone),tone > 0 && noise > 0 ? sqrt(noise / tone) : 0.0);
	if (tone < 0.12 || tone > 0.13 || noise > tone * max * max) { fprintf(lg,"  WRONG\n"); ok = 0; }
}

int main(void) {
	union REGS r;
	unsigned bus, devfn, i, vec, m1, m2, p1, p2, zc;
	unsigned long v;
	short far *dac, far *rec;
	struct bd far *bdo, far *bdi;
	void (__interrupt __far *old)(void);

	lg = fopen("AC97TEST.LOG","w");
	if (lg == NULL) return 2;

	r.x.ax = 0xB102; r.x.cx = 0x2415; r.x.dx = 0x8086; r.x.si = 0; int86(0x1A,&r,&r);
	if (r.x.cflag || r.h.ah != 0) { fprintf(lg,"PCI BIOS: no 8086h:2415h (AH=%02xh)\nFAILED\n",r.h.ah); fclose(lg); return 1; }
	bus = r.h.bh; devfn = r.h.bl;
	nam = (unsigned)(cfg_read(bus,devfn,0x10) & 0xFF00UL);
	nabm = (unsigned)(cfg_read(bus,devfn,0x14) & 0xFFC0UL);
	irq_line = (int)(cfg_read(bus,devfn,0x3C) & 0xFF);
	fprintf(lg,"bus %u device %u: mixer %04xh, bus master %04xh, IRQ %d, subsystem %08lxh\n",bus,devfn >> 3,nam,nabm,irq_line,cfg_read(bus,devfn,0x2C));
	check("class",cfg_read(bus,devfn,0x08) >> 8,0x040100UL);
	check("interrupt pin",(cfg_read(bus,devfn,0x3C) >> 8) & 0xFF,2);
	if (!nam || !nabm || irq_line < 3 || irq_line > 15) { fprintf(lg,"no resources\nFAILED\n"); fclose(lg); return 1; }

	outpd(nabm + 0x2C,0);				/* cold reset */
	check("status in reset",inpd(nabm + 0x30) & 0x100UL,0);
	outpd(nabm + 0x2C,2);
	check("codec ready",inpd(nabm + 0x30),0x100UL);
	check("PCM out CIV, LVI, SR",inpd(nabm + 0x14),0x00010000UL);
	check("master volume",inpw(nam + 0x02),0x8000);
	check("vendor ID",((unsigned long)inpw(nam + 0x7C) << 16) | inpw(nam + 0x7E),0x83847650UL);
	check("semaphore, first read",inp(nabm + 0x34),0);
	check("semaphore, second read",inp(nabm + 0x34),1);
	outpw(nam + 0x02,0x0000);			/* 0 dB; ends the access */
	check("semaphore, after an access",inp(nabm + 0x34),0);
	outpw(nam + 0x18,0x0808);
	check("PCM out volume",inpw(nam + 0x18),0x0808);
	outpw(nam + 0x2C,22050u);
	check("DAC rate without VRA",inpw(nam + 0x2C),48000UL);
	outpw(nam + 0x2A,1);
	outpw(nam + 0x2C,22050u);
	check("DAC rate",inpw(nam + 0x2C),22050UL);
	outpw(nam + 0x32,44100u);
	check("ADC rate",inpw(nam + 0x32),44100UL);
	outpw(nam + 0x1A,0x0404);			/* record line in, 0 dB */
	outpw(nam + 0x1C,0x0000);
	check("secondary codec, read time-out",inpw(nam + 0x82),0xFFFF);
	check("status",inpd(nabm + 0x30),0x8100UL);
	outpd(nabm + 0x30,0x8000UL);
	check("status, cleared",inpd(nabm + 0x30),0x100UL);

	dac = (short far *)_fmalloc(FRAMES * 4u);
	rec = (short far *)_fmalloc(REC_FRAMES * 4u);
	bdo = (struct bd far *)_fmalloc(32u * 8u + 8u);
	bdi = (struct bd far *)_fmalloc(32u * 8u + 8u);
	if (!dac || !rec || !bdo || !bdi) { fprintf(lg,"out of memory\nFAILED\n"); fclose(lg); return 1; }
	/* the lists on 8 byte boundaries */
	bdo = (struct bd far *)MK_FP(FP_SEG(bdo),(FP_OFF(bdo) + 7u) & ~7u);
	bdi = (struct bd far *)MK_FP(FP_SEG(bdi),(FP_OFF(bdi) + 7u) & ~7u);
	for (i = 0; i < FRAMES; i++) {
		dac[i * 2u + 0u] = (short)(12000.0 * sin(2.0 * 3.14159265358979 * 93.0 * i / FRAMES));
		dac[i * 2u + 1u] = (short)(12000.0 * sin(2.0 * 3.14159265358979 * 46.0 * i / FRAMES));
	}
	_fmemset(rec,0x55,REC_FRAMES * 4u);
	for (i = 0; i < 32; i++) {
		bdo[i].addr = phys(dac) + (unsigned long)(i & 3u) * PIECE * 4u;
		bdo[i].len = 0x80000000UL | (PIECE * 2u);
		bdi[i].addr = phys(rec) + (unsigned long)(i & 3u) * PIECE * 4u;
		bdi[i].len = 0x80000000UL | (PIECE * 2u);
	}

	/* two buffers, 46 ms, without interrupt enables */
	outpd(nabm + 0x10,phys(bdo));
	outp(nabm + 0x15,1);
	outp(nabm + 0x1B,1);
	p1 = inpw(nabm + 0x18);
	for (i = 0; i < 2000u; i++) inp(0x61);
	p2 = inpw(nabm + 0x18);
	fprintf(lg,"position %u, then %u\n",p1,p2);
	if (p1 > PIECE * 2u || p2 >= p1 || p2 == 0) { fprintf(lg,"  WRONG\n"); ok = 0; }
	wait_ticks(3);
	check("after the list: CIV, LVI, SR",inpd(nabm + 0x14),0x000F0101UL);
	check("no interrupt without the enables",inpd(nabm + 0x30),0x100UL);
	outpw(nabm + 0x16,0x1C);
	check("status bits cleared",inpw(nabm + 0x16),0x0003);
	outp(nabm + 0x15,2);			/* one more */
	check("LVI written: running",inpw(nabm + 0x16),0x0000);
	check("CIV",inp(nabm + 0x14),2);
	wait_ticks(2);
	check("halted again: CIV, LVI, SR",inpd(nabm + 0x14),0x000F0202UL);
	outp(nabm + 0x1B,0);
	outp(nabm + 0x1B,2);			/* reset the registers */
	check("after RR: CIV, LVI, SR",inpd(nabm + 0x14),0x00010000UL);
	check("after RR: BDBAR",inpd(nabm + 0x10),0);

	/* playback and recording with interrupts */
	vec = irq_line < 8 ? 0x08 + irq_line : 0x70 + irq_line - 8;
	old = _dos_getvect(vec);
	m1 = inp(0x21); m2 = inp(0xA1);
	_disable();
	_dos_setvect(vec,irq_handler);
	if (irq_line >= 8) { outp(0xA1,m2 & ~(1u << (irq_line - 8))); outp(0x21,m1 & ~0x04u); }
	else outp(0x21,m1 & ~(1u << irq_line));
	_enable();
	outpd(nabm + 0x10,phys(bdo)); outp(nabm + 0x15,31);
	outpd(nabm + 0x00,phys(bdi)); outp(nabm + 0x05,31);
	capture_wave_toggle();
	outp(nabm + 0x0B,0x11);
	outp(nabm + 0x1B,0x11);
	wait_ticks(55);				/* 3.02 s */
	outp(nabm + 0x1B,0x10);
	outp(nabm + 0x0B,0x10);
	p1 = inpw(nabm + 0x18); wait_ticks(1); p2 = inpw(nabm + 0x18);
	capture_wave_toggle();
	_disable();
	outp(0x21,m1); outp(0xA1,m2);
	_dos_setvect(vec,old);
	_enable();

	check("paused: position stays",p2,p1);
	/* 22050 Hz / 512 = 43.07 per second, 44100 Hz / 512 = 86.13 */
	fprintf(lg,"interrupts: PCM out %u, PCM in %u, other %u\n",po_irqs,pi_irqs,other_irqs);
	if (po_irqs < 126 || po_irqs > 134 || pi_irqs < 255 || pi_irqs > 265 || other_irqs) { fprintf(lg,"  WRONG\n"); ok = 0; }
	/* the recording: 1 kHz at 44100 Hz has 92.9 zero crossings in 2048 frames */
	for (i = zc = 0; i + 1 < REC_FRAMES; i++) if ((rec[i * 2u] < 0) != (rec[i * 2u + 2u] < 0)) zc++;
	fprintf(lg,"recording: %u zero crossings\n",zc);
	if (zc < 90 || zc > 96) { fprintf(lg,"  WRONG (needs [ac97] recording source=1khz tone)\n"); ok = 0; }
	check_noise("recording during the playback",rec,0.004);
	outp(nabm + 0x1B,2); outp(nabm + 0x0B,2);

	/* PCM in alone */
	_fmemset(rec,0x55,REC_FRAMES * 4u);
	outpd(nabm + 0x00,phys(bdi)); outp(nabm + 0x05,31);
	outp(nabm + 0x0B,1);
	wait_ticks(3);
	outp(nabm + 0x0B,0);
	check_noise("recording alone",rec,0.001);
	outp(nabm + 0x0B,2);

	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return ok ? 0 : 1;
}
