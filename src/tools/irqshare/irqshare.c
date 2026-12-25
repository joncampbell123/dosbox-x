/* IRQSHARE: two PCI devices on one IRQ, for DOSBox-X's [ac97] type=ich and [hdaudio] type=ich6 (both have IRQ 11).
 *
 * The AC'97 controller interrupts at the end of a buffer, the HD Audio controller with the response to a command.
 *
 *   - the BIOS has made the IRQ level triggered (ELCR)
 *   - polled, in the request register of the PIC: with both devices requesting, it stays set when one of them stops, in
 *     both orders, and goes away with the other
 *   - with a handler that serves only one device each time: the second one gets an interrupt of its own
 *
 * It writes WAIT1.TXT and waits 1.5 s with both devices requesting, and WAIT2.TXT and waits 2 s at the end with none
 * requesting: irqshare.py saves a state in the first pause and loads it in the second. IRQSHARE.LOG is written at the
 * end (PASSED or FAILED on the last line).
 *
 * Build (Open Watcom): wcl386 -bt=dos -l=causeway irqshare.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <conio.h>
#include <dos.h>
#include <i86.h>

typedef unsigned long u32;
typedef unsigned short u16;
typedef unsigned char u8;

static char text[8192];
static int ok = 1;
static volatile u8 *mm;
static unsigned nabm;
static int irq;
static u32 *corb, *rirb, *bd;
static volatile unsigned count, ac97_first, hda_first;

static void say(const char *f,...) {
	va_list a;
	va_start(a,f); vsprintf(text + strlen(text),f,a); va_end(a);
}

static void check(const char *what,u32 got,u32 want) {
	say("%-52s %lxh%s\n",what,got,got == want ? "" : "  WRONG");
	if (got != want) ok = 0;
}

static u32 cfg(unsigned devfn,unsigned reg) {
	outpd(0xCF8,0x80000000UL | ((u32)devfn << 8) | reg);
	return inpd(0xCFC);
}

static int find(u32 id) {
	int d;
	for (d = 0; d < 256; d += 8) if (cfg(d,0) == id) return d;
	return -1;
}

static void wait_ticks(unsigned n) {
	u32 t = *((volatile u32 *)0x46C);
	while (*((volatile u32 *)0x46C) - t < n);
}

static void *dos_alloc(unsigned bytes) {
	union REGS r;
	memset(&r,0,sizeof(r));
	r.w.ax = 0x100; r.w.bx = (u16)((bytes + 127u + 15u) >> 4);
	int386(0x31,&r,&r);
	if (r.w.cflag) return NULL;
	return (void *)((((u32)r.w.ax << 4) + 127u) & ~127UL);
}

static void marker(const char *name) {
	FILE *f = fopen(name,"w");
	if (f) fclose(f);
}

static unsigned requested(void) {
	unsigned p = irq >= 8 ? 0xA0 : 0x20;
	outp(p,0x0A);
	return (inp(p) >> (irq & 7)) & 1;
}

static void ac97_request(void) {	/* a buffer of 64 samples, less than 1 ms */
	outp(nabm + 0x1B,0); outp(nabm + 0x1B,2);
	outpd(nabm + 0x10,(u32)bd);
	outp(nabm + 0x15,0);
	outp(nabm + 0x1B,0x11);
	wait_ticks(2);
}
static void ac97_stop(void) { outpw(nabm + 0x16,0x1C); }
static int ac97_wants(void) { return (inpd(nabm + 0x30) & 0x40) != 0; }

static void hda_request(void) {		/* read the vendor ID of the codec */
	unsigned wp = (mm[0x48] + 1u) & 0xFF;
	corb[wp] = 0x000F0000UL;
	*(volatile u16 *)(mm + 0x48) = (u16)wp;
}
static void hda_stop(void) { mm[0x5D] = 5; }
static int hda_wants(void) { return (mm[0x27] & 0x40) != 0; }

static void eoi(void) {
	if (irq >= 8) outp(0xA0,0x20);
	outp(0x20,0x20);
}

/* serves one device only */
static void __interrupt __far handler(void) {
	count++;
	if (count > 50) outp(irq >= 8 ? 0xA1 : 0x21,0xFF);	/* do not hang */
	if (ac97_first ? ac97_wants() : !hda_wants()) ac97_stop();
	else hda_stop();
	eoi();
}

int main(void) {
	int a = find(0x24158086UL), h = find(0x26688086UL);
	unsigned m1, m2, vec, i;
	void (__interrupt __far *old)(void);
	union REGS r;
	u32 bar;
	FILE *lg;

	if (a < 0 || h < 0) { say("the devices are not there\n"); ok = 0; goto done; }
	nabm = cfg(a,0x14) & 0xFFC0; bar = cfg(h,0x10) & ~0xFUL;
	irq = cfg(a,0x3C) & 0xFF;
	check("IRQ of the HD Audio controller",cfg(h,0x3C) & 0xFF,irq);
	memset(&r,0,sizeof(r));
	r.w.ax = 0x800; r.w.bx = (u16)(bar >> 16); r.w.cx = (u16)bar; r.w.di = 0x4000;
	int386(0x31,&r,&r);
	mm = (volatile u8 *)(((u32)r.w.bx << 16) | r.w.cx);
	corb = (u32 *)dos_alloc(1024); rirb = (u32 *)dos_alloc(2048); bd = (u32 *)dos_alloc(1024);
	if (r.w.cflag || !corb || !rirb || !bd) { say("no memory\n"); ok = 0; goto done; }
	check("level triggered",(inp(0x4D0 + (irq >> 3)) >> (irq & 7)) & 1,1);

	m1 = inp(0x21); m2 = inp(0xA1);
	if (irq >= 8) outp(0xA1,m2 | (1u << (irq - 8))); else outp(0x21,m1 | (1u << irq));

	memset(bd,0,1024);
	bd[0] = (u32)(bd + 16); bd[1] = 0x80000000UL | 64;
	outpd(nabm + 0x2C,2);
	*(volatile u32 *)(mm + 8) = 0; *(volatile u32 *)(mm + 8) = 1;
	*(volatile u32 *)(mm + 0x40) = (u32)corb; *(volatile u32 *)(mm + 0x50) = (u32)rirb;
	*(volatile u16 *)(mm + 0x5A) = 1; mm[0x5C] = 3; mm[0x4C] = 2;
	*(volatile u32 *)(mm + 0x20) = 0xC0000000UL;

	check("no request",requested(),0);
	ac97_request(); check("AC'97 requests",requested(),1);
	hda_request();  check("  and HD Audio",requested(),1);
	marker("WAIT1.TXT"); wait_ticks(27);
	ac97_stop();    check("  AC'97 stops, HD Audio still requests",requested(),1);
	hda_stop();     check("  HD Audio stops",requested(),0);
	hda_request();  check("HD Audio requests",requested(),1);
	ac97_request(); check("  and AC'97",requested(),1);
	hda_stop();     check("  HD Audio stops, AC'97 still requests",requested(),1);
	ac97_stop();    check("  AC'97 stops",requested(),0);

	vec = irq < 8 ? 0x08 + irq : 0x70 + irq - 8;
	old = _dos_getvect(vec);
	_dos_setvect(vec,handler);
	for (i = 0; i < 2; i++) {
		ac97_first = i; count = 0;
		ac97_request(); hda_request();
		if (irq >= 8) { outp(0x21,m1 & ~0x04u); outp(0xA1,m2 & ~(1u << (irq - 8))); } else outp(0x21,m1 & ~(1u << irq));
		wait_ticks(2);
		check(i ? "interrupts, AC'97 served first" : "interrupts, HD Audio served first",count,2);
		check("  still requesting",ac97_wants() + hda_wants(),0);
		if (irq >= 8) outp(0xA1,m2 | (1u << (irq - 8))); else outp(0x21,m1 | (1u << irq));
	}
	_dos_setvect(vec,old);
	outp(0x21,m1); outp(0xA1,m2);
	marker("WAIT2.TXT"); wait_ticks(36);
	outp(nabm + 0x1B,0); outp(nabm + 0x1B,2);
	*(volatile u32 *)(mm + 8) = 0;
done:
	say("%s\n",ok ? "PASSED" : "FAILED");
	lg = fopen("IRQSHARE.LOG","w");
	if (lg == NULL) return 2;
	fputs(text,lg);
	fclose(lg);
	return ok ? 0 : 1;
}
