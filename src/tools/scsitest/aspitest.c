/* ASPITEST: test of an ASPI manager under DOS: the one built into DOSBox-X ([scsi] aspi=true), or a driver such as
 * ASPI4DOS.SYS or ASPI2DOS.SYS loaded with DEVICE.
 *
 * scsitest.py makes a CD-ROM as SCSI ID 3, whose sectors from 32 on are filled with 32 bit words that count up over the
 * whole disc, and an empty hard disk as ID 0. Checked are
 *   - the entry point from the device SCSIMGR$, host adapter inquiry, an invalid adapter and command
 *   - get device type of a disk, a CD-ROM drive, nobody
 *   - commands with polling: INQUIRY, READ(10) up to 60 KB and with odd addresses, WRITE(10) and reading it back
 *   - errors: sense data, too few and too many data, a target that is not there
 *   - posting: the address of the SRB, the registers, commands from inside the post routine, two drives at once
 *   - the extended inquiry and the residual length, if the manager has them
 *   - abort and device reset
 *   - 5 MB read in blocks of 32 KB
 * What the managers may do differently is printed as "info" and is not checked.
 *
 * Writes ASPITEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml -3 aspitest.c */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>
#include <fcntl.h>
#include <io.h>
#include <malloc.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

#define CDROM	3
#define DISK	0
#define NOBODY	5

#define DIR_IN		0x08
#define DIR_OUT		0x10
#define DIR_NONE	0x18

#pragma pack(1)
struct srb {
	u8 cmd,status,ha,flags;
	u8 res[4];
	u8 id,lun;
	u32 len;
	u8 senselen;
	void far *data;
	struct srb far *link;
	u8 cdblen,hastat,tstat;
	void far *post;
	u8 work[34];
	u8 cdb[12 + 32];		/* with the sense data after the command */
};
#pragma pack()

static FILE *lg;
static int ok = 1;
static u32 entry;

static void say(const char *f,...) {
	va_list a;
	va_start(a,f); vfprintf(lg,f,a); va_end(a);
	va_start(a,f); vprintf(f,a); va_end(a);
	fflush(lg);
}

static void check(const char *what,u32 got,u32 want) {
	if (got == want) say("ok    %s\n",what);
	else { say("WRONG %s: %lX, expected %lX\n",what,got,want); ok = 0; }
}

static u32 ticks(void) { return *((volatile u32 far *)MK_FP(0x40,0x6C)); }

/* push the address of the SRB, call, and see whether BP, SI, DI, DS and the stack are as before. SS is DGROUP. */
extern u16 call_aspi(void far *srb);
#pragma aux call_aspi = \
	"push	ds" \
	"push	bp" \
	"mov	bp,sp" \
	"push	dx" \
	"push	ax" \
	"mov	si,1234h" \
	"mov	di,5678h" \
	"call	dword ptr ss:entry" \
	"add	sp,4" \
	"xor	ax,ax" \
	"cmp	si,1234h" \
	"je	l1" \
	"or	al,1" \
	"l1: cmp di,5678h" \
	"je	l2" \
	"or	al,2" \
	"l2: cmp bp,sp" \
	"je	l3" \
	"or	al,4" \
	"l3: mov sp,bp" \
	"pop	bp" \
	"pop	bx" \
	"mov	cx,ds" \
	"cmp	bx,cx" \
	"je	l4" \
	"or	al,8" \
	"l4: mov ds,bx" \
	parm [dx ax] value [ax] modify [bx cx dx si di es];

static int has_residual = 0;		/* the extended inquiry says so */
static u16 saved_ok = 0;		/* registers that a call did not preserve */

static void aspi(struct srb far *s) { saved_ok |= call_aspi(s); }

static struct srb far *new_srb(void) {
	struct srb far *s = _fmalloc(sizeof(struct srb));
	if (s == NULL) { say("no memory\n"); exit(1); }
	return s;
}

/* a command: the CDB, the data */
static void prepare(struct srb far *s,int id,int flags,const u8 *cdb,int cdblen,void far *data,u32 len) {
	_fmemset(s,0,sizeof(*s));
	s->cmd = 2;
	s->flags = (u8)flags;
	s->id = (u8)id;
	s->len = len;
	s->senselen = 18;
	s->data = data;
	s->cdblen = (u8)cdblen;
	_fmemcpy(s->cdb,cdb,cdblen);
}

static int wait(struct srb far *s) {
	const u32 t = ticks();
	while (((volatile struct srb far *)s)->status == 0) {
		if (ticks() - t > 18ul * 15ul) { say("WRONG no answer after 15 s\n"); ok = 0; return 0; }
	}
	return 1;
}

static int run(struct srb far *s) {
	aspi(s);
	return wait(s);
}

static void result(const char *what,struct srb far *s,int status,int ha,int target) {
	char t[80];
	sprintf(t,"%s: status",what); check(t,s->status,status);
	sprintf(t,"%s: host adapter status",what); check(t,s->hastat,ha);
	sprintf(t,"%s: target status",what); check(t,s->tstat,target);
}

static void read10(u8 *c,u32 lba,u16 n) {
	memset(c,0,10);
	c[0] = 0x28; c[2] = (u8)(lba >> 24); c[3] = (u8)(lba >> 16); c[4] = (u8)(lba >> 8); c[5] = (u8)lba;
	c[7] = (u8)(n >> 8); c[8] = (u8)n;
}

static u32 wrong_words(void far *p,u32 first,u16 n) {
	u32 far *q = p,bad = 0;
	u16 i;
	for (i=0;i < n;i++) if (q[i] != first + i) bad++;
	return bad;
}

/********************************************************** posting */
static volatile u16 posts,post_flags,chain_left;
static int buslogic;				/* BTDOSM.SYS: does not post a command that was aborted */
static struct srb far * volatile post_srb[16];

static void __far __cdecl __loadds __saveregs post(struct srb far *s) {
	u16 f;
	_asm {
		pushf
		pop f
	}
	post_flags = f;
	if (posts < 16) post_srb[posts] = s;
	posts++;
	if (chain_left != 0) {		/* give it the next command from here */
		chain_left--;
		s->status = 0;
		s->hastat = s->tstat = 0;
		s->cdb[5]++;		/* the next sector */
		s->data = (u8 far *)s->data + 2048;
		((void (__far __cdecl *)(struct srb far *))entry)(s);	/* segment, then offset */
	}
}

static int wait_posts(u16 n) {
	const u32 t = ticks();
	while (posts < n) if (ticks() - t > 18ul * 15ul) { say("WRONG only %u posts\n",posts); ok = 0; return 0; }
	return 1;
}

static void string16(const char *what,u8 far *p) {
	char t[17];
	_fmemcpy(t,p,16); t[16] = 0;
	say("info  %s \"%s\"\n",what,t);
}

int main(void) {
	struct srb far *s,far *q;
	u8 far *buf,far *b;
	u8 c[12];
	u16 i;
	u32 t;
	int h;
	unsigned n;

	lg = fopen("ASPITEST.LOG","w");
	if (_dos_open("SCSIMGR$",O_RDONLY,&h) != 0) { say("no SCSIMGR$\nFAILED\n"); return 1; }
	{
		union REGS r;
		struct SREGS g;
		void far *e = &entry;
		segread(&g);
		r.x.ax = 0x4402; r.x.bx = h; r.x.cx = 4; r.x.dx = FP_OFF(e); g.ds = FP_SEG(e);
		intdosx(&r,&r,&g);
		check("IOCTL of SCSIMGR$",r.x.cflag,0);
		say("info  IOCTL returns AX=%X\n",r.x.ax);
	}
	_dos_close(h);
	check("an entry point",entry != 0,1);

	s = new_srb(); q = new_srb();
	buf = _fmalloc(0xF800u);
	if (buf == NULL) { say("no memory\n"); return 1; }

	/* host adapter inquiry */
	_fmemset(s,0,sizeof(*s));
	aspi(s);
	check("host adapter inquiry",s->status,1);
	b = (u8 far *)s;
	check("one host adapter",b[8],1);
	check("its SCSI ID",b[9],7);
	string16("manager",b+10); string16("adapter",b+26);
	buslogic = !_fmemcmp(b+10,"BL ASPI",7);
	say("info  parameters");
	for (i=0;i < 16;i++) say(" %02X",b[42+i]);
	say("\n");
	_fmemset(s,0,sizeof(*s)); s->ha = 1;
	aspi(s);
	check("inquiry of a second one: no success",s->status != 1,1);		/* 81h. ASPI4DOS.SYS 3.22: 0 */
	say("info  its status: %X\n",s->status);
	_fmemset(s,0,sizeof(*s)); s->res[0] = 0x55; s->res[1] = 0xAA; s->res[2] = 14;	/* extended inquiry */
	aspi(s);
	b = (u8 far *)s;
	say("info  extended inquiry: status %X, bytes 4-7 %02X %02X %02X %02X, 58-71",s->status,b[4],b[5],b[6],b[7]);
	for (i=58;i < 72;i++) say(" %02X",b[i]);
	say("\n");
	if (b[4] == 0xAA && b[5] == 0x55) {
		has_residual = b[58] & 2;
		for (i=0;i < 5;i++) {		/* not more than there is room for */
			_fmemset(s,0,sizeof(*s)); _fmemset(b+58,0xEE,8);
			s->res[0] = 0x55; s->res[1] = 0xAA; s->res[2] = (u8)i;
			aspi(s);
			if (b[6] > i || b[58+i] != 0xEE) say("info  extended inquiry with %u bytes: %u, %02X after them\n",i,b[6],b[58+i]);
		}
	}
	_fmemset(s,0,sizeof(*s)); s->cmd = 0x33;
	aspi(s);
	check("an invalid command",s->status,0x80);
	_fmemset(s,0,sizeof(*s)); s->cmd = 5;
	aspi(s);
	say("info  set parameters: status %X\n",s->status);

	/* get device type, drive information */
	for (i=0;i < 8;i++) {
		_fmemset(s,0,sizeof(*s)); s->cmd = 1; s->id = (u8)i;
		aspi(s);
		if (i == DISK || i == CDROM) {
			check(i == DISK ? "device type of the disk: status" : "device type of the CD-ROM: status",s->status,1);
			check("the type",((u8 far *)s)[10],i == DISK ? 0 : 5);
		}
		else if (i != 7) check("nobody there",s->status,0x82);
		else say("info  device type of the adapter: status %X\n",s->status);
	}
	_fmemset(s,0,sizeof(*s)); s->cmd = 1; s->id = CDROM; s->lun = 1;
	aspi(s);
	say("info  device type of LUN 1: status %X, type %X\n",s->status,((u8 far *)s)[10]);
	_fmemset(s,0,sizeof(*s)); s->cmd = 1; s->ha = 1;
	aspi(s);
	check("device type, wrong adapter",s->status,0x81);
	for (i=0;i <= CDROM;i += CDROM) {
		_fmemset(s,0,sizeof(*s)); s->cmd = 6; s->id = (u8)i;
		aspi(s);
		b = (u8 far *)s;
		say("info  drive information of ID %u: status %X, flags %X, drive %X, %u heads, %u sectors\n",i,s->status,b[10],b[11],b[12],b[13]);
	}

	/* commands with polling */
	memset(c,0,sizeof(c)); c[0] = 0x12; c[4] = 36;
	_fmemset(buf,0xEE,64);
	prepare(s,CDROM,DIR_IN,c,6,buf,36);
	aspi(s);
	say("info  status right after the call: %X\n",s->status);
	wait(s);
	result("INQUIRY",s,1,0,0);
	check("the type in it",buf[0],5);
	check("nothing after the data",buf[36],0xEE);

	read10(c,40,1);
	prepare(s,CDROM,DIR_IN,c,10,buf,2048); run(s);
	result("READ(10), one sector",s,1,0,0);
	check("the data",wrong_words(buf,40ul*512ul,512),0);
	prepare(s,CDROM,0,c,10,buf,2048); _fmemset(buf,0,2048); run(s);
	result("the same without a direction",s,1,0,0);
	check("the data",wrong_words(buf,40ul*512ul,512),0);
	read10(c,100,30);
	prepare(s,CDROM,DIR_IN,c,10,buf,61440ul); run(s);
	result("READ(10), 60 KB",s,1,0,0);
	check("the data",wrong_words(buf,100ul*512ul,15360),0);
	read10(c,200,4);
	prepare(s,CDROM,DIR_IN,c,10,buf+1,8192); _fmemset(buf,0xEE,8200); run(s);
	result("READ(10), odd address",s,1,0,0);
	check("the data",wrong_words(buf+1,200ul*512ul,2048),0);
	check("the byte before",buf[0],0xEE); check("the byte after",buf[8193],0xEE);

	/* the disk */
	for (i=0;i < 4096;i++) ((u16 far *)buf)[i] = i * 31 + 7;
	memset(c,0,sizeof(c)); c[0] = 0x2A; c[5] = 100; c[8] = 16;
	prepare(s,DISK,DIR_OUT,c,10,buf,8192); run(s);
	if (s->tstat == 2 && (s->cdb[10+2] & 15) == 6) {	/* unit attention after the reset */
		say("info  unit attention first\n");
		prepare(s,DISK,DIR_OUT,c,10,buf,8192); run(s);
	}
	result("WRITE(10) to the disk",s,1,0,0);
	_fmemset(buf,0,8192);
	c[0] = 0x28;
	prepare(s,DISK,DIR_IN,c,10,buf,8192); run(s);
	result("reading it back",s,1,0,0);
	for (i=0,n=0;i < 4096;i++) if (((u16 far *)buf)[i] != (u16)(i * 31 + 7)) n++;
	check("the data",n,0);
	memset(c,0,sizeof(c));
	prepare(s,DISK,DIR_NONE,c,6,NULL,0); run(s);
	result("TEST UNIT READY",s,1,0,0);

	/* errors */
	read10(c,0x100000ul,1);
	prepare(s,CDROM,DIR_IN,c,10,buf,2048); run(s);
	result("READ(10) past the end",s,4,0,2);
	check("sense key",s->cdb[10+2] & 15,5); check("sense code",s->cdb[10+12],0x21);
	prepare(s,CDROM,DIR_IN,c,10,buf,2048); s->senselen = 0; s->cdb[10] = 0xEE; run(s);
	result("the same without room for sense data",s,4,0,2);
	check("nothing written there",s->cdb[10],0xEE);
	memset(c,0,sizeof(c));
	prepare(s,CDROM,DIR_NONE,c,6,NULL,0); run(s);
	say("info  the next command after that: status %X, target %X\n",s->status,s->tstat);
	c[0] = 0x12; c[4] = 36;
	for (i=0;i < 2;i++) {
		prepare(s,CDROM,i == 0 ? DIR_IN : 0,c,6,buf,100); run(s);
		say("info  36 bytes for a length of 100, %s: status %X, adapter %X, target %X\n",i == 0 ? "checked" : "not checked",s->status,s->hastat,s->tstat);
		_fmemset(buf,0xEE,64);
		prepare(s,CDROM,i == 0 ? DIR_IN : 0,c,6,buf,20); run(s);
		say("info  36 bytes for a length of 20, %s: status %X, adapter %X, target %X\n",i == 0 ? "checked" : "not checked",s->status,s->hastat,s->tstat);
		check("nothing after the 20 bytes",buf[20],0xEE);
	}
	/* the residual length. ASPI4DOS.SYS 3.22 and BTDOSM.SYS do not have it. */
	if (has_residual) {
		static const struct { int dir; u16 len,left; const char *what; } r[] = {
			{ DIR_IN,36,0,"all data" }, { DIR_IN,100,64,"too few data" },
			{ 0,100,64,"too few data, no direction" }, { DIR_IN,20,0,"too many data" }
		};
		char w[60];
		for (i=0;i < 4;i++) {
			prepare(s,CDROM,r[i].dir | 4,c,6,buf,r[i].len); run(s);
			sprintf(w,"residual length, %s",r[i].what);
			check(w,s->len,r[i].left);
			if (i < 3) result(w,s,1,0,0);
			else say("info  %s: status %X, adapter %X, target %X\n",w,s->status,s->hastat,s->tstat);
		}
		/* over 64 KB: 60 KB of 100 KB. There is no memory after the 60 KB that the drive could write to. */
		read10(c,100,30);
		prepare(s,CDROM,DIR_IN | 4,c,10,buf,102400ul); run(s);
		result("60 KB of 100 KB",s,1,0,0);
		check("its residual length",s->len,40960ul);
		check("the data",wrong_words(buf,100ul*512ul,15360),0);
		read10(c,0x100000ul,1);
		prepare(s,CDROM,DIR_IN | 4,c,10,buf,2048); run(s);
		say("info  residual length with a sense error: %lu, status %X, adapter %X, target %X\n",s->len,s->status,s->hastat,s->tstat);
		memset(c,0,sizeof(c)); c[0] = 0x12; c[4] = 36;
		prepare(s,NOBODY,DIR_IN | 4,c,6,buf,36); run(s);
		say("info  residual length with nobody there: %lu, status %X, adapter %X\n",s->len,s->status,s->hastat);
	}
	prepare(s,CDROM,DIR_IN,c,6,buf,100); run(s);
	check("the length stays without the flag",s->len,100);
	t = ticks();
	prepare(s,NOBODY,DIR_IN,c,6,buf,36); run(s);
	result("INQUIRY of nobody",s,4,0x11,0);
	say("info  after about %lu ms\n",(ticks() - t) * 55ul);
	prepare(s,CDROM,DIR_IN,c,6,buf,36); s->lun = 1; run(s);
	say("info  INQUIRY of LUN 1: status %X, target %X, type %X\n",s->status,s->tstat,buf[0]);
	prepare(s,CDROM,DIR_IN,c,6,buf,36); s->ha = 1; s->status = 0; run(s);
	check("a command for a wrong adapter",s->status,0x81);

	/* posting */
	read10(c,300,1);
	posts = 0;
	prepare(s,CDROM,DIR_IN | 1,c,10,buf,2048); s->post = (void far *)post;
	aspi(s);
	if (wait_posts(1)) {
		check("posting: the SRB",(u32)post_srb[0],(u32)s);
		result("posting",s,1,0,0);
		check("the data",wrong_words(buf,300ul*512ul,512),0);
		say("info  interrupts in the post routine: %s\n",(post_flags & 0x200) ? "on" : "off");
	}
	posts = 0; chain_left = 9;
	read10(c,120,1);
	prepare(s,CDROM,DIR_IN | 1,c,10,buf,2048); s->post = (void far *)post;
	aspi(s);
	if (wait_posts(10)) {
		wait(s);
		check("10 commands from the post routine",posts,10);
		check("the data",wrong_words(buf,120ul*512ul,5120),0);
	}
	chain_left = 0;
	posts = 0;
	read10(c,500,8);
	prepare(s,CDROM,DIR_IN | 1,c,10,buf,16384); s->post = (void far *)post;
	memset(c,0,sizeof(c)); c[0] = 0x28; c[5] = 100; c[8] = 16;
	prepare(q,DISK,DIR_IN | 1,c,10,buf+16384u,8192); q->post = (void far *)post;
	aspi(s); aspi(q);
	if (wait_posts(2)) {
		result("two drives at once, CD-ROM",s,1,0,0);
		result("two drives at once, disk",q,1,0,0);
		check("the data of the CD-ROM",wrong_words(buf,500ul*512ul,4096),0);
		for (i=0,n=0;i < 4096;i++) if (((u16 far *)(buf+16384u))[i] != (u16)(i * 31 + 7)) n++;
		check("the data of the disk",n,0);
		check("both were posted",post_srb[0] != post_srb[1],1);
	}
	posts = 0;
	read10(c,700,2);
	prepare(s,CDROM,DIR_IN | 1,c,10,buf,4096); s->post = (void far *)post;
	read10(c,702,2);
	prepare(q,CDROM,DIR_IN | 1,c,10,buf+4096,4096); q->post = (void far *)post;
	aspi(s); aspi(q);
	if (wait_posts(2)) {
		check("two for one drive: the first",(u32)post_srb[0],(u32)s);
		check("status of both",(s->status << 8) | q->status,0x101);
		check("the data",wrong_words(buf,700ul*512ul,2048),0);
	}
	posts = 0;
	read10(c,0x100000ul,1);
	prepare(s,CDROM,DIR_IN | 1,c,10,buf,2048); s->post = (void far *)post;
	aspi(s);
	if (wait_posts(1)) result("posting an error",s,4,0,2);

	/* abort: the status can be both, the command may be faster */
	posts = 0;
	read10(c,2000,20);
	prepare(s,CDROM,DIR_IN | 1,c,10,buf,40960ul); s->post = (void far *)post;
	aspi(s);
	_fmemset(q,0,sizeof(*q)); q->cmd = 3; *(struct srb far * far *)((u8 far *)q + 8) = s;
	aspi(q);
	check("abort: status",q->status,1);
	wait(s);
	if (!buslogic || s->status != 2) wait_posts(1);
	say("info  the aborted command: status %X, adapter %X, target %X, %u posts\n",s->status,s->hastat,s->tstat,posts);
	_fmemset(q,0,sizeof(*q)); q->cmd = 3; *(struct srb far * far *)((u8 far *)q + 8) = s;
	aspi(q);
	check("abort of one that is done: an answer",q->status == 1 || q->status == 3,1);	/* 3: there was nothing to abort */
	say("info  its status: %X\n",q->status);
	read10(c,41,1);
	prepare(s,CDROM,DIR_IN,c,10,buf,2048); run(s);
	say("info  the next command: status %X, target %X, sense %X/%02X\n",s->status,s->tstat,s->cdb[10+2] & 15,s->cdb[10+12]);

	/* reset */
	posts = 0;
	_fmemset(s,0,sizeof(*s)); s->cmd = 4; s->id = CDROM; s->flags = 1; s->post = (void far *)post;
	aspi(s);
	if (wait_posts(1)) {
		check("device reset: status",s->status,1);
		say("info  device reset: adapter %X, target %X\n",s->hastat,s->tstat);
	}
	read10(c,42,1);
	for (i=0;i < 5;i++) {
		prepare(s,CDROM,DIR_IN,c,10,buf,2048); run(s);
		if (s->status == 1) break;
	}
	say("info  %u commands with an error after the reset, sense %X/%02X\n",i,s->cdb[10+2] & 15,s->cdb[10+12]);
	check("then it reads again",s->status,1);
	check("the data",wrong_words(buf,42ul*512ul,512),0);

	/* a lot of data, with polling and posting in turn: scsitest.py --savestate saves and loads a state meanwhile */
	{
		FILE *f = fopen("READING.TXT","w");
		u32 bad = 0;
		if (f != NULL) fclose(f);
		for (i=0;i < 160;i++) {
			const u32 lba = 32ul + (i * 37ul) % 2900ul;
			read10(c,lba,16);
			posts = 0;
			prepare(s,CDROM,DIR_IN | (i & 1),c,10,buf,32768ul); s->post = (void far *)post;
			aspi(s);
			if (!wait(s) || ((i & 1) && !wait_posts(1))) break;
			if (s->status != 1 || wrong_words(buf,lba * 512ul,8192) != 0) bad++;
		}
		check("160 x 32 KB",i,160);
		check("all of them right",bad,0);
	}

	check("registers and stack after all calls",saved_ok,0);
	say(ok ? "PASSED\n" : "FAILED\n");
	fclose(lg);
	return ok ? 0 : 1;
}
