/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* NEC PC-8801 mkIISR (pc88.h). It is not in the way of anything else of DOSBox-X.
 *
 * ROM file:
 *   00000h  N88-BASIC, 32 KB: 0000h-7FFFh
 *   08000h  N-BASIC, its part at 6000h-7FFFh
 *   0C000h  the 4 extension ROMs of N88-BASIC, 8 KB each: 6000h-7FFFh
 *   14000h  the disk unit, 8 KB (2 KB in older ones)
 *   16000h  N-BASIC, 0000h-5FFFh */

#include <string.h>
#include <time.h>
#include <algorithm>

#include "pc88.h"

#define NEVER			(~(uint64_t)0)

/* ---- floppy disk controller ---- */

#define US(x)			((uint64_t)(x) * 3994u / 1000u)
#define BYTE_TIME		US(32)		/* 250 kbit/s */
#define ROTATION		US(200000)
#define TRACK_BYTES		6250u

void PC88FDC::reset(void) {
	phase = Command;
	cmd_len = result_len = result_pos = 0;
	seeking = seek_done = 0;
	request = tc = irq = lost = false;
	set(NEVER,None);
	memset(cylinder,0,sizeof(cylinder));
}

uint8_t PC88FDC::status(void) const {
	uint8_t v = seeking & 15;
	switch (phase) {
		case Command: return v | 0x80 | (cmd_len ? 0x10 : 0);
		case Result: return v | 0xD0;
		default: return v | 0x30 | (request ? 0x80 | (writing ? 0 : 0x40) : 0);
	}
}

/* When the start of this sector is under the head: the sectors are spread over the track evenly */
uint64_t PC88FDC::arrival(size_t index,size_t count,uint64_t now) const {
	const uint64_t at = ROTATION * (index * 2u + 1u) / (count * 2u + 1u);
	const uint64_t pos_ = now % ROTATION;
	return now - pos_ + at + (at < pos_ ? ROTATION : 0);
}

void PC88FDC::finish(uint8_t s0_,uint8_t s1_,uint8_t s2_,uint64_t now) {
	(void)now;
	res[0] = (uint8_t)(s0_ | (head << 2) | unit);
	res[1] = s1_;
	res[2] = s2_;
	for (unsigned int i=0;i < 4;i++) res[3 + i] = cmd[2 + i];
	request = false;
	irq = true;
	set(NEVER,None);
	result(7);
}

void PC88FDC::write(uint8_t v,uint64_t now) {
	if (phase == Execute) {
		if (request && writing) {
			data[pos++] = v;
			request = irq = false;
		}
		return;
	}
	if (phase != Command) return;
	if (cmd_len == 0) {
		static const uint8_t need[32] = { 1,1,9,3,2,9,9,2,1,9,2,1,9,6,1,3,1,9,1,1,1,1,1,1,1,9,1,1,1,9,1,1 };
		cmd_need = need[v & 31];
	}
	cmd[cmd_len++] = v;
	if (cmd_len < cmd_need) return;
	cmd_len = 0;
	start(now);
}

uint8_t PC88FDC::read(uint64_t now) {
	(void)now;
	if (phase == Execute) {
		if (!request || writing) return 0xFF;
		request = irq = false;
		return data[pos++];
	}
	if (phase != Result) return 0xFF;
	irq = false;
	const uint8_t v = res[result_pos++];
	if (result_pos >= result_len) phase = Command;
	return v;
}

void PC88FDC::terminal_count(uint64_t now) {
	if (phase != Execute || (work != Transfer && work != EndOfSector && work != Find)) return;
	tc = true;
	if (work == Transfer && !writing) {
		/* the rest of the sector is read, but nobody gets it */
		request = irq = false;
		set(now + (data.size() - (std::min)(pos,data.size())) * BYTE_TIME,EndOfSector);
	}
}

void PC88FDC::start(uint64_t now) {
	const uint8_t c = cmd[0] & 31;

	if (cmd_need > 1 && c != 3) {
		unit = cmd[1] & 3;
		head = (cmd[1] >> 2) & 1;
	}
	irq = false;
	switch (c) {
		case 3: break;			/* specify */
		case 4:				/* sense drive status */
			res[0] = (uint8_t)((cmd[1] & 7) | (ready() ? 0x20 : 0) | (cylinder[unit] == 0 && unit < 2 ? 0x10 : 0) | (unit < 2 ? 0x08 : 0) |
				(ready() && disk[unit]->write_protected() ? 0x40 : 0));
			result(1);
			break;
		case 7: case 15: {		/* recalibrate, seek */
			const uint8_t to = c == 7 ? 0 : cmd[2];
			const unsigned int steps = (unsigned int)(to > cylinder[unit] ? to - cylinder[unit] : cylinder[unit] - to);
			seeking |= (uint8_t)(1u << unit);
			seek_at[unit] = now + US(6000) * steps + US(100);
			/* always head 0: "Magical DOS" checks that */
			seek_st0[unit] = (uint8_t)(ST0_SEEK | unit | (unit < 2 && ready() ? 0 : ST0_ABNORMAL | ST0_NOT_READY));
			cylinder[unit] = (std::min)(to,(uint8_t)83);
			next = NEVER;
			for (unsigned int i=0;i < 4;i++) if (seeking & (1u << i)) next = (std::min)(next,seek_at[i]);
			break;
		}
		case 8:				/* sense interrupt status */
			for (uint8_t i=0;i < 4;i++) {
				if (!(seek_done & (1u << i))) continue;
				seek_done &= (uint8_t)~(1u << i);
				res[0] = seek_st0[i];
				res[1] = cylinder[i];
				result(2);
				irq = seek_done != 0;
				return;
			}
			res[0] = ST0_INVALID;
			result(1);
			break;
		case 2: case 5: case 6: case 9: case 10: case 12: case 13: case 17: case 25: case 29:
			phase = Execute;
			s0 = s1 = s2 = 0;
			tc = lost = false;
			request = false;
			writing = c == 5 || c == 9 || c == 13 || c == 17 || c == 25 || c == 29;
			pos = 0;
			if (!ready()) {
				finish(ST0_ABNORMAL | ST0_NOT_READY,0,0,now);
				break;
			}
			sectors.clear();
			disk[unit]->track(cylinder[unit],head,sectors);
			if ((c == 5 || c == 9 || c == 13) && disk[unit]->write_protected()) {
				finish(ST0_ABNORMAL,ST1_NW,0,now);
				break;
			}
			find(now);
			break;
		default:
			res[0] = ST0_INVALID;
			result(1);
			break;
	}
}

/* wait for the sector */
void PC88FDC::find(uint64_t now) {
	const uint8_t c = cmd[0] & 31;
	const bool fm = !(cmd[0] & 0x40);

	if (c == 13) {				/* format: from the index hole on, 4 bytes for each sector */
		data.assign((size_t)cmd[3] * 4u,0);
		sector = 0;
		set(now - now % ROTATION + ROTATION,Find);
		return;
	}
	uint64_t best = NEVER;
	uint8_t why = ST1_MA,why2 = 0;
	for (size_t i=0;i < sectors.size();i++) {
		const PC88Sector &s = sectors[i];
		if (s.fm != fm) continue;
		if (s.status == 0xA0) { why = ST1_DE; continue; }	/* CRC error in the ID */
		if (c != 10 && c != 2) {
			why = ST1_ND;
			if (s.r != cmd[4] || s.n != cmd[5] || s.h != cmd[3]) continue;
			if (s.c != cmd[2]) { why2 = s.c == 0xFF ? ST2_BC : ST2_WC; continue; }
		}
		const uint64_t at = arrival(i,sectors.size(),now);
		if (at < best) { best = at; sector = i; }
	}
	if (best == NEVER) {			/* two turns */
		s1 = why;
		s2 = why2;
		set(now + ROTATION * 2u - now % ROTATION,Finish);
		return;
	}
	set(best,Find);
}

/* it is there */
void PC88FDC::begin(uint64_t now) {
	const uint8_t c = cmd[0] & 31;

	if (c == 13) {
		pos = 0;
		request = irq = true;
		set(now + BYTE_TIME,Transfer);
		return;
	}
	const PC88Sector &s = sectors[sector];
	if (c == 10) {				/* read ID */
		cmd[2] = s.c; cmd[3] = s.h; cmd[4] = s.r; cmd[5] = s.n;
		finish(0,0,0,now);
		return;
	}
	if ((c == 6 || c == 12) && s.deleted != (c == 12)) {
		s2 |= ST2_CM;
		if (cmd[0] & 0x20) {		/* skip it */
			if (cmd[4] >= cmd[6]) { finish(ST0_ABNORMAL,ST1_EN,s2,now); return; }
			cmd[4]++;
			find(now);
			return;
		}
	}
	const size_t want = s.n == 0 && cmd[5] == 0 ? cmd[8] : (size_t)128u << (std::min)((unsigned int)(c == 2 ? cmd[5] : s.n),7u);
	data.assign(want,0x4E);
	if (!writing || c == 17 || c == 25 || c == 29) disk[unit]->read(cylinder[unit],head,(unsigned int)sector,data.data(),(unsigned int)(std::min)(want,(size_t)s.size));
	if (s.size == 0 && !writing) { s2 |= ST2_MD; finish(ST0_ABNORMAL,ST1_MA,s2,now); return; }
	pos = 0;
	lost = false;
	if (writing) request = irq = true;
	set(now + BYTE_TIME,Transfer);
}

void PC88FDC::end_of_sector(uint64_t now) {
	const uint8_t c = cmd[0] & 31;

	if (c == 13) {
		finish(0,0,0,now);		/* the image keeps its sectors: only their data are cleared */
		for (size_t i=0;i < sectors.size();i++) {
			std::vector<uint8_t> fill(sectors[i].size,cmd[5]);
			disk[unit]->write(cylinder[unit],head,(unsigned int)i,fill.data(),sectors[i].size);
		}
		return;
	}
	const PC88Sector &s = sectors[sector];
	if (writing && (c == 5 || c == 9)) disk[unit]->write(cylinder[unit],head,(unsigned int)sector,data.data(),(unsigned int)(std::min)(data.size(),(size_t)s.size));
	if (!writing && (s.status & 0xF0) == 0xB0) {	/* CRC error in the data */
		finish(ST0_ABNORMAL,ST1_DE,s2 | ST2_DD,now);
		return;
	}
	if (lost) { finish(ST0_ABNORMAL,ST1_OR,s2,now); return; }
	const bool last = cmd[4] == cmd[6];
	if (tc || (s2 & ST2_CM)) {
		/* where the next one would be */
		if (last) {
			if (cmd[0] & 0x80) { cmd[3] ^= 1; if (head) cmd[2]++; }
			else cmd[2]++;
			cmd[4] = 1;
		}
		else cmd[4]++;
		finish(0,0,s2,now);
		return;
	}
	if (last) {
		if ((cmd[0] & 0x80) && !head) {	/* both sides */
			head = 1;
			cmd[3] ^= 1;
			cmd[4] = 1;
			sectors.clear();
			disk[unit]->track(cylinder[unit],head,sectors);
			find(now);
			return;
		}
		finish(ST0_ABNORMAL,ST1_EN,s2,now);
		return;
	}
	cmd[4]++;
	find(now);
}

void PC88FDC::event(uint64_t now) {
	if (seeking && phase != Execute) {
		next = NEVER;
		for (unsigned int i=0;i < 4;i++) {
			if (!(seeking & (1u << i))) continue;
			if (seek_at[i] <= now) {
				seeking &= (uint8_t)~(1u << i);
				seek_done |= (uint8_t)(1u << i);
				irq = true;
			}
			else next = (std::min)(next,seek_at[i]);
		}
		return;
	}
	switch (work) {
		case Find: begin(now); break;
		case Finish: finish(ST0_ABNORMAL,s1,s2,now); break;
		case EndOfSector: end_of_sector(now); break;
		case Transfer:
			if (request) {		/* the last byte was not taken or given in time */
				if (lost) { request = irq = false; finish(ST0_ABNORMAL,ST1_OR,s2,now); break; }
				lost = true;
				set(now + BYTE_TIME,Transfer);
				break;
			}
			lost = false;
			if (pos >= data.size()) { set(now + BYTE_TIME * 2u,EndOfSector); break; }
			if (tc && writing) { set(now + (data.size() - pos) * BYTE_TIME,EndOfSector); break; }
			request = irq = true;
			set(now + BYTE_TIME,Transfer);
			break;
		default: next = NEVER; break;
	}
}

/* ---- the disk unit's ports ---- */

uint8_t PC88::Sub::in(uint16_t p) {
	switch (p & 0xFF) {
		case 0xF8: m.fdc.terminal_count(clock); return 0xFF;
		case 0xFA: return m.fdc.status();
		case 0xFB: return m.fdc.read(clock);
		case 0xFC: return m.pio_sub.read_a(m.pio_main);
		case 0xFD: return m.pio_sub.read_b(m.pio_main);
		case 0xFE: return (uint8_t)((m.pio_sub.c & 0xF0) | (m.pio_main.c >> 4));
		default: return 0xFF;
	}
}

void PC88::Sub::out(uint16_t p,uint8_t v) {
	switch (p & 0xFF) {
		case 0xFB: m.fdc.write(v,clock); break;
		case 0xFC: m.pio_sub.a = v; break;
		case 0xFD: m.pio_sub.b = v; break;
		case 0xFE: m.pio_sub.c = v; break;
		case 0xFF: m.pio_sub.control(v); break;
		default: break;
	}
}

/* ---- the computer ---- */

PC88::PC88() : cpu(*this),sub(*this) {
	memset(rom,0xFF,sizeof(rom));
	memset(font,0,sizeof(font));
	memset(picture,0,sizeof(picture));
	memset(keys,0xFF,sizeof(keys));
	memset(rd_page,0,sizeof(rd_page));
	memset(wr_page,0,sizeof(wr_page));
	memset(opn,0,sizeof(opn));
	memset(row_char,0,sizeof(row_char));
	memset(row_attr,0,sizeof(row_attr));
	memset(tvram,0,sizeof(tvram));
	memset(gvram,0,sizeof(gvram));
	memset(ext_ram,0,sizeof(ext_ram));
	memset(sub_ram,0,sizeof(sub_ram));
	memset(ram,0,sizeof(ram));
}

void PC88::reset(Mode m_) {
	mode = m_;
	cpu.reset();
	sub.reset();
	sub.clock = cpu.clock;
	fdc.reset();
	pio_main = PC88PIO();
	pio_sub = PC88PIO();
	p30 = p31 = p34 = p35 = p40 = p53 = p70 = pe2 = pe3 = 0;
	p31 = mode == N80 ? 4 : 0;
	p32 = 0x80;
	p71 = 0xFF;
	bank = 3;
	level = mask = 0;
	level_all = irq_vsync = irq_clock = irq_sound = sound_was = false;
	for (unsigned int i=0;i < 9;i++) {
		palette[i][0] = i < 8 && (i & 2) ? 7 : 0;
		palette[i][1] = i < 8 && (i & 4) ? 7 : 0;
		palette[i][2] = i < 8 && (i & 1) ? 7 : 0;
	}
	dma_mode = 0;
	dma_high = false;
	crtc_on = crtc_dma = cursor_on = false;
	rows = 25; columns = 80; rasters = 8; retrace = 7; attributes = 20;
	opn_status = 0;
	timer_at[0] = timer_at[1] = NEVER;
	memset(opn,0,sizeof(opn));
	scan = 0;
	vblank = false;
	row_now = -1;
	next_event = next_line = next_clock = cpu.clock;
	map();
	port_out(0x54,0xFF); port_out(0x54,0x00);
}

/* what is where, in steps of 1 KB */
void PC88::map(void) {
	const bool n80 = (p31 & 4) != 0,ram_mode = (p31 & 2) != 0;

	for (unsigned int i=0;i < 64;i++) {
		const unsigned int a = i * 0x400u;
		rd_page[i] = wr_page[i] = &ram[a];
	}
	for (unsigned int i=0;i < 32;i++) {
		const unsigned int a = i * 0x400u;
		if (pe2 & 0x01) rd_page[i] = &ext_ram[pe3 & 3][a];
		else if (!ram_mode) {
			if (n80) rd_page[i] = a < 0x6000u ? &rom[0x16000u + a] : &rom[0x8000u + (a - 0x6000u)];
			else rd_page[i] = a >= 0x6000u && !(p71 & 1) ? &rom[0xC000u + (p32 & 3) * 0x2000u + (a - 0x6000u)] : &rom[a];
		}
		if (pe2 & 0x10) wr_page[i] = &ext_ram[pe3 & 3][a];
	}
	if (!n80 && !ram_mode) rd_page[32] = wr_page[32] = NULL;	/* the window at 8000h: read(), write() */
	if (mode != V1S && mode != N80 && !(p32 & 0x10)) for (unsigned int i=0;i < 4;i++) rd_page[60 + i] = wr_page[60 + i] = &tvram[i * 0x400u];
	const bool alu = (p32 & 0x40) != 0;
	if (alu ? (p35 & 0x80) != 0 : bank < 3)
		for (unsigned int i=0;i < 16;i++) {
			rd_page[48 + i] = alu ? NULL : &gvram[bank][i * 0x400u];
			wr_page[48 + i] = alu ? NULL : &gvram[bank][i * 0x400u];
		}
}

uint8_t PC88::read(uint16_t a) {
	const uint8_t *p = rd_page[a >> 10];
	if (p != NULL) return p[a & 0x3FF];
	if (a < 0xC000) return ram[(uint16_t)(p70 * 256u + (a & 0x3FF))];
	/* all 3 planes at once: 1 where the color is the one asked for */
	uint8_t v = 0xFF;
	for (unsigned int i=0;i < 3;i++) {
		latch[i] = gvram[i][a & 0x3FFF];
		v &= (p35 & (1u << i)) ? latch[i] : (uint8_t)~latch[i];
	}
	return v;
}

void PC88::write(uint16_t a,uint8_t v) {
	uint8_t *p = wr_page[a >> 10];
	if (p != NULL) { p[a & 0x3FF] = v; return; }
	if (a < 0xC000) { ram[(uint16_t)(p70 * 256u + (a & 0x3FF))] = v; return; }
	a &= 0x3FFF;
	switch ((p35 >> 4) & 3) {
		case 0:
			for (unsigned int i=0;i < 3;i++) switch ((p34 >> i) & 0x11) {
				case 0x00: gvram[i][a] &= (uint8_t)~v; break;
				case 0x01: gvram[i][a] |= v; break;
				case 0x10: gvram[i][a] ^= v; break;
				default: break;
			}
			break;
		case 1: for (unsigned int i=0;i < 3;i++) gvram[i][a] = latch[i]; break;
		case 2: gvram[0][a] = latch[1]; break;
		default: gvram[1][a] = latch[0]; break;
	}
}

void PC88::key(unsigned int row,unsigned int bit,bool down) {
	if (down) keys[row & 15] &= (uint8_t)~(1u << bit);
	else keys[row & 15] |= (uint8_t)(1u << bit);
}

/* The request of the sound chip counts when it comes, not as long as it lasts: handlers allow level 4 again before they clear it */
void PC88::sound_line(void) {
	const bool now = !(p32 & 0x80) && (opn_status & 3);
	irq_sound = now && (irq_sound || !sound_was);
	sound_was = now;
}

/* Interrupt levels: 0 serial, 1 vertical retrace, 2 clock, 4 sound */
unsigned int PC88::pending(void) const {
	unsigned int l = 8;
	if (irq_vsync && (mask & 2)) l = 1;
	else if (irq_clock && (mask & 1)) l = 2;
	else if (irq_sound) l = 4;
	return l < 8 && (level_all || l < level) ? l : 8;
}

uint8_t PC88::acknowledge(void) {
	const unsigned int l = pending();
	if (l == 1) irq_vsync = false;
	if (l == 2) irq_clock = false;
	if (l == 4) irq_sound = false;
	level = 0;		/* nothing more until the handler writes to port E4h */
	level_all = false;
	return (uint8_t)(l * 2u);
}

uint8_t PC88::port_in(uint8_t p) {
	if (p < 0x10) return keys[p];
	switch (p) {
		case 0x20: case 0x21: return p == 0x21 ? 0x05 : 0xFF;	/* serial: ready to send, nothing came */
		case 0x30: return 0xC3;		/* switches: N88-BASIC, 80 x 25 */
		case 0x31: return (uint8_t)(0x39 | (mode == V2 ? 0x40 : mode == V1H ? 0xC0 : 0x80));	/* bit 7: V1, bit 6: high speed */
		case 0x32: return p32;
		case 0x40: return (uint8_t)(0xC2 | (vblank ? 0x20 : 0) | ((cal_data & 1) ? 0x10 : 0));	/* printer, 15 kHz screen, disk unit there */
		case 0x44: return opn_status;
		case 0x45:
			if (opn_reg == 14) return joystick[0];
			if (opn_reg == 15) return joystick[1];
			return opn_reg < 16 ? opn[opn_reg] : 0;
		case 0x50: return 0;
		case 0x51: return (uint8_t)(crtc_on ? 0x10 : 0);
		case 0x5C: return (uint8_t)(0xF8 | (bank < 3 ? 1u << bank : 0u));
		case 0x60: case 0x62: case 0x64: case 0x66: {
			const uint16_t v = dma_address[(p >> 1) & 3];
			dma_high = !dma_high;
			return (uint8_t)(dma_high ? v : v >> 8);
		}
		case 0x68: return 0;
		case 0x6E: return 0xFF;		/* 4 MHz */
		case 0x70: return p70;
		case 0x71: return p71;
		case 0xE2: return (uint8_t)~pe2;
		case 0xE3: return pe3;
		case 0xE8: case 0xE9: return kanji_read(0,p == 0xE9);
		case 0xEC: case 0xED: return kanji_read(1,p == 0xED);
		case 0xFC: return pio_main.read_a(pio_sub);
		case 0xFD: return pio_main.read_b(pio_sub);
		case 0xFE: return (uint8_t)((pio_main.c & 0xF0) | (pio_sub.c >> 4));
		default: return 0xFF;
	}
}

void PC88::port_out(uint8_t p,uint8_t v) {
	if (p >= 0x54 && p <= 0x5B) {
		uint8_t *c = palette[p - 0x54];
		if (!(p32 & 0x20)) { c[2] = (v & 1) ? 7 : 0; c[0] = (v & 2) ? 7 : 0; c[1] = (v & 4) ? 7 : 0; }
		else {
			if (v & 0x80) c = palette[8];
			if (v & 0x40) c[1] = v & 7;
			else { c[2] = v & 7; c[0] = (v >> 3) & 7; }
		}
		for (unsigned int i=0;i < 9;i++) {
			colors[i] = 0;
			for (unsigned int k=0;k < 3;k++) colors[i] = (colors[i] << 8) | (uint32_t)(palette[i][k] * 255u / 7u);
		}
		return;
	}
	switch (p) {
		case 0x10: p40 = (uint8_t)((p40 & 0x7F)); cal_cmd = v; break;
		case 0x30: p30 = v; break;
		case 0x31: p31 = v; map(); break;
		case 0x32: p32 = v; map(); sound_line(); break;
		case 0x34: p34 = v; break;
		case 0x35: p35 = v; map(); break;
		case 0x40:
			calendar(v);
			if (beep != NULL && ((p40 ^ v) & 0xA0)) beep(cpu.clock,(v & 0x20) != 0,(v & 0x80) != 0);
			p40 = v;
			break;
		case 0x44: opn_reg = v; break;
		case 0x45: opn_write(opn_reg,v); break;
		case 0x50: crtc_data(v); break;
		case 0x51: crtc_command(v); break;
		case 0x52:
			palette[8][2] = (v & 0x10) ? 7 : 0; palette[8][0] = (v & 0x20) ? 7 : 0; palette[8][1] = (v & 0x40) ? 7 : 0;
			colors[8] = ((palette[8][0] ? 0xFFu : 0) << 16) | ((palette[8][1] ? 0xFFu : 0) << 8) | (palette[8][2] ? 0xFFu : 0);
			break;
		case 0x53: p53 = v; break;
		case 0x5C: case 0x5D: case 0x5E: case 0x5F: bank = p & 3; map(); break;
		case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67: {
			uint16_t &x = (p & 1) ? dma_count[(p >> 1) & 3] : dma_address[(p >> 1) & 3];
			x = dma_high ? (uint16_t)((x & 0xFF) | (v << 8)) : (uint16_t)((x & 0xFF00) | v);
			dma_high = !dma_high;
			if ((dma_mode & 0x80) && ((p >> 1) & 3) == 2) { /* channel 2 loads itself from channel 3 */
				dma_address[3] = dma_address[2];
				dma_count[3] = dma_count[2];
			}
			break;
		}
		case 0x68: dma_mode = v; dma_high = false; break;
		case 0x70: p70 = v; break;
		case 0x71: p71 = v; map(); break;
		case 0x78: p70++; break;
		case 0xE2: pe2 = v; map(); break;
		case 0xE3: pe3 = v; map(); break;
		case 0xE4: level = v & 7; level_all = (v & 8) != 0; break;
		case 0xE6:
			mask = v & 7;
			if (!(mask & 1)) irq_clock = false;
			if (!(mask & 2)) irq_vsync = false;
			break;
		case 0xE8: kanji_address[0] = (uint16_t)((kanji_address[0] & 0xFF00) | v); break;
		case 0xE9: kanji_address[0] = (uint16_t)((kanji_address[0] & 0xFF) | (v << 8)); break;
		case 0xEC: kanji_address[1] = (uint16_t)((kanji_address[1] & 0xFF00) | v); break;
		case 0xED: kanji_address[1] = (uint16_t)((kanji_address[1] & 0xFF) | (v << 8)); break;
		case 0xFC: pio_main.a = v; break;
		case 0xFD: pio_main.b = v; break;
		case 0xFE: pio_main.c = v; break;
		case 0xFF: pio_main.control(v); break;
		default: break;
	}
}

/* The address is the line and the number of the character, whose bits are those of its JIS code in another order.
 * ROM 1 has the rows 21h-28h and 30h-4Fh, ROM 2 50h-74h. Block 0 has the 8x8 and 8x16 characters */
uint8_t PC88::kanji_read(unsigned int which,bool left) const {
	const uint16_t a = kanji_address[which];
	const unsigned int number = a >> 4,l = number & 31;
	unsigned int jis;

	if (number >= 0x400) {
		const unsigned int h = (number >> 5) & 31;
		jis = ((which ? (h < 16 ? 0x60u : 0x40u) : (h < 16 ? 0x40u : 0x20u)) + h) << 8 | (number >> 10) << 5 | l;
	}
	else if (number >= 0x100) {
		const unsigned int h = (number >> 5) & 7;
		jis = (which ? 0x70u + h : (h ? 0x20u : 0x28u) + h) << 8 | (number >> 8) << 5 | l;
	}
	else {
		const unsigned int n = a * 2u + (left ? 0u : 1u);
		if (which) return 0xFF;
		return n < 0x800 ? font[(n >> 3) * 16u + (n & 7) * 2u] : (n >= 0x1000 ? font[n - 0x1000u] : 0xFF);
	}
	const uint8_t *k = kanji != NULL ? kanji(jis) : NULL;
	return k != NULL ? k[(a & 15u) * 2u + (left ? 0u : 1u)] : 0xFF;
}

/* uPD1990A: the command and data are in port 10h, the strobe and clock in port 40h */
void PC88::calendar(uint8_t v) {
	if ((v & 2) && !(p40 & 2)) {
		if ((cal_cmd & 7) == 3) {	/* read the time: 40 bits */
			const time_t t = time(NULL);
			const struct tm *l = localtime(&t);
			auto bcd = [](int x) { return (uint64_t)((x / 10) * 16 + x % 10); };
			cal_data = bcd(l->tm_sec) | (bcd(l->tm_min) << 8) | (bcd(l->tm_hour) << 16) | (bcd(l->tm_mday) << 24) |
				((uint64_t)(((l->tm_mon + 1) << 4) | l->tm_wday) << 32);
		}
	}
	if ((v & 4) && !(p40 & 4)) cal_data = (cal_data >> 1) | ((uint64_t)((cal_cmd >> 3) & 1) << 39);
}

/* ---- sound chip: registers and timers. The sound itself is made elsewhere ---- */

void PC88::opn_write(uint8_t reg,uint8_t v) {
	const uint8_t before = opn[0x27];

	opn[reg] = v;
	if (reg == 0x27) {
		if (v & 0x10) opn_status &= (uint8_t)~1;
		if (v & 0x20) opn_status &= (uint8_t)~2;
		sound_line();
		for (unsigned int i=0;i < 2;i++) {
			const uint8_t bit = (uint8_t)(1u << i);
			if (!(v & bit)) timer_at[i] = NEVER;
			else if (!(before & bit)) timer_at[i] = cpu.clock + (i ? 1152u * (256u - opn[0x26]) : 72u * (1024u - ((opn[0x24] << 2) | (opn[0x25] & 3))));
		}
		next_event = (std::min)(next_event,(std::min)(timer_at[0],timer_at[1]));
	}
	if (sound != NULL) sound(cpu.clock,reg,v);
}

void PC88::timers(void) {
	for (unsigned int i=0;i < 2;i++) while (timer_at[i] <= cpu.clock) {
		if (opn[0x27] & (4u << i)) opn_status |= (uint8_t)(1u << i);
		timer_at[i] += i ? 1152u * (256u - opn[0x26]) : 72u * (1024u - ((opn[0x24] << 2) | (opn[0x25] & 3)));
		sound_line();
	}
}

/* ---- text: uPD3301 and the DMA controller ---- */

void PC88::crtc_command(uint8_t v) {
	crtc_cmd = v >> 5;
	crtc_pos = 0;
	switch (crtc_cmd) {
		case 0: crtc_on = crtc_dma = false; cursor_on = false; break;	/* reset: 5 parameters follow */
		case 1: crtc_on = true; crtc_reverse = (v & 1) != 0; break;
		case 4: cursor_on = (v & 1) != 0; break;			/* 2 parameters: position */
		default: break;
	}
}

void PC88::crtc_data(uint8_t v) {
	if (crtc_cmd == 0 && crtc_pos < 5) {
		crtc_par[crtc_pos] = v;
		switch (crtc_pos) {
			case 0: columns = (std::min)((v & 0x7Fu) + 2u,80u); break;
			case 1: rows = (v & 0x3Fu) + 1u; break;
			case 2: rasters = (v & 0x1Fu) + 1u; break;
			case 3: retrace = ((v >> 5) & 7u) + 1u; break;
			default: text_mode = v >> 5; attributes = (v & 0x1Fu) + 1u; break;
		}
	}
	else if (crtc_cmd == 4) {
		if (crtc_pos == 0) cursor_x = v; else if (crtc_pos == 1) cursor_y = v;
	}
	if (crtc_pos < 255) crtc_pos++;
}

uint8_t PC88::dma_read(uint16_t a) const {
	/* always the text RAM: port 32h only takes it away from the CPU */
	if (a >= 0xF000 && mode != V1S && mode != N80) return tvram[a & 0xFFF];
	return ram[a];
}

/* Attributes: bits 0-2 color, 3 graphic characters, 4 reverse, 5 secret, 6 underline, 7 upper line */
enum { AT_GRAPH = 8, AT_REVERSE = 16, AT_SECRET = 32, AT_UNDER = 64, AT_UPPER = 128 };

void PC88::text_row(unsigned int row) {
	const bool color = !(p30 & 2) && (text_mode & 2);
	const unsigned int pairs = (text_mode & 1) ? 0u : (std::min)(attributes,20u);
	const bool skip = (crtc_par[2] & 0x80) != 0;	/* only every second row has text (Sorcerian: 13 rows of data for 25) */
	const uint32_t base = (skip ? row / 2u : row) * (columns + pairs * 2u);
	const bool on = crtc_on && (dma_mode & 4) && !(p53 & 1) && !(skip && (row & 1u));
	const bool blink = (frames & 32) != 0;
	uint8_t change[128] = {};
	uint8_t pair[40];

	/* If a frame needs more bytes than the count of the DMA channel, they begin again at the first one with
	 * "auto load"; with "TC stop" there are no more */
	const uint32_t length = (dma_count[2] & 0x3FFFu) + 1u;
	auto fetch = [&](uint32_t n) -> uint8_t {
		if (n >= length) {
			if (dma_mode & 0x80) n %= length;
			else if (dma_mode & 0x40) return 0;
		}
		return dma_read((uint16_t)(dma_address[2] + n));
	};

	if (row == 0) attr_now = 7;
	for (unsigned int i=0;i < columns;i++) row_char[i] = on ? fetch(base + i) : 0;
	for (unsigned int i=columns;i < 80;i++) row_char[i] = 0;
	for (unsigned int i=0;i < pairs * 2u;i++) pair[i] = fetch(base + columns + i);
	for (unsigned int i=pairs;i-- > 0;) change[pair[i * 2u] & 127] = 1;
	change[0] = 1;		/* the first pair counts from the start of the line in any case */
	unsigned int next = 0;
	for (unsigned int x=0;x < 80;x++) {
		if (change[x] && next < pairs) {
			const uint8_t v = pair[next * 2u + 1u];
			next++;
			if (color && (v & 8)) attr_now = (uint8_t)((attr_now & ~(7 | AT_GRAPH)) | (v >> 5) | ((v & 0x10) ? AT_GRAPH : 0));
			else {
				attr_now = (uint8_t)(color ? attr_now & (7 | AT_GRAPH) : 7 | ((v & 0x80) ? AT_GRAPH : 0));
				if (v & 4) attr_now |= AT_REVERSE;
				if ((v & 1) || ((v & 2) && blink)) attr_now |= AT_SECRET;
				if (v & 0x20) attr_now |= AT_UNDER;
				if (v & 0x10) attr_now |= AT_UPPER;
			}
		}
		row_attr[x] = attr_now;
	}
	if (on && cursor_on && row == cursor_y && cursor_x < 80 && (!(crtc_par[2] & 0x20) || (frames & 16))) {
		if (crtc_par[2] & 0x40) row_attr[cursor_x] ^= AT_REVERSE;
		else row_attr[cursor_x] ^= AT_UNDER;
	}
	if (!on) memset(row_attr,7,sizeof(row_attr));
}

/* two lines of the picture */
void PC88::draw(unsigned int y) {
	static const uint32_t digital[8] = { 0x000000,0x0000FF,0xFF0000,0xFF00FF,0x00FF00,0x00FFFF,0xFFFF00,0xFFFFFF };
	const unsigned int height = rasters > 10u ? rasters : rasters * 2u;	/* of a row, in lines of 400 */
	const bool graphics = (p31 & 8) != 0,color = (p31 & 0x10) != 0,lines400 = !(p31 & 1) && !color;
	const bool wide = !(p30 & 1);

	for (unsigned int half=0;half < 2;half++) {
		const unsigned int py = y * 2u + half;
		const unsigned int row = py / height,in_row = py % height;
		uint32_t *to = picture[py];

		if (row < rows && (int)row != row_now) { row_now = (int)row; text_row(row); }
		for (unsigned int x=0;x < 80;x++) {
			uint8_t text = 0,at = 7;
			if (row < rows) {
				const unsigned int cx = wide ? x & ~1u : x;
				const uint8_t c = row_char[cx];
				at = row_attr[cx];
				if (at & AT_GRAPH) {
					const unsigned int block = in_row / 4u;
					if (block < 4) text = (uint8_t)(((c >> block) & 1 ? 0xF0 : 0) | ((c >> (block + 4u)) & 1 ? 0x0F : 0));
				}
				else if (in_row < 16) text = font[c * 16u + in_row];
				if (at & AT_SECRET) text = 0;
				if ((at & AT_UPPER) && in_row == 0) text = 0xFF;
				if ((at & AT_UNDER) && in_row == height - 1u) text = 0xFF;
				if (at & AT_REVERSE) text = (uint8_t)~text;
				if (crtc_reverse) text = (uint8_t)~text;
				if (wide) { /* half of the character, twice as wide */
					const uint8_t part = (x & 1) ? text & 15 : text >> 4;
					text = 0;
					for (unsigned int i=0;i < 4;i++) if (part & (8u >> i)) text |= (uint8_t)(0xC0u >> (i * 2u));
				}
			}
			const uint32_t ink = digital[at & 7];
			uint8_t g[3] = { 0,0,0 };
			const unsigned int a = y * 80u + x;
			if (graphics) {
				if (color) for (unsigned int i=0;i < 3;i++) g[i] = gvram[i][a];
				else if (lines400) { if (py < 200) g[0] = (p53 & 2) ? 0 : gvram[0][py * 80u + x]; else g[0] = (p53 & 4) ? 0 : gvram[1][(py - 200u) * 80u + x]; }
				else for (unsigned int i=0;i < 3;i++) if (!(p53 & (2u << i))) g[0] |= gvram[i][a];
			}
			for (unsigned int i=0;i < 8;i++) {
				const uint8_t bit = (uint8_t)(0x80u >> i);
				if (text & bit) *to++ = ink;
				else if (color) *to++ = graphics ? colors[((g[0] & bit) ? 1 : 0) | ((g[1] & bit) ? 2 : 0) | ((g[2] & bit) ? 4 : 0)] : colors[8];
				else *to++ = (g[0] & bit) ? ink : colors[8];
			}
		}
	}
}

/* ---- time ---- */

/* one line of the 15 kHz screen */
void PC88::line(void) {
	const unsigned int total = (std::max)((rows + retrace) * (rasters > 10u ? rasters / 2u : rasters),201u);

	if (scan < 200) draw(scan);
	scan++;
	if (scan == 200) {
		vblank = true;
		frames++;
		frame_time = (uint32_t)(next_line - frame_start);
		frame_start = next_line;
		row_now = -1;
		if (mask & 2) irq_vsync = true;
	}
	if (scan >= total) {
		scan = 0;
		vblank = false;
	}
	next_line += 250;	/* 15.98 kHz */
}

void PC88::events(void) {
	while (next_line <= cpu.clock) line();
	while (next_clock <= cpu.clock) {
		if (mask & 1) irq_clock = true;
		next_clock += PC88_CLOCK / 600u;
	}
	timers();
	next_event = (std::min)((std::min)(next_line,next_clock),(std::min)(timer_at[0],timer_at[1]));
}

void PC88::run(uint64_t until) {
	while (cpu.clock < until) {
		if (cpu.clock >= next_event) events();
		if (cpu.iff1 && !cpu.ei && pending() < 8) cpu.clock += cpu.irq();
		if (trace != NULL) trace(*this);
		cpu.clock += cpu.step();
		while (sub.clock < cpu.clock) {
			if (sub.clock >= fdc.next) fdc.event(sub.clock);
			if (fdc.irq && sub.iff1 && !sub.ei) sub.clock += sub.irq();
			if (sub.halted && !fdc.irq) { sub.clock = (std::min)((std::max)(fdc.next,sub.clock + 4u),cpu.clock); if (sub.clock >= cpu.clock) break; continue; }
			sub.clock += sub.step();
		}
	}
}

/* ---- save states ---- */

static void z80_state(PC88State &s,Z80 &z) {
	s(z.r); s(z.alt); s(z.ix); s(z.iy); s(z.sp); s(z.pc); s(z.wz);
	s(z.i); s(z.rr); s(z.im); s(z.iff1); s(z.iff2); s(z.halted); s(z.ei); s(z.ld_a_ir); s(z.q);
}

bool PC88FDC::state(PC88State &s) {
	uint32_t n = (uint32_t)sectors.size(),size = (uint32_t)data.size(),at = (uint32_t)pos,which = (uint32_t)sector;

	s(irq); s(next); s(phase); s(work); s(cmd); s(res); s(cmd_len); s(cmd_need); s(result_len); s(result_pos);
	s(unit); s(head); s(cylinder); s(seek_st0); s(seeking); s(seek_done); s(seek_at); s(s0); s(s1); s(s2);
	s(request); s(tc); s(writing); s(lost); s(n); s(size); s(at); s(which);
	if (n > 256 || size > 0x10000 || at > size || cmd_len > 8 || cmd_need > 9 || result_pos > 7 || result_len > 7 || unit > 3 || head > 1 ||
		phase > Result || work > Finish || (which >= n && (work == Transfer || work == EndOfSector || work == Find) && (cmd[0] & 31) != 13)) return false;
	sectors.resize(n);
	data.resize(size);
	pos = at;
	sector = which;
	for (uint32_t i=0;i < n;i++) s(sectors[i]);
	if (size) s.bytes(data.data(),size);
	return true;
}

#include "pc88_rom.h"

void PC88_BuiltInROM(uint8_t *rom) {
	const uint8_t *p = pc88_rom;
	memset(rom,0xFF,PC88_ROM_SIZE);
	while (p[2] != 0xFF) {
		const size_t at = (size_t)p[0] | (size_t)p[1] << 8 | (size_t)p[2] << 16,size = (size_t)p[3] | (size_t)p[4] << 8;
		memcpy(rom + at,p + 5,size);
		p += 5 + size;
	}
}

bool PC88::state(PC88State &s) {
	s(mode);
	z80_state(s,cpu); s(cpu.clock);
	z80_state(s,sub); s(sub.clock);
	if (!fdc.state(s)) return false;
	s(ram); s(tvram); s(gvram); s(ext_ram); s(sub_ram);
	s(pio_main); s(pio_sub); s(keys);
	s(p30); s(p31); s(p32); s(p34); s(p35); s(p40); s(p53); s(p70); s(p71); s(pe2); s(pe3); s(bank); s(latch);
	s(level); s(mask); s(level_all); s(irq_vsync); s(irq_clock); s(irq_sound); s(sound_was);
	s(palette); s(colors); s(kanji_address);
	s(dma_mode); s(dma_high); s(dma_address); s(dma_count);
	s(crtc_cmd); s(crtc_pos); s(crtc_par); s(crtc_on); s(crtc_reverse); s(crtc_dma); s(cursor_x); s(cursor_y); s(cursor_on);
	s(rows); s(columns); s(rasters); s(retrace); s(attributes); s(text_mode);
	s(row_char); s(row_attr); s(attr_now); s(row_now);
	s(frames); s(next_line); s(next_clock); s(next_event); s(frame_start); s(scan); s(vblank);
	s(opn_reg); s(opn); s(opn_status); s(timer_at); s(cal_shift); s(cal_cmd); s(cal_data);
	if (mode > N80 || bank > 3 || scan > 1000 || rasters == 0 || rasters > 32 || retrace > 64 || rows > 64 || columns > 80 || attributes > 20 || crtc_pos > 5) return false;
	map();
	return true;
}
