/* SLPROBE: SB Live! (EMU10K1) hardware probe for the DOSBox-X emulation.
 *
 * 32-bit DOS/4GW program (Open Watcom: wcl386 -bt=dos -l=dos4g). Run it in plain DOS with no
 * EMM386, no SBEINIT and no Windows: it needs physical = linear addresses below 1 MB and owns the
 * card while it runs. It writes SLPROBE.LOG in the current directory.
 *
 * Part 1, the sample cache: one voice plays a ramp whose values encode their own sound memory
 * address; a one instruction DSP program copies FX bus 0 to output 30h, which the FX capture
 * records (FXWC bit 16). The captured samples show which address played first, where the loop
 * wrapped and where the voice stopped; meanwhile the program polls CCCA, CCR, CPF, CLIPL, HLIPL,
 * IPR, FXIDX and the 48 kHz wall clock (WC).
 *
 * Part 2, the legacy capture and SERR#: with the NMI masked at port 70h, accesses to the SB ports
 * are captured (INTE virtual SB at 220h); the program reads HCFG's latch, port 61h bit 7 (SERR#
 * status) and the card's PCI status bit 14 (signalled system error) after each step. It runs last.
 *
 * Part 3, the DSP: test vectors for every opcode (the arithmetic, saturation, the accumulator, the
 * condition codes, LOG/EXP, INTERP, SKIP's test word and count) and the constant registers.
 *
 * Part 4, the voice: send amount and volume laws, the filter (DC gain and step responses), the
 * interpolation (a step at pitches below 1:1), the volume envelope and LFO 1 (tremolo), all as
 * FX bus values read from GPRs.
 *
 * Part 5, the interval timer (TIMER) and the wall clock against the BIOS tick.
 *
 * Part 6 (version 6, the default without switches): the tank memory (/tank: size, delays, ALIGN,
 * CLEAR, the 16 bit sample format, external memory), the noise registers (/noise), LIMIT's flags,
 * the envelope engine (/env: the attack and release curves, the registers while it runs; /env2:
 * the attack and decay rates off ENVVOL, a release in the attack, the pitch slew) and the capture
 * paths (/cap: the ADC rates, the half/full interrupts, the microphone and FX buffers).
 *
 * The card's DSP program, HCFG, INTE, the PCI command register and the AC'97 volumes it changes
 * are put back at the end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>
#include <conio.h>
#include <dos.h>
#include <i86.h>

typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

static FILE *logf;

static void lg(const char *fmt,...) {
	va_list ap;
	va_start(ap,fmt); vprintf(fmt,ap); va_end(ap);
	if (logf) { va_start(ap,fmt); vfprintf(logf,fmt,ap); va_end(ap); fflush(logf); }
}

/* ---- PCI configuration mechanism 1 ---- */
static u32 pci_addr(int bus,int dev,int fn,int reg) {
	return 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) | ((u32)fn << 8) | ((u32)reg & 0xFCu);
}
static u32 pci_rd(int b,int d,int f,int reg) { outpd(0xCF8,pci_addr(b,d,f,reg)); return inpd(0xCFC); }
static void pci_wr(int b,int d,int f,int reg,u32 v) { outpd(0xCF8,pci_addr(b,d,f,reg)); outpd(0xCFC,v); }
static int pb,pd,pf;	/* the card */

/* ---- the card ---- */
static unsigned io;
enum {
	CPF = 0x00, PTRX = 0x01, CVCF = 0x02, VTFT = 0x03, Z2 = 0x04, Z1 = 0x05, PSST = 0x06, DSL = 0x07,
	CCCA = 0x08, CCR = 0x09, CLP = 0x0A, FXRT = 0x0B, MAPA = 0x0C, MAPB = 0x0D, ENVVOL = 0x10,
	ATKHLDV = 0x11, DCYSUSV = 0x12, LFOVAL1 = 0x13, ENVVAL = 0x14, ATKHLDM = 0x15, DCYSUSM = 0x16,
	LFOVAL2 = 0x17, IP = 0x18, IFATN = 0x19, PEFE = 0x1A, FMMOD = 0x1B, TREMFRQ = 0x1C, FM2FRQ2 = 0x1D,
	CD0 = 0x20,
	PTB = 0x40, TCB = 0x41, ADCCR = 0x42, FXWC = 0x43, TCBS = 0x44, MICBA = 0x45, ADCBA = 0x46,
	FXBA = 0x47, MICBS = 0x49, ADCBS = 0x4A, FXBS = 0x4B, DBG = 0x52, CLIEL = 0x58, CLIEH = 0x59,
	CLIPL = 0x5A, CLIPH = 0x5B, SOLEL = 0x5C, SOLEH = 0x5D, FXIDX = 0x65, HLIEL = 0x66, HLIEH = 0x67,
	HLIPL = 0x68, HLIPH = 0x69, MICROCODE = 0x400
};
enum { R_PTR = 0x00, R_DATA = 0x04, R_IPR = 0x08, R_INTE = 0x0C, R_WC = 0x10, R_HCFG = 0x14,
	R_AC97DATA = 0x1C, R_AC97ADDR = 0x1E };

static u32 rd(unsigned reg,unsigned ch) { outpd(io + R_PTR,(reg << 16) | ch); return inpd(io + R_DATA); }
static void wr(unsigned reg,unsigned ch,u32 v) { outpd(io + R_PTR,(reg << 16) | ch); outpd(io + R_DATA,v); }
static u32 wc(void) { return (inpd(io + R_WC) >> 6) & 0xFFFFFu; }	/* 48 kHz sample counter, 20 bits */
static u16 ac97_rd(unsigned r) { outp(io + R_AC97ADDR,r); return inpw(io + R_AC97DATA); }
static void ac97_wr(unsigned r,u16 v) { outp(io + R_AC97ADDR,r); outpw(io + R_AC97DATA,v); }

/* ---- DOS memory (physical = linear below 1 MB without EMM386) ---- */
static u32 dos_alloc(u32 bytes) {
	union REGS r;
	memset(&r,0,sizeof(r));
	r.w.ax = 0x0100;
	r.w.bx = (u16)((bytes + 15u) >> 4);
	int386(0x31,&r,&r);
	if (r.w.cflag) return 0;
	return (u32)r.w.ax << 4;
}

static u32 mem_ptb,mem_silent,mem_snd,mem_cap;	/* physical = linear addresses */
#define SND_BYTES	16384u	/* 4 pages of sound memory */
#define CAP_BYTES	32768u	/* FXBS 1Bh */
#define CAP_BSCODE	0x1Bu

/* ---- voice setup (as Linux's snd_emu10k1_voice_init and pcm_init_voice) ---- */
static void voice_reset(unsigned ch) {
	wr(DCYSUSV,ch,0); wr(VTFT,ch,0xFFFF); wr(CVCF,ch,0xFFFF); wr(PTRX,ch,0); wr(CPF,ch,0);
	wr(CCR,ch,0); wr(PSST,ch,0); wr(DSL,ch,0x10); wr(CCCA,ch,0); wr(Z1,ch,0); wr(Z2,ch,0);
	wr(FXRT,ch,0x32100000u); wr(DCYSUSM,ch,0); wr(ATKHLDV,ch,0); wr(ATKHLDM,ch,0); wr(IP,ch,0);
	wr(IFATN,ch,0xFFFF); wr(PEFE,ch,0); wr(FMMOD,ch,0); wr(TREMFRQ,ch,24); wr(FM2FRQ2,ch,24);
	wr(LFOVAL2,ch,0); wr(LFOVAL1,ch,0); wr(ENVVOL,ch,0); wr(ENVVAL,ch,0);
}

/* ---- the DSP program: output 30h = FX bus 0, the rest NOPs ---- */
static u32 saved_code[1024],saved_gpr[256];
static void dsp_instr(unsigned i,unsigned op,unsigned r,unsigned a,unsigned x,unsigned y) {
	wr(MICROCODE + i * 2u,0,(x << 10) | y);
	wr(MICROCODE + i * 2u + 1u,0,(op << 20) | (r << 10) | a);
}
static void dsp_load(void) {
	unsigned i;
	wr(DBG,0,0x8000);	/* single step: stopped */
	dsp_instr(0,6,0x30,0x00,0x40,0x40);	/* ACC3 out30 = bus0 + 0 + 0 */
	for (i=1;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);	/* ACC3 C_0 = 0 + 0 + 0 */
	wr(DBG,0,0);
}

/* ---- polled records ---- */
typedef struct { u32 wc,ccca,ccr,cpf,clipl,hlipl,fxidx,ipr,cvcf; } rec_t;
#define MAXREC 40000
static rec_t *recs;
static int nrec;

static void poll_one(void) {
	rec_t *r;
	if (nrec >= MAXREC) return;
	r = &recs[nrec++];
	r->wc = wc();
	r->ccca = rd(CCCA,0);
	r->ccr = rd(CCR,0);
	r->cpf = rd(CPF,0);
	r->clipl = rd(CLIPL,0);
	r->hlipl = rd(HLIPL,0);
	r->fxidx = rd(FXIDX,0) & 0xFFFFu;
	r->ipr = inpd(io + R_IPR);
	r->cvcf = rd(CVCF,0);
}
static void poll_for(u32 ticks) {
	const u32 t0 = wc();
	while (((wc() - t0) & 0xFFFFFu) < ticks && nrec < MAXREC) poll_one();
}
/* wait for samples of the wall clock; 0 if it does not run */
static int wc_wait(u32 ticks) {
	const u32 t0 = wc();
	u32 spin = 0;
	while (((wc() - t0) & 0xFFFFFu) < ticks) if (++spin > 20000000u) return 0;
	return 1;
}

/* ---- the variants ---- */
typedef struct {
	const char *name;
	int w16;		/* 16 bit samples, else 8 bit */
	u32 ccca_add;		/* CCCA = start + this */
	int ccr_mode;		/* 0: CCR stays 0, 1: Linux (CD0-CD2 = silence, CCR = 61 << 25), 2: CCR = ccr */
	u32 ccr;
	int sole;		/* stop on loop end */
	int clie;		/* loop interrupt enable (the PIC line masked) */
	u32 pitch;		/* 4000h = 48 kHz */
	u32 run;		/* samples of 48 kHz to run */
	int ramp;		/* CVCF current volume 0, VTFT target FFFFh: the volume ramp */
	int stereo;		/* voices 0 and 1 a stereo pair (CPF_STEREO), right = -left */
	int hlie_only;		/* HLIEL bit 0 on, CLIEL off */
} variant_t;

#define START	64u
#define LOOPLEN	2048u
#define END	(START + LOOPLEN)

static const variant_t variants[] = {
	{ "A: 16 bit, CCCA = start, CCR left 0",				1, 0,    0, 0,           0, 0, 0x4000, 7200 },
	{ "B: 16 bit, Linux: CCCA = start + 61, CD0-2 = 0, CCR = 61 << 25",	1, 61,   1, 0,           0, 0, 0x4000, 7200 },
	{ "C: 16 bit, CCCA = start + 61, CCR left 0",				1, 61,   0, 0,           0, 0, 0x4000, 7200 },
	{ "D: 8 bit, SBECORE: CCCA = start + 3Ch, CCR = 781C0000h",		0, 0x3C, 2, 0x781C0000u, 0, 0, 0x4000, 7200 },
	{ "E: 8 bit, CCCA = start, CCR left 0",				0, 0,    0, 0,           0, 0, 0x4000, 7200 },
	{ "F: 16 bit, Linux setup, stop on loop end (SOLEL bit 0)",		1, 61,   1, 0,           1, 0, 0x4000, 4800 },
	{ "G: 8 bit, SBECORE setup, stop on loop end (SOLEL bit 0)",		0, 0x3C, 2, 0x781C0000u, 1, 0, 0x4000, 4800 },
	{ "H: 16 bit, Linux setup, CLIEL/HLIEL bit 0 on (IRQ masked at the PIC)",1, 61,  1, 0,           0, 1, 0x4000, 7200 },
	{ "I: 16 bit, Linux setup, pitch 2000h (24 kHz)",			1, 61,   1, 0,           0, 0, 0x2000, 12000 },
	{ "J: 16 bit, Linux setup, CVCF volume 0 and VTFT volume FFFFh (the ramp)",1, 61,  1, 0,           0, 0, 0x4000, 4800, 1 },
	{ "K: 16 bit stereo pair, Linux setup on both voices",			1, 61,   1, 0,           0, 0, 0x4000, 4800, 0, 1 },
	{ "L: 8 bit stereo pair, SBECORE setup on both voices",			0, 0x3C, 2, 0x781C0000u, 0, 0, 0x4000, 4800, 0, 1 },
	{ "M: 16 bit stereo pair, Linux setup, stop on loop end",		1, 61,   1, 0,           1, 0, 0x4000, 4800, 0, 1 },
	{ "N: 16 bit, Linux setup, HLIEL bit 0 only (IRQ masked at the PIC)",	1, 61,   1, 0,           0, 1, 0x4000, 4800, 0, 0, 1 },
};

/* the ramp: 16 bit sample at address a = 7 * (a + 1); 8 bit = 128 + 10 + (a % 100) */
static void fill_sound_stereo(int w16) {
	unsigned a;
	if (w16) {
		short *s = (short *)mem_snd;
		for (a=0;a < SND_BYTES / 4u;a++) { const short v = (a < 4096u) ? (short)(7u * (a + 1u)) : 0; s[a*2] = v; s[a*2+1] = (short)-v; }
	}
	else {
		u8 *b = (u8 *)mem_snd;
		for (a=0;a < SND_BYTES / 2u;a++) { b[a*2] = (u8)(128u + 10u + (a % 100u)); b[a*2+1] = (u8)(128u - 10u - (a % 100u)); }
	}
}
static void fill_sound(int w16) {
	unsigned a;
	if (w16) {
		short *s = (short *)mem_snd;
		for (a=0;a < SND_BYTES / 2u;a++) s[a] = (a < 4096u) ? (short)(7u * (a + 1u)) : 0;
	}
	else {
		u8 *b = (u8 *)mem_snd;
		for (a=0;a < SND_BYTES;a++) b[a] = (u8)(128u + 10u + (a % 100u));
	}
}

static int irq_line;
static double k16;	/* the scale the last 1:1 16 bit variant measured */

/* decode a captured value: k = the scale (captured units per 16 bit sample unit) */
static double decode16(int c,double k) { return ((double)c + 0.5) / (7.0 * k) - 1.0; }
static long rnd(double d) { return (long)(d < 0 ? d - 0.5 : d + 0.5); }

static void show_rec(const rec_t *r,u32 wc0,const char *tag) {
	lg("  %6ld %-5s CCCA %08X (addr %5u) CCR %08X (CIS %2u RA %2u%s%s) CPF %08X%s CLIPL %X HLIPL %X FXIDX %5u IPR %08X CVCF %08X\n",
		(long)(int)((r->wc - wc0) << 12) >> 12,tag,r->ccca,r->ccca & 0xFFFFFFu,r->ccr,r->ccr >> 25,(r->ccr >> 16) & 0x3Fu,
		(r->ccr & 0x01000000u) ? " CLF" : "",(r->ccr & 0x100u) ? " LF" : "",
		r->cpf,(r->cpf & 0x4000u) ? " STOP" : "",r->clipl & 1u,r->hlipl & 1u,r->fxidx,r->ipr,r->cvcf);
}

static void raw_window(const char *what,const short *cap,int ns,int from,int count) {
	int i,n = 0;
	lg("  raw %s, capture %d to %d:\n   ",what,from,from + count - 1);
	for (i=from;i < from + count;i++) {
		if (i >= 0 && i < ns) lg(" %d",cap[i]); else lg(" .");
		if ((++n % 20) == 0 && i + 1 < from + count) lg("\n   ");
	}
	lg("\n");
}

static void run_variant(const variant_t *v) {
	const u32 start = START,end = END;
	u32 wc0,fx0,i,ncap;
	short *cap = (short *)mem_cap;
	int first = -1,n,last_nz = -1;
	double k = 0;
	u8 imr_port = (irq_line >= 8) ? 0xA1 : 0x21,imr = 0;

	lg("\n==== %s\n",v->name);
	lg("  loop %u-%u, pitch %04Xh, %s samples\n",start,end,v->pitch,v->w16 ? "16 bit" : "8 bit");

	if (v->stereo) fill_sound_stereo(v->w16); else fill_sound(v->w16);
	memset(cap,0,CAP_BYTES);
	nrec = 0;

	voice_reset(0); voice_reset(1);
	wr(CLIPL,0,3); wr(HLIPL,0,3); wr(CLIEL,0,0); wr(HLIEL,0,0); wr(SOLEL,0,0);
	/* capture: output 30h, restart */
	wr(FXBS,0,0); wr(FXBA,0,mem_cap); wr(FXWC,0,0x00010000u);

	/* the voice, as Linux's pcm_init_voice: send A = FFh to bus 0, filter off, full volume */
	wr(CPF,0,v->stereo ? 0x8000u : 0);
	if (v->stereo) {	/* the right voice: no sends, the same addresses */
		wr(CPF,1,0x8000u); wr(PTRX,1,0); wr(DSL,1,END); wr(PSST,1,START);
		wr(CCCA,1,(v->w16 ? 0 : 0x01000000u) | (START + v->ccca_add)); wr(Z1,1,0); wr(Z2,1,0);
		wr(MAPA,1,(mem_silent << 1) | 0xFFFu); wr(MAPB,1,(mem_silent << 1) | 0xFFFu);
		wr(VTFT,1,0xFFFFFFFFu); wr(CVCF,1,0xFFFFFFFFu);
		if (v->ccr_mode == 1) { const u32 sil = v->w16 ? 0 : 0x80808080u; wr(CD0,1,sil); wr(CD0+1,1,sil); wr(CD0+2,1,sil); wr(CCR,1,61u << 25); }
		else if (v->ccr_mode == 2) wr(CCR,1,v->ccr);
	}
	wr(PTRX,0,0xFF00u);
	wr(DSL,0,end);
	wr(PSST,0,start);
	wr(CCCA,0,v->w16 ? 0 : 0x01000000u);
	wr(Z1,0,0); wr(Z2,0,0);
	wr(MAPA,0,(mem_silent << 1) | 0xFFFu); wr(MAPB,0,(mem_silent << 1) | 0xFFFu);
	wr(VTFT,0,0xFFFFFFFFu); wr(CVCF,0,v->ramp ? 0x0000FFFFu : 0xFFFFFFFFu);
	if (v->sole) wr(SOLEL,0,v->stereo ? 3 : 1);
	if (v->clie || v->hlie_only) {
		imr = (u8)inp(imr_port);
		outp(imr_port,imr | (1u << (irq_line & 7)));
		if (!v->hlie_only) wr(CLIEL,0,1);
		wr(HLIEL,0,1);
	}

	/* the start address and the cache */
	wr(CCCA,0,(v->w16 ? 0 : 0x01000000u) | (start + v->ccca_add));
	if (v->ccr_mode == 1) {
		const u32 sil = v->w16 ? 0 : 0x80808080u;
		wr(CD0,0,sil); wr(CD0 + 1,0,sil); wr(CD0 + 2,0,sil);
		wr(CCR,0,61u << 25);
	}
	else if (v->ccr_mode == 2) {
		wr(CCR,0,v->ccr);
	}

	wr(FXBS,0,CAP_BSCODE);	/* the capture starts */
	poll_for(96);		/* 2 ms before the start: the cache fill */
	{ unsigned c; lg("  CD0-CDF before the start:"); for (c=0;c < 16;c++) lg(" %08X",rd(CD0 + c,0)); lg("\n"); }

	/* start: as Linux's commit_pitch */
	wc0 = wc();
	fx0 = rd(FXIDX,0) & 0xFFFFu;
	if (v->stereo) { wr(PTRX,1,v->pitch << 16); wr(CPF,1,(v->pitch << 16) | 0x8000u); }
	wr(PTRX,0,(v->pitch << 16) | 0xFF00u);
	wr(CPF,0,(v->pitch << 16) | (v->stereo ? 0x8000u : 0));
	{ const int pre = nrec; u32 cdr[16],cdccr,cdccca; unsigned c;
	  poll_for(v->run);
	  cdccca = rd(CCCA,0); cdccr = rd(CCR,0);
	  for (c=0;c < 16;c++) cdr[c] = rd(CD0 + c,0);
	  /* stop: pitch 0, volume 0 */
	  wr(PTRX,0,0xFF00u); wr(CPF,0,rd(CPF,0) & 0x8000u);
	  wr(VTFT,0,0x0000FFFFu); wr(CVCF,0,0x0000FFFFu);
	  poll_for(96);
	  ncap = rd(FXIDX,0) & 0xFFFFu;
	  wr(FXBS,0,0);
	  if (v->clie || v->hlie_only) {
		const u32 ipr = inpd(io + R_IPR);
		lg("  at the end: IPR %08X CLIPL %08X HLIPL %08X CLIEL %08X HLIEL %08X\n",ipr,rd(CLIPL,0),rd(HLIPL,0),rd(CLIEL,0),rd(HLIEL,0));
		wr(CLIEL,0,0); wr(HLIEL,0,0);
	  }
	  wr(CLIPL,0,3); wr(HLIPL,0,3); wr(SOLEL,0,0);
	  if (v->stereo) { wr(PTRX,1,0); wr(CPF,1,0); wr(VTFT,1,0x0000FFFFu); wr(CVCF,1,0x0000FFFFu); }
	  outpd(io + R_IPR,0x00000040u | 0x3Fu);
	  if (v->clie || v->hlie_only) outp(imr_port,imr);

	  lg("  at the end of the run: CCCA %08X CCR %08X CD0-CDF:",cdccca,cdccr); for (c=0;c < 16;c++) lg(" %08X",cdr[c]); lg("\n");
	  lg("  start: WC %u, FXIDX %u bytes; %d polls before, %d after the start; capture ended at FXIDX %u\n",
		wc0,fx0,pre,nrec - pre,ncap);

	  /* the cache fill before the start: the distinct states */
	  lg("  before the start (pitch 0), each change:\n");
	  for (n=0;n < pre;n++) {
		if (n == 0 || recs[n].ccca != recs[n-1].ccca || recs[n].ccr != recs[n-1].ccr || recs[n].cpf != recs[n-1].cpf || recs[n].cvcf != recs[n-1].cvcf)
			show_rec(&recs[n],wc0,"pre");
	  }
	  lg("  after the start, the first 48 polls:\n");
	  for (n=pre;n < nrec && n < pre + 48;n++) show_rec(&recs[n],wc0,"run");
	  lg("  events (CLIPL/HLIPL/STOP changes, 2 polls before and after), and every 480 samples:\n");
	  {
		u32 last_t = 0; int printed = -1;
		for (n=pre;n < nrec;n++) {
			const rec_t *r = &recs[n];
			int ev = 0,m;
			if (n > pre && ((r->clipl ^ recs[n-1].clipl) & 1u)) ev = 1;
			if (n > pre && ((r->hlipl ^ recs[n-1].hlipl) & 1u)) ev = 1;
			if (n > pre && ((r->cpf ^ recs[n-1].cpf) & 0x4000u)) ev = 1;
			if (ev) {
				for (m=n-2;m <= n+2;m++) if (m > printed && m >= pre && m < nrec) { show_rec(&recs[m],wc0,m == n ? "EVENT" : ""); printed = m; }
			}
			else if (((r->wc - wc0) & 0xFFFFFu) >= last_t + 480u && n > printed) {
				show_rec(r,wc0,"");
				printed = n;
				last_t = (r->wc - wc0) & 0xFFFFFu;
			}
		}
		/* clear the CLIP bit by hand to see it set again: done between variants only */
	  }
	}

	/* the captured samples: raw windows at the start, where CCCA went back (the loop) or the voice
	 * stopped (from the polls), and at the end */
	{
		const int ns = (int)(ncap / 2u), s0 = (int)(fx0 / 2u);
		int n2,shown = 0;
		raw_window("at the start",cap,ns,s0 - 8,120);
		for (n2=1;n2 < nrec && shown < 3;n2++) {
			const rec_t *r = &recs[n2], *q = &recs[n2-1];
			const long t = (long)(int)((r->wc - wc0) << 12) >> 12;
			if (t <= 0) continue;
			if ((r->ccca & 0xFFFFFFu) < (q->ccca & 0xFFFFFFu) || ((r->cpf ^ q->cpf) & 0x4000u)) {
				char what[64];
				sprintf(what,"%s at +%ld (poll)",((r->cpf ^ q->cpf) & 0x4000u) ? "STOP" : "CCCA wrap",t);
				raw_window(what,cap,ns,s0 + (int)t - 100,140);
				shown++;
				n2 += 8;
			}
		}
	}
	{
		const u32 ns = ncap / 2u;
		for (i=0;i < ns;i++) if (cap[i] != 0) { first = (int)i; break; }
		for (i=0;i < ns;i++) if (cap[i] != 0) last_nz = (int)i;
		lg("  capture: %u samples, first nonzero at %d (the start was at %u), last nonzero at %d\n",
			ns,first,fx0 / 2u,last_nz);
		if (first < 0) { lg("  NOTHING CAPTURED (no playback, or the capture or DSP program did not work)\n"); return; }
		lg("  raw from %d:",first - 2);
		for (n=first - 2;n < first + 22;n++) if (n >= 0) lg(" %d",cap[n]);
		lg("\n");
		if (v->ramp) {
			/* the gain: the captured value over what full volume gives for the address, if playback
			 * starts at the loop start (variant B shows whether it does) */
			if (k16 > 0) {
				lg("  gain per sample from the first (captured / full volume value for address start + n):\n ");
				for (n=0;n < 400 && first + n <= last_nz;n++) {
					if (n < 64 || (n % 16) == 0) lg(" %d:%.3f",n,(double)cap[first + n] / (7.0 * (double)(start + (u32)n + 1u) * k16));
					if ((n % 16) == 15 && n < 64) lg("\n ");
				}
				lg("\n");
			}
		}
		else if (v->w16 && v->pitch == 0x4000u) {
			/* the scale from the steady part: 7 * k per sample */
			long sum = 0; int cnt = 0;
			for (n=first + 8;n < first + 1500 && n + 1 < (int)ns;n++) {
				const int d = cap[n+1] - cap[n];
				if (d > 0 && d < 200) { sum += d; cnt++; }
			}
			if (cnt) k = (double)sum / cnt / 7.0;
			if (k > 0) k16 = k;
			lg("  scale: %.5f of the 16 bit sample value (from %d steps); decoded addresses from %d:",k,cnt,first);
			if (k > 0) for (n=first;n < first + 16;n++) lg(" %ld",rnd(decode16(cap[n],k)));
			lg("\n");
			if (k > 0) {
				/* the jumps: where the decoded address does not go up by about one */
				long prev = rnd(decode16(cap[first],k));
				int shown = 0;
				for (n=first + 1;n <= last_nz && shown < 12;n++) {
					const long a = rnd(decode16(cap[n],k));
					if (a - prev != 1) {
						lg("  jump at capture %d (%+d samples from the start): %ld -> %ld, then:",n,n - (int)(fx0 / 2u),prev,a);
						{ int m; for (m=n+1;m < n+6 && m <= last_nz;m++) lg(" %ld",rnd(decode16(cap[m],k))); }
						lg("\n");
						shown++;
					}
					prev = a;
				}
				lg("  last nonzero samples:");
				for (n=last_nz - 6;n <= last_nz;n++) if (n >= 0) lg(" %ld",rnd(decode16(cap[n],k)));
				lg("\n");
			}
		}
		else if (!v->w16) {
			/* 8 bit: the captured value / scale gives (a % 100) + 10 */
			if (k16 > 0) {
				lg("  8 bit, decoded (address %% 100; the loop start is %u, %% 100 = %u):",start,start % 100u);
				for (n=first;n < first + 16 && n <= last_nz;n++) lg(" %ld",rnd(((double)cap[n] + 0.5) / (256.0 * k16)) - 10);
				lg("\n  last ones:");
				for (n=last_nz - 6;n <= last_nz;n++) if (n >= 0) lg(" %ld",rnd(((double)cap[n] + 0.5) / (256.0 * k16)) - 10);
				lg(" (the loop end - 1 is %u, %% 100 = %u)\n",end - 1u,(end - 1u) % 100u);
			}
			lg("  8 bit, raw around the drops (the ramp goes 10..109 in 8 bit steps):\n");
			{
				int shown = 0;
				for (n=first + 1;n <= last_nz && shown < 12;n++) {
					const int d = cap[n] - cap[n-1];
					if (d < 0 && n > first + 4) {
						int m;
						lg("  drop at capture %d (%+d from the start):",n,n - (int)(fx0 / 2u));
						for (m=n-3;m < n+4 && m <= last_nz;m++) lg(" %d",cap[m]);
						lg("\n");
						shown++;
					}
				}
			}
			lg("  last nonzero samples:");
			for (n=last_nz - 6;n <= last_nz;n++) if (n >= 0) lg(" %d",cap[n]);
			lg("\n");
		}
		else {
			lg("  raw every 2nd from %d:",first);
			for (n=first;n < first + 40 && n <= last_nz;n += 2) lg(" %d",cap[n]);
			lg("\n");
		}
	}
}

/* ---- part 2: legacy capture and SERR# ----
 * Nothing may call DOS or the BIOS while the NMI is masked: reading the real time clock (DOS does for
 * file times) writes port 70h and unmasks the NMI. The steps are kept and printed afterwards. */
typedef struct { const char *what; u32 hcfg; u8 p61; u16 st; } serr_rec_t;
static serr_rec_t serr_recs[32];
static int serr_n;
static void serr_step(const char *what) {
	serr_rec_t *r = &serr_recs[serr_n < 31 ? serr_n++ : 31];
	r->what = what;
	r->hcfg = inpd(io + R_HCFG);
	r->p61 = (u8)inp(0x61);
	r->st = (u16)(pci_rd(pb,pd,pf,0x04) >> 16);
}
static void serr_print(void) {
	int i;
	for (i=0;i < serr_n;i++) {
		const u32 h = serr_recs[i].hcfg;
		const u8 p61 = serr_recs[i].p61;
		const u16 st = serr_recs[i].st;
		lg("  %-44s HCFG %08X (fn %u addr %02Xh %s %s ev %u) port61 %02X (SERR %u) PCI status %04X (SSE %u)\n",
			serr_recs[i].what,h,h >> 29,(h >> 24) & 0x1Fu,(h & 0x00800000u) ? "wr" : "rd",(h & 0x00400000u) ? "word" : "byte",
			(h >> 21) & 1u,p61,p61 >> 7,st,(st >> 14) & 1u);
	}
}

static void serr_test(void) {
	const u32 cmd = pci_rd(pb,pd,pf,0x04) & 0xFFFFu;
	const u32 hcfg = inpd(io + R_HCFG),inte = inpd(io + R_INTE);
	const u8 p61 = (u8)inp(0x61);
	volatile u8 dummy;

	lg("\n==== Legacy capture and SERR# (port 61h), NMI masked at port 70h\n");
	lg("  PCI command %04X, HCFG %08X, INTE %08X, port 61h %02X\n",cmd,hcfg,inte,p61);
	_disable();
	outp(0x70,0x8D); dummy = (u8)inp(0x71);	/* NMI off */
	pci_wr(pb,pd,pf,0x04,(cmd | 0x0100u) | 0x40000000u);	/* SERR# enable, clear SSE */
	outp(0x61,(p61 & 0x0Bu) | 0x04u); outp(0x61,p61 & 0x0Bu);	/* clear the latch, SERR# on (bit 2 = 0) */
	outpd(io + R_HCFG,(hcfg & 0x001FFFFFu) | 0x00200000u);	/* clear the HCFG event */
	outpd(io + R_INTE,inte | 0x00800000u);	/* virtual SB at 220h */
	serr_step("capture on, nothing accessed");
	dummy = (u8)inp(0x22E);
	serr_step("read 22Eh");
	dummy = (u8)inp(0x22A);
	serr_step("read 22Ah, HCFG still latched");
	outp(0x61,(p61 & 0x0Bu) | 0x04u); outp(0x61,p61 & 0x0Bu);
	serr_step("port 61h latch cleared, HCFG still latched");
	dummy = (u8)inp(0x22C);
	serr_step("read 22Ch, HCFG still latched");
	outpd(io + R_HCFG,(inpd(io + R_HCFG) & 0x001FFFFFu) | 0x00200000u);
	serr_step("HCFG event cleared (port 61h not)");
	dummy = (u8)inp(0x22A);
	serr_step("read 22Ah");
	outp(0x61,(p61 & 0x0Bu) | 0x04u); outp(0x61,p61 & 0x0Bu);
	outpd(io + R_HCFG,(inpd(io + R_HCFG) & 0x001FFFFFu) | 0x00200000u);
	pci_wr(pb,pd,pf,0x04,(cmd | 0x0100u) | 0x40000000u);
	serr_step("both cleared, PCI SSE cleared");
	dummy = (u8)inpw(0x22A);
	serr_step("16 bit read 22Ah");
	outp(0x61,(p61 & 0x0Bu) | 0x04u); outp(0x61,p61 & 0x0Bu);
	outpd(io + R_HCFG,(inpd(io + R_HCFG) & 0x001FFFFFu) | 0x00200000u);
	outp(0x22C,0xE1);
	serr_step("write E1h to 22Ch");
	outp(0x61,(p61 & 0x0Bu) | 0x04u);	/* SERR# off (bit 2 = 1) */
	outpd(io + R_HCFG,(inpd(io + R_HCFG) & 0x001FFFFFu) | 0x00200000u);
	dummy = (u8)inp(0x22E);
	serr_step("port 61h bit 2 = 1 (SERR# off), read 22Eh");
	outp(0x61,p61 & 0x0Bu);
	serr_step("port 61h bit 2 = 0 again, HCFG still latched");
	pci_wr(pb,pd,pf,0x04,(cmd & ~0x0100u) | 0x40000000u);
	outp(0x61,(p61 & 0x0Bu) | 0x04u); outp(0x61,p61 & 0x0Bu);
	outpd(io + R_HCFG,(inpd(io + R_HCFG) & 0x001FFFFFu) | 0x00200000u);
	dummy = (u8)inp(0x22E);
	serr_step("PCI SERR# enable off, read 22Eh");

	/* put everything back; the NMI goes back on with the latch clear */
	outpd(io + R_INTE,inte);
	outpd(io + R_HCFG,(inpd(io + R_HCFG) & 0x001FFFFFu) | 0x00200000u);
	outp(0x61,(p61 & 0x0Bu) | 0x04u); outp(0x61,p61 & 0x0Fu);
	pci_wr(pb,pd,pf,0x04,cmd | 0x40000000u);
	serr_step("restored");
	outp(0x70,0x0D); dummy = (u8)inp(0x71);	/* NMI on */
	_enable();
	(void)dummy;
	serr_print();
}


/* ---- part 3: the DSP's opcodes ----
 * Each test vector becomes one to five instructions; the operands are GPRs loaded with the values,
 * the results go to other GPRs (preset to 5EE5xxxxh, so an instruction that did not run shows). The
 * program runs for 2 ms (about 100 passes) and is stopped (DBG single step) before reading. */
enum { K_CC, K_ACC, K_MV, K_MVM, K_SKIP, K_SKIPCC, K_REG, K_SKIPREG, K_CCRW };
typedef struct { u8 op,kind; u32 a,x,y,s,n; } dv_t;
static const char *const opname[16] = { "MACS","MACS1","MACW","MACW1","MACINTS","MACINTW","ACC3","MACMV",
	"ANDXOR","TSTNEG","LIMIT","LIMIT1","LOG","EXP","INTERP","SKIP" };

#define MAXDV 1200
static dv_t *dvs;
static int ndv;
static void dv(unsigned op,unsigned kind,u32 a,u32 x,u32 y) {
	if (ndv < MAXDV) { dv_t *d = &dvs[ndv++]; d->op = (u8)op; d->kind = (u8)kind; d->a = a; d->x = x; d->y = y; d->s = 0; d->n = 0; }
}
static void dv_skipcc(unsigned op,u32 a,u32 x,u32 y,u32 s,u32 n) {
	dv(op,K_SKIPCC,a,x,y);
	if (ndv > 0) { dvs[ndv-1].s = s; dvs[ndv-1].n = n; }
}

static u32 b_in_val[256];
static int b_nin,b_nout,b_ninstr;
static unsigned b_out[MAXDV][5];
static u32 b_res[MAXDV][5];

static unsigned gin(u32 v) {
	int i;
	for (i=0;i < b_nin;i++) if (b_in_val[i] == v) return 0x100u + (unsigned)i;
	b_in_val[b_nin] = v;
	return 0x100u + (unsigned)b_nin++;
}
static unsigned gout(void) { b_nout++; return 0x200u - (unsigned)b_nout; }	/* from the top down */
static void emit(unsigned op,unsigned r,unsigned a,unsigned x,unsigned y) { dsp_instr((unsigned)b_ninstr++,op,r,a,x,y); }

static void dsp_batch(int from,int to) {
	int k,j;
	unsigned i;
	for (k=from;k < to;k++) for (j=0;j < 5;j++) b_out[k][j] = 0;
	wr(DBG,0,0x8000);
	b_nin = 0; b_nout = 0; b_ninstr = 0;
	for (k=from;k < to;k++) {
		const dv_t *d = &dvs[k];
		unsigned *o = b_out[k];
		switch (d->kind) {
		case K_CC: case K_ACC:
			o[0] = gout(); o[1] = gout();
			emit(d->op,o[0],gin(d->a),gin(d->x),gin(d->y));
			emit(6,o[1],d->kind == K_CC ? 0x57 : 0x56,0x40,0x40);
			break;
		case K_MV:	/* MACS acc = a; MACMV R = a, acc += x*y; read the accumulator */
			o[0] = gout(); o[1] = gout(); o[2] = gout();
			emit(0,o[0],gin(d->a),0x40,0x40);
			emit(7,o[1],gin(d->a),gin(d->x),gin(d->y));
			emit(6,o[2],0x56,0x40,0x40);
			break;
		case K_MVM:	/* MACS acc = a; MACMV acc += x*y; MACS R = ACCUM + x*y */
			o[0] = gout(); o[1] = gout(); o[2] = gout();
			emit(0,o[0],gin(d->a),0x40,0x40);
			emit(7,o[1],gin(0),gin(d->x),gin(d->y));
			emit(0,o[2],0x56,gin(d->x),gin(d->y));
			break;
		case K_SKIP:	/* SKIP R = a, test x, count y; then three markers */
			o[0] = gout(); o[1] = gout(); o[2] = gout(); o[3] = gout();
			emit(15,o[0],gin(d->a),gin(d->x),gin(d->y));
			emit(6,o[1],gin(0x600D0001u),0x40,0x40);
			emit(6,o[2],gin(0x600D0002u),0x40,0x40);
			emit(6,o[3],gin(0x600D0003u),0x40,0x40);
			break;
		case K_SKIPCC:	/* op R = ... (sets the condition codes); SKIP R = CCR, test s, count n; markers */
			o[0] = gout(); o[1] = gout(); o[2] = gout(); o[3] = gout();
			emit(d->op,o[0],gin(d->a),gin(d->x),gin(d->y));
			emit(15,o[1],0x57,gin(d->s),gin(d->n));
			emit(6,o[2],gin(0x600D0001u),0x40,0x40);
			emit(6,o[3],gin(0x600D0002u),0x40,0x40);
			break;
		case K_SKIPREG:	/* ACC3 = x-literal (sets the flags); SKIP R = A (register a, or the literal a - 10000h), test y, count 1 */
			o[0] = gout(); o[1] = gout(); o[2] = gout(); o[3] = gout();
			emit(6,o[0],gin(d->x),0x40,0x40);
			emit(15,o[1],d->a >= 0x10000u ? gin(d->a - 0x10000u) : d->a,gin(d->y),gin(1));
			emit(6,o[2],gin(0x600D0001u),0x40,0x40);
			emit(6,o[3],gin(0x600D0002u),0x40,0x40);
			break;
		case K_CCRW:	/* ACC3 CCR (57h) = a; SKIP R = CCR, test x, count 1 */
			o[0] = gout(); o[1] = gout(); o[2] = gout(); o[3] = gout();
			emit(6,0x57,gin(d->a),0x40,0x40);
			emit(15,o[1],0x57,gin(d->x),gin(1));
			emit(6,o[2],gin(0x600D0001u),0x40,0x40);
			emit(6,o[3],gin(0x600D0002u),0x40,0x40);
			break;
		default:	/* K_REG: ACC3 R = register a + 0 + 0 */
			o[0] = gout();
			emit(6,o[0],d->a,0x40,0x40);
			break;
		}
	}
	for (i=(unsigned)b_ninstr;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);
	for (i=0;i < (unsigned)b_nin;i++) wr(0x100 + i,0,b_in_val[i]);
	for (i=0;i < (unsigned)b_nout;i++) wr(0x1FF - i,0,0x5EE50000u + i);
	wr(DBG,0,0);
	wc_wait(96);
	wr(DBG,0,0x8000);
	for (k=from;k < to;k++) for (j=0;j < 5;j++) b_res[k][j] = b_out[k][j] ? rd(b_out[k][j],0) : 0;
}

static const char *ran(u32 v,u32 want) { return v == want ? "ran" : ((v >> 16) == 0x5EE5u ? "SKIPPED" : "??"); }

static void dsp_print(int k) {
	const dv_t *d = &dvs[k];
	const u32 *r = b_res[k];
	switch (d->kind) {
	case K_CC:  lg("  %-7s A %08X X %08X Y %08X -> %08X  CCR %08X\n",opname[d->op],d->a,d->x,d->y,r[0],r[1]); break;
	case K_ACC: lg("  %-7s A %08X X %08X Y %08X -> %08X  ACCUM %08X\n",opname[d->op],d->a,d->x,d->y,r[0],r[1]); break;
	case K_MV:  lg("  MACS acc=A; MACMV A,X*Y; read ACCUM: A %08X X %08X Y %08X -> %08X, MACMV R %08X, ACCUM %08X\n",d->a,d->x,d->y,r[0],r[1],r[2]); break;
	case K_MVM: lg("  MACS acc=A; MACMV X*Y; MACS ACCUM+X*Y: A %08X X %08X Y %08X -> MACMV R %08X, MACS %08X\n",d->a,d->x,d->y,r[1],r[2]); break;
	case K_SKIP: lg("  SKIP A %08X X %08X Y %08X -> R %08X, next 3: %s %s %s\n",d->a,d->x,d->y,r[0],
		ran(r[1],0x600D0001u),ran(r[2],0x600D0002u),ran(r[3],0x600D0003u)); break;
	case K_SKIPCC: lg("  %-7s A %08X X %08X Y %08X -> %08X; SKIP CCR test %08X count %u -> R %08X, next 2: %s %s\n",opname[d->op],d->a,d->x,d->y,r[0],
		d->s,d->n,r[1],ran(r[2],0x600D0001u),ran(r[3],0x600D0002u)); break;
	case K_SKIPREG: lg("  flags from ACC3 %08X; SKIP A %s%05X test %08X -> R %08X, next 2: %s %s\n",d->x,d->a >= 0x10000u ? "literal " : "register ",
		d->a >= 0x10000u ? d->a - 0x10000u : d->a,d->y,r[1],ran(r[2],0x600D0001u),ran(r[3],0x600D0002u)); break;
	case K_CCRW: lg("  ACC3 CCR = %08X; SKIP CCR test %08X -> R %08X, next 2: %s %s\n",d->a,d->x,r[1],ran(r[2],0x600D0001u),ran(r[3],0x600D0002u)); break;
	default: lg("  register %03Xh = %08X\n",d->a,r[0]); break;
	}
}

static void dsp_vectors(void) {
	static const u32 mxy[][2] = {
		{0x40000000u,0x40000000u},{0x7FFFFFFFu,0x7FFFFFFFu},{0x80000000u,0x80000000u},{0x80000000u,0x7FFFFFFFu},
		{0xFFFFFFFFu,1},{0xFFFFFFFFu,0xFFFFFFFFu},{3,0x40000000u},{0xFFFFFFFDu,0x40000000u},{0x12345678u,0x9ABCDEF0u},
		{0x00000001u,0x7FFFFFFFu},{0x00010000u,0x00008000u} };
	static const u32 ma[] = { 0, 0x7FFFFFF0u, 0x80000010u, 0x10000000u };
	static const u32 ixy[][2] = { {3,5},{0x10000,0x10000},{0x7FFFFFFFu,2},{0xFFFFFFFFu,0xFFFFFFFFu},{0x40000000u,2},
		{0x80000000u,0xFFFFFFFFu},{0xFFFFFFFFu,3},{0x00012345u,0x00000100u},{0x40000000u,0x40000000u} };
	static const u32 ia[] = { 0, 0x7FFFFFF0u, 0x80000000u };
	static const u32 a3[][3] = { {1,2,3},{0x7FFFFFFFu,1,0},{0x80000000u,0xFFFFFFFFu,0},{0x40000000u,0x40000000u,0},
		{0x40000000u,0x40000000u,0x80000000u},{0x7FFFFFFFu,0x7FFFFFFFu,0x80000002u},{0,0,0},{0xFFFFFFFFu,1,0},
		{0x80000000u,0x80000000u,0x7FFFFFFFu},{0x60000000u,0x60000000u,0x60000000u},{0xC0000000u,0xC0000000u,0} };
	static const u32 cmp[][3] = { {5,0x111,5},{4,0x111,5},{6,0x111,5},{0x80000000u,0x111,0x7FFFFFFFu},
		{0x7FFFFFFFu,0x111,0x80000000u},{0xFFFFFFFFu,0x111,0},{0,0x111,0xFFFFFFFFu},{0,0x111,0},{0x80000000u,0x111,0x80000000u} };
	static const u32 ip3[][3] = { {0,0x40000000u,0x7FFFFFFFu},{0x7FFFFFFFu,0x40000000u,0},{0x80000000u,0x7FFFFFFFu,0x7FFFFFFFu},
		{0x80000000u,0x40000000u,0x7FFFFFFFu},{0x10000000u,0,0x20000000u},{0x10000000u,0x7FFFFFFFu,0x20000000u},
		{0x10000000u,0x80000000u,0x20000000u},{0x10000000u,0x20000000u,0x20000000u},{0x7FFFFFFFu,0x7FFFFFFFu,0x80000000u},
		{0x00000000u,0x00000001u,0x7FFFFFFFu},{0x00001000u,0x40000000u,0x00001003u} };
	static const u32 lgin[] = { 0x7FFFFFFFu,0x40000000u,0x3FFFFFFFu,0x20000000u,0x10000000u,0x01000000u,0x00010000u,0x00000100u,
		0x00000001u,0,0x5A827999u,0x12345678u,0x00000003u,0xFFFFFFFFu,0xC0000000u,0x80000000u,0xEDCBA987u,0xFFFF0000u };
	static const u32 lgx[] = { 0x1F,0x10,0x07,0x02,0x01,0x00 };
	static const u32 exin[] = { 0x7FFFFFFFu,0x7C000000u,0x78000000u,0x40000000u,0x3FFFFFFFu,0x20000000u,0x08000000u,0x04000000u,
		0x00000001u,0,0x12345678u,0x00FFFFFFu,0xFFFFFFFFu,0xC0000000u,0x80000000u,0x87654321u };
	static const u32 skf[] = { 0,1,2,4,8,0x10,0x0C,0x1F,0x100,0x80000008u };
	static const u32 skx[] = { 0x1,0x2,0x4,0x8,0x10,0x20,0x40,0x80,0x100,0x200,0x400,0x8000,0x100000,
		0x7FFFFFFFu,0x3FFFFFFFu,0x40000000u,0x80000000u,0xC0000000u,0xFFFFFFFFu,0,0x40000108u,0x80000108u,0xC0000108u };
	unsigned i,j,op;

	ndv = 0;
	for (i=0;i < 0x16;i++) dv(6,K_REG,0x40 + i,0,0);	/* the constants */
	dv(6,K_REG,0x58,0,0); dv(6,K_REG,0x58,0,0); dv(6,K_REG,0x59,0,0); dv(6,K_REG,0x5A,0,0); dv(6,K_REG,0x5B,0,0);
	dv(6,K_REG,0x5C,0,0); dv(6,K_REG,0x5D,0,0); dv(6,K_REG,0x5E,0,0); dv(6,K_REG,0x5F,0,0);
	for (op=0;op < 4;op++) for (j=0;j < sizeof(ma)/sizeof(ma[0]);j++) for (i=0;i < sizeof(mxy)/sizeof(mxy[0]);i++)
		dv(op,K_CC,ma[j],mxy[i][0],mxy[i][1]);
	for (i=0;i < sizeof(mxy)/sizeof(mxy[0]);i++) { dv(0,K_ACC,0,mxy[i][0],mxy[i][1]); dv(0,K_ACC,0x7FFFFFF0u,mxy[i][0],mxy[i][1]); dv(1,K_ACC,0x80000010u,mxy[i][0],mxy[i][1]); }
	for (op=4;op < 6;op++) for (j=0;j < sizeof(ia)/sizeof(ia[0]);j++) for (i=0;i < sizeof(ixy)/sizeof(ixy[0]);i++)
		dv(op,K_CC,ia[j],ixy[i][0],ixy[i][1]);
	for (i=0;i < sizeof(ixy)/sizeof(ixy[0]);i++) { dv(4,K_ACC,0,ixy[i][0],ixy[i][1]); dv(5,K_ACC,0,ixy[i][0],ixy[i][1]); }
	for (i=0;i < sizeof(a3)/sizeof(a3[0]);i++) { dv(6,K_CC,a3[i][0],a3[i][1],a3[i][2]); dv(6,K_ACC,a3[i][0],a3[i][1],a3[i][2]); }
	for (i=0;i < sizeof(mxy)/sizeof(mxy[0]);i++) { dv(7,K_CC,0x12345678u,mxy[i][0],mxy[i][1]); dv(7,K_MV,0x10000000u,mxy[i][0],mxy[i][1]); dv(7,K_MVM,0x10000000u,mxy[i][0],mxy[i][1]); }
	dv(8,K_CC,0x12345678u,0xFF00FF00u,0x0F0F0F0Fu); dv(8,K_CC,0xFFFFFFFFu,0,0xFFFFFFFFu); dv(8,K_CC,0x80000000u,0xFFFFFFFFu,0);
	dv(8,K_CC,0x7FFFFFFFu,0x7FFFFFFFu,0x7FFFFFFFu); dv(8,K_CC,0x40000000u,0xFFFFFFFFu,0); dv(8,K_ACC,0x12345678u,0xFF00FF00u,0x0F0F0F0Fu);
	for (op=9;op < 12;op++) for (i=0;i < sizeof(cmp)/sizeof(cmp[0]);i++) dv(op,K_CC,cmp[i][0],cmp[i][1],cmp[i][2]);
	for (op=9;op < 12;op++) { dv(op,K_CC,5,0x80000000u,0x7FFFFFFFu); dv(op,K_CC,0x80000001u,0x80000000u,0x7FFFFFFFu); }
	for (i=0;i < sizeof(ip3)/sizeof(ip3[0]);i++) { dv(14,K_CC,ip3[i][0],ip3[i][1],ip3[i][2]); }
	dv(14,K_ACC,0x10000000u,0x40000000u,0x30000000u);
	for (j=0;j < sizeof(lgx)/sizeof(lgx[0]);j++) for (i=0;i < sizeof(lgin)/sizeof(lgin[0]);i++) dv(12,K_CC,lgin[i],lgx[j],0);
	for (j=1;j < 4;j++) for (i=13;i < sizeof(lgin)/sizeof(lgin[0]);i++) { dv(12,K_CC,lgin[i],0x1F,j); dv(12,K_CC,lgin[i],0x07,j); }
	for (j=1;j < 4;j++) { dv(12,K_CC,0x40000000u,0x1F,j); dv(12,K_CC,0x00010000u,0x07,j); }
	for (j=0;j < sizeof(lgx)/sizeof(lgx[0]);j++) for (i=0;i < sizeof(exin)/sizeof(exin[0]);i++) dv(13,K_CC,exin[i],lgx[j],0);
	for (j=1;j < 4;j++) for (i=12;i < sizeof(exin)/sizeof(exin[0]);i++) dv(13,K_CC,exin[i],0x1F,j);
	for (j=1;j < 4;j++) dv(13,K_CC,0x40000000u,0x1F,j);
	for (i=0;i < sizeof(skf)/sizeof(skf[0]);i++) for (j=0;j < sizeof(skx)/sizeof(skx[0]);j++) dv(15,K_SKIP,skf[i],skx[j],1);
	for (i=0;i < 4;i++) { dv(15,K_SKIP,8,0x8,i); dv(15,K_SKIP,8,0x7FFFFFFFu,i); dv(15,K_SKIP,0,0x100,i); }
	/* SKIP on the real condition codes, after an instruction that sets them */
	{
		static const u32 sx[] = { 0x8,0x100,0x4,0x80,0x10,0x200,0x1,0x20,0x2,0x40,0x7FFFFFFFu };
		static const u32 sv[][3] = { {6,0,0}, {6,1,0}, {6,0xFFFFFFFFu,0}, {6,0x7FFFFFFFu,1}, {6,0x40000000u,0}, {6,0x20000000u,0},
			{0,0x7FFFFFF0u,0x7FFFFFFFu}, {1,0x80000010u,0x7FFFFFFFu}, {8,0,0} };
		for (i=0;i < sizeof(sv)/sizeof(sv[0]);i++) for (j=0;j < sizeof(sx)/sizeof(sx[0]);j++) {
			const u32 sy = (sv[i][0] == 0 || sv[i][0] == 1) ? 0x7FFFFFFFu : 0;
			dv_skipcc(sv[i][0],sv[i][1],sv[i][2],sy,sx[j],1);
		}
	}
	/* last: counts past the end of the program (nothing after them in the batch) */
	dv(15,K_SKIP,8,0x8,0x00010000u); dv(15,K_SKIP,8,0x8,0x80000001u);
}

static void dsp_vectors2(void) {
	static const u32 tv[3] = { 0x008, 0x004, 0 };	/* after a zero result (flags 0Ah): true, false, empty */
	static const char *const tn = "TFE";
	unsigned mode,i,j,k;
	(void)tn;
	ndv = 0;
	/* SKIP's combination of the three terms: every mode, every term true/false/empty */
	for (mode=0;mode < 4;mode++) for (i=0;i < 3;i++) for (j=0;j < 3;j++) for (k=0;k < 3;k++)
		dv_skipcc(6,0,0,0,(mode << 30) | (tv[k] << 20) | (tv[j] << 10) | tv[i],1);
	/* terms with two flags (set and clear parts together) */
	dv_skipcc(6,0,0,0,0x00C,1); dv_skipcc(6,0,0,0,0x088,1); dv_skipcc(6,0,0,0,0x108,1); dv_skipcc(6,0,0,0,0x084,1);
	dv_skipcc(6,0,0,0,0x3FF,1); dv_skipcc(6,0,0,0,0x01F,1); dv_skipcc(6,0,0,0,0x3E0,1);
	/* SKIP's A: registers and literals, after a zero result */
	{
		static const u32 ra[] = { 0x40,0x41,0x44,0x45,0x4F,0x50,0x56,0x57,0x58,0x5B,0x10008u,0x1000Au,0x10000u,0x7FFFFFFFu + 0u };
		for (i=0;i < sizeof(ra)/sizeof(ra[0]) - 1;i++) { dv(15,K_SKIPREG,ra[i],0,0x8); dvs[ndv-1].y = 0x8; dv(15,K_SKIPREG,ra[i],0,0x100); dvs[ndv-1].y = 0x100; }
		dv(15,K_SKIPREG,0x57,5,0x8); dv(15,K_SKIPREG,0x57,5,0x100); dv(15,K_SKIPREG,0x57,0xFFFFFFFFu,0x4);
	}
	/* writing the CCR */
	{
		static const u32 cw[] = { 0x08,0x04,0x1F,0,0x10,0x0A,0xFFFFFFFFu,0x08000000u };
		for (i=0;i < sizeof(cw)/sizeof(cw[0]);i++) { dv(6,K_CCRW,cw[i],0x8,0); dv(6,K_CCRW,cw[i],0x100,0); }
	}
	/* the borrow flag (02h) and the others, read through SKIP's R */
	{
		static const u32 bv[][4] = {
			{1,10,0,0},{1,0x10,1,0x40000000u},{1,0,1,1},{1,0,0xFFFFFFFFu,1},{1,5,0x40000000u,0x40000000u},{1,0x7FFFFFFFu,0x7FFFFFFFu,0x7FFFFFFFu},
			{1,0x80000010u,0x80000000u,0x7FFFFFFFu},{3,10,0,0},{3,0,1,1},{3,0x80000010u,0x7FFFFFFFu,0x7FFFFFFFu},{3,0,0xFFFFFFFFu,1},
			{0,0,1,1},{0,0x80000000u,0xFFFFFFFFu,1},{0,0xFFFFFFFFu,0xFFFFFFFFu,0xFFFFFFFFu},{2,0x7FFFFFFFu,0x40000000u,0x40000000u},
			{6,0xFFFFFFFFu,1,0},{6,1,1,0},{6,0x80000000u,0x80000000u,0},{6,0x7FFFFFFFu,0x7FFFFFFFu,0x7FFFFFFFu},{6,0xFFFFFFFFu,0xFFFFFFFFu,0xFFFFFFFFu},
			{4,0,0xFFFFFFFFu,1},{4,0,0x40000000u,4},{5,0,0x40000000u,4},{14,0x10000000u,0x40000000u,0x30000000u},{14,0x30000000u,0x40000000u,0x10000000u},
			{8,0,0,0},{9,0,0,1},{12,0x40000000u,0x1F,0},{13,0x40000000u,0x1F,0} };
		for (i=0;i < sizeof(bv)/sizeof(bv[0]);i++) dv_skipcc(bv[i][0],bv[i][1],bv[i][2],bv[i][3],0x7FFFFFFFu,1);
	}
	/* EXP with an exponent above X */
	{
		static const u32 mx[] = { 2,3,4,5,6,8,0x0F,0x10,0x14,0x1E };
		for (i=0;i < sizeof(mx)/sizeof(mx[0]);i++) {
			unsigned eb = 1, e;
			while ((1u << eb) <= mx[i]) eb++;
			for (e=mx[i] + 1;e < (1u << eb);e++) {
				dv(13,K_CC,(e << (31 - eb)),mx[i],0);
				dv(13,K_CC,(e << (31 - eb)) | ((1u << (31 - eb)) - 1u),mx[i],0);
				if (e > mx[i] + 3 && e + 2 < (1u << eb)) e = (1u << eb) - 3;
			}
		}
	}
	/* the accumulator after the other instructions: the product rounded how */
	{
		static const u32 av[][3] = { {0x12345678u,0xFF00FF00u,0x0F0F0F0Fu},{0x12345678u,0x00FF0100u,0x0F0F0F0Fu},{0,0xFFFFFFFFu,1},{0,1,0xFFFFFFFFu},
			{0,0xFFFFFFFDu,0x40000000u},{0,3,0x40000000u} };
		static const unsigned ao[] = { 8,9,10,11,12,13 };
		for (i=0;i < sizeof(av)/sizeof(av[0]);i++) for (j=0;j < sizeof(ao)/sizeof(ao[0]);j++) dv(ao[j],K_ACC,av[i][0],av[i][1],av[i][2]);
	}
}

static void dsp_run_vectors(void) {
	int k,from = 0;
	lg("  %d vectors\n",ndv);
	while (from < ndv) {
		int to = from,ni = 0,no = 0,nins = 0;
		while (to < ndv) {
			if (no + 5 > 120 || ni + 4 > 120 || nins + 5 > 500) break;
			no += 5; ni += 4; nins += 5; to++;
		}
		dsp_batch(from,to);
		for (k=from;k < to;k++) dsp_print(k);
		from = to;
	}
}

static void dsp2_test(void) {
	lg("\n==== DSP, part 2: SKIP's term combination (after a zero result, flags 0Ah: term 008h true, 004h false, 0 empty), SKIP's A, CCR writes, the flags, EXP overflow, the accumulator\n");
	dvs = (dv_t *)malloc(sizeof(dv_t) * MAXDV);
	if (dvs == NULL) { lg("  out of memory\n"); return; }
	dsp_vectors2();
	dsp_run_vectors();
	free(dvs); dvs = NULL;
	dsp_load();
}

static void dsp3_test(void) {
	static const u32 tv[][3] = { {0,0,1},{1,0,0},{0,0,0},{5,0x111,5},{4,0x111,5},{0x80000000u,0x111,0x7FFFFFFFu},{0x7FFFFFFFu,0x111,0x80000000u},
		{0,0x7FFFFFFFu,1},{0,0x80000000u,1},{0x40000000u,0x40000000u,0xC0000000u} };
	unsigned i,op;
	lg("\n==== DSP, part 3: the flags after TSTNEG, LIMIT, LIMIT1, ANDXOR, INTERP, LOG (SKIP R)\n");
	dvs = (dv_t *)malloc(sizeof(dv_t) * MAXDV);
	if (dvs == NULL) { lg("  out of memory\n"); return; }
	ndv = 0;
	for (op=8;op < 12;op++) for (i=0;i < sizeof(tv)/sizeof(tv[0]);i++) dv_skipcc(op,tv[i][0],tv[i][1],tv[i][2],0x7FFFFFFFu,1);
	for (i=0;i < sizeof(tv)/sizeof(tv[0]);i++) dv_skipcc(14,tv[i][0],tv[i][1],tv[i][2],0x7FFFFFFFu,1);
	for (i=0;i < sizeof(tv)/sizeof(tv[0]);i++) dv_skipcc(12,tv[i][0],0x1F,tv[i][2] & 3u,0x7FFFFFFFu,1);
	dsp_run_vectors();
	free(dvs); dvs = NULL;
	dsp_load();
}

static void dsp_test(void) {
	int k,from;
	lg("\n==== DSP opcodes (results of each instruction; CCR = register 57h read by the next instruction)\n");
	dvs = (dv_t *)malloc(sizeof(dv_t) * MAXDV);
	if (dvs == NULL) { lg("  out of memory\n"); return; }
	dsp_vectors();
	lg("  %d vectors\n",ndv);
	from = 0;
	while (from < ndv) {
		/* a batch: up to 120 inputs and 120 outputs, 500 instructions */
		int to = from,ni = 0,no = 0,nins = 0;
		while (to < ndv) {
			const int need_o = 5,need_i = 4,need_n = 5;
			if (no + need_o > 120 || ni + need_i > 120 || nins + need_n > 500) break;
			no += need_o; ni += need_i; nins += need_n; to++;
		}
		dsp_batch(from,to);
		for (k=from;k < to;k++) dsp_print(k);
		from = to;
	}
	free(dvs); dvs = NULL;
	dsp_load();	/* back to the cache tests' program */
}

/* ---- part 4: the voice's gain, filter, interpolation, envelopes and LFO ----
 * One voice plays 16 bit samples; the DSP program (dsp_load2) copies FX buses 0-3 to GPRs 100h-103h
 * and bus 0 to the FX capture (output 30h). The host reads the GPRs. A DC sample of 4000h (half
 * scale) is the reference: "ratio" is the bus value over 4000h << 16 (the sample in Q31). */
static void dsp_load2(void) {
	unsigned i;
	wr(DBG,0,0x8000);
	dsp_instr(0,6,0x30,0x00,0x40,0x40);
	for (i=0;i < 4;i++) dsp_instr(1 + i,6,0x100 + i,i,0x40,0x40);
	for (i=5;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);
	wr(DBG,0,0);
}

typedef struct {
	u32 pitch;		/* PTRX/CPF pitch, 4000h = 48 kHz */
	u32 vtft,cvcf;
	u32 sends;		/* A << 24 | B << 16 | C << 8 | D */
	u32 cccahi;		/* CCCA bits 31-25: Q and the interpolation ROM */
	int env;		/* the envelope engine (DCYSUSV bit 7) with the registers below */
	u32 envvol,atkhldv,dcysusv,lfoval1,tremfrq,ifatn,ip;
	int menv;		/* the modulation envelope registers below (else ENVVAL 8000h, ATKHLDM 0, DCYSUSM 7F7Fh, PEFE 0) */
	u32 envval,atkhldm,dcysusm,pefe;
} vp_t;

#define VSTART	64u
#define VEND	8000u

static void voice_go(const vp_t *p) {
	const u32 map = (mem_silent << 1) | 0xFFFu;
	voice_reset(0);
	wr(FXRT,0,0x32100000u);
	wr(DCYSUSV,0,0); wr(VTFT,0,0x0000FFFFu); wr(CVCF,0,0x0000FFFFu); wr(PTRX,0,0); wr(CPF,0,0);
	wr(IP,0,p->env ? p->ip : 0);
	wr(ENVVAL,0,p->menv ? p->envval : 0x8000u); wr(ATKHLDM,0,p->menv ? p->atkhldm : 0); wr(DCYSUSM,0,p->menv ? p->dcysusm : 0x7F7Fu);
	wr(ENVVOL,0,p->env ? p->envvol : 0); wr(ATKHLDV,0,p->env ? p->atkhldv : 0);
	wr(IFATN,0,p->env ? p->ifatn : 0xFFFFu);
	wr(PEFE,0,p->menv ? p->pefe : 0); wr(LFOVAL1,0,p->env ? p->lfoval1 : 0x8000u); wr(LFOVAL2,0,0x8000u);
	wr(FMMOD,0,0); wr(TREMFRQ,0,p->env ? p->tremfrq : 0); wr(FM2FRQ2,0,0);
	wr(PSST,0,((p->sends >> 8) & 0xFFu) << 24 | VSTART);
	wr(DSL,0,(p->sends & 0xFFu) << 24 | VEND);
	wr(Z1,0,0); wr(Z2,0,0);
	wr(MAPA,0,map); wr(MAPB,0,map);
	wr(CCCA,0,(p->cccahi & 0xFE000000u) | (VSTART + 61u));
	wr(CD0,0,0); wr(CD0 + 1,0,0); wr(CD0 + 2,0,0);
	wr(CCR,0,61u << 25);
	wr(VTFT,0,p->vtft); wr(CVCF,0,p->cvcf);
	if (!p->env) wr(DCYSUSV,0,0x7F7Fu);
	/* start */
	wr(PTRX,0,(p->pitch << 16) | ((p->sends >> 24) << 8) | ((p->sends >> 16) & 0xFFu));
	wr(CPF,0,p->pitch << 16);
	if (p->env) wr(DCYSUSV,0,p->dcysusv | 0x80u);
}
static void voice_stop(void) {
	wr(PTRX,0,0); wr(CPF,0,0); wr(VTFT,0,0x0000FFFFu); wr(CVCF,0,0x0000FFFFu); wr(DCYSUSV,0,0);
	wc_wait(48);
}
static double gpr_avg(unsigned g) {
	double s = 0; int i;
	for (i=0;i < 16;i++) s += (double)(int)rd(g,0);
	return s / 16.0;
}
#define REF16	((double)0x4000 * 65536.0)

static void fill_dc(short v) {
	short *s = (short *)mem_snd; unsigned a;
	for (a=0;a < SND_BYTES / 2u;a++) s[a] = v;
}

static void level_case(const char *what,const vp_t *p,u32 settle) {
	double b[4]; int i;
	voice_go(p);
	wc_wait(settle);
	for (i=0;i < 4;i++) b[i] = gpr_avg(0x100 + (unsigned)i);
	lg("  %-34s bus0 %11.0f (%.5f) bus1 %.5f bus2 %.5f bus3 %.5f CVCF %08X\n",what,b[0],b[0] / REF16,b[1] / REF16,b[2] / REF16,b[3] / REF16,rd(CVCF,0));
	voice_stop();
}

static void base_vp(vp_t *p) {
	memset(p,0,sizeof(*p));
	p->pitch = 0x4000; p->vtft = 0xFFFFFFFFu; p->cvcf = 0xFFFFFFFFu; p->sends = 0xFF000000u;
}

static int step_window;
/* the step response: samples 0 to 2047 are 0, then 4000h; the capture from the edge */
static void step_case(const char *what,const vp_t *p) {
	short *cap = (short *)mem_cap, *s = (short *)mem_snd;
	unsigned a,n,ns; int first = -1,i;
	for (a=0;a < SND_BYTES / 2u;a++) s[a] = (a < 2048u) ? 0 : 0x4000;
	memset(cap,0,CAP_BYTES);
	wr(FXBS,0,0); wr(FXBA,0,mem_cap); wr(FXWC,0,0x00010000u); wr(FXBS,0,CAP_BSCODE);
	voice_go(p);
	wc_wait(48u * 140u);	/* past the edge: (2048 - 64) samples at the slowest pitch below */
	n = rd(FXIDX,0) & 0xFFFFu;
	wr(FXBS,0,0);
	voice_stop();
	ns = n / 2u;
	for (a=0;a < ns;a++) if (cap[a] != 0) { first = (int)a; break; }
	lg("  %s: first nonzero at %d of %u; from 2 before it:\n   ",what,first,ns);
	if (first < 0) { lg(" nothing\n"); return; }
	for (i=first - 2;i < first + 62 && i < (int)ns;i++) { lg(" %d",cap[i]); if (((i - first + 3) % 16) == 0) lg("\n   "); }
	lg("\n");
	if (step_window) {
		const int e0 = (int)((2048u - 64u) * 0x4000u / p->pitch);
		raw_window("around the step",cap,(int)ns,e0 - 140,step_window > 1 ? 480 : 240);
	}
}

/* a curve: bus 0 every 'step' samples for 'len' samples; the ratio, 10 per line; CVCF every 10th */
static void curve(const char *what,const vp_t *p,u32 step,u32 len,u32 release_at,u32 release_dcysusv) {
	u32 t0,t,next = 0,cnt = 0;
	static float vals[2000]; static u32 cv[2000];
	int released = 0; unsigned i,n;
	voice_go(p);
	t0 = wc();
	while (cnt < 2000u && next < len) {
		t = (wc() - t0) & 0xFFFFFu;
		if (!released && release_at && t >= release_at) { wr(DCYSUSV,0,release_dcysusv | 0x8000u | 0x80u); released = 1; }
		if (t >= next) { vals[cnt] = (float)((double)(int)rd(0x100,0) / REF16); cv[cnt] = rd(CVCF,0); cnt++; next += step; }
	}
	voice_stop();
	n = cnt;
	lg("  %s: bus 0 / reference every %u samples (%.2f ms)%s\n",what,step,step / 48.0,release_at ? "" : "");
	if (release_at) lg("  (release written at sample %u = row %u)\n",release_at,release_at / step);
	for (i=0;i < n;i++) {
		if ((i % 10u) == 0) lg("  %5.0f ms:",i * step / 48.0);
		lg(" %.4f",vals[i]);
		if ((i % 10u) == 9 || i + 1 == n) lg("\n");
	}
	lg("  CVCF every 10th:");
	for (i=0;i < n;i += 10) lg(" %08X",cv[i]);
	lg("\n");
}

static void voice_test(void) {
	vp_t p;
	static const u32 amt[] = { 0xFF,0xE0,0xC0,0x80,0x40,0x20,0x10,0x08,0x04,0x02,0x01 };
	static const u32 vol[] = { 0xFFFF,0xF000,0xC000,0x8000,0x4000,0x2000,0x1000,0x0800,0x0100,0x0010,0x0001 };
	static const u32 cut[] = { 0xFF,0xF0,0xC0,0x80,0x40,0x10,0x00 };
	char buf[64]; unsigned i;

	lg("\n==== Voice levels (DC sample 4000h on voice 0, bus value / 4000h << 16)\n");
	dsp_load2();
	fill_dc(0x4000);
	base_vp(&p);
	for (i=0;i < sizeof(amt)/sizeof(amt[0]);i++) {
		p.sends = amt[i] << 24; sprintf(buf,"send A %02Xh",amt[i]); level_case(buf,&p,480);
	}
	p.sends = 0x80402010u; level_case("sends A 80h B 40h C 20h D 10h",&p,480);
	p.sends = 0x00FF0000u; level_case("send B FFh only",&p,480);
	p.sends = 0x0000FF00u; level_case("send C FFh only",&p,480);
	p.sends = 0x000000FFu; level_case("send D FFh only",&p,480);
	p.sends = 0xFF000000u;
	for (i=0;i < sizeof(vol)/sizeof(vol[0]);i++) {
		p.vtft = (vol[i] << 16) | 0xFFFFu; p.cvcf = p.vtft;
		sprintf(buf,"VTFT/CVCF volume %04Xh",vol[i]); level_case(buf,&p,480);
	}
	p.vtft = 0x8000FFFFu; p.cvcf = 0xFFFFFFFFu; level_case("VTFT 8000h, CVCF FFFFh (10 ms)",&p,480);
	p.vtft = 0xFFFFFFFFu; p.cvcf = 0x0000FFFFu; level_case("VTFT FFFFh, CVCF 0 (10 ms)",&p,480);
	p.vtft = 0xFFFFFFFFu; p.cvcf = 0x0000FFFFu; level_case("VTFT FFFFh, CVCF 0 (0.5 ms)",&p,24);
	p.vtft = 0xFFFFFFFFu; p.cvcf = 0xFFFFFFFFu;
	for (i=0;i < sizeof(cut)/sizeof(cut[0]);i++) {
		p.vtft = 0xFFFF0000u | (cut[i] << 8) | 0xFFu; p.cvcf = p.vtft;
		sprintf(buf,"filter cutoff %02Xh, Q 0",cut[i]); level_case(buf,&p,2400);
	}
	p.vtft = 0xFFFF80FFu; p.cvcf = p.vtft;
	p.cccahi = 0x80000000u; level_case("filter cutoff 80h, Q 8",&p,2400);
	p.cccahi = 0xF0000000u; level_case("filter cutoff 80h, Q F",&p,2400);
	p.vtft = 0xFFFFFFFFu; p.cvcf = p.vtft;
	p.cccahi = 0xF0000000u; level_case("filter open (FFh), Q F",&p,2400);
	p.cccahi = 0;
	fill_dc(-0x4000); level_case("DC C000h (negative)",&p,480);
	fill_dc(0x7FFF); level_case("DC 7FFFh",&p,480);
	fill_dc(0x4000);

	lg("\n==== Step responses (samples 0-2047 = 0, then 4000h; capture of bus 0, 16 bit)\n");
	base_vp(&p);
	step_case("open filter, pitch 4000h, ROM 0",&p);
	p.pitch = 0x2000; step_case("open filter, pitch 2000h, ROM 0",&p);
	p.cccahi = 0x0E000000u; step_case("open filter, pitch 2000h, ROM 7",&p);
	p.cccahi = 0; p.pitch = 0x1555; step_case("open filter, pitch 1555h, ROM 0",&p);
	p.pitch = 0x4000;
	p.vtft = 0xFFFFC0FFu; p.cvcf = p.vtft; step_case("cutoff C0h, Q 0",&p);
	p.vtft = 0xFFFF80FFu; p.cvcf = p.vtft; step_case("cutoff 80h, Q 0",&p);
	p.vtft = 0xFFFF40FFu; p.cvcf = p.vtft; step_case("cutoff 40h, Q 0",&p);
	p.vtft = 0xFFFF80FFu; p.cvcf = p.vtft; p.cccahi = 0x80000000u; step_case("cutoff 80h, Q 8",&p);
	p.cccahi = 0xF0000000u; step_case("cutoff 80h, Q F",&p);

	lg("\n==== Envelopes and LFO 1 (envelope engine on, DC 4000h; IP E000h, IFATN FF00h)\n");
	fill_dc(0x4000);
	base_vp(&p);
	p.env = 1; p.ip = 0xE000; p.ifatn = 0xFF00; p.lfoval1 = 0x8000; p.tremfrq = 0;
	p.envvol = 0x8000; p.atkhldv = 0x7F20; p.dcysusv = 0x4030;
	curve("E1: attack 20h, hold 7Fh, decay 30h, sustain 40h; release (decay 30h) at 1.5 s",&p,240,48000u * 5u / 2u,72000u,0x30);
	p.atkhldv = 0x407F; p.dcysusv = 0x2060;
	curve("E2: attack 7Fh, hold 40h, decay 60h, sustain 20h",&p,96,48000u,0,0);
	p.vtft = 0x8000FFFFu; p.cvcf = p.vtft; p.atkhldv = 0x7F7F; p.dcysusv = 0x7F7F;
	curve("E3: as E2 with VTFT/CVCF volume 8000h, attack 7Fh, hold 7Fh, sustain 7Fh",&p,240,24000u,0,0);
	p.vtft = 0xFFFFFFFFu; p.cvcf = p.vtft;
	p.envvol = 0x7F00; p.atkhldv = 0x7F7F; p.dcysusv = 0x7F7F;
	curve("E4: ENVVOL 7F00h (delay), attack 7Fh",&p,48,9600u,0,0);
	p.envvol = 0xBFFF; p.atkhldv = 0x7F7F; p.dcysusv = 0x7F7F;
	curve("E5: ENVVOL BFFFh (Creative/Linux), attack 7Fh, sustain 7Fh",&p,240,9600u,0,0);
	p.envvol = 0x8000; p.atkhldv = 0x7F00; p.dcysusv = 0x7F7F;
	curve("E6: attack 00h",&p,240,24000u,0,0);
	p.atkhldv = 0x7F7F; p.dcysusv = 0x7F7F; p.ifatn = 0xFF20;
	curve("E7: IFATN attenuation 20h",&p,240,9600u,0,0);
	p.ifatn = 0xFF00;
	p.tremfrq = 0x4040; p.lfoval1 = 0x8000;
	curve("L1: TREMFRQ depth 40h, frequency 40h",&p,240,72000u,0,0);
	p.tremfrq = 0x7F10;
	curve("L2: TREMFRQ depth 7Fh, frequency 10h",&p,480,144000u,0,0);
	p.tremfrq = 0x80FF;
	curve("L3: TREMFRQ depth 80h, frequency FFh",&p,96,24000u,0,0);
	p.tremfrq = 0x4040; p.lfoval1 = 0x7000;
	curve("L4: as L1, LFOVAL1 7000h (delay)",&p,240,48000u,0,0);
	dsp_load();
}

static void voice2_test(void) {
	vp_t p;
	char buf[64]; unsigned i;
	static const u32 rom[] = { 1,2,3,4,5,6,7 };
	static const u32 cuts[] = { 0xE0,0xF0,0xF8,0xFC,0xFE };
	static const u32 atk[] = { 0x7F,0x7C,0x78,0x70,0x60,0x50 };
	static const u32 hold[] = { 0x7E,0x7C,0x78,0x70 };

	lg("\n==== Voice, part 2: Q, high cutoffs, interpolation ROMs, attack and hold\n");
	dsp_load2();
	fill_dc(0x4000);
	base_vp(&p);
	for (i=0;i < 16;i++) {
		p.vtft = 0xFFFF80FFu; p.cvcf = p.vtft; p.cccahi = i << 28;
		sprintf(buf,"filter cutoff 80h, Q %X",i); level_case(buf,&p,4800);
	}
	for (i=1;i < 16;i += 3) {
		p.vtft = 0xFFFFFFFFu; p.cvcf = p.vtft; p.cccahi = i << 28;
		sprintf(buf,"filter cutoff FFh, Q %X",i); level_case(buf,&p,2400);
	}
	step_window = 1;
	base_vp(&p);
	for (i=0;i < sizeof(cuts)/sizeof(cuts[0]);i++) {
		p.vtft = 0xFFFF00FFu | (cuts[i] << 8); p.cvcf = p.vtft; sprintf(buf,"cutoff %02Xh, Q 0",cuts[i]); step_case(buf,&p);
	}
	p.vtft = 0xFFFF80FFu; p.cvcf = p.vtft;
	p.cccahi = 0x40000000u; step_case("cutoff 80h, Q 4",&p);
	p.cccahi = 0xC0000000u; step_case("cutoff 80h, Q C",&p);
	p.cccahi = 0xF0000000u; step_case("cutoff 80h, Q F",&p);
	p.vtft = 0xFFFF40FFu; p.cvcf = p.vtft; p.cccahi = 0x80000000u; step_case("cutoff 40h, Q 8",&p);
	base_vp(&p);
	p.pitch = 0x2000;
	for (i=0;i < sizeof(rom)/sizeof(rom[0]);i++) { p.cccahi = rom[i] << 25; sprintf(buf,"open filter, pitch 2000h, ROM %u",rom[i]); step_case(buf,&p); }
	p.pitch = 0x6000;
	p.cccahi = 0; step_case("open filter, pitch 6000h, ROM 0",&p);
	p.cccahi = 2u << 25; step_case("open filter, pitch 6000h, ROM 2",&p);
	p.cccahi = 6u << 25; step_case("open filter, pitch 6000h, ROM 6",&p);
	step_window = 0;

	fill_dc(0x4000);
	base_vp(&p);
	p.env = 1; p.ip = 0xE000; p.ifatn = 0xFF00; p.lfoval1 = 0x8000; p.tremfrq = 0; p.envvol = 0x8000;
	/* a rest at volume 0 first so the ramp starts from 0 */
	for (i=0;i < sizeof(atk)/sizeof(atk[0]);i++) {
		vp_t z = p; z.env = 0; z.vtft = 0x0000FFFFu; z.cvcf = z.vtft; voice_go(&z); wc_wait(4800); voice_stop();
		p.atkhldv = 0x7F00 | atk[i]; p.dcysusv = 0x7F7F;
		sprintf(buf,"attack %02Xh (hold 7Fh, sustain 7Fh)",atk[i]); curve(buf,&p,48,(atk[i] >= 0x70) ? 4800u : 24000u,0,0);
	}
	for (i=0;i < sizeof(hold)/sizeof(hold[0]);i++) {
		vp_t z = p; z.env = 0; z.vtft = 0x0000FFFFu; z.cvcf = z.vtft; voice_go(&z); wc_wait(4800); voice_stop();
		p.atkhldv = (hold[i] << 8) | 0x7F; p.dcysusv = 0x007F;	/* sustain 0: decay to silence, fastest */
		sprintf(buf,"hold %02Xh (attack 7Fh, then decay 7Fh to sustain 0)",hold[i]); curve(buf,&p,96,24000u,0,0);
	}
	dsp_load();
}

static void voice3_test(void) {
	vp_t p;
	char buf[64]; unsigned i;
	lg("\n==== Voice, part 3: interpolation ROMs, long windows\n");
	dsp_load2();
	base_vp(&p);
	step_window = 2;
	p.pitch = 0x2000;
	for (i=0;i < 5;i++) { p.cccahi = i << 25; sprintf(buf,"open filter, pitch 2000h, ROM %u",i); step_case(buf,&p); }
	p.pitch = 0x1000;
	for (i=0;i < 3;i++) { p.cccahi = i << 25; sprintf(buf,"open filter, pitch 1000h, ROM %u",i); step_case(buf,&p); }
	p.pitch = 0x4000;
	for (i=1;i < 8;i += 3) { p.cccahi = i << 25; sprintf(buf,"open filter, pitch 4000h, ROM %u",i); step_case(buf,&p); }
	step_window = 0;
	dsp_load();
}

/* ---- part 6 (version 6): the tank memory, the noise registers, LIMIT's flags, the envelopes' shapes
 * and the capture paths. Raw data goes to binary files next to SLPROBE.LOG (16 bit little endian). */
static void save_bin(const char *name,const void *p,u32 bytes) {
	FILE *f = fopen(name,"wb");
	if (f == NULL) { lg("  cannot write %s\n",name); return; }
	fwrite(p,1,bytes,f);
	fclose(f);
	lg("  wrote %s (%u bytes)\n",name,bytes);
}

static u32 mem_ext;		/* 32 KB for the external tank memory, 4 KB aligned */
static u32 mem_adc,mem_mic;	/* 8 KB ADC and 4 KB microphone capture buffers */

/* tank memory: the address register flags (as Linux's TANKMEMADDRREG_*) */
#define T_READ	0x00100000u
#define T_WRITE	0x00200000u
#define T_ALIGN	0x00400000u
#define T_CLEAR	0x00800000u

typedef struct { unsigned reg; u32 addr; } tk_t;	/* reg 0-7Fh internal, 80h-9Fh external */

/* runs a program on the tank memory; the DSP copies everything it reads into GPRs, so the host reads
 * one sample's state after stopping it (the tank engine keeps running while the DSP is stopped):
 *   13Fh = the ramp as the last pass wrote it, 13Eh = the first writer's data register,
 *   140h + k = reader k's data register; then the ramp counts and the writers get it.
 * The ramp: coarse, 10000h per sample (16 per sample in the 20 bit tank data, wrapping every 32768
 * samples, MACINTW); fine, 1000h per sample with only bits 23-12 written (0-FFFh, exact in the 13 bit
 * mantissa), so a delay modulo 4096 exactly. consts: the writers get GPR 100h + k instead. */
static void tank_run(const char *what,const tk_t *w,int nw,const tk_t *r,int nr,const u32 *consts,u32 run,int fine) {
	unsigned i; int k; u32 g,d;
	wr(DBG,0,0x8000);
	for (i=0;i < 0xA0u;i++) { wr(0x300 + i,0,0); wr(0x200 + i,0,0); }
	i = 0;
	dsp_instr(i++,6,0x13F,0x1F0,0x40,0x40);
	dsp_instr(i++,6,0x13E,0x200 + (nw ? w[0].reg : 0),0x40,0x40);
	for (k=0;k < nr;k++) dsp_instr(i++,6,0x140u + (unsigned)k,0x200 + r[k].reg,0x40,0x40);
	dsp_instr(i++,5,0x1F0,0x1F0,0x41,fine ? 0x1F1 : 0x49);	/* MACINTW ramp = ramp + 1 * step (wraps at 2^31) */
	if (fine) dsp_instr(i++,8,0x1F3,0x1F0,0x1F2,0x40);	/* ANDXOR: ramp & 00FFF000h */
	for (k=0;k < nw;k++) dsp_instr(i++,6,0x200 + w[k].reg,consts ? 0x100u + (unsigned)k : (fine ? 0x1F3u : 0x1F0u),0x40,0x40);
	for (;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);
	if (consts) for (k=0;k < nw;k++) wr(0x100 + (unsigned)k,0,consts[k]);
	wr(0x1F0,0,0); wr(0x1F1,0,0x1000); wr(0x1F2,0,0x00FFF000u); wr(0x1F3,0,0);
	for (k=0;k < nw;k++) wr(0x300 + w[k].reg,0,w[k].addr);
	for (k=0;k < nr;k++) wr(0x300 + r[k].reg,0,r[k].addr);
	wr(DBG,0,0);
	wc_wait(run);
	wr(DBG,0,0x8000);
	g = rd(0x13F,0);
	if (fine) g &= 0x00FFF000u;
	lg("  %s: %s ramp %08X, the first writer's data register (DSP view) %08X\n",what,fine ? "fine" : "coarse",g,rd(0x13E,0));
	for (k=0;k < nw;k++) {
		lg("   writer %02Xh address %08X",w[k].reg,rd(0x300 + w[k].reg,0));
		if (consts) lg(" value %08X",consts[k]);
		lg("\n");
	}
	for (k=0;k < nr;k++) {
		d = rd(0x140u + (unsigned)k,0);
		if (consts) lg("   reader %02Xh address %08X reads %08X (written %08X)\n",r[k].reg,rd(0x300 + r[k].reg,0),d,consts[k]);
		else if (fine) lg("   reader %02Xh address %08X reads %08X: %u samples back (mod 4096)\n",r[k].reg,rd(0x300 + r[k].reg,0),d,((g - d) >> 12) & 0xFFFu);
		else lg("   reader %02Xh address %08X reads %08X: about %lu samples back (mod 32768)\n",r[k].reg,rd(0x300 + r[k].reg,0),d,(unsigned long)((((g >> 12) - (d >> 12)) & 0x7FFFFu) >> 4));
	}
}

static void tank_test(void) {
	static const u32 ra[] = { 1,2,3,0x10,0x100,0x1000,0x1FFE,0x1FFF,0x2000,0x2001,0x2002,0x3000,0x3FFF,0x4000,0x4001,0x7FFF,
		0x8000,0x8001,0xC000,0xFFFF,0x10000,0x10001,0x20000,0x40000,0x80000,0xFFFFF };
	static const u32 fa[] = { 0,1,2,3,0x10,0x100,0xFFF,0x1000,0x1001,0x1FFF,0x2000 };
	static const u32 cv[32] = { 0x7FFFF000u,0x7FFFFFFFu,0x40000000u,0x3FFFF000u,0x12345000u,0x01234000u,0x00123000u,0x00012000u,
		0x00001000u,0x00000FFFu,0x00000800u,0xFFFFF000u,0xFFFFFFFFu,0xFFFFE000u,0xFEDCB000u,0xF0000000u,
		0xC0000000u,0x80000000u,0x80001000u,0x87654321u,0x0ABCD000u,0x00ABC000u,0x000AB000u,0x0000A000u,
		0x00007000u,0x00003000u,0x00002000u,0x55555000u,0xAAAAA000u,0x7FFF0000u,0x00010000u,0xFFFF0000u };
	tk_t w[16],r[48];
	int n,k,b;
	const u32 hcfg = inpd(io + R_HCFG);

	lg("\n==== Tank memory (version 6b: the DSP copies the data registers): size, data, ALIGN, CLEAR; external memory\n");
	w[0].reg = 0; w[0].addr = T_WRITE;
	for (n=0;n < (int)(sizeof(ra)/sizeof(ra[0]));n++) { r[n].reg = 1u + (unsigned)n; r[n].addr = T_READ | ra[n]; }
	tank_run("T1: internal, writer at 0, readers at many addresses",w,1,r,n,NULL,72000u,0);
	for (n=0;n < (int)(sizeof(fa)/sizeof(fa[0]));n++) { r[n].reg = 1u + (unsigned)n; r[n].addr = T_READ | fa[n]; }
	r[n].reg = 1u + (unsigned)n; r[n].addr = T_READ | T_ALIGN | 0; n++;
	r[n].reg = 1u + (unsigned)n; r[n].addr = T_READ | T_ALIGN | 1; n++;
	r[n].reg = 1u + (unsigned)n; r[n].addr = T_READ | T_ALIGN | 0x100; n++;
	r[n].reg = 1u + (unsigned)n; r[n].addr = T_READ | T_ALIGN | 0x2000; n++;
	tank_run("T1f: internal, writer at 0, small delays and READ+ALIGN",w,1,r,n,NULL,24000u,1);
	r[0].reg = 0x10; r[0].addr = T_READ | 1;	/* a reader numbered above the writer */
	r[1].reg = 0x11; r[1].addr = T_READ | 2;
	w[0].reg = 0x08;
	tank_run("T1g: writer register 08h, readers 10h/11h at 1 and 2 (the order of the registers)",w,1,r,2,NULL,24000u,1);
	w[0].reg = 0;

	n = 0;
	r[n].reg = 1; r[n].addr = T_READ | T_CLEAR | 0x100; n++;
	r[n].reg = 2; r[n].addr = T_READ | 0xFF; n++;
	r[n].reg = 3; r[n].addr = T_READ | 0x101; n++;
	r[n].reg = 4; r[n].addr = T_READ | 0x102; n++;
	r[n].reg = 5; r[n].addr = T_READ | 0x180; n++;
	r[n].reg = 6; r[n].addr = T_READ | 0x1000; n++;
	tank_run("T2: reader at 100h with READ+CLEAR, plain readers around it",w,1,r,n,NULL,24000u,1);

	n = 0;
	r[n].reg = 2; r[n].addr = T_READ | 0x1; n++;
	r[n].reg = 3; r[n].addr = T_READ | 0x10; n++;
	r[n].reg = 4; r[n].addr = T_READ | 0x100; n++;
	w[0].addr = T_WRITE | T_CLEAR;
	tank_run("T3: writer at 0 with WRITE+CLEAR",w,1,r,n,NULL,24000u,1);
	w[0].addr = T_WRITE | T_ALIGN;
	tank_run("T4: writer at 0 with WRITE+ALIGN",w,1,r,n,NULL,24000u,1);
	w[0].addr = T_WRITE;
	r[n].reg = 1; r[n].addr = T_CLEAR | 0x80; n++;
	r[n].reg = 5; r[n].addr = T_READ | 0x7F; n++;
	r[n].reg = 6; r[n].addr = T_READ | 0x81; n++;
	tank_run("T5: an address register at 80h with CLEAR only (no READ/WRITE)",w,1,r,n,NULL,24000u,1);
	r[3].addr = T_ALIGN | 0x80;
	tank_run("T6: an address register at 80h with ALIGN only",w,1,r,n,NULL,24000u,1);
	r[3].addr = T_CLEAR | T_ALIGN | 0x80;
	tank_run("T6b: an address register at 80h with CLEAR+ALIGN",w,1,r,n,NULL,24000u,1);

	for (b=0;b < 2;b++) {
		for (k=0;k < 16;k++) { w[k].reg = (unsigned)k; w[k].addr = T_WRITE | ((u32)k * 0x200u); r[k].reg = 16u + (unsigned)k; r[k].addr = T_READ | ((u32)k * 0x200u + 0x100u); }
		tank_run(b ? "T7b: internal, constant values" : "T7a: internal, constant values",w,16,r,16,cv + b * 16,24000u,0);
	}

	if (mem_ext == 0) { lg("  no memory for the external tank\n"); return; }
	outpd(io + R_HCFG,hcfg & ~0x00000004u);	/* tank cache: not locked, so the external memory works */
	lg("  HCFG for the external tank: %08X\n",inpd(io + R_HCFG));
	w[0].reg = 0x80; w[0].addr = T_WRITE;
	for (b=0;b < 2;b++) {
		static const u32 ea[] = { 1,0x10,0x100,0x1FFF,0x2000,0x2001,0x3FFF,0x4000,0x4001,0x8000,0x10000,0xFFFFF };
		char buf[96];
		memset((void *)mem_ext,0x55,32768);
		wr(TCB,0,mem_ext); wr(TCBS,0,(u32)b);
		for (n=0;n < (int)(sizeof(ea)/sizeof(ea[0]));n++) { r[n].reg = 0x81u + (unsigned)n; r[n].addr = T_READ | ea[n]; }
		sprintf(buf,"T8%c: external, TCBS %d (%u KB), writer at 0, readers",'a' + b,b,16u << b);
		tank_run(buf,w,1,r,n,NULL,72000u,0);
	}
	wr(TCBS,0,0);
	for (n=0;n < (int)(sizeof(fa)/sizeof(fa[0]));n++) { r[n].reg = 0x81u + (unsigned)n; r[n].addr = T_READ | fa[n]; }
	tank_run("T8f: external, TCBS 0, small delays",w,1,r,n,NULL,24000u,1);
	r[0].reg = 0x81; r[0].addr = T_READ | 1;
	r[1].reg = 0x01; r[1].addr = T_READ | 1;	/* an internal reader at the same address */
	tank_run("T8g: external writer, external and internal readers at 1",w,1,r,2,NULL,24000u,1);
	for (k=0;k < 16;k++) { w[k].reg = 0x80u + (unsigned)k; w[k].addr = T_WRITE | ((u32)k * 0x100u); r[k].reg = 0x90u + (unsigned)k; r[k].addr = T_READ | ((u32)k * 0x100u + 0x80u); }
	for (b=0;b < 2;b++) {
		memset((void *)mem_ext,0x55,32768);
		tank_run(b ? "T9b: external, constant values" : "T9a: external, constant values",w,16,r,16,cv + b * 16,24000u,0);
		wr(DBG,0,0x8000);
		for (k=0;k < 16;k++) wr(0x300 + w[k].reg,0,0);	/* stop the writers before saving the memory */
		save_bin(b ? "EXT9B.BIN" : "EXT9A.BIN",(void *)mem_ext,16384);
	}
	wr(TCB,0,0); wr(TCBS,0,0);
	outpd(io + R_HCFG,hcfg);
	dsp_load();
}

/* the noise registers 58h and 59h: each sample one read of 58h, one of 59h and a second read of 58h,
 * all three whole (high and low 16 bits) through the FX capture (outputs 30h-35h) */
static void noise_test(void) {
	unsigned i;
	short *cap = (short *)mem_cap;
	u32 n;
	lg("\n==== Noise registers 58h/59h: per sample 58h, 59h, 58h again, each as bits 31-16 and 15-1 (FX capture 30h-35h)\n");
	wr(DBG,0,0x8000);
	dsp_instr(0,6,0x120,0x58,0x40,0x40);
	dsp_instr(1,6,0x121,0x59,0x40,0x40);
	dsp_instr(2,6,0x122,0x58,0x40,0x40);
	for (i=0;i < 3;i++) {
		dsp_instr(3 + i * 2,6,0x30 + i * 2,0x120 + i,0x40,0x40);
		dsp_instr(4 + i * 2,5,0x31 + i * 2,0x40,0x120 + i,0x123);	/* MACINTW: 0 + x * 8000h (wraps at 2^31): bits 15-1 */
	}
	for (i=9;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);
	wr(0x123,0,0x8000);
	memset(cap,0,CAP_BYTES);
	wr(FXBS,0,0); wr(FXBA,0,mem_cap); wr(FXWC,0,0x003F0000u);
	wr(DBG,0,0);
	wr(FXBS,0,CAP_BSCODE);
	wc_wait(48u * 200u);
	n = rd(FXIDX,0) & 0xFFFFu;
	wr(FXBS,0,0); wr(FXWC,0,0);
	lg("  FXIDX %u at the stop; the first frames (58h, 59h, 58h again):\n",n);
	for (i=0;i < 16;i++) {
		const u16 *f = (const u16 *)cap + i * 6u;
		lg("   %08X %08X %08X\n",((u32)f[0] << 16) | ((u32)f[1] << 1),((u32)f[2] << 16) | ((u32)f[3] << 1),((u32)f[4] << 16) | ((u32)f[5] << 1));
	}
	save_bin("NOISE.BIN",cap,CAP_BYTES);
	dsp_load();
}

/* LIMIT, LIMIT1 and TSTNEG's flags around the case without normalized (A 4, X 111h, Y 5) */
static void dsp4_test(void) {
	static const u32 av[] = { 4,5,6,0x80000004u,0x7FFFFFFFu,0xFFFFFFFFu };
	static const u32 yv[] = { 5,4 };
	static const u32 xv[] = { 0x111,0x222,0,0x7FFFFFFFu,0x80000000u,1 };
	unsigned i,j,k,op;
	lg("\n==== DSP, part 4: the flags after LIMIT, LIMIT1, TSTNEG (SKIP R)\n");
	dvs = (dv_t *)malloc(sizeof(dv_t) * MAXDV);
	if (dvs == NULL) { lg("  out of memory\n"); return; }
	ndv = 0;
	for (op=9;op < 12;op++) for (i=0;i < sizeof(av)/sizeof(av[0]);i++) for (j=0;j < sizeof(yv)/sizeof(yv[0]);j++)
		for (k=0;k < sizeof(xv)/sizeof(xv[0]);k++) dv_skipcc(op,av[i],xv[k],yv[j],0x7FFFFFFFu,1);
	dsp_run_vectors();
	free(dvs); dvs = NULL;
	dsp_load();
}

/* the envelopes: the volume attack per sample (FX capture), the modulation envelope through the pitch.
 * dsp_load3: output 30h = bus 0, GPR 100h = bus 0, GPR 110h = bus 0 - the last sample's bus 0 (the
 * slope: a ramp sample gives the pitch) */
static void dsp_load3(void) {
	unsigned i;
	wr(DBG,0,0x8000);
	dsp_instr(0,6,0x30,0x00,0x40,0x40);
	dsp_instr(1,6,0x100,0x00,0x40,0x40);
	dsp_instr(2,1,0x110,0x00,0x111,0x4F);	/* MACS1 slope = bus 0 - previous * 7FFFFFFFh */
	dsp_instr(3,6,0x111,0x00,0x40,0x40);
	for (i=4;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);
	wr(DBG,0,0);
}

static void attack_capture(const char *what,const char *file,const vp_t *p0,u32 atk,int menv) {
	short *cap = (short *)mem_cap;
	vp_t p = *p0,z = *p0;
	u32 f0,f1,n,i,peak = 0;
	int first = -1;
	z.env = 0; z.menv = 0; z.vtft = 0x0000FFFFu; z.cvcf = z.vtft;
	voice_go(&z); wc_wait(4800); voice_stop();
	memset(cap,0,CAP_BYTES);
	wr(FXBS,0,0); wr(FXBA,0,mem_cap); wr(FXWC,0,0x00010000u); wr(FXBS,0,CAP_BSCODE);
	wc_wait(96);
	p.atkhldv = 0x7F00u | atk; p.dcysusv = 0x7F7Fu;
	(void)menv;
	f0 = rd(FXIDX,0) & 0xFFFFu;
	voice_go(&p);
	f1 = rd(FXIDX,0) & 0xFFFFu;
	wc_wait(48u * 330u);
	n = rd(FXIDX,0) & 0xFFFFu;
	wr(FXBS,0,0);
	voice_stop();
	for (i=0;i < n / 2u;i++) { const u32 a = (u32)(cap[i] < 0 ? -cap[i] : cap[i]); if (a > peak) peak = a; if (first < 0 && a > 0 && i >= f0 / 2u) first = (int)i; }
	lg("  %s: FXIDX %u before the start, %u after, %u at the end; first nonzero %d, peak %u\n",what,f0,f1,n,first,peak);
	if (first >= 0) {
		lg("   every 16th sample from the first:");
		for (i=(u32)first;i < (u32)first + 1600u && i < n / 2u;i += 16) { if (((i - (u32)first) % 320u) == 0) lg("\n   %5u:",i - (u32)first); lg(" %d",cap[i]); }
		lg("\n");
	}
	{ const u32 from = f0 & ~1u; save_bin(file,(const char *)cap + from,(n > from + 6144u) ? 6144u : (n > from ? n - from : 0u)); }
}

/* the envelope engine's registers polled every 'step' samples: CVCF (current volume and filter), CPF's
 * current pitch, PTRX's pitch target, ENVVOL and ENVVAL (do they count?), and bus 0 (GPR 100h) over
 * the reference; release (DCYSUSV or DCYSUSM | 8000h) written at release_at */
static void reg_curve(const char *what,const vp_t *p,u32 step,u32 len,u32 release_at,unsigned release_reg,u32 release_val) {
	typedef struct { u32 t,cvcf,cpf,ptrx,envvol,envval,vtft; int bus; } rr_t;
	static rr_t rows[160];
	u32 t0,t,next = 0,cnt = 0;
	int released = 0; unsigned i;
	voice_go(p);
	t0 = wc();
	while (cnt < 160u && next < len) {
		t = (wc() - t0) & 0xFFFFFu;
		if (!released && release_at && t >= release_at) { wr(release_reg,0,release_val | 0x8000u); released = 1; }
		if (t >= next) {
			rr_t *r = &rows[cnt++];
			r->t = t; r->cvcf = rd(CVCF,0); r->cpf = rd(CPF,0); r->ptrx = rd(PTRX,0);
			r->envvol = rd(ENVVOL,0); r->envval = rd(ENVVAL,0); r->vtft = rd(VTFT,0); r->bus = (int)rd(0x100,0);
			next += step;
		}
	}
	voice_stop();
	lg("  %s: every %u samples%s\n",what,step,release_at ? "" : "");
	if (release_at) lg("  (release %02Xh = %04Xh at sample %u)\n",release_reg,release_val | 0x8000u,release_at);
	lg("       t   CVCF     CPF      PTRX     VTFT     ENVVOL   ENVVAL   bus0\n");
	for (i=0;i < cnt;i++) lg("   %6u %08X %08X %08X %08X %08X %08X %.4f\n",rows[i].t,rows[i].cvcf,rows[i].cpf,rows[i].ptrx,rows[i].vtft,rows[i].envvol,rows[i].envval,rows[i].bus / REF16);
}

static void env_test(void) {
	vp_t p;
	char buf[64],fn[16];
	static const u32 atk[] = { 0x7F,0x70,0x60,0x50 };
	unsigned i;

	lg("\n==== Envelopes, part 2 (version 6b): the volume attack per sample with VTFT volume 0 (DC 7FFFh, FX capture of bus 0, every 16th sample; ATKnn.BIN)\n");
	dsp_load3();
	fill_dc(0x7FFF);
	base_vp(&p);
	p.env = 1; p.ip = 0xE000; p.ifatn = 0xFF00; p.lfoval1 = 0x8000; p.tremfrq = 0; p.envvol = 0x8000;
	p.cvcf = 0x0000FFFFu; p.vtft = 0x0000FFFFu;	/* current volume 0, target volume 0 before the envelope takes over */
	for (i=0;i < sizeof(atk)/sizeof(atk[0]);i++) {
		sprintf(buf,"attack %02Xh",atk[i]); sprintf(fn,"ATK%02X.BIN",atk[i]);
		attack_capture(buf,fn,&p,atk[i],0);
	}

	lg("\n==== Envelopes, part 3: the registers while the envelopes run (DC 7FFFh)\n");
	base_vp(&p);
	p.env = 1; p.ip = 0xE000; p.ifatn = 0xFF00; p.lfoval1 = 0x8000; p.tremfrq = 0; p.envvol = 0x8000;
	p.cvcf = 0x0000FFFFu; p.vtft = 0x0000FFFFu;
	p.atkhldv = 0x7F50; p.dcysusv = 0x7F7F;
	reg_curve("V1: attack 50h, VTFT volume 0",&p,32,4000u,0,0,0);
	p.vtft = 0xFFFFFFFFu;
	reg_curve("V2: attack 50h, VTFT volume FFFFh",&p,32,4000u,0,0,0);
	p.vtft = 0x8000FFFFu;
	reg_curve("V3: attack 50h, VTFT volume 8000h",&p,32,4000u,0,0,0);
	p.vtft = 0x0000FFFFu; p.atkhldv = 0x7F7F; p.dcysusv = 0x0070;
	reg_curve("V4: attack 7Fh, decay 70h to sustain 0",&p,64,9600u,0,0,0);
	p.dcysusv = 0x7F7F; p.envvol = 0x7F00;
	reg_curve("V5: ENVVOL 7F00h (delay), attack 7Fh",&p,128,16000u,0,0,0);
	p.envvol = 0x8000;
	reg_curve("V6: attack 7Fh, sustain 7Fh, release (decay 60h) at 100 ms",&p,64,9600u,4800u,DCYSUSV,0x0060 | 0x80u);

	lg("\n==== Envelopes, part 4: the modulation envelope through the pitch (PEFE bits 15-8) and the filter (PEFE bits 7-0)\n");
	base_vp(&p);
	p.env = 1; p.ip = 0xE000; p.ifatn = 0x8000; p.lfoval1 = 0x8000; p.tremfrq = 0;
	p.envvol = 0xBFFF; p.atkhldv = 0x7F7F; p.dcysusv = 0x7F7F;
	p.menv = 1; p.envval = 0x8000; p.atkhldm = 0x7F7F;
	p.pefe = 0x7F00; p.dcysusm = 0x0060;
	reg_curve("M1: PEFE 7F00h, mod attack 7Fh, hold 7Fh, decay 60h to sustain 0",&p,96,14400u,0,0,0);
	p.dcysusm = 0x4060;
	reg_curve("M3: decay 60h to sustain 40h",&p,96,14400u,0,0,0);
	p.atkhldm = 0x7F50; p.dcysusm = 0x7F7F;
	reg_curve("M4: mod attack 50h, sustain 7Fh",&p,32,4000u,0,0,0);
	p.atkhldm = 0x7F7F; p.dcysusm = 0x7F7F;
	reg_curve("M5: sustain 7Fh, release (DCYSUSM 8060h) at 50 ms",&p,64,9600u,2400u,DCYSUSM,0x60);
	p.envval = 0xBFFF; p.dcysusm = 0x0060;
	reg_curve("M6: ENVVAL BFFFh, decay 60h to sustain 0",&p,96,14400u,0,0,0);
	p.envval = 0x8000; p.pefe = 0x8000;
	reg_curve("M7: PEFE 8000h (down), decay 60h to sustain 0",&p,96,14400u,0,0,0);
	p.pefe = 0x007F; p.ifatn = 0x4000;
	reg_curve("M8: PEFE 007Fh (filter up), IFATN cutoff 40h, decay 60h to sustain 0",&p,96,14400u,0,0,0);
	p.pefe = 0x7F00; p.ifatn = 0x8000; p.envval = 0x7F00;
	reg_curve("M9: ENVVAL 7F00h (delay), decay 60h to sustain 0",&p,96,14400u,0,0,0);
	p.envval = 0x8000; p.atkhldm = 0x707F;
	reg_curve("M10: hold 70h, decay 60h to sustain 0",&p,96,14400u,0,0,0);
	dsp_load();
}

/* version 6c: the envelope engine's rates, read off ENVVOL as it counts (the registers are the
 * engine's state: delay below 8000h, the attack position 8000h-BFFFh, then the level FFFFh down) */
static u32 envvol_deltas(unsigned reg,u32 *first,u32 d[4]) {
	u32 last,v,t0 = wc(),n = 0;
	last = rd(reg,0); *first = last;
	while (n < 4 && ((wc() - t0) & 0xFFFFFu) < 4800u) {
		v = rd(reg,0);
		if (v != last) { d[n++] = (v - last) & 0xFFFFu; last = v; }
	}
	return n;
}

static void env2_test(void) {
	vp_t p;
	unsigned a;
	u32 first,d[4],n;
	lg("\n==== Envelopes, part 5 (version 6c): attack rates (ENVVOL per tick from 8000h), decay rates (from FFFFh), release in the attack, pitch slew without the envelope engine\n");
	dsp_load3();
	fill_dc(0x7FFF);
	base_vp(&p);
	p.env = 1; p.ip = 0xE000; p.ifatn = 0xFF00; p.lfoval1 = 0x8000; p.tremfrq = 0;
	p.cvcf = 0x0000FFFFu; p.vtft = 0x0000FFFFu;
	for (a=0;a < 128;a++) {
		p.envvol = 0x8000; p.atkhldv = 0x7F00u | a; p.dcysusv = 0x7F7Fu;
		voice_go(&p);
		n = envvol_deltas(ENVVOL,&first,d);
		voice_stop();
		lg("  attack %02Xh: ENVVOL %04X, then +%04X +%04X +%04X +%04X (%u changes)\n",a,first & 0xFFFFu,n > 0 ? d[0] : 0,n > 1 ? d[1] : 0,n > 2 ? d[2] : 0,n > 3 ? d[3] : 0,n);
	}
	for (a=0;a < 128;a++) {
		u32 t0;
		p.envvol = 0xBFFF; p.atkhldv = 0x7F7Fu; p.dcysusv = a;	/* from the peak, no hold, to sustain 0 */
		voice_go(&p);
		t0 = wc();
		while (((wc() - t0) & 0xFFFFFu) < 4800u && (rd(ENVVOL,0) & 0xFFFFu) < 0xC000u) ;
		n = envvol_deltas(ENVVOL,&first,d);
		voice_stop();
		lg("  decay %02Xh: ENVVOL %04X, then -%04X -%04X -%04X -%04X (%u changes)\n",a,first & 0xFFFFu,n > 0 ? (0x10000u - d[0]) & 0xFFFFu : 0,
			n > 1 ? (0x10000u - d[1]) & 0xFFFFu : 0,n > 2 ? (0x10000u - d[2]) & 0xFFFFu : 0,n > 3 ? (0x10000u - d[3]) & 0xFFFFu : 0,n);
	}
	/* release during the attack (attack 50h, 0x100 per tick), decay 60h */
	{
		static const u32 at[] = { 2,6,12,24,40,56 };
		unsigned i;
		for (i=0;i < sizeof(at)/sizeof(at[0]);i++) {
			u32 t0,v0,v1,v2;
			p.envvol = 0x8000; p.atkhldv = 0x7F50u; p.dcysusv = 0x7F7Fu;
			voice_go(&p);
			t0 = wc();
			while (((wc() - t0) & 0xFFFFFu) < at[i] * 32u) ;
			v0 = rd(ENVVOL,0);
			wr(DCYSUSV,0,0x8060u | 0x80u);
			v1 = rd(ENVVOL,0);
			t0 = wc(); while (((wc() - t0) & 0xFFFFFu) < 40u) ;
			v2 = rd(ENVVOL,0);
			n = envvol_deltas(ENVVOL,&first,d);
			lg("  release at tick %u of attack 50h: ENVVOL %04X before, %04X after the write, %04X a tick later, then %04X -%04X -%04X; VTFT %08X\n",
				at[i],v0 & 0xFFFFu,v1 & 0xFFFFu,v2 & 0xFFFFu,first & 0xFFFFu,n > 0 ? (0x10000u - d[0]) & 0xFFFFu : 0,n > 1 ? (0x10000u - d[1]) & 0xFFFFu : 0,rd(VTFT,0));
			voice_stop();
		}
	}
	/* the pitch slew with the envelope engine off: PTRX and CPF at 4000h, then PTRX to 8000h alone */
	{
		static u32 tv[400],cv[400];
		unsigned i,k = 0;
		u32 t0;
		base_vp(&p);
		voice_go(&p);
		wc_wait(480);
		t0 = wc();
		wr(PTRX,0,(0x8000u << 16) | (rd(PTRX,0) & 0xFFFFu));
		while (k < 400u) {
			const u32 t = (wc() - t0) & 0xFFFFFu;
			if (t > 600u) break;
			tv[k] = t; cv[k] = rd(CPF,0) >> 16; k++;
			while (((wc() - t0) & 0xFFFFFu) == t) ;
		}
		voice_stop();
		lg("  pitch slew, envelope engine off, PTRX 4000h -> 8000h: (sample, CPF pitch)");
		for (i=0;i < k;i++) { if ((i % 10u) == 0) lg("\n   "); lg(" %u:%04X",tv[i],cv[i]); }
		lg("\n");
	}
	dsp_load();
}

/* the capture paths: voice 0 plays an impulse every 97 samples (7FFFh) at 1:1 to buses 0 (send A FFh)
 * and 1 (send B 80h); the DSP copies bus 0 to the ADC outputs 2Ah (left) and bus 1 to 2Bh (right), bus 0
 * to the microphone output 2Ch and buses 0 and 1 to the FX capture (30h, 31h) */
static void cap_test(void) {
	static const char *const rn[8] = { "48000","44100","32000","24000","22050","16000","11025","8000" };
	static const u32 adccr[] = { 0x18,0x19,0x1A,0x1B,0x1C,0x1D,0x1E,0x1F,0x0F,0x17 };
	short *s = (short *)mem_snd;
	vp_t p;
	unsigned i,k;
	char fn[16];
	u8 imr_port = (irq_line >= 8) ? 0xA1 : 0x21,imr;

	lg("\n==== Capture (version 6b, INTE bits 7-5 on, the IRQ masked at the PIC): ADC (outputs 2Ah/2Bh) at the 8 ADCCR rates, the microphone buffer (2Ch), the FX buffer with two outputs\n");
	if (mem_adc == 0) { lg("  no memory\n"); return; }
	imr = (u8)inp(imr_port);
	outp(imr_port,imr | (1u << (irq_line & 7)));
	outpd(io + R_INTE,0x000000E0u);	/* the capture buffers' interrupts (IPR bits latch only when enabled?) */
	wr(DBG,0,0x8000);
	dsp_instr(0,6,0x30,0x00,0x40,0x40);
	dsp_instr(1,6,0x31,0x01,0x40,0x40);
	dsp_instr(2,6,0x2A,0x00,0x40,0x40);
	dsp_instr(3,6,0x2B,0x01,0x40,0x40);
	dsp_instr(4,6,0x2C,0x00,0x40,0x40);
	for (i=5;i < 512;i++) dsp_instr(i,6,0x40,0x40,0x40,0x40);
	wr(DBG,0,0);
	for (i=0;i < SND_BYTES / 2u;i++) s[i] = (short)((i % 97u) == 0 ? 0x7FFF : 0);
	base_vp(&p); p.sends = 0xFF800000u;
	voice_go(&p);
	wc_wait(480);
	for (k=0;k < sizeof(adccr)/sizeof(adccr[0]);k++) {
		u32 t0,t,ev_ipr = 0,last_ipr = 0,nev = 0,ai,mi,fi;
		const int mic = (k == 7);
		wr(ADCCR,0,0); wr(ADCBS,0,0); wr(MICBS,0,0); wr(FXBS,0,0);
		memset((void *)mem_adc,0x55,8192); memset((void *)mem_mic,0x55,4096); memset((void *)mem_cap,0x55,4096);
		outpd(io + R_IPR,0x0003F000u);
		wr(ADCBA,0,mem_adc); wr(MICBA,0,mem_mic); wr(FXBA,0,mem_cap); wr(FXWC,0,0x00030000u);
		lg("  ADCCR %02Xh (%s Hz,%s%s)%s:\n",adccr[k],rn[adccr[k] & 7u],(adccr[k] & 8u) ? " left" : "",(adccr[k] & 0x10u) ? " right" : "",mic ? ", with the microphone and FX buffers" : "");
		t0 = wc();
		wr(ADCBS,0,0x13);	/* 8192 bytes */
		wr(ADCCR,0,adccr[k]);
		if (mic) { wr(MICBS,0,0x0F); wr(FXBS,0,0x0F); }	/* 4096 bytes */
		do {
			const u32 ipr = inpd(io + R_IPR) & 0x0003F000u;
			t = (wc() - t0) & 0xFFFFFu;
			if (ipr != last_ipr) {
				if (nev < 24) lg("   %6u samples: IPR %08X ADCIDX %u MICIDX %u FXIDX %u\n",t,ipr,rd(0x64,0) & 0xFFFFu,rd(0x63,0) & 0xFFFFu,rd(FXIDX,0) & 0xFFFFu);
				nev++; ev_ipr |= ipr;
				outpd(io + R_IPR,ipr);
				last_ipr = 0;
				continue;
			}
		} while (t < 48000u * 3u / 2u && !((ev_ipr & 0x8000u) && (!mic || (ev_ipr & 0x22000u) == 0x22000u)));
		ai = rd(0x64,0) & 0xFFFFu; mi = rd(0x63,0) & 0xFFFFu; fi = rd(FXIDX,0) & 0xFFFFu;
		wr(ADCCR,0,0); wr(ADCBS,0,0); wr(MICBS,0,0); wr(FXBS,0,0);
		lg("   stopped at %u samples: ADCIDX %u MICIDX %u FXIDX %u, %u IPR changes; ADCIDX after the stop %u\n",t,ai,mi,fi,nev,rd(0x64,0) & 0xFFFFu);
		lg("   first 48 ADC words:");
		for (i=0;i < 48;i++) lg(" %d",((short *)mem_adc)[i]);
		lg("\n");
		sprintf(fn,"ADC%02Xb.BIN",adccr[k]); if (k == 0 || k == 7) save_bin(fn,(void *)mem_adc,8192);
		if (mic) {
			lg("   first 48 microphone words:"); for (i=0;i < 48;i++) lg(" %d",((short *)mem_mic)[i]); lg("\n");
			lg("   first 48 FX words:"); for (i=0;i < 48;i++) lg(" %d",((short *)mem_cap)[i]); lg("\n");
			save_bin("FX2b.BIN",(void *)mem_cap,4096);
		}
	}
	outpd(io + R_INTE,0);
	outpd(io + R_IPR,0x0003F000u);
	wr(FXWC,0,0);
	voice_stop();
	outp(imr_port,imr);
	dsp_load();
}

/* ---- part 5: the interval timer and the wall clock ---- */
static void timer_test(void) {
	static const u16 tv[] = { 480,100,1023,0,1 };
	u8 imr_port = (irq_line >= 8) ? 0xA1 : 0x21,imr;
	unsigned i;
	lg("\n==== Interval timer (TIMER at I/O +1Ah, INTE bit 2, IPR bit 9 polled, the IRQ masked at the PIC)\n");
	imr = (u8)inp(imr_port);
	outp(imr_port,imr | (1u << (irq_line & 7)));
	for (i=0;i < sizeof(tv)/sizeof(tv[0]);i++) {
		u32 t0,t,last = 0,cnt = 0,mn = 0xFFFFFFFFu,mx = 0,first = 0;
		outpw(io + 0x1A,tv[i]);
		outpd(io + R_IPR,0x00000200u);
		outpd(io + R_INTE,0x00000004u);
		t0 = wc();
		do {
			t = (wc() - t0) & 0xFFFFFu;
			if (inpd(io + R_IPR) & 0x00000200u) {
				outpd(io + R_IPR,0x00000200u);
				if (cnt == 0) first = t;
				else { const u32 d = t - last; if (d < mn) mn = d; if (d > mx) mx = d; }
				last = t; cnt++;
			}
		} while (t < 48000u);
		outpd(io + R_INTE,0);
		outpd(io + R_IPR,0x00000200u);
		lg("  TIMER %4u: %u interrupts in 48000 samples, first at %u, intervals %u-%u, TIMER reads %04X\n",
			tv[i],cnt,first,cnt > 1 ? mn : 0,mx,inpw(io + 0x1A));
	}
	outp(imr_port,imr);

	lg("\n==== Wall clock against the BIOS tick (18.2065 Hz)\n");
	{
		volatile u32 *tick = (volatile u32 *)0x46Cu;
		u32 t,wa,wb,w,prev,acc = 0,raw[8];
		t = *tick; while (*tick == t) ;
		wa = inpd(io + R_WC); prev = (wa >> 6) & 0xFFFFFu;
		t = *tick;
		while (((*tick - t) & 0xFFFFFFu) < 37u) {
			w = (inpd(io + R_WC) >> 6) & 0xFFFFFu;
			acc += (w - prev) & 0xFFFFFu; prev = w;
		}
		wb = inpd(io + R_WC);
		lg("  37 ticks (2.0322 s): %u samples = %.1f Hz; WC before %08X after %08X\n",acc,acc / (37.0 / 18.2065),wa,wb);
		for (t=0;t < 8;t++) raw[t] = inpd(io + R_WC);
		lg("  WC read back to back:"); for (t=0;t < 8;t++) lg(" %08X",raw[t]); lg("\n");
	}
}

/* ---- the card's registers: PCI configuration, AC'97 ---- */
static void dump_regs(void) {
	unsigned i;
	lg("\nPCI configuration 00h-3Fh:");
	for (i=0;i < 0x40;i += 4) { if ((i % 16) == 0) lg("\n "); lg(" %08X",pci_rd(pb,pd,pf,(int)i)); }
	lg("\nAC'97 registers 00h-7Eh:");
	for (i=0;i < 0x80;i += 2) { if ((i % 16) == 0) lg("\n  %02X:",i); lg(" %04X",ac97_rd(i)); }
	lg("\n");
}

/* ---- main ---- */
static int emm_present(void) {
	const u16 off = *(u16 *)0x19Cu,seg = *(u16 *)0x19Eu;
	const char *name = (const char *)(((u32)seg << 4) + 0x0Au);
	(void)off;
	if (seg == 0) return 0;
	return memcmp(name,"EMMXXXX0",8) == 0 || memcmp(name,"EMMQXXX0",8) == 0;
}

int main(int argc,char **argv) {
	int force = 0,a,i,sel = 0;
	enum { T_DSP = 1, T_TIMER = 2, T_VOICE = 4, T_CACHE = 8, T_SERR = 16, T_DSP2 = 32, T_VOICE2 = 64, T_DSP3 = 128, T_VOICE3 = 256, T_V5ONLY = 512,
		T_TANK = 1024, T_NOISE = 2048, T_ENV = 4096, T_CAP = 8192, T_ENV2 = 16384, T_SIX = T_TANK | T_NOISE | T_ENV | T_CAP | T_ENV2 };
	static u32 saved_tram[0x140];
	u32 hcfg0,inte0,cmd0,dbg0,ptb0,tcb0,tcbs0,v;
	u16 ac_master,ac_pcm;
	union REGS r;

	for (a=1;a < argc;a++) {
		if (!stricmp(argv[a],"/force")) force = 1;
		else if (!stricmp(argv[a],"/dsp")) sel |= T_DSP;
		else if (!stricmp(argv[a],"/timer")) sel |= T_TIMER;
		else if (!stricmp(argv[a],"/voice")) sel |= T_VOICE;
		else if (!stricmp(argv[a],"/cache")) sel |= T_CACHE;
		else if (!stricmp(argv[a],"/serr")) sel |= T_SERR;
		else if (!stricmp(argv[a],"/dsp2")) sel |= T_DSP2;
		else if (!stricmp(argv[a],"/voice2")) sel |= T_VOICE2;
		else if (!stricmp(argv[a],"/dsp3")) sel |= T_DSP3;
		else if (!stricmp(argv[a],"/voice3")) sel |= T_VOICE3;
		else if (!stricmp(argv[a],"/cache5")) sel |= T_CACHE | T_V5ONLY;
		else if (!stricmp(argv[a],"/tank")) sel |= T_TANK;
		else if (!stricmp(argv[a],"/noise")) sel |= T_NOISE;
		else if (!stricmp(argv[a],"/env")) sel |= T_ENV;
		else if (!stricmp(argv[a],"/cap")) sel |= T_CAP;
		else if (!stricmp(argv[a],"/env2")) sel |= T_ENV2;
		else if (!stricmp(argv[a],"/all")) sel |= T_DSP | T_TIMER | T_VOICE | T_CACHE | T_SERR | T_DSP2 | T_VOICE2 | T_DSP3 | T_VOICE3 | T_SIX;
		else { printf("SLPROBE [/dsp] [/timer] [/voice] [/cache] [/serr] [/dsp2] [/voice2] [/dsp3] [/voice3] [/cache5] [/tank] [/noise] [/env] [/env2] [/cap] [/all] [/force]\n(none named: /tank /noise /env /env2 /cap)\n"); return 1; }
	}
	if (sel == 0) sel = T_SIX;
	logf = fopen("SLPROBE.LOG","w");
	lg("SLPROBE: SB Live! (EMU10K1) probe for DOSBox-X, version 6c\n");

	memset(&r,0,sizeof(r)); r.w.ax = 0x1600; int386(0x2F,&r,&r);
	if ((r.h.al & 0x7F) != 0) { lg("Windows is running: run this in plain DOS.\n"); return 1; }
	if (emm_present() && !force) {
		lg("An EMM driver (EMM386) is loaded: the card needs physical addresses, run without it (or /force).\n");
		return 1;
	}

	for (pb=0;pb < 256;pb++) for (pd=0;pd < 32;pd++) for (pf=0;pf < 8;pf++) {
		v = pci_rd(pb,pd,pf,0);
		if (v == 0x00021102u) goto found;
		if (pf == 0 && v == 0xFFFFFFFFu) break;
		if (pf == 0 && !(pci_rd(pb,pd,pf,0x0C) & 0x00800000u)) break;
	}
	lg("No EMU10K1 (1102h:0002h) on the PCI bus.\n");
	return 1;
found:
	io = pci_rd(pb,pd,pf,0x10) & 0xFFE0u;
	irq_line = pci_rd(pb,pd,pf,0x3C) & 0xFF;
	cmd0 = pci_rd(pb,pd,pf,0x04);
	lg("EMU10K1 at %d:%d.%d, revision %02Xh, subsystem %08X, I/O %04Xh, IRQ %d, command/status %08X\n",
		pb,pd,pf,pci_rd(pb,pd,pf,0x08) & 0xFF,pci_rd(pb,pd,pf,0x2C),io,irq_line,cmd0);
	hcfg0 = inpd(io + R_HCFG); inte0 = inpd(io + R_INTE); dbg0 = rd(DBG,0);
	ptb0 = rd(PTB,0); tcb0 = rd(TCB,0); tcbs0 = rd(TCBS,0);
	lg("HCFG %08X INTE %08X IPR %08X DBG %08X WC %08X PTB %08X TCB %08X TCBS %08X\n",hcfg0,inte0,inpd(io + R_IPR),dbg0,inpd(io + R_WC),ptb0,tcb0,tcbs0);
	if ((inte0 & 0xFFE00000u) && !force) {
		lg("INTE has the legacy capture on (SBEINIT loaded?): boot without it (or /force).\n");
		return 1;
	}
	{
		u32 sum = 0;
		for (i=0;i < 1024;i++) { saved_code[i] = rd(MICROCODE + i,0); sum = sum * 31u + saved_code[i]; }
		for (i=0;i < 256;i++) saved_gpr[i] = rd(0x100 + i,0);
		for (i=0;i < 0xA0;i++) { saved_tram[i] = rd(0x200 + i,0); saved_tram[0xA0 + i] = rd(0x300 + i,0); }
		lg("DSP program checksum %08X, first instructions %08X %08X %08X %08X\n",sum,saved_code[0],saved_code[1],saved_code[2],saved_code[3]);
	}
	ac_master = ac97_rd(0x02); ac_pcm = ac97_rd(0x18);
	lg("AC'97: vendor %04X%04X, master %04X, PCM out %04X\n",ac97_rd(0x7C),ac97_rd(0x7E),ac_master,ac_pcm);

	dump_regs();

	if (sel & (T_DSP | T_TIMER | T_VOICE | T_CACHE | T_DSP2 | T_VOICE2 | T_DSP3 | T_VOICE3 | T_SIX)) {
		/* memory: the page table (16 KB), a silent page, 4 pages of sound memory, the capture buffer, 4 KB aligned */
		u32 base = dos_alloc(16384u + 4096u + SND_BYTES + CAP_BYTES + 4096u);
		if (base == 0) { lg("Not enough DOS memory.\n"); goto restore; }
		base = (base + 4095u) & ~4095u;
		mem_ptb = base; mem_silent = mem_ptb + 16384u; mem_snd = mem_silent + 4096u; mem_cap = mem_snd + SND_BYTES;
		memset((void *)mem_silent,0,4096);
		for (i=0;i < 4096;i++) {
			const u32 page = (i < (int)(SND_BYTES / 4096u)) ? mem_snd + (u32)i * 4096u : mem_silent;
			((u32 *)mem_ptb)[i] = (page << 1) | (u32)i;
		}
		lg("\nMemory: page table %05Xh, silent page %05Xh, sound memory %05Xh, capture %05Xh\n",mem_ptb,mem_silent,mem_snd,mem_cap);
		if (sel & (T_TANK | T_CAP)) {
			u32 b2 = dos_alloc(32768u + 8192u + 4096u + 4096u);
			if (b2 != 0) {
				b2 = (b2 + 4095u) & ~4095u;
				mem_ext = b2; mem_adc = b2 + 32768u; mem_mic = mem_adc + 8192u;
				lg("Memory: external tank %05Xh, ADC capture %05Xh, microphone capture %05Xh\n",mem_ext,mem_adc,mem_mic);
			}
		}

		pci_wr(pb,pd,pf,0x04,(cmd0 & 0xFFFFu) | 0x0005u);	/* I/O and bus master */
		ac97_wr(0x02,ac_master | 0x8000u); ac97_wr(0x18,ac_pcm | 0x8000u);	/* quiet */
		outpd(io + R_HCFG,0x00000008u | 0x00000004u | 0x00000002u);	/* lock the caches while setting up */
		outpd(io + R_INTE,0);
		wr(MICBS,0,0); wr(MICBA,0,0); wr(FXBS,0,0); wr(FXBA,0,0); wr(ADCBS,0,0); wr(ADCBA,0,0);
		wr(CLIEL,0,0); wr(CLIEH,0,0); wr(SOLEL,0,0); wr(SOLEH,0,0); wr(HLIEL,0,0); wr(HLIEH,0,0);
		for (i=0;i < 64;i++) voice_reset((unsigned)i);
		wr(PTB,0,mem_ptb); wr(TCB,0,0); wr(TCBS,0,0);
		for (i=0;i < 64;i++) { wr(MAPA,(unsigned)i,(mem_silent << 1) | 0xFFFu); wr(MAPB,(unsigned)i,(mem_silent << 1) | 0xFFFu); }
		dsp_load();
		outpd(io + R_HCFG,0x00000004u | 0x00000010u | 0x00000001u);	/* tank cache locked, automute, audio on */
		if (!wc_wait(480u)) { lg("The wall clock (WC) does not run: no sample clock, the cache tests cannot run.\n"); goto restore; }
		lg("HCFG now %08X, WC %08X; the DSP program reads back %08X %08X\n",inpd(io + R_HCFG),inpd(io + R_WC),rd(MICROCODE,0),rd(MICROCODE + 1,0));

		if (sel & T_DSP) dsp_test();
		if (sel & T_TIMER) timer_test();
		if (sel & T_VOICE) voice_test();
		if (sel & T_DSP2) dsp2_test();
		if (sel & T_VOICE2) voice2_test();
		if (sel & T_DSP3) dsp3_test();
		if (sel & T_VOICE3) voice3_test();
		if (sel & T_NOISE) { dsp4_test(); noise_test(); }
		if (sel & T_TANK) tank_test();
		if (sel & T_ENV) env_test();
		if (sel & T_CAP) cap_test();
		if (sel & T_ENV2) env2_test();
		if (sel & T_CACHE) {
			recs = (rec_t *)malloc(sizeof(rec_t) * MAXREC);
			if (recs == NULL) { lg("Out of memory.\n"); goto restore; }
			for (i=0;i < (int)(sizeof(variants) / sizeof(variants[0]));i++) {
				if (!(sel & T_V5ONLY) || i >= 10) run_variant(&variants[i]);
				voice_reset(0); voice_reset(1);
			}
		}
	}
	/* last: the riskiest (NMI) */
	if (sel & T_SERR) serr_test();

restore:
	lg("\nRestoring the card.\n");
	voice_reset(0);
	wr(FXBS,0,0); wr(FXWC,0,0);
	wr(DBG,0,0x8000);
	for (i=0;i < 1024;i++) wr(MICROCODE + i,0,saved_code[i]);
	for (i=0;i < 256;i++) wr(0x100 + i,0,saved_gpr[i]);
	for (i=0;i < 0xA0;i++) { wr(0x200 + i,0,saved_tram[i]); wr(0x300 + i,0,saved_tram[0xA0 + i]); }
	wr(ADCCR,0,0); wr(ADCBS,0,0); wr(MICBS,0,0);
	wr(DBG,0,dbg0);
	wr(PTB,0,ptb0); wr(TCB,0,tcb0); wr(TCBS,0,tcbs0);
	ac97_wr(0x02,ac_master); ac97_wr(0x18,ac_pcm);
	outpd(io + R_INTE,inte0);
	outpd(io + R_HCFG,hcfg0 & 0x001FFFFFu);
	pci_wr(pb,pd,pf,0x04,cmd0 & 0xFFFFu);
	lg("Done.\n");
	if (logf) fclose(logf);
	return 0;
}
