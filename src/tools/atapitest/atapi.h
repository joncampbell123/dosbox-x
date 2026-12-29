/* Packet commands for the ATAPI CD-ROM drive that is the secondary master, with PIO */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <i86.h>

#define BASE 0x170
typedef unsigned char u8;
#ifndef BUFFER
#define BUFFER 2400 /* a data block of the drive is as large as this at most */
#endif
static u8 buf[BUFFER], cdb[12];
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
