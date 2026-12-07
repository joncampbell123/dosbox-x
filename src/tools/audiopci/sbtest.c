/* SBTEST: Sound Blaster test through Ensoniq's AudioPCI DOS driver (APINIT/AUDIOPCI.BIN), which emulates
 * a Sound Blaster with the ES1370 legacy event capture (NMI on access to the Sound Blaster, AdLib and
 * DMA/PIC ports). For DOSBox-X's [audiopci] type=es1370 with [sblaster] sbtype=none.
 *
 *   - DSP reset (226h) answers AAh, DSP version (E1h)
 *   - AdLib timer detection (388h/389h): status &E0h is 00h, then C0h after timer 1 runs
 *   - 8 bit single cycle DMA playback (DMA 1, command 14h) at time constant A5h (10989 Hz) of 22050
 *     bytes: a 440 Hz sine, 25 samples a cycle; the end of the transfer must give an IRQ 5
 *   - auto-init 8 bit DMA (commands 48h, 1Ch) at time constant D3h (22222 Hz) with 4096 byte blocks for
 *     3 s: about 16 IRQ 5, then exit auto-init (DAh) gives one more
 *   - MPU-401 (330h/331h): reset (FFh) and UART mode (3Fh) are acknowledged with FEh
 *   - with the DOSBox-X integration device (port 28h) the playback is captured to a WAV file, which
 *     apcitest.py --driver checks (the single cycle playback only)
 *
 * Writes SBTEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml sbtest.c
 * Run: sbtest (after APINIT) */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <conio.h>
#include <dos.h>
#include <malloc.h>

#define SB	0x220
#define LEN	22050u

static FILE *lg;
static volatile unsigned irqs;

static void __interrupt __far sb_irq(void) {
	inp(SB + 0x0E);		/* acknowledge the 8 bit DMA interrupt */
	irqs++;
	outp(0x20,0x20);
}

static int dsp_read(void) {
	unsigned i;
	for (i = 0; i < 60000u; i++) if (inp(SB + 0x0E) & 0x80) return inp(SB + 0x0A);
	return -1;
}

static void dsp_write(int v) {
	unsigned i;
	for (i = 0; i < 60000u; i++) if (!(inp(SB + 0x0C) & 0x80)) break;
	outp(SB + 0x0C,v);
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

/* DOSBox-X integration device: write a register */
static void ig_write(unsigned long reg,unsigned long val) {
	int i;
	outp(0x2A,0x00);			/* reset latch */
	for (i = 0; i < 4; i++) outp(0x28,(unsigned)(reg >> (i * 8)) & 0xFF);
	for (i = 0; i < 4; i++) outp(0x29,(unsigned)(val >> (i * 8)) & 0xFF);
}

static int mpu_cmd(int c) {
	unsigned i;
	for (i = 0; i < 60000u; i++) if (!(inp(0x331) & 0x40)) break;
	outp(0x331,c);
	for (i = 0; i < 60000u; i++) if (!(inp(0x331) & 0x80)) return inp(0x330);
	return -1;
}

static void adlib(int reg,int val) {
	int i;
	outp(0x388,reg);
	for (i = 0; i < 6; i++) inp(0x388);
	outp(0x389,val);
	for (i = 0; i < 35; i++) inp(0x388);
}

int main(void) {
	int ok = 1, a, b, s1, s2;
	unsigned i, n1;
	unsigned char far *raw, far *buf;
	unsigned long ph;
	long t;
	void (__interrupt __far *old)(void);

	lg = fopen("SBTEST.LOG","w");
	if (lg == NULL) return 2;

	outp(SB + 0x06,1);
	for (i = 0; i < 100; i++) inp(0x80);
	outp(SB + 0x06,0);
	a = dsp_read();
	dsp_write(0xE1); b = dsp_read(); i = (unsigned)dsp_read();
	fprintf(lg,"DSP reset %02xh, version %d.%d\n",a & 0xFF,b,(int)i);
	if (a != 0xAA || b < 1) ok = 0;

	adlib(0x04,0x60); adlib(0x04,0x80);
	s1 = inp(0x388) & 0xE0;
	adlib(0x02,0xFF); adlib(0x04,0x21);
	t = now(); while (since(t) < 2);
	s2 = inp(0x388) & 0xE0;
	adlib(0x04,0x60); adlib(0x04,0x80);
	fprintf(lg,"AdLib detection: status %02xh then %02xh\n",s1,s2);
	if (s1 != 0x00 || s2 != 0xC0) ok = 0;

	/* the DMA buffer must not cross a 64 KB boundary */
	raw = (unsigned char far *)_fmalloc(60000u);
	if (raw == NULL) { fprintf(lg,"out of memory\nFAILED\n"); fclose(lg); return 1; }
	ph = ((unsigned long)FP_SEG(raw) << 4) + FP_OFF(raw);
	if ((ph & 0xFFFFUL) + LEN > 0x10000UL) ph = (ph + 0xFFFFUL) & ~0xFFFFUL;
	buf = (unsigned char far *)MK_FP((unsigned)(ph >> 4),(unsigned)(ph & 15));
	for (i = 0; i < LEN; i++) buf[i] = (unsigned char)(128.0 + 100.0 * sin(2.0 * 3.14159265358979 * i / 25.0));

	old = _dos_getvect(0x0D);
	_disable();
	_dos_setvect(0x0D,sb_irq);
	outp(0x21,inp(0x21) & ~0x20);
	_enable();

	outp(0x0A,0x05);			/* mask DMA 1 */
	outp(0x0C,0x00);
	outp(0x0B,0x49);			/* single, increment, read (memory to device), channel 1 */
	outp(0x02,(unsigned)ph & 0xFF); outp(0x02,(unsigned)(ph >> 8) & 0xFF);
	outp(0x83,(unsigned)(ph >> 16) & 0xFF);
	outp(0x03,(LEN - 1u) & 0xFF); outp(0x03,(LEN - 1u) >> 8);
	outp(0x0A,0x01);			/* unmask */

	ig_write(0x00C54010UL,4);		/* start the WAV capture */
	dsp_write(0xD1);			/* speaker on */
	dsp_write(0x40); dsp_write(0xA5);	/* time constant: 1000000 / (256 - 165) = 10989 Hz */
	dsp_write(0x14); dsp_write((LEN - 1u) & 0xFF); dsp_write((LEN - 1u) >> 8);
	t = now();
	while (irqs == 0 && since(t) < 500);
	fprintf(lg,"IRQ 5 after %ld/100 s (2 s expected), %u interrupt(s)\n",since(t),irqs);
	if (irqs != 1 || since(t) < 150 || since(t) > 300) ok = 0;
	t = now(); while (since(t) < 30);
	ig_write(0x00C54010UL,4);		/* stop the WAV capture */

	/* auto-init: the whole buffer in the DMA controller, 4096 byte blocks for the DSP */
	irqs = 0;
	outp(0x0A,0x05);
	outp(0x0C,0x00);
	outp(0x0B,0x59);			/* single, increment, auto-init, read, channel 1 */
	outp(0x02,(unsigned)ph & 0xFF); outp(0x02,(unsigned)(ph >> 8) & 0xFF);
	outp(0x83,(unsigned)(ph >> 16) & 0xFF);
	outp(0x03,(8192u - 1u) & 0xFF); outp(0x03,(8192u - 1u) >> 8);
	outp(0x0A,0x01);
	dsp_write(0x40); dsp_write(0xD3);	/* 1000000 / 45 = 22222 Hz */
	dsp_write(0x48); dsp_write((4096u - 1u) & 0xFF); dsp_write((4096u - 1u) >> 8);
	dsp_write(0x1C);
	t = now(); while (since(t) < 300);
	n1 = irqs;
	dsp_write(0xDA);			/* exit auto-init after this block */
	t = now(); while (since(t) < 50);
	fprintf(lg,"auto-init: %u IRQ 5 in 3 s (about 16 expected), %u after exit\n",n1,irqs - n1);
	if (n1 < 13 || n1 > 19 || irqs - n1 != 1) ok = 0;
	dsp_write(0xD3);			/* speaker off */

	_disable();
	outp(0x21,inp(0x21) | 0x20);
	_dos_setvect(0x0D,old);
	_enable();

	a = mpu_cmd(0xFF); b = mpu_cmd(0x3F);
	fprintf(lg,"MPU-401: reset ack %02xh, UART mode ack %02xh\n",a & 0xFF,b & 0xFF);
	if (a != 0xFE || b != 0xFE) ok = 0;
	mpu_cmd(0xFF);				/* back to intelligent mode */

	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return ok ? 0 : 1;
}
