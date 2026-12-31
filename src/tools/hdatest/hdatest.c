/* HDATEST: test of the High Definition Audio controller and codec under DOS, for DOSBox-X's [hdaudio] type=ich6.
 *
 *   - the PCI BIOS finds 8086h:2668h; class, BAR and interrupt line
 *   - controller registers: values in reset, leaving reset, the codec on the link, the wall clock
 *   - the codec's parameters, with the immediate command registers and with CORB and RIRB, interrupt included
 *   - amplifiers, formats and the other settings of the nodes
 *   - plays 3 s of 16 bit stereo at 44100 Hz from a cyclic buffer of 4 pieces with an interrupt for each: left 46 and
 *     right 23 sine cycles per 2048 frames (about 991 and 495 Hz). The link position and the position buffer must move
 *   - at the same time the line input records at 48000 Hz in 24 bits. With [hdaudio] recording source=1khz tone the
 *     recording must be 1 kHz
 *   - then the line input records alone at 44100 Hz: the tone must be there without noise
 *   - with the DOSBox-X integration device (port 28h) the playback is captured to a WAV file for hdatest.py
 *
 * Writes HDATEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom, 32 bit code because the registers are above 1 MB): wcl386 -bt=dos -l=causeway hdatest.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <conio.h>
#include <dos.h>
#include <i86.h>

typedef unsigned long u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define FRAMES		2048u		/* the playback buffer: 4 pieces of 512 frames */
#define PIECE		512u
#define REC_FRAMES	2048u

#define IN0		0x80		/* the first input and output stream descriptors */
#define OUT0		0x100

static FILE *lg;
static volatile u8 *mm;
static int irq_line, ok = 1;
static volatile unsigned out_irqs, in_irqs, rirb_irqs, other_irqs;

#define R8(o)	(*(volatile u8 *)(mm + (o)))
#define R16(o)	(*(volatile u16 *)(mm + (o)))
#define R32(o)	(*(volatile u32 *)(mm + (o)))

static u32 *corb, *bdo, *bdi;
static volatile u32 *rirb, *posbuf;
static short *dac;
static long *rec;
static unsigned rirb_rp;

static u32 cfg_read(unsigned bus,unsigned devfn,unsigned reg) {
	outpd(0xCF8,0x80000000UL | ((u32)bus << 16) | ((u32)devfn << 8) | (reg & 0xFC));
	return inpd(0xCFC);
}

static u32 ticks(void) { return *((volatile u32 *)0x46C); } /* 55 ms */

static void wait_ticks(unsigned n) {
	u32 t = ticks();
	while (ticks() - t < n);
}

static void check(const char *what,u32 got,u32 want) {
	fprintf(lg,"%-38s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) ok = 0;
}

/* DOSBox-X integration device: write a register */
static void ig_write(u32 reg,u32 val) {
	int i;
	outp(0x2A,0x00);
	for (i = 0; i < 4; i++) outp(0x28,(reg >> (i * 8)) & 0xFF);
	for (i = 0; i < 4; i++) outp(0x29,(val >> (i * 8)) & 0xFF);
}

static void capture_wave_toggle(void) { ig_write(0x00C54010UL,4); }

/* DOS memory, where the linear address is the physical one */
static void *dos_alloc(unsigned bytes) {
	union REGS r;
	memset(&r,0,sizeof(r));
	r.w.ax = 0x100; r.w.bx = (u16)((bytes + 127u + 15u) >> 4);
	int386(0x31,&r,&r);
	if (r.w.cflag) return NULL;
	return (void *)((((u32)r.w.ax << 4) + 127u) & ~127UL);
}

static void __interrupt __far irq_handler(void) {
	u32 st = R32(0x24);
	if (st & 0x10) { out_irqs++; R8(OUT0 + 3) = 0x1C; }
	if (st & 0x01) { in_irqs++; R8(IN0 + 3) = 0x1C; }
	if (st & 0x40000000UL) { rirb_irqs++; R8(0x5D) = 0x05; }
	if (!st) other_irqs++;
	if (irq_line >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* a command through the immediate registers */
static u32 imm(unsigned nid,u32 verb) {
	unsigned i;
	R16(0x68) = 2;
	R32(0x60) = ((u32)nid << 20) | verb;
	R16(0x68) = 1;
	for (i = 0; i < 10000u && (R16(0x68) & 3) != 2; i++);
	return ((R16(0x68) & 3) == 2) ? R32(0x64) : 0xDEADDEADUL;
}

/* a command through the rings */
static u32 ring(unsigned nid,u32 verb) {
	unsigned wp = (R8(0x48) + 1u) & 0xFF, i;
	corb[wp] = ((u32)nid << 20) | verb;
	R16(0x48) = wp;
	for (i = 0; i < 10000u && R8(0x58) == rirb_rp; i++);
	if (R8(0x58) == rirb_rp) return 0xDEADDEADUL;
	rirb_rp = (rirb_rp + 1u) & 0xFF;
	if (rirb[rirb_rp * 2u + 1u] != 0) return 0xBADBAD00UL;
	return rirb[rirb_rp * 2u];
}

int main(void) {
	union REGS r;
	unsigned bus, devfn, i, vec, m1, m2, zc;
	u32 bar, v, p1, p2;
	void (__interrupt __far *old)(void);

	lg = fopen("HDATEST.LOG","w");
	if (lg == NULL) return 2;

	/* mechanism 1 instead of the PCI BIOS, which not every DOS extender passes on */
	bus = 0;
	for (devfn = 0; devfn < 256; devfn += 8) if (cfg_read(bus,devfn,0) == 0x26688086UL) break;
	if (devfn == 256) { fprintf(lg,"no 8086h:2668h\nFAILED\n"); fclose(lg); return 1; }
	bar = cfg_read(bus,devfn,0x10);
	irq_line = (int)(cfg_read(bus,devfn,0x3C) & 0xFF);
	fprintf(lg,"device %u: registers at %08lxh, IRQ %d, subsystem %08lxh\n",devfn >> 3,bar,irq_line,cfg_read(bus,devfn,0x2C));
	check("class",cfg_read(bus,devfn,0x08) >> 8,0x040300UL);
	check("interrupt pin",(cfg_read(bus,devfn,0x3C) >> 8) & 0xFF,1);
	check("BAR type: 64-bit memory",bar & 0xF,4);
	/* the size of the BAR */
	outpd(0xCF8,0x80000010UL | ((u32)devfn << 8));
	outpd(0xCFC,0xFFFFFFFFUL);
	check("BAR size mask",inpd(0xCFC),0xFFFFC004UL);
	outpd(0xCFC,bar);
	bar &= ~0xFUL;
	if (!bar || irq_line < 3 || irq_line > 15) { fprintf(lg,"no resources\nFAILED\n"); fclose(lg); return 1; }

	memset(&r,0,sizeof(r));			/* map the registers */
	r.w.ax = 0x800; r.w.bx = (u16)(bar >> 16); r.w.cx = (u16)bar; r.w.si = 0; r.w.di = 0x4000;
	int386(0x31,&r,&r);
	if (r.w.cflag) { fprintf(lg,"cannot map the registers\nFAILED\n"); fclose(lg); return 1; }
	mm = (volatile u8 *)(((u32)r.w.bx << 16) | r.w.cx);

	corb = (u32 *)dos_alloc(1024); rirb = (volatile u32 *)dos_alloc(2048);
	bdo = (u32 *)dos_alloc(4096); bdi = (u32 *)dos_alloc(4096); posbuf = (volatile u32 *)dos_alloc(128);
	dac = (short *)dos_alloc(FRAMES * 4u); rec = (long *)dos_alloc(REC_FRAMES * 8u);
	if (!corb || !rirb || !bdo || !bdi || !posbuf || !dac || !rec) { fprintf(lg,"out of memory\nFAILED\n"); fclose(lg); return 1; }

	/* reset */
	R32(0x08) = 0;
	check("GCTL in reset",R32(0x08),0);
	R32(0x20) = 0xC0000000UL;
	check("registers ignore writes in reset",R32(0x20),0);
	R16(0x0E) = 0xFF;
	R32(0x08) = 1;
	for (i = 0; i < 10000u && !(R32(0x08) & 1); i++);
	check("GCTL",R32(0x08),1);
	check("GCAP, version",R32(0x00),0x01004401UL);
	check("GCAP byte 1",R8(0x01),0x44);
	check("version word",R16(0x02),0x0100);
	wait_ticks(1);
	check("STATESTS: codec 0",R16(0x0E),1);
	R16(0x0E) = 1;
	check("STATESTS cleared",R16(0x0E),0);
	p1 = R32(0x30); wait_ticks(4); p2 = R32(0x30);
	fprintf(lg,"wall clock: %lu in 4 ticks\n",p2 - p1);	/* 24 MHz * 0.2197 s = 5273000 */
	if (p2 - p1 < 3900000UL || p2 - p1 > 5400000UL) { fprintf(lg,"  WRONG\n"); ok = 0; }

	/* the codec */
	check("vendor, device (immediate)",imm(0,0xF0000),0xD05B0001UL);
	check("function groups",imm(0,0xF0004),0x00010001UL);
	R8(0x4C) = 0; R8(0x5C) = 0;
	R32(0x40) = (u32)corb; R32(0x44) = 0;
	R32(0x50) = (u32)rirb; R32(0x54) = 0;
	R16(0x4A) = 0x8000; check("CORBRP in reset",R16(0x4A),0x8000);
	R16(0x4A) = 0; check("CORBRP",R16(0x4A),0);
	R16(0x48) = 0; R16(0x58) = 0x8000; R16(0x5A) = 1;
	R8(0x5C) = 3; R8(0x4C) = 2;
	check("vendor, device (rings)",ring(0,0xF0000),0xD05B0001UL);
	check("RIRB status",R8(0x5D),1);
	R8(0x5D) = 5;
	check("RIRB status cleared",R8(0x5D),0);
	check("CORBRP after one command",R16(0x4A),1);
	check("function group type",ring(1,0xF0005) & 0xFF,1);
	check("widgets",ring(1,0xF0004),0x00020006UL);
	check("subsystem ID",ring(1,0xF2000),0xD05B0001UL);
	for (i = 2; i < 8; i++) {
		v = ring(i,0xF0009);
		fprintf(lg,"node %u: capabilities %08lxh, pin %08lxh, configuration %08lxh, connection %02lxh, amplifiers %08lxh %08lxh\n",
			i,v,ring(i,0xF000C),ring(i,0xF1C00),ring(i,0xF0200),ring(i,0xF000D),ring(i,0xF0012));
		check("  type",(v >> 20) & 0xF,i == 2 ? 0 : (i < 5 ? 1 : 4));
	}
	ring(1,0x70500);				/* D0 */
	check("power state",ring(1,0xF0500),0);
	check("output amplifier after reset: muted",ring(2,0xBA000),0xCA);
	ring(2,0x3B000 | 0x4A); ring(2,0x39000 | 0x44);	/* 0 dB, right 6 dB less */
	check("output amplifier, left",ring(2,0xBA000),0x4A);
	check("output amplifier, right",ring(2,0xB8000),0x44);
	check("there is no input amplifier",ring(2,0xB2000),0);
	ring(5,0x70740);
	check("line out pin",ring(5,0xF0700),0x40);
	check("jack",ring(5,0xF0900),0x80000000UL);
	ring(6,0x70720);
	ring(3,0x3700F);				/* 0 dB */
	check("input amplifier",ring(3,0xB2000),0x0F);
	check("a node that does not exist",ring(9,0xF0009),0);

	/* streams: 1 for the output, 2 for the line input */
	for (i = 0; i < FRAMES; i++) {
		dac[i * 2u + 0u] = (short)(12000.0 * sin(2.0 * 3.14159265358979 * 46.0 * i / FRAMES));
		dac[i * 2u + 1u] = (short)(12000.0 * sin(2.0 * 3.14159265358979 * 23.0 * i / FRAMES));
	}
	memset(rec,0x55,REC_FRAMES * 8u);
	for (i = 0; i < 4; i++) {
		bdo[i * 4u] = (u32)dac + i * PIECE * 4u; bdo[i * 4u + 1u] = 0; bdo[i * 4u + 2u] = PIECE * 4u; bdo[i * 4u + 3u] = 1;
		bdi[i * 4u] = (u32)rec + i * PIECE * 8u; bdi[i * 4u + 1u] = 0; bdi[i * 4u + 2u] = PIECE * 8u; bdi[i * 4u + 3u] = 1;
	}
	R32(IN0 + 8) = 0x1234;
	for (i = 0; i < 2; i++) {
		const unsigned s = i ? IN0 : OUT0;
		R8(s) = 1; check("stream in reset",R8(s),1);
		R8(s) = 0; check("stream out of reset",R32(s),0x00040000UL);
	}
	check("CBL after the reset",R32(IN0 + 8),0);
	ring(2,0x24011); ring(2,0x70610);		/* 44.1 kHz, 16 bits, stereo; stream 1 */
	ring(3,0x20031); ring(3,0x70620);		/* 48 kHz, 24 bits, stereo; stream 2 */
	check("output converter format",ring(2,0xA0000),0x4011);
	check("output converter stream",ring(2,0xF0600),0x10);
	R16(OUT0 + 0x12) = 0x4011; R32(OUT0 + 0x18) = (u32)bdo; R32(OUT0 + 0x1C) = 0; R32(OUT0 + 8) = FRAMES * 4u; R16(OUT0 + 0xC) = 3;
	R16(IN0 + 0x12) = 0x0031; R32(IN0 + 0x18) = (u32)bdi; R32(IN0 + 0x1C) = 0; R32(IN0 + 8) = REC_FRAMES * 8u; R16(IN0 + 0xC) = 3;
	check("format, FIFO size",R32(OUT0 + 0x10),0x401100BFUL);
	memset((void *)posbuf,0xFF,64);
	R32(0x74) = 0; R32(0x70) = (u32)posbuf | 1;
	R8(OUT0 + 2) = 0x10; R8(IN0 + 2) = 0x20;
	R32(0x20) = 0;

	/* without interrupts first: 23 ms and more */
	R8(OUT0) = 2;
	wait_ticks(2);
	check("status bit without the enable",R32(0x24) & 0xFF,0);
	check("  the bit itself, FIFO ready",R8(OUT0 + 3),0x24);
	R8(OUT0) = 0;
	p1 = R32(OUT0 + 4); wait_ticks(1); p2 = R32(OUT0 + 4);
	check("stopped: position stays",p2,p1);
	check("position buffer",posbuf[4 * 2],p1);
	check("position alias",R32(0x2104),p1);
	R8(OUT0 + 3) = 0x1C;

	vec = irq_line < 8 ? 0x08 + irq_line : 0x70 + irq_line - 8;
	old = _dos_getvect(vec);
	m1 = inp(0x21); m2 = inp(0xA1);
	_disable();
	_dos_setvect(vec,irq_handler);
	if (irq_line >= 8) { outp(0xA1,m2 & ~(1u << (irq_line - 8))); outp(0x21,m1 & ~0x04u); }
	else outp(0x21,m1 & ~(1u << irq_line));
	_enable();
	R8(0x5D) = 5;
	R32(0x20) = 0xC0000011UL;
	ring(0,0xF0000);				/* one response, one interrupt */
	wait_ticks(1);
	check("RIRB interrupts",rirb_irqs,1);
	R32(0x20) = 0x80000011UL;
	capture_wave_toggle();
	/* both start together: held by SSYNC until then */
	R32(0x38) = 0x11;
	R8(IN0) = 6; R8(OUT0) = 6;
	p1 = R32(OUT0 + 4); wait_ticks(2); p2 = R32(OUT0 + 4);
	check("held by SSYNC: position stays",p2,p1);
	R32(0x38) = 0;
	wait_ticks(55);					/* 3.02 s */
	R8(OUT0) = 0; R8(IN0) = 0;
	capture_wave_toggle();
	R32(0x20) = 0;
	_disable();
	outp(0x21,m1); outp(0xA1,m2);
	_dos_setvect(vec,old);
	_enable();

	/* 44100 Hz / 512 = 86.13 per second, 48000 Hz / 512 = 93.75 */
	fprintf(lg,"interrupts: output %u, input %u, other %u\n",out_irqs,in_irqs,other_irqs);
	if (out_irqs < 253 || out_irqs > 266 || in_irqs < 275 || in_irqs > 290 || other_irqs) { fprintf(lg,"  WRONG\n"); ok = 0; }
	/* the recording: 1 kHz at 48000 Hz has 85.3 zero crossings in 2048 frames; the low 8 bits are the padding */
	for (i = zc = 0; i + 1 < REC_FRAMES; i++) if ((rec[i * 2u] < 0) != (rec[i * 2u + 2u] < 0)) zc++;
	fprintf(lg,"recording: %u zero crossings\n",zc);
	if (zc < 83 || zc > 88) { fprintf(lg,"  WRONG (needs [hdaudio] recording source=1khz tone)\n"); ok = 0; }

	/* the same input alone at 44100 Hz. A card that runs at another rate and takes the nearest sample has noise 28 dB below
	 * the tone. 1764 frames, the last ones of the ring, are 40 cycles. */
	R8(IN0) = 1; R8(IN0) = 0;
	ring(3,0x24031);
	R16(IN0 + 0x12) = 0x4031; R32(IN0 + 0x18) = (u32)bdi; R32(IN0 + 0x1C) = 0; R32(IN0 + 8) = REC_FRAMES * 8u; R16(IN0 + 0xC) = 3;
	R8(IN0 + 2) = 0x20;
	R8(IN0) = 2;
	wait_ticks(3);
	R8(IN0) = 0;
	{
		const unsigned end = (unsigned)(R32(IN0 + 4) / 8u) + REC_FRAMES;
		double re = 0,im = 0,all = 0,tone,noise;
		for (i = 0; i < 1764; i++) {
			const double x = rec[((end - 1764u + i) % REC_FRAMES) * 2u] / 2147483648.0,a = 2.0 * 3.14159265358979 * 1000.0 * i / 44100.0;
			re += x * cos(a); im += x * sin(a); all += x * x;
		}
		tone = 2.0 * (re * re + im * im) / (1764.0 * 1764.0);	/* the power of the tone, and of everything else */
		noise = all / 1764.0 - tone;
		fprintf(lg,"recording at 44100 Hz: amplitude %.3f, noise %.6f of it\n",sqrt(2.0 * tone),tone > 0 && noise > 0 ? sqrt(noise / tone) : 0.0);
		if (tone < 0.12 || tone > 0.13 || noise > tone * 1e-6) { fprintf(lg,"  WRONG\n"); ok = 0; }
	}

	R32(0x08) = 0;
	check("reset: stream registers",R32(OUT0 + 8),0);

	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return ok ? 0 : 1;
}
