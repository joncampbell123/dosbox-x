/* CDRAW: reads whole sectors (2352 bytes) through MSCDEX, for cdraw.py. CDRAW <sector> <count> ...: a READ LONG request for
 * each pair; the data goes to RAW.BIN, EE where nothing was written. wcl -bt=dos -ml cdraw.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <i86.h>

static unsigned char buf[4 * 2352];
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

int main(int argc,char **argv) {
	union REGS r;
	struct SREGS s;
	void far *p = &req;
	unsigned drive;
	int i, msf;
	FILE *f;

	r.w.ax = 0x1500;
	r.w.bx = 0;
	int86(0x2F,&r,&r);
	if (r.w.bx == 0) {
		printf("no CD-ROM\nDONE\n");
		return 1;
	}
	drive = r.w.cx;
	f = fopen("RAW.BIN","wb");
	if (f == NULL) return 1;
	for (msf = 0; msf < 2; msf++) { /* address as a sector number, then as minute, second and frame */
		for (i = 1; i + 1 < argc; i += 2) {
			unsigned long sector = strtoul(argv[i],0,10), n = sector + 150;
			memset(buf,0xEE,sizeof(buf));
			memset(&req,0,sizeof(req));
			req.length = sizeof(req);
			req.command = 0x80;
			req.address = buf;
			req.count = atoi(argv[i + 1]);
			req.start = msf ? (n / 4500) << 16 | (n / 75 % 60) << 8 | n % 75 : sector;
			req.msf = msf;
			req.raw = 1;
			segread(&s);
			s.es = FP_SEG(p);
			r.w.ax = 0x1510;
			r.w.bx = FP_OFF(p);
			r.w.cx = drive;
			int86x(0x2F,&r,&r,&s);
			printf("%s %lu+%s: status %04X, count %u\n",msf ? "MSF" : "HSG",sector,argv[i + 1],req.status,req.count);
			fwrite(buf,2352,atoi(argv[i + 1]),f);
		}
	}
	fclose(f);
	printf("DONE\n");
	return 0;
}
