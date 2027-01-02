/* Moves the video memory (base address register 0 of the PCI video card) and looks where it answers.
 *   LFBMOVE      tests it, and puts it back where it was
 *   LFBMOVE M    moves it to C0000000h, leaves it there with a pattern in it
 *   LFBMOVE L    switches the linear framebuffer on where it is, and leaves it on
 *   LFBMOVE S    shows where it is and whether the pattern is there
 */
#include <stdio.h>
#include <string.h>
#include <i86.h>
#include <conio.h>

extern void outd(unsigned port,unsigned v);
#pragma aux outd = "out dx,eax" parm [edx] [eax];
extern unsigned ind(unsigned port);
#pragma aux ind = "in eax,dx" parm [edx] value [eax];

typedef volatile unsigned char *mem;
#define SIZE 0x100000u
static unsigned dev,fails,seg;

static void at(unsigned reg) { outd(0xCF8,0x80000000u | (dev << 11) | (reg & 0xFC)); }
static unsigned r32(unsigned reg) { at(reg); return ind(0xCFC); }
static void w32(unsigned reg,unsigned v) { at(reg); outd(0xCFC,v); }
static void w16(unsigned reg,unsigned v) { at(reg); outpw(0xCFC+(reg & 3),v); }
static void w8(unsigned reg,unsigned v) { at(reg); outp(0xCFC+(reg & 3),v); }
static unsigned bar(void) { return r32(0x10) & 0xFFFFFFF0u; }

/* DPMI 0800h: the linear address of a physical one */
static mem map(unsigned phys) {
	union REGS r; memset(&r,0,sizeof(r));
	r.w.ax = 0x800; r.w.bx = phys >> 16; r.w.cx = phys; r.w.si = SIZE >> 16; r.w.di = 0;
	int386(0x31,&r,&r);
	if (r.x.cflag) { printf("DPMI cannot map %08X\n",phys); return 0; }
	return (mem)(((unsigned)r.w.bx << 16) | r.w.cx);
}
static struct { unsigned edi,esi,ebp,res,ebx,edx,ecx,eax; unsigned short flags,es,ds,fs,gs,ip,cs,sp,ss; } ri;
static unsigned bios(unsigned ax,unsigned bx,unsigned cx) {
	union REGS r; struct SREGS s; memset(&ri,0,sizeof(ri)); memset(&r,0,sizeof(r)); segread(&s);
	ri.eax = ax; ri.ebx = bx; ri.ecx = cx; ri.es = seg;
	r.w.ax = 0x300; r.w.bx = 0x10; r.x.edi = (unsigned)&ri;
	int386x(0x31,&r,&r,&s);
	return ri.eax & 0xFFFF;
}
static unsigned vesa(void) { bios(0x4F01,0,0x101); return *(unsigned *)((seg << 4) + 0x28); }

static unsigned pat(unsigned i,unsigned k) { return i * 0x01010101u + k * 0x9E3779B9u; }
static void fill(mem m,unsigned k) { unsigned i; for (i=0;i < SIZE;i += 0x1004) *(volatile unsigned *)(m+i) = pat(i,k); }
static int has(mem m,unsigned k) {
	unsigned i,n=0; for (i=0;i < SIZE;i += 0x1004) if (*(volatile unsigned *)(m+i) == pat(i,k)) n++;
	return n > SIZE/0x1004 - 1 ? 1 : n ? -1 : 0;
}
static void ck(const char *t,int is,int want) {
	if (is == want) return;
	printf("%s: %d, not %d   <-- WRONG\n",t,is,want); fails++;
}

int main(int argc,char **argv) {
	char a = argc > 1 ? argv[1][0] & 0xDF : 0;
	unsigned home,v,m; const unsigned B = 0xC0000000u,C = 0x90000000u; mem h,b,c; union REGS r;
	for (dev=0;dev < 32;dev++) if ((r32(0) & 0xFFFF) != 0xFFFF && (r32(8) >> 16) == 0x300) break;
	if (dev == 32) { puts("no PCI video card"); return 1; }
	memset(&r,0,sizeof(r)); r.w.ax = 0x100; r.w.bx = 32; int386(0x31,&r,&r); seg = r.w.ax;
	home = bar();
	if (a == 'S') {
		h = map(home);
		v = has(h,7); m = vesa();
		printf("%04X:%04X at %08X, pattern %d, VESA BIOS %08X\n",r32(0) & 0xFFFF,r32(0) >> 16,home,v,m);
		return 0;
	}
	h = map(home); b = map(B); c = map(C);
	if (!h || !b || !c) return 1;
	bios(0x4F02,0x4101,0);
	if (a == 'L') return 0;
	if (a == 'M') { w32(0x10,B); fill(b,7); return 0; }
	ck("VESA BIOS, start",vesa() == home,1);
	fill(h,1);                       ck("start",has(h,1),1); ck("start, B",has(b,1),0);
	w32(0x10,B);                     ck("32-bit write",has(b,1),1); ck("32-bit write, old",has(h,1),0);
	                                 ck("VESA BIOS",vesa() == B,1);
	fill(b,2);
	w16(0x12,C >> 16);               ck("16-bit write",has(c,2),1); ck("16-bit write, old",has(b,2),0);
	fill(c,3);
	w8(0x13,B >> 24); w8(0x12,0);    ck("8-bit writes",has(b,3),1); ck("8-bit writes, old",has(c,3),0);
	v = r32(4); w16(4,v & ~2);       ck("memory disabled",has(b,3),0);
	w32(0x10,C);                     ck("memory disabled, new",has(c,3),0);
	w16(4,v | 2);                    ck("memory enabled",has(c,3),1); ck("memory enabled, old",has(b,3),0);
	w32(0x10,0xFFFFFFFFu); m = r32(0x10) & ~15u;
	                                 ck("size read, old",has(c,3),0);
	w32(0x10,C);                     ck("size read, back",has(c,3),1);
	w32(0x10,0);                     ck("at 0, old",has(c,3),0);
	w32(0x10,B);                     ck("from 0",has(b,3),1);
	bios(0x4F02,0xC101,0);           ck("mode set, contents kept",has(b,3),1); ck("mode set, first place",has(h,3),0);
	bios(3,0,0); bios(0x4F02,0x4101,0); fill(b,4); ck("mode set",has(b,4),1);
	w32(0x10,home);                  ck("put back",has(h,4),1); ck("put back, old",has(b,4),0);
	                                 ck("VESA BIOS, put back",vesa() == home,1);
	bios(3,0,0);
	printf("%04X:%04X at %08X, %u KB, %u failed\n",r32(0) & 0xFFFF,r32(0) >> 16,home,(~m+1) >> 10,fails);
	return fails ? 1 : 0;
}
