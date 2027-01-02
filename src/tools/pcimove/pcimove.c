/* Moves the I/O ports of the PCI devices through their base address registers and checks where they answer.
 *   PCIMOVE      tests every device, puts it back where it was
 *   PCIMOVE M    moves every device (to 5000h and up) and leaves it there
 *   PCIMOVE S    shows where the devices are and whether they answer
 */
#include <stdio.h>
#include <string.h>
#include <conio.h>

extern void outd(unsigned port,unsigned long v);
#pragma aux outd = ".386" "shl ecx,16" "mov cx,bx" "mov eax,ecx" "out dx,eax" parm [dx] [cx bx] modify [ax cx];
extern unsigned long ind(unsigned port);
#pragma aux ind = ".386" "in eax,dx" "mov edx,eax" "shr edx,16" parm [dx] value [dx ax];

struct bar { unsigned char dev,fn,reg; unsigned size,base; unsigned long id; } b[24];
static unsigned n,fails;

static void sel(const struct bar *x,unsigned reg) {
	outd(0xCF8,0x80000000UL | ((unsigned long)x->dev << 11) | ((unsigned)x->fn << 8) | (reg & 0xFC));
}
static unsigned long r32(const struct bar *x,unsigned reg) { sel(x,reg); return ind(0xCFC); }
static void w32(const struct bar *x,unsigned reg,unsigned long v) { sel(x,reg); outd(0xCFC,v); }
static void w16(const struct bar *x,unsigned reg,unsigned v) { sel(x,reg); outpw(0xCFC+(reg & 3),v); }
static void w8(const struct bar *x,unsigned reg,unsigned v) { sel(x,reg); outp(0xCFC+(reg & 3),v); }
static void io(const struct bar *x,int on) {
	unsigned c = (unsigned)r32(x,4);
	w16(x,4,on ? (c | 1) : (c & ~1));
}
static void move(const struct bar *x,unsigned to) { w32(x,x->reg,(unsigned long)to | 1); }
static unsigned at(const struct bar *x) { return (unsigned)r32(x,x->reg) & 0xFFFC; }
/* ports without a device read FFh */
static int answers(const struct bar *x,unsigned base) {
	unsigned i,m = x->size > 64 ? 64 : x->size;
	for (i=0;i < m;i++) if (inp(base+i) != 0xFF) return 1;
	return 0;
}
static void find(void) {
	struct bar x; unsigned d,f,r; unsigned long v,m; int multi = 0;
	for (d=0;d < 32;d++) for (f=0;f < 8;f++) {
		x.dev = (unsigned char)d; x.fn = (unsigned char)f;
		x.id = r32(&x,0);
		if (f && !multi) break; /* a device with one function can answer to all numbers */
		if ((x.id & 0xFFFF) == 0xFFFF) continue;
		if (!f) multi = (int)((r32(&x,0x0C) >> 23) & 1);
		for (r=0x10;r < 0x28 && n < 24;r += 4) {
			v = r32(&x,r);
			if (!(v & 1) || !(v & 0xFFFC)) continue;
			io(&x,0); w32(&x,r,0xFFFFFFFFUL); m = r32(&x,r); w32(&x,r,v); io(&x,1);
			x.reg = (unsigned char)r; x.base = (unsigned)v & 0xFFFC; x.size = (unsigned)(~m & 0xFFFC) + 4;
			b[n++] = x;
		}
	}
}
static void ck(const struct bar *x,const char *t,int is,int want) {
	if (is == want) return;
	printf("%02X:%u %04X:%04X BAR%u: %s %s   <-- WRONG\n",x->dev,x->fn,(unsigned)x->id,(unsigned)(x->id >> 16),(x->reg-0x10)/4,t,
		is ? "answers" : "is silent");
	fails++;
}
int main(int argc,char **argv) {
	char m = argc > 1 ? (char)(argv[1][0] & 0xDF) : 0;
	unsigned i,k,to = 0x5000;
	find();
	if (m == 'M') for (i=0;i < n;i++,to += 0x100) move(&b[i],to);
	for (i=0;i < n;i++) printf("%02X:%u %04X:%04X BAR%u: %3u ports at %04X, %s\n",b[i].dev,b[i].fn,(unsigned)b[i].id,(unsigned)(b[i].id >> 16),
		(b[i].reg-0x10)/4,b[i].size,at(&b[i]),answers(&b[i],at(&b[i])) ? "answers" : "silent");
	if (m == 'M' || m == 'S') return 0;
	for (i=0;i < n;i++) {
		const struct bar *x = &b[i]; unsigned a = x->base,t = 0x5000,u = 0x6200;
		if (!answers(x,a)) { puts("  does not answer, not tested   <-- WRONG"); fails++; continue; }
		move(x,t);                          ck(x,"32-bit write, new ports",answers(x,t),1); ck(x,"32-bit write, old ports",answers(x,a),0);
		w16(x,x->reg,u|1);                  ck(x,"16-bit write, new ports",answers(x,u),1); ck(x,"16-bit write, old ports",answers(x,t),0);
		w8(x,x->reg+1,t >> 8); w8(x,x->reg,(t & 0xFF)|1);
		                                    ck(x,"8-bit writes, new ports",answers(x,t),1); ck(x,"8-bit writes, old ports",answers(x,u),0);
		io(x,0); w32(x,x->reg,0xFFFFFFFFUL); move(x,u);
		                                    ck(x,"I/O disabled, new ports",answers(x,u),0); ck(x,"I/O disabled, old ports",answers(x,t),0);
		io(x,1);                            ck(x,"I/O enabled",answers(x,u),1);
		/* the size is often read without disabling the device: it is at the top of the I/O space for a moment */
		w32(x,x->reg,0xFFFFFFFFUL); move(x,a);
		                                    ck(x,"size read, then back",answers(x,a),1); ck(x,"size read, the ports before",answers(x,u),0);
	}
	/* a 32-bit write must not pass the address made of the new low byte and the old high byte: another device is there */
	for (i=0;i < n;i++) for (k=0;k < n;k++) {
		const struct bar *x = &b[i],*v = &b[k]; char t[80];
		if ((x->dev == v->dev && x->fn == v->fn) || x->size > 0x40 || v->size > 0x40) continue;
		move(x,0x5000); move(v,0x5040); move(x,0x6240);
		sprintf(t,"moved past the ports of %04X:%04X, which",(unsigned)v->id,(unsigned)(v->id >> 16));
		ck(x,t,answers(v,0x5040),1);
		ck(x,"moved past another device, new ports",answers(x,0x6240),1);
		move(x,x->base); move(v,v->base);
	}
	/* two devices at the same ports: the one that is left still answers there, whichever of them goes away */
	for (i=0;i < n;i++) for (k=0;k < n;k++) {
		const struct bar *x = &b[i],*v = &b[k]; char t[80];
		if (x->dev == v->dev && x->fn == v->fn) continue;
		move(v,0x5000); move(x,0x5000); move(x,0x6200);
		sprintf(t,"moved onto %04X:%04X and away, which",(unsigned)v->id,(unsigned)(v->id >> 16));
		ck(x,t,answers(v,0x5000),1);
		ck(x,"moved onto another device and away, new ports",answers(x,0x6200),1);
		move(x,0x5000); move(v,0x6200);
		sprintf(t,"on the ports of %04X:%04X, which goes away",(unsigned)v->id,(unsigned)(v->id >> 16));
		ck(x,t,answers(x,0x5000),1);
		move(x,x->base); move(v,v->base);
		ck(x,"both have gone",answers(x->size > v->size ? x : v,0x5000),0);
	}
	for (i=0;i < n;i++) ck(&b[i],"put back",answers(&b[i],b[i].base),1);
	printf("%u address registers, %u failed\n",n,fails);
	return fails ? 1 : 0;
}
