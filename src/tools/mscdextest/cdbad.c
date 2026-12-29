/* CDBAD: reads a bad CD-ROM sector through MSCDEX, for cdbad.py. CDBAD <first sector> <audio> <end>: from the first
 * on the CD has 8 sectors, each filled with 10h + its number; the third one is bad. The last 2 sectors of the data track, in
 * front of the first of the audio track, are filled with 20h, the audio with 30h, the data track at the end of the CD with
 * 40h. wcl -bt=dos -ml cdbad.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <i86.h>

static unsigned char buf[27U * 2352];
#pragma pack(push,1)
static struct {
	unsigned char length, unit, command;
	unsigned short status;
	unsigned char reserved[8];
	unsigned char msf;
	void far *address;
	unsigned short count;
	unsigned long start;
	unsigned char raw, size, skip;
} req;
#pragma pack(pop)
static unsigned drive;

/* one byte from the middle of each sector, EE if nothing was written there */
static void show(unsigned size) {
	unsigned i;
	for (i = 0; i < 4; i++) printf(" %02X",buf[i * size + 1000]);
	printf("\n");
}

static void absolute(const char *name,unsigned long sector,unsigned count) {
	union REGS r;
	struct SREGS s;
	memset(buf,0xEE,sizeof(buf));
	segread(&s);
	s.es = FP_SEG(buf);
	r.w.ax = 0x1508;
	r.w.bx = FP_OFF(buf);
	r.w.cx = drive;
	r.w.dx = count;
	r.w.si = (unsigned)(sector >> 16);
	r.w.di = (unsigned)sector;
	int86x(0x2F,&r,&r,&s);
	/* AX has no meaning without an error */
	if (r.w.cflag & 1) printf("1508 %s: error %02X,",name,r.h.al);
	else printf("1508 %s: ok,",name);
	show(2048);
}

static void request(const char *name,unsigned char command,unsigned long sector,unsigned count,unsigned char raw) {
	union REGS r;
	struct SREGS s;
	void far *p = &req;
	memset(buf,0xEE,sizeof(buf));
	memset(&req,0,sizeof(req));
	req.length = sizeof(req);
	req.command = command;
	req.address = command == 0x80 ? (void far *)buf : 0;
	req.count = count;
	req.start = sector;
	req.raw = raw;
	segread(&s);
	s.es = FP_SEG(p);
	r.w.ax = 0x1510;
	r.w.bx = FP_OFF(p);
	r.w.cx = drive;
	int86x(0x2F,&r,&r,&s);
	printf("%02X %s: status %04X, count %u,",command,name,req.status,req.count);
	show(raw ? 2352 : 2048);
}

int main(int argc,char **argv) {
	union REGS r;
	unsigned long first = argc > 1 ? strtoul(argv[1],0,10) : 0;
	unsigned long audio = argc > 2 ? strtoul(argv[2],0,10) : 0;
	unsigned long end = argc > 3 ? strtoul(argv[3],0,10) : 0;

	r.w.ax = 0x1500;
	r.w.bx = 0;
	int86(0x2F,&r,&r);
	if (r.w.bx == 0) {
		printf("no CD-ROM\nDONE\n");
		return 1;
	}
	drive = r.w.cx;
	absolute("good",first,1);
	absolute("bad",first + 2,1);
	absolute("four",first,4);
	absolute("after",first + 3,1);
	request("good",0x80,first,1,0);
	request("bad",0x80,first + 2,1,0);
	request("four",0x80,first,4,0);
	request("raw good",0x80,first,1,1);
	request("raw bad",0x80,first + 2,1,1);
	request("raw four",0x80,first,4,1);
	request("prefetch bad",0x82,first + 2,1,0);
	request("good",0x80,first + 3,1,0);
	request("outside",0x80,400000UL,1,0);
	absolute("outside",400000UL,1);
	absolute("audio",audio,1);
	absolute("data and audio",audio - 2,4);
	request("audio",0x80,audio,1,0);
	request("data and audio",0x80,audio - 2,4,0);
	request("raw audio",0x80,audio,1,1);
	request("raw data and audio",0x80,audio - 2,4,1);
	absolute("last",end - 2,2);
	absolute("past the end",end - 2,4);
	absolute("long, past the end",end - 20,27);
	request("last",0x80,end - 2,2,0);
	request("past the end",0x80,end - 2,4,0);
	request("long, past the end",0x80,end - 20,27,0);
	request("raw last",0x80,end - 2,2,1);
	request("raw past the end",0x80,end - 2,4,1);
	printf("DONE\n");
	return 0;
}
