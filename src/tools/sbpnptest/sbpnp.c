/* Moves the ports of a Plug & Play Sound Blaster 16 the way an operating system does, and checks where it answers.
 *   SBPNP          moves everything, checks each step, puts it back
 *   SBPNP S        shows the cards and where they answer, changes nothing
 *   SBPNP M b m f  moves the DSP to b, the MPU-401 to m and the FM ports to f (hex, 0 = none), and leaves them there
 *   SBPNP R        resets the logical devices (configuration control, bit 0) and shows them
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <conio.h>
#include <dos.h>

static unsigned rdp,csn,cards,fails;
static int ldwave = -1,ldgame = -1;

static void w(unsigned r,unsigned v) { outp(0x279,r); outp(0xA79,v); }
static unsigned rd(unsigned r) { outp(0x279,r); return inp(rdp); }
static void key(void) {
	unsigned char l = 0x6A; int i;
	outp(0x279,0); outp(0x279,0);
	for (i=0;i < 32;i++) { outp(0x279,l); l = (unsigned char)((l >> 1) | ((((l >> 1) ^ l) & 1) << 7)); }
}
static void done(void) { w(2,2); }
static int resbyte(void) {
	unsigned n = 0;
	while (!(rd(5) & 1)) if (++n > 1000) return -1;
	return rd(4);
}
/* counts Creative's cards and keeps the first one; notes the logical devices from its resource data */
static void find(void) {
	static const unsigned ports[] = { 0x203,0x20B,0x213,0x21B,0x23B,0x273,0x3E3,0x3EB,0x3F3 };
	unsigned i,c,j; int id[9];
	for (i=0;i < sizeof(ports)/sizeof(ports[0]) && !cards;i++) {
		rdp = ports[i];
		key();
		for (c=1;c <= 16;c++) {
			w(3,c);
			for (j=0;j < 9;j++) if ((id[j] = resbyte()) < 0) break;
			if (j < 9 || id[0] != 0x0E || id[1] != 0x8C) continue; /* CTL */
			if (cards++) continue;
			csn = c;
			printf("CTL%02X%02X, serial %02X%02X%02X%02X\n",id[2],id[3],id[7],id[6],id[5],id[4]);
			{
				int t,len,ld = -1; unsigned char b[16];
				while ((t = resbyte()) >= 0) {
					unsigned k;
					if (t & 0x80) { len = resbyte(); len |= resbyte() << 8; } else len = t & 7;
					for (k=0;k < (unsigned)len;k++) { int v = resbyte(); if (k < 16) b[k] = (unsigned char)v; }
					if ((t & 0xF8) == 0x10) {
						ld++;
						if (b[0] == 0x0E && b[1] == 0x8C && b[2] == 0x00 && (b[3] & 0xF0) == 0x20) ldwave = ld;
						if (b[0] == 0x0E && b[1] == 0x8C && b[2] == 0x70) ldgame = ld;
					}
					if ((t & 0xF8) == 0x78) break;
				}
			}
		}
		done();
	}
}
static void open_(unsigned ld) { key(); w(3,csn); w(7,ld); }
static unsigned rio(unsigned n) { unsigned h = rd(0x60+n*2); return (h << 8) | rd(0x61+n*2); }
static void wio(unsigned n,unsigned p) { w(0x60+n*2,p >> 8); w(0x61+n*2,p & 0xFF); }
static void move(unsigned ld,unsigned n,unsigned p) { open_(ld); w(0x30,0); wio(n,p); w(0x30,1); done(); }
static void act(unsigned ld,unsigned a) { open_(ld); w(0x30,a); done(); }

static int dsp(unsigned b) {
	unsigned i;
	outp(b+6,1); for (i=0;i < 200;i++) inp(0x61); outp(b+6,0);
	for (i=0;i < 2000;i++) if ((inp(b+0xE) & 0x80) && inp(b+0xA) == 0xAA) return 1;
	return 0;
}
static int mixer(unsigned b) { outp(b+4,0x22); outp(b+5,0x55); if (inp(b+5) != 0x55) return 0; outp(b+5,0xCC); return 1; }
/* the timer 1 test for an OPL at port p */
static int opl(unsigned p) {
	unsigned a,b,i;
#define O(r,v) outp(p,r); for (i=0;i < 8;i++) inp(0x61); outp(p+1,v); for (i=0;i < 40;i++) inp(0x61)
	O(4,0x60); O(4,0x80); a = inp(p) & 0xE0; O(2,0xFF); O(4,0x21);
	for (i=0;i < 400;i++) inp(0x61);
	b = inp(p) & 0xE0; O(4,0x60); O(4,0x80);
	return a == 0 && b == 0xC0;
}
static int mpu(unsigned p) {
	unsigned i,t;
	for (t=0;t < 2;t++) {
		for (i=0;i < 2000 && (inp(p+1) & 0x40);i++) ;
		if (i == 2000) return 0;
		outp(p+1,0xFF);
		for (i=0;i < 2000;i++) if (!(inp(p+1) & 0x80)) if (inp(p) == 0xFE) return 1;
	}
	return 0;
}
/* a write starts the timers of the axes, which end after up to 1.5 ms. Without a joystick it reads FFh, as without a port. */
static int game(unsigned b) { unsigned i; outp(b+1,0); for (i=0;i < 5000;i++) if (inp(b+1) != 0xFF) return 1; return 0; }
static int emu(unsigned b) { /* register 7 of the EMU8000 at pointer E0h: the chip's identification bits */
	outpw(b+0x802,0xE0); return (inpw(b+0x802) & 0xFF) == 0xE0 || (inpw(b+0x802) != 0xFFFF);
}
static void ck(const char *t,int is,int want) {
	printf("%-46s %s%s\n",t,is ? "answers" : "silent",is == want ? "" : "   <-- WRONG");
	if (is != want) fails++;
}
static void show(void) {
	static const unsigned sb[] = {0x220,0x240,0x260,0x280},mp[] = {0x300,0x330};
	unsigned i;
	open_(0);
	printf("audio: active %u, I/O %03X %03X %03X, IRQ %u, DMA %u %u\n",rd(0x30),rio(0),rio(1),rio(2),rd(0x70),rd(0x74),rd(0x75));
	if (ldwave >= 0) { w(7,ldwave); printf("wavetable: active %u, I/O %03X %03X %03X\n",rd(0x30),rio(0),rio(1),rio(2)); }
	if (ldgame >= 0) { w(7,ldgame); printf("game port: active %u, I/O %03X\n",rd(0x30),rio(0)); }
	done();
	for (i=0;i < 4;i++) printf("%03X: DSP %d, mixer %d, FM %d\n",sb[i],dsp(sb[i]),mixer(sb[i]),opl(sb[i]+8));
	printf("388: FM %d\n",opl(0x388));
	for (i=0;i < 2;i++) printf("%03X: MPU-401 %d\n",mp[i],mpu(mp[i]));
	printf("200: game port %d\n",game(0x200));
}
int main(int argc,char **argv) {
	char m = argc > 1 ? (char)(argv[1][0] & 0xDF) : 0;
	unsigned b0,m0,f0;
	find();
	printf("Creative Plug & Play cards: %u\n",cards);
	if (!cards) return 1;
	if (m == 'S') { show(); return 0; }
	if (m == 'R') { open_(0); w(2,1); done(); show(); return 0; }
	if (m == 'M' && argc > 4) {
		open_(0); w(0x30,0); wio(0,(unsigned)strtoul(argv[2],0,16)); wio(1,(unsigned)strtoul(argv[3],0,16));
		wio(2,(unsigned)strtoul(argv[4],0,16)); w(0x30,1); done(); show(); return 0;
	}
	if (cards != 1) fails++;
	if (!game(0x200)) { puts("no joystick: the game port is not tested"); ldgame = -1; }
	open_(0); b0 = rio(0); m0 = rio(1); f0 = rio(2); done();
	printf("configured: %03X %03X %03X\n",b0,m0,f0);
	{
		static const unsigned to[] = {0x240,0x260,0x280,0x220}; unsigned i,j,at = b0; char t[64];
		for (i=0;i < 4;i++) {
			move(0,0,to[i]); at = to[i];
			open_(0); if (rio(0) != at) { puts("the I/O register does not read back   <-- WRONG"); fails++; } done();
			for (j=0;j < 4;j++) {
				sprintf(t,"DSP to %03X: DSP at %03X",at,to[j]); ck(t,dsp(to[j]),to[j] == at);
				sprintf(t,"DSP to %03X: mixer at %03X",at,to[j]); ck(t,mixer(to[j]),to[j] == at);
				sprintf(t,"DSP to %03X: FM at %03X",at,to[j]+8); ck(t,opl(to[j]+8),to[j] == at);
			}
			ck("  FM at 388",opl(0x388),1);
		}
	}
	/* half a register does nothing */
	open_(0); w(0x60,0x03); done(); ck("only the high byte written: DSP at 220",dsp(0x220),1); open_(0); wio(0,b0); done();
	move(0,1,0x300); ck("MPU-401 to 300: at 300",mpu(0x300),1); ck("MPU-401 to 300: at 330",mpu(0x330),0);
	move(0,1,0);     ck("MPU-401 to none: at 300",mpu(0x300),0); ck("MPU-401 to none: at the configured port",mpu(m0),1);
	move(0,1,0x330); ck("MPU-401 to 330: at 330",mpu(0x330),1); ck("MPU-401 to 330: at 300",mpu(0x300),0);
	move(0,2,0);     ck("no OPL3 range: FM at 388",opl(0x388),0); ck("no OPL3 range: FM at 228",opl(0x228),1);
	move(0,2,0x388); ck("OPL3 range 388: FM at 388",opl(0x388),1);
	act(0,0);        ck("audio inactive: DSP",dsp(b0),0); ck("audio inactive: FM at 388",opl(0x388),0); ck("audio inactive: MPU-401",mpu(m0),1);
	                 if (ldgame >= 0) ck("audio inactive: game port",game(0x200),1);
	act(0,1);        ck("audio active: DSP",dsp(b0),1); ck("audio active: FM at 388",opl(0x388),1); ck("audio active: MPU-401",mpu(m0),1);
	if (ldgame >= 0) {
		act(ldgame,0); ck("game port inactive: at 200",game(0x200),1); ck("game port inactive: DSP",dsp(b0),1);
		act(ldgame,1); ck("game port active",game(0x200),1);
		move(ldgame,0,0x208); ck("game port to 208: at 208",game(0x208),1); ck("game port to 208: at 200",game(0x200),0);
		move(ldgame,0,0x200);
	}
	if (ldwave >= 0) {
		unsigned e = 0x640;
		ck("EMU8000 at 620",emu(0x620),1);
		open_(ldwave); w(0x30,0); done(); ck("EMU8000 inactive",emu(0x620),0);
		open_(ldwave); wio(0,e); wio(1,e+0x400); wio(2,e+0x800); w(0x30,1); done();
		ck("EMU8000 to 640: at 640",emu(e),1); ck("EMU8000 to 640: at 620",emu(0x620),0);
		open_(ldwave); w(0x30,0); wio(0,0x620); wio(1,0xA20); wio(2,0xE20); w(0x30,1); done(); ck("EMU8000 back to 620",emu(0x620),1);
	}
	open_(0); w(0x30,0); wio(0,b0); wio(1,m0); wio(2,f0); w(0x30,1); done();
	printf("%u failed\n",fails);
	return fails ? 1 : 0;
}
