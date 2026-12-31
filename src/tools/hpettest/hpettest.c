/* Test of the HPET (IA-PC HPET specification 1.0a) in real mode. See README.md. */
#include <conio.h>
#include <dos.h>
#include <i86.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned long u32;

#define HPET	0xFED00000UL
#define IOAPIC	0xFEC00000UL
#define LAPIC	0xFEE00000UL
#define PER_TICK 786432UL	/* counts in a tick of the BIOS clock: 12 * 65536 */

static unsigned char gdt[16] = { 0,0,0,0,0,0,0,0, 0xFF,0xFF,0,0,0,0x92,0xCF,0 };
static struct { unsigned short limit; u32 base; } gdtr;

/* FS gets a limit of 4 GB and the base 0, and keeps them in real mode */
void flat_fs(void far *p);
#pragma aux flat_fs = \
	".386p" "cli" "mov es,dx" "lgdt fword ptr es:[bx]" "mov eax,cr0" "or al,1" "mov cr0,eax" "jmp short l1" "l1:" \
	"mov dx,8" "mov fs,dx" "and al,0FEh" "mov cr0,eax" "jmp short l2" "l2:" "xor dx,dx" "mov fs,dx" "sti" \
	parm [dx bx] modify [ax dx es];
u32 rd(u32 a);
#pragma aux rd = ".386" "shl edx,16" "mov dx,ax" "mov eax,fs:[edx]" "mov edx,eax" "shr edx,16" parm [dx ax] value [dx ax];
void wr(u32 a,u32 v);
#pragma aux wr = ".386" "shl edx,16" "mov dx,ax" "shl ecx,16" "mov cx,bx" "mov fs:[edx],ecx" parm [dx ax] [cx bx] modify [dx cx];

#define H(r) rd(HPET + (r))
#define W(r,v) wr(HPET + (r),(v))

static volatile unsigned int irq0,irq8,irqa;
static volatile u32 status;
static void (__interrupt __far *old0)(),(__interrupt __far *old8)();
static int bad;

static void __interrupt __far on0(void) { irq0++; outp(0x20,0x20); }
static void __interrupt __far on8(void) { irq8++; outp(0xA0,0x20); outp(0x20,0x20); }
/* through the I/O APIC, level triggered */
static void __interrupt __far ona(void) { irqa++; status = H(0x20); W(0x20,4); wr(LAPIC + 0xB0,0); }

static void check(const char *name,int ok,u32 a,u32 b) {
	printf("%-44s %s (%lu, %lu)\n",name,ok ? "ok" : "WRONG",a,b);
	if (!ok) bad++;
}
static int near_(u32 v,u32 want,u32 diff) { return v + diff >= want && v <= want + diff; }
static void until(u32 count) { u32 s = H(0xF0); while (H(0xF0) - s < count); }
static u32 ticks(void) { return *(volatile u32 far *)MK_FP(0x40,0x6C); }

/* for hpetstate.py: 1000 interrupts per second of timer 0, and one of timer 2 now and then, for 14 s. Prints how many
 * milliseconds the interrupts are away from the counter, once per second. */
static void state_test(int apic) {
	unsigned int n; long diff; u32 next = 14318000UL,i;

	old0 = _dos_getvect(8);
	_disable(); _dos_setvect(8,on0);
	W(0x10,0); W(0xF0,0); W(0xF4,0);
	W(0x100,0x14C); W(0x108,14318UL); W(0x108,14318UL);
	irq0 = 0; W(0x10,3); _enable();
	printf("READY\n"); fflush(stdout);
	for (n=0;n < 14;n++) {
		while ((long)(H(0xF0) - next) < 0);
		_disable(); i = irq0; diff = (long)(H(0xF0) / 14318UL) - (long)i; _enable();
		printf("%ld%s\n",diff,apic && (H(0x140) >> 9 & 31) != 20 ? " PIN" : ""); fflush(stdout);
		next += 14318000UL;
	}
	_disable(); W(0x100,0x100); W(0x10,0); _dos_setvect(8,old0); _enable();
	printf("END\n");
}

int main(int argc,char **argv) {
	u32 a,b,t,want; int apic,n; unsigned char mask1,mask2;

	gdtr.limit = 15;
	gdtr.base = ((u32)FP_SEG(gdt) << 4) + FP_OFF(gdt);
	flat_fs(&gdtr);

	if (H(0) == 0xFFFFFFFFUL || H(4) == 0 || H(4) > 100000000UL) { printf("No HPET at FED00000h\n"); return 2; }
	printf("ID %08lX, %lu fs per count, timers:",H(0),H(4));
	for (n=0;n < 3;n++) printf(" %08lX:%08lX",H(0x104 + n*0x20),H(0x100 + n*0x20));
	printf("\n");
	apic = H(0x144) != 0 && (rd(IOAPIC) & 0xFFFFFF00UL) == 0;

	if (argc > 1 && argv[1][0] == 's') { W(0x140,20UL << 9); state_test(apic); return 0; }

	/* the counter: stands, can be set, runs */
	W(0x10,0); W(0xF0,0x12345678UL); W(0xF4,0x9ABUL);
	t = ticks(); while (ticks() == t);
	check("halted counter keeps its value",H(0xF0) == 0x12345678UL && H(0xF4) == 0x9ABUL,H(0xF0),H(0xF4));
	W(0xF0,0xFFFFF000UL); W(0x10,1); until(0x2000);
	check("carry into the upper half",H(0xF4) == 0x9ACUL,H(0xF0),H(0xF4));
	W(0x10,0); W(0xF0,0); W(0xF4,0); W(0x10,1);
	t = ticks(); while (ticks() == t); a = H(0xF0);
	t = ticks(); while (ticks() - t < 18); b = H(0xF0);
	check("speed, 18 ticks of the BIOS clock",near_(b - a,18*PER_TICK,18*PER_TICK/200),b - a,18*PER_TICK);
	for (n=0,a=H(0xF0);n < 20000;n++) { b = H(0xF0); if (b - a > 0x7FFFFFFFUL) break; a = b; }
	check("never goes back",n == 20000,n,20000);

	/* legacy replacement: timer 0 periodic on IRQ 0, the PIT has none */
	mask1 = (unsigned char)inp(0x21); mask2 = (unsigned char)inp(0xA1);
	old0 = _dos_getvect(8); old8 = _dos_getvect(0x70);
	_disable(); _dos_setvect(8,on0); _dos_setvect(0x70,on8);
	W(0x10,0); W(0xF0,0); W(0xF4,0);
	W(0x100,0x04C | 0x100);				/* interrupt, periodic, value set, 32 bits */
	W(0x108,14318UL); W(0x108,14318UL);		/* 1000 Hz */
	W(0x120,0x004); W(0x128,1431818UL);		/* once after 100 ms */
	outp(0x21,mask1 & 0xFA); outp(0xA1,mask2 & 0xFE);
	irq0 = irq8 = 0; W(0x10,3); _enable();
	until(7159090UL); _disable(); a = irq0; b = irq8; _enable();
	check("legacy: timer 0, 1000 Hz for 0.5 s",near_(a,500,3),a,500);
	check("legacy: timer 1, once",b == 1,b,1);
	a = H(0x108); b = H(0xF0);
	check("comparator is the next match",a - b <= 14400UL,a,b);
	_disable(); W(0x108,143182UL); irq0 = 0; _enable();		/* the new period without "value set": 100 Hz */
	until(7159090UL); _disable(); a = irq0; _enable();
	check("new period, 100 Hz for 0.5 s",near_(a,50,2),a,50);
	_disable(); W(0x100,0x100); irq0 = 0; _enable(); until(2863636UL);
	check("no interrupt: disabled, and none of the PIT",irq0 == 0,irq0,0);
	/* back to the PIT */
	_disable(); W(0x120,0); W(0x10,1); irq0 = 0; _enable(); until(7159090UL); _disable(); a = irq0; _enable();
	check("PIT has IRQ 0 again, 18.2 Hz for 0.5 s",near_(a,9,1),a,9);
	_disable(); _dos_setvect(8,old0); _dos_setvect(0x70,old8); outp(0x21,mask1); outp(0xA1,mask2); _enable();

	/* timer 2 on pin 20 of the I/O APIC, level triggered */
	if (apic) {
		void (__interrupt __far *olda)() = _dos_getvect(0x60);
		_dos_setvect(0x60,ona);
		wr(IOAPIC,0x10 + 20*2 + 1); wr(IOAPIC + 0x10,rd(LAPIC + 0x20) & 0xFF000000UL);
		wr(IOAPIC,0x10 + 20*2); wr(IOAPIC + 0x10,0x8060UL);
		W(0x140,20UL << 9 | 6); irqa = 0; status = 0;
		check("pin 20 is taken",(H(0x140) >> 9 & 31) == 20,H(0x140),20);
		want = H(0xF0) + 143182UL; W(0x148,want); until(2863636UL);
		check("timer 2 on I/O APIC pin 20, level, once",irqa == 1 && status == 4 && H(0x20) == 0,irqa,status);
		W(0x140,20UL << 9 | 4); irqa = 0; want = H(0xF0) + 143182UL; W(0x148,want);
		wr(IOAPIC,0x10 + 20*2); wr(IOAPIC + 0x10,0x0060UL); until(2863636UL);
		check("the same, edge",irqa == 1 && status == 0,irqa,status);
		W(0x140,3UL << 9);
		check("pin 3 is not taken",(H(0x140) >> 9 & 31) != 3,H(0x140),0);
		wr(IOAPIC,0x10 + 20*2); wr(IOAPIC + 0x10,0x10000UL); W(0x140,0); _dos_setvect(0x60,olda);
	}
	else printf("No I/O APIC: pins not tested\n");
	W(0x10,0);
	printf("%s\n",bad ? "FAILED" : "all ok");
	return bad != 0;
}
