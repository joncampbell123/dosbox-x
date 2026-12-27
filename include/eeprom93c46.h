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


/* 93C46 serial EEPROM: 64 words of 16 bits, with the settings of a network card (ne2000.cpp, rtl8139.cpp) */

#ifndef DOSBOX_EEPROM93C46_H
#define DOSBOX_EEPROM93C46_H

#include <stdint.h>

class EEPROM_93C46 {
public:
	uint16_t data[64] = {};

	/* power on, the contents stay */
	void Reset(void) {
		cs = clk = false;
		out = true;
		write_enable = false;
		Deselect();
	}
	/* the data out pin */
	bool DataOut(void) const { return out; }
	/* levels of chip select, clock and data in */
	void SetPins(bool newcs,bool newclk,bool di) {
		const bool oldcs = cs,oldclk = clk;

		cs = newcs;
		clk = newclk;
		if (!cs) {
			if (oldcs) Program();
			Deselect();
		}
		else if (clk && !oldclk) {
			Clock(di);
		}
	}
	/* save states, s(pointer,size) reads or writes */
	template <class S> void State(S &s) {
		uint8_t f[5] = { cs, clk, out, write_enable, started };
		uint32_t b = bits;
		s(data,sizeof(data)); s(f,sizeof(f)); s(&b,sizeof(b)); s(&shift,sizeof(shift)); s(&rdata,sizeof(rdata));
		cs = f[0] != 0; clk = f[1] != 0; out = f[2] != 0; write_enable = f[3] != 0; started = f[4] != 0;
		bits = b;
	}
private:
	bool cs = false;
	bool clk = false;
	bool out = true;
	bool write_enable = false;
	bool started = false;
	unsigned int bits = 0;		/* received after the start bit */
	uint32_t shift = 0;		/* opcode (2), address (6), data (16) */
	uint16_t rdata = 0;

	unsigned int Opcode(void) const { return (shift >> 22u) & 3u; }
	unsigned int Address(void) const { return (shift >> 16u) & 0x3Fu; }

	void Deselect(void) {
		started = false;
		bits = 0;
		shift = 0;
		out = true; /* not driven, or ready */
	}
	void Clock(bool di) {
		if (!started) {
			started = di;
			return;
		}
		if (bits >= 8 && Opcode() == 2) { /* read, runs on into the next word */
			const unsigned int n = bits - 8u;
			if ((n & 15u) == 0) rdata = data[(Address() + (n >> 4u)) & 0x3Fu];
			out = (rdata >> (15u - (n & 15u))) & 1u;
			bits++;
			return;
		}
		if (bits < 24) {
			if (di) shift |= 1u << (23u - bits);
			bits++;
			if (bits == 8 && Opcode() == 2) out = false; /* dummy bit */
		}
	}
	/* the chip programs after chip select has gone low */
	void Program(void) {
		if (!started || bits < 8) return;

		const uint16_t val = (uint16_t)shift;
		const unsigned int a = Address();

		switch (Opcode()) {
			case 0:
				if ((a >> 4u) == 3) write_enable = true;
				else if ((a >> 4u) == 0) write_enable = false;
				else if (write_enable && ((a >> 4u) == 2 || bits == 24)) { /* erase or write all */
					for (uint16_t &w : data) w = ((a >> 4u) == 2) ? 0xFFFF : val;
				}
				break;
			case 1:
				if (write_enable && bits == 24) data[a] = val;
				break;
			case 3:
				if (write_enable) data[a] = 0xFFFF;
				break;
			default:
				break;
		}
	}
};

#endif
