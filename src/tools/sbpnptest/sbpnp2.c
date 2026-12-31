/* Two Plug & Play Sound Blasters: finds them the way an operating system does, moves each of them, onto the ports of the
 * other one and of other devices and away again, and checks who answers. An NE2000 has to be at 280h, a GUS at 260h, the
 * first card at 220h and the second one at 240h.
 */
#include <stdio.h>
#include <string.h>
#include <conio.h>

static unsigned rdp,fails;
static unsigned char id[8][9];

static void w(unsigned r,unsigned v) { outp(0x279,r); outp(0xA79,v); }
static unsigned rd(unsigned r) { outp(0x279,r); return inp(rdp); }
static void wait_(void) { unsigned i; for (i=0;i < 300;i++) inp(0x61); }
static void key(void) {
	unsigned char l = 0x6A; int i;
	outp(0x279,0); outp(0x279,0);
	for (i=0;i < 32;i++) { outp(0x279,l); l = (unsigned char)((l >> 1) | ((((l >> 1) ^ l) & 1) << 7)); }
}
static void done(void) { w(2,2); }
/* serial isolation with new card select numbers: returns the number of cards */
static unsigned isolate(void) {
	unsigned n = 0,i,b;
	rdp = 0x273;
	key(); w(2,4); /* all cards: CSN 0 */ wait_();
	w(3,0); w(0,rdp >> 2);
	while (n < 8) {
		unsigned char sum = 0x6A; int any = 0;
		if (n) w(3,0);
		outp(0x279,1); wait_();
		memset(id[n],0,9);
		for (i=0;i < 72;i++) {
			unsigned x = inp(rdp),y = inp(rdp);
			b = (x == 0x55 && y == 0xAA);
			if (b) { id[n][i >> 3] |= (unsigned char)(1u << (i & 7)); any = 1; }
			if (i < 64) sum = (unsigned char)((sum >> 1) | (((sum ^ (sum >> 1) ^ b) & 1) << 7));
		}
		if (!any || sum != id[n][8]) break;
		n++; w(6,n); /* its CSN; it does not take part any more */
	}
	done();
	return n;
}
static void act(unsigned csn,unsigned a) { key(); w(3,csn); w(7,0); w(0x30,a); done(); }
static void move(unsigned csn,unsigned p) { key(); w(3,csn); w(7,0); w(0x30,0); w(0x60,p >> 8); w(0x61,p & 0xFF); w(0x30,1); done(); }
static unsigned where(unsigned csn) { unsigned p; key(); w(3,csn); w(7,0); p = rd(0x60) << 8; p |= rd(0x61); done(); return p; }

static int cmd(unsigned b,unsigned v) { unsigned i; for (i=0;i < 5000;i++) if (!(inp(b+0xC) & 0x80)) { outp(b+0xC,v); return 1; } return 0; }
/* the test register of the DSP tells the cards apart. 0 = nobody, also with the 0 of a reset DSP */
static void mark(unsigned b,unsigned v) { cmd(b,0xE4); cmd(b,v); }
static unsigned who(unsigned b) {
	unsigned i;
	if (!cmd(b,0xE8)) return 0; /* a busy DSP reads FFh, too, but not for long */
	for (i=0;i < 5000;i++) if (inp(b+0xE) & 0x80) return inp(b+0xA);
	return 0;
}
static void ck(const char *t,unsigned is,unsigned want) {
	printf("%-58s %02X%s\n",t,is,is == want ? "" : "   <-- WRONG");
	if (is != want) { fails++; printf("%58s %02X expected\n","",want); }
}
/* NE2000: the station address on page 1 can be written and read, 284h to 286h are ports of the Sound Blaster, too */
static unsigned nic(void) {
	unsigned r; outp(0x280,0x61); outp(0x284,0x35); outp(0x286,0xCA); inp(0x61);
	r = inp(0x284) == 0x35 && inp(0x286) == 0xCA; outp(0x280,0x21); return r;
}
/* GUS: 2x6h and 2x8h are not FFh. The Sound Blaster has no port at 2x8h, but takes 2x6h */
static unsigned gus(void) { return inp(0x266) != 0xFF && inp(0x268) != 0xFF; }

int main(void) {
	unsigned n,i,k,c1 = 0,c2 = 0;
	n = isolate();
	for (i=0;i < n;i++) {
		printf("CSN %u: %02X%02X%02X%02X serial %02X%02X%02X%02X\n",i+1,id[i][0],id[i][1],id[i][2],id[i][3],id[i][7],id[i][6],id[i][5],id[i][4]);
		for (k=0;k < i;k++) if (!memcmp(id[i],id[k],9)) { printf("  the same as CSN %u   <-- WRONG\n",k+1); fails++; }
		if (id[i][0] == 0x0E && id[i][1] == 0x8C) { if (where(i+1) == 0x220) c1 = i+1; else if (where(i+1) == 0x240) c2 = i+1; }
	}
	if (!c1 || !c2) { puts("not two Sound Blasters at 220h and 240h   <-- WRONG"); return 1; }
	mark(0x220,0x11); mark(0x240,0x22);
	ck("start: 220",who(0x220),0x11);               ck("start: 240",who(0x240),0x22);
	ck("NE2000",nic(),1);                           ck("GUS",gus(),1);
	move(c1,0x260);
	/* on the GUS and away */
	ck("first to 260 (GUS): 260",who(0x260),0x11);  ck("  240",who(0x240),0x22); ck("  220",who(0x220),0);
	move(c1,0x220);                                 ck("first away: GUS",gus(),1); ck("  220",who(0x220),0x11);
	move(c2,0x260); ck("second to 260 (GUS): 260",who(0x260),0x22); ck("  220",who(0x220),0x11);
	move(c2,0x240);                                 ck("second away: GUS",gus(),1); ck("  240",who(0x240),0x22);
	/* on the NE2000 and away */
	move(c1,0x280);                                 ck("first to 280 (NE2000): 280",who(0x280),0x11);
	move(c1,0x220);                                 ck("first away: NE2000",nic(),1);
	move(c2,0x280);                                 ck("second to 280 (NE2000): 280",who(0x280),0x22);
	act(c2,0);                                      ck("second inactive: NE2000",nic(),1); ck("  280: no DSP",who(0x280) == 0x22,0);
	move(c2,0x240);                                 ck("second back: 240",who(0x240),0x22);
	/* one on the other */
	move(c1,0x240);                                 ck("first onto the second: 220",who(0x220),0);
	move(c1,0x220);                                 ck("first away: 240",who(0x240),0x22); ck("  220",who(0x220),0x11);
	move(c2,0x220);                                 ck("second onto the first: 240",who(0x240),0);
	move(c2,0x240);                                 ck("second away: 220",who(0x220),0x11); ck("  240",who(0x240),0x22);
	/* exchange: for a moment both are at 240h */
	move(c1,0x240); move(c2,0x220);                 ck("exchanged: 240",who(0x240),0x11); ck("  220",who(0x220),0x22);
	act(c1,0);                                      ck("first inactive: 240",who(0x240),0); ck("  220",who(0x220),0x22);
	act(c1,1);                                      ck("first active: 240",who(0x240),0x11);
	move(c2,0x240); move(c1,0x220);                 ck("back: 220",who(0x220),0x11); ck("  240",who(0x240),0x22);
	key(); w(3,c1); w(7,0); w(2,1); done();         ck("first reset: 220",who(0x220),0); ck("  240",who(0x240),0x22);
	move(c1,0x220);                                 ck("first back: 220",who(0x220),0x11);
	printf("%u failed\n",fails);
	return fails ? 1 : 0;
}
