/* SCSITEST: test of the Adaptec AHA-1542B SCSI host adapter under DOS, for DOSBox-X's [scsi] type=aha1542b.
 *
 * scsitest.py makes the disc: a CD-ROM image as SCSI ID 3 whose sectors from 32 on are filled with 32 bit words that
 * count up over the whole disc. Checked are
 *   - the status after a reset, the signature, inquiry, configuration and echo, an invalid adapter command
 *   - INQUIRY, READ CAPACITY, READ TOC, MODE SENSE with a block descriptor
 *   - READ(10) with a scatter/gather list and READ(6), with the data
 *   - too few data with and without the residual length, an error with automatic sense data, another logical unit
 *   - the selection time-out of an ID without a drive, and how long it takes
 *   - two commands for one drive, aborting a command, a SCSI bus reset with its unit attention
 *   - 4 MB read in blocks of 32 KB (scsitest.py --savestate saves and loads a state meanwhile)
 * Every command must end with an interrupt.
 *
 * SCSITEST 1542cp: the same with type=aha1542cp, which has another board ID.
 * Writes SCSITEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 scsitest.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <malloc.h>

#define BOXES		4
#define BUFSIZE		32768u
#define DATA_LBA	32ul

typedef unsigned char u8;

#pragma pack(1)
struct ccb {
	u8 op, ctrl, cdblen, senselen;
	u8 len[3], addr[3], link[3], linkid;
	u8 host, target, res[2];
	u8 cdb[12];
	u8 sense[32];
};
struct seg { u8 len[3], addr[3]; };
#pragma pack()

static FILE *lg;
static int ok = 1;
static unsigned base = 0x334;
static int irq = 0;
static volatile unsigned mb_irqs, cmd_irqs, odd_irqs;
static u8 far *boxes;			/* 4 out, 4 in */
static int mbo, mbi;
static u8 far *buf;
static struct ccb far *cc;		/* two of them */
static struct seg far *segs;

static unsigned long ticks(void) { return *((volatile unsigned long far *)MK_FP(0x40,0x6C)); }

static unsigned long phys(void far *p) { return ((unsigned long)FP_SEG(p) << 4) + FP_OFF(p); }

static void put3(u8 far *p,unsigned long v) { p[0] = (u8)(v >> 16); p[1] = (u8)(v >> 8); p[2] = (u8)v; }

static unsigned long get3(u8 far *p) { return ((unsigned long)p[0] << 16) | ((unsigned)p[1] << 8) | p[2]; }

static void check(const char *what,unsigned long got,unsigned long want) {
	fprintf(lg,"%-44s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) { fprintf(lg,"%-44s %08lxh\n","    expected",want); ok = 0; }
}

static void __interrupt __far irq_handler(void) {
	u8 f = (u8)inp(base + 2);
	if (f == 0x81) mb_irqs++;
	else if (f == 0x84) cmd_irqs++;
	else odd_irqs++;
	outp(base,0x20);
	outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* adapter command with parameters and an answer, returns the number of answer bytes, -1 if it does not end */
static int adapter(u8 cmd,const u8 *par,int npar,u8 *ans,int nans) {
	unsigned long t = ticks();
	unsigned before = cmd_irqs;
	int n = 0, i;
	outp(base + 1,cmd);
	for (i = 0; i < npar; i++) outp(base + 1,par[i]);
	for (;;) {
		u8 s = (u8)inp(base);
		if (s & 0x04) { u8 v = (u8)inp(base + 1); if (n < nans) ans[n] = v; n++; }
		else if (s & 0x10) break;
		if (ticks() - t > 18) return -1;
	}
	while (irq != 0 && cmd_irqs == before) if (ticks() - t > 18) return -1;
	return n;
}

static void fill(struct ccb far *c,int op,int id,int lun,int dir,const u8 *cdb,int cdblen,unsigned long len,void far *data) {
	_fmemset(c,0,sizeof(*c));
	c->op = (u8)op;
	c->ctrl = (u8)((id << 5) | dir | lun);
	c->cdblen = (u8)cdblen;
	c->senselen = 18;
	put3(c->len,len);
	put3(c->addr,phys(data));
	_fmemcpy(c->cdb,cdb,cdblen);
	c->host = c->target = 0xEE;
}

static void mailbox(int code,struct ccb far *c) {
	u8 far *b = boxes + mbo * 4;
	while (b[0] != 0);
	put3(b + 1,phys(c));
	b[0] = (u8)code;
	mbo = (mbo + 1) % BOXES;
	outp(base + 1,0x02);
}

/* wait for the next answer: its code, or -1; *which gets the CCB's address */
static int answer(unsigned long *which) {
	volatile u8 far *b = boxes + (BOXES + mbi) * 4;
	unsigned long t = ticks();
	int code;
	while (b[0] == 0) if (ticks() - t > 91) return -1;
	code = b[0];
	if (which) *which = get3((u8 far *)b + 1);
	b[0] = 0;
	mbi = (mbi + 1) % BOXES;
	return code;
}

static int run(int op,int id,int lun,int dir,const u8 *cdb,int cdblen,unsigned long len,void far *data) {
	unsigned long w = 0;
	int c;
	fill(cc,op,id,lun,dir,cdb,cdblen,len,data);
	mailbox(1,cc);
	c = answer(&w);
	if (c > 0 && w != phys(cc)) { fprintf(lg,"the answer has another CCB address  WRONG\n"); ok = 0; }
	return c;
}

static unsigned long result(int code) { return ((unsigned long)code << 16) | ((unsigned)cc->host << 8) | cc->target; }

/* key, code and qualifier of the sense data, which are right after the SCSI command */
static unsigned long sense_of(struct ccb far *c) {
	u8 far *s = c->cdb + c->cdblen;
	return ((unsigned long)(s[2] & 15) << 16) | ((unsigned)s[12] << 8) | s[13];
}

static int data_ok(unsigned long lba,unsigned bytes) {
	unsigned long far *p = (unsigned long far *)buf;
	unsigned long v = lba * 512ul;
	unsigned i;
	for (i = 0; i < bytes / 4u; i++) if (p[i] != v + i) return 0;
	return 1;
}

static void read10(u8 *cdb,unsigned long lba,unsigned n) {
	memset(cdb,0,12);
	cdb[0] = 0x28;
	cdb[2] = (u8)(lba >> 24); cdb[3] = (u8)(lba >> 16); cdb[4] = (u8)(lba >> 8); cdb[5] = (u8)lba;
	cdb[7] = (u8)(n >> 8); cdb[8] = (u8)n;
}

int main(int argc,char **argv) {
	void (__interrupt __far *old)(void);
	u8 cdb[12], a[32], par[8], sig[5], mask;
	unsigned long t, w, total, lba;
	unsigned i, n, want_irqs;
	int c, vec;

	const int cp = argc > 1 && strcmp(argv[1],"1542cp") == 0;	/* type=aha1542cp */
	lg = fopen("SCSITEST.LOG","w");
	if (!lg) return 1;

	boxes = (u8 far *)_fmalloc(BOXES * 8);
	cc = (struct ccb far *)_fmalloc(2 * sizeof(struct ccb));
	segs = (struct seg far *)_fmalloc(17 * sizeof(struct seg));
	buf = (u8 far *)_fmalloc(BUFSIZE);
	if (!boxes || !cc || !segs || !buf) { fprintf(lg,"no memory\nFAILED\n"); return 1; }
	_fmemset(boxes,0,BOXES * 8);

	/* reset and adapter commands */
	outp(base,0x80);
	check("status during the self-test",inp(base),0x80);
	t = ticks();
	while ((inp(base) & 0x80) && ticks() - t < 36);
	check("status after it",inp(base),0x30);
	for (i = 0; i < 4; i++) sig[i] = (u8)inp(base + 3);
	sig[4] = 0;
	fprintf(lg,"signature %s\n",sig);
	n = 0;
	for (i = 0; i < 4; i++) n += sig[i];
	check("sum of the signature",n,0x116);
	c = adapter(0x0B,NULL,0,a,3);
	check("configuration: bytes",c,3);
	for (irq = 9; irq < 16 && !(a[1] & (1 << (irq - 9))); irq++);
	fprintf(lg,"DMA channel bits %02xh, IRQ %d\n",a[0],irq);
	check("SCSI ID of the adapter",a[2],7);
	outp(base,0x20);

	vec = 0x70 + irq - 8;
	old = _dos_getvect(vec);
	_dos_setvect(vec,irq_handler);
	mask = (u8)inp(0xA1);
	outp(0xA1,mask & ~(1 << (irq - 8)));
	outp(0x21,inp(0x21) & ~4);

	c = adapter(0x04,NULL,0,a,4);
	check("inquiry: bytes",c,4);
	check("board ID",a[0],cp ? 0x46 : 0x41);
	check("special options",a[1],0x30);
	par[0] = 0x5A;
	c = adapter(0x1F,par,1,a,1);
	check("echo",a[0],0x5A);
	_disable();
	n = cmd_irqs;
	outp(base + 1,0x7E);
	check("status after an invalid command",inp(base),0x31);
	_enable();
	t = ticks();
	while (cmd_irqs == n && ticks() - t < 18);
	check("status after its interrupt",inp(base),0x30);
	check("no mailboxes yet",inp(base) & 0x20,0x20);

	par[0] = BOXES;
	put3(par + 1,phys(boxes));
	check("mailboxes set up",adapter(0x01,par,4,a,0),0);
	check("status",inp(base),0x10);
	mb_irqs = 0;
	want_irqs = 0;

	/* a bus reset: unit attention, once */
	outp(base,0x10);
	memset(cdb,0,12);
	c = run(0,3,0,0x18,cdb,6,0,NULL); want_irqs++;
	check("TEST UNIT READY after a bus reset",result(c),0x040002ul);
	check("sense: unit attention, reset",sense_of(cc),0x062900ul);
	for (i = 0; i < 40; i++) { /* the disc spins up */
		c = run(0,3,0,0x18,cdb,6,0,NULL); want_irqs++;
		if (result(c) == 0x010000ul) break;
		t = ticks();
		while (ticks() - t < 2);
	}
	check("TEST UNIT READY",result(c),0x010000ul);

	/* data in */
	memset(cdb,0,12);
	cdb[0] = 0x12; cdb[4] = 36;
	c = run(0,3,0,0x08,cdb,6,36,buf); want_irqs++;
	check("INQUIRY",result(c),0x010000ul);
	check("device type, ANSI version, format",((unsigned long)buf[0] << 16) | ((unsigned)buf[2] << 8) | buf[3],0x050202ul);
	buf[36] = 0;
	fprintf(lg,"%Fs\n",buf + 8);
	c = run(0,3,0,0x08,cdb,6,100,buf); want_irqs++;
	check("INQUIRY with a longer buffer",result(c),0x041200ul);
	c = run(3,3,0,0x08,cdb,6,100,buf); want_irqs++;
	check("the same with the residual length",result(c),0x010000ul);
	check("residual length",get3(cc->len),64);
	c = run(0,3,0,0x00,cdb,6,100,buf); want_irqs++;
	check("the same without a length check",result(c),0x010000ul);
	c = run(0,3,0,0x08,cdb,6,20,buf); want_irqs++;
	check("INQUIRY with a shorter buffer",result(c),0x041200ul);
	c = run(0,3,0,0x10,cdb,6,36,buf); want_irqs++;
	check("INQUIRY with the wrong direction",result(c),0x041800ul);
	c = run(0,3,1,0x08,cdb,6,36,buf); want_irqs++;
	check("INQUIRY of logical unit 1",result(c),0x010000ul);
	check("device type: not there",buf[0],0x7F);
	c = run(9,3,0,0x08,cdb,6,36,buf); want_irqs++;
	check("bad operation code",result(c),0x041600ul);

	memset(cdb,0,12);
	cdb[0] = 0x25;
	c = run(0,3,0,0x08,cdb,10,8,buf); want_irqs++;
	check("READ CAPACITY",result(c),0x010000ul);
	total = get3(buf + 1) + 1;
	fprintf(lg,"%lu sectors\n",total);
	check("sector length",get3(buf + 5),2048);

	memset(cdb,0,12);
	cdb[0] = 0x43; cdb[8] = 20;
	c = run(0,3,0,0x08,cdb,10,20,buf); want_irqs++;
	check("READ TOC",result(c),0x010000ul);
	check("first and last track",((unsigned)buf[2] << 8) | buf[3],0x0101);

	memset(cdb,0,12);
	cdb[0] = 0x1A; cdb[2] = 0x01; cdb[4] = 255;
	c = run(3,3,0,0x08,cdb,6,255,buf); want_irqs++;
	check("MODE SENSE(6)",result(c),0x010000ul);
	check("block descriptor, block length",((unsigned long)buf[3] << 24) | get3(buf + 9),0x08000800ul);
	check("page",buf[12],0x01);

	/* READ(10) with a list of odd pieces */
	read10(cdb,DATA_LBA,8);
	_fmemset(buf,0,BUFSIZE);
	n = 0;
	for (i = 0; i < 17; i++) {
		unsigned k = i == 16 ? 16384u - n : 777u + i;
		put3(segs[i].len,k);
		put3(segs[i].addr,phys(buf) + n);
		n += k;
	}
	c = run(4,3,0,0x08,cdb,10,17 * 6,segs); want_irqs++;
	check("READ(10), scatter/gather",result(c),0x010000ul);
	check("residual length",get3(cc->len),0);
	check("the data",data_ok(DATA_LBA,16384u),1);
	memset(cdb,0,12);
	cdb[0] = 0x08; cdb[3] = (u8)DATA_LBA + 9; cdb[4] = 2;
	c = run(0,3,0,0x08,cdb,6,4096,buf); want_irqs++;
	check("READ(6)",result(c),0x010000ul);
	check("the data",data_ok(DATA_LBA + 9,4096),1);

	read10(cdb,total + 5,1);
	c = run(0,3,0,0x08,cdb,10,2048,buf); want_irqs++;
	check("READ(10) past the end",result(c),0x040002ul);
	check("sense: illegal request, address",sense_of(cc),0x052100ul);

	/* nobody at ID 0 */
	memset(cdb,0,12);
	par[0] = 1; par[1] = 0; par[2] = 0x01; par[3] = 0xF4; /* 500 ms */
	adapter(0x06,par,4,a,0);
	t = ticks();
	c = run(0,0,0,0x18,cdb,6,0,NULL); want_irqs++;
	t = ticks() - t;
	check("command to ID 0",result(c),0x041100ul);
	fprintf(lg,"after %lu ticks\n",t);
	if (t < 8 || t > 11) { fprintf(lg,"should be 9 or 10  WRONG\n"); ok = 0; }

	/* two commands for the drive at once: the second one waits */
	read10(cdb,DATA_LBA + 2000,4);
	fill(cc,0,3,0,0x08,cdb,10,8192,buf);
	read10(cdb,DATA_LBA + 2004,4);
	fill(cc + 1,0,3,0,0x08,cdb,10,8192,buf + 8192);
	mailbox(1,cc);
	mailbox(1,cc + 1);
	c = answer(&w); want_irqs++;
	check("two commands: first answer",c,1);
	check("is the first command",w == phys(cc),1);
	c = answer(&w); want_irqs++;
	check("second answer",c,1);
	check("is the second command",w == phys(cc + 1),1);
	check("the data",data_ok(DATA_LBA + 2000,16384u),1);

	/* abort */
	memset(cdb,0,12);
	fill(cc,0,0,0,0x18,cdb,6,0,NULL);
	mailbox(1,cc);
	mailbox(2,cc);
	check("abort: aborted",answer(&w),2); want_irqs++;
	mailbox(2,cc);
	check("abort again: not found",answer(&w),3); want_irqs++;

	/* a lot of data */
	fprintf(lg,"reading\n");
	fflush(lg);
	{
		FILE *f = fopen("READING.TXT","w"); /* scsitest.py waits for it */
		if (f) fclose(f);
	}
	n = 0;
	for (lba = DATA_LBA; lba < DATA_LBA + 2048; lba += 16) {
		read10(cdb,lba,16);
		_fmemset(buf,0,BUFSIZE);
		c = run(0,3,0,0x08,cdb,10,BUFSIZE,buf); want_irqs++;
		if (result(c) != 0x010000ul || !data_ok(lba,BUFSIZE)) {
			if (n++ == 0) fprintf(lg,"at sector %lu: %08lxh\n",lba,result(c));
		}
	}
	check("4 MB read, bad blocks",n,0);

	t = ticks();
	while (ticks() - t < 2);
	check("interrupts of the mailboxes",mb_irqs,want_irqs);
	check("other interrupts",odd_irqs,0);

	outp(0xA1,mask);
	_dos_setvect(vec,old);
	outp(base,0x80);
	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return !ok;
}
