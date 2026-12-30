/* Program for savestatetest.py, see README.md. Build: wcl -bt=dos -ml savestat.c
 * For the time (INT 21h AH=2Ch) the DOS kernel of DOSBox-X runs INT 1Ah (INT 1Ch on a PC-98) in an emulation loop of
 * its own. The input calls of DOS do the same with INT 16h (PC-98: its built-in one), until there is a key.
 * Argument: two letters for what it does while the state is saved, and while it is loaded, and 9 on a PC-98:
 *   d  read the time again and again
 *   8  INT 21h AH=08h     1  AH=01h     3  AH=3Fh (stdin)     a  AH=0Ah     c  AH=0Ch, AL=08h
 *   p  as 3, and b as a, but one key has been typed already
 *   e  PC-98, AH=0Ah: one character has been copied from the template, the rest will be
 *   f  PC-98, AH=0Ah: ESC has been typed, the letter of the template command will be
 *   g  PC-98, AH=0Ah: ESC T has been typed (copy up to a character), the character will be
 *   o  first letter only: write text in INT 21h AH=09h, with INT 10h hooked
 *   s  beep again and again (INT 21h AH=02h), a third or half of a second each time
 *   w  as the first letter: only wait for a state to be loaded */
/* With a third letter, i, the file ADDR.TXT has the address of an interrupt handler for a breakpoint. */
#include <conio.h>
#include <dos.h>
#include <io.h>
#include <stdio.h>
#include <string.h>

static int pc98;
static void (__interrupt __far *old_tick)(void);
static volatile unsigned ticks; /* until the keys come */
static volatile unsigned count;
static volatile char typed[4];

static void mark(const char *name) {
	int handle;
	if (_dos_creat(name,0,&handle) == 0) _dos_close(handle);
}

static void put_key(char c) {
	if (pc98) {
		unsigned __far *tail = (unsigned __far*)MK_FP(0,0x526);
		*(unsigned __far*)MK_FP(0,*tail) = (unsigned char)c;
		*tail = *tail + 2 >= 0x522 ? 0x502 : *tail + 2;
		(*(unsigned char __far*)MK_FP(0,0x528))++;
	}
	else {
	unsigned __far *bda = (unsigned __far*)MK_FP(0x40,0);
	const unsigned tail = bda[0x1C/2];
	bda[tail/2] = (unsigned char)c;
	bda[0x1C/2] = tail + 2 >= 0x3E ? 0x1E : tail + 2;
	}
}

/* INT 1Ch, 18.2 times a second. PC-98: IRQ 2, the vertical retrace, 56.4 times a second */
static void __interrupt __far tick(void) {
	count++;
	if (ticks != 0 && --ticks == 0) {
		unsigned i;
		for (i=0;typed[i] != 0;i++) put_key(typed[i]);
	}
	if (pc98) {
		outp(0x64,0); /* the next one */
		outp(0x00,0x20);
	}
	else old_tick();
}

static void (__interrupt __far *old_10)(void);

static void __interrupt __far video(void) {
	_chain_intr(old_10);
}

static void address(void (__interrupt __far *handler)(void)) {
	FILE *f = fopen("ADDR.TXT","w");
	fprintf(f,"%04X:%04X\n",FP_SEG(handler),FP_OFF(handler));
	fclose(f);
}

static unsigned rate(unsigned tenths) {
	return pc98 ? tenths * 56U / 10U : tenths * 18U / 10U;
}

static void read_time(unsigned tenths) {
	const unsigned start = count,n = rate(tenths);
	struct dostime_t t;
	while (count - start < n) _dos_gettime(&t);
}

static void beeps(unsigned tenths) {
	const unsigned start = count,n = rate(tenths);
	while (count - start < n) bdos(0x02,7,0);
}

static void keys_after(unsigned n,const char *keys) {
	_disable();
	strcpy((char*)typed,keys);
	ticks = n;
	_enable();
}

/* 1 if the call returned what was typed */
static int input(char how) {
	static unsigned char buf[8];
	union REGS r;
	struct SREGS s;
	segread(&s);
	s.ds = FP_SEG(buf);
	memset(buf,0,sizeof(buf));
	if (how == '3' || how == 'p') {
		if (how == 'p') put_key('q');
		r.x.bx = 0; r.x.cx = 6; r.x.dx = FP_OFF(buf); r.h.ah = 0x3F;
		intdosx(&r,&r,&s);
		if (how == 'p') return r.x.ax == 4 && memcmp(buf,"qx\r\n",4) == 0;
		return r.x.ax == 3 && memcmp(buf,"x\r\n",3) == 0;
	}
	if (how == 'a' || how == 'b') {
		if (how == 'b') put_key('\t');
		buf[0] = 6;
		r.x.dx = FP_OFF(buf); r.h.ah = 0x0A;
		intdosx(&r,&r,&s);
		if (how == 'b') return buf[1] == 2 && buf[2] == '\t' && buf[3] == 'x' && buf[4] == '\r';
		return buf[1] == 1 && buf[2] == 'x' && buf[3] == '\r';
	}
	if (how >= 'e' && how <= 'g') {
		static const unsigned char line[7] = { 6, 3, 'a', 'b', 'c', '\r', 0 };
		memcpy(buf,line,sizeof(line));
		put_key(0x1B);
		if (how == 'e') put_key('S');
		if (how == 'g') put_key('T');
		r.x.dx = FP_OFF(buf); r.h.ah = 0x0A;
		intdosx(&r,&r,&s);
		if (how == 'g') return buf[1] == 2 && memcmp(buf + 2,"ab\r",3) == 0;
		return buf[1] == 3 && memcmp(buf + 2,"abc\r",4) == 0;
	}
	if (how == 'k') { /* the BIOS, not from DOS */
		r.x.ax = 0;
		r.x.bx = 0x1234;
		r.x.si = 0x5678;
		int86(0x16,&r,&r);
		return r.h.al == 'x' && r.x.bx == 0x1234 && r.x.si == 0x5678;
	}
	r.x.ax = how == 'c' ? 0x0C08 : how == '1' ? 0x0100 : 0x0800;
	r.x.bx = 0x1234; r.x.si = 0x5678;
	intdos(&r,&r);
	return r.h.al == 'x' && r.x.bx == 0x1234 && r.x.si == 0x5678;
}

static int run(char first,char second) {
	unsigned attr;
	if (first == 'w') {
		mark("WAIT.NOW");
	}
	else {
		mark("SAVE.NOW");
		if (first == 'o') {
			const unsigned start = count;
			while (count - start < rate(10)) {
				union REGS r;
				static const char __far text[] = "text $";
				struct SREGS s;
				segread(&s);
				s.ds = FP_SEG(text);
				r.h.ah = 0x09;
				r.x.dx = FP_OFF(text);
				intdosx(&r,&r,&s);
			}
		}
		else if (first == 'd') read_time(10);
		else if (first == 's') beeps(10);
		else {
			keys_after(rate(16),first == 'e' ? "\x1BU\r" : first == 'f' ? "U\r" : first == 'g' ? "c\r" : (first == '3' || first == 'a' || first == 'b' || first == 'p') ? "x\r" : "x");
			if (!input(first)) {
				mark("BAD.NOW");
				return 1;
			}
		}
		if (_dos_getfileattr("LOAD.NOW",&attr) == 0) { /* this is after the state was loaded */
			mark("END.NOW");
			return 0;
		}
		mark("LOAD.NOW");
	}
	if (second == 'd') read_time(100);
	else if (second == 's') beeps(100);
	else input(second); /* the keys do not come */
	return 1;
}

int main(int argc,char **argv) {
	int ret;
	const int vec = argc > 2 ? 0x0A : 0x1C;
	if (argc < 2 || strlen(argv[1]) < 2) return 2;
	old_10 = _dos_getvect(0x10);
	if (argv[1][0] == 'o') _dos_setvect(0x10,video);
	if (argv[1][2] == 'i') address(argv[1][0] == 'o' ? video : tick);
	pc98 = argc > 2;
	old_tick = _dos_getvect(vec);
	_dos_setvect(vec,tick);
	if (pc98) {
		_disable();
		outp(0x02,inp(0x02) & ~4);
		outp(0x64,0);
		_enable();
	}
	ret = run(argv[1][0],argv[1][1]);
	if (pc98) outp(0x02,inp(0x02) | 4);
	_dos_setvect(vec,old_tick);
	_dos_setvect(0x10,old_10);
	return ret;
}
