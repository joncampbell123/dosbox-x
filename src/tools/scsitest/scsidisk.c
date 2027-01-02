/* SCSIDISK: test of a hard disk on DOSBox-X's SCSI host adapters under DOS, and of the AHA-1520 and Am53C974 themselves.
 *
 *   SCSIDISK 1542     the Adaptec AHA-1542B at 334h, through mailboxes
 *   SCSIDISK 1542CP   the Plug & Play AHA-1542CP: the same, after it has found the card and moved it to 230h, IRQ 10 and DMA 7
 *   SCSIDISK 1520     the Adaptec AHA-1520 at 340h: this program takes the bus through its phases, with programmed I/O
 *   SCSIDISK 1520PNP  the Plug & Play AHA-1520: the same, after it has found the card and moved it to 140h and IRQ 10
 *   SCSIDISK 974      the AMD Am53C974 on the PCI bus: a command and an interrupt (polled) for each phase, bus master DMA
 *
 * scsitest.py gives the machine a hard disk image as SCSI ID 0, which is also INT 13h drive 80h, and the CD-ROM image of
 * SCSITEST as ID 3. Checked are INQUIRY, READ CAPACITY, MODE SENSE and MODE SELECT, sense data, the unit attention after a
 * bus reset, READ and WRITE of 6 and 10 bytes, WRITE AND VERIFY and SYNCHRONIZE CACHE, that INT 13h sees the same data, and
 * reads from the CD-ROM. With the AHA-1520 also the selection time-out, ATN with several messages, MESSAGE REJECT, ABORT,
 * the bit bucket, the transfer count and the interrupt. With the Plug & Play card also the ISA Plug & Play registers and
 * what the AIC-6360 has more than the AIC-6260: the 32-bit data port, the larger stack and the ID register.
 *
 * With the Am53C974 the PCI configuration space, the selection commands, a transfer in parts, with a list of pages, with
 * programmed I/O and with padding, messages, invalid commands, resets and the interrupt.
 *
 * It writes to the disk. Writes SCSIDISK.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 scsidisk.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <malloc.h>

#define BUFSIZE		32768u
#define CD_DATA_LBA	32ul

typedef unsigned char u8;

static FILE *lg;
static int ok = 1, small, pnp, pcs, cp;
static unsigned base;
static u8 far *buf;
static unsigned long moved;		/* bytes of the last command */
static volatile unsigned irqs;

static unsigned long ticks(void) { return *((volatile unsigned long far *)MK_FP(0x40,0x6C)); }
static unsigned long phys(void far *p) { return ((unsigned long)FP_SEG(p) << 4) + FP_OFF(p); }
static void put3(u8 far *p,unsigned long v) { p[0] = (u8)(v >> 16); p[1] = (u8)(v >> 8); p[2] = (u8)v; }
static unsigned long get3(u8 far *p) { return ((unsigned long)p[0] << 16) | ((unsigned)p[1] << 8) | p[2]; }

static void check(const char *what,unsigned long got,unsigned long want) {
	fprintf(lg,"%-44s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) { fprintf(lg,"%-44s %08lxh\n","    expected",want); ok = 0; }
	fflush(lg);
}

/* ---- AHA-1542B: returns the SCSI status, 100h = selection time-out, 200h = anything else ---- */

static u8 far *boxes;
static u8 far *ccb;

static int aha_adapter(u8 cmd,const u8 *par,int n) {
	int i;
	unsigned long t = ticks();
	outp(base + 1,cmd);
	for (i = 0; i < n; i++) outp(base + 1,par[i]);
	while (!(inp(base) & 0x10)) if (ticks() - t > 18) return -1;
	outp(base,0x20);
	return 0;
}

static int aha_init(void) {
	u8 par[4];
	unsigned long t = ticks();
	boxes = (u8 far *)_fmalloc(8);
	ccb = (u8 far *)_fmalloc(64);
	_fmemset(boxes,0,8);
	outp(base,0x80);
	while (inp(base) != 0x30) if (ticks() - t > 36) return -1;
	par[0] = 1;
	put3(par + 1,phys(boxes));
	return aha_adapter(0x01,par,4);
}

static int aha_run(int id,const u8 *cdb,int cdblen,int dir,unsigned long len,u8 far *data) {
	unsigned long t = ticks();
	_fmemset(ccb,0,64);
	ccb[0] = 3;
	ccb[1] = (u8)((id << 5) | (dir == 0 ? 0x18 : 0));
	ccb[2] = (u8)cdblen;
	ccb[3] = 1;			/* no automatic REQUEST SENSE */
	put3(ccb + 4,len);
	put3(ccb + 7,phys(data));
	_fmemcpy(ccb + 18,cdb,cdblen);
	put3(boxes + 1,phys(ccb));
	boxes[0] = 1;
	outp(base + 1,0x02);
	while (((volatile u8 far *)boxes)[4] == 0) if (ticks() - t > 180) return 0x300;
	boxes[4] = 0;
	outp(base,0x20);
	moved = len - get3(ccb + 4);
	if (ccb[14] == 0x11) return 0x100;
	return ccb[14] != 0 ? 0x200 : ccb[15];
}

/* ---- AHA-1520 ---- */

#define SCSISEQ		(base + 0x00)
#define SXFRCTL0	(base + 0x01)
#define SXFRCTL1	(base + 0x02)
#define SCSISIG		(base + 0x03)
#define SCSIID		(base + 0x05)
#define SCSIDAT		(base + 0x06)
#define STCNT0		(base + 0x08)
#define SSTAT0		(base + 0x0B)
#define SSTAT1		(base + 0x0C)
#define SIMODE0		(base + 0x10)
#define SIMODE1		(base + 0x11)
#define DMACNTRL0	(base + 0x12)
#define DMACNTRL1	(base + 0x13)
#define DMASTAT		(base + 0x14)
#define FIFOSTAT	(base + 0x15)
#define DATAPORT	(base + 0x16)
#define STACK		(base + 0x1D)

static u8 msgs[16];
static int nmsgs = 1;
static unsigned replies;		/* the messages of the target other than COMMAND COMPLETE, the last two */
static int bucket;			/* throw the data away */

/* 32-bit port accesses */
extern unsigned long in32(unsigned port);
#pragma aux in32 = 0x66 0xED 0x66 0x50 0x58 0x5A parm [dx] value [dx ax] modify exact [ax dx];
extern void out32(unsigned port,unsigned long v);
#pragma aux out32 = 0x51 0x53 0x66 0x58 0x66 0xEF parm [dx] [cx bx] modify exact [ax];

static int aic_init(void) {
	int i;
	outp(DMACNTRL1,0);
	for (i = 0; i < 16; i++) outp(STACK,i * 3);
	outp(DMACNTRL1,0);
	for (i = 0; i < 16; i++) if (inp(STACK) != i * 3) return -1;
	outp(SIMODE0,0); outp(SIMODE1,0);
	outp(DMACNTRL0,2);
	outp(SXFRCTL0,0x32);
	outp(SSTAT0,0x80);			/* self-test: sets "done" */
	i = inp(SSTAT0) & 4;
	outp(SSTAT0,0x7F); outp(SSTAT1,0xFF);
	if (!i || (inp(SSTAT0) & 4)) return -2;
	return 0;
}

static unsigned long stcnt(void) { return inp(STCNT0) | ((unsigned)inp(STCNT0 + 1) << 8) | ((unsigned long)inp(STCNT0 + 2) << 16); }

static int aic_run(int id,const u8 *cdb,int cdblen,int dir,unsigned long len,u8 far *data) {
	unsigned long t = ticks(), left = len;
	int st = 0x200, m = 0, i;
	(void)dir;
	moved = 0;
	replies = 0;
	outp(SSTAT0,0x7F); outp(SSTAT1,0xFF);
	outp(SCSISIG,0);
	outp(SCSIID,0x70 | id);
	outp(SXFRCTL1,0x04 | 0x18);		/* time-out after 32 ms */
	outp(SCSISEQ,0x48);
	while (!((i = inp(SSTAT0)) & 0x40)) {
		if (inp(SSTAT1) & 0x80) { outp(SCSISEQ,0); return (i & 0x10) ? 0x100 : 0x400; }
		if (ticks() - t > 18) { outp(SCSISEQ,0); return 0x300; }
	}
	outp(SCSISEQ,0);
	outp(SSTAT0,0x40);
	for (;;) {
		int sig, ph;
		if (ticks() - t > 180) return 0x300;
		if (inp(SSTAT1) & 0x08) return st;	/* the bus is free */
		if (!(inp(SSTAT1) & 0x01)) continue;
		sig = inp(SCSISIG);
		ph = sig & 0xE0;
		outp(SCSISIG,ph);
		outp(SSTAT1,0x02);
		if (ph == 0xA0 && nmsgs == 1) {		/* message out, the byte first and a read to send it */
			outp(SSTAT1,0x40);
			outp(SCSIDAT,msgs[m++]);
			outp(SXFRCTL0,0x28);
			inp(SCSIDAT);
		}
		else if (ph == 0xA0) {			/* message out */
			outp(SXFRCTL0,0x28);
			while (m < nmsgs && !(inp(SSTAT1) & 0x18)) {
				if (!(inp(SSTAT0) & 2)) continue;
				if (m == nmsgs - 1) outp(SSTAT1,0x40);	/* ATN off before the last byte */
				outp(SCSIDAT,msgs[m++]);
			}
			outp(SXFRCTL0,0x20);
		}
		else if (ph == 0x80) {			/* command, through the FIFO */
			outp(DMACNTRL0,0xCA);
			outp(SXFRCTL0,0xE0);
			for (i = 0; i < cdblen; i++) outp(DATAPORT,cdb[i]);
			while (!(inp(SSTAT1) & 0x18) && !(inp(DMASTAT) & 0x08));
			outp(SXFRCTL0,0x32);
			outp(DMACNTRL0,2);
		}
		else if (ph == 0xC0 || ph == 0xE0) {	/* status, message in */
			int early = inp(SCSIDAT);	/* no handshake yet, but the byte is on the bus */
			outp(SXFRCTL0,0x28);
			i = inp(SSTAT0) & 2;
			if (!i) { outp(SXFRCTL0,0x20); continue; }
			i = inp(SCSIDAT);
			if (i != early) { fprintf(lg,"SCSIDAT %02xh before the handshake, then %02xh  WRONG\n",early,i); ok = 0; }
			if (!(inp(SSTAT0) & 0x40) && ph == 0xC0) { fprintf(lg,"SELDO is gone  WRONG\n"); ok = 0; }
			if (ph == 0xC0) st = i;
			else if (i != 0) replies = (replies << 8) | i;
			outp(SXFRCTL0,0x20);
		}
		else if (bucket) {
			outp(SXFRCTL0,0x30);
			outp(SXFRCTL1,0x9C);
			outp(SXFRCTL0,0xE0);
			while (!(inp(SSTAT1) & 0x18)) if (ticks() - t > 180) return 0x300;
			moved = stcnt();
			outp(SXFRCTL0,0x32);
			outp(SXFRCTL1,0x1C);
		}
		else if (ph == 0x40) {			/* data in */
			outp(DMACNTRL0,0x82);
			outp(SXFRCTL0,0x30);
			outp(SXFRCTL0,0xE0);
			for (;;) {
				unsigned n;
				i = inp(DMASTAT);
				if (i & 0x10) n = 128;
				else if (inp(SSTAT1) & 0x18) { n = inp(FIFOSTAT); if (n == 0) break; }
				else { if (ticks() - t > 180) return 0x300; continue; }
				if (n > left) { fprintf(lg,"%u bytes too many  WRONG\n",n); ok = 0; return 0x200; }
				left -= n;
				if (pnp) {
					outp(DMACNTRL0,0x90);
					if (n >= 4 && !(inp(DMASTAT) & 2)) { fprintf(lg,"DWORDRDY is off  WRONG\n"); ok = 0; }
					for (; n >= 4; n -= 4) { *(unsigned long far *)data = in32(base + 0x18); data += 4; }
				}
				outp(DMACNTRL0,0x80);
				for (; n >= 2; n -= 2) { *(unsigned far *)data = inpw(DATAPORT); data += 2; }
				if (n) { outp(DMACNTRL0,0xC0); *data++ = (u8)inp(DATAPORT); }
			}
			moved = stcnt();
			if (moved != len - left) { fprintf(lg,"transfer count %lu, %lu bytes  WRONG\n",moved,len - left); ok = 0; }
			outp(SXFRCTL0,0x32);
			outp(DMACNTRL0,2);
		}
		else {					/* data out */
			outp(DMACNTRL0,0x8A);
			outp(SXFRCTL0,0x30);
			outp(SXFRCTL0,0xE0);
			while (!(inp(SSTAT1) & 0x18)) {
				unsigned n = left > 128 ? 128 : (unsigned)left;
				if (ticks() - t > 180) return 0x300;
				if (!(inp(DMASTAT) & 0x08) || n == 0) continue;
				left -= n;
				if (pnp) {
					outp(DMACNTRL0,0x98);
					if (!(inp(DMASTAT) & 2)) { fprintf(lg,"DWORDRDY is off  WRONG\n"); ok = 0; }
					for (; n >= 4; n -= 4) { out32(base + 0x18,*(unsigned long far *)data); data += 4; }
				}
				outp(DMACNTRL0,0x88);
				for (; n >= 2; n -= 2) { outpw(DATAPORT,*(unsigned far *)data); data += 2; }
				if (n) { outp(DMACNTRL0,0xC8); outp(DATAPORT,*data++); }
			}
			moved = stcnt();
			outp(SXFRCTL0,0x32);
			outp(DMACNTRL0,2);
		}
		outp(SXFRCTL0,0x20);
	}
}

/* ---- ISA Plug & Play ---- */

#define PNP_READ	0x277

static void pnp_w(u8 reg,u8 v) { outp(0x279,reg); outp(0xA79,v); }
static u8 pnp_r(u8 reg) { outp(0x279,reg); return (u8)inp(PNP_READ); }

static void pnp_key(void) {
	u8 v = 0x6A;
	int i;
	outp(0x279,0); outp(0x279,0);
	for (i = 0; i < 32; i++) {
		outp(0x279,v);
		v = (u8)((v >> 1) | (((v ^ (v >> 1)) & 1) << 7));
	}
}

/* looks for the card among all Plug & Play cards, returns its number and leaves it selected */
static int pnp_find(void) {
	static u8 id[9];
	int csn, i, found = 0;

	pnp_key();
	pnp_w(2,4);				/* the cards forget their numbers */
	pnp_w(3,0);
	pnp_w(0,PNP_READ >> 2);
	for (csn = 1; csn < 32; csn++) {
		u8 sum = 0x6A;
		pnp_w(3,0);
		outp(0x279,1);
		delay(1);
		memset(id,0,9);
		for (i = 0; i < 72; i++) {
			int a = inp(PNP_READ), b = inp(PNP_READ), bit = a == 0x55 && b == 0xAA;
			if (bit) id[i >> 3] |= 1 << (i & 7);
			if (i < 64) sum = (u8)((sum >> 1) | (((sum ^ (sum >> 1) ^ bit) & 1) << 7));
		}
		if (sum != id[8] || id[0] == 0) break;
		pnp_w(6,(u8)csn);
		if (id[0] == 0x04 && id[1] == 0x90 && id[2] == 0x15 && id[3] == (cp ? 0x42 : 0x22)) found = csn;
	}
	if (found) { pnp_w(3,(u8)found); pnp_w(7,0); }
	return found;
}

static void pnp_set(unsigned io,u8 irq,u8 on) {
	pnp_w(0x30,0);
	pnp_w(0x60,(u8)(io >> 8)); pnp_w(0x61,(u8)io);
	pnp_w(0x70,irq);
	pnp_w(0x30,on);
}

/* the resource data: is there a logical device ADP1522 or ADP1542, and does it end with the end tag? */
static int pnp_resources(void) {
	int i, n, tag, dev = 0, irq = 0, dma = 0, io = 0;
	pnp_w(3,(u8)pnp_r(6));			/* from the start */
	for (i = 0; i < 9; i++) pnp_r(4);
	for (n = 0; n < 256;) {
		unsigned len;
		tag = pnp_r(4); n++;
		if (tag & 0x80) { len = pnp_r(4); len |= (unsigned)pnp_r(4) << 8; n += 2; }
		else { len = tag & 7; tag &= 0x78; }
		n += len;
		if (tag == 0x78) return cp ? dev && irq && dma && io == 6 : dev;
		for (i = 0; (unsigned)i < len; i++) {
			u8 want[4] = { 0x04,0x90,0x15,0x22 };
			u8 v = pnp_r(4);
			if (cp) want[3] = 0x42;
			if (tag == 0x20 && i == 1) irq = v == 0xDC;	/* 10, 11, 12, 14, 15 */
			if (tag == 0x28 && i == 0) dma = v == 0xE0;	/* 5, 6, 7 */
			if (tag == 0x40 && i == 6) io += v == 4;	/* a range of 4 ports */
			if (tag == 0x10 && i < 4) dev = (i == 0 || dev) && v == want[i];
		}
	}
	return -1;
}

static void pnp_test(void) {
	static u8 id[33];
	int i, csn = pnp_find();

	check("the Plug & Play card is found",csn != 0,1);
	if (!csn) return;
	check("resource data",pnp_resources(),1);
	check("active",pnp_r(0x30),1);
	check("I/O base",((unsigned)pnp_r(0x60) << 8) | pnp_r(0x61),0x340);
	check("IRQ",pnp_r(0x70),11);
	check("revision of the chip",inp(0x35C),1);
	pnp_w(0x30,0);
	check("not active: nothing at 340h",inp(0x35C),0xFF);
	pnp_w(0x60,0x01); pnp_w(0x61,0x40);
	pnp_w(0x31,3);
	check("range check, 55h",inp(0x140),0x55);
	pnp_w(0x31,2);
	check("range check, AAh",inp(0x15F),0xAA);
	pnp_w(0x31,0);
	check("no range check",inp(0x140),0xFF);
	pnp_set(0x140,10,1);
	base = 0x140;
	check("moved to 140h",inp(0x15C),1);
	check("nothing at 340h",inp(0x35C),0xFF);
	pnp_w(2,2);				/* wait for the key */

	for (i = 0; i < 32; i++) id[i] = (u8)inp(base + 0x1F);
	check("ID register",strcmp((char *)id,"(C)1991ADAPTECAIC6360           "),0);
	outp(DMACNTRL1,0x40);
	for (i = 0; i < 32; i++) outp(STACK,i * 5);
	outp(DMACNTRL1,0x40 | 20);
	check("stack, byte 20",inp(STACK),100);
	outp(DMACNTRL1,0);
	for (i = 0; i < 16; i++) inp(STACK);
	check("stack of 16 bytes",inp(STACK),0);
}

/* a command with an answer: the number of bytes that came */
static int aha_ask(u8 cmd,u8 *p,int n) {
	int i = 0;
	unsigned long t = ticks();
	outp(base + 1,cmd);
	while (i < n && ticks() - t < 18) if (inp(base) & 4) p[i++] = (u8)inp(base + 1);
	while (!(inp(base + 2) & 4)) if (ticks() - t > 18) break;
	outp(base,0x20);
	return i;
}

static void cp_test(void) {
	static u8 a[4];
	static const u8 unlock[2] = { 0,0 };
	unsigned long t;
	int csn = pnp_find();

	check("the Plug & Play card is found",csn != 0,1);
	if (!csn) return;
	check("resource data",pnp_resources(),1);
	check("active",pnp_r(0x30),1);
	check("I/O base",((unsigned)pnp_r(0x60) << 8) | pnp_r(0x61),0x334);
	check("IRQ",pnp_r(0x70),11);
	check("DMA",pnp_r(0x74),6);
	check("status",inp(0x334) & 0x30,0x30);
	pnp_w(0x30,0);
	check("not active: nothing at 334h",inp(0x334),0xFF);
	pnp_w(0x60,0x02); pnp_w(0x61,0x30);
	pnp_w(0x31,3);
	check("range check, 55h",inp(0x230),0x55);
	pnp_w(0x31,2);
	check("range check, AAh",inp(0x233),0xAA);
	pnp_w(0x31,0);
	check("no range check",inp(0x230),0xFF);
	pnp_w(0x74,7);
	pnp_set(0x230,10,1);
	base = 0x230;
	check("moved to 230h",inp(base) & 0x30,0x30);
	check("nothing at 334h",inp(0x334),0xFF);
	pnp_w(2,2);				/* wait for the key */

	outp(base,0x80);
	t = ticks();
	while (inp(base) != 0x30) if (ticks() - t > 36) break;
	check("inquiry",aha_ask(0x04,a,4),4);
	check("board: AHA-1542CP",a[0],0x46);
	check("configuration",aha_ask(0x0B,a,3),3);
	check("DMA 7, IRQ 10, SCSI ID 7",get3(a),0x800207ul);
	check("extended BIOS information",aha_ask(0x28,a,2),2);
	check("mailboxes not locked",((unsigned)a[0] << 8) | a[1],0);
	check("unlock the mailboxes",aha_adapter(0x29,unlock,2),0);
	check("status, no invalid command",inp(base) & 1,0);
}

/* ---- Am53C974 ---- */

#define R_COUNT0	(base + 0x00)
#define R_COUNT1	(base + 0x04)
#define R_FIFO		(base + 0x08)
#define R_CMD		(base + 0x0C)
#define R_STAT		(base + 0x10)		/* written: SCSI ID */
#define R_INTR		(base + 0x14)		/* written: time-out */
#define R_STEP		(base + 0x18)
#define R_FLAGS		(base + 0x1C)
#define R_CONTROL1	(base + 0x20)
#define R_CLOCK		(base + 0x24)
#define R_CONTROL2	(base + 0x2C)
#define R_COUNT2	(base + 0x38)
#define D_CMD		(base + 0x40)
#define D_COUNT		(base + 0x44)
#define D_ADDR		(base + 0x48)
#define D_LEFT		(base + 0x4C)
#define D_CUR		(base + 0x50)
#define D_STAT		(base + 0x54)
#define D_LIST		(base + 0x58)
#define D_LISTPOS	(base + 0x5C)

enum { M_DMA, M_PARTS, M_LIST, M_PIO, M_PAD, M_DMASELECT };
static int mode = M_DMA;
static unsigned pci_bdf;
static u8 p_stat, p_step, p_intr;	/* registers of the last interrupt */
static u8 far *list;			/* page list, and a command in memory */

static unsigned long pci_read(u8 reg) {
	union REGS r;
	unsigned long v;
	r.x.ax = 0xB109; r.x.bx = pci_bdf; r.x.di = reg;
	int86(0x1A,&r,&r);
	v = r.x.cx;
	r.x.ax = 0xB109; r.x.bx = pci_bdf; r.x.di = reg + 2;
	int86(0x1A,&r,&r);
	return v | ((unsigned long)r.x.cx << 16);
}

static void pci_write(u8 reg,unsigned long v) {
	unsigned long a = 0x80000000ul | ((unsigned long)pci_bdf << 8) | reg;
	out32(0xCF8,a);
	out32(0xCFC,v);
}

static void pcs_count(unsigned long n) {
	outp(R_COUNT0,(u8)n);
	outp(R_COUNT1,(u8)(n >> 8));
	outp(R_COUNT2,(u8)(n >> 16));
}

/* the next interrupt, 0 = none came */
static int pcs_wait(void) {
	unsigned long t = ticks();
	while (!(in32(D_STAT) & 0x10)) if (ticks() - t > 180) return 0;
	p_stat = (u8)inp(R_STAT);
	p_step = (u8)inp(R_STEP);
	p_intr = (u8)inp(R_INTR);
	if (!(p_stat & 0x80)) { fprintf(lg,"interrupt without the status bit  WRONG\n"); ok = 0; }
	return p_intr;
}

static int pcs_init(void) {
	union REGS r;
	r.x.ax = 0xB102; r.x.cx = 0x2020; r.x.dx = 0x1022; r.x.si = 0;
	int86(0x1A,&r,&r);
	if (r.x.cflag || r.h.ah) return -1;
	pci_bdf = r.x.bx;
	check("PCI: class and revision",pci_read(0x08),0x01000010ul);
	check("PCI: I/O and bus master are on",pci_read(0x04) & 5,5);
	check("PCI: interrupt pin and line",pci_read(0x3C) & 0xFFFF,0x010B);
	check("PCI: I/O space",pci_read(0x10) & 0x7F,1);
	base = (unsigned)pci_read(0x10) & ~3u;
	pci_write(0x10,0xFFFFFFFFul);
	check("PCI: size of the I/O space",pci_read(0x10),0xFFFFFF81ul);
	check("nothing at the old place",inp(R_STAT),0xFF);
	pci_write(0x10,0xD001ul);
	base = 0xD000;
	pci_write(0x4C,0x12345678ul);
	check("PCI: memory for the driver",pci_read(0x4C),0x12345678ul);

	outp(R_CMD,0x02);
	outp(R_CMD,0x80);
	check("ID of the chip",inp(R_COUNT2),0x12);
	outp(R_CONTROL1,7);
	outp(R_CONTROL2,0x40);
	outp(R_CLOCK,0);
	outp(R_INTR,20);			/* time-out after 33 ms */
	{
		int i, bad = 0;
		for (i = 0; i < 16; i++) outp(R_FIFO,i * 7);
		check("16 bytes in the FIFO",inp(R_FLAGS) & 0x1F,16);
		for (i = 0; i < 16; i++) if (inp(R_FIFO) != i * 7) bad++;
		check("wrong bytes",bad,0);
		outp(R_FIFO,1);
		outp(R_CMD,0x01);
		check("cleared",inp(R_FLAGS) & 0x1F,0);
	}
	list = (u8 far *)_fmalloc(256);
	if (FP_OFF(list) & 3) list += 4 - (FP_OFF(list) & 3);
	return 0;
}

static unsigned long pcs_left(void) { return inp(R_COUNT0) | ((unsigned)inp(R_COUNT1) << 8) | ((unsigned long)inp(R_COUNT2) << 16); }

/* a data phase, or a part of it. False: it did not work */
static int pcs_data(int in,unsigned long left,u8 far **data) {
	unsigned long a = phys(*data), n = left, rest, got = 0;
	int cmd = in ? 0x80 : 0;

	if (mode == M_PARTS && n > 777) n = 777;
	if (mode == M_PIO) {
		if (!in) for (; got < 16 && got < left; got++) outp(R_FIFO,(*data)[(unsigned)got]);
		outp(R_CMD,0x10);
		if (!pcs_wait()) return 0;
		if (in) while (inp(R_FLAGS) & 0x1F) (*data)[(unsigned)got++] = (u8)inp(R_FIFO);
	}
	else {
		pcs_count(n);
		out32(D_CMD,cmd);
		if (mode == M_LIST) {
			unsigned i;
			for (i = 0; i < 16; i++) ((unsigned long far *)list)[i] = (a & ~0xFFFul) + 4096ul * i;
			out32(D_LIST,phys(list));
			out32(D_ADDR,a & 0xFFF);
			cmd |= 0x10;
		}
		else out32(D_ADDR,a);
		out32(D_COUNT,n);
		outp(R_CMD,mode == M_PAD ? 0x98 : 0x90);
		if (mode != M_PAD) out32(D_CMD,cmd | 3);
		if (!pcs_wait()) return 0;
		rest = pcs_left();
		if (((p_stat & 0x10) != 0) != (rest == 0)) { fprintf(lg,"terminal count bit, %lu left  WRONG\n",rest); ok = 0; }
		if (mode != M_PAD && in32(D_LEFT) != rest) { fprintf(lg,"DMA %lu left, SCSI %lu  WRONG\n",in32(D_LEFT),rest); ok = 0; }
		if (mode != M_PAD && in32(D_CUR) != a + n - rest) { fprintf(lg,"DMA address %lx  WRONG\n",in32(D_CUR)); ok = 0; }
		out32(D_CMD,cmd & 0x80);
		got = n - rest;
	}
	moved += got;
	*data = (u8 far *)MK_FP(FP_SEG(*data) + (unsigned)((FP_OFF(*data) + got) >> 4),(unsigned)((FP_OFF(*data) + got) & 15));
	return 1;
}

/* what comes after the selection, until the bus is free */
static int pcs_phases(const u8 *cdb,int cdblen,unsigned long len,u8 far *data) {
	int st = 0x200, m = 1, i;
	for (;;) {
		switch (p_stat & 7) {
			case 0: case 1:
				if (len == moved) { fprintf(lg,"more data than expected  WRONG\n"); ok = 0; return 0x200; }
				if (!pcs_data(p_stat & 1,len - moved,&data)) return 0x300;
				break;
			case 2:
				outp(R_CMD,1);
				for (i = 0; i < cdblen; i++) outp(R_FIFO,cdb[i]);
				outp(R_CMD,0x10);
				if (!pcs_wait()) return 0x300;
				break;
			case 3:
				outp(R_CMD,1);
				outp(R_CMD,0x11);
				if (!pcs_wait()) return 0x300;
				if (p_intr != 8 || (inp(R_FLAGS) & 0x1F) != 2) { fprintf(lg,"status: interrupt %02xh  WRONG\n",p_intr); ok = 0; }
				st = inp(R_FIFO);
				i = inp(R_FIFO);
				if (i) replies = (replies << 8) | i;
				goto accept;
			case 6:
				outp(R_CMD,1);
				while (m < nmsgs) outp(R_FIFO,msgs[m++]);
				outp(R_CMD,0x10);
				if (!pcs_wait()) return 0x300;
				break;
			case 7:
				outp(R_CMD,1);
				outp(R_CMD,0x10);
				if (!pcs_wait()) return 0x300;
				if (p_intr != 8) { fprintf(lg,"message: interrupt %02xh  WRONG\n",p_intr); ok = 0; }
				i = inp(R_FIFO);
				if (i) replies = (replies << 8) | i;
			accept:
				outp(R_CMD,0x12);
				if (!pcs_wait()) return 0x300;
				break;
			default: return 0x200;
		}
		if (p_intr & 0x20) return st;
		if (p_intr & 0x40) { fprintf(lg,"invalid command  WRONG\n"); ok = 0; return 0x200; }
	}
}

static int pcs_run(int id,const u8 *cdb,int cdblen,int dir,unsigned long len,u8 far *data) {
	int i;
	(void)dir;
	moved = 0;
	replies = 0;
	outp(R_STAT,id);
	outp(R_CMD,1);
	if (mode == M_DMASELECT) {		/* message and command from memory */
		list[0] = msgs[0];
		for (i = 0; i < cdblen; i++) list[1 + i] = cdb[i];
		pcs_count(1 + cdblen);
		out32(D_CMD,0);
		out32(D_ADDR,phys(list));
		out32(D_COUNT,1 + cdblen);
		outp(R_CMD,0xC2);
		out32(D_CMD,3);
	}
	else {
		outp(R_FIFO,msgs[0]);
		if (nmsgs == 1) for (i = 0; i < cdblen; i++) outp(R_FIFO,cdb[i]);
		outp(R_CMD,nmsgs == 1 ? 0x42 : 0x43);
	}
	if (!pcs_wait()) return 0x300;
	if (p_intr == 0x20) return p_step == 0 ? 0x100 : 0x200;
	if (p_intr != 0x18) return 0x400;
	if (p_step != (nmsgs == 1 ? 4 : 1)) { fprintf(lg,"selection: step %u  WRONG\n",p_step); ok = 0; }
	return pcs_phases(cdb,cdblen,len,data);
}

static void __interrupt __far pcs_irq(void) {
	irqs++;
	p_stat = (u8)inp(R_STAT);
	p_intr = (u8)inp(R_INTR);
	if ((inp(D_STAT) & 0x08) && !p_intr) p_stat = 0xDD;	/* the DMA engine alone */
	outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* ---- both ---- */

static int run(int id,const u8 *cdb,int cdblen,int dir,unsigned long len,u8 far *data) {
	return pcs ? pcs_run(id,cdb,cdblen,dir,len,data) : small ? aic_run(id,cdb,cdblen,dir,len,data) : aha_run(id,cdb,cdblen,dir,len,data);
}

static unsigned long sense(int id) {
	static const u8 cdb[6] = { 3,0,0,0,18,0 };
	u8 far *s = buf + BUFSIZE;
	_fmemset(s,0,18);
	if (run(id,cdb,6,1,18,s) != 0) return 0xFFFFFFul;
	return ((unsigned long)(s[2] & 15) << 16) | ((unsigned)s[12] << 8) | s[13];
}

static int rw(int id,u8 op,unsigned long lba,unsigned n,unsigned size) {
	u8 cdb[10];
	int dir = (op == 0x08 || op == 0x28) ? 1 : 2;
	memset(cdb,0,10);
	cdb[0] = op;
	if (op < 0x20) {
		cdb[1] = (u8)(lba >> 16); cdb[2] = (u8)(lba >> 8); cdb[3] = (u8)lba; cdb[4] = (u8)n;
		return run(id,cdb,6,dir,(unsigned long)n * size,buf);
	}
	cdb[2] = (u8)(lba >> 24); cdb[3] = (u8)(lba >> 16); cdb[4] = (u8)(lba >> 8); cdb[5] = (u8)lba;
	cdb[7] = (u8)(n >> 8); cdb[8] = (u8)n;
	return run(id,cdb,10,dir,(unsigned long)n * size,buf);
}

static void pattern(unsigned long lba,unsigned n,unsigned seed) {
	unsigned far *p = (unsigned far *)buf;
	unsigned i, k;
	for (k = 0; k < n; k++) for (i = 0; i < 256; i++) *p++ = (unsigned)((lba + k) * 257u + i * 3u + seed);
}

static unsigned differ(unsigned long lba,unsigned n,unsigned seed) {
	unsigned far *p = (unsigned far *)buf;
	unsigned i, k, bad = 0;
	for (k = 0; k < n; k++) for (i = 0; i < 256; i++) if (*p++ != (unsigned)((lba + k) * 257u + i * 3u + seed)) bad++;
	return bad;
}

static void write_read(const char *what,u8 wr,u8 rd,unsigned long lba,unsigned n,unsigned seed) {
	pattern(lba,n,seed);
	check(what,rw(0,wr,lba,n,512),0);
	_fmemset(buf,0,BUFSIZE);
	check("    read again",rw(0,rd,lba,n,512),0);
	check("    wrong words",differ(lba,n,seed),0);
}

static void __interrupt __far irq_handler(void) {
	irqs++;
	outp(DMACNTRL0,inp(DMACNTRL0) & ~0x05);
	outp(0xA0,0x20);
	outp(0x20,0x20);
}

static void pcs_test(void) {
	static u8 cdb[12];
	static const u8 modes[5] = { M_PARTS, M_LIST, M_DMASELECT, M_PIO, M_PAD };
	static const char *const names[5] = { "READ(10) in parts", "READ(10) with a page list", "READ(10), selection with DMA",
		"READ(10), programmed I/O", "READ(10), padding" };
	void (__interrupt __far *old)(void);
	u8 mask = (u8)inp(0xA1), mask1 = (u8)inp(0x21);
	unsigned i, n;
	unsigned long t;

	for (i = 0; i < 5; i++) {
		n = modes[i] == M_PIO ? 2 : 60;
		mode = modes[i];
		_fmemset(buf,0,BUFSIZE);
		check(names[i],rw(0,0x28,10000,n,512),0);
		check("    bytes",moved,n * 512ul);
		mode = M_DMA;
		if (modes[i] == M_PAD) check("    nothing in memory",*(unsigned far *)buf,0);
		else check("    wrong words",differ(10000,n,99),0);
	}
	mode = M_PARTS;
	write_read("WRITE(10) in parts",0x2A,0x28,20000,40,66);
	mode = M_LIST;
	write_read("WRITE(10) with a page list",0x2A,0x28,20100,40,77);
	mode = M_PIO;
	write_read("WRITE(10), programmed I/O",0x2A,0x28,20200,2,88);
	mode = M_DMA;

	msgs[1] = 0x01; msgs[2] = 3; msgs[3] = 1; msgs[4] = 50; msgs[5] = 8;	/* synchronous transfer request */
	nmsgs = 6;
	memset(cdb,0,12);
	check("a request for synchronous transfers",run(0,cdb,6,0,0,NULL),0);
	check("MESSAGE REJECT",replies,0x07);
	msgs[1] = 0x06;
	nmsgs = 2;
	check("ABORT: the bus is free",run(0,cdb,6,0,0,NULL),0x200);
	msgs[1] = 0x0C;
	check("BUS DEVICE RESET",run(0,cdb,6,0,0,NULL),0x200);
	nmsgs = 1;
	check("TEST UNIT READY after it",run(0,cdb,6,0,0,NULL),2);
	check("sense: unit attention",sense(0),0x062900ul);

	/* select with 3 messages: the target refuses the queue tag, and then wants the command */
	outp(R_STAT,0);
	outp(R_FIFO,0x80); outp(R_FIFO,0x20); outp(R_FIFO,5);
	for (i = 0; i < 6; i++) outp(R_FIFO,0);
	outp(R_CMD,0x46);
	pcs_wait();
	check("select with a queue tag, interrupt",p_intr,0x18);
	check("    step",p_step,2);
	check("    message in",p_stat & 7,7);
	replies = 0;
	check("    and the command",pcs_phases(cdb,6,0,NULL),0);
	check("    MESSAGE REJECT",replies,0x07);

	/* without ATN, and without enough bytes for the command */
	outp(R_FIFO,0); outp(R_FIFO,0);
	outp(R_CMD,0x41);
	pcs_wait();
	check("select without ATN, 2 bytes, interrupt",p_intr,0x18);
	check("    step",p_step,3);
	check("    command phase",p_stat & 7,2);
	outp(R_CMD,0x42);
	pcs_wait();
	check("a selection while connected",p_intr,0x40);
	check("    status bit",p_stat & 0x40,0x40);
	outp(R_CMD,3);
	pcs_wait();
	check("bus reset",p_intr,0x80);
	outp(R_CMD,0x90);
	pcs_wait();
	check("a transfer without a target",p_intr,0x40);
	run(0,cdb,6,0,0,NULL);
	sense(0);

	/* the chip sees the bus reset, but is told not to interrupt */
	outp(R_CONTROL1,0x47);
	outp(R_CMD,3);
	delay(2);
	check("bus reset without an interrupt",inp(R_STAT) & 0x80,0);
	outp(R_CONTROL1,7);
	run(0,cdb,6,0,0,NULL);
	sense(0);

	/* the interrupt line: IRQ 11, level triggered */
	old = _dos_getvect(0x73);
	_dos_setvect(0x73,pcs_irq);
	outp(0xA1,mask & ~0x08);
	outp(0x21,mask1 & ~4);
	irqs = 0;
	outp(R_INTR,150);			/* time-out after 246 ms, 4.5 timer ticks */
	outp(R_STAT,5);
	t = ticks();
	while (ticks() == t);
	t = ticks();
	outp(R_CMD,0x41);
	while (ticks() - t < 3);
	check("selection: not yet",irqs,0);
	while (ticks() - t < 6);
	check("the time-out interrupts",irqs,1);
	check("    disconnected",p_intr,0x20);
	/* DMA done: a transfer whose DMA count is smaller than the SCSI one */
	irqs = 0;
	outp(R_STAT,0);
	outp(R_CMD,1);
	outp(R_FIFO,0x80);
	outp(R_FIFO,0x12); outp(R_FIFO,0); outp(R_FIFO,0); outp(R_FIFO,0); outp(R_FIFO,36); outp(R_FIFO,0);
	outp(R_CMD,0x42);
	delay(20);
	check("INQUIRY, data phase",irqs == 1 && (p_stat & 7) == 1,1);
	pcs_count(36);
	out32(D_COUNT,20);
	out32(D_ADDR,phys(buf));
	outp(R_CMD,0x90);
	_fmemset(buf,0xEE,36);
	out32(D_CMD,0xC3);
	delay(20);
	check("DMA done interrupts",irqs == 2 && p_stat == 0xDD,1);
	check("    20 bytes",pcs_left() == 16 && buf[19] != 0xEE && buf[20] == 0xEE,1);
	out32(D_COUNT,16);
	out32(D_ADDR,phys(buf) + 20);
	out32(D_CMD,0x83);
	delay(20);
	check("the rest, then the status phase",irqs == 3 && (p_stat & 7) == 3,1);
	outp(0xA1,mask);
	outp(0x21,mask1);
	_dos_setvect(0x73,old);
	p_intr = 0;
	check("INQUIRY, status",pcs_phases(cdb,6,0,NULL),0);
}

int main(int argc,char **argv) {
	static u8 cdb[12];
	unsigned long t, total, lba;
	unsigned n, i;
	union REGS r;
	struct SREGS sr;

	small = argc > 1 && atoi(argv[1]) == 1520;
	pnp = small && strlen(argv[1]) > 4;
	cp = argc > 1 && atoi(argv[1]) == 1542 && strlen(argv[1]) > 4;
	pcs = argc > 1 && atoi(argv[1]) == 974;
	base = small ? 0x340 : 0x334;
	lg = fopen("SCSIDISK.LOG","w");
	if (!lg) return 1;
	buf = (u8 far *)_fmalloc(BUFSIZE + 256u);
	msgs[0] = 0x80;
	fprintf(lg,"%s\n",pcs ? "Am53C974" : pnp ? "AHA-1520 Plug & Play" : small ? "AHA-1520" : cp ? "AHA-1542CP" : "AHA-1542B");
	if (pnp) pnp_test();
	if (cp) cp_test();
	check("the card is there",pcs ? pcs_init() : small ? aic_init() : aha_init(),0);

	/* a bus reset, and the unit attention after it */
	if (small) {
		outp(SCSISEQ,1);
		delay(1);
		check("SSTAT1: SCSI reset",inp(SSTAT1) & 0x20,0x20);
		outp(SCSISEQ,0);
		outp(SSTAT1,0xFF);
	}
	else if (pcs) {
		outp(R_CMD,3);
		pcs_wait();
		check("bus reset interrupts",p_intr,0x80);
	}
	else outp(base,0x10);
	memset(cdb,0,12);
	check("TEST UNIT READY after a bus reset",run(0,cdb,6,0,0,NULL),2);
	check("sense: unit attention, reset",sense(0),0x062900ul);
	check("TEST UNIT READY",run(0,cdb,6,0,0,NULL),0);
	check("sense: nothing",sense(0),0);
	t = ticks();
	check("nobody at ID 5",run(5,cdb,6,0,0,NULL),0x100);

	cdb[0] = 0x12; cdb[4] = 36;
	check("INQUIRY",run(0,cdb,6,1,36,buf),0);
	check("bytes",moved,36);
	check("type, removable, version, format",((unsigned long)buf[0] << 24) | get3(buf + 1),0x00000202ul);
	buf[36] = 0;
	fprintf(lg,"%Fs\n",buf + 8);
	cdb[4] = 5;
	check("INQUIRY, 5 bytes",run(0,cdb,6,1,36,buf),0);
	check("bytes",moved,5);
	cdb[1] = 0x20; cdb[4] = 36;
	msgs[0] = 0x81;
	if (small || pcs) {
		check("INQUIRY of logical unit 1",run(0,cdb,6,1,36,buf),0);
		check("not there",buf[0],0x7F);
	}
	msgs[0] = 0x80;

	memset(cdb,0,12);
	cdb[0] = 0x25;
	check("READ CAPACITY",run(0,cdb,10,1,8,buf),0);
	total = (((unsigned long)buf[0] << 24) | get3(buf + 1)) + 1;
	fprintf(lg,"%lu sectors\n",total);
	check("sector length",get3(buf + 5),512);

	memset(cdb,0,12);
	cdb[0] = 0x1A; cdb[2] = 0x3F; cdb[4] = 255;
	check("MODE SENSE(6), all pages",run(0,cdb,6,1,255,buf),0);
	check("length byte",buf[0] + 1ul,moved);
	check("sectors in the block descriptor",get3(buf + 5),total);
	cdb[2] = 0x08;
	check("MODE SENSE(6), caching",run(0,cdb,6,1,255,buf),0);
	check("write cache on",buf[14] & 4,4);
	_fmemset(buf,0,4); buf[3] = 0; buf[4] = 8; buf[5] = 10; _fmemset(buf + 6,0,10);
	memset(cdb,0,12);
	cdb[0] = 0x15; cdb[1] = 0x10; cdb[4] = 16;
	check("MODE SELECT(6): write cache off",run(0,cdb,6,2,16,buf),0);
	memset(cdb,0,12);
	cdb[0] = 0x1A; cdb[1] = 0x08; cdb[2] = 0x08; cdb[4] = 255;
	check("MODE SENSE(6), no block descriptor",run(0,cdb,6,1,255,buf),0);
	check("write cache off",buf[6] & 4,0);

	write_read("WRITE(10) with the write cache off",0x2A,0x28,2000,64,11);
	buf[0] = buf[1] = buf[2] = buf[3] = 0; buf[4] = 8; buf[5] = 10; _fmemset(buf + 6,0,10); buf[6] = 4;
	memset(cdb,0,12);
	cdb[0] = 0x15; cdb[1] = 0x10; cdb[4] = 16;
	check("MODE SELECT(6): write cache on",run(0,cdb,6,2,16,buf),0);
	write_read("WRITE(10), 1 sector",0x2A,0x28,3000,1,22);
	write_read("WRITE(6)",0x0A,0x08,4001,7,33);
	write_read("WRITE AND VERIFY",0x2E,0x28,5000,3,44);
	write_read("WRITE(10), the last sector",0x2A,0x28,total - 1,1,55);
	memset(cdb,0,12);
	cdb[0] = 0x35;
	check("SYNCHRONIZE CACHE",run(0,cdb,10,0,0,NULL),0);
	check("READ(10) past the end",rw(0,0x28,total,1,512),2);
	check("sense: illegal request, address",sense(0),0x052100ul);
	memset(cdb,0,12);
	cdb[0] = 0x04;
	check("FORMAT UNIT",run(0,cdb,6,0,0,NULL),2);
	check("sense: illegal request, command",sense(0),0x052000ul);

	/* INT 13h extensions: the BIOS has the same disk */
	{
		static u8 dap[16];
		dap[0] = 16; dap[2] = 7;
		*(void far **)(dap + 4) = buf;
		*(unsigned long *)(dap + 8) = 4001;
		_fmemset(buf,0,3584);
		segread(&sr);
		r.x.ax = 0x4200; r.x.dx = 0x80; r.x.si = FP_OFF(dap); sr.ds = FP_SEG(dap);
		int86x(0x13,&r,&r,&sr);
		check("INT 13h read, carry",r.x.cflag & 1,0);
		check("    wrong words",differ(4001,7,33),0);
	}

	/* a lot of data; scsitest.py --savestate saves and loads a state meanwhile */
	fprintf(lg,"writing and reading\n");
	fflush(lg);
	{
		FILE *f = fopen("READING.TXT","w");
		if (f) fclose(f);
	}
	t = ticks();
	for (n = 0, lba = 10000; lba < 14096; lba += 64) {
		pattern(lba,64,99);
		if (rw(0,0x2A,lba,64,512) != 0) n++;
	}
	check("2 MB written, bad blocks",n,0);
	fprintf(lg,"%lu ms\n",(ticks() - t) * 55); t = ticks();
	for (n = 0, lba = 10000; lba < 14096; lba += 64) {
		_fmemset(buf,0,BUFSIZE);
		if (rw(0,0x28,lba,64,512) != 0 || differ(lba,64,99)) n++;
	}
	check("read again, bad blocks",n,0);
	fprintf(lg,"%lu ms\n",(ticks() - t) * 55);

	/* the CD-ROM */
	memset(cdb,0,12);
	for (i = 0; i < 60 && run(3,cdb,6,0,0,NULL) != 0; i++) { sense(3); delay(100); }
	for (n = 0, lba = CD_DATA_LBA; lba < CD_DATA_LBA + 512; lba += 16) {
		unsigned long far *p = (unsigned long far *)buf;
		_fmemset(buf,0,BUFSIZE);
		if (rw(3,lba & 16 ? 0x28 : 0x08,lba,16,2048) != 0) n++;
		for (i = 0; i < BUFSIZE / 4; i++) if (p[i] != lba * 512ul + i) { n++; break; }
	}
	check("1 MB from the CD-ROM, bad blocks",n,0);

	if (pcs) pcs_test();
	if (small) {
		void (__interrupt __far *old)(void);
		int irq = 9 + ((inp(base + 0x1A) >> 3) & 3);	/* the Plug & Play card: 10, see above */
		u8 mask = (u8)inp(0xA1);

		msgs[1] = 0x01; msgs[2] = 3; msgs[3] = 1; msgs[4] = 50; msgs[5] = 8;	/* synchronous transfer request */
		nmsgs = 6;
		memset(cdb,0,12);
		check("a request for synchronous transfers",run(0,cdb,6,0,0,NULL),0);
		check("MESSAGE REJECT",replies,0x07);
		msgs[1] = 0x06;
		nmsgs = 2;
		check("ABORT: the bus is free",run(0,cdb,6,0,0,NULL),0x200);
		msgs[1] = 0x0C;
		check("BUS DEVICE RESET",run(0,cdb,6,0,0,NULL),0x200);
		nmsgs = 1;
		check("TEST UNIT READY after it",run(0,cdb,6,0,0,NULL),2);
		check("sense: unit attention",sense(0),0x062900ul);
		bucket = 1;
		check("READ(10) into the bit bucket",rw(0,0x28,10000,64,512),0);
		check("bytes",moved,32768ul);
		bucket = 0;
		check("and then a real one",rw(0,0x28,10000,64,512),0);
		check("    wrong words",differ(10000,64,99),0);

		old = _dos_getvect(0x70 + irq - 8);
		_dos_setvect(0x70 + irq - 8,irq_handler);
		outp(0xA1,mask & ~(1 << (irq - 8)));
		outp(0x21,inp(0x21) & ~4);
		outp(DMACNTRL0,0x05);
		delay(1);
		check("software interrupt",irqs,1);
		irqs = 0;
		outp(SSTAT0,0x7F); outp(SSTAT1,0xFF);
		outp(SIMODE1,0x80);			/* selection time-out */
		outp(DMACNTRL0,0x04);
		outp(SCSIID,0x75);
		outp(SXFRCTL1,0x04);			/* after 256 ms, 4.7 timer ticks */
		t = ticks();
		while (ticks() == t);
		t = ticks();
		outp(SCSISEQ,0x40);
		while (ticks() - t < 3);
		check("selection: not yet",irqs,0);
		check("selection started",inp(SSTAT0) & 0x10,0x10);
		while (ticks() - t < 6);
		check("the time-out interrupts",irqs,1);
		outp(SCSISEQ,0);
		outp(SIMODE1,0);
		outp(SSTAT1,0xFF);
		outp(0xA1,mask);
		_dos_setvect(0x70 + irq - 8,old);
	}

	fprintf(lg,"%s\n",ok ? "PASSED" : "FAILED");
	fclose(lg);
	return !ok;
}
