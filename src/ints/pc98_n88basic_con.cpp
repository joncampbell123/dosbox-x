/*
 *  PC-98 N88-BASIC(86) emulation: console (text screen, keyboard, screen editor)
 *
 *  Follows the ROM BASIC console module (F320) as described in N88-BASIC.md, Appendix B
 *  sections 0-2: text VRAM is written directly (character words at A000h, attributes at
 *  A200h), the logical line structure is kept in the row table at DS:0314h, keys are read
 *  from the BIOS key ring at 0:0502h into BASIC's own key buffer at DS:04E0h.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include <string.h>

#include "pc98_n88basic.h"
#include "callback.h"
#include "regs.h"
#include "inout.h"
#include "pic.h"
#include "timer.h"

namespace n88 {

unsigned int con_scrolls = 0;

/* event bits in W_EVENTS */
enum : uint16_t { EV_STOP = 0x8000, EV_HELP = 0x4000, EV_PAUSE = 0x2000 };

static const char *const default_fkeys[10] = {
	"load \"","auto ","go to ","list ","run\r","save \"","key ","print ","edit .\r","cont\r"
};

static unsigned int lines(void) { return rw(W_LINES); }
static unsigned int cols(void) { return rw(W_COLS); }
static unsigned int wtop(void) { return rw(W_WTOP); }
static unsigned int wbot(void) { return rw(W_WBOT); }

static uint8_t rowflags(unsigned int row) { return rb((uint16_t)(W_ROWTAB + 4 * row + 3)); }
static void setrowflags(unsigned int row,uint8_t f) { wb((uint16_t)(W_ROWTAB + 4 * row + 3),f); }

static PhysPt cell(unsigned int row,unsigned int col) {
	return 0xA0000 + (PhysPt)rw((uint16_t)(W_ROWTAB + 4 * row)) + (PhysPt)col * (cols() == 40 ? 4u : 2u);
}

static void put_cell(unsigned int row,unsigned int col,uint16_t code,uint8_t attr) {
	const PhysPt a = cell(row,col);
	mem_writew(a,code);
	mem_writeb(a + 0x2000,(uint8_t)(attr | rb((uint16_t)(W_ROWTAB + 4 * row + 2))));
}

static uint16_t get_cell(unsigned int row,unsigned int col) {
	return mem_readw(cell(row,col));
}

static void clear_row(unsigned int row) {
	const PhysPt a = 0xA0000 + (PhysPt)rw((uint16_t)(W_ROWTAB + 4 * row));
	const uint16_t blank = rw(W_BLANK);
	const uint8_t attr = rb(W_CLRATTR);
	for (unsigned int i=0;i < 80;i++) {
		mem_writew(a + i * 2,blank);
		mem_writeb(a + 0x2000 + i * 2,attr);
	}
	wb((uint16_t)(W_ROWTAB + 4 * row + 2),0);
	setrowflags(row,0x3F);
}

static void copy_row(unsigned int to,unsigned int from) {
	const PhysPt a = 0xA0000 + (PhysPt)rw((uint16_t)(W_ROWTAB + 4 * to));
	const PhysPt b = 0xA0000 + (PhysPt)rw((uint16_t)(W_ROWTAB + 4 * from));
	for (unsigned int i=0;i < 160;i += 2) {
		mem_writew(a + i,mem_readw(b + i));
		mem_writeb(a + 0x2000 + i,mem_readb(b + 0x2000 + i));
	}
	wb((uint16_t)(W_ROWTAB + 4 * to + 2),rb((uint16_t)(W_ROWTAB + 4 * from + 2)));
	setrowflags(to,rowflags(from));
}

static void scroll_up(void) {
	con_scrolls++;
	for (unsigned int r=wtop();r < wbot();r++) copy_row(r,r + 1);
	clear_row(wbot());
}

static void scroll_down(void) {
	for (unsigned int r=wbot();r > wtop();r--) copy_row(r,r - 1);
	clear_row(wtop());
}

/* after scrolling up: the cursor goes to column 0 below the logical line of the last row
 * with text at or above row 'from' (a blank, or a vertical-line attribute, counts as text);
 * when that is the bottom row the window scrolls once more. No text: the window top. */
static void cursor_below_text(unsigned int from) {
	const unsigned int top = wtop(),bot = wbot();
	unsigned int y = top;
	for (int r=(int)from;r >= (int)top;r--) {
		bool text = false;
		for (unsigned int col=0;col < cols() && !text;col++) {
			const uint16_t c = get_cell((unsigned int)r,col);
			text = (c != 0x20 && c != rw(W_BLANK)) || (mem_readb(cell((unsigned int)r,col) + 0x2000) & 0x10);
		}
		if (!text) continue;
		unsigned int e = (unsigned int)r;
		while (e != lines() - 1 && (rowflags(e) & 0x80)) e++;
		if (e == bot) { scroll_up(); y = bot; }
		else y = e + 1;
		break;
	}
	ww(W_CSRY,(uint16_t)y); ww(W_CSRX,0);
}

/* the ROLL UP / ROLL DOWN keys: one row. ROLL DOWN homes the cursor, ROLL UP puts it below
 * the text. */
void con_roll(bool up) {
	if (up) {
		scroll_up();
		if (wtop() == wbot()) { ww(W_CSRY,(uint16_t)wtop()); ww(W_CSRX,0); }
		else cursor_below_text(wbot() - 1);
	}
	else {
		scroll_down();
		ww(W_CSRY,(uint16_t)wtop()); ww(W_CSRX,0);
	}
}

/* INT 8Bh: scrolls the window n rows, the cursor as for the ROLL keys */
void con_scroll_rows(bool up,unsigned int n) {
	for (unsigned int i=0;i < n;i++) { if (up) scroll_up(); else scroll_down(); }
	if (!up || n > wbot() - wtop()) { ww(W_CSRY,(uint16_t)wtop()); ww(W_CSRX,0); }
	else cursor_below_text(wbot() - n);
}

uint16_t con_cell(unsigned int row,unsigned int col) { return get_cell(row,col); }
uint8_t con_rowflags(unsigned int row) { return rowflags(row); }

void con_set_cursor_hw(void) {
	const uint16_t off = (uint16_t)(cell(rw(W_CSRY),rw(W_CSRX)) - 0xA0000);
	const uint16_t ax = reg_ax,dx = reg_dx;
	reg_ah = 0x13; reg_dx = off;
	CALLBACK_RunRealInt(0x18);
	reg_ah = (rw(W_CONFLAGS) & 0x8000) ? 0x11 : 0x12;
	CALLBACK_RunRealInt(0x18);
	reg_ax = ax; reg_dx = dx;
}

static void cursor_hide(void) {
	const uint16_t ax = reg_ax;
	reg_ah = 0x12;
	CALLBACK_RunRealInt(0x18);
	reg_ax = ax;
}

void con_draw_fkeys(void) {
	if (!(rw(W_CONFLAGS) & 0x4000)) return;
	const unsigned int row = rb(W_FKEYROW);
	clear_row(row);
	const uint8_t rev = (uint8_t)((rb(W_CLRATTR) & 0xE0) | 0x01 | 0x04);
	const uint8_t nrm = (uint8_t)((rb(W_CLRATTR) & 0xE0) | 0x01);	/* the blanks around the keys */
	for (unsigned int c=0;c < cols();c++) put_cell(row,c,rw(W_BLANK),nrm);
	const bool c40 = (cols() == 40);
	const bool shift = c40 && (mem_readb(0x53A) & 1);
	for (unsigned int k=0;k < (c40 ? 5u : 10u);k++) {
		const unsigned int key = k + (shift ? 5u : 0u);
		const unsigned int x = c40 ? (3 + 7 * k) : (k < 5 ? 4 + 7 * k : 42 + 7 * (k - 5));
		const uint16_t rec = (uint16_t)(W_FKEYS + 18 * key);
		for (unsigned int i=0;i < 6;i++) {
			uint8_t c = rb((uint16_t)(rec + 2 + i));
			if (i >= rb((uint16_t)(rec + 1))) c = ' ';
			put_cell(row,x + i,c,rev);
		}
	}
}

void con_reset_window(void) {
	const unsigned int L = lines();
	ww(W_FKEYROW,(uint16_t)(L - 1));
	ww(W_WTOP,0);
	ww(W_WBOT,(uint16_t)((rw(W_CONFLAGS) & 0x4000) ? L - 2 : L - 1));
	ww(W_CONSTART,0);
	ww(W_CONEND,(uint16_t)(L - 1));
}

void con_init(bool cold) {
	const uint8_t sw = mem_readb(0x5C0);
	ww(W_LINES,(sw & 0x08) ? 20 : 25);
	ww(W_COLS,(sw & 0x04) ? 40 : 80);
	for (unsigned int r=0;r < 25;r++) {
		ww((uint16_t)(W_ROWTAB + 4 * r),(uint16_t)(r * 0xA0));
		wb((uint16_t)(W_ROWTAB + 4 * r + 2),0);
		wb((uint16_t)(W_ROWTAB + 4 * r + 3),0x3F);
	}
	if (cold) {
		for (unsigned int k=0;k < 10;k++) {
			const uint16_t rec = (uint16_t)(W_FKEYS + 18 * k);
			const size_t n = strlen(default_fkeys[k]);
			wb(rec,0x80);
			wb((uint16_t)(rec + 1),(uint8_t)n);
			for (unsigned int i=0;i < 16;i++) wb((uint16_t)(rec + 2 + i),i < n ? (uint8_t)default_fkeys[k][i] : (uint8_t)' ');
		}
		ww(W_CONFLAGS,0xC080);
	}
	/* default attribute: white, or green when the memory switch says so */
	const uint8_t msw = mem_readb(0xA3FEA);
	const uint8_t attr = (msw & 0x40) ? 0x81 : 0xE1;
	ww(W_ATTR,attr);
	wb(W_CLRATTR,attr);
	ww(W_BLANK,0x20);
	ww(W_KBRD,0); ww(W_KBWR,0); ww(W_KBCNT,0);
	con_reset_window();

	/* text mode as WIDTH sets it up */
	const uint16_t ax = reg_ax;
	reg_ah = 0x0D; CALLBACK_RunRealInt(0x18);
	reg_ah = 0x0A; reg_al = (uint8_t)((lines() == 20 ? 1 : 0) | (cols() == 40 ? 2 : 0) | 4);
	CALLBACK_RunRealInt(0x18);
	con_cls();
	reg_ah = 0x0C; CALLBACK_RunRealInt(0x18);
	reg_ax = ax;
}

void con_cls(void) {
	ww(W_BLANK,0x20);
	wb(W_CLRATTR,(uint8_t)rw(W_ATTR));
	const bool win = (rw(W_CONFLAGS) & 0x80) != 0;
	const unsigned int t = win ? wtop() : 0,b = win ? wbot() : lines() - 1;
	for (unsigned int r=t;r <= b;r++) clear_row(r);
	con_draw_fkeys();
	ww(W_CSRY,(uint16_t)wtop());
	ww(W_CSRX,0);
}

static void next_row(void) {
	unsigned int y = rw(W_CSRY);
	if (y >= wbot()) scroll_up();
	else y++;
	ww(W_CSRY,(uint16_t)y);
}

static void write_char(uint16_t code) {
	unsigned int x = rw(W_CSRX);
	const unsigned int y = rw(W_CSRY);
	put_cell(y,x,code,(uint8_t)rw(W_ATTR));
	x++;
	if (x >= cols()) {
		setrowflags(y,(uint8_t)(rowflags(y) | 0x80));
		x = 0;
		next_row();
	}
	ww(W_CSRX,(uint16_t)x);
}

static bool literal_next = false;

/* one full-width JIS character: two cells (rows 09h-0Bh: one) */
static void write_jis(uint8_t j1,uint8_t j2) {
	if (j1 == 0) {
		if (j2 >= 0x20 && j2 < 0x80) write_char((uint16_t)(0x0009 | (j2 << 8)));
		else if (j2 >= 0xA0 && j2 < 0xE0) write_char((uint16_t)(0x000A | ((j2 - 0x80) << 8)));
		else write_char(0x210B);
		return;
	}
	const uint16_t code = (uint16_t)((j1 - 0x20) | (j2 << 8));
	if (j1 >= 0x29 && j1 <= 0x2B) { write_char(code); return; }
	if ((unsigned int)rw(W_CSRX) + 1u >= (unsigned int)cols()) write_char(0x20); /* keep both halves on one row */
	write_char(code);
	write_char((uint16_t)(code | 0x8000));
}

/* one 1-byte character word (00xxh) through the INT 89h control table */
static void con_ank(uint8_t c) {
	if (literal_next) { literal_next = false; write_char(c); return; }

	const bool ctl = (rw(W_CONFLAGS) & 0x80) != 0;
	unsigned int x = rw(W_CSRX),y = rw(W_CSRY);
	switch (c) {
		case 0x07: beep(); return;
		case 0x08:
			if (!ctl) break;
			if (x > 0) x--;
			else if (y > wtop()) { y--; x = cols() - 1; }
			ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
			return;
		case 0x09: {
			unsigned int t = (x | 7) + 1;
			if (t > cols() - 1) t = cols() - 1;
			while (rw(W_CSRX) < t && rw(W_CSRY) == y) write_char(0x20);
			return;
		}
		case 0x0A:
			setrowflags(y,(uint8_t)(rowflags(y) | 0xC0));
			ww(W_CSRX,0);
			next_row();
			return;
		case 0x0B:
			ww(W_CSRY,(uint16_t)wtop()); ww(W_CSRX,0);
			return;
		case 0x0C:
			con_cls();
			return;
		case 0x0D:
			setrowflags(y,(uint8_t)(rowflags(y) & 0x3F));
			ww(W_CSRX,0);
			return;
		case 0x19:
			if (!ctl) break;
			literal_next = true;
			return;
		case 0x1C:
			x++;
			if (x >= cols()) { x = 0; ww(W_CSRX,0); next_row(); return; }
			ww(W_CSRX,(uint16_t)x);
			return;
		case 0x1D:
			if (x > 0) x--;
			else if (y > wtop()) { y--; x = cols() - 1; }
			ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
			return;
		case 0x1E:
			if (y > wtop()) ww(W_CSRY,(uint16_t)(y - 1));
			return;
		case 0x1F:
			if (y < wbot()) ww(W_CSRY,(uint16_t)(y + 1));
			return;
		default:
			/* control codes not in the table (ESC among them) are ignored when control
			 * processing is on, otherwise their glyph is shown */
			if (c < 0x20 && ctl) return;
			break;
	}
	write_char(c);
}

/* Output of one buffer, as INT C2h + INT 89h. Every call starts outside kanji mode: ESC K
 * switches to kanji mode (JIS pairs), and in kanji mode a pair starting with ESC (ESC H or
 * anything else) ends it. Any other ESC is a control code of its own. CR LF is one newline. */
void con_out(const std::string &s) {
	const size_t n = s.size();
	size_t i = 0;
	while (i < n) {
		const uint8_t c = (uint8_t)s[i];
		if (c == 0x1B && i + 1 < n && s[i + 1] == 'K') {
			for (i += 2;i < n;i += 2) {
				const uint8_t j1 = (uint8_t)s[i];
				if (j1 == 0x1B) { i += 2; break; }
				write_jis(j1,(i + 1 < n) ? (uint8_t)s[i + 1] : 0);
			}
			continue;
		}
		if (c == 0x0D && i + 1 < n && s[i + 1] == 0x0A && !literal_next) {
			con_ank(0x0D);	/* clears the row's flags; the LF only moves down */
			next_row();
			i += 2;
			continue;
		}
		con_ank(c);
		i++;
	}
}

void con_putc(uint8_t c) {
	con_out(std::string(1,(char)c));
}

void con_newline_if_needed(void) {
	if (rw(W_CSRX) != 0) con_out("\r\n");
}

/* ---- keyboard ---- */

void idle(void) {
	CALLBACK_Idle();
}

/* BEL: the buzzer for two waits of 0.1 s (the ROM's console driver, E800:C681) */
void beep(void) {
	IO_WriteB(0x37,0x06);
	const double until = (double)PIC_FullIndex() + 200.0;
	while (PIC_FullIndex() < until) idle();
	IO_WriteB(0x37,0x07);
}

static void kb_store(uint8_t c) {
	if (rw(W_KBCNT) >= 31) return;
	uint16_t w = rw(W_KBWR);
	wb((uint16_t)(W_KBRING + w),c);
	ww(W_KBWR,(uint16_t)((w + 1) & 31));
	ww(W_KBCNT,(uint16_t)(rw(W_KBCNT) + 1));
}

void kb_flush(void) {
	ww(W_KBRD,0); ww(W_KBWR,0); ww(W_KBCNT,0);
}

static void raise_event(uint16_t ev) {
	ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) | ev));
}

/* translate a BIOS key word (scan in high byte, character in low byte) */
static int translate_key(uint8_t scan,uint8_t ch) {
	if (ch >= 0x20) return ch;
	if (ch == 0x1B) return scan == 0x1B ? -1 : 0x1B;
	if (ch >= 0x1C && ch <= 0x1F) return -1;
	if (ch != 0) return ch;
	if (scan == 0x35 || scan == 0x51) return -1;
	if (scan < 0x35) return 0;
	static const uint8_t t36[10] = { 0xF8,0xF9,0x12,0x7F,0x1E,0x1D,0x1C,0x1F,0x0C,0x01 };
	if (scan <= 0x3F) return t36[scan - 0x36];
	if ((scan >= 0x92 && scan <= 0x9B) || scan == 0xA5) return -1;
	if (scan == 0xB5) return (rw(W_CONFLAGS) & 0x80) ? 0xFA : -1;
	if (scan >= 0x9C) return 0x0B;
	return -1;
}

void kb_pump(void) {
	while (mem_readb(0x528) != 0) {
		uint16_t rd = mem_readw(0x524);
		const uint16_t key = mem_readw(rd);
		rd = (uint16_t)(rd + 2);
		if (rd >= 0x522) rd = 0x502;
		mem_writew(0x524,rd);
		mem_writeb(0x528,(uint8_t)(mem_readb(0x528) - 1));

		const uint8_t ch = (uint8_t)key,scan = (uint8_t)(key >> 8);
		if (ch == 0 && ((scan >= 0x62 && scan <= 0x6B) || (scan >= 0x82 && scan <= 0x8B))) {
			const unsigned int k = (unsigned int)(scan & 0x0F) - 2u;
			const uint16_t rec = (uint16_t)(W_FKEYS + 18 * k);
			if (rb(rec) & 0x80) {
				const unsigned int n = rb((uint16_t)(rec + 1));
				for (unsigned int i=0;i < n;i++) kb_store(rb((uint16_t)(rec + 2 + i)));
			}
			else raise_event((uint16_t)(0x0200 >> k));
			continue;
		}
		const int c = translate_key(scan,ch);
		if (c < 0) continue;
		if (c == 0x03) { kb_flush(); raise_event(EV_STOP); continue; }
		/* HELP: an event unless HELP OFF (then the key 01h); during the direct-mode input
		 * always an event */
		if (c == 0x01 && (con_help_keys || !(rb(0x072E) & 0x80))) { kb_flush(); raise_event(EV_HELP); continue; }
		kb_store((uint8_t)c);
	}
	snd_after_kb_pump();
}

bool kb_get(uint8_t &c) {
	kb_pump();
	if (rw(W_KBCNT) == 0) return false;
	const uint16_t r = rw(W_KBRD);
	c = rb((uint16_t)(W_KBRING + r));
	ww(W_KBRD,(uint16_t)((r + 1) & 31));
	ww(W_KBCNT,(uint16_t)(rw(W_KBCNT) - 1));
	return true;
}

uint8_t kb_wait(void) {
	uint8_t c;
	while (!kb_get(c)) {
		if (rw(W_EVENTS) & EV_STOP) return 0x03;
		idle();
	}
	return c;
}

bool break_pending(void) {
	kb_pump();
	if (rw(W_EVENTS) & EV_STOP) {
		ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) & ~EV_STOP));
		return true;
	}
	return false;
}

/* ---- screen editor ---- */

static unsigned int logical_first(unsigned int row) {
	while (row > wtop() && (rowflags(row - 1) & 0x80)) row--;
	return row;
}

static unsigned int logical_last(unsigned int row) {
	while (row < wbot() && (rowflags(row) & 0x80)) row++;
	return row;
}

/* shift the logical line right from (y,x) by one cell, inserting code */
static void insert_cell(unsigned int y,unsigned int x,uint16_t code) {
	unsigned int last = logical_last(y);
	/* if the last cell of the logical line is used, extend it by a row */
	if ((get_cell(last,cols() - 1) & 0xFF) != 0x20) {
		if (last >= wbot()) {
			scroll_up();
			if (y == 0) return;
			y--; last--;
			ww(W_CSRY,(uint16_t)y);
		}
		else {
			for (unsigned int r=wbot();r > last + 1;r--) copy_row(r,r - 1);
			clear_row(last + 1);
		}
		setrowflags(last,(uint8_t)(rowflags(last) | 0x80));
		last++;
	}
	unsigned int ry = last,rx = cols() - 1;
	while (ry > y || rx > x) {
		unsigned int py = ry,px = rx;
		if (px == 0) { py--; px = cols() - 1; } else px--;
		const PhysPt a = cell(py,px),b = cell(ry,rx);
		mem_writew(b,mem_readw(a));
		mem_writeb(b + 0x2000,mem_readb(a + 0x2000));
		ry = py; rx = px;
	}
	put_cell(y,x,code,(uint8_t)rw(W_ATTR));
}

static void delete_cell(unsigned int y,unsigned int x) {
	const unsigned int last = logical_last(y);
	unsigned int ry = y,rx = x;
	while (ry < last || rx < cols() - 1) {
		unsigned int ny = ry,nx = rx + 1;
		if (nx >= cols()) { ny++; nx = 0; }
		const PhysPt a = cell(ny,nx),b = cell(ry,rx);
		mem_writew(b,mem_readw(a));
		mem_writeb(b + 0x2000,mem_readb(a + 0x2000));
		ry = ny; rx = nx;
	}
	put_cell(last,cols() - 1,rw(W_BLANK),rb(W_CLRATTR));
}

static void erase_to_end(unsigned int y,unsigned int x) {
	const unsigned int last = logical_last(y);
	for (unsigned int r=y;r <= last;r++)
		for (unsigned int c=(r == y ? x : 0);c < cols();c++)
			put_cell(r,c,rw(W_BLANK),rb(W_CLRATTR));
	setrowflags(y,(uint8_t)(rowflags(y) & 0x3F));
}

/* read back the logical line around row y, from (sy,sx) */
static std::string read_back(unsigned int sy,unsigned int sx,unsigned int last) {
	std::string out;
	int endy = -1,endx = -1;
	for (unsigned int r=sy;r <= last;r++)
		for (unsigned int c=(r == sy ? sx : 0);c < cols();c++) {
			const uint16_t w = get_cell(r,c);
			const uint8_t at = mem_readb(cell(r,c) + 0x2000);
			if ((w & 0xFF) != 0x20 || (w >> 8) != 0 || (at & 0x10)) { endy = (int)r; endx = (int)c; }
		}
	if (endy < 0) return out;
	bool kanji = false;
	for (unsigned int r=sy;r <= (unsigned int)endy;r++)
		for (unsigned int c=(r == sy ? sx : 0);c < cols() && !(r == (unsigned int)endy && c > (unsigned int)endx);c++) {
			const uint16_t w = get_cell(r,c);
			const uint8_t lo = (uint8_t)w,hi = (uint8_t)(w >> 8);
			const uint8_t at = mem_readb(cell(r,c) + 0x2000);
			if (hi == 0) {
				if (kanji) { out += "\x1BH"; kanji = false; }
				out += (char)((at & 0x10) ? 0x20 : lo);
				continue;
			}
			if (w & 0x8000) continue;	/* right half */
			if (!kanji) { out += "\x1BK"; kanji = true; }
			/* INT C1h (E800:F45A): the 1-cell ANK rows stay in kanji mode as 00xx pairs, row 09h as
			 * is and row 0Ah (20h-5Fh) as the kana byte */
			if (lo == 0x09 || (lo == 0x0A && hi >= 0x20 && hi <= 0x5F)) {
				out += (char)0;
				out += (char)(lo == 0x09 ? hi : hi + 0x80);
				continue;
			}
			out += (char)(lo + 0x20);
			out += (char)(hi & 0x7F);
		}
	if (kanji) out += "\x1BH";
	return out;
}

bool con_edit_keys = false;
bool con_help_keys = false;
bool con_kinput = false;
uint8_t con_edit_key = 0;

/* the editor's error beep (E800:B65E): two short buzzer pulses from busy-wait loops */
static void error_beep(void) {
	for (unsigned int i=0;i < 2;i++) {
		IO_WriteB(0x37,0x06);
		double until = (double)PIC_FullIndex() + 6.0;
		while (PIC_FullIndex() < until) idle();
		IO_WriteB(0x37,0x07);
		until = (double)PIC_FullIndex() + 6.0;
		while (PIC_FullIndex() < until) idle();
	}
}

/* the editing and terminating keys of the editor's tables (F320:066A, F320:069D) */
static bool editor_key(uint8_t c) {
	static const uint8_t keys[] = {
		0x02,0x04,0x05,0x06,0x07,0x08,0x09,0x0B,0x12,0x15,0x18,0x7F,0x1C,0x1D,0x1E,0x1F,0x0E,
		0x0A,0x0C,0x0D,0xFA,0xF8,0xF9
	};
	return memchr(keys,c,sizeof(keys)) != nullptr;
}

bool con_input_line(std::string &line,bool field) {
	con_edit_key = 0;
	const unsigned int sy0 = rw(W_CSRY),sx0 = rw(W_CSRX);
	bool insert = false;
	if (field && sy0 > wtop()) setrowflags(sy0 - 1,(uint8_t)(rowflags(sy0 - 1) & 0x3F));
	unsigned int fy = sy0;	/* row of the input field start; follows scrolling */
	/* hex JIS-code entry (E800:B683): 4 hex digits give a JIS code; the count is [490] */
	bool hex = con_kinput;
	unsigned int hexn = 0,hexv = 0;

	/* puts cell words at the cursor, inserting or overwriting */
	auto put_words = [&](const uint16_t *w,unsigned int n,bool ins) {
		for (unsigned int i=0;i < n;i++) {
			if (!ins) {
				const unsigned int oy = rw(W_CSRY);
				write_char(w[i]);
				if (rw(W_CSRY) == oy && rw(W_CSRX) == 0 && fy > 0 && oy == wbot()) fy--;
				continue;
			}
			unsigned int y = rw(W_CSRY);
			insert_cell(y,rw(W_CSRX),w[i]);
			y = rw(W_CSRY);
			unsigned int x = rw(W_CSRX) + 1;
			if (x >= cols()) {
				x = 0;
				if (y >= wbot()) { scroll_up(); if (fy > 0) fy--; }
				else y++;
			}
			ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
		}
	};

	for (;;) {
		con_set_cursor_hw();
		uint8_t c;
		while (!kb_get(c)) {
			if (rw(W_EVENTS) & EV_STOP) {
				ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) & ~EV_STOP));
				cursor_hide();
				return false;
			}
			if (con_help_keys && (rw(W_EVENTS) & EV_HELP)) {
				/* the input ends as with RETURN (the line is not used) */
				ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) & ~EV_HELP));
				const unsigned int last = logical_last(rw(W_CSRY));
				cursor_hide();
				ww(W_CSRY,(uint16_t)last); ww(W_CSRX,0);
				setrowflags(last,(uint8_t)(rowflags(last) & 0x3F));
				next_row();
				con_edit_key = 0x01;
				return false;
			}
			idle();
		}
		if (c == 0xFA) {	/* switch hex entry; not under KINPUT or with digits pending */
			if (con_kinput || hexn != 0) { hexn = 0; error_beep(); }
			else hex = !hex;
			continue;
		}
		if (hex && editor_key(c) && c != 0x0D && hexn != 0) { hexn = 0; error_beep(); continue; }
		if (hex && !editor_key(c)) {
			unsigned int d;
			if (c >= '0' && c <= '9') d = c - '0';
			else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
			else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
			else { hexn = 0; error_beep(); continue; }
			hexv = ((hexv << 4) | d) & 0xFFFF;
			if (++hexn < 4) continue;
			hexn = 0;
			const unsigned int j1 = hexv >> 8,j2 = hexv & 0xFF;
			uint16_t w[2];
			unsigned int n = 1;
			if (j1 == 0) {
				if (j2 >= 0x20 && j2 <= 0x7E) w[0] = (uint16_t)(0x09 | (j2 << 8));
				else if (j2 >= 0xA1 && j2 <= 0xDF) w[0] = (uint16_t)(0x0A | ((j2 - 0x80) << 8));
				else { error_beep(); continue; }
			}
			else if (j1 > 0x20 && j1 < 0x7F && j2 > 0x20 && j2 < 0x7F) {
				w[0] = (uint16_t)((j1 - 0x20) | (j2 << 8));
				if (j1 < 0x29 || j1 > 0x2B) { w[1] = (uint16_t)(w[0] | 0x8000); n = 2; }	/* full width */
			}
			else { error_beep(); continue; }
			put_words(w,n,insert);
			continue;
		}
		unsigned int x = rw(W_CSRX),y = rw(W_CSRY);
		switch (c) {
			case 0x0D: {
				const unsigned int first = field ? fy : logical_first(y);
				const unsigned int last = logical_last(y);
				line = read_back(first,field ? sx0 : 0,last);
				cursor_hide();
				ww(W_CSRY,(uint16_t)last); ww(W_CSRX,0);
				setrowflags(last,(uint8_t)(rowflags(last) & 0x3F));
				next_row();
				return true;
			}
			case 0x08: case 0x7F:
				insert = false;
				if (c == 0x7F) { delete_cell(y,x); break; }
				if (x > 0) x--;
				else if (y > wtop() && (rowflags(y - 1) & 0x80)) { y--; x = cols() - 1; }
				else break;
				ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
				delete_cell(y,x);
				break;
			case 0x12:
				insert = !insert;
				break;
			case 0x1C:
				insert = false;
				x++;
				if (x >= cols()) {
					x = 0;
					if (y >= wbot()) { scroll_up(); if (fy > 0) fy--; }
					else y++;
				}
				ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
				break;
			case 0x1D:
				insert = false;
				if (x > 0) x--;
				else if (y > wtop()) { y--; x = cols() - 1; }
				ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
				break;
			case 0x1E:
				insert = false;
				if (y > wtop()) ww(W_CSRY,(uint16_t)(y - 1));
				break;
			case 0x1F:
				insert = false;
				if (y < wbot()) ww(W_CSRY,(uint16_t)(y + 1));
				break;
			case 0x0B:
				insert = false;
				ww(W_CSRY,(uint16_t)wtop()); ww(W_CSRX,0);
				break;
			case 0x0C:
				con_cls();
				fy = wtop();
				if (con_edit_keys) { con_edit_key = c; cursor_hide(); return false; }
				break;
			case 0x05:
				erase_to_end(y,x);
				break;
			case 0x15: {
				const unsigned int first = logical_first(y);
				erase_to_end(first,0);
				ww(W_CSRY,(uint16_t)first); ww(W_CSRX,0);
				break;
			}
			case 0x18: {
				const unsigned int last = logical_last(y);
				unsigned int ly = last,lx = cols();
				while (lx > 0 && (get_cell(ly,lx - 1) & 0xFF) == 0x20) lx--;
				if (lx >= cols()) lx = cols() - 1;
				ww(W_CSRY,(uint16_t)ly); ww(W_CSRX,(uint16_t)lx);
				break;
			}
			case 0x09: {
				unsigned int t = (x | 7) + 1;
				if (t > cols() - 1) t = cols() - 1;
				while (x < t) {
					if (insert) insert_cell(rw(W_CSRY),x,0x20);
					else put_cell(y,x,0x20,(uint8_t)rw(W_ATTR));
					x++;
				}
				ww(W_CSRX,(uint16_t)x);
				break;
			}
			case 0x0A:
				if (!insert) {
					setrowflags(y,(uint8_t)(rowflags(y) | 0x80));
					ww(W_CSRX,0);
					if (y >= wbot()) { scroll_up(); if (fy > 0) fy--; }
					else ww(W_CSRY,(uint16_t)(y + 1));
				}
				break;
			case 0x07:
				beep();
				break;
			case 0xF8: case 0xF9:
				/* EDIT mode: the ROLL keys page through the program instead */
				if (con_edit_keys) { con_edit_key = c; cursor_hide(); return false; }
				con_roll(c == 0xF8);
				if (c == 0xF8 && fy > 0) fy--;
				break;
			default:
				if (c < 0x20) break;
				if (insert) {
					insert_cell(y,x,c);
					y = rw(W_CSRY);
					x++;
					if (x >= cols()) {
						x = 0;
						if (y >= wbot()) { scroll_up(); if (fy > 0) fy--; }
						else y++;
					}
					ww(W_CSRX,(uint16_t)x); ww(W_CSRY,(uint16_t)y);
				}
				else {
					const unsigned int oy = rw(W_CSRY);
					write_char(c);
					if (rw(W_CSRY) == oy && rw(W_CSRX) == 0 && fy > 0 && oy == wbot()) fy--;
				}
				break;
		}
	}
}

}
