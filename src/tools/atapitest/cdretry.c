/* CDRETRY: the read error recovery page of the ATAPI CD-ROM drive (secondary master), for cdretry.py.
 * CDRETRY <LBA of a bad sector>. wcl -bt=dos -ml cdretry.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <i86.h>

#define BASE 0x170
typedef unsigned char u8;
static u8 buf[2400], cdb[12];
static unsigned got;

static unsigned long ticks(void) { return *(volatile unsigned long __far *)MK_FP(0x40,0x6C); } /* 55 ms */

static int wait(void) { /* until not busy, the status or -1 */
	const unsigned long t = ticks();
	while (inp(BASE + 7) & 0x80) if (ticks() - t > 300) return -1;
	return inp(BASE + 7);
}

/* the command in cdb[]; data of len bytes to the drive if out is set. Returns the error register, 0 = no error */
static unsigned packet(int out,unsigned len) {
	unsigned i, at = 0, n;
	int s;
	outp(BASE + 6,0xA0);
	wait();
	outp(BASE + 1,0);
	outp(BASE + 4,sizeof(buf) & 0xFF);
	outp(BASE + 5,sizeof(buf) >> 8);
	outp(BASE + 7,0xA0);
	delay(1);
	wait();
	for (i = 0; i < 12; i += 2) outpw(BASE,*(unsigned *)(cdb + i));
	delay(1);
	while ((s = wait()) >= 0 && (s & 8)) {
		n = inp(BASE + 4) + (inp(BASE + 5) << 8);
		for (i = 0; i < n; i += 2, at += 2) {
			if (out) outpw(BASE,at < len ? *(unsigned *)(buf + at) : 0);
			else {
				const unsigned v = inpw(BASE);
				if (at + 1 < sizeof(buf)) *(unsigned *)(buf + at) = v;
			}
		}
		delay(1);
	}
	got = at;
	return s < 0 ? 0xFFFF : ((s & 1) ? inp(BASE + 1) : 0);
}

static void command(u8 op,unsigned long lba) {
	memset(cdb,0,12);
	memset(buf,0xEE,sizeof(buf));
	cdb[0] = op;
	cdb[2] = (u8)(lba >> 24); cdb[3] = (u8)(lba >> 16); cdb[4] = (u8)(lba >> 8); cdb[5] = (u8)lba;
}

static void result(const char *name,unsigned err) {
	if (err) {
		const unsigned long lba = *(unsigned long *)(cdb + 2);
		command(0x03,0);
		cdb[4] = 18;
		packet(0,0);
		/* the sector in the information field, relative to the one of the command */
		printf("%s: sense %X/%02X, sector %+d\n",name,buf[2] & 15,buf[12],(int)(buf[6] - (u8)(lba >> 24)));
	}
	else printf("%s: %u bytes, %02X %02X %02X\n",name,got,buf[0],buf[100],buf[2047]);
}

static void sense(const char *name,u8 pc) {
	unsigned e;
	command(0x5A,0);
	cdb[2] = (u8)(pc << 6 | 1);
	cdb[8] = 64;
	e = packet(0,0);
	printf("page 1 %s: %u, %02X %u\n",name,e,buf[10],buf[11]);
}

static void select(u8 recovery,u8 retries) {
	command(0x55,0);
	cdb[1] = 0x10;
	cdb[8] = 20;
	memset(buf,0,20);
	buf[8] = 1; buf[9] = 10; buf[10] = recovery; buf[11] = retries;
	printf("set %02X %u: %u\n",recovery,retries,packet(1,20));
}

static void reads(unsigned long bad) {
	command(0x28,bad); cdb[8] = 1;
	result("READ(10) bad",packet(0,0));
	command(0xBE,bad); cdb[8] = 1; cdb[9] = 0xF8;
	result("READ CD bad",packet(0,0));
	command(0x28,bad + 1); cdb[8] = 1;
	result("READ(10) good",packet(0,0));
}

/* how long the drive tries to read the bad sector */
static unsigned timed(unsigned long bad) {
	unsigned long t;
	command(0x28,bad - 1); cdb[8] = 1;
	packet(0,0);
	t = ticks();
	command(0x28,bad); cdb[8] = 1;
	packet(0,0);
	return (unsigned)(ticks() - t);
}

int main(int argc,char **argv) {
	const unsigned long bad = argc > 1 ? strtoul(argv[1],0,10) : 0;
	unsigned a, b, c;

	command(0x00,0); /* unit attention */
	packet(0,0);
	command(0x03,0); cdb[4] = 18;
	packet(0,0);
	sense("current",0);
	sense("changeable",1);
	sense("default",2);
	reads(bad);
	a = timed(bad);
	select(0x00,100);
	sense("current",0);
	b = timed(bad);
	select(0x00,0);
	c = timed(bad);
	printf("time with 0 < 3 < 100 retries: %s\n",(c <= a && a + 20 < b) ? "yes" : "no");
	fprintf(stderr,"ticks: %u %u %u\n",c,a,b);
	select(0x01,1);
	sense("current",0);
	reads(bad);
	select(0x00,3);
	reads(bad);
	select(0x01,7);
	outp(BASE + 7,0x08); /* DEVICE RESET */
	delay(100);
	sense("after a reset",0);
	printf("DONE\n");
	return 0;
}
