/* What src/cpu/core_v20.cpp needs from DOSBox-X, for the test programs in this directory: registers, 1 MB
 * of memory, and I/O and interrupts reduced to what the tests see. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

typedef uintptr_t Bitu;
typedef uint32_t PhysPt;
#define C_DEBUG 0
#define C_FPU 0

enum SegNames { es=0,cs,ss,ds };
static struct { uint16_t r[8]; uint16_t seg[4]; uint32_t eip,flags; } R;	/* AX CX DX BX SP BP SI DI (little endian host) */
#define reg_ax R.r[0]
#define reg_cx R.r[1]
#define reg_dx R.r[2]
#define reg_bx R.r[3]
#define reg_sp R.r[4]
#define reg_bp R.r[5]
#define reg_si R.r[6]
#define reg_di R.r[7]
#define reg_8(i) (((uint8_t*)&R.r[(i) & 3])[((i) >> 2) & 1])
#define reg_16(i) R.r[i]
#define reg_al reg_8(0)
#define reg_cl reg_8(1)
#define reg_dl reg_8(2)
#define reg_bl reg_8(3)
#define reg_ah reg_8(4)
#define reg_ch reg_8(5)
#define reg_dh reg_8(6)
#define reg_bh reg_8(7)
#define reg_eip R.eip
#define reg_flags R.flags
#define SegPhys(s) ((PhysPt)R.seg[s] << 4u)
#define SegValue(s) R.seg[s]
#define SegSet16(s,v) (R.seg[s] = (v))

static uint8_t mem[0x100000];
static uint32_t written[65536*4]; static unsigned int nwritten;
static uint8_t V20_READB(PhysPt a) { return mem[a & 0xfffff]; }
static void V20_WRITEB(PhysPt a,uint8_t v) {
	if (nwritten < sizeof(written)/sizeof(written[0])) written[nwritten++] = a & 0xfffff;
	mem[a & 0xfffff] = v;
}
static uint16_t V20_READW(PhysPt a) { return (uint16_t)(V20_READB(a) | (V20_READB(a+1) << 8)); }
static void V20_WRITEW(PhysPt a,uint16_t v) { V20_WRITEB(a,(uint8_t)v); V20_WRITEB(a+1,(uint8_t)(v >> 8)); }

static Bitu IO_ReadB(Bitu) { return 0xff; }
static Bitu IO_ReadW(Bitu) { return 0xffff; }
static void IO_WriteB(Bitu,Bitu);	/* in the test program */
static void IO_WriteW(Bitu,Bitu) {}

extern bool CPU_V20_MDWriteEnable;
static struct { bool trap_skip; int direction; } cpu;
static long CPU_Cycles = 0x7fffffff,CPU_CycleLeft;
static const bool PIC_IRQCheck = false;
static bool halted,took_interrupt;
static bool CPU_STI_SliceEnd(bool) { return false; }
static void CPU_HLT(uint32_t ip) { R.eip = ip; halted = true; }
#define CPU_INT_SOFTWARE 1
#define CPU_INT_NOIOPLCHECK 2
/* as in cpu.cpp */
static void CPU_SetFlags(Bitu word,Bitu mask) {
	word |= 0x7000;
	if (!CPU_V20_MDWriteEnable) word |= 0x8000;
	R.flags = (uint32_t)((R.flags & ~mask & 0xffff) | (word & mask) | 2);
	R.flags &= ~0x28u;
}
static void push(uint16_t v) { reg_sp -= 2; V20_WRITEB(SegPhys(ss)+reg_sp,(uint8_t)v); V20_WRITEB(SegPhys(ss)+(uint16_t)(reg_sp+1),(uint8_t)(v >> 8)); }
static void CPU_Interrupt(Bitu num,Bitu,uint32_t oldip) {
	took_interrupt = true;
	push((uint16_t)R.flags); push(R.seg[cs]); push((uint16_t)oldip);
	R.flags = (R.flags & ~0x300u) | 0x8000u;
	R.eip = V20_READW((PhysPt)num*4); R.seg[cs] = V20_READW((PhysPt)num*4+2);
}
