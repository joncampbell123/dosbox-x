/* Moves the memory ranges of the PCI devices (not the video cards) through their base address registers and checks where
 * they answer.
 *   PCIMMOVE     tests every device, puts it back where it was
 *   PCIMMOVE M   moves every device (to C0000000h and up) and leaves it there
 *   PCIMMOVE S   shows where the devices are and whether they answer
 */
#include <stdio.h>
#include <string.h>
#include <i86.h>
#include <conio.h>

extern void outd(unsigned port,unsigned v);
#pragma aux outd = "out dx,eax" parm [edx] [eax];
extern unsigned ind(unsigned port);
#pragma aux ind = "in eax,dx" parm [edx] value [eax];

struct bar { unsigned dev,fn,reg,size,base,id,sig; } b[16];
static unsigned n,fails;
static unsigned lin[2]; /* linear addresses of 1 MB each */
static const unsigned AT[2] = { 0xC0000000u,0x90000000u };

static void sel(const struct bar *x,unsigned reg) { outd(0xCF8,0x80000000u | (x->dev << 11) | (x->fn << 8) | (reg & 0xFC)); }
static unsigned r32(const struct bar *x,unsigned reg) { sel(x,reg); return ind(0xCFC); }
static void w32(const struct bar *x,unsigned reg,unsigned v) { sel(x,reg); outd(0xCFC,v); }
static void w16(const struct bar *x,unsigned reg,unsigned v) { sel(x,reg); outpw(0xCFC+(reg & 3),v); }
static void w8(const struct bar *x,unsigned reg,unsigned v) { sel(x,reg); outp(0xCFC+(reg & 3),v); }
static void on(const struct bar *x,int e) { unsigned c = r32(x,4) & 0xFFFF; w16(x,4,e ? (c | 2) : (c & ~2)); }
static void move(const struct bar *x,unsigned to) { w32(x,x->reg,to); }

/* DPMI 0800h: the linear address of a physical one */
static unsigned map(unsigned phys,unsigned size) {
	union REGS r; memset(&r,0,sizeof(r));
	r.w.ax = 0x800; r.w.bx = phys >> 16; r.w.cx = phys; r.w.si = size >> 16; r.w.di = size;
	int386(0x31,&r,&r);
	if (r.x.cflag) { printf("DPMI cannot map %08X\n",phys); return 0; }
	return ((unsigned)r.w.bx << 16) | r.w.cx;
}
/* the first register, at an offset in one of the two mapped places */
static unsigned rd(unsigned place,unsigned off) { return *(volatile unsigned *)(lin[place] + off); }
static int answers(const struct bar *x,unsigned place,unsigned off) { return rd(place,off) == x->sig; }

static void find(void) {
	struct bar x; unsigned v,m; int multi = 0;
	memset(&x,0,sizeof(x));
	for (x.dev=0;x.dev < 32;x.dev++) for (x.fn=0;x.fn < 8;x.fn++) {
		x.id = r32(&x,0);
		if (x.fn && !multi) break; /* a device with one function can answer to all numbers */
		if ((x.id & 0xFFFF) == 0xFFFF) continue;
		if (!x.fn) multi = (int)((r32(&x,0x0C) >> 23) & 1);
		if ((r32(&x,8) >> 24) == 3 || (x.id & 0xFFFF) == 0x121A) continue; /* video cards */
		for (x.reg=0x10;x.reg < 0x28 && n < 16;x.reg += 4) {
			unsigned l; v = r32(&x,x.reg);
			if ((v & 1) || !(v & ~15u)) continue;
			on(&x,0); w32(&x,x.reg,0xFFFFFFFFu); m = r32(&x,x.reg) & ~15u; w32(&x,x.reg,v); on(&x,1);
			x.base = v & ~15u; x.size = ~m + 1;
			if (!(l = map(x.base & ~4095u,8192))) continue;
			x.sig = *(volatile unsigned *)(l + (x.base & 4095u));
			b[n++] = x;
			if (((v >> 1) & 3) == 2) x.reg += 4; /* 64-bit address */
		}
	}
}
static void ck(const struct bar *x,const char *t,int is,int want) {
	if (is == want) return;
	printf("%02X:%u %04X:%04X BAR%u: %s %s   <-- WRONG\n",x->dev,x->fn,x->id & 0xFFFF,x->id >> 16,(x->reg-0x10)/4,t,
		is ? "answers" : "is silent");
	fails++;
}
int main(int argc,char **argv) {
	char a = argc > 1 ? (char)(argv[1][0] & 0xDF) : 0;
	unsigned i,k;
	for (i=0;i < 2;i++) if (!(lin[i] = map(AT[i],0x100000))) return 1;
	find();
	if (a == 'M') for (i=0;i < n;i++) { b[i].base = AT[0] + (i << 16); move(&b[i],b[i].base); }
	for (i=0;i < n;i++) {
		unsigned l = map(b[i].base & ~4095u,8192),v = l ? *(volatile unsigned *)(l + (b[i].base & 4095u)) : ~0u;
		printf("%02X:%u %04X:%04X BAR%u: %6u bytes at %08X, %s\n",b[i].dev,b[i].fn,b[i].id & 0xFFFF,b[i].id >> 16,(b[i].reg-0x10)/4,
			b[i].size,b[i].base,v != ~0u ? "answers" : "silent");
	}
	if (a) return 0;
	for (i=0;i < n;i++) {
		const struct bar *x = &b[i]; const unsigned A = AT[0] + 0x10000,C = AT[1] + 0x20000;
		if (x->sig == ~0u) { puts("  does not answer, not tested   <-- WRONG"); fails++; continue; }
		move(x,A);                          ck(x,"32-bit write, new",answers(x,0,0x10000),1);
		move(x,C);                          ck(x,"32-bit write, new",answers(x,1,0x20000),1); ck(x,"32-bit write, old",answers(x,0,0x10000),0);
		w16(x,x->reg+2,A >> 16);            ck(x,"16-bit write, new",answers(x,0,0x10000),1); ck(x,"16-bit write, old",answers(x,1,0x20000),0);
		w8(x,x->reg+3,C >> 24); w8(x,x->reg+2,(C >> 16) & 0xFF);
		                                    ck(x,"8-bit writes, new",answers(x,1,0x20000),1); ck(x,"8-bit writes, old",answers(x,0,0x10000),0);
		on(x,0);                            ck(x,"disabled",answers(x,1,0x20000),0);
		w32(x,x->reg,0xFFFFFFFFu); move(x,A); ck(x,"disabled, new",answers(x,0,0x10000),0);
		on(x,1);                            ck(x,"enabled",answers(x,0,0x10000),1); ck(x,"enabled, old",answers(x,1,0x20000),0);
		w32(x,x->reg,0xFFFFFFFFu);          ck(x,"size read, old",answers(x,0,0x10000),0);
		move(x,x->base);
	}
	/* past another device: the address made of the new low half and the old high half is the one of the other device */
	for (i=0;i < n;i++) for (k=0;k < n;k++) {
		const struct bar *x = &b[i],*v = &b[k]; char t[80];
		if (x->dev == v->dev && x->fn == v->fn) continue;
		move(x,AT[0] + 0x10000); move(v,AT[0] + 0x20000); move(x,AT[1] + 0x20000);
		sprintf(t,"moved past %04X:%04X, which",v->id & 0xFFFF,v->id >> 16);
		ck(x,t,answers(v,0,0x20000),1); ck(x,"moved past another device, new",answers(x,1,0x20000),1);
		/* on the same address and away again */
		move(x,AT[0] + 0x20000); move(x,AT[1] + 0x20000);
		sprintf(t,"moved onto %04X:%04X and away, which",v->id & 0xFFFF,v->id >> 16);
		ck(x,t,answers(v,0,0x20000),1); ck(x,"moved onto another device and away, new",answers(x,1,0x20000),1);
		move(x,x->base); move(v,v->base);
	}
	printf("%u memory ranges, %u failed\n",n,fails);
	return fails ? 1 : 0;
}
