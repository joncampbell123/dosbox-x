/* BT948: test of the BusLogic BT-948 SCSI host adapter under DOS, for DOSBox-X's [scsi] type=bt948.
 *
 * scsitest.py makes the disc of SCSITEST as SCSI ID 3 and an empty hard disk as ID 0, and gives the card the ISA address
 * 334h too. Checked are
 *   - the PCI configuration space, the registers in I/O space, moved, in memory and at the ISA address
 *   - soft and hard reset, the adapter commands that the AHA-1542 does not have, an invalid one
 *   - mailboxes and CCBs with 32-bit addresses: data in and out, a scatter/gather list of 64 entries, data above 16 MB, the
 *     residual length, sense data at their own address, SCSI IDs without a drive, two commands at once, an abort
 *   - strict round robin: only the next mailbox counts
 *   - interrupts, also turned off by command 25h
 *   - 4 MB read in blocks of 32 KB (scsitest.py --savestate saves and loads a state meanwhile)
 * SCSIDISK 1542 tests the mode with 24-bit addresses, which is that of the AHA-1542 (scsitest.py --test disk1542 --type
 * bt948).
 *
 * It writes to the disk. Writes BT948.LOG (PASSED or FAILED on the last line). Needs 32 MB of memory.
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 bt948.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <malloc.h>

#define BOXES		4
#define BUFSIZE		32768u
#define DATA_LBA	32ul
#define HIGH		0x1400000ul	/* 20 MB */

typedef unsigned char u8;
typedef unsigned long u32;

#pragma pack(1)
struct ccb {
	u8 op, ctrl, cdblen, senselen;
	u32 len, addr;
	u8 res[2], host, target;
	u8 id, lun;
	u8 cdb[12];
	u8 res2[6];
	u32 sense;
};
struct seg { u32 len, addr; };
struct box { u32 ccb; u8 host, target, res, code; };
#pragma pack()

static FILE *lg;
static int ok = 1;
static unsigned base, isa = 0x334, bdf;
static int irq;
static volatile unsigned mb_irqs, cmd_irqs, odd_irqs;
static struct box far *boxes;		/* 4 out, 4 in */
static int mbo, mbi;
static u8 far *buf;
static struct ccb far *cc;		/* two of them */
static struct seg far *segs;
static u8 far *sense;

static u32 ticks(void) { return *((volatile u32 far *)MK_FP(0x40,0x6C)); }
static u32 phys(void far *p) { return ((u32)FP_SEG(p) << 4) + FP_OFF(p); }

static void check(const char *what,u32 got,u32 want) {
	fprintf(lg,"%-44s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) { fprintf(lg,"%-44s %08lxh\n","    expected",want); ok = 0; }
	fflush(lg);
}

/* 32-bit port access */
extern u32 in32(unsigned port);
#pragma aux in32 = 0x66 0xED 0x66 0x50 0x58 0x5A parm [dx] value [dx ax] modify exact [ax dx];
extern void out32(unsigned port,u32 v);
#pragma aux out32 = 0x51 0x53 0x66 0x58 0x66 0xEF parm [dx] [cx bx] modify exact [ax];

static u32 pci_read(u8 reg) {
	out32(0xCF8,0x80000000ul | ((u32)bdf << 8) | reg);
	return in32(0xCFC);
}
static void pci_write(u8 reg,u32 v) {
	out32(0xCF8,0x80000000ul | ((u32)bdf << 8) | reg);
	out32(0xCFC,v);
}

/* copy memory at any address: INT 15h AH=87h */
static int copy(u32 to,u32 from,unsigned bytes) {
	static u8 gdt[48];
	union REGS r;
	struct SREGS s;
	int i;
	memset(gdt,0,sizeof(gdt));
	for (i = 0; i < 2; i++) {
		u8 *d = gdt + 16 + i * 8;
		u32 a = i ? to : from;
		d[0] = d[1] = 0xFF;
		d[2] = (u8)a; d[3] = (u8)(a >> 8); d[4] = (u8)(a >> 16); d[7] = (u8)(a >> 24);
		d[5] = 0x93;
	}
	segread(&s);
	s.es = FP_SEG((u8 far *)gdt);
	r.h.ah = 0x87;
	r.x.cx = bytes / 2;
	r.x.si = FP_OFF((u8 far *)gdt);
	int86x(0x15,&r,&r,&s);
	return r.x.cflag ? -1 : r.h.ah;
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
	u32 t = ticks();
	unsigned before = cmd_irqs;
	int n = 0, i;
	memset(ans,0xEE,nans);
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

static u32 word4(const u8 *p) { return p[0] | ((unsigned)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

/* dir: 08h in, 10h out, 18h no data */
static void fill(struct ccb far *c,int op,int id,int lun,int dir,const u8 *cdb,int cdblen,u32 len,u32 addr) {
	_fmemset(c,0,sizeof(*c));
	c->op = (u8)op;
	c->ctrl = (u8)dir;
	c->cdblen = (u8)cdblen;
	c->senselen = 18;
	c->len = len;
	c->addr = addr;
	c->id = (u8)id;
	c->lun = (u8)lun;
	c->sense = phys(sense);
	_fmemcpy(c->cdb,cdb,cdblen);
	c->host = c->target = 0xEE;
}

static void put_box(int at,int code,struct ccb far *c) {
	boxes[at].ccb = phys(c);
	boxes[at].code = (u8)code;
}

static void mailbox(int code,struct ccb far *c) {
	while (((volatile struct box far *)boxes)[mbo].code != 0);
	put_box(mbo,code,c);
	mbo = (mbo + 1) % BOXES;
	outp(base + 1,0x02);
}

/* wait for the next answer: code, host and target status, or FFFFFFFFh; *which gets the CCB's address */
static u32 answer(u32 *which,unsigned limit) {
	volatile struct box far *b = boxes + BOXES + mbi;
	u32 t = ticks(), v;
	while (b->code == 0) if (ticks() - t > limit) return 0xFFFFFFFFul;
	v = ((u32)b->code << 16) | ((unsigned)b->host << 8) | b->target;
	if (which) *which = b->ccb;
	b->code = 0;
	mbi = (mbi + 1) % BOXES;
	return v;
}

static u32 run(int op,int id,int lun,int dir,const u8 *cdb,int cdblen,u32 len,u32 addr) {
	u32 w = 0, v;
	fill(cc,op,id,lun,dir,cdb,cdblen,len,addr);
	mailbox(1,cc);
	v = answer(&w,91);
	if (v != 0xFFFFFFFFul && (w != phys(cc) || cc->host != (u8)(v >> 8) || cc->target != (u8)v)) {
		fprintf(lg,"the answer does not fit the CCB  WRONG\n");
		ok = 0;
	}
	return v;
}

static u32 sense_of(void) { return ((u32)(sense[2] & 15) << 16) | ((unsigned)sense[12] << 8) | sense[13]; }

static int data_ok(u32 lba,unsigned bytes) {
	u32 far *p = (u32 far *)buf;
	u32 v = lba * 512ul;
	unsigned i;
	for (i = 0; i < bytes / 4u; i++) if (p[i] != v + i) return 0;
	return 1;
}

static void rw10(u8 *cdb,int op,u32 lba,unsigned n) {
	memset(cdb,0,12);
	cdb[0] = (u8)op;
	cdb[2] = (u8)(lba >> 24); cdb[3] = (u8)(lba >> 16); cdb[4] = (u8)(lba >> 8); cdb[5] = (u8)lba;
	cdb[7] = (u8)(n >> 8); cdb[8] = (u8)n;
}

static void done(void) {
	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	exit(!ok);
}

int main(void) {
	void (__interrupt __far *old)(void);
	union REGS r;
	u8 cdb[12], a[64], par[8], mask;
	u32 t, w, lba, mem;
	unsigned i, n, want_irqs;
	int c, vec;

	lg = fopen("BT948.LOG","w");
	if (!lg) return 1;

	boxes = (struct box far *)_fmalloc(BOXES * 2 * sizeof(struct box));
	cc = (struct ccb far *)_fmalloc(2 * sizeof(struct ccb));
	segs = (struct seg far *)_fmalloc(64 * sizeof(struct seg));
	buf = (u8 far *)_fmalloc(BUFSIZE);
	sense = (u8 far *)_fmalloc(32);
	if (!boxes || !cc || !segs || !buf || !sense) { fprintf(lg,"no memory\nFAILED\n"); return 1; }
	_fmemset(boxes,0,BOXES * 2 * sizeof(struct box));

	/* PCI */
	r.x.ax = 0xB102; r.x.cx = 0x1040; r.x.dx = 0x104B; r.x.si = 0;
	int86(0x1A,&r,&r);
	check("the PCI BIOS finds the card",r.x.cflag ? 0xFFFF : r.h.ah,0);
	if (!ok) done();
	bdf = r.x.bx;
	check("class",pci_read(0x08) >> 8,0x010000ul);
	check("I/O, memory and bus master are on",pci_read(0x04) & 7,7);
	check("I/O space",pci_read(0x10) & 3,1);
	check("memory space",pci_read(0x14) & 15,0);
	check("interrupt pin",(pci_read(0x3C) >> 8) & 0xFF,1);
	base = (unsigned)pci_read(0x10) & ~3u;
	mem = pci_read(0x14);
	w = pci_read(0x10);
	pci_write(0x10,0xFFFFFFFFul);
	check("size of the I/O space",pci_read(0x10),0xFFFFFFFDul);
	check("nothing at the old place",inp(base),0xFF);
	pci_write(0x10,0xD101ul);
	check("status after a move",inp(0xD100),0x30);
	pci_write(0x10,w);
	pci_write(0x14,0xFFFFFFFFul);
	check("size of the memory space",pci_read(0x14),0xFFFFF000ul);
	pci_write(0x14,mem);

	/* registers and resets */
	outp(base,0x80);
	check("status during the self-test",inp(base),0x80);
	check("the same at the ISA address",inp(isa),0x80);
	check("the same in memory",(c = copy(phys(buf),mem,4)) ? c : buf[0],0x80);
	t = ticks();
	while ((inp(base) & 0x80) && ticks() - t < 36);
	check("status after it",inp(base),0x30);
	check("geometry register",inp(base + 3),0x80);
	outp(base,0x40);
	check("status after a soft reset",inp(base),0x80);
	t = ticks();
	while ((inp(base) & 0x80) && ticks() - t < 36);
	check("status after its self-test",inp(base),0x30);

	check("configuration: bytes",adapter(0x0B,NULL,0,a,3),3);
	for (irq = 9; irq < 16 && !(a[1] & (1 << (irq - 9))); irq++);
	check("no DMA channel, SCSI ID",((unsigned)a[0] << 8) | a[2],7);
	check("interrupt line",pci_read(0x3C) & 0xFF,irq);
	outp(base,0x20);
	vec = 0x70 + irq - 8;
	old = _dos_getvect(vec);
	_dos_setvect(vec,irq_handler);
	mask = (u8)inp(0xA1);
	outp(0xA1,mask & ~(1 << (irq - 8)));
	outp(0x21,inp(0x21) & ~4);

	/* adapter commands */
	check("board ID: bytes",adapter(0x04,NULL,0,a,4),4);
	check("firmware",((unsigned)a[2] << 8) | a[3],0x3530);
	c = adapter(0x84,NULL,0,a,1);
	check("firmware, third digit",a[0],'7');
	c = adapter(0x85,NULL,0,a,1);
	check("firmware, letter",a[0],'B');
	par[0] = 5;
	check("model: bytes",adapter(0x8B,par,1,a,5),5);
	a[5] = 0;
	check("model is 948",strcmp((char *)a,"948  "),0);
	par[0] = 14;
	check("extended setup: bytes",adapter(0x8D,par,1,a,14),14);
	check("bus",a[0],'E');
	check("scatter/gather entries",((unsigned)a[3] << 8) | a[2],8192);
	check("features",a[13],0x18);
	par[0] = 34;
	check("setup: bytes",adapter(0x0D,par,1,a,34),34);
	check("signature, bus",((u32)a[17] << 16) | ((unsigned)a[18] << 8) | a[19],0x424446ul);
	check("target devices: bytes",adapter(0x24,NULL,0,a,2),2);
	check("SCSI IDs 0 and 3",((unsigned)a[1] << 8) | a[0],0x09);
	check("installed devices: bytes",adapter(0x0A,NULL,0,a,8),8);
	check("SCSI IDs 0 to 3",word4(a),0x01000001ul);
	check("installed devices 8 to 15: bytes",adapter(0x23,NULL,0,a,8),8);
	check("none",word4(a) | word4(a + 4),0);
	par[0] = 16;
	check("synchronous periods: bytes",adapter(0x8C,par,1,a,16),16);
	check("of the IDs 0 to 3",word4(a),0x05000005ul);
	check("PCI information: bytes",adapter(0x86,NULL,0,a,4),4);
	check("ISA address 334h, IRQ",((unsigned)a[0] << 8) | a[1],0x100 | irq);
	par[0] = 64; par[1] = 64;
	check("settings: bytes",adapter(0x91,par,2,a,64),64);
	check("signature",((unsigned)a[0] << 8) | a[1],0x4641);
	check("model in the settings",memcmp(a + 3,"BT-948",6),0);
	for (n = 0, i = 0; i < 62; i++) n += a[i];
	check("checksum",((unsigned)a[63] << 8) | a[62],n);
	par[0] = 200; par[1] = 3; par[2] = 0x12; par[3] = 0x34; par[4] = 0x56;
	check("write the card's memory",adapter(0x90,par,5,a,0),0);
	par[0] = 199; par[1] = 5;
	c = adapter(0x91,par,2,a,5);
	check("read it",word4(a),0x56341200ul);

	/* the ISA address, the command does not interrupt */
	n = cmd_irqs;
	outp(base + 1,0x95);
	outp(base + 1,3);
	check("status after a move of the ISA address",inp(base),0x30);
	check("status at 234h",inp(0x234),0x30);
	check("status at 334h",inp(0x334),0xFF);
	c = adapter(0x86,NULL,0,a,4);
	check("the card knows it",a[0],3);
	outp(base + 1,0x95);
	outp(base + 1,6);
	check("ISA address off: status at 234h",inp(0x234),0xFF);
	check("interrupts, only of the command between",cmd_irqs - n,1);

	/* interrupt off */
	n = cmd_irqs;
	outp(base + 1,0x25);
	outp(base + 1,0);
	t = ticks();
	while (ticks() - t < 3);
	check("command 25h: interrupts when it is off",cmd_irqs - n,0);
	check("the flags are there",inp(base + 2),0x84);
	outp(base,0x20);
	par[0] = 1;
	check("and on again",adapter(0x25,par,1,a,0),0);

	_disable();
	n = cmd_irqs;
	outp(base + 1,0x7E);
	check("status after an invalid command",inp(base),0x31);
	_enable();
	t = ticks();
	while (cmd_irqs == n && ticks() - t < 18);
	check("status after its interrupt",inp(base),0x30);

	/* mailboxes */
	w = phys(boxes);
	par[0] = BOXES;
	for (i = 0; i < 4; i++) par[1 + i] = (u8)(w >> (i * 8));
	check("mailboxes set up",adapter(0x81,par,5,a,0),0);
	check("status",inp(base),0x10);
	par[0] = 14;
	c = adapter(0x8D,par,1,a,14);
	check("extended setup: mailboxes",a[4],BOXES);
	check("their address",word4(a + 5),w);
	par[0] = 1;
	check("CCB format",adapter(0x96,par,1,a,0),0);
	mb_irqs = 0;
	want_irqs = 0;

	outp(base,0x10);
	memset(cdb,0,12);
	check("TEST UNIT READY after a bus reset",run(0,3,0,0x18,cdb,6,0,0),0x040002ul); want_irqs++;
	check("sense: unit attention, reset",sense_of(),0x062900ul);
	run(0,0,0,0x18,cdb,6,0,0); want_irqs++;
	for (i = 0; i < 40; i++) { /* the disc spins up */
		w = run(0,3,0,0x18,cdb,6,0,0); want_irqs++;
		if (w == 0x010000ul) break;
		t = ticks();
		while (ticks() - t < 2);
	}
	check("TEST UNIT READY",w,0x010000ul);

	memset(cdb,0,12);
	cdb[0] = 0x12; cdb[4] = 36;
	check("INQUIRY",run(0,3,0,0x08,cdb,6,36,phys(buf)),0x010000ul); want_irqs++;
	check("device type",buf[0],5);
	check("the same with a longer buffer",run(0,3,0,0x08,cdb,6,100,phys(buf)),0x041200ul); want_irqs++;
	check("the same with the residual length",run(3,3,0,0x08,cdb,6,100,phys(buf)),0x010000ul); want_irqs++;
	check("residual length",cc->len,64);
	check("the same without a direction",run(2,3,0,0x00,cdb,6,0,phys(segs)),0x010000ul); want_irqs++;
	check("INQUIRY of logical unit 9",run(0,3,9,0x08,cdb,6,36,phys(buf)),0x010000ul); want_irqs++;
	check("device type: not there",buf[0],0x7F);
	check("bad operation code",run(9,3,0,0x08,cdb,6,36,phys(buf)),0x041600ul); want_irqs++;
	check("command to ID 5",run(0,5,0,0x18,cdb,6,0,0),0x041100ul); want_irqs++;
	check("command to ID 12",run(0,12,0,0x18,cdb,6,0,0),0x041100ul); want_irqs++;
	rw10(cdb,0x28,60000ul,1);
	_fmemset(sense,0,32);
	check("READ(10) past the end",run(0,3,0,0x08,cdb,10,2048,phys(buf)),0x040002ul); want_irqs++;
	check("sense: illegal request, address",sense_of(),0x052100ul);

	/* a list of 64 pieces */
	rw10(cdb,0x28,DATA_LBA,16);
	_fmemset(buf,0,BUFSIZE);
	for (n = 0, i = 0; i < 64; i++) {
		unsigned k = i == 63 ? BUFSIZE - n : 480u + i;
		segs[i].len = k;
		segs[i].addr = phys(buf) + n;
		n += k;
	}
	check("READ(10), 64 pieces",run(4,3,0,0x08,cdb,10,64 * 8,phys(segs)),0x010000ul); want_irqs++;
	check("residual length",cc->len,0);
	check("the data",data_ok(DATA_LBA,BUFSIZE),1);

	/* above 16 MB, where the 24-bit address would be 4 MB */
	_fmemset(buf,0x55,BUFSIZE);
	check("fill 32 KB at 4 MB",copy(HIGH & 0xFFFFFFul,phys(buf),BUFSIZE),0);
	rw10(cdb,0x28,DATA_LBA + 100,16);
	check("READ(10) to 20 MB",run(0,3,0,0x08,cdb,10,BUFSIZE,HIGH),0x010000ul); want_irqs++;
	check("copy down",copy(phys(buf),HIGH,BUFSIZE),0);
	check("the data",data_ok(DATA_LBA + 100,BUFSIZE),1);
	rw10(cdb,0x2A,200,64);
	check("WRITE(10) from 20 MB to the disk",run(0,0,0,0x10,cdb,10,BUFSIZE,HIGH),0x010000ul); want_irqs++;
	_fmemset(buf,0,BUFSIZE);
	rw10(cdb,0x28,200,64);
	check("READ(10) from the disk",run(0,0,0,0x08,cdb,10,BUFSIZE,phys(buf)),0x010000ul); want_irqs++;
	check("the data",data_ok(DATA_LBA + 100,BUFSIZE),1);
	c = copy(phys(buf),HIGH & 0xFFFFFFul,BUFSIZE);
	for (n = 0, i = 0; i < BUFSIZE; i++) if (buf[i] != 0x55) n++;
	check("bytes changed at 4 MB",c ? 0xFFFF : n,0);

	/* two commands for the drive at once: the second one waits */
	rw10(cdb,0x28,DATA_LBA + 2000,4);
	fill(cc,0,3,0,0x08,cdb,10,8192,phys(buf));
	rw10(cdb,0x28,DATA_LBA + 2004,4);
	fill(cc + 1,0,3,0,0x08,cdb,10,8192,phys(buf + 8192));
	mailbox(1,cc);
	mailbox(1,cc + 1);
	check("two commands: first answer",answer(&w,91),0x010000ul); want_irqs++;
	check("is the first command",w == phys(cc),1);
	check("second answer",answer(&w,91),0x010000ul); want_irqs++;
	check("is the second command",w == phys(cc + 1),1);
	check("the data",data_ok(DATA_LBA + 2000,16384u),1);

	/* abort */
	memset(cdb,0,12);
	fill(cc,0,5,0,0x18,cdb,6,0,0);
	mailbox(1,cc);
	mailbox(2,cc);
	check("abort: aborted",answer(&w,91) >> 16,2); want_irqs++;
	mailbox(2,cc);
	check("abort again: not found",answer(&w,91) >> 16,3); want_irqs++;

	/* which mailboxes the card looks at: one is left out */
	fill(cc,0,3,0,0x18,cdb,6,0,0);
	put_box((mbo + 1) % BOXES,1,cc);
	outp(base + 1,0x02);
	check("a mailbox out of order",answer(&w,18),0x010000ul); want_irqs++;
	mbo = (mbo + 2) % BOXES;	/* the card goes on after it */
	par[0] = 1;
	check("strict round robin",adapter(0x8F,par,1,a,0),0);
	put_box((mbo + 1) % BOXES,1,cc);
	outp(base + 1,0x02);
	check("a mailbox out of order: no answer",answer(&w,4),0xFFFFFFFFul);
	put_box(mbo,1,cc);
	outp(base + 1,0x02);
	check("with the one before it",answer(&w,18),0x010000ul); want_irqs++;
	check("both",answer(&w,18),0x010000ul); want_irqs++;
	mbo = (mbo + 2) % BOXES;

	/* a lot of data */
	fprintf(lg,"reading\n");
	fflush(lg);
	{
		FILE *f = fopen("READING.TXT","w"); /* scsitest.py waits for it */
		if (f) fclose(f);
	}
	n = 0;
	for (lba = DATA_LBA; lba < DATA_LBA + 2048; lba += 16) {
		rw10(cdb,0x28,lba,16);
		_fmemset(buf,0,BUFSIZE);
		w = run(0,3,0,0x08,cdb,10,BUFSIZE,phys(buf)); want_irqs++;
		if (w != 0x010000ul || !data_ok(lba,BUFSIZE)) {
			if (n++ == 0) fprintf(lg,"at sector %lu: %08lxh\n",lba,w);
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
	done();
	return 0;
}
