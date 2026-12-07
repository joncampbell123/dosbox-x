/* CSPTEST: SB16 ASP/CSP test under DOS (Sound Blaster 16 at 220h, IRQ 5, high DMA 5).
 *
 * Downloads a CSP program through DSP command 01h (the init and main chunks of WFM0001A.CSP, Creative's PCM
 * effects program, extracted to files: see st18dis.riff_chunks), checks the mailbox protocol (05h/03h, a write and
 * a 16-bit read back of X[09h]), plays one second of 16-bit stereo through the program (pass-through by default)
 * and reads the program's VU minimum/maximum back. Writes CSPTEST.LOG. Also shows the register-level sequence a
 * homebrew program needs: the byte stream for 01h is the chunk as stored (obfuscated code, 16-bit byte sum,
 * program ID), and the program must write AAAAh to ERAM 808h at start-up to be accepted.
 *
 * With one file (a program of your own, e.g. examples/swap.s assembled with st18asm.py) it checks the download,
 * that a mailbox word comes back (the example echoes it) and plays the same audio; listen to or capture the
 * output to check what the program did (swap.s: left 441 Hz at half level, right 1 kHz).
 *
 * With -r the program is written through the ASP registers instead of 01h, as the DSP ROM does it: 0Eh 82h 8Ch,
 * 8Ah (memory mode, index 0, increment on write), the code bytes to 83h (read back and compared through 0Fh 83h
 * with mode 89h), then 82h 00h, 70h (run); the program's AAh is read through 0Fh 80h.
 *
 * With -rec, a Creative ADPCM recording program (WI0200.CSP) is downloaded and set up with the Windows driver's
 * mailbox words (8111h E003h 00FFh 01FFh), two seconds of 16-bit mono DMA input at 11025 Hz go through it, and
 * the encoded bytes are written to REC.BIN (four 4-bit codes per DMA word) for checking on the host.
 *
 * Build (Open Watcom): wcl -bt=dos -ml -fpi csptest.c
 * Run: csptest init.bin main.bin, csptest prog.csp, csptest -r prog.csp, or csptest -rec WI0200.CSP */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <math.h>
#include <i86.h>

#define BASE 0x220
static FILE *lg;
static int fails = 0;

static unsigned long ticks(void) { return *(unsigned long far *)MK_FP(0x40,0x6C); }

static int dsp_write(unsigned char v) {
	unsigned long t = ticks();
	while (inp(BASE+0xC) & 0x80) if (ticks() - t > 18) return -1;
	outp(BASE+0xC,v); return 0;
}
static int dsp_read(void) {
	unsigned long t = ticks();
	while (!(inp(BASE+0xE) & 0x80)) if (ticks() - t > 18) return -1;
	return inp(BASE+0xA);
}
static int dsp_reset(void) {
	unsigned long t;
	outp(BASE+6,1); t = ticks(); while (ticks() == t); outp(BASE+6,0);
	return dsp_read() == 0xAA;
}
static void check(const char *what,long got,long want) {
	fprintf(lg,"%-40s %6lx (want %6lx) %s\n",what,got,want,got == want ? "ok" : "FAIL");
	if (got != want) fails++;
}

static int download(const char *fn) {
	static unsigned char buf[4096];
	FILE *f = fopen(fn,"rb"); unsigned n,i; int s;
	if (!f) { fprintf(lg,"cannot open %s\n",fn); fails++; return -1; }
	n = fread(buf,1,sizeof(buf),f); fclose(f);
	dsp_write(0x01); s = dsp_read();
	check("01h ready status",s,0);
	dsp_write((unsigned char)(n-1)); dsp_write((unsigned char)((n-1) >> 8));
	for (i=0;i < n;i++) dsp_write(buf[i]);
	return dsp_read();
}

static void setreg(unsigned char r,unsigned char v) { dsp_write(0x0E); dsp_write(r); dsp_write(v); }
static int getreg(unsigned char r) { dsp_write(0x0F); dsp_write(r); return dsp_read(); }

/* load through registers 82h/83h; returns the value read from 80h after starting the program */
static int regload(const char *fn) {
	static unsigned char buf[4096];
	FILE *f = fopen(fn,"rb"); unsigned n,i,bad = 0;
	if (!f) { fprintf(lg,"cannot open %s\n",fn); fails++; return -1; }
	n = fread(buf,1,sizeof(buf),f); fclose(f);
	if (n < 4) return -1;
	n -= 4;                                 /* checksum and program ID are for 01h only */
	setreg(0x82,0x8C); setreg(0x82,0x8A);
	for (i=0;i < n;i++) setreg(0x83,buf[i]);
	setreg(0x82,0x8C); setreg(0x82,0x89);   /* read back with increment on read */
	for (i=0;i < n;i++) if (getreg(0x83) != buf[i]) bad++;
	check("register load read-back mismatches",bad,0);
	setreg(0x82,0x00); setreg(0x82,0x70);
	return getreg(0x80);
}

static void mail(unsigned char data,unsigned char cmd) { dsp_write(0x05); dsp_write(data); dsp_write(cmd); }
static int rd80(void) { dsp_write(0x03); return dsp_read(); }

/* WFM0001A read command: ack, low byte, D000 (shift), ack, high byte */
static long readvar(unsigned char cmd,unsigned char idx) {
	int a,lo,b,hi;
	mail(idx,cmd); a = rd80(); lo = rd80();
	mail(0x00,0xD0); b = rd80(); hi = rd80();
	if (a != cmd || b != 0xD0) fprintf(lg,"  read %02x%02x: ack %02x/%02x\n",cmd,idx,a,b);
	return (long)(((unsigned)hi << 8) | (unsigned)lo);
}

static unsigned dma_wait(void) {                 /* until DMA channel 5 has counted down */
	unsigned long t = ticks(); unsigned c;
	do { outp(0xD8,0); c = inp(0xC6); c |= inp(0xC6) << 8; } while (c != 0xFFFF && ticks() - t < 90);
	t = ticks(); while (ticks() - t < 3);
	return c;
}

static void dma5(unsigned long start,unsigned words,unsigned char mode) {
	unsigned s = words - 1u;
	outp(0xD4,0x05); outp(0xD8,0); outp(0xD6,mode);
	outp(0xC4,(unsigned char)(start >> 1)); outp(0xC4,(unsigned char)(start >> 9));
	outp(0x8B,(unsigned char)((start >> 16) & 0xFE));
	outp(0xC6,(unsigned char)s); outp(0xC6,(unsigned char)(s >> 8));
	outp(0xD4,0x01);
}

#define REC_WORDS 5512u                         /* 2 s of 4-bit mono at 11025 Hz */
static int record(const char *fn) {
	unsigned seg,i; unsigned long start; int st; FILE *f;
	static const unsigned setup[4] = { 0x8111,0xE003,0x00FF,0x01FF };
	st = download(fn); check("download status",st,0);
	check("03h after download",rd80(),0x55);
	for (i=0;i < 4;i++) { mail((unsigned char)setup[i],(unsigned char)(setup[i] >> 8)); check("setup word ack",rd80(),setup[i] >> 8); }
	if (_dos_allocmem(0x2000,&seg) != 0) { fprintf(lg,"no memory\n"); return 1; }
	start = (unsigned long)seg << 4;
	if ((start >> 17) != ((start + REC_WORDS*2ul - 1) >> 17)) start = ((start >> 17) + 1) << 17;
	outp(0x21,inp(0x21) | 0x20);
	dma5(start,REC_WORDS,0x45);                 /* single, write to memory, channel 5 */
	dsp_write(0x42); dsp_write(11025u >> 8); dsp_write(11025u & 0xFF);
	dsp_write(0xB8); dsp_write(0x10);           /* 16-bit single cycle input, mono signed */
	dsp_write((unsigned char)(REC_WORDS-1u)); dsp_write((unsigned char)((REC_WORDS-1u) >> 8));
	check("DMA finished",(long)dma_wait(),0xFFFF);
	inp(BASE+0xF);
	f = fopen("REC.BIN","wb");
	for (i=0;i < REC_WORDS*2u;i++) {
		unsigned long a = start + i;
		fputc(*(unsigned char far *)MK_FP((unsigned)(a >> 4),(unsigned)(a & 15)),f);
	}
	fclose(f);
	_dos_freemem(seg);
	fprintf(lg,"%s, %d failures\n",fails ? "FAILED" : "PASSED",fails);
	fclose(lg);
	return fails ? 1 : 0;
}

#define FRAMES 22050u
int main(int argc,char **argv) {
	unsigned seg,s; unsigned long phys,start; unsigned i; int st;
	int minl=32767,maxl=-32768,minr=32767,maxr=-32768;
	lg = fopen("CSPTEST.LOG","w");
	if (argc < 2) { fprintf(lg,"usage: csptest init.bin main.bin | csptest prog.csp\n"); return 1; }
	check("DSP reset",dsp_reset(),1);
	if (!strcmp(argv[1],"-rec") && argc > 2) return record(argv[2]);
	if (!strcmp(argv[1],"-r")) {
		if (argc < 3) return 1;
		check("register load: 80h after start",regload(argv[2]),0xAA);
		argv++; argc--;
	}
	else {
		st = download(argv[1]); check("first download status",st,0);
		if (argc > 2) { st = download(argv[2]); check("second download status",st,0); }
		check("03h after download",rd80(),0x55);
	}
	if (argc > 2) {
		mail(0x34,0x00); check("ack 0034",rd80(),0x00);
		mail(0x12,0x09); check("ack 0912 (X[09] = 1234h)",rd80(),0x09);
		check("read back X[09]",readvar(0xD2,0x09),0x1234);
	}
	else {
		mail(0x34,0x12); check("mailbox echo 1234h, low byte",rd80(),0x34);
	}

	/* 16-bit stereo buffer, 4 bytes per frame, must not cross a 128 KB boundary */
	if (_dos_allocmem(0x3000,&seg) != 0) { fprintf(lg,"no memory\n"); return 1; }
	phys = (unsigned long)seg << 4;
	start = phys;
	if ((start >> 17) != ((start + FRAMES*4ul - 1) >> 17)) start = ((start >> 17) + 1) << 17;
	for (i=0;i < FRAMES;i++) {
		int l = (int)floor(12000.0 * sin(i * 2.0 * 3.14159265 * 1000.0 / 22050.0) + 0.5);
		int r = (int)floor(6000.0 * sin(i * 2.0 * 3.14159265 * 441.0 / 22050.0) + 0.5);
		unsigned long a = start + i * 4ul;
		int far *p = (int far *)MK_FP((unsigned)(a >> 4),(unsigned)(a & 15));
		p[0] = l; p[1] = r;
		if (l < minl) minl = l; if (l > maxl) maxl = l;
		if (r < minr) minr = r; if (r > maxr) maxr = r;
	}
	outp(0x21,inp(0x21) | 0x20);            /* mask IRQ 5 */
	outp(0xD4,0x05);                        /* mask DMA 5 */
	outp(0xD8,0);
	outp(0xD6,0x49);                        /* single, read, channel 5 */
	outp(0xC4,(unsigned char)(start >> 1)); outp(0xC4,(unsigned char)(start >> 9));
	outp(0x8B,(unsigned char)((start >> 16) & 0xFE));
	s = FRAMES*2u - 1u;
	outp(0xC6,(unsigned char)s); outp(0xC6,(unsigned char)(s >> 8));
	outp(0xD4,0x01);                        /* unmask */
	dsp_write(0xD1);
	dsp_write(0x41); dsp_write(22050u >> 8); dsp_write(22050u & 0xFF);
	dsp_write(0xB0); dsp_write(0x30);       /* 16-bit single cycle, stereo signed */
	dsp_write((unsigned char)s); dsp_write((unsigned char)(s >> 8));
	{
		unsigned long t = ticks(); unsigned c;
		do { outp(0xD8,0); c = inp(0xC6); c |= inp(0xC6) << 8; } while (c != 0xFFFF && ticks() - t < 60);
		check("DMA finished",c,0xFFFF);
		t = ticks(); while (ticks() - t < 3);
	}
	inp(BASE+0xF);                          /* ack 16-bit IRQ */
	if (argc > 2) {
	check("VU left min",readvar(0xD2,0x13) ,(long)(unsigned)minl);
	check("VU left max",readvar(0xD2,0x14) ,(long)(unsigned)maxl);
	check("VU right min",readvar(0xD2,0x16),(long)(unsigned)minr);
	check("VU right max",readvar(0xD2,0x17),(long)(unsigned)maxr);
	}
	_dos_freemem(seg);
	fprintf(lg,"%s, %d failures\n",fails ? "FAILED" : "PASSED",fails);
	fclose(lg);
	return fails ? 1 : 0;
}
