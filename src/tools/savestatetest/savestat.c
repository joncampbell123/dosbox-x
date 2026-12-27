/* Program for savestatetest.py, see README.md. Build: wcl -bt=dos -ml savestat.c
 * The time that delay() reads comes from INT 21h AH=2Ch, for which the DOS kernel of DOSBox-X runs INT 1Ah in an
 * emulation loop of its own. The input calls of DOS do the same with INT 16h, until there is a key.
 * Argument: two letters for what it does while the state is saved, and while it is loaded:
 *   d  delay()
 *   8  INT 21h AH=08h     1  AH=01h     3  AH=3Fh (stdin)     a  AH=0Ah     c  AH=0Ch, AL=08h
 *   p  as 3, and b as a, but one key has been typed already
 *   w  as the first letter: only wait for a state to be loaded */
#include <conio.h>
#include <dos.h>
#include <io.h>
#include <string.h>

static void (__interrupt __far *old_1c)(void);
static volatile unsigned ticks; /* until the keys come */
static volatile char typed[4];

static void mark(const char *name) {
	int handle;
	if (_dos_creat(name,0,&handle) == 0) _dos_close(handle);
}

static void put_key(char c) {
	unsigned __far *bda = (unsigned __far*)MK_FP(0x40,0);
	const unsigned tail = bda[0x1C/2];
	bda[tail/2] = (unsigned char)c;
	bda[0x1C/2] = tail + 2 >= 0x3E ? 0x1E : tail + 2;
}

static void __interrupt __far new_1c(void) {
	if (ticks != 0 && --ticks == 0) {
		unsigned i;
		for (i=0;typed[i] != 0;i++) put_key(typed[i]);
	}
	old_1c();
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
		if (first == 'd') delay(1000);
		else {
			keys_after(30,(first == '3' || first == 'a' || first == 'b' || first == 'p') ? "x\r" : "x");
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
	if (second == 'd') delay(10000);
	else input(second); /* the keys do not come */
	return 1;
}

int main(int argc,char **argv) {
	int ret;
	if (argc < 2 || strlen(argv[1]) != 2) return 2;
	old_1c = _dos_getvect(0x1C);
	_dos_setvect(0x1C,new_1c);
	ret = run(argv[1][0],argv[1][1]);
	_dos_setvect(0x1C,old_1c);
	return ret;
}
