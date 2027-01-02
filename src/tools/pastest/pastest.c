/* PASTEST: test of the DOS driver of the Pro AudioSpectrum cards: the one built into DOSBox-X ([sblaster] pas driver),
 * or Media Vision's MVSOUND.SYS loaded with DEVICE.
 *
 * Checked are
 *   - INT 2Fh AX=BC00h-BC10h: installation check, version, state table, function table, DMA and IRQ, messages, path
 *   - the functions of the table: mixers, volume, filter, cross channel, real sound, FM split. Set, then get. No register
 *     other than BX may change.
 *   - the state table: what the functions write to the filter and cross channel registers must be there
 *   - the device MVPROAS: commands, the answers to GET, wrong commands
 *   - a sound with the DMA channel and IRQ that the driver reports, with registers written as games do it: from the state
 *     table
 *   - INT 2Fh AX=BC05h: the commands in binary form
 *   - the volume keys, Ctrl+Alt+U, D and M, and INT 2Fh AX=BC0Ah that changes them
 *   - how loud FM music and digital sound are (the runner measures it)
 * All results are printed, so that the outputs of two drivers can be compared. Lines with "info" may differ.
 *
 * Writes PASTEST.LOG (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl -bt=dos -ml pastest.c */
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

#define MV		0x4D56

#define OUTPUT_MIXER	0x00
#define INPUT_MIXER	0x40

/* the state table */
#define ST_MIXER	0x0C		/* B88h */
#define ST_FILTER	0x0E		/* B8Ah */
#define ST_CROSS	0x12		/* F8Ah */
#define ST_RATE		0x14		/* 1388h */
#define ST_COUNT	0x16		/* 1389h */
#define ST_TIMER	0x1A		/* 138Bh */

/* the function table */
enum { F_SETMIXER, F_SETVOLUME, F_SETFILTER, F_SETCROSS, F_GETMIXER, F_GETVOLUME, F_GETFILTER, F_GETCROSS, F_REALSOUND, F_FMSPLIT };

static FILE *lf;
static int errors;
static u8 far *state;
static u32 far *table;
static u16 dma,irq,card_base = 0x388;
static unsigned type;			/* 1 the original card, 2 Plus, 3 PAS 16 */
static char text[4000];			/* the output, while there is no file */
static unsigned text_used;
static union REGS r;
static struct SREGS s;

static void out(const char *fmt,...) {
	va_list va;
	char line[256];

	va_start(va,fmt); vsprintf(line,fmt,va); va_end(va);
	printf("%s\n",line);
	if (lf) { fprintf(lf,"%s\n",line); fflush(lf); }
	else if (text_used + strlen(line) + 2 < sizeof(text)) text_used += sprintf(text + text_used,"%s\n",line);
}

static void check(int ok,const char *what) {
	if (!ok) errors++;
	out("%s %s",ok ? "ok  " : "FAIL",what);
}

static void mv(u8 function) {
	r.w.ax = 0xBC00 | function;
	segread(&s);
	int86x(0x2F,&r,&r,&s);
}

/* a function of the table. The other registers may not change. */
extern u32 call_reg(void far *function,u16 b,u16 c,u16 d);
#pragma aux call_reg = \
	"push bp" \
	"push cx" \
	"push dx" \
	"push si" \
	"push ax" \
	"mov bp,sp" \
	"mov ax,1234h" \
	"mov si,5678h" \
	"mov di,9ABCh" \
	"call dword ptr [bp]" \
	"add sp,4" \
	"xor ax,1234h" \
	"xor si,5678h" \
	"xor di,9ABCh" \
	"or ax,si" \
	"or ax,di" \
	"pop si" \
	"xor dx,si" \
	"or ax,dx" \
	"pop si" \
	"xor cx,si" \
	"or ax,cx" \
	"mov dx,bx" \
	"pop bp" \
	__parm [si ax] [bx] [cx] [dx] __value [dx ax] __modify [bx cx si di];

static u16 func(int n,u16 b,u16 c,u16 d) {
	const u32 v = call_reg((void far*)table[n],b,c,d);

	if ((u16)v != 0) { out("FAIL function %d changes registers",n); errors++; }
	return (u16)(v >> 16);
}

static void hex(const char *what,const u8 far *p,unsigned n) {
	char line[200];
	unsigned i,o = sprintf(line,"%s",what);

	for (i=0;i < n && o < 190;i++) o += sprintf(line + o," %02X",p[i]);
	out("%s",line);
}

/* ---- INT 2Fh */

static int int2f(void) {
	u16 n,i;

	r.w.bx = 0x3F3F; r.w.cx = r.w.dx = 0;
	mv(0);
	out("BC00: BX=%04X CX=%04X DX=%04X",r.w.bx,r.w.cx,r.w.dx);
	if ((r.w.bx ^ r.w.cx ^ r.w.dx) != MV) { out("The driver is not there"); errors++; return 0; }

	r.w.bx = 0x6D20; r.w.cx = 0x2076; r.w.dx = 0x2020;
	mv(1);
	out("info BC01: version %c%c.%c%c, hardware %04X",r.h.bh,r.h.bl,r.h.ch,r.h.cl,r.w.dx);
	check(r.w.ax == MV && r.w.bx >= 0x3031 && r.w.bx <= 0x3039,"version");
	type = r.h.bl & 15;

	mv(2);
	check(r.w.ax == MV && r.w.dx != 0,"state table");
	out("BC02: CX=%u",r.w.cx);
	state = (u8 far*)MK_FP(r.w.dx,r.w.bx);
	hex("info state",state,r.w.cx < 0x23 ? r.w.cx : 0x23);

	r.w.cx = 0;
	mv(3);
	check(r.w.ax == MV && r.w.dx != 0 && r.w.cx >= 10,"function table");
	out("BC03: CX=%u",n = r.w.cx);
	table = (u32 far*)MK_FP(r.w.dx,r.w.bx);
	for (i=0;i < n;i++) if ((u16)(table[i] >> 16) == 0) { check(0,"address in the function table"); return 0; }

	mv(4);
	out("info BC04: DMA %u, IRQ %u, DX=%u",r.w.bx,r.w.cx,r.w.dx);
	check(r.w.ax == MV && r.w.bx < 8 && r.w.cx < 16 && r.w.bx != 4 && r.w.cx > 1,"DMA and IRQ");
	dma = r.w.bx; irq = r.w.cx;

	mv(6);
	out("BC06: \"%.40Fs\"",(char far*)MK_FP(r.w.dx,r.w.bx));
	check(r.w.ax == MV,"message");

	/* save the registers, change them, restore them */
	mv(7);
	i = r.w.bx; n = r.h.ch;
	out("info BC07: AX=%04X cross %02X mixer %02X filter %02X",r.w.ax,r.h.bh,r.h.bl,r.h.ch);
	check(r.w.ax == MV && state[0x12] == (u8)(i >> 8) && state[0x0E] == (u8)n,"save the registers");
	r.w.bx = (i & 0xFF) | 0x0600; r.h.ch = 0x24;
	mv(8);
	check(r.w.ax == MV && state[0x12] == 6 && state[0x0E] == 0x24,"change the registers");
	r.w.bx = i; r.h.ch = (u8)n;
	mv(8);
	check(state[0x12] == (u8)(i >> 8) && state[0x0E] == (u8)n,"restore the registers");

	mv(0x0A);	/* AX is the number of the key, so none */
	out("BC0A: AX=%04X",r.w.ax);

	mv(0x0B);
	out("info BC0B: AX=%04X path \"%.60Fs\"",r.w.ax,(char far*)MK_FP(r.w.dx,r.w.bx));
	mv(0x0C);
	out("BC0C: AX=%04X features %04X CX=%04X base %04X",r.w.ax,r.w.bx,r.w.cx,r.w.dx ^ 0x388);
	if (r.w.ax == MV) card_base = r.w.dx ^ 0x388;
	mv(0x10);
	out("info BC10: AX=%04X BX=%04X CX=%04X DX=%04X",r.w.ax,r.w.bx,r.w.cx,r.w.dx);
	for (i=0x11;i < 0x14;i++) { r.w.bx = 1; r.w.cx = 2; r.w.dx = 3; mv((u8)i); out("BC%02X: AX=%04X BX=%04X CX=%04X DX=%04X",i,r.w.ax,r.w.bx,r.w.cx,r.w.dx); }
	return 1;
}

/* what the driver has set when it was loaded */
static void initial(const char *when) {
	char line[200];
	unsigned c,o,m;

	for (m=0;m <= 0x40;m += 0x40) {
		o = sprintf(line,"%s, mixer %02X:",when,m);
		for (c=0;c < 16;c++) o += sprintf(line + o," %04X",func(F_GETMIXER,0,m,c));
		out("%s",line);
	}
	o = sprintf(line,"%s, volume:",when);
	for (c=0;c < 6;c++) o += sprintf(line + o," %u",func(F_GETVOLUME,0,c,0));
	out("%s, filter %u, cross channel %X, real sound %u, FM split %u",line,func(F_GETFILTER,0,0,0),func(F_GETCROSS,0,0,0),
		func(F_REALSOUND,0,0,0),func(F_FMSPLIT,0,0,0));
}

/* INT 2Fh AX=BC0Fh: the functions once more, with BX as the number */
static void int2f_functions(void) {
	u16 i;

	for (i=1;i <= 4;i++) {	/* the others change what is not to be changed here, or are none: MVSOUND.SYS 3.15 crashes */
		r.w.bx = i; r.w.cx = 0x32; r.w.dx = 0x0001;
		mv(0x0F);
		out("info BC0F/%u: AX=%04X BX=%04X CX=%04X DX=%04X",i,r.w.ax,r.w.bx,r.w.cx,r.w.dx);
	}
}

/* ---- functions */

static void functions(void) {
	static const u8 levels[] = { 0,1,10,33,50,75,99,100 };
	char line[200];
	unsigned c,i,o,m;

	out("filter:");
	for (i=0;i <= 100;i += 10) {
		func(F_SETFILTER,i,0,0);
		o = func(F_GETFILTER,0,0,0);
		out("  %u -> %u, B8Ah %02X",i,o,state[ST_FILTER]);
		/* on the original card the driver mutes the mixers instead of the filter */
		if (inp(card_base + 0x802) != 0xFF && inp(card_base + 0x802) != state[ST_FILTER]) check(0,"B8Ah and the state table");
	}
	check(func(F_GETFILTER,0,0,0) == 100,"filter");

	out("cross channel:");
	for (i=0;i < 16;i++) {
		func(F_SETCROSS,i,0,0);
		if (func(F_GETCROSS,0,0,0) != i || (state[ST_CROSS] & 15) != i) check(0,"cross channel setting");
	}
	func(F_SETCROSS,9,0,0);
	check(func(F_GETCROSS,0xFFFF,0,0) == 9,"cross channel");

	out("volume:");
	for (c=0x40;c < 0x46;c++) {
		o = sprintf(line,"  %02X:",c);
		for (i=0;i < sizeof(levels);i++) {
			func(F_SETVOLUME,levels[i],c,0);
			o += sprintf(line + o," %u->%u",levels[i],func(F_GETVOLUME,0xFFFF,c,0));
		}
		out("%s",line);
	}
	check(func(F_GETVOLUME,0,0x44,0) == 100 && func(F_GETVOLUME,0,0x45,0) == 100,"volume");
	func(F_SETVOLUME,0,0x40,0); func(F_SETVOLUME,0,0x41,0);
	func(F_SETVOLUME,50,0x42,0); func(F_SETVOLUME,50,0x43,0);

	/* a source is on one of the mixers */
	for (m=0;m < 2;m++) {
		const u16 mixer = m ? OUTPUT_MIXER : INPUT_MIXER,other = m ? INPUT_MIXER : OUTPUT_MIXER;
		out("%s mixer:",m ? "output" : "input");
		for (c=0;c < 16;c++) {
			o = sprintf(line,"  %02X:",c);
			for (i=0;i < sizeof(levels);i++) {
				func(F_SETMIXER,levels[i],mixer,c);
				o += sprintf(line + o," %u->%04X/%04X",levels[i],func(F_GETMIXER,0,mixer,c),func(F_GETMIXER,0,other,c));
			}
			out("%s",line);
		}
	}
	/* as it was: everything goes to the output mixer, the microphone and the input mixer are off */
	func(F_SETMIXER,0,INPUT_MIXER,5); func(F_SETMIXER,0,INPUT_MIXER,12);
	check(func(F_GETMIXER,0,OUTPUT_MIXER,1) == 0xFF64,"mixer");

	out("switches:");
	func(F_REALSOUND,100,1,0);
	out("  real sound on: %u, B88h %02X",func(F_REALSOUND,7,0,0),state[ST_MIXER] & 0x40);
	func(F_REALSOUND,0,1,0);
	out("  real sound off: %u, B88h %02X",func(F_REALSOUND,7,0,0),state[ST_MIXER] & 0x40);
	func(F_FMSPLIT,100,1,0);
	out("  FM split on: %u, B88h %02X",func(F_FMSPLIT,7,0,0),state[ST_MIXER] & 0x80);
	func(F_FMSPLIT,0,1,0);
	out("  FM split off: %u, B88h %02X",func(F_FMSPLIT,7,0,0),state[ST_MIXER] & 0x80);
}

/* ---- the device */

static void write_device(int h,const char *text,unsigned n) {
	unsigned done = 0;

	if (_dos_write(h,text,n,&done) != 0 || done != n) { out("FAIL %u of %u written",done,n); errors++; }
}

/* A message ends with a carriage return, the next read gives the line feed and has to be made. MVSOUND.SYS returns the
 * size that was asked for, not the one of the message. */
static void read_device(int h,char *to,unsigned max) {
	unsigned i,n = 0;
	char lf[100];

	memset(to,0,max);
	if (_dos_read(h,to,max - 1,&n) != 0) { out("FAIL reading the device"); errors++; n = 0; }
	to[n] = 0;
	for (i=0;to[i] && to[i] != '\r';i++) if (to[i] == '\t') to[i] = '_';
	if (to[i] != '\r') { out("FAIL no end of the message"); errors++; }
	to[i] = 0;
	memset(lf,0,sizeof(lf));
	if (_dos_read(h,lf,sizeof(lf) - 1,&n) != 0 || lf[0] != '\n') { out("FAIL no line feed after the message"); errors++; }
}

/* MVSOUND.SYS executes the commands at the next timer interrupts */
static void wait_done(void) {
	unsigned i;

	for (i=0;i < 100;i++) {
		delay(60);
		mv(6);
		if (*(char far*)MK_FP(r.w.dx,r.w.bx) != 'B') break;
	}
}

static void command(int h,const char *text,int wait) {
	char answer[100],message[100];

	write_device(h,text,strlen(text));
	write_device(h,"\r\n",2);
	mv(6);
	sprintf(message,"%.80Fs",(char far*)MK_FP(r.w.dx,r.w.bx));
	read_device(h,answer,sizeof(answer));
	if (wait) wait_done();
	out("  %s: \"%s\", read \"%s\"",text,message,answer);
}

static void device(void) {
	static const char *const commands[] = {
		"RESET",
		"SET VOLUME LEVEL TO 50%", "GET VOLUME LEFT LEVEL", "GET VOLUME LEVEL",
		"SET VOLUME LEFT LEVEL TO 20", "GET VOLUME LEFT LEVEL", "GET VOLUME RIGHT LEVEL",
		"SET THE VOLUME BASS TO 75 PERCENT.", "GET VOLUME BASS", "SET VOLUME TREBLE TO 25%", "GET THE VOLUME TREBLE",
		"SET VOLUME LOUDNESS ON", "GET VOLUME LOUDNESS", "SET VOLUME LOUDNESS OFF", "GET VOLUME LOUDNESS",
		"SET VOLUME ENHANCED ON", "GET VOLUME ENHANCED", "SET VOLUME ENHANCED OFF",
		"SET OUTPUT MIXER LEFT PCM TO 040%", "GET OUTPUT MIXER LEFT PCM", "GET OUTPUT MIXER RIGHT PCM",
		"SET OUTPUT MIXER FM TO 60", "GET OUTPUT MIXER FM", "TURN OUTPUT MIXER FM UP 20", "GET OUTPUT MIXER FM",
		"FADE OUTPUT MIXER FM DOWN 50%", "GET OUTPUT MIXER FM", "TURN THE INPUT MIXER FOR THE MIC TO 80%", "GET INPUT MIXER MIC",
		"SET OUTPUT MIXER INT TO 70", "GET OUTPUT MIXER INT", "SET OUTPUT MIXER EXT TO 71", "GET OUTPUT MIXER EXT",
		"SET OUTPUT MIXER SPEAKER TO 72", "GET OUTPUT MIXER SPEAKER", "SET OUTPUT MIXER INPUT TO 73", "GET OUTPUT MIXER INPUT",
		"SET OUTPUT MIXER SB TO 74", "GET OUTPUT MIXER SB", "SET OUTPUT MIXER SYNTH TO 75", "GET OUTPUT MIXER SYNTH",
		"set output mixer fm from 10 to 30", "GET OUTPUT MIXER FM",
		"SET OUTPUT MIXER FM TO 10+20", "GET OUTPUT MIXER FM", "SET OUTPUT MIXER FM TO 300", "GET OUTPUT MIXER FM",
		"SET MUTE ON", "GET MUTE", "SET MUTE OFF", "GET MUTE",
		"SET FILTER TO 50%", "GET FILTER", "SET FILTER TO 100%", "GET FILTER",
		"SET CROSS CHANNEL LEFT TO RIGHT ON", "GET CROSS LEFT TO RIGHT", "GET CROSS CHANNEL",
		"SET CROSS LEFT TO RIGHT OFF", "GET CROSS CHANNEL LEFT TO RIGHT", "SET CROSS CHANNEL TO ON", "GET CROSS LEFT TO LEFT",
		"SET CROSS CHANNEL TO OFF", "GET CROSS LEFT TO LEFT", "SET CROSS LEFT TO LEFT TO ON", "SET CROSS RIGHT TO RIGHT ON",
		"SET REALSOUND ON", "GET REALSOUND", "SET REALSOUND TO OFF", "GET REALSOUND",
		"SET OUTPUT MIXER", "SET", "NONSENSE", "GET", "SET OUTPUT MIXER FM TO", "SET MIXER FM TO 5", "SET OUTPUT MIXER FM TO X",
		"RESET","GET OUTPUT MIXER FM","GET OUTPUT MIXER PCM","GET INPUT MIXER MIC","GET VOLUME LEVEL","GET FILTER",
	};
	char b[100];
	unsigned i;
	int h;

	if (_dos_open("MVPROAS",O_RDWR,&h) != 0) { check(0,"device MVPROAS"); return; }
	r.w.ax = 0x4400; r.w.bx = h;
	intdos(&r,&r);
	out("device MVPROAS: %04X",r.w.dx & 0x80DF);
	read_device(h,b,sizeof(b));
	out("  read \"%s\"",b);
	for (i=0;i < sizeof(commands) / sizeof(commands[0]);i++) command(h,commands[i],1);

	initial("info after RESET");
	command(h,"SET VOLUME LEVEL TO 30%",1);
	out("  volume %u %u",func(F_GETVOLUME,0,0x44,0),func(F_GETVOLUME,0,0x45,0));
	check(func(F_GETVOLUME,0,0x44,0) >= 28 && func(F_GETVOLUME,0,0x44,0) <= 31,"SET VOLUME LEVEL");
	command(h,"SET VOLUME LEVEL TO 100",1);
	/* in two pieces, as redirected output comes */
	write_device(h,"SET OUTPUT MIXER LEFT F",23); write_device(h,"M TO 0%\r",8); wait_done();
	out("  FM %04X %04X",func(F_GETMIXER,0,OUTPUT_MIXER,1),func(F_GETMIXER,0,OUTPUT_MIXER,8));
	check(func(F_GETMIXER,0,OUTPUT_MIXER,1) == 0xFF00 && func(F_GETMIXER,0,OUTPUT_MIXER,8) != 0xFF00,"SET OUTPUT MIXER LEFT FM");
	command(h,"SET OUTPUT MIXER FM TO 100%",1);

	/* over time, and a queue */
	command(h,"HOLD",0);
	command(h,"SET OUTPUT MIXER PCM FROM 0% TO 100% IN 1 SECOND",0);
	command(h,"SET OUTPUT MIXER FM FROM 100% TO 0% IN 1 SECONDS",0);
	delay(200);
	out("  held: PCM %u",func(F_GETMIXER,0,OUTPUT_MIXER,6) & 0xFF);
	command(h,"RELEASE",0);
	delay(500);
	i = func(F_GETMIXER,0,OUTPUT_MIXER,6) & 0xFF;
	out("info   under way: PCM %u, FM %u",i,func(F_GETMIXER,0,OUTPUT_MIXER,1) & 0xFF);
	read_device(h,b,sizeof(b));
	out("info   read \"%s\"",b);
	delay(1500);
	out("  done: PCM %u, FM %u",func(F_GETMIXER,0,OUTPUT_MIXER,6) & 0xFF,func(F_GETMIXER,0,OUTPUT_MIXER,1) & 0xFF);
	check(i > 5 && i < 95 && (func(F_GETMIXER,0,OUTPUT_MIXER,6) & 0xFF) == 100 && (func(F_GETMIXER,0,OUTPUT_MIXER,1) & 0xFF) == 0,"FROM, TO, IN");
	command(h,"SET OUTPUT MIXER FM TO 100%",1);
	_dos_close(h);
}

/* ---- the binary commands, BINARY.H of the SDK */

enum { B_RESET, B_SET, B_GET, B_HOLD, B_RELEASE };
enum { D_CROSS, D_FILTER, D_MIXER, D_REALSOUND, D_VOLUME };
#define T_NUMBER	1
#define T_PERCENT	2
#define YES		0xFFFF
#define UP		0xFFFE
#define DOWN		0xFFFD

static struct Block {
	u16 command,device,select;
	u16 from_flag,from_type,from;
	u16 to_flag,to_type,to;
	u16 reserved1;
	u16 left_flag,left,right_flag,right;
	u16 seconds_flag,seconds;
	u16 reserved2;
	u16 error;
	const char far *message;
} b;

static void block(u16 command,u16 device,u16 select) {
	b.command = command; b.device = device; b.select = select;
	b.message = NULL;
	r.w.ax = 0xBC05;
	segread(&s);
	s.ds = FP_SEG(&b); r.w.dx = FP_SEG(&b); r.w.bx = FP_OFF(&b);
	int86x(0x2F,&r,&r,&s);
	if (r.w.ax != MV || b.error != 0) check(0,"AX or the error number");
}

static void set(u16 device,u16 select,u16 flag,u16 type,u16 value) {
	b.to_flag = flag; b.to_type = type; b.to = value;
	block(B_SET,device,select);
	wait_done();
}

static u16 get(u16 device,u16 select) {
	block(B_GET,device,select);
	return b.left_flag;
}

static void sides(u16 left,u16 right) {
	b.left_flag = left; b.right_flag = right;
	b.left = b.right = 0;
}

static void blocks(void) {
	unsigned v,w;

	memset(&b,0,sizeof(b));
	block(B_RESET,0,0);
	wait_done();
	check(func(F_GETVOLUME,0,0x44,0) == func(F_GETVOLUME,0,0x45,0),"RESET");

	sides(YES,0); set(D_VOLUME,4,YES,T_PERCENT,50);
	v = func(F_GETVOLUME,0,0x44,0); w = func(F_GETVOLUME,0,0x45,0);
	out("  left volume 50%%: %u",v);
	check(v >= 48 && v <= 51 && w != v,"left volume");
	sides(YES,YES); set(D_VOLUME,4,YES,T_NUMBER,20);
	v = func(F_GETVOLUME,0,0x44,0); w = func(F_GETVOLUME,0,0x45,0);
	out("  both volumes 20: %u %u",v,w);
	check(v == w && v != 0 && v < 60,"both volumes");
	sides(YES,0); get(D_VOLUME,4);
	out("  volume: %u, \"%.40Fs\"",b.left,b.message);
	check(b.left == 20 && atoi(b.message) == v,"GET volume");
	sides(YES,YES); set(D_VOLUME,4,UP,T_NUMBER,5); get(D_VOLUME,4); v = b.left;
	sides(YES,YES); set(D_VOLUME,4,DOWN,T_NUMBER,8); get(D_VOLUME,4);
	out("  up 5: %u, down 8: %u",v,b.left);
	check(v == 25 && b.left == 17,"up and down");
	sides(0,0); set(D_VOLUME,2,YES,T_NUMBER,9); set(D_VOLUME,3,YES,T_PERCENT,25);
	out("  bass %u treble %u",func(F_GETVOLUME,0,0x42,0),func(F_GETVOLUME,0,0x43,0));
	check(func(F_GETVOLUME,0,0x42,0) / 2 == 38 && func(F_GETVOLUME,0,0x43,0) / 2 == 13,"bass and treble");
	set(D_VOLUME,1,YES,T_NUMBER,YES); v = func(F_GETVOLUME,0,0x41,0); w = func(F_GETVOLUME,0,0x40,0);
	set(D_VOLUME,1,YES,T_NUMBER,0);
	check(v == 100 && w == 0 && func(F_GETVOLUME,0,0x41,0) == 0,"enhanced stereo");

	set(D_CROSS,2,YES,T_NUMBER,YES);
	v = get(D_CROSS,0);
	out("  cross channel %X, \"%.4Fs\"",v,b.message);
	check(v == 0x0B && func(F_GETCROSS,0,0,0) == 0x0B,"cross channel on");
	set(D_CROSS,2,YES,T_NUMBER,0);
	check(func(F_GETCROSS,0,0,0) == 9,"cross channel off");
	set(D_REALSOUND,0,YES,T_NUMBER,YES);
	v = get(D_REALSOUND,0); w = state[ST_MIXER] & 0x40;
	set(D_REALSOUND,0,YES,T_NUMBER,0);
	check(v == 0xFF && w == 0x40 && get(D_REALSOUND,0) == 0,"real sound");
	set(D_FILTER,0,YES,T_NUMBER,3);
	v = func(F_GETFILTER,0,0,0); w = get(D_FILTER,0);
	set(D_FILTER,0,YES,T_NUMBER,0);
	out("  filter 3: %u, mute %X, then %X",v,w,get(D_FILTER,0));
	check(v == 50 && w == 0 && get(D_FILTER,0) == 0xFF,"filter");
	set(D_FILTER,0,YES,T_NUMBER,6);

	b.left_flag = b.right_flag = YES; b.left = 6; b.right = 13;
	set(D_MIXER,OUTPUT_MIXER,YES,T_PERCENT,50);
	v = func(F_GETMIXER,0,OUTPUT_MIXER,6); w = func(F_GETMIXER,0,OUTPUT_MIXER,13);
	out("  PCM on the output mixer 50%%: %04X %04X",v,w);
	check(v == w && (v & 0xFF) > 45 && (v & 0xFF) < 52,"mixer");
	b.left_flag = b.right_flag = YES; b.left = 6; b.right = 13;
	set(D_MIXER,0xFF,YES,T_NUMBER,31);
	check(func(F_GETMIXER,0,OUTPUT_MIXER,6) == 0xFF64,"mixer that the source is on");
	b.left_flag = b.right_flag = YES; b.left = 6; b.right = 13;
	get(D_MIXER,INPUT_MIXER);
	out("  PCM on the input mixer: %X %u %X %u",b.left_flag,b.left,b.right_flag,b.right);
	check(b.left_flag == 0 && b.right_flag == 0,"GET input mixer");
	b.left_flag = b.right_flag = YES; b.left = 6; b.right = 13;
	get(D_MIXER,OUTPUT_MIXER);
	out("  PCM on the output mixer: %X %u %X %u",b.left_flag,b.left,b.right_flag,b.right);
	check(b.left_flag == 0xFF && b.left == 31 && b.right_flag == 0xFF && b.right == 31,"GET output mixer");

	/* over time, after HOLD and RELEASE */
	block(B_HOLD,0,0);
	sides(YES,YES);
	b.from_flag = YES; b.from_type = T_PERCENT; b.from = 0;
	b.to_flag = YES; b.to_type = T_PERCENT; b.to = 100;
	b.seconds_flag = YES; b.seconds = 1;
	block(B_SET,D_VOLUME,4);
	delay(300); v = func(F_GETVOLUME,0,0x44,0);
	block(B_RELEASE,0,0);
	delay(500); w = func(F_GETVOLUME,0,0x44,0);
	delay(1500);
	out("  held %u, under way %u, done %u",v,w,func(F_GETVOLUME,0,0x44,0));
	check(v < 50 && w > 10 && w < 95 && func(F_GETVOLUME,0,0x44,0) == 100,"FROM, TO, IN");
	memset(&b,0,sizeof(b));
}

/* ---- the keys: the keyboard controller gives the bytes as if they came from the keyboard */

static void key_byte(u8 v) {
	while (inp(0x64) & 2) { }
	outp(0x64,0xD2);
	while (inp(0x64) & 2) { }
	outp(0x60,v);
	delay(30);
}

static void ctrl_alt(u8 scan) {
	key_byte(0x1D); key_byte(0x38);
	key_byte(scan); key_byte(scan | 0x80);
	key_byte(0xB8); key_byte(0x9D);
}

static unsigned key_waits(void) {	/* the key code, or 0 */
	const u16 far *const bios = (const u16 far*)MK_FP(0x40,0);
	unsigned v = 0;

	while (bios[0x1A / 2] != bios[0x1C / 2]) {
		r.h.ah = 0;
		int86(0x16,&r,&r);
		v = r.w.ax;
	}
	return v;
}

static void hot_key(unsigned n,unsigned v) {
	r.w.ax = 0xBC0A; r.w.bx = n; r.w.cx = v;
	int86(0x2F,&r,&r);
}

static void keys(void) {
	unsigned i,v,w;

	memset(&b,0,sizeof(b));
	block(B_RESET,0,0);
	sides(YES,YES); set(D_VOLUME,4,YES,T_NUMBER,30);
	key_waits();
	for (i=0;i < 3;i++) ctrl_alt(0x20);
	sides(YES,YES); get(D_VOLUME,4); v = b.left;
	ctrl_alt(0x16);
	sides(YES,YES); get(D_VOLUME,4);
	out("  volume 30, three times down: %u, up: %u",v,b.left);
	check(v == 27 && b.left == 28,"volume keys");
	check(key_waits() == 0,"the keys are not in the buffer");
	ctrl_alt(0x32); v = get(D_FILTER,0);
	sides(YES,YES); get(D_VOLUME,4); w = b.left;
	ctrl_alt(0x32);
	check(v == 0xFF && w == 28 && get(D_FILTER,0) == 0,"mute key");
	check(key_waits() == 0,"the key is not in the buffer");

	hot_key(0,0xFF); v = r.w.cx;
	hot_key(0,0x2D0C);		/* Ctrl+Alt+X */
	hot_key(0,0xFF); w = r.w.cx;
	out("  key for down: %04X, now %04X",v,w);
	check(v == 0x200C && w == 0x2D0C,"INT 2Fh AX=BC0Ah");
	ctrl_alt(0x20);
	check(key_waits() == 0x2000,"the old key is a normal one");
	ctrl_alt(0x2D);
	sides(YES,YES); get(D_VOLUME,4);
	check(b.left == 27 && key_waits() == 0,"the new key");
	block(B_RESET,0,0);
	hot_key(0,0xFF);
	check(r.w.cx == 0x200C,"RESET of the keys");
}

/* ---- sound */

static volatile unsigned irqs;
static void (__interrupt __far *old_irq)(void);

static void __interrupt __far on_irq(void) {
	const u8 st = (u8)inp(card_base + 0x801);

	outp(card_base + 0x801,st);
	if (st & 8) irqs++;
	if (irq >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* For save states. Sound is running and the registers have unusual values when the runner saves the state, at the file
 * SAVE.NOW. Then everything is changed, and at LOAD.NOW the runner loads the state: the program goes on after SAVE.NOW, and
 * has to find it all as it was. */
static u16 regs[32];
static unsigned nregs;

static void mark(const char *name) {
	int h;

	if (_dos_creat(name,0,&h) == 0) _dos_close(h);
}

static void read_regs(u16 *to) {
	/* PAS Plus and 16: what can be read and does not change by itself */
	static const u16 ports[] = { 0x802,0x803,0xC02,0x1401,0x8000,0x8001,0x8002,0x8003,0xBC00,0xBC02,0xF000,0xF001,0xF002,0xF003,
		0xF400,0xF401,0xF802 };
	unsigned i;

	nregs = 0;
	for (i=type == 1 ? 2 : 0;i < sizeof(ports) / sizeof(ports[0]);i++) {
		if (type == 1 && ports[i] != 0xC02 && ports[i] != 0xBC00 && ports[i] != 0xBC02) continue;
		to[nregs++] = ports[i] == 0xF400 ? (u8)inp(card_base + 0xF400) & 0xF3 : (u8)inp(card_base + ports[i]);
	}
}

/* the timer of the MIDI chip of the original card, a YM3802: 8 us * 6250 = 50 ms */
static int midi_timer(int start) {
	if (type != 1) return 1;
	if (start) {
		outp(card_base + 0x1401,0x80); outp(card_base + 0x1401,0);
		outp(card_base + 0x1802,0x80);
		outp(card_base + 0x1401,8);
		outp(card_base + 0x1800,6250 & 0xFF); outp(card_base + 0x1801,0x80 | (6250 >> 8));
	}
	outp(card_base + 0x1403,0x80);
	outp(card_base + 0x801,0x10);
	delay(200);
	return (inp(card_base + 0x801) & 0x10) != 0;
}

static void save_state(void) {
	static u16 now[32];
	const u16 level = func(F_GETMIXER,0,OUTPUT_MIXER,6);
	const int timer = midi_timer(1);
	unsigned i,first;
	int timer_after;

	outp(card_base + 0xBC00,5);
	if (type != 1) { outp(card_base + 0x8003,0x12); outp(card_base + 0xF401,0x34); outp(card_base + 0xF802,0x98); }
	read_regs(regs);
	mark("SAVE.NOW");
	delay(1000);

	i = irqs; delay(1000); first = irqs - i;
	timer_after = midi_timer(0);
	read_regs(now);
	check(timer && timer_after,"MIDI timer");
	out("info %u interrupts in a second",first);
	check(first >= 9 && first <= 12,"interrupts");
	for (i=0;i < nregs;i++) if (regs[i] != now[i]) { out("FAIL register %u: %02X, was %02X",i,now[i],regs[i]); errors++; }
	i = func(F_GETMIXER,0,OUTPUT_MIXER,6);
	out("info PCM level %04X",i);
	check(i == level,"level");
	mv(4);
	out("info DMA %u, IRQ %u",r.w.bx,r.w.cx);
	check(r.w.bx == dma && r.w.cx == irq,"IRQ and DMA channel of the driver");
}

static void change_all(void) {
	func(F_SETMIXER,0,OUTPUT_MIXER,6); func(F_SETMIXER,0,OUTPUT_MIXER,13);
	outp(card_base + 0xBC00,1);
	if (type == 1) { outp(card_base + 0x1401,0x80); outp(card_base + 0x1401,0); }
	else {
		outp(card_base + 0x8003,0); outp(card_base + 0xF401,0x32); outp(card_base + 0xF802,0);
		outp(card_base + 0xF001,1); outp(card_base + 0xF002,5);
	}
}

/* ---- how loud: a tone at 100%, one at 50%, none at 0%. The runner measures them. */

static void opl(u8 reg,u8 v) {
	unsigned i;

	outp(0x388,reg); for (i=0;i < 6;i++) inp(0x388);
	outp(0x389,v); for (i=0;i < 35;i++) inp(0x388);
}

static void both(unsigned source,unsigned percent) {
	const u16 mixer = source == 1 ? INPUT_MIXER : OUTPUT_MIXER;	/* where MVSOUND.SYS has them */

	func(F_SETMIXER,percent,mixer,source);
	func(F_SETMIXER,percent,mixer,source + 7);
}

static void levels(unsigned source) {
	both(source,100); delay(500);
	both(source,0); delay(400);
	both(source,50); delay(500);
	both(source,0); delay(400);
}

static void fm_levels(void) {
	both(1,0); both(6,0);
	func(F_SETVOLUME,100,0x44,0); func(F_SETVOLUME,100,0x45,0);
	opl(1,0x20);
	opl(0x20,0x21); opl(0x40,0x3F); opl(0x60,0xF0); opl(0x80,0x00);	/* only the second operator is heard */
	opl(0x23,0x21); opl(0x43,0x00); opl(0x63,0xF0); opl(0x83,0x00);
	opl(0xC0,0x31);
	opl(0xA0,0xC5); opl(0xB0,0x20 | (3 << 2) | 1);
	delay(400);
	levels(1);
	/* the mute key: silent, then as before */
	ctrl_alt(0x32); both(1,100); delay(400);
	ctrl_alt(0x32); delay(500);
	opl(0xB0,0); both(1,0);
	delay(400);
}

static const u8 page_port[8] = { 0x87,0x83,0x81,0x82,0x8F,0x8B,0x89,0x8A };

/* ---- recording: 16384 bytes into a file, for the runner */

#define REC_SIZE	16384U

/* ---- the CD, for the recording of the input mixer: a tone in an audio track */

#pragma pack(push,1)
static struct { u8 len,unit,command; u16 status; u8 reserved[8]; u8 mode; u32 start,count; } cd_request;
#pragma pack(pop)

static int cd_command(u8 command,u32 start) {
	union REGS r;
	struct SREGS s;

	memset(&cd_request,0,sizeof(cd_request));
	cd_request.len = sizeof(cd_request); cd_request.command = command;
	cd_request.start = start; cd_request.count = 75UL * 60;
	segread(&s);
	r.x.ax = 0x1510; r.x.cx = 3;
	s.es = FP_SEG((void far*)&cd_request); r.x.bx = FP_OFF((void far*)&cd_request);
	int86x(0x2F,&r,&r,&s);
	return !(cd_request.status & 0x8000);
}

static void record(unsigned bits,unsigned channels,const char *name) {
	u8 far *mem = (u8 far*)_fmalloc(REC_SIZE * 2 + 16);
	const u8 vec = (u8)(irq < 8 ? 8 + irq : 0x68 + irq);
	const u16 mask_port = irq < 8 ? 0x21 : 0xA1;
	const u8 mask_bit = (u8)(1 << (irq & 7)),page = page_port[dma];
	const u16 count = dma < 4 ? REC_SIZE : REC_SIZE / 2,count_port = dma < 4 ? dma * 2 + 1 : 0xC2 + (dma & 3) * 4;
	const u16 ms = (u16)(REC_SIZE / 2 * 1000UL / (22096UL * channels * (bits / 8)));
	const u16 rate = 1193180UL / 22050;
	char name2[16];
	u32 lin;
	u8 old_mask;
	unsigned i,left;
	int file;

	if (mem == NULL) { check(0,"memory"); return; }
	lin = ((u32)FP_SEG(mem) << 4) + FP_OFF(mem);
	if ((lin & 0xFFFF) > 0x10000UL - REC_SIZE) { i = (unsigned)(0x10000UL - (lin & 0xFFFF)); mem += i; lin += i; }
	if (lin & 1) { mem++; lin++; }
	for (i=0;i < REC_SIZE;i++) mem[i] = 0x55;

	old_irq = _dos_getvect(vec);
	_dos_setvect(vec,on_irq);
	old_mask = (u8)inp(mask_port);
	outp(mask_port,old_mask & ~mask_bit);

	/* once, from the card to the memory */
	if (dma < 4) {
		outp(0x0A,4 | dma); outp(0x0C,0); outp(0x0B,0x44 | dma);
		outp(dma * 2,(u8)lin); outp(dma * 2,(u8)(lin >> 8));
	}
	else {
		outp(0xD4,dma); outp(0xD8,0); outp(0xD6,0x44 | (dma & 3));
		outp(0xC0 + (dma & 3) * 4,(u8)(lin >> 1)); outp(0xC0 + (dma & 3) * 4,(u8)(lin >> 9));
	}
	outp(count_port,(u8)(count - 1)); outp(count_port,(u8)((count - 1) >> 8));
	outp(page,(u8)(lin >> 16) & (dma < 4 ? 0xFF : 0xFE));
	if (dma < 4) outp(0x0A,dma); else outp(0xD4,dma & 3);

	outp(card_base + 0x802,state[ST_FILTER] &= 0x3F);
	if (type == 3) outp(card_base + 0x8001,bits == 16 ? inp(card_base + 0x8001) | 4 : inp(card_base + 0x8001) & ~4);
	outp(card_base + 0xC02,state[ST_CROSS] = (state[ST_CROSS] & 0x0F) | (channels == 1 ? 0x20 : 0));	/* input */
	outp(card_base + 0x1003,state[ST_TIMER] = 0x36);
	/* without the native stereo mode of the PAS 16 every tick is one channel */
	i = channels == 2 ? rate / 2 : rate;
	outp(card_base + 0x1000,(u8)i); outp(card_base + 0x1000,(u8)(i >> 8));
	outp(card_base + 0x1003,state[ST_TIMER] = 0x74);
	outp(card_base + 0x1001,(u8)(count / 4)); outp(card_base + 0x1001,(u8)((count / 4) >> 8));
	outp(card_base + 0x801,inp(card_base + 0x801));
	outp(card_base + 0x803,inp(card_base + 0x803) | 8);
	irqs = 0;
	outp(card_base + 0xC02,state[ST_CROSS] |= 0xC0);
	outp(card_base + 0x802,state[ST_FILTER] |= 0xC0);
	delay(ms);
	_disable();
	if (dma < 4) outp(0x0C,0); else outp(0xD8,0);
	left = inp(count_port); left |= inp(count_port) << 8;
	_enable();
	delay(ms + ms / 4);
	outp(card_base + 0x802,state[ST_FILTER] &= 0x3F);
	outp(card_base + 0xC02,state[ST_CROSS] = (state[ST_CROSS] & 0x3F) | 0x10);
	outp(card_base + 0x803,inp(card_base + 0x803) & ~8);
	if (type == 3) outp(card_base + 0x8001,inp(card_base + 0x8001) & ~4);
	outp(mask_port,old_mask);
	_dos_setvect(vec,old_irq);

	out("info %u bit, %u channels: %u of %u transfers left after half of the time, %u interrupts",bits,channels,left,count,irqs);
	check(left > count / 20 * 8 && left < count / 20 * 12,"speed of the recording");
	check(irqs == 4 || irqs == 5,"interrupts of the recording");
	if (name == NULL) { sprintf(name2,"REC%u_%u.RAW",bits,channels); name = name2; }
	if (_dos_creat(name,0,&file) == 0) { _dos_write(file,mem,REC_SIZE,&i); _dos_close(file); }
}

/* FM music, the CD, the PC speaker and the recording source with different settings of the mixer. The runner knows the steps too. */
static void record_mixer(u32 cd_start) {
	static const struct { u8 fm,ext,cd,mic,spk,out; } step[] = {
		{ 100,100,100,0,0,0 },		/* as after the start of the driver */
		{ 100,0,0,0,0,0 },
		{ 0,100,0,0,0,0 },
		{ 0,0,100,0,0,0 },
		{ 0,0,0,100,0,0 },
		{ 50,0,50,0,0,0 },
		{ 100,0,100,0,0,1 },		/* FM and CD on the output mixer */
		{ 100,0,0,0,0,2 },		/* the volume at 0 */
		{ 0,0,0,0,100,0 },
	};
	char name[16];
	unsigned i,s;

	check(cd_command(0x84,cd_start),"the CD plays");
	func(F_SETVOLUME,100,0x44,0); func(F_SETVOLUME,100,0x45,0);
	opl(1,0x20);
	opl(0x20,0x21); opl(0x40,0x3F); opl(0x60,0xF0); opl(0x80,0x00);	/* only the second operator is heard */
	opl(0x23,0x21); opl(0x43,0x00); opl(0x63,0xF0); opl(0x83,0x00);
	opl(0xC0,0x30);
	opl(0xA0,0xC5); opl(0xB0,0x20 | (3 << 2) | 1);
	outp(0x43,0xB6); outp(0x42,(u8)1988); outp(0x42,1988 >> 8);	/* 600 Hz */
	outp(0x61,inp(0x61) | 3);
	for (i=0;i < sizeof(step) / sizeof(step[0]);i++) {
		for (s=0;s <= 7;s += 7) {
			const u16 mixer = step[i].out == 1 ? OUTPUT_MIXER : INPUT_MIXER;
			func(F_SETMIXER,step[i].fm,mixer,1 + s);
			func(F_SETMIXER,step[i].ext,INPUT_MIXER,3 + s);
			func(F_SETMIXER,step[i].cd,mixer,4 + s);
			func(F_SETMIXER,step[i].mic,INPUT_MIXER,5 + s);
			func(F_SETMIXER,step[i].spk,INPUT_MIXER,7 + s);
		}
		func(F_SETVOLUME,step[i].out == 2 ? 0 : 100,0x44,0); func(F_SETVOLUME,step[i].out == 2 ? 0 : 100,0x45,0);
		delay(50);
		sprintf(name,"MIX%u.RAW",i);
		record(type == 3 ? 16 : 8,2,name);
	}
	outp(0x61,inp(0x61) & ~3);
	opl(0xB0,0);
	cd_command(0x85,0);
}

/* ---- direct mode: samples through F88h and F89h, without DMA. 8000 samples a second for each channel: 1 kHz on the left side
 * (and on both with one channel), 500 Hz on the right side. */
static const int sine[16] = { 0,6270,11585,15137,16384,15137,11585,6270,0,-6270,-11585,-15137,-16384,-15137,-11585,-6270 };
static volatile unsigned direct_n;
static unsigned direct_max;
static u8 direct_wide,direct_stereo,direct_input,direct_timer;
static u8 far *direct_mem;

static void direct_sample(void) {
	const unsigned n = direct_n++;
	int v;

	if (direct_input) {
		if (n >= direct_max) return;
		if (direct_wide) ((u16 far*)direct_mem)[n] = inpw(card_base + 0xC00);
		else direct_mem[n] = (u8)inp(card_base + 0xC00);
		return;
	}
	if (!direct_stereo) v = sine[(n * 2) & 15];
	else if (n & 1) v = sine[(n >> 1) & 15];
	else v = sine[n & 15];
	if (direct_wide) outpw(card_base + 0xC00,(u16)v);
	else outp(card_base + 0xC00,(u8)((v >> 8) + 128));
}

static void __interrupt __far on_direct(void) {
	if (direct_timer) direct_sample();
	else {
		const u8 st = (u8)inp(card_base + 0x801);

		outp(card_base + 0x801,st);
		if (st & 4) direct_sample();
		if (irq >= 8) outp(0xA0,0x20);
	}
	outp(0x20,0x20);
}

/* how: letters, W 16 bit, S stereo, I input, T the timer of the PC instead of the sample interrupt, P only poll the status,
 * V for save states, see save_state() */
static void direct(const char *how) {
	const u8 vec = (u8)(irq < 8 ? 8 + irq : 0x68 + irq);
	const u16 mask_port = irq < 8 ? 0x21 : 0xA1;
	const u8 mask_bit = (u8)(1 << (irq & 7));
	volatile u16 far *bios_ticks = (volatile u16 far*)MK_FP(0x40,0x6C);
	u8 old_mask,old_filter = state[ST_FILTER],old_cross = state[ST_CROSS];
	u16 rate,tick;
	u32 want;
	unsigned i,n,from = 0;
	int file;

	direct_wide = strchr(how,'W') != NULL; direct_stereo = strchr(how,'S') != NULL; direct_input = strchr(how,'I') != NULL;
	direct_timer = strchr(how,'T') != NULL;
	direct_max = 8192;
	direct_mem = (u8 far*)_fmalloc(direct_max * 2);
	if (direct_mem == NULL) { check(0,"memory"); return; }
	rate = direct_stereo ? 74 : 148;
	func(F_SETMIXER,100,OUTPUT_MIXER,6); func(F_SETMIXER,100,OUTPUT_MIXER,13);

	outp(card_base + 0x802,0x20);					/* no filter */
	outp(card_base + 0xC02,old_cross & 0x0F);
	if (type == 3) outp(card_base + 0x8001,direct_wide ? inp(card_base + 0x8001) | 4 : inp(card_base + 0x8001) & ~4);
	outp(card_base + 0x1003,0x36);
	outp(card_base + 0x1000,(u8)rate); outp(card_base + 0x1000,0);
	outp(card_base + 0x801,0x0F);
	direct_n = 0;
	outp(card_base + 0xC02,(old_cross & 0x0F) | 0x40 | (direct_stereo ? 0 : 0x20) | (direct_input ? 0 : 0x10));

	if (strchr(how,'P')) {
		u16 last,now;
		u32 t = 0;

		outp(card_base + 0x802,0x60);
		outp(0x43,0x34); outp(0x40,0); outp(0x40,0);
		outp(0x43,0); last = inp(0x40); last |= inp(0x40) << 8;
		while (t < 119318UL) {					/* 100 ms */
			if (inp(card_base + 0x801) & 4) { outp(card_base + 0x801,4); direct_sample(); }
			outp(0x43,0); now = inp(0x40); now |= inp(0x40) << 8;
			t += (u16)(last - now); last = now;
		}
		outp(0x43,0x36); outp(0x40,0); outp(0x40,0);
		want = 119318UL / rate;
		n = direct_n;
	}
	else if (direct_timer) {
		old_irq = _dos_getvect(8);
		_disable();
		_dos_setvect(8,on_direct);
		outp(0x43,0x36); outp(0x40,(u8)rate); outp(0x40,0);
		outp(card_base + 0x802,0x60);
		_enable();
		/* DOS time stands still: count */
		want = 1193182UL / rate * 3 / 2;
		while (direct_n < (unsigned)want) ;
		n = direct_n;
		_disable();
		_dos_setvect(8,old_irq);
		outp(0x43,0x36); outp(0x40,0); outp(0x40,0);
		_enable();
	}
	else {
		old_irq = _dos_getvect(vec);
		_dos_setvect(vec,on_direct);
		old_mask = (u8)inp(mask_port);
		outp(mask_port,old_mask & ~mask_bit);
		outp(card_base + 0x803,4);
		outp(card_base + 0x802,0x60);
		if (strchr(how,'V')) { mark("SAVE.NOW"); delay(1000); }
		for (i=0,tick=*bios_ticks;i <= 27;) if (*bios_ticks != tick) {	/* 27 whole ones */
			tick = *bios_ticks;
			if (i++ == 0) from = direct_n;
		}
		n = direct_n - from;
		outp(card_base + 0x803,0);
		outp(mask_port,old_mask);
		_dos_setvect(vec,old_irq);
		want = 27UL * 65536UL / rate;
	}
	outp(card_base + 0x802,old_filter);
	outp(card_base + 0xC02,old_cross);
	if (type == 3) outp(card_base + 0x8001,inp(card_base + 0x8001) & ~4);
	out("info %u samples, expected %lu",n,want);
	check(n >= want - want / 50 && n <= want + want / 50,"number of samples");
	if (strchr(how,'V')) { change_all(); mark("LOAD.NOW"); delay(1500); }
	if (direct_input && _dos_creat("DIRECT.RAW",0,&file) == 0) {
		_dos_write(file,direct_mem,direct_max * (direct_wide ? 2 : 1),&i);
		_dos_close(file);
	}
}

static void play(int state_test) {
	u8 far *mem = (u8 far*)_fmalloc(16384);
	const u8 vec = (u8)(irq < 8 ? 8 + irq : 0x68 + irq);
	const u16 mask_port = irq < 8 ? 0x21 : 0xA1;
	const u8 mask_bit = (u8)(1 << (irq & 7));
	u32 lin;
	u8 old_mask;
	unsigned i;

	if (mem == NULL) { check(0,"memory"); return; }
	lin = ((u32)FP_SEG(mem) << 4) + FP_OFF(mem);
	if ((lin & 0xFFFF) > 0x10000UL - 8192) { mem += 8192; lin += 8192; }
	if (lin & 1) { mem++; lin++; }
	for (i=0;i < 4096;i++) mem[i] = (i & 32) ? 0xA0 : 0x60;	/* 22050 / 64 = 345 Hz */

	old_irq = _dos_getvect(vec);
	_dos_setvect(vec,on_irq);
	old_mask = (u8)inp(mask_port);
	outp(mask_port,old_mask & ~mask_bit);

	/* 4096 bytes, again and again */
	if (dma < 4) {
		outp(0x0A,4 | dma); outp(0x0C,0); outp(0x0B,0x58 | dma);
		outp(dma * 2,(u8)lin); outp(dma * 2,(u8)(lin >> 8));
		outp(dma * 2 + 1,0xFF); outp(dma * 2 + 1,0x0F);
		outp(page_port[dma],(u8)(lin >> 16));
		outp(0x0A,dma);
	}
	else {
		outp(0xD4,dma); outp(0xD8,0); outp(0xD6,0x58 | (dma & 3));
		outp(0xC0 + (dma & 3) * 4,(u8)(lin >> 1)); outp(0xC0 + (dma & 3) * 4,(u8)(lin >> 9));
		outp(0xC2 + (dma & 3) * 4,0xFF); outp(0xC2 + (dma & 3) * 4,0x07);
		outp(page_port[dma],(u8)(lin >> 16) & 0xFE);
		outp(0xD4,dma & 3);
	}

	/* as the drivers of the games do it: what they do not know comes from the state table */
	outp(card_base + 0x802,state[ST_FILTER] &= 0x3F);
	outp(card_base + 0xC02,state[ST_CROSS] = (state[ST_CROSS] & 0x0F) | 0x30);	/* mono, output */
	outp(card_base + 0x1003,state[ST_TIMER] = 0x36);
	*(u16 far*)(state + ST_RATE) = 1193180UL / 22050;
	outp(card_base + 0x1000,state[ST_RATE]); outp(card_base + 0x1000,state[ST_RATE + 1]);
	outp(card_base + 0x1003,state[ST_TIMER] = 0x74);
	*(u16 far*)(state + ST_COUNT) = dma < 4 ? 2048 : 1024;
	outp(card_base + 0x1001,state[ST_COUNT]); outp(card_base + 0x1001,state[ST_COUNT + 1]);
	outp(card_base + 0x801,inp(card_base + 0x801));
	outp(card_base + 0x803,inp(card_base + 0x803) | 8);
	outp(card_base + 0xC02,state[ST_CROSS] |= 0xC0);
	outp(card_base + 0x802,state[ST_FILTER] |= 0xC0);
	if (state_test == 1) save_state();
	else if (state_test) levels(6);
	else delay(1000);
	i = irqs;
	outp(card_base + 0x802,state[ST_FILTER] &= 0x3F);
	outp(card_base + 0xC02,state[ST_CROSS] &= 0x3F);
	outp(card_base + 0x803,inp(card_base + 0x803) & ~8);

	outp(mask_port,old_mask);
	_dos_setvect(vec,old_irq);
	if (state_test == 2) return;
	if (state_test) {
		change_all();
		mark("LOAD.NOW");
		delay(1500);
		return;
	}
	out("info %u interrupts in a second (10 or 11 expected)",i);
	check(i >= 9 && i <= 12,"sound with the IRQ and DMA channel of the driver");
}

/* no argument: all, D: the device, F: functions and sound, B: binary commands, K: keys, L: levels, R: recording,
 * M <sector>: recording what is on the input mixer, with the audio track of the CD from there. S: save state, W: wait for a state to be loaded, both for the
 * runner. */
int main(int argc,char **argv) {
	const char part = argc > 1 ? argv[1][0] & 0xDF : 0;

	if (part == 'W') { mark("WAIT.NOW"); delay(15000); return 1; }
	if (part == 'S' || part == 'U') {	/* no open files, and the output in memory until the end */
		lf = NULL;
		if (!int2f()) return 1;
		text_used = 0; errors = 0;
		func(F_SETMIXER,25,OUTPUT_MIXER,6); func(F_SETMIXER,25,OUTPUT_MIXER,13);
		if (part == 'U') direct("SV"); else play(1);
		lf = fopen("PASTEST.LOG","w");
		fputs(text,lf);
		fprintf(lf,errors ? "FAILED\n" : "PASSED\n");
		fclose(lf);
		return errors ? 1 : 0;
	}
	lf = fopen("PASTEST.LOG","w");
	if (int2f()) {
		initial("info at the start");
		if (part == 'L') { fm_levels(); both(6,0); play(2); }
		if (part == 'R') { record(8,1,NULL); record(8,2,NULL); if (type == 3) { record(16,1,NULL); record(16,2,NULL); } }
		if (part == 'P') direct(argc > 2 ? argv[2] : "");
		if (part == 'M') record_mixer(strtoul(argv[2],NULL,10));
		if (part == 'B' || part == 0) blocks();
		if (part == 'K' || part == 0) keys();
		if (part == 'D' || part == 0) device();
		if (part == 'F' || part == 0) {
			functions();
			int2f_functions();
			play(0);
		}
		mv(2);
		hex("info state",state,0x23);
	}
	out(errors ? "%d errors\nFAILED" : "PASSED",errors);
	fclose(lf);
	return errors ? 1 : 0;
}
