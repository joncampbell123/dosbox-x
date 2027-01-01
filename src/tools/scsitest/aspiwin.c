/* ASPIWIN: test of ASPI for Windows 3.1 (WINASPI.DLL, and VASPID.386 in enhanced mode) with the same devices as
 * aspitest.c: a CD-ROM as SCSI ID 3 whose sectors from 32 on are filled with 32 bit words that count up.
 *
 * Writes ASPIWIN.LOG in the current directory (PASSED or FAILED on the last line) and ends Windows. Start it with
 * "win aspiwin.exe" (/3 or /s for the mode). WINASPI.DLL and VASPID.386 come with SCSI cards and programs, they go into
 * the SYSTEM directory of Windows.
 *
 * Build (Open Watcom, INCLUDE=%WATCOM%\h;%WATCOM%\h\win): wcl -bt=windows -l=windows -ml -3 aspiwin.c */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

typedef unsigned char u8;
typedef unsigned long u32;

#pragma pack(1)
struct srb {
	u8 cmd,status,ha,flags;
	u8 res[4];
	u8 id,lun;
	u32 len;
	u8 senselen;
	void far *data;
	u32 res1;
	u8 cdblen,hastat,tstat;
	FARPROC post;
	u8 work[34];
	u8 cdb[12 + 32];
};
#pragma pack()

static FILE *lg;
static int ok = 1;
static WORD (FAR PASCAL *support)(void);
static WORD (FAR PASCAL *send)(void far *);
static volatile WORD posts;
static struct srb far * volatile posted;
static FARPROC post_instance;

static void say(const char *f,...) {
	va_list a;
	va_start(a,f); vfprintf(lg,f,a); va_end(a);
	fflush(lg);
}

static void check(const char *what,u32 got,u32 want) {
	if (got == want) say("ok    %s\n",what);
	else { say("WRONG %s: %lX, expected %lX\n",what,got,want); ok = 0; }
}

/* called at interrupt time */
void FAR PASCAL __export Post(struct srb far *s) {
	posted = s;
	posts++;
}

static void run(struct srb far *s,int id,int flags,const u8 *cdb,int cdblen,void far *data,u32 len) {
	const u32 t = GetTickCount();
	WORD w;

	_fmemset(s,0,sizeof(*s));
	s->cmd = 2; s->flags = (u8)flags; s->id = (u8)id; s->len = len; s->senselen = 18; s->data = data; s->cdblen = (u8)cdblen;
	_fmemcpy(s->cdb,cdb,cdblen);
	if (flags & 1) s->post = post_instance;
	w = send(s);
	if (w != 0 && w != 1 && w != 4) say("info  SendASPICommand returns %X\n",w);
	while (((volatile struct srb far *)s)->status == 0 && GetTickCount() - t < 15000ul) {
		MSG m;
		if (PeekMessage(&m,NULL,0,0,PM_REMOVE)) DispatchMessage(&m);
	}
}

static u32 wrong_words(void far *p,u32 first,WORD n) {
	u32 far *q = p,bad = 0;
	WORD i;
	for (i=0;i < n;i++) if (q[i] != first + i) bad++;
	return bad;
}

int PASCAL WinMain(HINSTANCE inst,HINSTANCE prev,LPSTR cmd,int show) {
	HINSTANCE dll;
	WORD w,i;
	int residual;

	(void)prev; (void)cmd; (void)show;
	lg = fopen("ASPIWIN.LOG","w");
	post_instance = MakeProcInstance((FARPROC)Post,inst);
	say("info  %s mode\n",(GetWinFlags() & WF_ENHANCED) ? "enhanced" : "standard");
	SetErrorMode(SEM_NOOPENFILEERRORBOX);
	dll = LoadLibrary("WINASPI.DLL");
	if (dll < HINSTANCE_ERROR) { say("no WINASPI.DLL (%u)\nFAILED\n",(WORD)dll); fclose(lg); ExitWindows(0,0); return 1; }
	support = (WORD (FAR PASCAL *)(void))GetProcAddress(dll,"GetASPISupportInfo");
	send = (WORD (FAR PASCAL *)(void far *))GetProcAddress(dll,"SendASPICommand");
	w = support();
	check("GetASPISupportInfo: status",w >> 8,1);
	check("host adapters",w & 0xFF,1);
	if ((w >> 8) == 1) {
		HGLOBAL h = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT | GMEM_SHARE,sizeof(struct srb));
		HGLOBAL g = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT | GMEM_SHARE,32768ul);
		struct srb far *s = (struct srb far *)GlobalLock(h);
		u8 far *buf = (u8 far *)GlobalLock(g);
		u8 c[12];
		char t[34];

		GlobalPageLock(h); GlobalPageLock(g);
		_fmemset(s,0,sizeof(*s));
		send(s);
		check("host adapter inquiry",s->status,1);
		_fmemcpy(t,(u8 far *)s + 10,32); t[32] = 0;
		say("info  \"%s\"\n",t);
		/* the extended inquiry: does the manager have the residual length? */
		_fmemset(s,0,sizeof(*s)); s->res[0] = 0x55; s->res[1] = 0xAA; s->res[2] = 4;
		send(s);
		_fmemcpy(c,(u8 far *)s + 58,4);
		say("info  extended inquiry: status %X, bytes 4-7 %02X %02X %02X %02X, 58-61 %02X %02X %02X %02X\n",s->status,
			s->res[0],s->res[1],s->res[2],s->res[3],c[0],c[1],c[2],c[3]);
		residual = s->res[0] == 0xAA && s->res[1] == 0x55 && (c[0] & 2);
		_fmemset(s,0,sizeof(*s)); s->cmd = 1; s->id = 3;
		send(s);
		check("get device type",s->status,1);
		check("CD-ROM",((u8 far *)s)[10],5);

		memset(c,0,sizeof(c)); c[0] = 0x12; c[4] = 36;
		run(s,3,0x08,c,6,buf,36);
		check("INQUIRY",((u32)s->status << 16) | (s->hastat << 8) | s->tstat,0x10000ul);
		_fmemcpy(t,buf + 8,24); t[24] = 0;
		say("info  \"%s\"\n",t);
		for (i=0;i < 20;i++) {
			memset(c,0,sizeof(c)); c[0] = 0x28; c[4] = (u8)(i >> 4); c[5] = (u8)(100 + i * 7); c[8] = 14;
			_fmemset(buf,0,28672u);
			run(s,3,0x08 | (i & 1),c,10,buf,28672ul);
			if (s->status != 1 || wrong_words(buf,(((u32)c[4] << 8) + c[5]) * 512ul,7168) != 0) break;
		}
		check("20 x READ(10) of 28 KB",i,20);
		check("status",s->status,1);
		check("posted",posts,10);
		check("the SRB",(u32)posted,(u32)s);
		memset(c,0,sizeof(c)); c[0] = 0x28; c[3] = 0x10; c[8] = 1;
		run(s,3,0x08,c,10,buf,2048);
		check("READ(10) past the end",((u32)s->status << 16) | s->tstat,0x40002ul);
		check("sense key",s->cdb[10+2] & 15,5);

		memset(c,0,sizeof(c)); c[0] = 0x12; c[4] = 36;
		for (i=0;i < 2;i++) {			/* with polling, with a post routine */
			posts = 0;
			run(s,3,0x08 | i,c,6,buf,100);
			say("info  36 bytes for a length of 100: status %X, adapter %X, length %lu\n",s->status,s->hastat,s->len);
			check("the length stays without the flag",s->len,100);
			if (!residual) continue;
			posts = 0;
			run(s,3,0x0C | i,c,6,buf,36);
			check("residual length, all data",s->len,0);
			run(s,3,0x0C | i,c,6,buf,100);
			check("residual length, too few data",s->len,64);
			check("no error",((u32)s->status << 16) | (s->hastat << 8) | s->tstat,0x10000ul);
			check("posts",posts,i * 2);
		}
	}
	say(ok ? "PASSED\n" : "FAILED\n");
	fclose(lg);
	FreeLibrary(dll);
	ExitWindows(0,0);
	return 0;
}
