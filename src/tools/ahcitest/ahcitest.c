/* AHCITEST: test of the SATA controller (AHCI) and of the drives on it under DOS, for DOSBox-X's [sata] type=ich9.
 *
 * Expects what ahcitest.py sets up: a hard disk on port 0 whose sectors have their number in each dword (plus the dword's
 * index << 24), a CD-ROM on port 1 with the same per 2048 byte sector, nothing on port 2.
 *
 *   - PCI configuration, controller and port registers, link state and signatures
 *   - with the argument "msi": message signaled interrupts instead of the IRQ (needs an APIC)
 *   - IDENTIFY (PIO), reads and writes with PIO and DMA, scattered memory, byte counts, PRD interrupts, the frames in memory
 *   - 32 commands in the list at once, plain ones and queued ones (NCQ)
 *   - errors: task file error, the command stays issued, recovery; NCQ error log
 *   - software reset, COMRESET, controller reset
 *   - ATAPI: IDENTIFY PACKET DEVICE, REQUEST SENSE, READ CAPACITY (PIO), READ(10) (DMA), an address that is out of range
 *   - 4 seconds of queued reads, 32 at a time, all data checked (for save states)
 *
 * Writes AHCITEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom, 32 bit code because the registers are above 1 MB): wcl386 -bt=dos -l=causeway ahcitest.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <i86.h>

typedef unsigned long u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define BUFSIZE		0x20000UL
#define TABLE(n)	(tables + (n) * 0x200UL)

static FILE *lg;
static volatile u8 *mm;
static int irq_line, ok = 1;
static volatile unsigned irqs, other_irqs;
static volatile u32 seen[3];
static volatile u8 *apic;		/* the local APIC, for message signaled interrupts */

#define R32(o)		(*(volatile u32 *)(mm + (o)))
#define P(n,o)		R32(0x100 + (n) * 0x80 + (o))
#define CMD		0x18
#define TFD		0x20
#define SIG		0x24
#define SSTS		0x28
#define SCTL		0x2C
#define SERR		0x30
#define SACT		0x34
#define CI		0x38

static u8 *lists, *fises, *tables, *buf;

static u32 cfg_read(unsigned devfn,unsigned reg) {
	outpd(0xCF8,0x80000000UL | ((u32)devfn << 8) | (reg & 0xFC));
	return inpd(0xCFC);
}

static u32 ticks(void) { return *((volatile u32 *)0x46C); } /* 55 ms */

static void check(const char *what,u32 got,u32 want) {
	fprintf(lg,"%-44s %08lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) { fprintf(lg,"%-44s %08lxh\n","  expected",want); ok = 0; }
}

static void *dos_alloc(u32 bytes,u32 align) {
	union REGS r;
	memset(&r,0,sizeof(r));
	r.w.ax = 0x100; r.w.bx = (u16)((bytes + align + 15u) >> 4);
	int386(0x31,&r,&r);
	if (r.w.cflag) return NULL;
	return (void *)((((u32)r.w.ax << 4) + align - 1u) & ~(align - 1u));
}

static void __interrupt __far irq_handler(void) {
	u32 is = R32(8);
	unsigned i;
	if (!is) other_irqs++;
	else irqs++;
	is &= 0UL - is;		/* only one port: there has to be another interrupt for the other one */
	for (i = 0; i < 3; i++) if (is & (1UL << i)) {
		u32 v = P(i,0x10);
		P(i,0x10) = v;
		seen[i] |= v;
	}
	R32(8) = is;
	if (apic) { *(volatile u32 *)(apic + 0xB0) = 0; return; }
	if (irq_line >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

static void port_stop(unsigned n) {
	u32 t = ticks();
	P(n,CMD) &= ~1UL;
	while ((P(n,CMD) & 0x8000UL) && ticks() - t < 18);
	P(n,CMD) &= ~0x10UL;
	while ((P(n,CMD) & 0x4000UL) && ticks() - t < 18);
}

static void port_start(unsigned n) {
	u32 t = ticks();
	P(n,0x00) = (u32)lists + n * 1024u; P(n,0x04) = 0;
	P(n,0x08) = (u32)fises + n * 256u; P(n,0x0C) = 0;
	P(n,CMD) |= 0x10UL;
	P(n,SERR) = 0xFFFFFFFFUL;
	P(n,0x10) = 0xFFFFFFFFUL;
	while ((P(n,TFD) & 0x88) && ticks() - t < 54);
	P(n,CMD) |= 1UL;
}

/* recovery after an error */
static void port_restart(unsigned n) {
	u32 t = ticks();
	P(n,CMD) &= ~1UL;
	while ((P(n,CMD) & 0x8000UL) && ticks() - t < 18);
	P(n,SERR) = 0xFFFFFFFFUL;
	P(n,0x10) = 0xFFFFFFFFUL;
	P(n,CMD) |= 1UL;
}

/* a command in a slot with one memory area */
static u8 *setup(unsigned n,unsigned slot,u8 cmd,u32 lba,unsigned count,void *mem,u32 len,unsigned flags) {
	volatile u32 *h = (volatile u32 *)(lists + n * 1024u + slot * 32u);
	u8 *t = TABLE(slot);
	u32 *prd = (u32 *)(t + 0x80);
	memset(t,0,0x200);
	h[0] = 5 | flags | (len ? 0x10000UL : 0); h[1] = 0; h[2] = (u32)t; h[3] = 0; h[4] = h[5] = h[6] = h[7] = 0;
	t[0] = 0x27; t[1] = 0x80; t[2] = cmd;
	t[4] = (u8)lba; t[5] = (u8)(lba >> 8); t[6] = (u8)(lba >> 16); t[7] = 0x40; t[8] = (u8)(lba >> 24);
	if (cmd == 0x60 || cmd == 0x61) {
		t[3] = (u8)count; t[11] = (u8)(count >> 8); t[12] = (u8)(slot << 3);
	}
	else { t[12] = (u8)count; t[13] = (u8)(count >> 8); }
	prd[0] = (u32)mem; prd[1] = 0; prd[2] = 0; prd[3] = len ? len - 1u : 0;
	return t;
}

/* wait until the slots are done or there is an error; 0 = done */
static int wait_done(unsigned n,u32 mask) {
	u32 t = ticks();
	while (ticks() - t < 90) {
		if (seen[n] & 0x40000000UL) return 1;
		if (!((P(n,CI) | P(n,SACT)) & mask)) {
			u32 t2 = ticks();	/* the last interrupt */
			while (seen[n] == 0 && ticks() - t2 < 2);
			return 0;
		}
	}
	return 2;
}

static int run(unsigned n,u32 mask) {
	seen[n] = 0;
	P(n,CI) = mask;
	return wait_done(n,mask);
}

static u32 pattern(u32 sector,u32 dword) { return sector ^ (dword << 24); }

static int good(const void *mem,u32 sector,unsigned count,unsigned size) {
	const u32 *p = (const u32 *)mem;
	unsigned i, k;
	for (i = 0; i < count; i++) for (k = 0; k < size / 4u; k++, p++) if (*p != pattern(sector + i,k)) return 0;
	return 1;
}

static void fill(void *mem,u32 sector,unsigned count) {
	u32 *p = (u32 *)mem;
	unsigned i, k;
	for (i = 0; i < count; i++) for (k = 0; k < 128u; k++) *p++ = pattern(sector + i,k);
}

static u32 prdbc(unsigned n,unsigned slot) { return *(volatile u32 *)(lists + n * 1024u + slot * 32u + 4u); }

static u32 rnd_state = 12345;
static u32 rnd(void) { rnd_state = rnd_state * 1103515245UL + 12345UL; return (rnd_state >> 8) & 0xFFFFFFUL; }

static void disk(void) {
	u16 id[256];
	u32 *prd, total, lba[32], n, t0;
	unsigned i, bad;
	u8 *t;

	setup(0,0,0xEC,0,0,buf,512,0);
	memset(fises,0,256);
	check("IDENTIFY DEVICE",run(0,1),0);
	check("  interrupts: PIO Setup only",seen[0],2);
	check("  byte count",prdbc(0,0),512);
	check("  PIO Setup frame",*(u32 *)(fises + 0x20) & 0xFFFF,0x605F);
	check("  its transfer count",*(u32 *)(fises + 0x30) & 0xFFFF,512);
	check("  task file",P(0,TFD),0x50);
	memcpy(id,buf,512);
	check("  queue depth - 1",id[75],31);
	check("  SATA capabilities",id[76],0x0106);
	check("  hardware reset result (parallel only)",id[93],0);
	check("  LBA48",id[83] & 0x0400,0x0400);
	total = id[100] | ((u32)id[101] << 16);
	fprintf(lg,"  %lu sectors\n",total);

	/* scattered memory: 2 + 1022 + 7168 bytes, an interrupt after the second one */
	t = setup(0,5,0x25,1000,16,NULL,0,0);
	prd = (u32 *)(t + 0x80);
	*(u32 *)(lists + 5 * 32) = 5 | 0x30000UL;
	prd[0] = (u32)buf; prd[3] = 1;
	prd[4] = (u32)buf + 0x10000UL; prd[7] = 1021 | 0x80000000UL;
	prd[8] = (u32)buf + 0x8000UL; prd[11] = 7167;
	memset(buf,0xEE,BUFSIZE);
	memset(fises,0,256);
	check("READ DMA EXT, 3 memory areas",run(0,0x20),0);
	check("  interrupts: D2H, PRD",seen[0],0x21);
	check("  byte count",prdbc(0,5),8192);
	check("  D2H frame",*(u32 *)(fises + 0x40),0x00504034UL);
	check("  behind the first area",buf[2],0xEE);
	memmove(buf + 2,buf + 0x10000UL,1022);
	check("  data",good(buf,1000,2,512) && good(buf + 0x8000UL,1002,14,512),1);

	setup(0,1,0x24,2000,20,buf,20 * 512,0);
	check("READ SECTORS EXT (PIO), 20 sectors",run(0,2),0);
	check("  data",good(buf,2000,20,512),1);
	check("  byte count",prdbc(0,1),20 * 512UL);

	fill(buf,500000UL,40);
	setup(0,2,0x35,3000,40,buf,40 * 512,0x40);
	check("WRITE DMA EXT, 40 sectors",run(0,4),0);
	check("  interrupts",seen[0],1);
	check("  byte count",prdbc(0,2),40 * 512UL);
	setup(0,3,0x34,3010,4,buf,4 * 512,0x40);
	check("WRITE SECTORS EXT (PIO), 4 sectors",run(0,8),0);
	check("  interrupts: D2H, PIO Setup",seen[0],3);
	memset(buf,0,BUFSIZE);
	setup(0,4,0x25,3000,40,buf,40 * 512,0);
	check("  read back",run(0,0x10),0);
	check("  data",good(buf,500000UL,10,512) && good(buf + 10 * 512,500000UL,4,512) && good(buf + 14 * 512,500014UL,26,512),1);

	setup(0,6,0xE7,0,0,NULL,0,0);
	check("FLUSH CACHE",run(0,0x40),0);

	/* more data than memory */
	setup(0,7,0x25,1000,2,buf,512,0);
	memset(buf,0xEE,2048);
	check("overflow: ends",run(0,0x80),0);
	check("  interrupts: D2H, overflow",seen[0],0x01000001UL);
	check("  data, and nothing behind",good(buf,1000,1,512) && buf[512] == 0xEE,1);

	/* the whole list: slots in order, each writes over the one before */
	for (i = 0; i < 32; i++) setup(0,i,0x25,4000 + i * 7,8,buf + (i & 1 ? 0x8000UL + i * 0x800UL : i * 0x800UL),4096,0);
	check("32 commands in the list",run(0,0xFFFFFFFFUL),0);
	bad = 0;
	for (i = 0; i < 32; i++) if (!good(buf + (i & 1 ? 0x8000UL + i * 0x800UL : i * 0x800UL),4000 + i * 7,(i & 1) ? 8 : 8,512)) bad++;
	fprintf(lg,"  %u of the areas were written over by later commands\n",bad);
	if (bad > 16) { fprintf(lg,"  WRONG\n"); ok = 0; }

	/* queued commands */
	for (i = 0; i < 32; i++) {
		lba[i] = rnd() % (total - 8);
		if (lba[i] >= 2992 && lba[i] < 3040) lba[i] = 100;
		setup(0,i,0x60,lba[i],7,buf + i * 0x1000UL,7 * 512,0);
	}
	memset(buf,0,BUFSIZE);
	P(0,SACT) = 0xFFFFFFFFUL;
	check("PxSACT",P(0,SACT),0xFFFFFFFFUL);
	check("32 READ FPDMA QUEUED",run(0,0xFFFFFFFFUL),0);
	check("  interrupts: Set Device Bits",seen[0],8);
	check("  Set Device Bits frame",*(u32 *)(fises + 0x58),0x005040A1UL);
	for (i = bad = 0; i < 32; i++) if (!good(buf + i * 0x1000UL,lba[i],7,512)) bad++;
	check("  wrong blocks",bad,0);
	for (i = 0; i < 8; i++) {
		fill(buf + i * 0x1000UL,600000UL + i * 8,8);
		setup(0,i + 3,0x61,3100 + (7 - i) * 8,8,buf + i * 0x1000UL,4096,0x40);
		if (i == 5) TABLE(i + 3)[7] = 0xC0;	/* forced unit access */
	}
	P(0,SACT) = 0x7F8;
	check("8 WRITE FPDMA QUEUED",run(0,0x7F8),0);
	memset(buf,0,BUFSIZE);
	setup(0,0,0x25,3100,64,buf,64 * 512UL,0);
	check("  read back",run(0,1),0);
	for (i = bad = 0; i < 8; i++) if (!good(buf + (7 - i) * 0x1000UL,600000UL + i * 8,8,512)) bad++;
	check("  wrong blocks",bad,0);

	/* errors */
	setup(0,9,0x25,total,1,buf,512,0);
	setup(0,10,0x25,1000,1,buf,512,0);
	check("read behind the end: error",run(0,0x600),1);
	check("  interrupts: task file error",seen[0],0x40000000UL);
	check("  status, error (IDNF)",P(0,TFD) & 0xFF01UL,0x1001);
	check("  failed and waiting commands in PxCI",P(0,CI),0x600);
	check("  current slot",(P(0,CMD) >> 8) & 31,9);
	port_restart(0);
	check("  PxCI after the restart",P(0,CI),0);
	check("  next command",run(0,0x400),0);
	check("  data",good(buf,1000,1,512),1);

	for (i = 0; i < 6; i++) setup(0,i + 1,0x60,i == 3 ? total + 5 : 1000 + i,1,buf + i * 512,512,0);
	P(0,SACT) = 0x7E;
	check("queued read behind the end: error",run(0,0x7E),1);
	check("  PxSACT: the failed and later ones",P(0,SACT),0x70);
	check("  PxCI",P(0,CI),0);
	port_restart(0);
	check("  PxSACT after the restart",P(0,SACT),0);
	setup(0,0,0x2F,0x10,1,buf,512,0);
	check("  READ LOG EXT, page 10h",run(0,1),0);
	check("  tag, status",buf[0] | ((u32)(buf[2] & 1) << 16) | ((u32)buf[3] << 24),0x10010004UL);
	check("  address",buf[4] | ((u32)buf[5] << 8) | ((u32)buf[6] << 16) | ((u32)buf[8] << 24),total + 5);
	for (i = n = 0; i < 512; i++) n += buf[i];
	check("  checksum",n & 0xFF,0);

	setup(0,0,0xFF,0,0,NULL,0,0);
	check("unknown command: error",run(0,1),1);
	check("  status, error (ABRT)",P(0,TFD) & 0xFF01UL,0x0401);
	port_restart(0);

	/* software reset */
	t = setup(0,0,0,0,0,NULL,0,0x500);
	t[1] = 0; t[15] = 4;
	t = setup(0,1,0,0,0,NULL,0,0);
	t[1] = 0; t[15] = 0;
	memset(fises,0,256);
	P(0,CI) = 1; wait_done(0,1);
	P(0,CI) = 2; wait_done(0,2);
	check("software reset: PxCI",P(0,CI),0);
	check("  status, error",P(0,TFD),0x150);
	check("  signature in the frame",(*(u32 *)(fises + 0x44) << 8) | fises[0x4C],0x101);

	/* COMRESET */
	port_stop(0);
	P(0,SCTL) = 0x301;
	t0 = ticks(); while (ticks() - t0 < 2);
	check("COMRESET: link",P(0,SSTS) & 0xF,0);
	check("  task file, signature",P(0,TFD) == 0x7F && P(0,SIG) == 0xFFFFFFFFUL,1);
	P(0,SCTL) = 0x300;
	t0 = ticks(); while ((P(0,SSTS) & 0xF) != 3 && ticks() - t0 < 18);
	check("  link afterwards",P(0,SSTS),0x123);
	check("  PxSERR",P(0,SERR),0x04010000UL);
	check("  PxIS",P(0,0x10),0x00400040UL);
	check("  signature",P(0,SIG),0x101);
	port_start(0);
	check("  status, error",P(0,TFD),0x150);
	setup(0,0,0x25,7000,8,buf,4096,0);
	check("  read",run(0,1),0);
	check("  data",good(buf,7000,8,512),1);

	/* a while of queued commands */
	{ FILE *f = fopen("QUEUED.TXT","w"); if (f != NULL) fclose(f); }	/* ahcitest.py waits for it */
	n = 0; bad = 0;
	t0 = ticks();
	while (ticks() - t0 < 73 && !bad) {
		for (i = 0; i < 32; i++) {
			lba[i] = 4000 + rnd() % (total - 4008);
			setup(0,i,0x60,lba[i],8,buf + i * 0x1000UL,4096,0);
		}
		P(0,SACT) = 0xFFFFFFFFUL;
		if (run(0,0xFFFFFFFFUL)) { bad = 99; break; }
		for (i = 0; i < 32; i++) if (!good(buf + i * 0x1000UL,lba[i],8,512)) bad++;
		n += 32;
	}
	check("4 s of queued reads: errors",bad,0);
	fprintf(lg,"  %lu commands\n",n);
	if (n < 100) { fprintf(lg,"  WRONG\n"); ok = 0; }
}

static int packet(unsigned slot,const u8 *cdb,u32 len,int dma) {
	u8 *t = setup(1,slot,0xA0,0,0,buf,len,0x20);
	t[3] = dma ? 1 : 0;
	t[5] = (u8)len; t[6] = (u8)(len >> 8);
	if (!dma && len > 0xF000UL) { t[5] = 0; t[6] = 0xF0; }
	memcpy(t + 0x40,cdb,12);
	return run(1,1UL << slot);
}

static void cdrom(void) {
	u8 c[12];
	u16 id[256];
	unsigned i;
	u32 blocks;

	setup(1,0,0xA1,0,0,buf,512,0);
	check("IDENTIFY PACKET DEVICE",run(1,1),0);
	memcpy(id,buf,512);
	check("  SATA capabilities",id[76],0x0006);
	check("  kind: CD-ROM",id[0] & 0xFF00,0x8500);
	setup(1,0,0xEC,0,0,buf,512,0);
	check("IDENTIFY DEVICE: error",run(1,1),1);
	port_restart(1);

	for (i = 0; i < 100; i++) {	/* unit attention, spinning up */
		u32 t0 = ticks();
		memset(c,0,12);
		if (!packet(1,c,0,0)) break;
		port_restart(1);
		c[0] = 0x03; c[4] = 18;
		if (packet(2,c,18,0)) { fprintf(lg,"REQUEST SENSE failed\n"); break; }
		if (i < 3) fprintf(lg,"not ready: sense %02x %02x %02x\n",buf[2],buf[12],buf[13]);
		while (ticks() - t0 < 2);
	}
	check("TEST UNIT READY",i < 100,1);
	memset(c,0,12); c[0] = 0x25;
	check("READ CAPACITY (PIO)",packet(3,c,8,0),0);
	check("  interrupts: D2H, PIO Setup",seen[1],3);
	check("  byte count",prdbc(1,3),8);
	blocks = (((u32)buf[0] << 24) | ((u32)buf[1] << 16) | ((u32)buf[2] << 8) | buf[3]) + 1u;
	fprintf(lg,"  %lu blocks\n",blocks);
	memset(c,0,12); c[0] = 0x28; c[4] = 1; c[5] = 0x2C; c[8] = 20;	/* 300 */
	check("READ(10), DMA, 20 blocks",packet(4,c,40960UL,1),0);
	check("  interrupts: D2H",seen[1],1);
	check("  byte count",prdbc(1,4),40960UL);
	check("  data",good(buf,300,20,2048),1);
	memset(buf,0,40960UL);
	check("READ(10), PIO, 20 blocks",packet(5,c,40960UL,0),0);
	check("  byte count",prdbc(1,5),40960UL);
	check("  data",good(buf,300,20,2048),1);
	c[2] = 0x7F;
	check("READ(10) behind the end: error",packet(6,c,40960UL,1),1);
	check("  sense key in the error register",(P(1,TFD) >> 12) & 0xF,5);
	port_restart(1);
	memset(c,0,12); c[0] = 0x03; c[4] = 18;
	check("REQUEST SENSE",packet(7,c,18,0),0);
	check("  sense: address out of range",(buf[2] & 0xF) | ((u32)buf[12] << 8),0x2105);
}


/* until the drive is ready: how often it was not, and the sense key and code of the first time */
static unsigned until_ready(unsigned *sense) {
	u8 c[12];
	unsigned i;
	*sense = 0;
	for (i = 0; i < 100; i++) {
		const u32 t0 = ticks();
		memset(c,0,12);
		if (!packet(1,c,0,0)) break;
		port_restart(1);
		c[0] = 0x03; c[4] = 18;
		if (packet(2,c,18,0)) return 100;
		if (i == 0) *sense = ((buf[2] & 15) << 8) | buf[12];
		while (ticks() - t0 < 2);
	}
	return i;
}

/* a drive without a drive letter: another disc is not another drive */
static void replace(void) {
	u8 c[12];
	unsigned sense;
	system("imgmount -u d >NUL");
	system("imgmount :sata:1 c:\\cd.iso -t iso >NUL");
	port_restart(1);
	check("drive without a letter: ready",until_ready(&sense) < 100,1);
	P(1,SERR) = 0xFFFFFFFFUL;
	system("imgmount :sata:1 c:\\other.iso -t iso -replace >NUL");
	check("replaced the disc: no change of the link",P(1,SERR),0);
	check("  ready",until_ready(&sense) < 100,1);
	check("  the first sense was: medium changed",sense,0x628);
	memset(c,0,12); c[0] = 0x28; c[4] = 1; c[5] = 0x2C; c[8] = 1;	/* 300 */
	check("  READ(10)",packet(3,c,2048,1),0);
	check("  data of the new disc",*(u32 *)buf,0x5A5A5A5AUL);
}

static void cfg_write(unsigned devfn,unsigned reg,u32 v) {
	outpd(0xCF8,0x80000000UL | ((u32)devfn << 8) | (reg & 0xFC));
	outpd(0xCFC,v);
}

static void *map(u32 addr) {
	union REGS r;
	memset(&r,0,sizeof(r));
	r.w.ax = 0x800; r.w.bx = (u16)(addr >> 16); r.w.cx = (u16)addr; r.w.si = 0; r.w.di = 0x1000;
	int386(0x31,&r,&r);
	return r.w.cflag ? NULL : (void *)(((u32)r.w.bx << 16) | r.w.cx);
}

/* the capability. With "msi" its messages have the vector of the IRQ, which the DOS extender passes on in both modes */
static void msi_on(unsigned devfn,unsigned vec) {
	apic = (volatile u8 *)map(0xFEE00000UL);
	if (apic == NULL) { fprintf(lg,"cannot map the APIC  WRONG\n"); ok = 0; return; }
	cfg_write(devfn,0x84,0xFEE00000UL | (*(volatile u32 *)(apic + 0x20) >> 24 << 12));
	cfg_write(devfn,0x88,vec);
	cfg_write(devfn,0x80,0x00010000UL);
	check("MSI: on",cfg_read(devfn,0x80),0x00010005UL);
}

int main(int argc,char **argv) {
	union REGS r;
	unsigned devfn, i, vec, m1, m2;
	u32 bar, t0;
	const int msi = argc > 1 && !strcmp(argv[1],"msi");
	void (__interrupt __far *old)(void);

	lg = fopen("AHCITEST.LOG","w");
	if (lg == NULL) return 2;
	for (devfn = 0; devfn < 256; devfn += 8) if (cfg_read(devfn,0) == 0x29228086UL) break;
	if (devfn == 256) { fprintf(lg,"no 8086h:2922h\nFAILED\n"); fclose(lg); return 1; }
	bar = cfg_read(devfn,0x24);
	irq_line = (int)(cfg_read(devfn,0x3C) & 0xFF);
	fprintf(lg,"device %u: registers at %08lxh, IRQ %d\n",devfn >> 3,bar,irq_line);
	check("class",cfg_read(devfn,0x08) >> 8,0x010601UL);
	check("interrupt pin",(cfg_read(devfn,0x3C) >> 8) & 0xFF,1);
	outpd(0xCF8,0x80000024UL | ((u32)devfn << 8));
	outpd(0xCFC,0xFFFFFFFFUL);
	check("BAR size mask",inpd(0xCFC),0xFFFFF000UL);
	outpd(0xCFC,bar);
	check("status: a list of capabilities",cfg_read(devfn,0x04) >> 20 & 1,1);
	check("the list starts at",cfg_read(devfn,0x34) & 0xFF,0x80);
	check("MSI: one message, 32-bit address, off",cfg_read(devfn,0x80),0x00000005UL);
	cfg_write(devfn,0x84,0xFFFFFFFFUL); check("MSI: address mask",cfg_read(devfn,0x84),0xFFFFFFFCUL); cfg_write(devfn,0x84,0);
	cfg_write(devfn,0x88,0xFFFFFFFFUL); check("MSI: data mask",cfg_read(devfn,0x88),0xFFFFUL); cfg_write(devfn,0x88,0);

	memset(&r,0,sizeof(r));
	r.w.ax = 0x800; r.w.bx = (u16)(bar >> 16); r.w.cx = (u16)bar; r.w.si = 0; r.w.di = 0x1000;
	int386(0x31,&r,&r);
	if (r.w.cflag) { fprintf(lg,"cannot map the registers\nFAILED\n"); fclose(lg); return 1; }
	mm = (volatile u8 *)(((u32)r.w.bx << 16) | r.w.cx);
	lists = (u8 *)dos_alloc(3 * 1024,1024); fises = (u8 *)dos_alloc(3 * 256,256);
	tables = (u8 *)dos_alloc(32 * 0x200UL,128); buf = (u8 *)dos_alloc(BUFSIZE,4096);
	if (!lists || !fises || !tables || !buf) { fprintf(lg,"out of memory\nFAILED\n"); fclose(lg); return 1; }

	P(0,0x00) = (u32)lists;
	R32(4) = 0x80000001UL;
	t0 = ticks(); while ((R32(4) & 1) && ticks() - t0 < 18);
	check("GHC after the reset",R32(4),0x80000000UL);
	check("CAP",R32(0),0xC1249F05UL);
	check("ports implemented",R32(0x0C),0x3F);
	check("version",R32(0x10),0x00010200UL);
	check("command list address after the reset",P(0,0),(u32)lists);
	check("port 0: link",P(0,SSTS),0x123);
	check("port 0: signature",P(0,SIG),0x00000101UL);
	check("port 0: busy without FRE",P(0,TFD),0x80);
	check("port 1: link",P(1,SSTS),0x123);
	check("port 1: signature",P(1,SIG),0xEB140101UL);
	check("port 2: no link",P(2,SSTS),0);
	check("port 2: task file",P(2,TFD),0x7F);
	check("port 2: signature",P(2,SIG),0xFFFFFFFFUL);
	check("byte access",*(volatile u8 *)(mm + 0x100 + SSTS + 1),1);

	vec = irq_line < 8 ? 0x08 + irq_line : 0x70 + irq_line - 8;
	old = _dos_getvect(vec);
	m1 = inp(0x21); m2 = inp(0xA1);
	_disable();
	_dos_setvect(vec,irq_handler);
	if (msi) msi_on(devfn,vec);	/* the IRQ stays masked */
	else if (irq_line >= 8) { outp(0xA1,m2 & ~(1u << (irq_line - 8))); outp(0x21,m1 & ~0x04u); }
	else outp(0x21,m1 & ~(1u << irq_line));
	_enable();

	port_start(0); port_start(1);
	check("port 0: running",P(0,CMD) & 0xC01FUL,0xC017UL);
	R32(8) = 0xFFFFFFFFUL;
	P(0,0x14) = P(1,0x14) = 0x7900002FUL;
	R32(4) |= 2;
	disk();
	fflush(lg);
	cdrom();
	replace();
	port_stop(0); port_stop(1);
	R32(4) &= ~2UL;
	_disable();
	outp(0x21,m1); outp(0xA1,m2);
	if (msi) cfg_write(devfn,0x80,0);
	_dos_setvect(vec,old);
	_enable();
	fprintf(lg,"%u interrupts, %u without a cause\n",irqs,other_irqs);
	if (irqs < 50 || other_irqs) { fprintf(lg,"  WRONG\n"); ok = 0; }
	fprintf(lg,ok ? "PASSED\n" : "FAILED\n");
	fclose(lg);
	return ok ? 0 : 1;
}
