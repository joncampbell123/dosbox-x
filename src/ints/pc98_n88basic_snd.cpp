/*
 *  PC-98 N88-BASIC(86) emulation: the BASIC sound extension of the PC-9801-26K sound board
 *  ROM (PLAY, VOICE, ON PLAY) and the sound BIOS player it drives
 *
 *  Written from an analysis of the ROM's behaviour (N88-BASIC.md, "Sound extension"); no ROM
 *  code or data is copied. The player works like the ROM's INT D2h BIOS: per channel byte
 *  code queues, played from the OPN timer A (tempo ticks, 192 per whole note) and timer B
 *  (software LFO), writing the YM2203 registers at ports 188h/18Ah. The timers are modelled
 *  with PIC events from the timer registers the player writes, so no guest interrupt is used.
 *  If the board's ROM is mapped at CC000h (SOUND.ROM) the voice records and the frequency
 *  tables are read from it, otherwise built-in substitutes are used.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include <math.h>
#include <string.h>

#include <deque>

#include "pc98_n88basic.h"
#include "inout.h"
#include "pic.h"

namespace n88 {

/* ===================================================================================== */
/* the sound ROM                                                                          */

enum : PhysPt { SROM = 0xCC000 };
enum : uint16_t {
	SROM_SEG = 0xCC00,
	SROM_VOICEPTR = 0x1D64,		/* 82 words: offsets of the voice records */
	SROM_VOICES = 0x1E0A,		/* 51-byte voice records */
	SROM_VOICES_END = 0x2BC9,
	SROM_SSGTAB = 0x3E94,		/* SSG tone periods, a word per note number */
	SROM_FNUMTAB = 0x3F64		/* FM F-numbers, 12 words (C .. B) */
};
enum : unsigned int { NVOICES = 82, NCH = 6 };

static bool rom_ok = false;

/* the ROM is usable if its INT D2h header is there and the voice pointers make sense */
static bool rom_check(void) {
	if (mem_readw(SROM + 0x2E00) != 1 || mem_readw(SROM + 0x2E04) != 0xD2 || mem_readw(SROM + 0x2E06) != 8) return false;
	for (unsigned int n=0;n < NVOICES;n++) {
		const uint16_t p = mem_readw(SROM + SROM_VOICEPTR + 2 * n);
		if (p < SROM_VOICES || p + 51u > SROM_VOICES_END || (p - SROM_VOICES) % 51u != 0) return false;
	}
	return true;
}

/* built-in voice when there is no ROM: a plain two-carrier (algorithm 4) voice, in the record
 * format (parameters stored "inverted": larger is faster/louder) */
static uint8_t builtin_voice_byte(unsigned int i) {
	/* register values per row {channel value, op1, op2, op3, op4} */
	static const uint8_t ar[4] = { 31,31,31,31 }, dr[4] = { 10,8,12,6 }, sr[4] = { 0,3,0,3 };
	static const uint8_t rr[4] = { 7,7,7,7 }, sl[4] = { 2,3,2,3 }, tl[4] = { 35,0,40,0 };
	static const uint8_t mul[4] = { 1,1,3,1 };
	unsigned int p = (i <= 19) ? i : (i == 20 || i == 21) ? 99 : i - 1;	/* parameter number */
	if (p == 99) return 0;	/* LFO speed word: 0 = no LFO */
	const unsigned int row = p / 5,op = p % 5;
	if (op == 0) {
		if (row == 0) return (5 << 3) | 4;	/* FB 5, ALG 4 */
		if (row == 1) return 0x0F;		/* key on all operators */
		return 0;				/* LFO parameters */
	}
	const unsigned int k = op - 1;
	switch (row) {
		case 0: return (uint8_t)(31 - ar[k]);
		case 1: return (uint8_t)(31 - dr[k]);
		case 2: return (uint8_t)(31 - sr[k]);
		case 3: return (uint8_t)(15 - rr[k]);
		case 4: return (uint8_t)(15 - sl[k]);
		case 5: return (uint8_t)(127 - tl[k]);
		case 7: return mul[k];
		default: return 0;
	}
}

/* a byte of guest memory, with the built-in voice standing in for the ROM's voice records */
static uint8_t voice_src_byte(uint16_t seg,uint16_t off) {
	if (seg == SROM_SEG && !rom_ok && off >= SROM_VOICES && off < SROM_VOICES_END)
		return builtin_voice_byte((unsigned int)(off - SROM_VOICES) % 51u);
	return mem_readb(((PhysPt)seg << 4) + off);
}

/* voice n's record offset in the ROM */
static uint16_t rom_voice_ptr(unsigned int n) {
	if (rom_ok) return mem_readw(SROM + SROM_VOICEPTR + 2 * n);
	return (uint16_t)(SROM_VOICES + 51u * (n % 69u));
}

static uint16_t fnum_table(unsigned int k) {
	if (rom_ok) return mem_readw(SROM + SROM_FNUMTAB + 2 * k);
	/* F-number for block 4: f * 2^20 * 72 / 3.9936 MHz / 2^3, O4 A = 220 Hz */
	const double f = 220.0 * pow(2.0,((double)(36 + k) - 45.0) / 12.0);
	return (uint16_t)floor(f * 1048576.0 * 72.0 / 3993600.0 / 4.0 + 0.5);
}

static uint16_t ssg_table(unsigned int n) {
	if (rom_ok) return mem_readw(SROM + SROM_SSGTAB + 2 * n);
	if (n >= 12) return (uint16_t)(ssg_table(n - 12) >> 1);
	const double f = 220.0 * pow(2.0,((double)n - 45.0) / 12.0);
	return (uint16_t)floor(4000000.0 / 64.0 / f);
}

/* ===================================================================================== */
/* the sound BIOS (INT D2h)                                                              */

struct Chan {
	std::deque<uint8_t> q;		/* queued byte code */
	uint16_t size = 0;		/* ring size (0 = not allocated) */
	uint16_t thr = 0;		/* callback threshold, bit 15 = enabled */
	uint8_t note = 0;
	uint8_t deflen = 0x30;		/* default length in ticks */
	uint8_t q8 = 6;			/* gate q 0-7 */
	uint8_t busy = 0;		/* FFh while data is queued or a note sounds */
	uint8_t state = 0;		/* 0 fetch, FFh keyed on, 7Fh keyed off / rest */
	uint8_t cnt = 0;		/* tick counter in the note */
	uint8_t len = 0;		/* note length in ticks */
	uint8_t gate = 0;		/* tick of the key off */
	uint8_t lfo = 0;		/* bit 7 on; bits 0-1 phase: 3 restart, 1 delay, 2 run */
	uint16_t lfocnt = 0;
	int16_t pm = 0;			/* PM depth */
	uint16_t base = 0;		/* frequency register value of the note */
	uint8_t active = 0;		/* FFh = has been given data */
};

static struct Bios {
	Chan ch[NCH];
	uint8_t store[NCH][0x34];	/* voice parameters per channel */
	uint8_t shadow[0x93];		/* OPN registers 20h-B2h */
	uint8_t ssgvol[3];		/* SSG volume registers as last set */
	uint8_t mixer = 0;		/* reg 07h after the last SSG key on */
	int16_t lfoacc[8];
	int16_t lfodir[8];
	uint8_t tempo = 120;
	uint16_t seed = 0x037D;
	uint16_t lfo_period = 0,lfo_phase = 0;
	uint8_t pause = 0;
	uint8_t divn = 1,divcnt = 0;
	uint16_t lfoclock = 0;
	uint16_t activity = 0;
	uint8_t status = 0;
	bool inited = false;
} B;

static void (*bios_callback)(unsigned int ch) = NULL;

/* ---- OPN access ---- */

enum : uint16_t { OPN_ADDR = 0x188, OPN_DATA = 0x18A };

static void timers_from_reg27(uint8_t old,uint8_t v);

/* write without the shadow */
static void opn_raw(uint8_t reg,uint8_t v) {
	IO_WriteB(OPN_ADDR,reg);
	/* the player's timers are PIC events: keep the chip's own timer interrupts off */
	IO_WriteB(OPN_DATA,reg == 0x27 ? (uint8_t)(v & 0xF3) : v);
}

static uint8_t opn_chip_read(uint8_t reg) {
	IO_WriteB(OPN_ADDR,reg);
	return IO_ReadB(OPN_DATA);
}

/* write and keep the shadows (CEE0:0CFA) */
static void opn_w(uint8_t reg,uint8_t v) {
	uint8_t old27 = 0;
	if (reg == 0x27) old27 = B.shadow[0x27 - 0x20];
	opn_raw(reg,v);
	if (reg >= 0x08 && reg <= 0x0A) B.ssgvol[reg - 8] = v;
	else if (reg >= 0x20 && reg < 0xB3) {
		B.shadow[reg - 0x20] = v;
		if (reg == 0x28 && (v & 3) != 3) B.store[v & 3][0x32] = v;
		if (reg == 0x27) timers_from_reg27(old27,v);
	}
}

/* registers up to 20h from the chip, the others from the shadow (CEE0:0D44) */
static uint8_t opn_r(uint8_t reg) {
	if (reg <= 0x20) return opn_chip_read(reg);
	return reg < 0xB3 ? B.shadow[reg - 0x20] : 0;
}

/* ---- voice parameters ---- */

/* store offset of parameter i (p20 is a word) */
static unsigned int poff(unsigned int i) { return i > 20 ? i + 1 : i; }

/* "inverted" parameters: register = max - value */
static uint8_t pinv(unsigned int off) {
	if (off >= 1 && off <= 4) return 0x1F;
	if (off >= 6 && off <= 9) return 0x1F;
	if (off >= 11 && off <= 14) return 0x1F;
	if (off >= 16 && off <= 19) return 0x0F;
	if (off >= 22 && off <= 25) return 0x0F;
	if (off >= 27 && off <= 30) return 0x7F;
	return 0;
}

/* parameter i of channel c, as a register value or raw (CEE0:0D94/0D9D) */
static uint16_t param(unsigned int c,unsigned int i,bool raw = false) {
	if (i > 0x32) return (uint16_t)i;
	const unsigned int o = poff(i);
	if (o == 20) return (uint16_t)(B.store[c][20] | (B.store[c][21] << 8));
	const uint8_t v = B.store[c][o];
	const uint8_t inv = pinv(o);
	if (inv != 0 && !raw) return (uint8_t)(inv - v);
	return v;
}

static const uint8_t opoff[4] = { 0x0,0x8,0x4,0xC };	/* operator 1-4 -> register offset */

/* all voice registers of FM channel c (CEE0:0F72) */
static void voice_write(unsigned int c) {
	if (c >= 3) return;
	opn_w((uint8_t)(0xB0 + c),(uint8_t)param(c,0));
	for (unsigned int k=4;k >= 1;k--)
		opn_w((uint8_t)(0x50 + opoff[k - 1] + c),(uint8_t)((param(c,30 + k) << 6) | param(c,k)));
	for (unsigned int k=4;k >= 1;k--) opn_w((uint8_t)(0x60 + opoff[k - 1] + c),(uint8_t)param(c,5 + k));
	for (unsigned int k=4;k >= 1;k--) opn_w((uint8_t)(0x70 + opoff[k - 1] + c),(uint8_t)param(c,10 + k));
	for (unsigned int k=4;k >= 1;k--)
		opn_w((uint8_t)(0x80 + opoff[k - 1] + c),(uint8_t)((param(c,20 + k) << 4) | param(c,15 + k)));
	for (unsigned int k=4;k >= 1;k--) opn_w((uint8_t)(0x40 + opoff[k - 1] + c),(uint8_t)param(c,25 + k));
	for (unsigned int k=4;k >= 1;k--)
		opn_w((uint8_t)(0x30 + opoff[k - 1] + c),(uint8_t)((param(c,40 + k) << 4) | param(c,35 + k)));
}

/* PM depth = p25 * p35 (CEE0:09EF) */
static void pm_update(unsigned int c) {
	B.ch[c].pm = (int16_t)((int8_t)param(c,25) * (int8_t)param(c,35));
}

/* set parameter i (CEE0:0D5D) */
static void param_set(unsigned int c,unsigned int i,uint16_t v) {
	if (i > 0x32) return;
	const unsigned int o = poff(i);
	if (o == 20) { B.store[c][20] = (uint8_t)v; B.store[c][21] = (uint8_t)(v >> 8); }
	else B.store[c][o] = (uint8_t)v;
	voice_write(c);
	pm_update(c);
}

/* ---- keys ---- */

static void tl_max(unsigned int c) {
	if (c >= 3) return;
	for (unsigned int k=4;k >= 1;k--) opn_w((uint8_t)(0x40 + opoff[k - 1] + c),0x7F);
}

static void key_off(unsigned int c) {
	if (c < 3) {
		opn_w(0x28,(uint8_t)c);
		return;
	}
	opn_raw((uint8_t)(0x08 + c - 3),0);
	opn_w(0x07,(uint8_t)(opn_r(0x07) | (1u << (c - 3))));
}

static void key_on(unsigned int c) {
	if (c < 3) {
		opn_w(0x28,(uint8_t)(((param(c,5) & 0x0F) << 4) | c));
		/* the TLs again, op4 first */
		for (unsigned int k=4;k >= 1;k--) opn_w((uint8_t)(0x40 + opoff[k - 1] + c),(uint8_t)param(c,25 + k));
		return;
	}
	const uint8_t m = (uint8_t)(opn_r(0x07) & ~(1u << (c - 3)));
	opn_w(0x07,m);
	B.mixer = m;
	opn_raw((uint8_t)(0x08 + c - 3),B.ssgvol[c - 3]);
	opn_raw(0x0D,opn_chip_read(0x0D));	/* restart the envelope */
}

/* frequency register value of channel c (CEE0:0A17) */
static void freq_write(unsigned int c,uint16_t v) {
	if (c < 3) {
		opn_w((uint8_t)(0xA4 + c),(uint8_t)(v >> 8));
		opn_w((uint8_t)(0xA0 + c),(uint8_t)v);
	}
	else {
		opn_w((uint8_t)(2 * c - 6),(uint8_t)v);
		opn_w((uint8_t)(2 * c - 5),(uint8_t)(v >> 8));
	}
}

/* ---- timers (OPN timer A and B as PIC events) ---- */

static bool tmr_a_run = false,tmr_b_run = false;

static void irq_handler(uint8_t status);

static double timer_a_ms(void) {
	const unsigned int na = ((unsigned int)B.shadow[0x24 - 0x20] << 2) | (B.shadow[0x25 - 0x20] & 3);
	return 18.0 * (1024 - na) / 1000.0;
}

static double timer_b_ms(void) {
	return 288.0 * (256 - B.shadow[0x26 - 0x20]) / 1000.0;
}

static void timer_a_event(Bitu) {
	if (!tmr_a_run) return;
	PIC_AddEvent(timer_a_event,timer_a_ms());
	if (B.shadow[0x27 - 0x20] & 0x04) irq_handler(1);
}

static void timer_b_event(Bitu) {
	if (!tmr_b_run) return;
	PIC_AddEvent(timer_b_event,timer_b_ms());
	if (B.shadow[0x27 - 0x20] & 0x08) irq_handler(2);
}

static void timers_from_reg27(uint8_t old,uint8_t v) {
	if ((v & 1) && !(old & 1)) {
		tmr_a_run = true;
		PIC_RemoveEvents(timer_a_event);
		PIC_AddEvent(timer_a_event,timer_a_ms());
	}
	else if (!(v & 1) && (old & 1)) {
		tmr_a_run = false;
		PIC_RemoveEvents(timer_a_event);
	}
	if ((v & 2) && !(old & 2)) {
		tmr_b_run = true;
		PIC_RemoveEvents(timer_b_event);
		PIC_AddEvent(timer_b_event,timer_b_ms());
	}
	else if (!(v & 2) && (old & 2)) {
		tmr_b_run = false;
		PIC_RemoveEvents(timer_b_event);
	}
}

static void irq_enable(void) { opn_w(0x27,(uint8_t)((opn_r(0x27) & 0xC3) | 0x0C)); }
static void irq_disable(void) { opn_w(0x27,(uint8_t)(opn_r(0x27) & 0xF3)); }
static void flags_reset(uint8_t f) { opn_w(0x27,(uint8_t)((opn_r(0x27) & 0xCF) | (f << 4))); }

/* tempo: timer A divided by n so that 192 ticks are a whole note (CEE0:0410, 09A8) */
static void set_tempo(uint8_t t) {
	B.tempo = t;
	opn_w(0x27,(uint8_t)(opn_r(0x27) & 0xFE));
	uint16_t bx = 0x400;
	unsigned int n = 0;
	while ((int16_t)bx >= 0x400) {
		n++;
		const uint16_t tn = (uint16_t)((t * n) & 0xFFFF);
		bx = (uint16_t)(8u * (0x21EDu / (tn ? tn : 1)));
	}
	const uint16_t na = (uint16_t)(0x400 - bx);
	B.divn = (uint8_t)n;
	opn_w(0x24,(uint8_t)(na >> 2));
	opn_w(0x25,(uint8_t)(na & 3));
	opn_w(0x27,(uint8_t)(opn_r(0x27) | 0x01));
	B.divcnt = 0;
}

/* ---- the byte code ---- */

static bool fetch(unsigned int c,uint8_t &v) {
	Chan &h = B.ch[c];
	if (h.size == 0 || h.q.empty()) return false;
	v = h.q.front();
	h.q.pop_front();
	return true;
}

static void note_start(unsigned int c,uint8_t n,uint8_t l);
static void lfo_on(unsigned int c);
static void voice_load(unsigned int c,uint16_t seg,uint16_t off,uint8_t fmt);
static void set_volume(unsigned int c,uint8_t level);
static void bios_reg_write(uint8_t reg,uint8_t v);

/* execute one command (CEE0:0059) */
static void exec_command(unsigned int c) {
	Chan &h = B.ch[c];
	uint8_t op,a,b,d,e,f;
	if (!fetch(c,op)) return;
	if (op <= 0x80) {
		if (!fetch(c,a)) return;
		note_start(c,op,a);
		return;
	}
	switch (op) {
		case 0x81: if (!fetch(c,a) || !fetch(c,b)) return; bios_reg_write(a,b); break;
		case 0x82: if (!fetch(c,a)) return; if (a <= 7) h.q8 = a; break;
		case 0x83: if (!fetch(c,a)) return; h.deflen = a; break;
		case 0x84: if (!fetch(c,a)) return; set_tempo(a); break;
		case 0x85:
			if (!fetch(c,f) || !fetch(c,a) || !fetch(c,b) || !fetch(c,d) || !fetch(c,e)) return;
			voice_load(c,(uint16_t)(d | (e << 8)),(uint16_t)(a | (b << 8)),f);
			break;
		case 0x86:
			if (!fetch(c,a) || !fetch(c,b) || !fetch(c,d)) return;
			param_set(c,a,(uint16_t)(b | (d << 8)));
			lfo_on(c);
			break;
		case 0x87: lfo_on(c); break;
		case 0x88: h.lfo &= 0x7F; break;
		case 0x89: {
			if (!fetch(c,a)) return;
			const uint8_t l = a ? a : h.deflen;
			h.len = l; h.gate = l; h.state = 0xFF; h.cnt = 0; h.lfo |= 3;
			break;
		}
		case 0x8A: if (!fetch(c,a)) return; set_volume(c,a); break;
		default: break;
	}
}

/* BIOS AH=13h (CEE0:0439) */
static void note_start(unsigned int c,uint8_t n,uint8_t l) {
	if (n > 0x80) return;
	Chan &h = B.ch[c];
	key_off(c);
	h.note = n;
	if (l == 0) l = h.deflen;
	h.len = l;
	if (n == 0x80) {
		h.state = 0x7F;
		h.cnt = 0;
		return;
	}
	if (c < 3) {
		const uint16_t f = fnum_table(n % 12u);
		const uint16_t v = (uint16_t)(f | ((uint16_t)(uint8_t)((n / 12u) << 3) << 8));
		opn_w((uint8_t)(0xA4 + c),(uint8_t)(v >> 8));
		opn_w((uint8_t)(0xA0 + c),(uint8_t)v);
		h.base = v;
	}
	else {
		const uint16_t p = ssg_table(n);
		opn_w((uint8_t)(2 * (c - 3)),(uint8_t)p);
		opn_w((uint8_t)(2 * (c - 3) + 1),(uint8_t)(p >> 8));
		h.base = p;
	}
	h.gate = (uint8_t)(((unsigned int)h.len * (h.q8 + 1u)) / 8u);
	h.cnt = 0;
	key_on(c);
	h.state = 0xFF;
	h.lfo |= 3;
}

/* BIOS AH=11h: reg 27h only takes bits 7-6 */
static void bios_reg_write(uint8_t reg,uint8_t v) {
	if (reg == 0x27) v = (uint8_t)((v & 0xC0) | (opn_r(0x27) & 0x3F));
	opn_w(reg,v);
}

static void lfo_on(unsigned int c) {
	B.ch[c].lfo |= 0x83;
	pm_update(c);
}

/* BIOS AH=16h (CEE0:0509): format 0 = 50 words (user array), else the ROM's byte record */
static void voice_load(unsigned int c,uint16_t seg,uint16_t off,uint8_t fmt) {
	key_off(c);
	if (c >= 3) return;
	unsigned int o = 0;
	for (unsigned int i=0;i < 50;i++) {
		if (fmt == 0) {
			const uint8_t lo = voice_src_byte(seg,(uint16_t)(off + 2 * i));
			const uint8_t hi = voice_src_byte(seg,(uint16_t)(off + 2 * i + 1));
			B.store[c][o++] = lo;
			if (i == 20) B.store[c][o++] = hi;
		}
		else {
			B.store[c][o++] = voice_src_byte(seg,off++);
			if (i == 20) B.store[c][o++] = voice_src_byte(seg,off++);
		}
	}
	voice_write(c);
	lfo_on(c);
}

/* BIOS AH=1Fh (CEE0:061F): the carriers' TL parameter */
static void set_volume(unsigned int c,uint8_t level) {
	if (c >= 3) return;
	const uint8_t alg = (uint8_t)(param(c,0) & 7);
	unsigned int n = (alg < 4) ? 1 : (alg == 4) ? 2 : (alg == 7) ? 4 : 3;
	unsigned int op = 3;
	while (n-- > 0) {
		const unsigned int k = (op == 2) ? 1 : (op == 1) ? 2 : op;
		param_set(c,26 + k,level);
		op--;
	}
}

/* ---- the timer interrupt (CEE0:067A) ---- */

static void tick(void);
static void lfo_tick(void);

static void irq_exit(void) {
	if (B.pause == 0xFF || (B.activity == 0 && B.status != 2)) {
		irq_disable();
		flags_reset(3);
		/* the ROM's TL reset here uses its current-channel variable, which the channel
		 * loops have left at 6: only the key offs happen */
		for (unsigned int c=0;c < NCH;c++) key_off(c);
	}
}

static void irq_handler(uint8_t status) {
	irq_disable();
	B.status = status;
	flags_reset(status);
	irq_enable();
	if (status & 1) tick();
	else if (status & 2) lfo_tick();
	irq_exit();
}

static void tick(void) {
	if (B.divcnt != 0) {
		if (--B.divcnt != 0) { B.activity = 0x7FFF; return; }
	}
	B.divcnt = B.divn;
	B.activity = 0;
	for (unsigned int c=0;c < NCH;c++) {
		Chan &h = B.ch[c];
		if (h.active == 0xFF) {
			for (;;) {
				if (h.state != 0) {
					/* sounding */
					if (h.cnt >= h.gate && h.state != 0x7F) { h.state = 0x7F; key_off(c); }
					if (h.cnt < h.len) { h.cnt++; break; }
					h.state = 0;
					key_off(c);
					h.lfo |= 3;
					h.cnt = 0;
					if (!h.q.empty()) continue;
					h.busy = 0;
					h.active = 0;
					break;
				}
				exec_command(c);
				if ((h.thr & 0x8000) && (int16_t)(h.thr & 0x7FFF) >= (int16_t)h.q.size() && bios_callback != NULL)
					bios_callback(c);
				if (!h.q.empty()) continue;
				if (h.state == 0) h.busy = 0;
				break;
			}
		}
		B.activity = (uint16_t)(B.activity + (uint16_t)(h.q.size() | h.state));
	}
}

/* ---- LFO (timer B, CEE0:07F3) ---- */

/* accumulator step: returns true when the sign changed (the step is then undone) */
static bool lfo_step(unsigned int c,int16_t &out) {
	const int16_t speed = (int16_t)param(c,20);
	const int16_t step = (int16_t)(speed * B.lfodir[c]);
	const int16_t old = B.lfoacc[c];
	B.lfoacc[c] = (int16_t)(B.lfoacc[c] + step);
	if (((old ^ B.lfoacc[c]) & 0x8000) == 0) { out = B.lfoacc[c]; return false; }
	B.lfoacc[c] = (int16_t)(B.lfoacc[c] - step);
	out = B.lfoacc[c];
	return true;
}

static int16_t lfo_wave(unsigned int c,uint8_t wave) {
	int16_t v = 0;
	switch (wave) {
		case 0:	/* sawtooth */
			if (lfo_step(c,v)) B.lfoacc[c] = (int16_t)-B.lfoacc[c];
			return v;
		case 1: {	/* square */
			const uint16_t q = (uint16_t)(B.lfo_phase / (B.lfo_period ? B.lfo_period : 1));
			B.lfoacc[c] = (q & 1) ? (int16_t)-0x8000 : 0x7FFF;
			return B.lfoacc[c];
		}
		case 2: {	/* triangle, at half the period */
			B.lfo_period >>= 1;
			if (lfo_step(c,v)) B.lfodir[c] = (int16_t)-B.lfodir[c];
			B.lfo_period = (uint16_t)(B.lfo_period << 1);
			return v;
		}
		case 3: {	/* sample and hold */
			const int16_t d = (int16_t)(B.lfo_period | 1);
			const int16_t r = (int16_t)((int16_t)B.lfo_phase % d);
			if (r == 0) {
				const int32_t p = (int32_t)(int16_t)B.seed * 0x383;
				B.seed = (uint16_t)(int16_t)(p % 0x7FFF);
			}
			return (int16_t)B.seed;
		}
		case 4:	/* decay to 0 */
			lfo_step(c,v);
			if (v < 0) { B.lfodir[c] = 0; v = 0; }
			return v;
		case 5:	/* rise and fall to 0 */
			if (lfo_step(c,v)) B.lfodir[c] = (int16_t)-B.lfodir[c];
			if (B.lfodir[c] == -1 && v <= 0) { B.lfodir[c] = 0; v = 0; }
			return v;
	}
	return 0;
}

/* AM on the operators' TL (CEE0:0A47) */
static void lfo_am(unsigned int c,int16_t v) {
	const int8_t depth = (int8_t)param(c,30);
	for (unsigned int k=0;k < 4;k++) {
		const int8_t ams = (int8_t)(param(c,46 + k) & 0x0F);
		const int16_t p = (int16_t)(ams * depth);
		const uint8_t s = (uint8_t)(int8_t)(p / 15);
		const int16_t m = (int16_t)(((int32_t)s * v) / 0x7FFF);
		const int8_t tl = (int8_t)param(c,26 + k);
		const int16_t t = (int16_t)((int8_t)m * tl);
		const uint8_t r = (uint8_t)((int8_t)(t / 0x7F) + (uint8_t)tl);
		opn_w((uint8_t)(0x40 + opoff[k] + c),r);
	}
}

static void lfo_tick(void) {
	for (unsigned int c=0;c < NCH;c++) {
		Chan &h = B.ch[c];
		bool count = true;
		if (!(h.lfo & 0x80)) goto next;
		if (h.state == 0 || param(c,20) == 0) { h.lfo |= 3; goto next; }
		switch (h.lfo & 3) {
			case 3: {	/* restart */
				const uint8_t d = (uint8_t)(param(c,15) - 1);
				h.lfo = (uint8_t)((h.lfo & 0xFC) | 1);
				if (d == 0) goto start;
				if (d == 0xFF) {
					h.lfocnt = B.lfoclock;
					B.lfoacc[c] = (int16_t)B.lfoclock;
					h.lfo = (uint8_t)((h.lfo & 0xFC) | 2);
					goto run;
				}
				h.lfocnt = (uint16_t)(d << 2);
				goto next;
			}
			case 1: {	/* delay: the low byte counts down */
				const uint8_t lo = (uint8_t)(h.lfocnt - 1);
				h.lfocnt = (uint16_t)((h.lfocnt & 0xFF00) | lo);
				if (lo == 0) goto start;
				count = false;
				goto next;
			}
			case 2: goto run;
			default: goto next;
		}
	start:
		h.lfocnt = 0;
		if (param(c,10) == 4) { B.lfoacc[c] = 0x7FFF; B.lfodir[c] = -1; }
		else { B.lfoacc[c] = 0; B.lfodir[c] = 1; }
		h.lfo = (uint8_t)((h.lfo & 0xFC) | 2);
	run: {
			B.lfo_phase = h.lfocnt;
			const uint16_t sp = param(c,20);
			B.lfo_period = (uint16_t)(0xFFFFu / (sp ? sp : 1));
			const uint8_t wave = (uint8_t)param(c,10);
			if (wave > 5) goto next;
			const int16_t v = lfo_wave(c,wave);
			if (h.pm != 0) {
				const int16_t a = (int16_t)(((int32_t)v * h.pm) / 0x7FFF);
				const int16_t b = (int16_t)(((int32_t)a * (int16_t)h.base) / 0x7FFF);
				freq_write(c,(uint16_t)(b + h.base));
			}
			if (c < 3) lfo_am(c,v);
		}
	next:
		if (count) h.lfocnt++;
	}
	B.lfoclock++;
}

/* ---- BIOS functions used by BASIC ---- */

/* AH=00h: full initialisation (CEE0:01D8); AH=02h with BL != 0 enters it after the
 * interrupt set-up (CEE0:01F1) */
static void bios_init(bool full = true) {
	if (full) {
		PIC_RemoveEvents(timer_a_event);
		PIC_RemoveEvents(timer_b_event);
		tmr_a_run = tmr_b_run = false;
		/* the board IRQ jumpers are read through SSG port A (no interrupt is used here) */
		opn_w(0x07,(uint8_t)((opn_chip_read(0x07) | 0x80) & 0xBF));
		(void)opn_chip_read(0x0E);
	}
	memset(B.store,0,sizeof(B.store));
	memset(B.shadow,0,sizeof(B.shadow));
	B.mixer = 0;
	for (unsigned int c=0;c < NCH;c++) {
		Chan &h = B.ch[c];
		h.q.clear();
		h.thr = 0; h.note = 0; h.deflen = 0x30; h.q8 = 6; h.busy = 0; h.lfo = 0; h.state = 0; h.active = 0;
		key_off(c);
		tl_max(c + 1);
		B.lfodir[c + 1] = 1;
	}
	B.pause = 0;
	B.seed = 0x037D;
	for (unsigned int r=0;r < 0xB2;r++) if (r < 0x2D || r > 0x2F) opn_w((uint8_t)r,0);
	opn_w(0x07,0xBF);
	opn_w(0x08,0x08); opn_w(0x09,0x08); opn_w(0x0A,0x08);
	opn_w(0x0B,0xFF); opn_w(0x0C,0x00); opn_w(0x0D,0x01);
	opn_w(0x90,0); opn_w(0x91,0); opn_w(0x92,0);
	opn_w(0x27,0x33);
	set_tempo(120);
	opn_w(0x26,0xE3);
	B.inited = true;
}

/* AH=01h: queue each channel's bytes, start the timer interrupts */
static void bios_queue(const std::vector<uint8_t> data[NCH]) {
	for (unsigned int c=0;c < NCH;c++) {
		if (data[c].empty()) continue;
		Chan &h = B.ch[c];
		for (uint8_t v : data[c]) h.q.push_back(v);
		h.active = 0xFF;
		h.busy = 0xFF;
		B.pause = 0;
	}
	irq_enable();
}

/* AH=02h: stop everything, BL != 0: then initialise again */
static void bios_stop(bool reinit = false) {
	irq_disable();
	flags_reset(3);
	for (unsigned int c=0;c < NCH;c++) {
		Chan &h = B.ch[c];
		h.q.clear();
		h.busy = 0; h.active = 0; h.state = 0;
		tl_max(c);
		key_off(c);
	}
	if (reinit) bios_init(false);
}

/* AH=19h / 1Ah */
static void bios_pause(void) { B.pause = 0xFF; }

static void bios_resume(void) {
	if (B.pause == 0) return;
	B.pause = 0;
	for (unsigned int i=0;i < 3;i++) opn_w(0x28,B.store[0][0x33]);
	opn_w(0x07,B.mixer);
	irq_enable();
}

/* ===================================================================================== */
/* the BASIC extension                                                                   */

static struct Ext {
	bool installed = false;
	bool allocated = false;
	bool errhook = false;			/* [15CA]: the error hook is armed */
	uint16_t sizes[NCH] = { 0,0,0,0,0,0 };
	uint8_t mf = 0x3F;			/* channels that PLAY waits for */
	uint8_t deflen[NCH];			/* L in ticks */
	uint8_t octave[NCH];
	uint8_t voice[NCH];			/* last @n */
	int8_t transpose[NCH];
	uint8_t brace[NCH];			/* inside {} */
	uint8_t w3a0[8];			/* {-saved lengths; [1] doubles as the ON PLAY(n) flags */
	struct { uint16_t off,seg,fmt; } vtab[NVOICES];
	/* ON PLAY */
	uint8_t trap_state = 0x80;
	uint16_t trap_line = 0;
	uint8_t trap_delay = 0;
	uint8_t trap_pending = 0;
	uint16_t trap_m = 0;
	uint8_t trap_n = 0;
} X;

static uint8_t &cbflags(void) { return X.w3a0[1]; }

static void bios_cb(unsigned int c) { cbflags() |= (uint8_t)(1u << c); }

bool snd_installed(void) { return X.installed; }
bool snd_allocated(void) { return X.installed && X.allocated; }

bool snd_error_raised = false;

[[noreturn]] static void snd_raise(uint8_t code) {
	snd_error_raised = true;
	throw BasicError(code);
}

/* MML defaults (CC00:0123) */
static void mml_defaults(void) {
	X.mf = 0x3F;
	for (unsigned int c=0;c < NCH;c++) {
		X.deflen[c] = 0x30;
		X.octave[c] = 4;
		X.transpose[c] = 0;
		X.brace[c] = 0;
	}
}

/* ON PLAY reset (CC00:1788) */
static void trap_reset(void) {
	X.trap_state = 0x80;
	X.trap_line = 0;
	X.trap_n = 0;
	X.trap_pending = 0;
}

/* voice table back to the ROM's voices, voice 0 into the FM channels if allocated (CC00:04B9) */
static void vtab_reset(void) {
	for (unsigned int n=0;n < NVOICES;n++) {
		X.vtab[n].off = rom_voice_ptr(n);
		X.vtab[n].seg = SROM_SEG;
		X.vtab[n].fmt = 1;
	}
	if (X.allocated) for (unsigned int c=3;c > 0;c--) voice_load(c - 1,SROM_SEG,rom_voice_ptr(0),1);
}

/* stop all sound if allocated (CC00:0101). BL is passed on from the caller: on the error
 * paths it is not 0 in practice, so the BIOS initialises the chip again */
static void stop_sound(bool reinit = false) {
	if (X.allocated && B.inited) bios_stop(reinit);
}

/* the option ROM scan's call (CC00:0000): reserve the work area, install the hooks */
void snd_install(void) {
	rom_ok = rom_check();
	if (!X.installed) {
		const uint16_t txt = rw(W_TXTTAB);
		ww(W_TXTTAB,(uint16_t)(txt + 0x6B0));
		ww(W_TXTEND,rw(W_TXTTAB));
		ww(rw(W_TXTTAB),0);
		ww(W_DATALINE,rw(W_TXTTAB));
		X.installed = true;
		X.errhook = true;
		for (auto &v : X.vtab) { v.off = 0; v.seg = 0; v.fmt = 0; }
	}
	X.allocated = false;
	mml_defaults();
	trap_reset();
}

/* the interpreter starts again: forget the extension and silence the player */
void snd_shutdown(void) {
	if (B.inited) bios_stop();
	PIC_RemoveEvents(timer_a_event);
	PIC_RemoveEvents(timer_b_event);
	tmr_a_run = tmr_b_run = false;
	B.inited = false;
	X = Ext();
	bios_callback = NULL;
}

/* ---- statements ---- */

/* PLAY ALLOC (CC00:03C7): empty arguments are 0 */
void snd_play_alloc(const std::vector<int> &args) {
	uint16_t s[NCH] = { 0,0,0,0,0,0 };
	for (size_t i=0;i < args.size() && i < NCH;i++) s[i] = (uint16_t)((args[i] + 1) & 0xFFFE);
	uint16_t total = 0;
	for (uint16_t v : s) total = (uint16_t)(total + v);
	const uint16_t paras = (uint16_t)(((uint32_t)total + 15) >> 4) + 0x20;
	if ((uint32_t)rw(W_BASTOP) + paras > rw(W_MEMTOP)) throw BasicError(E_ILLFUNC);
	if (X.allocated) { mml_defaults(); stop_sound(true); }	/* BL is not 0 here either */
	X.allocated = true;
	for (unsigned int c=0;c < NCH;c++) { X.sizes[c] = s[c]; B.ch[c].size = s[c]; }
	X.mf = 0x3F;
	mml_defaults();
	bios_callback = bios_cb;
	bios_init();
	for (unsigned int c=0;c < NCH;c++) B.ch[c].size = s[c];
	vtab_reset();
}

void snd_play_switch(int what) {	/* 0 ON, 1 OFF, 2 STOP */
	if (what == 0) { if (X.trap_state != 0x40 && X.trap_delay != 1) X.trap_delay = 2; }
	else if (what == 1) { X.trap_delay = 0; X.trap_state = 0x80; }
	else if (X.trap_state == 0x40) X.trap_state = 0x20;
}

/* PLAY #k: FM channel 3 mode */
void snd_play_mode(int k) {
	bios_reg_write(0x27,(uint8_t)(k << 6));
}

void snd_check_allocated(void) { if (!snd_allocated()) snd_raise(133); }

/* ---- MML ---- */

struct MmlFrame { std::string s; size_t pos; };

static struct Compile {
	std::vector<MmlFrame> frames[NCH];
	std::vector<uint8_t> staged[NCH];
	uint8_t pending = 0;		/* [3B3] */
	unsigned int cur = 0;		/* [3B2] */
	MmlVarLookup lookup;
} C;

static std::vector<MmlFrame> *F = NULL;

static MmlFrame &top(void) { return F->back(); }

static int peekc(void) {
	MmlFrame &f = top();
	while (f.pos < f.s.size() && f.s[f.pos] == ' ') f.pos++;
	if (f.pos >= f.s.size()) return -1;
	uint8_t c = (uint8_t)f.s[f.pos];
	if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32);
	return c;
}

static int getc_(void) {
	const int c = peekc();
	if (c >= 0) top().pos++;
	return c;
}

static void emit(uint8_t v) { C.staged[C.cur].push_back(v); }

/* skip ';' characters (CC00:14D8) */
static void skip_semis(void) { while (peekc() == ';') getc_(); }

/* "=name;" : the value of a simple variable (CC00:1260) */
static Value var_value(void) {
	getc_();	/* '=' */
	std::string name;
	int c = getc_();
	if (!(c >= 'A' && c <= 'Z')) throw BasicError(E_SYNTAX);
	name += (char)c;
	for (;;) {
		c = peekc();
		if (c == '.' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
			c == '_' || c == '*' || c == '!' || c == '{' || c == '}' || c == '>' || c == '<') {
			getc_();
			name += (char)c;
			if (name.size() > 0x28) throw BasicError(E_ILLFUNC);
			continue;
		}
		break;
	}
	uint8_t type = 0;
	if (c == '%') type = T_INT;
	else if (c == '#') type = T_DBL;
	else if (c == '$') type = T_STR;
	if (type != 0) getc_();
	if (getc_() != ';') throw BasicError(E_SYNTAX);
	Value v;
	if (!C.lookup || !C.lookup(name,type,v)) throw BasicError(E_ILLFUNC);
	return v;
}

/* small number: 8-bit digits (CC00:1168); false = none */
static bool num_small(int &out) {
	int c = peekc();
	if (c >= '0' && c <= '9') {
		uint16_t v = 0;
		while (c >= '0' && c <= '9') {
			const uint16_t m = (uint16_t)((v & 0xFF) * 10u);
			if (m > 0xFF) throw BasicError(E_ILLFUNC);
			v = (uint16_t)((m & 0xFF00) | (uint8_t)(m + (c - '0')));
			getc_();
			c = peekc();
		}
		skip_semis();
		out = v;
		return true;
	}
	if (c == '=') {
		const Value v = var_value();
		if (v.is_str()) throw BasicError(E_TYPE);
		out = cint(v.num());
		return true;
	}
	skip_semis();
	return false;
}

/* large number: 16 bits (CC00:11D7) */
static bool num_large(int &out) {
	int c = peekc();
	if (c >= '0' && c <= '9') {
		uint32_t v = 0;
		while (c >= '0' && c <= '9') {
			v = v * 10u + (uint32_t)(c - '0');
			if (v > 0xFFFF) throw BasicError(E_ILLFUNC);
			getc_();
			c = peekc();
		}
		skip_semis();
		out = (int)v;
		return true;
	}
	if (c == '=') {
		const Value v = var_value();
		if (v.is_str()) throw BasicError(E_TYPE);
		const long double n = v.num();
		if (n < -32768.5L || n >= 65535.5L) throw BasicError(E_OVERFLOW);
		out = (int)(uint16_t)(int32_t)floorl(n + 0.5L);
		return true;
	}
	skip_semis();
	return false;
}

/* a length "n[.][^n...]" in ticks, 8 bits (CC00:1366 on) */
static uint8_t length_value(uint8_t def,bool caret = true) {
	int n;
	uint8_t base;
	if (num_small(n)) {
		if (n == 0 || n > 64) throw BasicError(E_ILLFUNC);
		base = (uint8_t)(192 / n);
	}
	else base = def;
	uint8_t total = base,c = base;
	for (;;) {
		const int k = peekc();
		if (k == '.') { getc_(); c >>= 1; total = (uint8_t)(total + c); continue; }
		if (k == ';') { getc_(); continue; }
		break;
	}
	while (caret && peekc() == '^') {
		getc_();
		uint8_t b = 0;
		if (num_small(n)) {
			if (n == 0 || n > 64) throw BasicError(E_ILLFUNC);
			b = (uint8_t)(192 / n);
		}
		uint8_t d = b,add = b;
		for (;;) {
			const int k = peekc();
			if (k == '.') { getc_(); d >>= 1; add = (uint8_t)(add + d); continue; }
			if (k == ';') { getc_(); continue; }
			break;
		}
		total = (uint8_t)(total + add);
	}
	return total;
}

static void octave_error(unsigned int c) {
	X.octave[c] = 4;
	snd_raise(134);
}

static int accidental(void) {
	const int k = peekc();
	if (k == '+' || k == '#') { getc_(); return 1; }
	if (k == '-') { getc_(); return -1; }
	return 0;
}

/* scan ahead from the current position for the matching '}' (CC00:0E96 / 1029) */
static unsigned int brace_count(size_t &close_pos) {
	const std::string &s = top().s;
	size_t i = top().pos;
	unsigned int count = 0;
	bool found = false;
	for (;i < s.size();i++) {
		uint8_t c = (uint8_t)s[i];
		if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 32);
		if (c == '}') { found = true; break; }
		if (c == '{') throw BasicError(E_SYNTAX);
		if (c == '_') { i++; continue; }
		if (c == '@') {
			i++;
			if (i + 1 == s.size() || (i + 1 < s.size() && s[i + 1] == '}')) {
				/* the ROM's broken @W test: the count goes up and the scan runs on */
				count++;
				for (i += 2;i < s.size();i++) {
					uint8_t d = (uint8_t)s[i];
					if (d >= 'a' && d <= 'z') d = (uint8_t)(d - 32);
					if ((d >= 'A' && d <= 'G') || d == 'R' || d == 'P') count++;
				}
				close_pos = s.size();
				return count;
			}
			continue;
		}
		if ((c >= 'A' && c <= 'G') || c == 'R' || c == 'P') count++;
	}
	if (!found || i == top().pos) throw BasicError(E_SYNTAX);
	close_pos = i;
	return count;
}

static const uint8_t note_semi[7] = { 9,11,0,2,4,5,7 };	/* A .. G */

/* compile one command (dispatch CC00:0B2C) */
static void mml_command(void) {
	const unsigned int c = C.cur;
	const bool fm = c < 3;
	int k = getc_();
	int n;
	if (k >= 'A' && k <= 'G') {
		int note = ((int)X.octave[c] - 1) * 12 + note_semi[k - 'A'] + accidental();
		if (note > 96 || note < 0) octave_error(c);
		note += X.transpose[c];
		const uint8_t l = length_value(X.deflen[c]);
		emit((uint8_t)note);
		emit(l);
		return;
	}
	switch (k) {
		case 'R': case 'P': {
			const uint8_t l = length_value(X.deflen[c]);
			emit(0x80); emit(l);
			return;
		}
		case 'K':
			if (!num_small(n)) throw BasicError(E_SYNTAX);
			if (n > 96) throw BasicError(E_ILLFUNC);
			emit((uint8_t)n); emit(0);
			return;
		case 'L': {
			uint8_t l;
			if (num_small(n)) {
				if (n == 0 || n > 64) throw BasicError(E_ILLFUNC);
				l = (uint8_t)(192 / n);
				uint8_t d = l;
				while (peekc() == '.' || peekc() == ';') { if (getc_() == '.') { d >>= 1; l = (uint8_t)(l + d); } }
			}
			else l = 0;
			X.deflen[c] = l;
			emit(0x83); emit(l);
			return;
		}
		case 'O':
			if (!num_small(n)) throw BasicError(E_SYNTAX);
			if (n == 0 || n > 9) throw BasicError(E_ILLFUNC);
			X.octave[c] = (uint8_t)n;
			return;
		case '>':
			if (X.octave[c] + 1 > 9) octave_error(c);
			X.octave[c]++;
			return;
		case '<':
			if (X.octave[c] < 2) octave_error(c);
			X.octave[c]--;
			return;
		case 'T':
			if (!num_small(n)) throw BasicError(E_SYNTAX);
			if (n < 0x20 || n > 0xFF) throw BasicError(E_ILLFUNC);
			emit(0x84); emit((uint8_t)n);
			return;
		case 'Q':
			if (!num_small(n)) throw BasicError(E_SYNTAX);
			if (n == 0 || n > 8) throw BasicError(E_ILLFUNC);
			emit(0x82); emit((uint8_t)(n - 1));
			return;
		case 'V':
			if (!num_small(n)) throw BasicError(E_SYNTAX);
			if (n < 0 || n > 15) throw BasicError(E_ILLFUNC);
			if (fm) { emit(0x8A); emit((uint8_t)(n * 8)); }
			else { emit(0x81); emit((uint8_t)(8 + c - 3)); emit((uint8_t)n); }
			return;
		case '@': {
			const int k2 = peekc();
			if (k2 == 'V') {
				getc_();
				if (!num_small(n)) throw BasicError(E_SYNTAX);
				if (n < 0 || n > 127) throw BasicError(E_ILLFUNC);
				if (fm) { emit(0x8A); emit((uint8_t)n); }
				return;
			}
			if (k2 == 'W') {
				getc_();
				const uint8_t l = length_value(X.deflen[c]);
				emit(0x89); emit(l);
				return;
			}
			if (!num_small(n)) throw BasicError(E_SYNTAX);
			if (n < 0 || n >= (int)NVOICES) throw BasicError(E_ILLFUNC);
			X.voice[c] = (uint8_t)n;
			emit(0x85);
			emit((uint8_t)X.vtab[n].fmt);
			emit((uint8_t)X.vtab[n].off); emit((uint8_t)(X.vtab[n].off >> 8));
			emit((uint8_t)X.vtab[n].seg); emit((uint8_t)(X.vtab[n].seg >> 8));
			return;
		}
		case 'S':
			if (!num_small(n)) n = 0;
			if (fm) return;
			if (n < 0 || n > 15) throw BasicError(E_ILLFUNC);
			emit(0x81); emit((uint8_t)(8 + c - 3)); emit(0x18);
			emit(0x81); emit(0x0D); emit((uint8_t)n);
			return;
		case 'M': {
			const int k2 = peekc();
			if (k2 < 0) throw BasicError(E_SYNTAX);
			if (k2 == 'B') { getc_(); X.mf = (uint8_t)(X.mf & ~(1u << c)); skip_semis(); return; }
			if (k2 == 'F') { getc_(); X.mf = (uint8_t)(X.mf | (1u << c)); skip_semis(); return; }
			if (!num_large(n)) throw BasicError(E_SYNTAX);
			if (n == 0) throw BasicError(E_ILLFUNC);
			int dummy;
			num_large(dummy);
			if (!fm) {
				emit(0x81); emit(0x0C); emit((uint8_t)(n >> 8));
				emit(0x81); emit(0x0B); emit((uint8_t)n);
			}
			return;
		}
		case 'Y': {
			int r,v;
			if (!num_small(r)) throw BasicError(E_SYNTAX);
			if (r < 0 || r > 255) throw BasicError(E_ILLFUNC);
			if (getc_() != ',') throw BasicError(E_SYNTAX);
			if (!num_small(v)) throw BasicError(E_SYNTAX);
			if (v < 0 || v > 255) throw BasicError(E_ILLFUNC);
			emit(0x81); emit((uint8_t)r); emit((uint8_t)v);
			return;
		}
		case 'Z': {
			int i,v;
			if (!num_small(i)) throw BasicError(E_SYNTAX);
			if (i < 0 || i > 49) throw BasicError(E_ILLFUNC);
			if (getc_() != ',') throw BasicError(E_SYNTAX);
			if (!num_large(v)) throw BasicError(E_SYNTAX);
			if (v < 0 || v > 0x3FFF) throw BasicError(E_ILLFUNC);
			emit(0x86); emit((uint8_t)i); emit((uint8_t)v); emit((uint8_t)(v >> 8));
			return;
		}
		case 'X': {
			/* without "=name;" the ROM plays the PLAY argument itself again, until the
			 * control stack is full */
			std::string sub;
			if (peekc() == '=') {
				const Value v = var_value();
				if (!v.is_str()) throw BasicError(E_TYPE);
				sub = v.s;
			}
			else sub = F->front().s;
			if (F->size() >= 16) throw BasicError(E_OUT_OF_MEMORY);
			F->push_back(MmlFrame{ sub,0 });
			return;
		}
		case '_': {
			const int x = getc_();
			if (!(x >= 'A' && x <= 'G')) throw BasicError(E_SYNTAX);
			static const int8_t key[7] = { -3,-1,0,2,4,5,-5 };
			int t = key[x - 'A'] + accidental();
			if (t > 5) t = -6;
			if (t < -6) t = 5;
			X.transpose[c] = (int8_t)t;
			return;
		}
		case '!': emit(0x87); return;
		case '*': emit(0x88); return;
		case '{': {
			if (X.brace[c]) throw BasicError(E_SYNTAX);
			size_t close = 0;
			const unsigned int count = brace_count(close);
			if (count == 0) throw BasicError(E_SYNTAX);
			/* the total length after the '}' (dots count, '^' does not) */
			MmlFrame &f = top();
			const size_t save = f.pos;
			f.pos = close + 1;
			const uint8_t total = (f.pos <= f.s.size()) ? length_value(X.deflen[c],false) : X.deflen[c];
			f.pos = save;
			if (total < count) throw BasicError(E_ILLFUNC);
			X.w3a0[c] = X.deflen[c];
			X.deflen[c] = (uint8_t)(total / count);
			X.brace[c] = 1;
			emit(0x83); emit(X.deflen[c]);
			return;
		}
		case '}': {
			if (!X.brace[c]) throw BasicError(E_SYNTAX);
			X.brace[c] = 0;
			X.deflen[c] = X.w3a0[c];
			length_value(X.deflen[c],false);
			emit(0x83); emit(X.deflen[c]);
			return;
		}
		default:
			throw BasicError(E_SYNTAX);
	}
}

/* compile channel c until its strings end or 58 bytes are staged (CC00:0ADB) */
static void compile_channel(unsigned int c) {
	C.cur = c;
	F = &C.frames[c];
	while (!F->empty()) {
		if (peekc() < 0) { F->pop_back(); continue; }
		if (C.staged[c].size() >= 58) { C.pending = (uint8_t)(C.pending | (1u << c)); return; }
		mml_command();
	}
	C.pending = (uint8_t)(C.pending & ~(1u << c));
}

/* PLAY strings: start, one argument per channel, then queue and wait */
void snd_play_begin(const MmlVarLookup &lookup) {
	snd_check_allocated();
	for (unsigned int c=0;c < NCH;c++) { C.frames[c].clear(); C.staged[c].clear(); }
	C.pending = 0;
	C.lookup = lookup;
}

void snd_play_arg(unsigned int c,const std::string &s) {
	if (X.sizes[c] == 0) snd_raise(133);
	C.frames[c].push_back(MmlFrame{ s,0 });
	compile_channel(c);
}

void snd_play_finish(void (*poll)(void)) {
	for (;;) {
		/* room check: wait (MF) or overflow (MB) */
		for (unsigned int c=0;c < NCH;c++) {
			const size_t n = C.staged[c].size();
			if (n == 0) continue;
			if ((size_t)X.sizes[c] < n) snd_raise(132);
			while ((size_t)X.sizes[c] - B.ch[c].q.size() < n) {
				if (!(X.mf & (1u << c))) snd_raise(132);
				idle();
			}
		}
		bios_queue(C.staged);
		cbflags() = 0;
		for (unsigned int c=0;c < NCH;c++) C.staged[c].clear();
		if (C.pending == 0) break;
		for (unsigned int c=0;c < NCH;c++) if (C.pending & (1u << c)) compile_channel(c);
	}
	if (X.mf == 0) return;
	for (;;) {
		bool more = false;
		for (unsigned int c=0;c < NCH;c++)
			if ((X.mf & (1u << c)) && (!B.ch[c].q.empty() || B.ch[c].busy)) more = true;
		if (!more) break;
		idle();
		if (poll) poll();
		bios_resume();
	}
}

unsigned int snd_queued(int n) {
	if (n >= 1 && n <= 6) {
		if (!snd_allocated() || X.sizes[n - 1] == 0) snd_raise(133);
		return (unsigned int)B.ch[n - 1].q.size();
	}
	bool any = false;
	unsigned int r = 0;
	for (unsigned int c=0;c < NCH;c++) {
		if (!snd_allocated() || X.sizes[c] == 0) continue;
		const unsigned int q = (unsigned int)B.ch[c].q.size();
		if (!any || (n == 0 ? q > r : q < r)) r = q;
		any = true;
	}
	if (!any) snd_raise(133);
	return r;
}

/* ON PLAY(n,m) GOSUB: line = 0 for GOSUB 0 */
void snd_on_play(int n,int m,uint16_t line,bool off) {
	if (n > 8) throw BasicError(E_ILLFUNC);
	if (n >= 1 && n <= 6) {
		if (B.ch[n - 1].size == 0) snd_raise(133);
		if (m > (int)B.ch[n - 1].size) throw BasicError(E_ILLFUNC);
	}
	else if (n <= 0) {
		/* the ROM compares with the wrong words: in effect channel 0's size */
		if (m > (int)B.ch[0].size) throw BasicError(E_ILLFUNC);
	}
	if (m < 0) throw BasicError(E_ILLFUNC);
	X.trap_m = (uint16_t)m;
	for (unsigned int c=0;c < NCH;c++) B.ch[c].thr = 0;
	X.trap_n = (n < 0) ? 0xFF : (uint8_t)n;
	if (n >= 1 && n <= 6) B.ch[n - 1].thr = (uint16_t)(m | 0x8000);
	if (off) { X.trap_state = 0x80; X.trap_line = 0; }
	else X.trap_line = line;
}

void snd_on_play_check(int n,int m) {
	if (n > 8) throw BasicError(E_ILLFUNC);
	if (m < 0) throw BasicError(E_ILLFUNC);
}

/* the trap check at a statement start: returns the handler line or 0 */
uint16_t snd_statement_start(bool direct) {
	if (!snd_allocated()) return 0;
	X.errhook = true;
	if (X.trap_delay == 1) { X.trap_state = 0x40; cbflags() = 0; }
	X.trap_delay >>= 1;
	if (X.trap_state == 0x80 || direct || X.trap_line == 0) return 0;
	bool fire;
	if (X.trap_pending == 1) fire = true;
	else {
		if (X.trap_n >= 1 && X.trap_n <= 6) fire = (cbflags() & (1u << (X.trap_n - 1))) != 0;
		else {
			unsigned int best = (X.trap_n == 0) ? 0 : 0xFFFF;
			bool any = false;
			for (unsigned int c=0;c < NCH;c++) {
				if (B.ch[c].size == 0) continue;
				const unsigned int q = (unsigned int)B.ch[c].q.size();
				if (X.trap_n == 0) { if (q > best) best = q; }
				else if (q < best) best = q;
				any = true;
			}
			fire = any ? (best <= X.trap_m) : (X.trap_n == 0);
		}
		if (fire && X.trap_state != 0x40) { X.trap_pending = 1; fire = false; }
	}
	if (!fire || X.trap_state != 0x40) return 0;
	X.trap_state = 0x80;
	X.trap_pending = 0;
	cbflags() = 0;
	return X.trap_line;
}

void snd_engaged(void) { X.errhook = true; }

/* every BASIC error and warning while the hook is armed (CC00:18A7) */
void snd_error_hook(void) {
	if (!X.installed || !X.errhook) return;
	stop_sound(true);
	vtab_reset();
	mml_defaults();
	X.errhook = false;
}

/* the extension's own errors 132-134 without ON ERROR */
void snd_own_error(void) {
	mml_defaults();
	stop_sound(true);
	vtab_reset();
}

const char *snd_error_message(uint8_t code) {
	switch (code) {
		case 132: return "Sound buffer overflow";
		case 133: return "Sound buffer not allocated";
		case 134: return "Out of octave";
		default: return NULL;
	}
}

/* CLEAR (any time) and END: the buffers are forgotten, queued music plays on */
void snd_clear(void) {
	if (!X.installed) return;
	X.allocated = false;
	mml_defaults();
	vtab_reset();
}

void snd_end(void) {
	if (!snd_allocated()) return;
	trap_reset();
	snd_clear();
}

/* RUN, NEW, LOAD, CHAIN */
void snd_run(void) { if (snd_allocated()) trap_reset(); }

void snd_stop_stmt(void) { if (snd_allocated()) bios_pause(); }

void snd_cont(void) { if (snd_allocated()) bios_resume(); }

void snd_break(void) { stop_sound(); }

/* the keyboard pump with the STOP key pending pauses the music (INT 83h hook, CC00:18C4) */
void snd_after_kb_pump(void) {
	if (snd_allocated() && (rw(W_EVENTS) & 0x8000)) bios_pause();
}

/* ---- VOICE ---- */

void snd_voice_array(unsigned int n,uint16_t seg) {
	X.vtab[n].off = 0;
	X.vtab[n].seg = seg;
	X.vtab[n].fmt = 0;
	/* the ROM's loop (CC00:07FE) keeps the channel in BX, which the load call sets to the
	 * array offset (0): after a reload the loop goes on with channel 1, so with all three
	 * channels on voice n they are loaded as 0, 1, 1 */
	unsigned int c = 0;
	for (unsigned int i=0;i < 3;i++) {
		if (X.voice[c] == n) { voice_load(c,seg,0,0); c = 0; }
		c++;
	}
}

/* VOICE COPY n,A%: voice n's parameters as 50 words */
void snd_voice_copy(unsigned int n,uint16_t seg) {
	const PhysPt d = (PhysPt)seg << 4;
	const auto &v = X.vtab[n];
	for (unsigned int i=0;i < 50;i++) {
		uint16_t w;
		if (v.fmt == 0) w = (uint16_t)(voice_src_byte(v.seg,(uint16_t)(v.off + 2 * i)) | (voice_src_byte(v.seg,(uint16_t)(v.off + 2 * i + 1)) << 8));
		else {
			const uint16_t o = (uint16_t)(v.off + (i > 20 ? i + 1 : i));
			if (i == 20) w = (uint16_t)(voice_src_byte(v.seg,o) | (voice_src_byte(v.seg,(uint16_t)(o + 1)) << 8));
			else w = (uint16_t)(int16_t)(int8_t)voice_src_byte(v.seg,o);
		}
		mem_writew(d + 2 * i,w);
	}
}

/* VOICE LFO: parameter index 10,15,20,25,30,35 (k = 0..5) */
void snd_voice_lfo(unsigned int ch,unsigned int k,int v) {
	const unsigned int c = (ch == 0) ? 0xFFu : ch - 1;
	if (c >= NCH) return;	/* channel 0: the ROM writes outside its tables */
	param_set(c,10 + 5 * k,(uint16_t)v);
	lfo_on(c);
}

void snd_voice_reg(uint8_t r,uint8_t v) { bios_reg_write(r,v); }

void snd_voice_init(void) {
	C.pending = 0;
	vtab_reset();
}

}
