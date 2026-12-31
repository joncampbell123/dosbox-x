/* CDSWAP: does the guest notice that the disc in a CD-ROM drive without a drive letter was replaced? For cdswap.py.
 *
 * The drives are the secondary IDE master, with packet commands, and SCSI ID 3, through the ASPI manager of DOSBox-X.
 * cd1.iso is in both, "imgmount :ide:2m cd2.iso -t iso -replace" replaces it. The sectors of the images are filled with
 * their number (1 or 2).
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 cdswap.c */
#include "atapi.h"
#include <dos.h>
#include <fcntl.h>
#include <io.h>

#pragma pack(1)
struct srb {
	u8 cmd; volatile u8 status; u8 ha, flags, res[4], id, lun;
	unsigned long len;
	u8 senselen;
	void far *data, far *link;
	u8 cdblen, hastat, tstat;
	void far *post;
	u8 work[34], cdb[12 + 32];
};
#pragma pack()

static unsigned long entry;
static struct srb s;
extern void call_aspi(void far *srb);
#pragma aux call_aspi = "push dx" "push ax" "call dword ptr ds:entry" "add sp,4" parm [dx ax] modify [ax bx cx dx si di es];

static int scsi;

/* the command in cdb[]: the sense key and code, 0 = no error */
static unsigned run(unsigned len) {
	if (!scsi) {
		if (packet(0,0) == 0) return 0;
		command(0x03,0);
		cdb[4] = 18;
		packet(0,0);
		return ((buf[2] & 15) << 8) | buf[12];
	}
	memset(&s,0,sizeof(s));
	s.cmd = 2; s.id = 3; s.senselen = 18; s.cdblen = 10;
	s.flags = len ? 0x08 : 0x18;
	s.len = len; s.data = buf;
	memcpy(s.cdb,cdb,10);
	call_aspi(&s);
	while (s.status == 0);
	if (s.status == 1) return 0;
	return s.tstat == 2 ? ((s.cdb[10 + 2] & 15) << 8) | s.cdb[10 + 12] : 0xFFFF;
}

static unsigned ready(void) { command(0x00,0); return run(0); }

static void content(void) {
	const unsigned long t = ticks();
	unsigned r;
	while ((r = ready()) != 0 && ticks() - t < 200);
	command(0x28,20);
	cdb[8] = 1;
	if (r == 0) r = run(2048);
	printf("%s: sense %X/%02X, disc %u\n",scsi ? "SCSI" : "IDE",r >> 8,r & 255,buf[0]);
}

/* as Windows does it: the tray is locked, the user changes the disc, the guest gets an eject request and opens the tray.
 * The new disc must not be thrown out. A second eject is a real one. */
static void locked(void) {
	char c[80];
	int k;
	command(0x1E,0); cdb[4] = 1; run(0);
	sprintf(c,"imgmount :%s cd2.iso -t iso -replace >NUL",scsi ? "scsi:3" : "ide:2m");
	system(c);
	for (k = 0; k < 2; k++) {
		unsigned r;
		command(0x1E,0); run(0);
		command(0x1B,0); cdb[4] = 2;
		r = run(0);
		printf("%s eject: sense %X/%02X\n",k ? "second" : "locked, replaced,",r >> 8,r & 255);
		if (k == 0) content();
		else { ready(); r = ready(); printf("then: sense %X/%02X\n",r >> 8,r & 255); }
	}
}

static void swap(int n) {
	char c[80];
	unsigned r;
	sprintf(c,"imgmount :%s cd%d.iso -t iso -replace >NUL",scsi ? "scsi:3" : "ide:2m",n);
	system(c);
	r = ready();
	printf("replaced: sense %X/%02X\n",r >> 8,r & 255);
	content();
}

int main(void) {
	int h;
	unsigned n;
	setbuf(stdout,NULL);
	if (_dos_open("SCSIMGR$",O_RDONLY,&h) != 0) { printf("no ASPI manager\n"); return 1; }
	{
		union REGS r;
		struct SREGS sr;
		segread(&sr);
		r.x.ax = 0x4402; r.x.bx = h; r.x.cx = 4; r.x.dx = FP_OFF(&entry); sr.ds = FP_SEG(&entry);
		intdosx(&r,&r,&sr);
	}
	_dos_close(h);
	for (scsi = 0; scsi < 2; scsi++) {
		content();
		swap(2);
		swap(1);
		n = ready();
		printf("then: sense %X/%02X\n",n >> 8,n & 255);
		locked();
	}
	printf("DONE\n");
	return 0;
}
