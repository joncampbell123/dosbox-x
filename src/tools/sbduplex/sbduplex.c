/* sbduplex.c: full duplex of the Sound Blaster 16, for sbduplex.py
 *
 *   sbduplex <rate> <bits> <channels> <bits> <channels> play|rec|state
 *
 * The first two numbers after the rate are the format of the playback, the other two that of the recording. One of them
 * has 8 bits and uses the 8 bit DMA channel, the other one 16 bits and the 16 bit DMA channel. "play" and "rec" say
 * what is started first, "state" is "play" with a save state. The commands are those of Creative's Windows 98 driver.
 * Card at 220h, IRQ and DMA channels from its mixer. The output is captured to a WAV file with the integration device of
 * DOSBox-X (port 28h).
 *
 * The result is in SBDUPLEX.LOG, the recording in REC.RAW. Build (Open Watcom): wcl -bt=dos -ml -3 sbduplex.c */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <fcntl.h>
#include <math.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

#define SB		0x220
#define SIZE	16384U		/* of a DMA buffer */
#define BLOCK	(SIZE / 4)	/* an interrupt for every quarter */
#define KEEP	32768U		/* of the recording */

struct dir {
	u8 far *mem;
	unsigned bits,channels,dma;
	u8 mask;				/* in mixer register 82h */
	volatile unsigned irqs;
};

static FILE *lf;
static int errors;
static unsigned irq,rate;
static unsigned block = BLOCK;		/* length of the blocks for start() */
static struct dir play,rec;
static u8 far *keep;
static volatile unsigned kept;
static volatile unsigned single,empty;
static void (__interrupt __far *old_irq)(void);

static void out(const char *fmt,...) {
	va_list va;
	char line[200];

	va_start(va,fmt); vsprintf(line,fmt,va); va_end(va);
	printf("%s\n",line);
	fprintf(lf,"%s\n",line); fflush(lf);
}

static void check(int ok,const char *what) {
	if (!ok) errors++;
	out("%s %s",ok ? "ok  " : "FAIL",what);
}

/* milliseconds, from the BIOS timer and counter 0 */
static u32 ms(void) {
	static u32 last;
	u32 t;
	u16 c;

	_disable();
	t = *(volatile u32 far*)MK_FP(0x40,0x6C);
	outp(0x43,0); c = (u16)inp(0x40); c |= inp(0x40) << 8;
	_enable();
	t = t * 55 - t / 13 + (u32)(u16)(0 - c) / 1193;		/* 54.925 ms */
	if (t < last && last - t < 60) t = last;	/* the counter was read before the interrupt of the timer */
	return last = t;
}

static void wait_ms(unsigned n) {
	const u32 start = ms();

	while (ms() - start < n) ;
}

static u8 mixer(u8 reg) { outp(SB + 4,reg); return (u8)inp(SB + 5); }

static void dsp(u8 v) {
	while (inp(SB + 0xC) & 0x80) ;
	outp(SB + 0xC,v);
}

static int dsp_read(void) {
	unsigned i;

	for (i=0;i < 20000;i++) if (inp(SB + 0xE) & 0x80) return inp(SB + 0xA);
	return -1;
}

static int dsp_reset(void) {
	outp(SB + 6,1); wait_ms(2); outp(SB + 6,0);
	return dsp_read() == 0xAA;
}

static void done(struct dir *d) {
	if (d == &rec && kept < KEEP) {
		_fmemcpy(keep + kept,rec.mem + (rec.irqs & 3) * BLOCK,BLOCK);
		kept += BLOCK;
	}
	d->irqs++;
}

static void __interrupt __far on_sb(void) {
	const u8 old = (u8)inp(SB + 4);
	u8 st = mixer(0x82) & 3;

	if (st == 0) empty++;
	if (single && st == 3) st = 1;		/* leave the other one for the next interrupt */
	if (st & play.mask) done(&play);
	if (st & rec.mask) done(&rec);
	if (st & 1) inp(SB + 0xE);
	if (st & 2) inp(SB + 0xF);
	outp(SB + 4,old);
	if (irq >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

static void dma_mask(const struct dir *d,int masked) {
	outp(d->dma < 4 ? 0x0A : 0xD4,(d->dma & 3) | (masked ? 4 : 0));
}

static void dma_start(const struct dir *d,int input) {
	static const u8 page[8] = { 0x87,0x83,0x81,0x82,0,0x8B,0x89,0x8A };
	const u32 lin = ((u32)FP_SEG(d->mem) << 4) + FP_OFF(d->mem);
	const unsigned ch = d->dma & 3;
	const u8 mode = (u8)((input ? 0x54 : 0x58) | ch);

	dma_mask(d,1);
	if (d->dma < 4) {
		outp(0x0C,0); outp(0x0B,mode);
		outp(ch * 2,(u8)lin); outp(ch * 2,(u8)(lin >> 8));
		outp(ch * 2 + 1,(u8)(SIZE - 1)); outp(ch * 2 + 1,(u8)((SIZE - 1) >> 8));
	}
	else {
		outp(0xD8,0); outp(0xD6,mode);
		outp(0xC0 + ch * 4,(u8)(lin >> 1)); outp(0xC0 + ch * 4,(u8)(lin >> 9));
		outp(0xC2 + ch * 4,(u8)(SIZE / 2 - 1)); outp(0xC2 + ch * 4,(u8)((SIZE / 2 - 1) >> 8));
	}
	outp(page[d->dma],(u8)(lin >> 16));
}

static void start(const struct dir *d) {
	const int input = d == &rec;
	const unsigned n = block / (d->bits / 8) - 1;

	dma_start(d,input);
	dsp(input ? 0x42 : 0x41); dsp((u8)(rate >> 8)); dsp((u8)rate);
	dsp((u8)((d->bits == 16 ? 0xB6 : 0xC6) | (input ? 8 : 0)));
	dsp((u8)((d->bits == 16 ? 0x10 : 0) | (d->channels == 2 ? 0x20 : 0)));
	dsp((u8)n); dsp((u8)(n >> 8));
	dma_mask(d,0);
}

/* bytes of the DMA buffer that are left */
static unsigned left(const struct dir *d) {
	const unsigned port = d->dma < 4 ? (d->dma & 3) * 2 + 1 : 0xC2 + (d->dma & 3) * 4;
	unsigned v;

	_disable();
	outp(d->dma < 4 ? 0x0C : 0xD8,0);
	v = inp(port); v |= inp(port) << 8;
	_enable();
	return d->dma < 4 ? v : v * 2;
}

/* blocks in n ms */
static unsigned blocks(const struct dir *d,u32 n) {
	return (unsigned)(n * rate / 100 * (d->channels * (d->bits / 8)) / (10UL * BLOCK));
}

/* both run for a while: do the interrupts of each come as often as they should? */
static void run(const char *what,unsigned n,int playing,int recording) {
	unsigned p,r,wp,wr;
	u32 t = ms();

	_disable(); p = play.irqs; r = rec.irqs; _enable();
	wait_ms(n);
	_disable(); p = play.irqs - p; r = rec.irqs - r; _enable();
	t = ms() - t;
	wp = playing ? blocks(&play,t) : 0; wr = recording ? blocks(&rec,t) : 0;
	out("info %s: %lu ms, %u of %u blocks played, %u of %u recorded",what,t,p,wp,r,wr);
	check((playing ? p + 1 >= wp && p <= wp + 1 : p == 0) && (recording ? r + 1 >= wr && r <= wr + 1 : r == 0),what);
}

/* a tone with whole periods in the buffer, near 2 kHz */
static void tone(void) {
	const unsigned frames = SIZE / (play.channels * (play.bits / 8));
	const unsigned periods = (unsigned)((2000UL * frames + rate / 2) / rate);
	unsigned i,c;

	for (i=0;i < frames;i++) {
		const int v = (int)(16000.0 * sin(2.0 * 3.14159265358979 * (double)((u32)i * periods % frames) / frames));

		for (c=0;c < play.channels;c++) {
			if (play.bits == 16) ((short far*)play.mem)[i * play.channels + c] = v;
			else play.mem[i * play.channels + c] = (u8)((v >> 8) + 128);
		}
	}
	out("info %u periods in %u samples",periods,frames);
}

/* start or end the WAV capture: 4 into register C54010h of the integration device */
static void capture(void) {
	static const u8 reg[4] = { 0x10,0x40,0xC5,0x00 };
	int i;

	outp(0x2A,0);
	for (i=0;i < 4;i++) outp(0x28,reg[i]);
	for (i=0;i < 4;i++) outp(0x29,i ? 0 : 4);
}

static void state(void) {
	FILE *f;

	fclose(fopen("SAVE.NOW","w"));
	wait_ms(2000);
	/* the runner has saved the state. End everything, then it loads the state: the program goes on in the line above */
	f = fopen("LOAD.NOW","r");
	if (f == NULL) {
		dsp_reset();
		dma_mask(&play,1); dma_mask(&rec,1);
		fclose(fopen("LOAD.NOW","w"));
		wait_ms(20000);
		check(0,"the state was loaded");
		return;
	}
	fclose(f);
	run("after the state was loaded",1500,1,1);
}

int main(int argc,char **argv) {
	const char *order = argc > 6 ? argv[6] : "play";
	const int first_rec = !strcmp(order,"rec");
	struct dir *a = first_rec ? &rec : &play,*b = first_rec ? &play : &rec;
	unsigned seg,major,minor,vector,v;
	u8 old_mask;
	u16 port;
	u32 lin,t;
	unsigned n;
	int file;

	lf = fopen("SBDUPLEX.LOG","w");
	if (argc < 6) { check(0,"arguments"); return 1; }
	rate = atoi(argv[1]);
	play.bits = atoi(argv[2]); play.channels = atoi(argv[3]);
	rec.bits = atoi(argv[4]); rec.channels = atoi(argv[5]);
	/* 32 KB for the DMA buffers inside of 64 KB of the address space */
	if (_dos_allocmem(0x1000,&seg)) { check(0,"memory"); return 1; }
	lin = (u32)seg << 4;
	if ((lin & 0xFFFF) > 0x10000UL - 2UL * SIZE) lin = (lin + 0xFFFF) & ~0xFFFFUL;
	play.mem = (u8 far*)MK_FP((u16)(lin >> 4),0);
	rec.mem = play.mem + SIZE;
	_fmemset(play.mem,0x55,2 * SIZE);
	if (_dos_allocmem(KEEP / 16,&seg)) { check(0,"memory"); return 1; }
	keep = (u8 far*)MK_FP(seg,0);

	check(dsp_reset(),"reset of the DSP");
	dsp(0xE1); major = dsp_read(); minor = dsp_read();
	v = mixer(0x80) & 15; irq = v & 1 ? 2 : v & 2 ? 5 : v & 4 ? 7 : 10;
	v = mixer(0x81);
	play.mask = play.bits == 16 ? 2 : 1; rec.mask = rec.bits == 16 ? 2 : 1;
	(play.bits == 16 ? &rec : &play)->dma = v & 1 ? 0 : v & 2 ? 1 : 3;
	(play.bits == 16 ? &play : &rec)->dma = v & 0x20 ? 5 : v & 0x40 ? 6 : 7;
	out("info DSP %u.%02u, IRQ %u, playback on DMA %u, recording on DMA %u",major,minor,irq,play.dma,rec.dma);
	check(major == 4 && (v & 0xE0) != 0,"a Sound Blaster 16 with a 16 bit DMA channel");
	tone();

	vector = irq < 8 ? 8 + irq : 0x68 + irq; port = irq < 8 ? 0x21 : 0xA1;
	old_irq = _dos_getvect(vector);
	_dos_setvect(vector,on_sb);
	old_mask = (u8)inp(port);
	outp(port,old_mask & ~(1 << (irq & 7)));

	capture();
	start(a);
	run("only one transfer",700,!first_rec,first_rec);
	start(b);
	run("both",2000,1,1);
	t = ms();
	while (kept < KEEP && ms() - t < 10000) ;
	check(kept >= KEEP,"the recording is complete");
	if (_dos_creat("REC.RAW",0,&file) == 0) { _dos_write(file,keep,KEEP,&n); _dos_close(file); }
	if (!strcmp(order,"state")) state();

	/* interrupts are off for some blocks, then the handler takes only one of the two at a time. The card waits until
	 * the interrupt is acknowledged, both have to go on after that. */
	single = 1;
	_disable();
	for (n=0;n < 1200;n++) {	/* 1 ms each, counter 0 */
		u16 c0,c;

		outp(0x43,0); c0 = (u16)inp(0x40); c0 |= inp(0x40) << 8;
		do { outp(0x43,0); c = (u16)inp(0x40); c |= inp(0x40) << 8; } while ((u16)(c0 - c) < 1193);
	}
	_enable();
	wait_ms(200);
	run("after a time without interrupts",1500,1,1);
	single = 0;

	/* halt and continue only the recording, then only the playback */
	dsp(rec.bits == 16 ? 0xD5 : 0xD0);
	v = left(&rec);
	run("recording halted",1000,1,0);
	check(left(&rec) == v,"its DMA channel stands still");
	dsp(rec.bits == 16 ? 0xD6 : 0xD4);
	run("recording continued",1000,1,1);
	dsp(play.bits == 16 ? 0xD5 : 0xD0);
	v = left(&play);
	run("playback halted",1000,0,1);
	check(left(&play) == v,"its DMA channel stands still");
	dsp(play.bits == 16 ? 0xD6 : 0xD4);
	run("playback continued",1000,1,1);

	/* the same with the mask of the DMA channel */
	dma_mask(&rec,1);
	run("DMA channel of the recording masked",1000,1,0);
	dma_mask(&rec,0);
	run("and not masked",1000,1,1);

	/* end of the auto-init mode: the block ends, and this is the last interrupt */
	n = rec.irqs;
	dsp(rec.bits == 16 ? 0xD9 : 0xDA);
	wait_ms((unsigned)(1100UL * BLOCK / (rec.channels * (rec.bits / 8)) / rate));
	check(rec.irqs == n + 1,"the recording ends with its block");
	run("then only the playback",1000,1,0);
	n = play.irqs;
	dsp(play.bits == 16 ? 0xD9 : 0xDA);
	wait_ms((unsigned)(1100UL * BLOCK / (play.channels * (play.bits / 8)) / rate));
	check(play.irqs == n + 1,"the playback ends with its block");

	/* a reset ends both */
	start(a); start(b);
	run("both again",1000,1,1);
	check(dsp_reset(),"reset of the DSP");
	run("after the reset",700,0,0);
	check(empty == 0,"no interrupts without a reason in 82h");
	capture();
	/* also not if the block ends at the time of the reset */
	block = 256;
	for (n=0;n < 200;n++) { start(&play); wait_ms(3 + n % 5); dsp_reset(); }
	out("info %u interrupts without a reason after 200 resets",empty);
	check(empty == 0,"none after a reset");

	dma_mask(&play,1); dma_mask(&rec,1);
	outp(port,old_mask);
	_dos_setvect(vector,old_irq);
	out(errors ? "%d errors\nFAILED" : "PASSED",errors);
	fclose(lf);
	return errors != 0;
}
