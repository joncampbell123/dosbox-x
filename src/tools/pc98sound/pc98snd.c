/* pc98snd.c: sound recording on the PC-98, for pc98sound.py
 *
 *   pc98snd 86 <A46Ah format in hex> <rate code>    the PCM part of the PC-9801-86, interrupts of the FIFO
 *   pc98snd mix <sector>                            the same with FM music and the audio track of the CD from there
 *   pc98snd play                                    playback with interrupts of the FIFO and a handler that takes its time
 *   pc98snd over                                    the same without reading: FIFO full, overflow, reset
 *   pc98snd wss <irq> <dma> <format in hex>         the CS4231 of the later PC-9821 models: capture and playback by DMA
 *   pc98snd sb <irq> <dma> <bits> <channels> [old]  the PC-98 Sound Blaster 16 at D2h: recording and playback by DMA,
 *                                                   old: with the commands of the Sound Blaster 2.0, 8 bit mono
 *   pc98snd state                                   for a save state: the CS4231 is moved, and has to be there afterwards
 *
 * The result is in PC98SND.LOG, the recording in REC.RAW. Build (Open Watcom): wcl -bt=dos -ml -3 pc98snd.c */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <fcntl.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef int i16;
typedef unsigned long u32;

#define SIZE	32768U

static FILE *lf;
static int errors;
static u8 far *mem;
static volatile unsigned pos,irqs,lost;
static unsigned block = 2048;
static u16 wss = 0xF40;
static void (__interrupt __far *old_irq)(void);
static u8 old_mask;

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

/* the time stamp counter: 24 bits, 307.2 kHz. 5Ch has the bits 15-0, 5Eh 23-8 */
static u32 stamp(void) {
	u16 a,b;

	do { a = inpw(0x5E); b = inpw(0x5C); } while (((a ^ inpw(0x5E)) >> 8) != 0);
	return ((u32)(a >> 8) << 16) | b;
}

static u32 since(u32 start) {
	return (stamp() - start) & 0xFFFFFFUL;
}

static void wait_ms(unsigned ms) {
	const u32 start = stamp();

	while (since(start) < ms * 307UL) ;
}

static void eoi(unsigned irq) {
	if (irq >= 8) outp(0x08,0x20);
	outp(0x00,0x20);
}

static void hook(unsigned irq,void (__interrupt __far *f)(void)) {
	const u16 port = irq < 8 ? 0x02 : 0x0A;

	old_irq = _dos_getvect(8 + irq);
	_dos_setvect(8 + irq,f);
	old_mask = (u8)inp(port);
	outp(port,old_mask & ~(1 << (irq & 7)));
}

static void unhook(unsigned irq) {
	outp(irq < 8 ? 0x02 : 0x0A,old_mask);
	_dos_setvect(8 + irq,old_irq);
}

static void save(void) {
	int file;
	unsigned n;

	if (_dos_creat("REC.RAW",0,&file) == 0) { _dos_write(file,mem,SIZE,&n); _dos_close(file); }
}

/* ---- PC-9801-86 */

static void __interrupt __far on_86(void) {
	unsigned i;

	if (inp(0xA468) & 0x10) {
		irqs++;
		if (inp(0xA466) & 0x20) lost++;
		for (i=0;i < block && pos < SIZE;i++) mem[pos++] = (u8)inp(0xA46C);
		outp(0xA468,inp(0xA468) & ~0x10);
		outp(0xA468,inp(0xA468) | 0x10);
	}
	eoi(12);
}

static void start_86(u8 format,u8 rate) {
	outp(0xA460,inp(0xA460) | 1);
	outp(0xA46A,format);
	outp(0xA468,rate | 0x48); outp(0xA468,rate | 0x40);	/* reset the FIFO */
	outp(0xA468,rate | 0x50); outp(0xA468,rate | 0x70);
	outp(0xA46A,block / 128 - 1);
}

static void board_86(u8 format,u8 rate) {
	static const u16 rates[8] = { 44100,33075,22050,16538,11025,8268,5513,4134 };
	const unsigned frame = ((format & 0x30) == 0x30 ? 2 : 1) * ((format & 0x40) ? 1 : 2);
	const u32 expected = SIZE * 10000UL / rates[rate] / frame;
	u32 t;

	out("info ID %02X, 1/10 ms expected: %lu",inp(0xA460),expected);
	start_86(format,rate);
	check((inp(0xA466) & 0xE0) == 0x40,"the FIFO is empty at the start");
	hook(12,on_86);
	t = stamp();
	outp(0xA468,rate | 0xF0);
	while (pos < SIZE && since(t) < 307200UL * 10) ;
	t = since(t);
	outp(0xA468,rate);
	unhook(12);
	t = t * 10 / 307;
	out("info %u bytes, %u interrupts, %lu 1/10 ms",pos,irqs,t);
	check(pos == SIZE,"the recording is complete");
	check(irqs == SIZE / block && lost == 0,"interrupts");
	check(t > expected / 20 * 19 && t < expected / 20 * 21,"speed");
	save();
}

/* ---- the CD, for the recording of the input mixer: a tone in an audio track */

#pragma pack(push,1)
static struct { u8 len,unit,command; u16 status; u8 reserved[8]; u8 mode; u32 start,count; } cd_request;
#pragma pack(pop)

static int cd_command(u8 command,u32 start) {
	union REGS r;
	struct SREGS s;

	memset(&cd_request,0,sizeof(cd_request));
	cd_request.len = sizeof(cd_request); cd_request.command = command;
	cd_request.start = start; cd_request.count = 75UL * 60;
	segread(&s);
	r.x.ax = 0x1510; r.x.cx = 3;
	s.es = FP_SEG((void far*)&cd_request); r.x.bx = FP_OFF((void far*)&cd_request);
	int86x(0x2F,&r,&r,&s);
	return !(cd_request.status & 0x8000);
}

static void opn(u8 reg,u8 v) {
	while (inp(0x188) & 0x80) ;
	outp(0x188,reg);
	while (inp(0x188) & 0x80) ;
	outp(0x18A,v);
}

static void fm_and_cd(u32 cd_start) {
	unsigned i;

	check(cd_command(0x84,cd_start),"the CD plays");
	outp(0xA460,inp(0xA460) | 1);
	opn(0x29,0x80); opn(0xB0,0x07); opn(0xB4,0xC0);
	for (i=0x30;i < 0x3E;i += 4) {
		opn(i,1); opn(i + 0x10,i == 0x30 ? 0 : 0x7F); opn(i + 0x20,0x1F); opn(i + 0x30,0); opn(i + 0x40,0); opn(i + 0x50,0x0F);
		opn(i + 0x60,0);
	}
	opn(0xA4,(4 << 3) | 2); opn(0xA0,0xC5);
	opn(0x28,0x10);
}

/* FM music, the CD and the recording source with different volumes. The runner knows the steps too. */
static void mixer_86(u32 cd_start) {
	/* A466h, 0 is the loudest. The last one has no sound in the output, which must not matter */
	static const u8 step[][2] = { { 0,0 },{ 0,15 },{ 15,0 },{ 5,10 },{ 15,15 },{ 5,10 } };
	unsigned i,n;
	char name[16];
	int file;

	fm_and_cd(cd_start);
	for (i=0;i < sizeof(step) / sizeof(step[0]);i++) {
		outp(0xA466,0x20 | step[i][0]); outp(0xA466,0x60 | step[i][1]);
		if (i == 5) { outp(0xA466,0x0F); outp(0xA466,0x4F); outp(0xA66E,1); }
		wait_ms(50);
		pos = 0; irqs = 0;
		board_86(0x32,1);
		sprintf(name,"MIX%u.RAW",i);
		if (_dos_creat(name,0,&file) == 0) { _dos_write(file,mem,SIZE,&n); _dos_close(file); }
	}
	opn(0x28,0);
	cd_command(0x85,0);
}

/* The volumes of the output: FM music, the CD and the PCM, 300 ms each. The runner knows the steps too. */
static void volume_86(u32 cd_start) {
	static const u8 step[][4] = {	/* FM, CD, PCM, mute */
		{ 0,0,0,0 },{ 0,15,15,0 },{ 15,0,15,0 },{ 15,15,0,0 },{ 5,10,10,0 },{ 0,0,0,1 },{ 0,0,0,0 },{ 15,15,15,0 } };
	static const i16 sine[11] = { 0,3244,5458,5939,4535,1690,-1690,-4535,-5939,-5458,-3244 };	/* 1002 Hz */
	unsigned i,n = 0,full = 0;
	u32 t;
	i16 v;

	check((inp(0xA66E) & 1) == 0,"not muted at the start");
	outp(0xA66E,1);
	check((inp(0xA66E) & 1) == 1,"A66Eh can be read");
	fm_and_cd(cd_start);
	outp(0xA468,0x0C); outp(0xA468,0x04);		/* reset the FIFO, 11025 Hz */
	outp(0xA46A,0xB2);				/* 16 bits, stereo */
	for (i=0;i < sizeof(step) / sizeof(step[0]);i++) {
		outp(0xA466,step[i][0]); outp(0xA466,0x40 | step[i][1]); outp(0xA466,0xA0 | step[i][2]);
		outp(0xA66E,step[i][3]);
		t = stamp();
		while (since(t) < 307200UL / 1000 * 300) {
			if (inp(0xA466) & 0x80) { full = 1; continue; }
			v = sine[n]; n = (n + 1) % 11;
			outp(0xA46C,v >> 8); outp(0xA46C,v & 255); outp(0xA46C,v >> 8); outp(0xA46C,v & 255);
			outp(0xA468,0x84);
		}
	}
	opn(0x28,0);
	outp(0xA468,0x04);
	check(full,"the FIFO becomes full");
	cd_command(0x85,0);
}

static void overflow_86(void) {
	unsigned i,n;

	start_86(0x32,0);
	outp(0xA468,0xF0);
	wait_ms(100);
	check((inp(0xA466) & 0xE0) == 0x00,"100 ms: neither empty nor full");
	check((inp(0xA468) & 0x10) != 0,"100 ms: interrupt request");
	wait_ms(200);
	check((inp(0xA466) & 0xE0) == 0xA0,"300 ms: full, and sound was lost");
	outp(0xA468,0x70);					/* stop */
	for (n=0;n < 40000U && !(inp(0xA466) & 0x40);n++) i = inp(0xA46C);
	out("info %u bytes were in the FIFO",n);
	check(n > 32760U && n <= 32768U,"size of the FIFO");
	outp(0xA468,0x48); outp(0xA468,0x40);
	check((inp(0xA466) & 0xE0) == 0x40,"reset");
	outp(0xA468,0);
	(void)i;
}

/* Playback, 8 bit stereo at 11025 Hz, 1 KB for each interrupt at 512 bytes. Like the one of PC-98 DOOM the handler allows
 * interrupts before it prepares the data, and clears the request at the end: there must be no second one until then. */
static volatile unsigned busy,nested;
static int clear_request;

static void __interrupt __far on_play(void) {
	unsigned i;

	if (busy) { nested++; eoi(12); return; }
	busy = 1;
	irqs++;
	eoi(12);
	_enable();
	wait_ms(5);
	for (i=0;i < 1024;i++) outp(0xA46C,0);
	if (clear_request) { outp(0xA468,0xA4); outp(0xA468,0xB4); }
	_disable();
	busy = 0;
}

static void play_86(void) {
	unsigned i;
	u32 t;

	for (clear_request=1;clear_request >= 0;clear_request--) {
		irqs = nested = busy = 0;
		outp(0xA468,0x0C); outp(0xA468,0x04);		/* reset the FIFO, 11025 Hz */
		outp(0xA46A,0xF2);				/* 8 bits, stereo */
		for (i=0;i < 1024;i++) outp(0xA46C,0);
		outp(0xA468,0x34);
		outp(0xA46A,512 / 128 - 1);
		hook(12,on_play);
		t = stamp();
		outp(0xA468,0xB4);
		while (since(t) < 307200UL * 2) ;
		outp(0xA468,0x04);
		unhook(12);
		out("info %u interrupts in 2 s, %u while the handler was busy",irqs,nested);
		check(irqs >= 42 && irqs <= 44,clear_request ? "interrupts" : "interrupts, the request is never cleared");
		check(nested == 0,"none while the handler is busy");
	}
}

/* ---- CS4231 */

static unsigned wss_irq;

static void put(u8 reg,u8 v) { outp(wss + 4,reg); outp(wss + 5,v); }
static u8 get(u8 reg) { outp(wss + 4,reg); return (u8)inp(wss + 5); }

static void __interrupt __far on_wss(void) {
	if (inp(wss + 6) & 1) { irqs++; outp(wss + 6,0); }
	eoi(wss_irq);
}

static void dma_start(unsigned ch,u8 mode) {
	static const u8 page_port[4] = { 0x27,0x21,0x23,0x25 };
	const u32 lin = ((u32)FP_SEG(mem) << 4) + FP_OFF(mem);

	outp(0x15,4 | ch); outp(0x19,0); outp(0x17,mode | ch);
	outp(1 + ch * 4,(u8)lin); outp(1 + ch * 4,(u8)(lin >> 8));
	outp(3 + ch * 4,(u8)(SIZE - 1)); outp(3 + ch * 4,(u8)((SIZE - 1) >> 8));
	outp(page_port[ch],(u8)(lin >> 16));
	outp(0x15,ch);
}

static u16 dma_left(unsigned ch) {
	u16 v;

	_disable(); outp(0x19,0); v = (u16)inp(3 + ch * 4); v |= inp(3 + ch * 4) << 8; _enable();
	return v;
}

static void format_wss(u8 reg,u8 v) {
	outp(wss + 4,0x40 | reg); outp(wss + 5,v);
	while (inp(wss + 4) & 0x80) ;
	outp(wss + 4,reg);
	while (get(0x0B) & 0x20) ;
}

static void test_wss(unsigned irq,unsigned dma,u8 format) {
	const unsigned frame = ((format & 0x10) ? 2 : 1) * ((format & 0x40) ? 2 : 1);
	const u32 expected = SIZE * 1000UL / 22050 / frame;
	u8 cfg = 0;
	unsigned i;
	u32 t;

	out("info A460h %02X, 0C24h %02X, 0F40h %02X, 0F43h %02X",inp(0xA460),inp(0xC24),inp(wss),inp(wss + 3));
	check(inp(wss + 3) == 4,"ID of the Windows Sound System");
	switch (irq) { case 3: cfg = 1; break; case 6: cfg = 2; break; case 10: cfg = 3; break; case 12: cfg = 4; break; }
	cfg = (u8)((cfg << 3) | (dma == 3 ? 3 : dma + 1));
	check(inp(wss) == cfg,"IRQ and DMA channel of dosbox.conf");
	outp(wss,0); outp(wss,cfg);
	put(0x0C,0x40);
	check((get(0x0C) & 0x4F) == 0x4A,"the CS4231");

	wss_irq = irq;
	hook(irq,on_wss);
	put(0,0); put(1,0);					/* line in */
	format_wss(8,(u8)(format | 0x07));			/* 22050 Hz */
	format_wss(0x1C,format);
	i = SIZE / frame / 4 - 1;
	put(0x1F,(u8)i); put(0x1E,(u8)(i >> 8));		/* an interrupt for every quarter */
	put(0x0A,2);
	dma_start(dma,0x44);
	irqs = 0;
	t = stamp();
	put(9,0x06);						/* capture, one DMA channel */
	wait_ms((unsigned)(expected / 2));
	i = dma_left(dma);
	out("info %u of %u bytes left after half of the time",i,SIZE);
	check(i > SIZE / 20 * 8 && i < SIZE / 20 * 12,"speed");
	while (irqs < 4 && since(t) < 307200UL * 5) ;
	put(9,0x04);
	check(irqs == 4,"interrupts of the recording");
	save();

	/* the recording again as sound, 4 times: the runner looks for it in the output of DOSBox-X */
	put(6,0); put(7,0);
	i = SIZE / frame - 1;
	put(0x0F,(u8)i); put(0x0E,(u8)(i >> 8));
	dma_start(dma,0x58);
	irqs = 0;
	put(9,0x05);
	t = stamp();
	while (irqs < 4 && since(t) < 307200UL * 10) ;
	t = since(t) / 307;
	put(9,0x04);
	out("info played in %lu ms, %lu expected",t,expected * 4);
	check(irqs == 4 && t > expected / 5 * 19 && t < expected / 5 * 21,"interrupts of the playback");

	/* no interrupt and no DMA channel */
	outp(wss,0);
	dma_start(dma,0x58);
	irqs = 0;
	put(0x0F,10); put(0x0E,0);
	put(9,0x05);
	wait_ms(50);
	put(9,0x04);
	check(irqs == 0 && inp(wss) == 0,"nothing after 0 in 0F40h");
	outp(wss + 6,0);
	outp(wss,cfg);
	unhook(irq);
}

/* ---- Sound Blaster 16 for the PC-98: the registers are 100h apart, 16 bit sound has an 8 bit DMA channel too */

#define SB(reg)		(0x20D2 + ((reg) << 8))

static unsigned sb_irq,sb_wrong;
static u8 sb_bit;

static void dsp(u8 v) {
	while (inp(SB(0xC)) & 0x80) ;
	outp(SB(0xC),v);
}

static int dsp_read(void) {
	unsigned i;

	for (i=0;i < 20000;i++) if (inp(SB(0xE)) & 0x80) return inp(SB(0xA));
	return -1;
}

static int sb_reset(void) {
	outp(SB(6),1); wait_ms(1); outp(SB(6),0);
	return dsp_read() == 0xAA;
}

static u8 mixer(u8 reg) { outp(SB(4),reg); return (u8)inp(SB(5)); }

static void __interrupt __far on_sb(void) {
	const u8 st = mixer(0x82) & 3;

	if (st == sb_bit) irqs++;
	else sb_wrong++;
	if (st & 1) inp(SB(0xE));
	if (st & 2) inp(SB(0xF));
	eoi(sb_irq);
}

static void sb_start(int input,unsigned bits,unsigned channels,int old,unsigned samples) {
	samples--;
	if (old) {
		dsp(0x40); dsp((u8)(256 - 1000000UL / 22222));
		dsp(0x48); dsp((u8)samples); dsp((u8)(samples >> 8));
		dsp(input ? 0x2C : 0x1C);
	}
	else {
		dsp(input ? 0x42 : 0x41); dsp(22050 >> 8); dsp((u8)22050);
		dsp((u8)((bits == 16 ? 0xB6 : 0xC6) | (input ? 8 : 0)));		/* auto-init with FIFO */
		dsp((u8)((bits == 16 ? 0x10 : 0) | (channels == 2 ? 0x20 : 0)));	/* 16 bit is signed, 8 bit is not */
		dsp((u8)samples); dsp((u8)(samples >> 8));
	}
}

static void sb_end(unsigned bits) {
	dsp(bits == 16 ? 0xD9 : 0xDA);
	sb_reset();
}

static void test_sb(unsigned irq,unsigned dma,unsigned bits,unsigned channels,int old) {
	const unsigned frame = channels * (bits / 8);
	const u32 expected = SIZE * 1000UL / (old ? 22222 : 22050) / frame;
	const u8 irq_code = (u8)(irq == 3 ? 1 : irq == 10 ? 2 : irq == 12 ? 4 : 8);
	unsigned i,major;
	u32 t;

	check(sb_reset(),"reset of the DSP");
	dsp(0xE1); major = dsp_read(); i = dsp_read();
	out("info DSP %u.%02u, mixer 80h %02X, 81h %02X",major,i,mixer(0x80),mixer(0x81));
	check(major == 4,"version of the DSP");
	check((mixer(0x80) & 15) == irq_code,"IRQ in the mixer");
	check((mixer(0x81) & 3) == (dma == 0 ? 1 : 2),"DMA channel in the mixer");

	sb_irq = irq; sb_bit = bits == 16 ? 2 : 1;
	hook(irq,on_sb);
	dma_start(dma,0x44);
	irqs = 0;
	t = stamp();
	sb_start(1,bits,channels,old,SIZE / (bits / 8) / 4);		/* an interrupt for every quarter */
	wait_ms((unsigned)(expected / 2));
	i = dma_left(dma);
	out("info %u of %u bytes left after half of the time",i,SIZE);
	check(i > SIZE / 20 * 8 && i < SIZE / 20 * 12,"speed");
	while (irqs < 4 && since(t) < 307200UL * 5) ;
	t = since(t) / 307;
	wait_ms(5);
	sb_end(bits);
	out("info %u interrupts in %lu ms, %lu expected, %u of another kind",irqs,t,expected,sb_wrong);
	check(irqs == 4 && sb_wrong == 0,"interrupts of the recording");
	save();

	dma_start(dma,0x58);
	dsp(0xD1);
	irqs = 0;
	t = stamp();
	sb_start(0,bits,channels,old,SIZE / (bits / 8));
	while (irqs < 4 && since(t) < 307200UL * 10) ;
	t = since(t) / 307;
	sb_end(bits);
	out("info played in %lu ms, %lu expected",t,expected * 4);
	check(irqs == 4 && sb_wrong == 0 && t > expected / 5 * 19 && t < expected / 5 * 21,"interrupts of the playback");
	unhook(irq);
}

static void move_wss(u16 to) {
	outp(0xC24,0xE0);
	outp(0xC2B,(u8)to); outp(0xC2D,(u8)(to >> 8));
}

static void test_state(void) {
	unsigned i;

	check(inp(0xC2B) == 0x40 && inp(0xC2D) == 0x0F,"address in 0C2Bh and 0C2Dh");
	move_wss(0x1F40);
	check(inp(0xF43) == 0xFF && inp(0x1F43) == 4,"moved to 1F40h");
	wss = 0x1F40;
	put(6,0x15); outp(wss,0x09);
	fclose(fopen("SAVE.NOW","w"));
	wait_ms(3000);
	/* the runner has saved the state. Change everything, then it loads it: the program goes on in the lines above */
	if (inp(0x1F43) == 4 && get(6) == 0x15 && inp(wss) == 0x09) {
		FILE *f = fopen("LOAD.NOW","r");

		if (f == NULL) {
			move_wss(0x0F40); wss = 0x0F40;
			put(6,0x01); outp(wss,0x22);
			fclose(fopen("LOAD.NOW","w"));
			for (i=0;i < 15;i++) wait_ms(1000);
			check(0,"the state was loaded");
			return;
		}
		fclose(f);
	}
	else check(0,"the state has the registers");
	check(inp(0xF43) == 0xFF,"nothing is at 0F40h");
}

int main(int argc,char **argv) {
	const char *what = argc > 1 ? argv[1] : "86";
	unsigned seg;
	u32 lin;

	lf = fopen("PC98SND.LOG","w");
	if (_dos_allocmem(0x1000,&seg)) { check(0,"memory"); return 1; }
	mem = (u8 far*)MK_FP(seg,0);
	lin = ((u32)FP_SEG(mem) << 4) + FP_OFF(mem);
	if ((lin & 0xFFFF) > 0x10000UL - SIZE) mem = (u8 far*)MK_FP(FP_SEG(mem) + (u16)((0x10000UL - (lin & 0xFFFF) + 15) >> 4),FP_OFF(mem));
	_fmemset(mem,0x55,SIZE);
	if (!strcmp(what,"over")) overflow_86();
	else if (!strcmp(what,"play")) play_86();
	else if (!strcmp(what,"mix")) mixer_86(strtoul(argv[2],NULL,10));
	else if (!strcmp(what,"vol")) volume_86(strtoul(argv[2],NULL,10));
	else if (!strcmp(what,"state")) test_state();
	else if (!strcmp(what,"wss")) test_wss(atoi(argv[2]),atoi(argv[3]),(u8)strtoul(argv[4],NULL,16));
	else if (!strcmp(what,"sb")) test_sb(atoi(argv[2]),atoi(argv[3]),atoi(argv[4]),atoi(argv[5]),argc > 6);
	else {
		outp(0xA466,0x60);		/* the line input for the recording, silent after a reset */
		board_86(argc > 2 ? (u8)strtoul(argv[2],NULL,16) : 0x32,argc > 3 ? (u8)atoi(argv[3]) : 0);
	}
	out(errors ? "%d errors\nFAILED" : "PASSED",errors);
	fclose(lf);
	return errors != 0;
}
