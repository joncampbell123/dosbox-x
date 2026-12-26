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

#ifndef DOSBOX_PC88_H
#define DOSBOX_PC88_H

/* NEC PC-8801 mkIISR: the computer with its disk unit. pc88.cpp has it without anything of DOSBox-X, so that
 * src/tools/pc88test can run it alone; pc88_dosbox.cpp connects it.
 *
 * Time is counted in T states of the main CPU, 3.9936 MHz. */

#include <stddef.h>
#include <stdint.h>
#include <vector>
#include "z80.h"

#define PC88_CLOCK		3993600u
#define PC88_WIDTH		640
#define PC88_HEIGHT		400
#define PC88_ROM_SIZE		0x1C000u	/* the usual file with all ROMs */

struct PC88Sector {
	uint8_t c,h,r,n;
	bool fm,deleted;
	uint8_t status;			/* as in D88 images, 0 = good */
	uint16_t size;			/* bytes there are */
};

/* a disk in a drive */
class PC88Disk {
public:
	virtual ~PC88Disk() {}
	virtual bool write_protected(void) = 0;
	virtual bool track(unsigned int cylinder,unsigned int head,std::vector<PC88Sector> &sectors) = 0;
	virtual bool read(unsigned int cylinder,unsigned int head,unsigned int index,uint8_t *data,unsigned int size) = 0;
	virtual bool write(unsigned int cylinder,unsigned int head,unsigned int index,const uint8_t *data,unsigned int size) = 0;
};

/* saves or loads the state: bytes() copies them out or in */
class PC88State {
public:
	virtual ~PC88State() {}
	virtual void bytes(void *p,size_t size) = 0;
	template <class T> void operator()(T &v) { bytes(&v,sizeof(v)); }
};

class PC88;

/* uPD765 of the disk unit, without DMA. Time is that of the disk unit's CPU */
class PC88FDC {
public:
	PC88Disk *disk[2] = { NULL,NULL };
	bool irq = false;
	uint64_t next = ~(uint64_t)0;	/* when event() is due */

	void reset(void);
	uint8_t status(void) const;
	uint8_t read(uint64_t now);
	void write(uint8_t v,uint64_t now);
	void terminal_count(uint64_t now);
	void event(uint64_t now);
	bool state(PC88State &s);

private:
	enum Phase : uint8_t { Command, Execute, Result };
	enum Work : uint8_t { None, Find, Transfer, EndOfSector, Finish };
	enum { ST0_ABNORMAL = 0x40, ST0_INVALID = 0x80, ST0_SEEK = 0x20, ST0_NOT_READY = 0x08,
		ST1_MA = 0x01, ST1_NW = 0x02, ST1_ND = 0x04, ST1_OR = 0x10, ST1_DE = 0x20, ST1_EN = 0x80,
		ST2_MD = 0x01, ST2_BC = 0x02, ST2_WC = 0x10, ST2_DD = 0x20, ST2_CM = 0x40 };

	void start(uint64_t now);
	void find(uint64_t now);
	void begin(uint64_t now);
	void end_of_sector(uint64_t now);
	void finish(uint8_t s0,uint8_t s1,uint8_t s2,uint64_t now);
	void result(unsigned int n) { phase = Result; result_len = (uint8_t)n; result_pos = 0; }
	bool ready(void) const { return unit < 2 && disk[unit] != NULL; }
	void set(uint64_t at,Work w) { next = at; work = w; }
	uint64_t arrival(size_t index,size_t count,uint64_t now) const;

	Phase phase = Command;
	Work work = None;
	uint8_t cmd[9] = {},res[7] = {};
	uint8_t cmd_len = 0,cmd_need = 0,result_len = 0,result_pos = 0;
	uint8_t unit = 0,head = 0,cylinder[4] = {};
	uint8_t seek_st0[4] = {};
	uint8_t seeking = 0,seek_done = 0;	/* bits of the drives */
	uint64_t seek_at[4] = {};
	uint8_t s0 = 0,s1 = 0,s2 = 0;
	std::vector<PC88Sector> sectors;
	std::vector<uint8_t> data;
	size_t pos = 0,sector = 0;
	bool request = false,tc = false,writing = false,lost = false;
	uint8_t id = 0;
};

/* the 8255 of one side. Port A is wired to the port B of the other side, and the halves of the ports C to each other */
struct PC88PIO {
	uint8_t a = 0,b = 0,c = 0;
	bool in_a = true,in_b = true;		/* the direction */
	void control(uint8_t v) {
		if (v & 0x80) {
			a = b = c = 0;
			in_a = (v & 0x10) != 0;
			in_b = (v & 0x02) != 0;
		}
		else if (v & 1) c |= (uint8_t)(1u << ((v >> 1) & 7));
		else c &= (uint8_t)~(1u << ((v >> 1) & 7));
	}
	uint8_t read_a(const PC88PIO &other) const { return !in_a ? a : (other.in_b ? 0xFF : other.b); }
	uint8_t read_b(const PC88PIO &other) const { return !in_b ? b : (other.in_a ? 0xFF : other.a); }
};

class PC88 {
public:
	enum Mode : uint8_t { V1S, V1H, V2, N80 };

	PC88();
	void reset(Mode m);
	void run(uint64_t until);		/* until this time */
	uint64_t now(void) const { return cpu.clock; }
	uint8_t opn_register(uint8_t reg) const { return opn[reg]; }
	void key(unsigned int row,unsigned int bit,bool down);
	bool state(PC88State &s);		/* false: damaged */

	uint8_t rom[PC88_ROM_SIZE];		/* before reset(). See the offsets in pc88.cpp */
	uint8_t font[4096];			/* 8x16 */
	const uint8_t *(*kanji)(unsigned int jis) = NULL;	/* 16x16: 32 bytes */
	PC88FDC fdc;

	uint32_t picture[PC88_HEIGHT][PC88_WIDTH];	/* 00RRGGBB */
	uint32_t frames = 0;			/* pictures done */
	uint32_t frame_time = 62500;		/* of the last one */

	/* the connection to the world */
	void (*sound)(uint64_t when,unsigned int reg,uint8_t v) = NULL;
	void (*beep)(uint64_t when,bool tone,bool level) = NULL;	/* port 40h: 2400 Hz, and the loudspeaker itself */
	uint8_t joystick[2] = { 0xFF,0xFF };
	void (*trace)(PC88 &m) = NULL;		/* before each instruction of the main CPU */

	class Main : public Z80 {
	public:
		explicit Main(PC88 &m_) : m(m_) {}
		uint64_t clock = 0;
		uint8_t peek(uint16_t a) { return m.read(a); }
	protected:
		uint8_t rd(uint16_t a) override { return m.read(a); }
		void wr(uint16_t a,uint8_t v) override { m.write(a,v); }
		uint8_t in(uint16_t p) override { return m.port_in((uint8_t)p); }
		void out(uint16_t p,uint8_t v) override { m.port_out((uint8_t)p,v); }
		uint8_t acknowledge(void) override { return m.acknowledge(); }
	private:
		PC88 &m;
	};
	class Sub : public Z80 {
	public:
		explicit Sub(PC88 &m_) : m(m_) {}
		uint64_t clock = 0;
		uint8_t peek(uint16_t a) { return rd(a); }
	protected:
		uint8_t rd(uint16_t a) override { return a < 0x2000 ? m.rom[0x14000u + a] : (a >= 0x4000 && a < 0x8000 ? m.sub_ram[a - 0x4000u] : 0xFF); }
		void wr(uint16_t a,uint8_t v) override { if (a >= 0x4000 && a < 0x8000) m.sub_ram[a - 0x4000u] = v; }
		uint8_t in(uint16_t p) override;
		void out(uint16_t p,uint8_t v) override;
		uint8_t acknowledge(void) override { return 0; }
	private:
		PC88 &m;
	};
	Main cpu;
	Sub sub;

	uint8_t ram[0x10000],tvram[0x1000],gvram[3][0x4000],ext_ram[4][0x8000],sub_ram[0x4000];

private:
	friend class Main;
	friend class Sub;

	uint8_t read(uint16_t a);
	void write(uint16_t a,uint8_t v);
	uint8_t port_in(uint8_t p);
	void port_out(uint8_t p,uint8_t v);
	uint8_t acknowledge(void);
	void map(void);
	void sound_line(void);
	unsigned int pending(void) const;	/* interrupt level that is to be accepted, 8 = none */
	void events(void);
	void line(void);
	void text_row(unsigned int row);
	void draw(unsigned int y);
	uint8_t dma_read(uint16_t a) const;
	void crtc_command(uint8_t v);
	void crtc_data(uint8_t v);
	void opn_write(uint8_t reg,uint8_t v);
	void timers(void);
	uint8_t kanji_read(unsigned int which,bool left) const;
	void calendar(uint8_t v);

	Mode mode = V2;
	const uint8_t *rd_page[64];		/* 1 KB each. NULL: see read() */
	uint8_t *wr_page[64];
	PC88PIO pio_main,pio_sub;

	uint8_t keys[16];
	uint8_t p30 = 0,p31 = 0,p32 = 0,p34 = 0,p35 = 0,p40 = 0,p53 = 0,p70 = 0,p71 = 0xFF,pe2 = 0,pe3 = 0;
	uint8_t bank = 3;			/* C000h: plane 0-2, 3 = RAM */
	uint8_t latch[3] = {};
	uint8_t level = 0,mask = 0;		/* interrupts: ports E4h, E6h */
	bool level_all = false,irq_vsync = false,irq_clock = false,irq_sound = false,sound_was = false;
	uint8_t palette[9][3] = {};		/* R G B, 0-7. [8]: background */
	uint32_t colors[9] = {};
	uint16_t kanji_address[2] = {};

	uint8_t dma_mode = 0;
	bool dma_high = false;
	uint16_t dma_address[4] = {},dma_count[4] = {};

	uint8_t crtc_cmd = 0,crtc_pos = 0,crtc_par[5] = {};
	bool crtc_on = false,crtc_reverse = false,crtc_dma = false;
	uint8_t cursor_x = 0,cursor_y = 0;
	bool cursor_on = false;
	unsigned int rows = 25,columns = 80,rasters = 8,retrace = 7,attributes = 20;
	uint8_t text_mode = 0;

	uint8_t row_char[80],row_attr[80];	/* attributes: see text_row() */
	uint8_t attr_now = 0;
	int row_now = -1;

	uint64_t next_line = 0,next_clock = 0,next_event = 0,frame_start = 0;
	unsigned int scan = 0;			/* line of the picture */
	bool vblank = false;

	uint8_t opn_reg = 0,opn[256];
	uint8_t opn_status = 0;
	uint64_t timer_at[2] = { ~(uint64_t)0,~(uint64_t)0 };

	uint8_t cal_shift = 0,cal_cmd = 0;
	uint64_t cal_data = 0;
};

/* our own ROMs (src/tools/pc88rom), for programs that do not need BASIC. Fills the PC88_ROM_SIZE bytes */
void PC88_BuiltInROM(uint8_t *rom);

#endif
