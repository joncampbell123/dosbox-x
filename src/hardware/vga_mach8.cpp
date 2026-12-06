/*
 *  Copyright (C) 2026  The DOSBox Team
 *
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

/* ATI Mach8 (ATI 38800) 8514/A compatible accelerator, as on the ATI Graphics Ultra (machine=svga_ati_mach8):
 * a 28800 VGA (vga_ati.cpp) with its own memory, plus the Mach8 with 1MB of its own. The monitor shows either
 * the VGA or the Mach8 ("passthrough").
 *
 * References: "IBM 8514/A" (WHATVGA 8514A.TXT) and "ATI Technologies Super VGA Chipsets" (WHATVGA notes),
 * Mach8 registers.
 *
 * Emulated so far:
 * - 8514/A display registers 02E8h-22E8h (CRTC), ADVFUNC_CNTL 4AE8h (passthrough, clock), SUBSYS_CNTL/
 *   SUBSYS_STAT 42E8h, DISP_STAT 02E8h, the DAC at 02EAh-02EDh (the board has one DAC, shared with the VGA)
 * - 8514/A drawing engine 82E8h-E2E8h, with the S3 8514 compatible engine in vga_xga.cpp
 * - Mach8 ATI mode display (CLOCK_SEL 4AEEh, CRT pitch/offset 26EEh/2AEEh/2EEEh), graphics engine pitch/offset
 *   (76EEh, 6EEEh/72EEh), configuration status 12EEh/16EEh
 * - CRTC shadow sets and their locks (5AEEh, 46EEh), as the ATI Graphics Ultra BIOS and the ATI drivers use them
 * - ATI extended drawing engine (DP_CONFIG CEEEh, blits, spans, lines, patterns), see "ATI extended engine" below
 * See MACH8-TODO.md.
 *
 * ATI Mach32 (ATI 68800-3, machine=svga_ati_mach32) is done here as well: the same engine, but one memory for the VGA and
 * the accelerator (the VGA memory, 1-4MB), the Mach32 configuration registers, the linear memory aperture (MEM_CFG
 * 5EEEh), the hardware cursor, the ATI68875 / ATI68860 DAC registers and the ROM BIOS services 64h-70h. 4, 8, 16 and
 * 24 bpp: the engine draws two pixels per byte in 4 bpp (in the order of Mach32_Packed4Byte) and 16-bit pixels in 16 bpp,
 * 24 bpp is drawn as 8 bpp by the driver.
 * Reference: "ATI Programmer's Guide to the Mach32 Registers" (REG688000-15). See MACH32-TODO.md. */

#include "dosbox.h"
#include "logging.h"
#include "setup.h"
#include "vga.h"
#include "inout.h"
#include "mem.h"
#include "pic.h"
#include "regs.h"
#include "callback.h"
#include "pci_bus.h"

extern Bitu VGA_BIOS_Size;

#include <algorithm>
#include <string.h>
#include <vector>

/* one set of CRT controller registers: 0 the primary set, 1 and 2 the shadow sets for the 8514/A 640x480 and
 * 1024x768 modes */
struct Mach8CRTC {
	uint16_t	h_total,h_disp,h_sync_strt,h_sync_wid;
	uint16_t	v_total,v_disp,v_sync_strt,v_sync_wid;
	uint16_t	disp_cntl;
	uint16_t	clock_sel;          /* 4AEEh */
	uint16_t	lock;               /* 46EEh */
	uint16_t	oscan_h,oscan_v;    /* Mach32 HORZ_OVERSCAN 62EEh, VERT_OVERSCAN 66EEh */
	uint16_t	oscan_c8b,oscan_gr; /* Mach32 02EEh OVERSCAN_COLOR_8 + OVERSCAN_BLUE_24, 06EEh GREEN_24 + RED_24 */
};

struct Mach8State {
	Mach8CRTC	set[3];
	uint16_t	advfunc_cntl;
	uint16_t	subsys_cntl;
	uint16_t	subsys_stat_irq;    /* SUBSYS_STAT bits 0-3 */
	uint16_t	rom_page_sel;
	uint8_t		hortog;

	/* ATI */
	bool		ati_mode;           /* CRT controller in ATI mode (4AEEh written last) */
	uint16_t	crt_pitch;          /* 26EEh, units of 8 pixels */
	uint32_t	crt_offset;         /* 2AEEh/2EEEh, units of 4 bytes */
	bool		compat_layout;      /* 4AE8h or MEM_CNTL written after GE_PITCH */
	uint16_t	mem_cntl;           /* BEE8h index 5, bits 0-4 */
	uint16_t	ge_pitch;           /* 76EEh, units of 8 pixels */
	uint32_t	ge_offset;          /* 6EEEh/72EEh, units of 4 bytes */
	uint16_t	src_pitch;          /* 68800-6: blit source pitch and offset (SHADOW_SET bits 8-9), the same as */
	uint32_t	src_offset;         /* ge_pitch and ge_offset otherwise */
	uint8_t		ge_select;          /* 68800-6 SHADOW_SET bits 8-9 */
	uint16_t	shadow_set,max_waitstates,fifo_opt,ext_ge_config;
	uint16_t	scratch[2];         /* 52EEh, 56EEh */
	uint16_t	local_cntl;         /* 32EEh, bit 4: FIFO test */
	uint16_t	fifo_tag[16],fifo_data[16]; /* FIFO test: register writes kept, not executed */
	uint16_t	fifo_count;
	uint16_t	majcount;           /* 96E8h as written, 13 bits, read back at 96EEh */

	/* ATI extended engine */
	uint16_t	dp_config;          /* CEEEh */
	bool		dp_compat;          /* CMD or FRGD_MIX written after DP_CONFIG */
	uint16_t	dest_x_start,dest_x_end,dest_y_end;
	uint16_t	src_x_start,src_x_end,src_y_dir;
	uint16_t	linedraw_index,linedraw_opt;
	int16_t		line_x,line_y;      /* line end written through FEEEh */
	int16_t		line_curx,line_cury; /* CUR_X/CUR_Y with the full range of FEEEh */
	bool		scan_move;          /* next write to SCAN_TO_X only moves CUR_X */
	uint16_t	patt_length,patt_index,patt_data_index;
	uint8_t		patt_color[32];     /* pattern data 00h-0Fh */
	uint8_t		patt_mono[16];      /* pattern data 10h-17h, only 10h-11h exist on the Mach8 */
	uint16_t	dest_cmp_fn;
	int16_t		bounds_left,bounds_top,bounds_right,bounds_bottom;
	/* Mach8 LINEDRAW pre-clip (see Mach8_ClipPoint) */
	int16_t		clip_x,clip_y;      /* the point the engine is at */
	uint8_t		clip_flags;         /* outcodes of the last point, 1 = outside: 8 above, 4 below, 2 left, 1 right */
	uint8_t		clip_overrun;       /* CLIP_OVERRUN, 4 bits */
	bool		clip_inside,clip_points_out,clip_exception;
	uint16_t	src_cmp_fn,src_cmp_color; /* Mach8 92EEh, EAEEh: source compare (see Mach8_DrawPixel) */

	/* Mach32 (36EEh MISC_OPTIONS is kept in fifo_opt) */
	uint16_t	m32w[64];           /* registers written at xxEEh, by port bits 10-15, see Mach32_Write() */
	uint8_t		dac_ext[16];        /* DAC registers selected with EXT_GE_CONFIG bits 12-13 (RS3:2) */
	uint8_t		aperture_cfg;       /* memory aperture that the setup chose: 1 = 1MB, 2 = 4MB */
	uint8_t		draw_width;         /* drawing pixel size, EXT_GE_CONFIG bits 4-5 (68800-6: bit 15 selects it) */
	uint16_t	cmp_mask;           /* 68800-6 DEST_COLOR_CMP_MASK F2EEh, also loaded by writes to WRT_MASK */
};

static Mach8State mach8;
static std::vector<uint8_t> mach8_mem;
static bool mach8_present = false;
static Mach8EngineRegs m8r; /* registers of the 8514 engine in vga_xga.cpp */
static bool mach32 = false; /* ATI Mach32: memory shared with the VGA, see Mach8_Mem() */
extern bool ati_8514ultra; /* "ati 8514 ultra": the Mach8 on a board of its own, next to another VGA (dosbox.cpp) */

/* ATI 8514/Ultra: the DAC that the monitor does not show (Mach8_UltraSwapDAC) */
struct Mach8UltraDAC {
	uint8_t pel_mask,pel_index,state,write_index,read_index;
	RGBEntry rgb[256];
};
static Mach8UltraDAC mach8_ultra_dac;
static bool mach8_ultra_dac_shown = false; /* vga.dac is the 8514/Ultra's */

/* "ati mach32 chip" = 68800-6: the later Mach32 chip, Mach32 register guide appendix G. CHIP_ID, memory mapped registers
 * (LOCAL_CNTL bit 5), separate drawing and display pixel sizes (EXT_GE_CONFIG bits 11 and 15), separate blit source pitch
 * and offset (SHADOW_SET bits 8-9), DEST_COLOR_CMP_MASK, the 8x8 mono pattern (PATT_LENGTH bit 7) and (S+D)/2 in 16 bpp.
 * Block write, 64-bit fills and split transfers change only the speed, MISC_OPTIONS bits 10-11 are kept. */
bool mach32_chip6 = false;

/* ATI Mach32 PCI (68800AX, "ATI Graphics Ultra Pro PCI (mach32)"), with "enable pci bus" and "pci vga": a 68800-6 with
 * CHIP_ID "AX", the PCI configuration space (pci_bus.cpp), the 4MB aperture at the base in BAR 0 (MEM_CFG reads it back
 * in bits 15:4, writes there have no effect), bus type 7 (PCI) in CONFIG_STATUS_1 and the Query, and PCI_CNTL (22EEh). */
static bool mach32_pci = false;

bool Mach32_IsPCI(void) {
	return mach32_pci;
}

/* The DAC type of CONFIG_STATUS_1 bits 9-11: 2 the ATI68875 of the ISA card, 5 the ATI68860 of the PCI card (as 86Box; it
 * needs the 68800AX). ATI's BIOS tests for 4MB of memory only with the ATI68860. Both are programmed through EXT_GE_CONFIG
 * bits 12-13 (RS3:2) and 14 (8-bit DAC); the display takes the pixel format from EXT_GE_CONFIG, which the drivers also
 * write after the DAC's own mode register (the ATI68860's GMR, guide appendix F). */
static inline unsigned int Mach32_DACType(void) {
	return mach32_pci ? 5u : 2u;
}

/* CHIP_ID (FAEEh): 0 on the 68800-3, 22F7h ("XX" revision 2) on the 68800-6, 0017h ("AX") on the PCI card */
static inline uint16_t Mach32_ChipID(void) {
	return mach32_pci ? 0x0017u : (mach32_chip6 ? 0x22F7u : 0u);
}

/* Video memory of the accelerator. The Mach32 has one memory for the VGA and the accelerator, the same bytes the VGA
 * emulation keeps (in the extended 256-color modes the VGA addresses them linearly as well). The Mach8 has its own. */
static inline uint8_t *Mach8_Mem(void) {
	return mach32 ? vga.mem.linear : mach8_mem.data();
}

static const unsigned int mach8_memsize = 1024u*1024u;

/* "ati mach8 memory size": with 512KB the 8514/A layout is 1024x1024 pixels with 4 bit planes. The emulation still has a
 * byte for each pixel, the high nibble stays zero. After a write to GE_PITCH (76EEh) it is 512KB with a byte for each
 * pixel, until 4AE8h or MEM_CNTL select the 8514/A layout again. That GE_PITCH makes the difference is an inference, it
 * fits the Graphics Ultra BIOS (its POST tests 1024x1024 with 4 planes, 4AE8h = 2), 8514.DRV (16 colors) and the RADICAL
 * driver (640x480 with 256 colors, writes 4AE8h = 3 and then 76EEh).
 *
 * 640x480 with 256 colors for 8514/A programs on 512KB (SKIP1): MEM_CNTL GE_Y_CONTROL = 0 and DISP_CNTL Y_CONTROL = 0.
 * The program writes Y as 2Y+(Y&1) to the engine (Mach32 register guide, MEM_CNTL), so display line Y is memory row
 * 2Y+(Y&1). MEM_CNTL PLANE_SELECT picks planes 0-3 (bank 0) or 4-7 (bank 1) for engine reads and writes. Here bank 1 is
 * the high nibble of the same byte, the engine sees the 4 planes of the selected bank as bits 0-3 (mach8_bank_shift).
 * Where the real card keeps bank 1 is not known, programs only see it through PLANE_SELECT and the display. */
bool mach8_512k = false;
bool mach8_bus8 = false; /* "ati mach8 bus width" = 8 */
uint8_t mach8_planes = 0xFF;
uint8_t mach8_bank_shift = 0; /* 4: PLANE_SELECT = 1 in SKIP1 */
uint8_t mach8_pixel_bytes = 1; /* bytes per pixel the engine draws: 2 in the Mach32's 16 bpp modes */
uint32_t mach8_pixels_written = 0;

/* Drawing time. The engine draws at once here, but GE_STAT GE_BUSY (bit 9) and EXT_GE_STATUS GE_ACTIVE (bit 13) stay set
 * after an operation for as long as its pixel writes would take. ATI's TEST.EXE "Draw Speed" times a rectangle fill with
 * the PIT until GE_BUSY clears and divides by that time: with an engine that is never busy it divided by zero and quit.
 * The rate is an estimate, not measured on a card: 20ns for each byte written (50 Mpixels/s in 8 bpp). */
static const double mach8_ns_per_byte = 20.0;
static double mach8_busy_until = 0; /* PIC_FullIndex() time */

static bool Mach8_EngineBusy(void) {
	return PIC_FullIndex() < mach8_busy_until;
}
bool mach8_packed4 = false; /* the Mach32 engine draws 4 bpp, two pixels per byte (Mach32_Packed4Byte) */
/* Mach32 MEM_BNDRY with MEM_BNDRY_ENA: the accelerator does not write below the boundary, host address of the boundary in
 * the memory (0 = anywhere), and the VGA not at or above it (byte offset in the memory, ~0 = anywhere) */
uintptr_t mach32_accel_write_low = 0;
uint32_t mach32_vga_write_limit = ~(uint32_t)0;
static std::vector<uint8_t> mach8_skip1_view; /* the displayed rows of SKIP1 in display order, built at vertical sync */

/* the card's setup EEPROM (vga_ati.cpp) */
void ATI_Mach8EEPROM_Write(uint16_t v);
bool ATI_Mach8EEPROM_Read(void);

/* the S3 8514 compatible drawing engine (vga_xga.cpp) */
void XGA_Register8514EnginePorts(void);
void XGA_Mach8ShortStroke(Bitu val,Bitu len);
bool XGA_HostWritePending(void);
void XGA_Mach8EndHostData(const uint8_t byte);
void XGA_Mach8CancelHostData(void);
void XGA_SetMemory(uint8_t *base,uint32_t size);
void VGA_DAC_UpdateColorPalette();
void VGA_DAC_UpdateColor(Bitu index);

bool Mach8_Present(void) {
	return mach8_present;
}

/* passthrough: the monitor shows the Mach8 */
bool Mach8_DisplayActive(void) {
	if (!mach8_present) return false;
	if (mach8.ati_mode) return (mach8.set[0].clock_sel & 1u) != 0;
	return (mach8.advfunc_cntl & 1u) != 0;
}

/* 18810 clock chip, the same as on the 28800 */
static const uint32_t mach8_clocks[16] = {
	42954000, 48771000, 16657000, 36000000, 50350000, 56640000, 28322000, 44900000,
	30240000, 32000000, 37500000, 39000000, 40000000, 56644000, 75000000, 65000000
};

/* 18811-1 clock chip of the Mach32 (Mach32 register guide, appendix E). Index 6 is the external clock input. */
extern const uint32_t mach32_clocks[16];
const uint32_t mach32_clocks[16] = {
	100000000,126000000, 92400000, 36000000, 50350000, 56640000, 25175000, 44900000,
	135000000, 32000000,110000000, 80000000, 39910000, 44900000, 75000000, 65000000
}; /* index 6: the external clock input, an assumed 25.175MHz */

/* CRT registers in use: in 8514 mode the parts of the shadow set that are locked (46EEh bits 0-5, written while
 * the set is selected with 5AEEh) replace what is written to the primary set, so that 8514/A programs run with the
 * timing set up for the monitor. ADVFUNC_CNTL bit 2 selects shadow set 1 (640x480) or 2 (1024x768). */
static Mach8CRTC Mach8_ActiveCRTC(void) {
	Mach8CRTC c = mach8.set[0];
	if (!mach8.ati_mode) {
		const Mach8CRTC &s = mach8.set[(mach8.advfunc_cntl & 4u) ? 2 : 1];
		if (s.lock & 0x01u) c.disp_cntl = (uint16_t)((c.disp_cntl & ~0x18u) | (s.disp_cntl & 0x18u)); /* double scan, interlace */
		if (s.lock & 0x02u) c.disp_cntl = (uint16_t)((c.disp_cntl & ~0x06u) | (s.disp_cntl & 0x06u)); /* Y control */
		if (s.lock & 0x04u) { c.h_total = s.h_total; c.h_sync_strt = s.h_sync_strt; c.h_sync_wid = s.h_sync_wid; }
		if (s.lock & 0x08u) c.h_disp = s.h_disp;
		if (s.lock & 0x10u) { c.v_total = s.v_total; c.v_sync_strt = s.v_sync_strt; c.v_sync_wid = s.v_sync_wid; }
		if (s.lock & 0x20u) c.v_disp = s.v_disp;
		if (s.lock & 0x40u) { c.oscan_h = s.oscan_h; c.oscan_v = s.oscan_v; c.oscan_c8b = s.oscan_c8b; c.oscan_gr = s.oscan_gr; }
		c.clock_sel = s.clock_sel;
		c.lock = s.lock;
	}
	return c;
}

static uint32_t Mach8_PixelClock(const Mach8CRTC &crtc) {
	if (mach8.ati_mode || (crtc.lock & 0x04u)) {
		uint32_t c = (mach32 ? mach32_clocks : mach8_clocks)[(crtc.clock_sel >> 2u) & 15u];
		if (crtc.clock_sel & 0x40u) c /= 2u;
		return c;
	}
	/* 8514/A: ADVFUNC_CNTL bit 2: 44.9MHz (1024x768 interlaced), else 25.175MHz (640x480) */
	return (mach8.advfunc_cntl & 4u) ? 44900000u : 25175000u;
}

/* 8514/A vertical values: (scan modulo * base) + adjust + 1, scan modulo from DISP_CNTL. Y_CONTROL 0 skips bits 1-2 of
 * the line counter and 1 skips bit 2, so those bits of the register do not count (the ATI BIOS sets bit 2 in some). */
static unsigned int Mach8_VertValue(const Mach8CRTC &c,uint16_t reg) {
	static const unsigned int modulo[8] = { 2, 4, 6, 8, 4, 8, 12, 16 };
	unsigned int yc = (c.disp_cntl >> 1u) & 3u;
	/* Y_CONTROL 0 (SKIP_1_2) is "only used in min mode" (V_DISP in the Mach32 register guide), and the 68800-6 does not
	 * support min mode (MEM_CNTL): there it counts as 1 (SKIP_2). ATI's TEST.EXE writes DISP_CNTL 20h and 60h (display
	 * enable and reset) and then CLOCK_SEL, which shows the primary set: 240 of the 480 lines before. */
	if (yc == 0u && mach32_chip6) yc = 1u;
	const unsigned int m = modulo[yc | ((c.disp_cntl & 8u) ? 4u : 0u)];
	return (m * ((reg >> 3u) & 0x1FFu)) + (reg & (yc == 0u ? 1u : (yc == 1u ? 3u : 7u))) + 1u;
}

/* Mach32 display pixel depth from EXT_GE_CONFIG bits 4-5: 4, 8, 16 or 24 bpp */
static unsigned int Mach32_DisplayDepth(void) {
	static const unsigned int depth[4] = { 4, 8, 16, 24 };
	return mach32 ? depth[(mach8.ext_ge_config >> 4u) & 3u] : 8u;
}

/* bytes per pixel of the display: 24 bpp in 3 bytes, or 4 with EXT_GE_CONFIG bit 9 */
static unsigned int Mach32_DisplayBytes(void) {
	switch (Mach32_DisplayDepth()) {
		case 16: return 2;
		case 24: return (mach8.ext_ge_config & 0x0200u) ? 4u : 3u;
		default: return 1;
	}
}

/* For vga_draw.cpp: the Mach32 shows 4 bpp, two pixels per byte (Mach32_Packed4Byte) */
bool Mach32_Packed4Display(void) {
	return Mach8_DisplayActive() && Mach32_DisplayDepth() == 4u;
}

/* For vga_draw.cpp and vga_ati.cpp: the Mach32 shows 16 or 24 bpp. EXT_GE_CONFIG has the format. */
bool Mach32_HighColorDisplay(uint16_t &ext_ge_config) {
	ext_ge_config = mach8.ext_ge_config;
	return Mach8_DisplayActive() && Mach32_DisplayDepth() >= 16u;
}

/* Bytes per scan line of the display. CRT_PITCH counts 8 pixels in every depth. */
static unsigned int Mach8_DisplayPitch(void) {
	const unsigned int pixels = (mach8.crt_pitch ? mach8.crt_pitch : 128u) * 8u; /* writing 4AE8h resets it to 1024 pixels */
	return (Mach32_DisplayDepth() == 4u) ? (pixels / 2u) : (pixels * Mach32_DisplayBytes());
}

/* Display timing for VGA_SetupDrawing, in character clocks (8 pixels) and scan lines */
/* Mach32 overscan border of the current timing (Mach8_GetTiming): left/right in pixels, top/bottom in lines */
struct Mach32Overscan {
	unsigned int left = 0,right = 0,top = 0,bottom = 0;
};
static Mach32Overscan mach32_oscan;

bool Mach8_GetTiming(Bitu &htotal,Bitu &hdend,Bitu &hbstart,Bitu &hbend,Bitu &hrstart,Bitu &hrend,
	Bitu &vtotal,Bitu &vdend,Bitu &vbstart,Bitu &vbend,Bitu &vrstart,Bitu &vrend,Bitu &clock,Bitu &oscclock) {
	if (!Mach8_DisplayActive()) return false;

	const Mach8CRTC c = Mach8_ActiveCRTC();

	htotal = (c.h_total & 0x1FFu) + 1u;
	hdend = (c.h_disp & 0xFFu) + 1u;
	hbstart = hdend;
	hbend = htotal;
	hrstart = (c.h_sync_strt & 0xFFu) + 1u;
	hrend = hrstart + (c.h_sync_wid & 0x1Fu);

	vtotal = Mach8_VertValue(c,c.v_total);
	vdend = Mach8_VertValue(c,c.v_disp);
	vrstart = Mach8_VertValue(c,c.v_sync_strt);
	vrend = vrstart + (c.v_sync_wid & 0x1Fu);
	vbstart = vdend;
	vbend = vtotal;

	/* Mach32 overscan: the border is shown in the blanking time, as much of it as there is */
	mach32_oscan = Mach32Overscan();
	if (mach32) {
		unsigned int l = (c.oscan_h & 0xFu) * 8u,r = ((c.oscan_h >> 4u) & 0xFu) * 8u;
		unsigned int t = c.oscan_v & 0xFFu,b = (c.oscan_v >> 8u) & 0xFFu;
		const unsigned int hroom = (htotal > hdend) ? (unsigned int)(htotal - hdend) * 8u : 0u;
		const unsigned int vroom = (vtotal > vdend) ? (unsigned int)(vtotal - vdend) : 0u;
		if (l > hroom) l = hroom;
		if (r > hroom - l) r = hroom - l;
		if (t > vroom) t = vroom;
		if (b > vroom - t) b = vroom - t;
		mach32_oscan.left = l; mach32_oscan.right = r; mach32_oscan.top = t; mach32_oscan.bottom = b;
		hdend += (l + r) / 8u;
		vdend += t + b;
		hbstart = hdend;
		vbstart = vdend;
	}

	if (htotal < hdend + 2u) htotal = hdend + 2u;
	if (vtotal < vdend + 2u) vtotal = vdend + 2u;

	/* V_SYNC_STRT past V_TOTAL: no vertical sync (DPMS "off", ATI's DPMS.COM sets it to FFFh). DPMS waits for the
	 * vertical retrace in 3DAh before it restores the timing, so the card still shows one there (that the VGA CRTC keeps
	 * running behind the accelerator is an inference). Here a retrace at the end of the frame. */
	if (vrstart >= vtotal) {
		vrstart = vtotal - 1u;
		vrend = vtotal;
	}

	oscclock = Mach8_PixelClock(c);
	clock = oscclock / 8u;
	return true;
}

static bool Mach8_FourPlanes(void) {
	return mach8_512k && mach8.compat_layout;
}

/* 512KB, 640x480 with 256 colors in two banks: engine side (MEM_CNTL GE_Y_CONTROL = 0) and display side (DISP_CNTL
 * Y_CONTROL = 0). The display order follows the Y_CONTROL the program wrote, also while the shadow set locks it (46EEh
 * bit 1) and the timing comes from there. The POST loads the locks of the 1MB Graphics Ultra; what a 512KB board loads is
 * not known. On the real card one Y counter does both, this is a compromise so that 8514/A programs work. */
static bool Mach8_Skip1Engine(void) {
	return Mach8_FourPlanes() && (mach8.mem_cntl & 0x0Cu) == 0u;
}

static bool Mach8_Skip1Display(void) {
	return Mach8_FourPlanes() && (mach8.set[0].disp_cntl & 0x06u) == 0u;
}

/* bytes in use in the emulation, one for each pixel */
static uint32_t Mach8_MemSize(void) {
	if (mach32) return (uint32_t)vga.mem.memsize;
	return (mach8_512k && !Mach8_FourPlanes()) ? (mach8_memsize / 2u) : mach8_memsize;
}

/* Memory and layout of the displayed image for the scanline renderer */
bool Mach8_GetDisplayMemory(uint8_t* &base,Bitu &mask,Bitu &start,Bitu &pitch) {
	if (!Mach8_DisplayActive()) return false;
	pitch = Mach8_DisplayPitch();
	if (Mach8_Skip1Display() && !mach8_skip1_view.empty()) {
		base = mach8_skip1_view.data();
		mask = mach8_skip1_view.size() - 1u;
		start = 0;
		return true;
	}
	base = Mach8_Mem();
	mask = Mach8_MemSize() - 1u;
	start = (mach8.crt_offset * 4u - mach32_oscan.top * pitch) & mask; /* the top border lines come first */
	return true;
}

/* For vga_draw.cpp: the Mach32 overscan border, false if there is none. Left/right in pixels, top/bottom in lines,
 * color: OVERSCAN_COLOR_8 (palette index) in 4/8 bpp, OVERSCAN_RED/GREEN/BLUE_24 in 16/24 bpp. */
bool Mach32_GetOverscan(unsigned int &left,unsigned int &right,unsigned int &top,unsigned int &bottom,
	uint32_t (*rgb)(uint8_t r,uint8_t g,uint8_t b),uint32_t &color) {
	if (!mach32 || !Mach8_DisplayActive()) return false;
	const Mach32Overscan &o = mach32_oscan;
	if ((o.left | o.right | o.top | o.bottom) == 0u) return false;
	left = o.left; right = o.right; top = o.top; bottom = o.bottom;
	const Mach8CRTC c = Mach8_ActiveCRTC();
	if (Mach32_DisplayDepth() >= 16u) color = rgb((uint8_t)(c.oscan_gr >> 8u),(uint8_t)c.oscan_gr,(uint8_t)(c.oscan_c8b >> 8u));
	else color = vga.dac.xlat32[c.oscan_c8b & 0xFFu];
	return true;
}

/* Mach32 drawing engine: EXT_GE_CONFIG bits 4-5 as for the display (the 68800-6 keeps a copy for each). 16 bpp is drawn
 * in 16-bit pixels. The guide has no 24 bpp drawing mode, the engine stays at 8 bpp then (drivers draw 24 bpp as 8 bpp at
 * 3 times the width). */
static unsigned int Mach32_EngineBytes(void) {
	return (mach32 && mach8.draw_width == 2u) ? 2u : 1u;
}

/* Mach32 engine in 4 bpp (drawing pixel size 0): two pixels per byte */
static bool Mach32_EnginePacked4(void) {
	return mach32 && mach8.draw_width == 0u;
}

/* MEM_BNDRY (Mach32 register guide page 9-74): bits 0-3 the boundary in 256KB pages, bit 4 enables it. Writes of the
 * VGA through the 64KB window at or above it and writes of the accelerator below it are dropped, the aperture can write
 * anywhere. */
static void Mach32_UpdateBoundary(void) {
	const uint16_t b = mach32 ? mach8.m32w[0x42EEu >> 10u] : 0u; /* MEM_BNDRY */
	if (b & 0x10u) {
		const uint32_t bytes = (uint32_t)(b & 0xFu) << 18u;
		mach32_accel_write_low = (uintptr_t)(vga.mem.linear + bytes);
		mach32_vga_write_limit = bytes;
	}
	else {
		mach32_accel_write_low = 0;
		mach32_vga_write_limit = ~(uint32_t)0;
	}
}

/* engine memory and pitch */
static void Mach8_UpdateEngine(void) {
	const uint32_t size = Mach8_MemSize();
	const uint32_t off = (mach8.ge_offset * 4u) & (size - 1u);
	mach8_packed4 = Mach32_EnginePacked4();
	mach8_planes = (Mach8_FourPlanes() || mach8_packed4) ? 0x0Fu : 0xFFu;
	mach8_bank_shift = (Mach8_Skip1Engine() && (mach8.mem_cntl & 0x10u)) ? 4u : 0u;
	XGA_SetMemory(Mach8_Mem() + off,size - off);
	vga.s3.xga_screen_width = (mach8.ge_pitch ? mach8.ge_pitch : 128u) * 8u; /* in pixels */
	mach8_pixel_bytes = (uint8_t)Mach32_EngineBytes();
	Mach32_UpdateBoundary();
	vga.s3.xga_color_mode = (mach8_pixel_bytes == 2u) ? M_LIN16 : (mach8_packed4 ? M_LIN4 : M_LIN8);
}

/* 68800-6 mix 17h, (S+D)/2, in 16 bpp: on red, green and blue separately, in the format of EXT_GE_CONFIG bits 6-7
 * (Mach32 register guide, chapter 7: the ALU) */
unsigned int Mach32_Average16(unsigned int s,unsigned int d) {
	static const uint16_t fields[4][3] = { /* masks of R, G, B */
		{ 0x7C00, 0x03E0, 0x001F }, { 0xF800, 0x07E0, 0x001F }, { 0xFC00, 0x03E0, 0x001F }, { 0xFC00, 0x03F0, 0x000F } };
	const uint16_t *f = fields[(mach8.ext_ge_config >> 6u) & 3u];
	unsigned int r = 0;
	for (unsigned int ch=0;ch < 3u;ch++) r |= (((s & f[ch]) + (d & f[ch])) >> 1u) & f[ch];
	return r;
}

/* Mach32 16 bpp destination compare (DEST_CMP_FN bits 6-8 blue, 9-11 green, 12-14 red, Mach32 register guide page 9-50):
 * the three relations on the fields of the pixel in the format of EXT_GE_CONFIG bits 6-7, in the bits of the write mask.
 * True (all three hold): the pixel is not written. */
bool Mach32_Compare16(unsigned int dst,unsigned int cmp,unsigned int wm) {
	static const uint8_t fields[4][3] = { {5,5,5}, {5,6,5}, {6,5,5}, {6,6,4} }; /* R, G, B widths */
	const uint8_t *f = fields[(mach8.ext_ge_config >> 6u) & 3u];
	const unsigned int shift[3] = { 0u, f[2], (unsigned int)f[2] + f[1] },width[3] = { f[2], f[1], f[0] }; /* B, G, R */
	for (unsigned int ch=0;ch < 3u;ch++) {
		const unsigned int m = (((1u << width[ch]) - 1u) << shift[ch]) & wm;
		const unsigned int d = (dst & m) >> shift[ch],c = (cmp & m) >> shift[ch];
		bool t = false;
		switch ((mach8.dest_cmp_fn >> (6u + ch * 3u)) & 7u) {
			case 1: t = true; break;
			case 2: t = d >= c; break;
			case 3: t = d < c; break;
			case 4: t = d != c; break;
			case 5: t = d == c; break;
			case 6: t = d <= c; break;
			case 7: t = d > c; break;
			default: break;
		}
		if (!t) return false;
	}
	return true;
}

static void Mach8_UltraSyncDAC(void);

static void Mach8_DisplayChanged(bool passthrough_changed) {
	if (passthrough_changed) {
		Mach8_UltraSyncDAC();
		VGA_DetermineMode();
		VGA_DAC_UpdateColorPalette(); /* the 8514 bypasses the VGA attribute controller */
	}
	VGA_StartResize();
}

/* 8514 mode is selected by writing 4AE8h or MEM_CNTL: CRT and engine pitch go back to 1024 */
static void Mach8_ResetPitch(void) {
	mach8.crt_pitch = 128;
	mach8.crt_offset = 0;
	mach8.ge_pitch = mach8.src_pitch = 128;
	mach8.src_offset = mach8.ge_offset;
	mach8.compat_layout = true;
	Mach8_UpdateEngine();
}

/* BEE8h function 5, from vga_xga.cpp */
/* CMD (9AE8h) and LINEDRAW_OPT (A2EEh) share the line bits: a CMD write sets LINEDRAW_OPT bits 7-5 (direction),
 * 3 (DIR_TYPE) and 2 (LAST_PEL_OFF) from its own, the register written last counts (86Box, measured on a Graphics
 * Ultra). An 8514/A command carries its bits each time, so only the Mach8 lines see the other way round.
 * Not for a NOP (opcode 0): ATI's Windows driver (RADICAL) writes LINEDRAW_OPT 070Ch and then CMD 0000h before each
 * line, with the NOP taking the bits its lines would get the last pixel GDI leaves out. An inference from that. */
void Mach8_CmdWritten(uint16_t v) {
	if (!Mach8_Present() || (v & 0xE000u) == 0u) return;
	mach8.linedraw_opt = (uint16_t)((mach8.linedraw_opt & ~0xECu) | (v & 0xECu));
}

void Mach8_MemCntlWritten(uint16_t v) {
	if (!mach8_present) return;
	mach8.mem_cntl = v & 0x1Fu;
	if (!mach32) Mach8_ResetPitch();
}

/* SKIP1: display line Y shows memory row 2Y+(Y&1), copied in display order for the scanline renderer */
static void Mach8_BuildSkip1View(void) {
	if (!Mach8_DisplayActive() || !Mach8_Skip1Display()) return;
	const uint32_t pitch = Mach8_DisplayPitch(),start = mach8.crt_offset * 4u,mask = Mach8_MemSize() - 1u;
	const uint32_t size = 512u * 1024u; /* 512 lines of up to 1024 bytes */
	if (mach8_skip1_view.size() != size) mach8_skip1_view.assign(size,0);
	for (uint32_t y=0;(y + 1u) * pitch <= size;y++) {
		const uint32_t src = start + (2u * y + (y & 1u)) * pitch;
		for (uint32_t x=0;x < pitch;x++) mach8_skip1_view[y * pitch + x] = Mach8_Mem()[(src + x) & mask];
	}
}

/*----------------------------------------------------------------------------------------------------*/

static bool Mach8_InVBlank(void) {
	extern Bitu vga_read_p3da(Bitu port,Bitu iolen);
	return (vga_read_p3da(0x3da,1) & 8u) != 0;
}

/* Interrupt request: SUBSYS_STAT bits 0-3 (vertical blank, pixel inside the scissors, invalid I/O, engine idle) that
 * SUBSYS_CNTL bits 8-11 enable. IRQ 2 of the ISA bus, which is IRQ 9. */
static void Mach8_UpdateIRQ(void) {
	if (mach8.subsys_stat_irq & (mach8.subsys_cntl >> 8u) & 0xFu) PIC_ActivateIRQ(9);
	else PIC_DeActivateIRQ(9);
}

static void Mach8_SetIRQStatus(const uint16_t bits) {
	mach8.subsys_stat_irq |= bits;
	if (mach8.subsys_cntl & 0xF00u) Mach8_UpdateIRQ();
}

/* Invalid I/O locks the command FIFO: engine register writes are ignored and PIX_TRANS gives no data until the program
 * clears the status bit or resets the engine with SUBSYS_CNTL (Mach32 guide, page 8-15) */
static bool Mach8_FIFOLocked(void) {
	return (mach8.subsys_stat_irq & 0x04u) != 0;
}

/* A write to the command FIFO, true if it is to be executed now. FIFO test (LOCAL_CNTL bit 4, the Graphics Ultra BIOS does
 * it at POST): the writes stay in the FIFO and are read back with 3AEEh and 1AEEh. The tag has bits 10-14 of the port and
 * bit 0 for an ATI register, as the BIOS expects them. Bit 1 is not part of it, here it is set for a byte write. */
static bool Mach8_FIFOWrite(Bitu port,Bitu val,Bitu len) {
	if (Mach8_FIFOLocked()) return false;
	if (!(mach8.local_cntl & 0x10u)) return true;
	if (port & 1u) return false; /* high bytes alone are not used */
	if (mach8.fifo_count < 16u) {
		mach8.fifo_tag[mach8.fifo_count] = (uint16_t)((port & 0x7C00u) | ((port & 4u) ? 1u : 0u) | (len == 1 ? 2u : 0u));
		mach8.fifo_data[mach8.fifo_count] = (uint16_t)val;
		mach8.fifo_count++;
	}
	else Mach8_SetIRQStatus(0x04u); /* INVALID_IO: FIFO overrun */
	return false;
}

/* End of the FIFO test: the engine takes what is left in the FIFO. An inference, 86Box does the same. */
static void Mach8_FIFORun(void) {
	const unsigned int n = mach8.fifo_count;
	uint16_t tag[16],data[16];

	memcpy(tag,mach8.fifo_tag,sizeof(tag));
	memcpy(data,mach8.fifo_data,sizeof(data));
	mach8.fifo_count = 0;
	for (unsigned int i=0;i < n;i++) {
		const Bitu port = 0x8000u | (tag[i] & 0x7C00u) | ((tag[i] & 1u) ? 0xEEu : 0xE8u) | 0x200u;
		if (tag[i] & 2u) IO_WriteB(port,(uint8_t)data[i]);
		else IO_WriteW(port,data[i]);
	}
}

/* an engine operation is finished */
static void Mach8_EngineDone(void) {
	if (mach8_pixels_written != 0) {
		const double now = PIC_FullIndex();
		const double start = (mach8_busy_until > now) ? mach8_busy_until : now;
		mach8_busy_until = start + ((double)mach8_pixels_written * mach8_pixel_bytes * mach8_ns_per_byte) / 1000000.0;
		mach8_pixels_written = 0;
	}
	Mach8_SetIRQStatus((uint16_t)(0x08u | (xga_inside_scissor ? 0x02u : 0x00u)));
	xga_inside_scissor = false;
}

/* start of a frame, the end of the vertical blank */
void Mach8_VSync(void) {
	if (!mach8_present) return;
	Mach8_SetIRQStatus(0x01u);
	Mach8_BuildSkip1View();
}

static void Mach8_EngineReset(void);
void VGA_StartUpdateLFB(void);

/* the EEPROM lines of an EXT_GE_CONFIG value in the 16-bit layout (bits 12-15) */
static uint16_t Mach8_EEPROMLines(uint16_t v) {
	if (!mach8_bus8) return v & 0xF000u;
	return (uint16_t)(((v & 7u) << 12u) | ((v & 0x80u) << 8u));
}

static void Mach8_Write(Bitu port,Bitu val,Bitu len) {
	const bool was_active = Mach8_DisplayActive();
	const uint16_t v = (uint16_t)val;
	Mach8CRTC &crtc = mach8.set[mach8.shadow_set];
	(void)len;

	switch (port) {
		case 0x02E8: crtc.h_total = v; break;
		case 0x06E8: crtc.h_disp = v; break;
		case 0x0AE8: crtc.h_sync_strt = v; break;
		case 0x0EE8: crtc.h_sync_wid = v; break;
		case 0x12E8: crtc.v_total = v; break;
		case 0x16E8: crtc.v_disp = v; break;
		case 0x1AE8: crtc.v_sync_strt = v; break;
		case 0x1EE8: crtc.v_sync_wid = v; break;
		case 0x22E8: crtc.disp_cntl = v; break;
		case 0x42E8: /* SUBSYS_CNTL: bits 0-3 clear interrupt requests, bits 8-11 enable them, bits 14-15 = 10b engine reset */
			if ((v & 0xC000u) == 0x8000u) {
				Mach8_EngineReset();
				XGA_Mach8CancelHostData();
				mach8.fifo_count = 0; /* "Engine & FIFO reset" */
				if (!mach32) mach8.patt_index = 0; /* Graphics Ultra (86Box, measured on a real card), not LINEDRAW_OPT */
				mach8.subsys_stat_irq &= (uint16_t)~0x04u; /* the guide: a reset unlocks the FIFO after invalid I/O */
			}
			mach8.subsys_cntl = v;
			mach8.subsys_stat_irq &= (uint16_t)~(v & 0xFu);
			Mach8_UpdateIRQ();
			return;
		case 0x46E8: mach8.rom_page_sel = v; return;
		case 0x4AE8: /* ADVFUNC_CNTL: switches the CRT controller to 8514 mode */
			mach8.advfunc_cntl = v;
			mach8.ati_mode = false;
			if (!mach32) Mach8_ResetPitch(); /* "only mach8 will reset CRT_PITCH, GE_PITCH, CRT_OFFSET and GE_OFFSET" */
			break;
		case 0x4AEE: /* CLOCK_SEL: switches the CRT controller to ATI mode, or is part of the selected shadow set */
			crtc.clock_sel = v;
			if (mach8.shadow_set == 0) mach8.ati_mode = true;
			break;
		case 0x26EE: mach8.crt_pitch = v & 0xFFu; break;
		case 0x2AEE: mach8.crt_offset = (mach8.crt_offset & 0xF0000u) | v; break;
		case 0x2EEE: mach8.crt_offset = (mach8.crt_offset & 0x0FFFFu) | ((uint32_t)(v & 0xFu) << 16u); break;
		case 0x6EEE: case 0x72EE: case 0x76EE: { /* GE_OFFSET, GE_PITCH: 68800-6 SHADOW_SET bits 8-9 = 1 the destination, 2
						      * the blit source, 0 both */
			const unsigned int sel = mach8.ge_select;
			if (port == 0x76EE) {
				if (sel != 2u) { mach8.ge_pitch = v & 0xFFu; mach8.compat_layout = false; }
				if (sel != 1u) mach8.src_pitch = v & 0xFFu;
			}
			else {
				const bool hi = port == 0x72EE;
				const uint32_t keep = hi ? 0x0FFFFu : 0xF0000u,nv = hi ? ((uint32_t)(v & 0xFu) << 16u) : v;
				if (sel != 2u) mach8.ge_offset = (mach8.ge_offset & keep) | nv;
				if (sel != 1u) mach8.src_offset = (mach8.src_offset & keep) | nv;
			}
			Mach8_UpdateEngine();
			} return;
		case 0x46EE: crtc.lock = v & (mach32 ? 0x7Fu : 0x3Fu); break; /* bit 6 LOCK_OVERSCAN: Mach32 only */
		case 0x5AEE: /* SHADOW_SET: bits 0-1 the CRT register set, 68800-6 bits 8-9 the GE_OFFSET/GE_PITCH registers */
			mach8.shadow_set = ((v & 3u) == 3u) ? 0u : (v & 3u);
			mach8.ge_select = mach32_chip6 ? (uint8_t)((v >> 8u) & 3u) : 0u;
			return;
		case 0x52EE: mach8.scratch[0] = v; return;
		case 0x56EE: mach8.scratch[1] = v; return;
		case 0x6AEE: mach8.max_waitstates = v; return;
		case 0x32EE: { /* LOCAL_CNTL; 68800-6 bit 5 maps the registers into the aperture */
			const uint16_t was = mach8.local_cntl;
			mach8.local_cntl = v;
			if (mach32_chip6 && ((v ^ was) & 0x20u)) VGA_StartUpdateLFB();
			if (!(v & 0x10u)) Mach8_FIFORun();
			} return;
		case 0x36EE: mach8.fifo_opt = v; return;
		case 0x7AEE: { /* EXT_GE_CONFIG */
			/* EEPROM lines: bits 12-15 (data out, clock, chip select, select) on a 16-bit bus, bits 0, 1, 2 and 7 on an
			 * 8-bit bus. The 8514/Ultra ROM picks the layout from 12EEh bit 1. On an 8-bit bus bits 0-2 are also the
			 * monitor alias (with bit 3), the EEPROM ignores them while bit 7 is clear. */
			if (mach32) { /* pixel width and DAC lines, the EEPROM is on MISC_CNTL */
				/* 68800-6: bit 11 writes the display pixel size, bit 15 the drawing pixel size, both if neither is set */
				const bool both = !mach32_chip6 || !(v & 0x8800u);
				const uint8_t dw = mach8.draw_width;
				if (both || (v & 0x8000u)) mach8.draw_width = (uint8_t)((v >> 4u) & 3u);
				const uint16_t nv = (both || (v & 0x0800u)) ? v : (uint16_t)((v & ~0x30u) | (mach8.ext_ge_config & 0x30u));
				const bool depth = ((nv ^ mach8.ext_ge_config) & 0x07F0u) != 0 || dw != mach8.draw_width;
				mach8.ext_ge_config = nv;
				if (depth) {
					Mach8_UpdateEngine();
					Mach8_DisplayChanged(true);
				}
				return;
			}
			const uint16_t ee = Mach8_EEPROMLines(v),was = Mach8_EEPROMLines(mach8.ext_ge_config);
			if ((ee | was) & 0xC000u) ATI_Mach8EEPROM_Write(ee);
			mach8.ext_ge_config = v;
			} return;
		default:
			LOG(LOG_VGAMISC,LOG_NORMAL)("Mach8: write to unhandled port %04x val %04x",(unsigned int)port,(unsigned int)val);
			return;
	}

	/* A write to a shadow set (SHADOW_SET 1 or 2) updates the primary set too, as in 86Box, which has one set of live
	 * registers. ATI's Mach32 BIOS needs it: its Load Shadow Set (64h) writes only to the shadow set and its Set Mode
	 * (68h) ends in ATI mode (it writes CLOCK_SEL back after programming the DAC), which shows the primary set. */
	if (mach8.shadow_set != 0) {
		Mach8CRTC &p = mach8.set[0];
		switch (port) {
			case 0x02E8: p.h_total = crtc.h_total; break;
			case 0x06E8: p.h_disp = crtc.h_disp; break;
			case 0x0AE8: p.h_sync_strt = crtc.h_sync_strt; break;
			case 0x0EE8: p.h_sync_wid = crtc.h_sync_wid; break;
			case 0x12E8: p.v_total = crtc.v_total; break;
			case 0x16E8: p.v_disp = crtc.v_disp; break;
			case 0x1AE8: p.v_sync_strt = crtc.v_sync_strt; break;
			case 0x1EE8: p.v_sync_wid = crtc.v_sync_wid; break;
			case 0x22E8: p.disp_cntl = crtc.disp_cntl; break;
			case 0x4AEE: p.clock_sel = crtc.clock_sel; break;
			default: break;
		}
	}

	Mach8_DisplayChanged(was_active != Mach8_DisplayActive());
}

/*----------------------------------------------------------------------------------------------------*/
/* Mach32 registers (Mach32 register guide, chapter 9) */

static inline uint16_t &Mach32Reg(Bitu port) {
	return mach8.m32w[(port >> 10u) & 63u];
}

static uint16_t Mach32_MemSizeCode(void) { /* MISC_OPTIONS MEM_SIZE_ALIAS: 0 = 512KB, 1 = 1MB, 2 = 2MB, 3 = 4MB */
	const Bitu m = vga.mem.memsize;
	return (uint16_t)(m >= (4u << 20u) ? 3u : (m >= (2u << 20u) ? 2u : (m >= (1u << 20u) ? 1u : 0u)));
}

/* the linear memory aperture (MEM_CFG 5EEEh), for vga_memory.cpp: false while it is off */
bool Mach32_Aperture(Bitu &base,Bitu &size,Bitu &offset) {
	if (!mach32) return false;
	const uint16_t cfg = Mach32Reg(0x5EEE);
	if ((cfg & 3u) == 0u || (cfg & 3u) == 3u) return false;
	if (mach32_pci) { /* 4MB at the BAR, while the memory space is on */
		base = PCI_Mach32MemoryEnabled() ? (Bitu)PCI_Mach32ApertureBase() : 0u;
		size = 4u << 20u;
		offset = 0;
		return base != 0;
	}
	base = (Bitu)((cfg >> 8u) & 0x7Fu) << 20u;
	if (base == 0) return false;
	size = ((cfg & 3u) == 1u) ? (1u << 20u) : (4u << 20u);
	offset = ((cfg & 3u) == 1u) ? ((Bitu)((cfg >> 2u) & 3u) << 20u) : 0u; /* 1MB aperture: page of the memory */
	return true;
}

/* 68800-6 memory mapped registers (Mach32 register guide 7-16 and appendix A): with LOCAL_CNTL bit 5 the last 200h bytes
 * of the aperture are the registers, a dword for each in the low 16 bits. Dword n of the first 100h bytes is port
 * 02E8h + n * 400h, of the second 100h bytes port 02EEh + n * 400h; byte 1 of a dword is the odd port (02EFh). The
 * guide gives the place as offset FFE00h, which is the end of a 1MB aperture, and as the top of the 4MB aperture in its
 * figure; 86Box takes the end of the aperture in both sizes, as here. */
/* PCI (pci_bus.cpp): the BAR or the command register changed, and where the aperture starts before that: the first 4MB
 * boundary above the system memory, as the POST places it on ISA */
void Mach32_PCIConfigChanged(void) {
	VGA_StartUpdateLFB();
}

uint32_t Mach32_PCIInitialBase(void) {
	Bitu mb = ((MEM_TotalPages() * 4096u) + (4u << 20u) - 1u) >> 22u << 2u;
	if (mb < 4u) mb = 4u;
	return (uint32_t)(mb << 20u);
}

bool Mach32_MMIOEnabled(void) {
	return mach32_chip6 && (mach8.local_cntl & 0x20u) != 0;
}

static Bitu Mach32_MMIOPort(uint32_t off) {
	return ((off & 0x100u) ? 0x02EEu : 0x02E8u) + ((off & 0xFCu) << 8u);
}

uint32_t Mach32_MMIORead(uint32_t off,unsigned int len) {
	const Bitu port = Mach32_MMIOPort(off);
	if (len == 1) return ((off & 3u) < 2u) ? (uint32_t)IO_ReadB(port + (off & 1u)) : 0u;
	return ((off & 3u) == 0u) ? (uint32_t)IO_ReadW(port) : 0u; /* the high 16 bits are reserved */
}

void Mach32_MMIOWrite(uint32_t off,uint32_t val,unsigned int len) {
	const Bitu port = Mach32_MMIOPort(off);
	if (len == 1) {
		if ((off & 3u) < 2u) IO_WriteB(port + (off & 1u),(uint8_t)val);
	}
	else if ((off & 3u) == 0u) IO_WriteW(port,(uint16_t)val);
}

/* Mach32 registers at xxEEh that only it has: the values are kept by port, a byte write changes its half. The high bytes
 * 02EFh, 06EFh, 1AEFh and 1EEFh are registers of their own, written as the high half of the word. */
static void Mach32_Write(Bitu port,Bitu val,Bitu len) {
	uint16_t &r = Mach32Reg(port);
	const uint16_t was = r;
	if (len == 1) r = (port & 1u) ? (uint16_t)((r & 0x00FFu) | ((val & 0xFFu) << 8u)) : (uint16_t)((r & 0xFF00u) | (val & 0xFFu));
	else r = (uint16_t)val;

	switch (port & ~(Bitu)1u) {
		case 0x5EEE: /* MEM_CFG: the aperture */
			if (r != was) VGA_StartUpdateLFB();
			break;
		case 0xF2EE: /* 68800-6 DEST_COLOR_CMP_MASK */
			mach8.cmp_mask = r;
			break;
		case 0x7EEE: /* MISC_CNTL: bits 0-3 EEPROM data out, clock, chip select, select. In the layout of the Mach8's
			      * EXT_GE_CONFIG bits 12-15, which the EEPROM code in vga_ati.cpp takes. */
			if ((r | was) & 0x000Cu) ATI_Mach8EEPROM_Write((uint16_t)((r & 0xFu) << 12u));
			break;
		case 0x42EE: /* MEM_BNDRY */
			if ((r ^ was) & 0x1Fu) {
				Mach32_UpdateBoundary();
				VGA_SetupHandlers(); /* the VGA's memory handler checks it */
			}
			break;
		case 0x02EE: case 0x06EE: case 0x62EE: case 0x66EE: { /* overscan, in the shadow set SHADOW_SET selects */
			Mach8CRTC &crtc = mach8.set[mach8.shadow_set];
			const Bitu pp = port & ~(Bitu)1u;
			uint16_t &o = (pp == 0x02EE) ? crtc.oscan_c8b : ((pp == 0x06EE) ? crtc.oscan_gr : ((pp == 0x62EE) ? crtc.oscan_h : crtc.oscan_v));
			const uint16_t old = o;
			if (len == 1) o = (port & 1u) ? (uint16_t)((o & 0x00FFu) | ((val & 0xFFu) << 8u)) : (uint16_t)((o & 0xFF00u) | (val & 0xFFu));
			else o = (uint16_t)val;
			if (mach8.shadow_set != 0) /* the primary set too, see Mach8_Write() */
				((pp == 0x02EE) ? mach8.set[0].oscan_c8b : ((pp == 0x06EE) ? mach8.set[0].oscan_gr :
					((pp == 0x62EE) ? mach8.set[0].oscan_h : mach8.set[0].oscan_v))) = o;
			if (o != old && (pp == 0x62EE || pp == 0x66EE) && Mach8_DisplayActive()) VGA_StartResize(); /* the border size */
			} break;
		default: /* cursor: held for reading and for the display */
			break;
	}
}

static void Mach32_WriteHi(Bitu port,Bitu val,Bitu len) {
	(void)len;
	Mach32_Write(port,val,1);
}

/* Hardware cursor (Mach32 register guide, 9-77): 64x64 pixels with 2 bits each in video memory, 16 bytes a row, pixel 0 in
 * bits 0-1 of each 16-bit word. 0 = CURSOR_COLOR_0, 1 = CURSOR_COLOR_1, 2 = transparent, 3 = the screen inverted. The
 * offset (0AEEh, 0EEEh bits 0-3) counts 4 bytes as the display offset does; enabled by 0EEEh bit 15. HORZ/VERT_CURSOR_POSN
 * (12EEh, 16EEh) place the visible upper left corner, in pixels and lines (the guide says 8 pixels for 12EEh, which does
 * not fit the 11 bits). HORZ_CURSOR_OFFSET (1EEEh) is the first column of the 64 shown there, VERT_CURSOR_OFFSET (1EEFh)
 * the number of rows left out at the bottom, the rows shown begin at the cursor offset: ATI's Windows driver keeps a 32x32
 * cursor in rows 0-31 and columns 32-63 with both set to 32. */
bool Mach32_CursorActive(void) {
	return mach32 && (Mach32Reg(0x0EEE) & 0x8000u) != 0;
}

/* the cursor over one displayed line (already in the colors of the output, rgb makes such a color); vidstart is where the
 * line starts. 4/8 bpp: CURSOR_COLOR_0/1 are palette entries, inverting inverts the pixel's palette index. 16/24 bpp:
 * CURSOR_COLOR_0/1 are the blue part of the colors, EXT_CURSOR_COLOR_0/1 the green (bits 0-7) and red (8-15). */
void Mach32_DrawCursor(uint32_t *line,Bitu vidstart,Bitu width,uint32_t (*rgb)(uint8_t r,uint8_t g,uint8_t b)) {
	if (!Mach32_CursorActive()) return;
	const uint32_t pitch = Mach8_DisplayPitch(),mask = Mach8_MemSize() - 1u;
	const uint32_t y = (uint32_t)(((vidstart - mach8.crt_offset * 4u) & mask) / pitch);
	const unsigned int px = Mach32Reg(0x12EE) & 0x7FFu,py = Mach32Reg(0x16EE) & 0xFFFu;
	const unsigned int hoff = Mach32Reg(0x1EEE) & 0x3Fu,voff = (Mach32Reg(0x1EEE) >> 8u) & 0x3Fu;
	if (y < py) return;
	const unsigned int cy = y - py;
	if (cy >= 64u - voff) return;
	const uint32_t addr = ((((uint32_t)(Mach32Reg(0x0EEE) & 0xFu) << 16u) | Mach32Reg(0x0AEE)) * 4u) + cy * 16u;
	const uint8_t *mem = Mach8_Mem();
	const uint8_t c0 = (uint8_t)Mach32Reg(0x1AEE),c1 = (uint8_t)(Mach32Reg(0x1AEE) >> 8u);
	const bool direct = Mach32_DisplayDepth() >= 16u;
	uint32_t col[2],inv = 0;
	if (direct) {
		const uint16_t e0 = Mach32Reg(0x3AEE),e1 = Mach32Reg(0x3EEE);
		col[0] = rgb((uint8_t)(e0 >> 8u),(uint8_t)e0,c0);
		col[1] = rgb((uint8_t)(e1 >> 8u),(uint8_t)e1,c1);
		inv = rgb(0xFF,0xFF,0xFF) ^ rgb(0,0,0);
	}
	else {
		col[0] = vga.dac.xlat32[c0];
		col[1] = vga.dac.xlat32[c1];
	}
	for (unsigned int cx=hoff;cx < 64u;cx++) {
		const Bitu x = px + cx - hoff;
		if (x >= width) break;
		const unsigned int p = (mem[(addr + cx / 4u) & mask] >> ((cx & 3u) * 2u)) & 3u;
		switch (p) {
			case 0: line[x] = col[0]; break;
			case 1: line[x] = col[1]; break;
			case 3:
				if (direct) line[x] ^= inv;
				else if (Mach32_DisplayDepth() == 4u) { /* the palette index of the 4 bpp pixel, inverted */
					const unsigned int b = vga.draw.linear_base[(vidstart + Mach32_Packed4Byte(x)) & vga.draw.linear_mask];
					line[x] = vga.dac.xlat32[(((x & 1u) ? (b >> 4u) : b) & 0x0Fu) ^ 0x0Fu];
				}
				else line[x] = vga.dac.xlat32[vga.draw.linear_base[(vidstart + x * Mach32_DisplayBytes()) & vga.draw.linear_mask] ^ 0xFFu];
				break;
			default: break;
		}
	}
}

/* current scan line, for VERT_LINE_CNTR */
static uint16_t Mach32_ScanLine(void) {
	if (vga.draw.delay.htotal <= 0) return 0;
	const double t = PIC_FullIndex() - vga.draw.delay.framestart;
	const long line = (long)(t / vga.draw.delay.htotal);
	return (uint16_t)((line < 0 ? 0 : line) & 0x7FFu);
}

/* Mach32 readings that differ from the Mach8, true if port is one of them */
static bool Mach32_Read(Bitu port,Bitu &r) {
	switch (port) {
		case 0x12EE: /* CONFIG_STATUS_1: VGA enabled, 16-bit ISA, 256Kx4 VRAM (512-bit serial transfer), the DAC type
			      * (Mach32_DACType) */
			r = (1u << 4u) | (Mach32_DACType() << 9u) | (mach32_pci ? (7u << 1u) : 0u); /* PCI: bus type 7 */
			return true;
		case 0x16EE: r = 0x0404u | (mach32_pci ? 0x2000u : 0u); return true; /* CONFIG_STATUS_2: the ROM at C000h; PCI: bit 13
											  * as 86Box */
		case 0x22EE: r = Mach32Reg(0x22EE) & 0xFFu; return true; /* PCI_CNTL (PCI only, see Mach8_Setup) */
		case 0x42E8: { /* SUBSYS_STAT: as the Mach8, MEM_SIZE is 512K only with 512KB for the accelerator */
			const unsigned int id = (mach8.ext_ge_config & 0x08u) ? (mach8.ext_ge_config & 7u) : 2u;
			const uint16_t b = Mach32Reg(0x42EE);
			const bool k512 = vga.mem.memsize < (1u << 20u) || ((b & 0x10u) && vga.mem.memsize - ((b & 0xFu) << 18u) <= (512u << 10u));
			r = (mach8.subsys_stat_irq & 0x0Fu) | 0x08u | (id << 4u) | (k512 ? 0x00u : 0x80u);
			} return true;
		case 0x42EE: r = Mach32Reg(0x42EE) & 0x1Fu; return true; /* MEM_BNDRY */
		case 0x5EEE: /* MEM_CFG; PCI: the aperture base in bits 15:4 */
			r = mach32_pci ? (uint16_t)((Mach32Reg(0x5EEE) & 0x000Fu) | ((PCI_Mach32ApertureBase() >> 20u) << 4u)) : Mach32Reg(0x5EEE);
			return true;
		case 0x8EEE: r = mach8.ext_ge_config & 0x77FFu; return true; /* R_EXT_GE_CONFIG */
		case 0x92EE: r = Mach32Reg(0x7EEE) & 0x0FF0u; return true; /* R_MISC_CNTL */
		/* MAX_WAITSTATES: 9 bits on the ISA cards, all 16 on the PCI card, as ATI's TEST.EXE expects them */
		case 0x6AEE: r = mach32_pci ? mach8.max_waitstates : (mach8.max_waitstates & 0x1FFu); return true;
		case 0xCEEE: r = Mach32_ScanLine(); return true; /* VERT_LINE_CNTR */
		case 0xDAEE: r = *m8r.srcx & 0x7FFu; return true; /* R_SRC_X */
		case 0xDEEE: r = *m8r.srcy & 0x7FFu; return true; /* R_SRC_Y */
		/* CHIP_ID: the 68800-3 has none and reads 0. The 68800-6 has "XX" in bits 0-9 and the revision in bits 12-15,
		 * 22F7h as 86Box has it for the ISA card. ATI's ROM takes 0 as 02F7h and reports bits 12-15 as the ASIC
		 * revision. */
		case 0xFAEE: r = Mach32_ChipID(); return true;
		case 0xF2EE: r = mach8.cmp_mask; return true; /* 68800-6 DEST_COLOR_CMP_MASK */
		default: return false;
	}
}

static Bitu Mach8_Read(Bitu port,Bitu len) {
	Bitu r;

	if (mach32 && Mach32_Read(port,r)) return (len == 1) ? (r & 0xFFu) : r;

	switch (port) {
		case 0x02E8: /* DISP_STAT: bit 0 SENSE (color monitor attached), bit 1 vertical blank, bit 2 HORTOG */
			mach8.hortog ^= 1u;
			r = 0x01u | (Mach8_InVBlank() ? 0x02u : 0x00u) | (mach8.hortog ? 0x04u : 0x00u);
			break;
		case 0x42E8: { /* SUBSYS_STAT */
			/* bit 3 is always read as set, the engine is always idle. The interrupt only comes when it becomes idle. */
			/* MONITORID: 2 IBM 8514 color, or the alias in 7AEEh bits 0-2 if bit 3 is set */
			const unsigned int id = (mach8.ext_ge_config & 0x08u) ? (mach8.ext_ge_config & 7u) : 2u;
			r = (mach8.subsys_stat_irq & 0x0Fu) | 0x08u | (id << 4u) | (mach8_512k ? 0x00u : 0x80u)/*8PLANE*/;
			} break;
		/* CLOCK_SEL: bit 0 reads as the pass-through bit of the mode in use (ADVFUNC_CNTL bit 0 in 8514 mode), as in
		 * 86Box. The Mach32 BIOS saves 4AEEh before it programs the DAC and only switches to 8514 for that and back to
		 * the VGA afterwards if bit 0 is clear, so its Set Mode service (68h) relies on it. */
		case 0x4AEE: r = (mach8.set[0].clock_sel & ~1u) | (Mach8_DisplayActive() ? 1u : 0u); break;
		case 0x6AEE: r = mach8.max_waitstates; break;
		case 0x36EE: r = mach8.fifo_opt; break;
		case 0x52EE: r = mach8.scratch[0]; break;
		case 0x56EE: r = mach8.scratch[1]; break;
		case 0x62EE: /* EXT_GE_STATUS: bits 0-3 CLIP_OVERRUN, 8 CLIP_INSIDE, 9-12 CLIP_FLAGS, 13 GE_ACTIVE, 14 EE_DATA_IN,
			      * 15 POINTS_OUTSIDE (the bit numbers are 86Box's, the guide's OCR lost them) */
			r = (ATI_Mach8EEPROM_Read() ? 0x4000u : 0u) | (Mach8_EngineBusy() ? 0x2000u : 0u) | (mach8.clip_overrun & 0x0Fu);
			if (!mach32)
				r |= (mach8.clip_points_out ? 0x8000u : 0u) | ((unsigned int)(mach8.clip_flags & 0x0Fu) << 9u) |
					(mach8.clip_inside ? 0x0100u : 0u);
			break;
		case 0x72EE: r = (uint16_t)mach8.bounds_left; break;
		case 0x76EE: r = (uint16_t)mach8.bounds_top; break;
		case 0x7AEE: r = (uint16_t)mach8.bounds_right; break;
		case 0x7EEE: r = (uint16_t)mach8.bounds_bottom; break;
		case 0x96EE: r = mach8.majcount; break;
		case 0xA2EE: r = mach8.linedraw_opt & 0x06EEu; break; /* the Mach8 keeps only these bits, FFFFh reads 06EEh (86Box) */
		case 0x82EE: r = mach8.patt_data_index; break;
		case 0xD6EE: r = mach8.patt_index & 0x1Fu; break; /* PATT_INDEX (ATI's TEST.COM register test) */
		case 0x86EE: r = 0; break; /* no register in the Mach32 guide; ATI's HDILOAD (Adapter Interface) writes engine
					    * registers and repeats that until 86EEh reads 0, so the card reads 0 there */
		case 0x42EE: r = 0; break; /* Mach8 (the Mach32 reads MEM_BNDRY above): HDILOAD reads 42EEh on both chips and
					    * writes its bits 3:0 to CRT_OFFSET_HI and GE_OFFSET_HI, so a Mach8 reads 0 there
					    * (86Box returns its MEM_BNDRY latch, 0 on the Mach8) */
		case 0x12EE: /* CONFIG_STATUS_1 */
			r = 0x01u/*clock chip*/ | (mach8_bus8 ? 0u : 0x02u)/*16-bit bus*/ | (mach8_512k ? 0u : (1u << 5u))/*1MB*/ | 0x80u/*ROM enabled*/;
			/* 8514/Ultra: EEPROM_ENA (its own EEPROM, ATI's INSTALL for it reports "EEPROM is disabled" without it) and
			 * ROM_LOCATION, the ROM in 2KB steps from C000h (WHATVGA) */
			if (ati_8514ultra) {
				extern Bitu ati_8514ultra_rom;
				r |= 0x08u | (uint16_t)(((ati_8514ultra_rom >> 11u) & 0x7Fu) << 9u);
			}
			break;
		case 0x16EE: /* CONFIG_STATUS_2: SHARE_CLOCK (the clock of the VGA on the Graphics Ultra), write per bit */
			r = (ati_8514ultra ? 0x00u : 0x01u) | 0x08u;
			break;
		case 0x9AEE: r = (1u << mach8.fifo_count) - 1u; break; /* EXT_FIFO_STATUS: empty, except in the FIFO test */
		case 0x32EE: r = mach8.local_cntl; break;
		case 0x3AEE: r = mach8.fifo_count ? (mach8.fifo_tag[0] & ~2u) : 0u; break; /* FIFO_TEST_TAG */
		case 0x1AEE: /* FIFO_TEST_DATA, takes the entry out */
			r = 0;
			if (mach8.fifo_count) {
				r = mach8.fifo_data[0];
				mach8.fifo_count--;
				for (unsigned int i=0;i < mach8.fifo_count;i++) {
					mach8.fifo_tag[i] = mach8.fifo_tag[i+1u];
					mach8.fifo_data[i] = mach8.fifo_data[i+1u];
				}
			}
			break;
		/* CRT registers in use. The Graphics Ultra BIOS looks for H_DISP = 9Fh (1280) when it sets a mode. */
		case 0xB2EE: { const Mach8CRTC c = Mach8_ActiveCRTC(); r = (c.h_disp & 0xFFu) | ((c.h_total & 0xFFu) << 8u); } break;
		case 0xB6EE: r = Mach8_ActiveCRTC().h_sync_strt & 0xFFu; break;
		case 0xBAEE: r = Mach8_ActiveCRTC().h_sync_wid & 0x3Fu; break;
		case 0xC2EE: r = Mach8_ActiveCRTC().v_total & 0xFFFu; break;
		case 0xC6EE: r = Mach8_ActiveCRTC().v_disp & 0xFFFu; break;
		case 0xCAEE: r = Mach8_ActiveCRTC().v_sync_strt & 0xFFFu; break;
		case 0xD2EE: r = Mach8_ActiveCRTC().v_sync_wid & 0x3Fu; break;
		default:
			LOG(LOG_VGAMISC,LOG_NORMAL)("Mach8: read from unhandled port %04x",(unsigned int)port);
			r = 0xFFFFu;
			break;
	}

	if (len == 1) {
		/* the high byte at port+1 is read separately */
		r &= 0xFFu;
	}
	return r;
}

/* byte accesses to the high half of a 16-bit register */
static void Mach8_WriteHi(Bitu port,Bitu val,Bitu len) {
	(void)len;
	/* a byte write to the odd port changes the high byte only: combine it with the register's low byte (ATI's Mach32 PCI
	 * BIOS writes F0h to 36EFh, which must keep the memory size in MISC_OPTIONS bits 2-3) */
	const Mach8CRTC &crtc = mach8.set[mach8.shadow_set];
	Bitu lo;
	switch (port - 1u) {
		case 0x02E8: lo = crtc.h_total; break;
		case 0x06E8: lo = crtc.h_disp; break;
		case 0x0AE8: lo = crtc.h_sync_strt; break;
		case 0x0EE8: lo = crtc.h_sync_wid; break;
		case 0x12E8: lo = crtc.v_total; break;
		case 0x16E8: lo = crtc.v_disp; break;
		case 0x1AE8: lo = crtc.v_sync_strt; break;
		case 0x1EE8: lo = crtc.v_sync_wid; break;
		case 0x22E8: lo = crtc.disp_cntl; break;
		case 0x42E8: lo = mach8.subsys_cntl & ~0xFu; break;
		case 0x46E8: lo = mach8.rom_page_sel; break;
		case 0x4AE8: lo = mach8.advfunc_cntl; break;
		case 0x4AEE: lo = crtc.clock_sel; break;
		case 0x26EE: lo = mach8.crt_pitch; break;
		case 0x2AEE: lo = mach8.crt_offset; break;
		case 0x2EEE: lo = mach8.crt_offset >> 16u; break;
		case 0x6EEE: lo = mach8.ge_offset; break;
		case 0x72EE: lo = mach8.ge_offset >> 16u; break;
		case 0x76EE: lo = mach8.ge_pitch; break;
		case 0x46EE: lo = crtc.lock; break;
		case 0x5AEE: lo = mach8.shadow_set; break;
		case 0x52EE: lo = mach8.scratch[0]; break;
		case 0x56EE: lo = mach8.scratch[1]; break;
		case 0x6AEE: lo = mach8.max_waitstates; break;
		case 0x36EE: lo = mach8.fifo_opt; break;
		case 0x7AEE: lo = mach8.ext_ge_config; break;
		case 0x32EE: lo = mach8.local_cntl; break;
		default: lo = 0; break;
	}
	Mach8_Write(port - 1u,(lo & 0xFFu) | ((val & 0xFFu) << 8u),2);
}

static Bitu Mach8_ReadHi(Bitu port,Bitu len) {
	(void)len;
	return (Mach8_Read(port - 1u,2) >> 8u) & 0xFFu;
}

/* the 8514/A DAC ports are the board's one DAC */
void write_p3c6(Bitu port,Bitu val,Bitu iolen);
void write_p3c7(Bitu port,Bitu val,Bitu iolen);
void write_p3c8(Bitu port,Bitu val,Bitu iolen);
void write_p3c9(Bitu port,Bitu val,Bitu iolen);
Bitu read_p3c6(Bitu port,Bitu iolen);
Bitu read_p3c7(Bitu port,Bitu iolen);
Bitu read_p3c8(Bitu port,Bitu iolen);
Bitu read_p3c9(Bitu port,Bitu iolen);

/* Mach32 with the ATI68875 or ATI68860: EXT_GE_CONFIG bits 12-13 (RS3:2) select the DAC's other registers (control,
 * clock select, multiplexing; the ATI68860's GMR), bit 14 the 8 bits per color of 16 and 24 bpp (the guide, appendix
 * F). They are kept, the display takes the format from EXT_GE_CONFIG. */
static inline unsigned int Mach32_DACExt(void) {
	return mach32 ? ((mach8.ext_ge_config >> 12u) & 3u) : 0u;
}

static inline bool Mach32_DAC8(void) {
	return mach32 && (mach8.ext_ge_config & 0x4000u) != 0;
}

static void Mach8_DACWrite(Bitu port,Bitu val,Bitu iolen) {
	if (Mach32_DACExt() != 0u) {
		mach8.dac_ext[(Mach32_DACExt() << 2u) | ((port - 0x2EAu + 2u) & 3u)] = (uint8_t)val;
		return;
	}
	if (port == 0x2ED && Mach32_DAC8()) val = (val & 0xFFu) >> 2u;
	switch (port) {
		case 0x2EA: write_p3c6(0x3C6,val & 0xFFu,1); break;
		case 0x2EB: write_p3c7(0x3C7,val & 0xFFu,1); break;
		case 0x2EC: write_p3c8(0x3C8,val & 0xFFu,1); break;
		case 0x2ED: write_p3c9(0x3C9,val & 0xFFu,1); break;
	}
	(void)iolen;
}

static Bitu Mach8_DACRead(Bitu port,Bitu iolen) {
	(void)iolen;
	if (Mach32_DACExt() != 0u) return mach8.dac_ext[(Mach32_DACExt() << 2u) | ((port - 0x2EAu + 2u) & 3u)];
	if (port == 0x2ED && Mach32_DAC8()) return (read_p3c9(0x3C9,1) << 2u) & 0xFFu;
	switch (port) {
		case 0x2EA: return read_p3c6(0x3C6,1);
		case 0x2EB: return read_p3c7(0x3C7,1) & 1u; /* only bit 0, 1 after a write to 2EBh, on the Mach8 too (ATI's TEST.COM) */
		case 0x2EC: return read_p3c8(0x3C8,1);
		case 0x2ED: return read_p3c9(0x3C9,1);
	}
	return 0xFF;
}

/*----------------------------------------------------------------------------------------------------*/
/* ATI extended engine
 *
 * From the ATI "Programmer's Guide to the Mach32 Registers" (REG688000-15), chapter 9, the WHATVGA notes, and what
 * ATI's RADICAL driver for Windows 3.1 (MACHW3.DRV) expects:
 * - DP_CONFIG (CEEEh) selects the color sources, the monochrome source that picks foreground or background, and
 *   read or write. The mixes are the 8514/A ones (BAEEh/B6EEh write the mix bits of BAE8h/B6E8h).
 * - Writing DEST_Y_END (AEEEh) starts a blit: the first row begins at CUR_X, the following rows at DEST_X_START,
 *   each ends at DEST_X_END. SCAN_TO_X (CAEEh) draws one row from CUR_X to it. X ranges do not include the larger
 *   coordinate: going left, the first pixel is the one left of the start. In Y the first row is drawn and
 *   DEST_Y_END is not, up or down. Every second write to SCAN_TO_X only moves CUR_X (polygon scan conversion),
 *   until CUR_X or CUR_Y is set (also through LINEDRAW).
 * - Lines: LINEDRAW (FEEEh, 16-bit coordinates), BRES_COUNT (96EEh, Bresenham values from the 8514/A registers or
 *   45 degree steps) and EXT_SHORT_STROKE (C6EEh). Clip exceptions are not needed, any line can be drawn here.
 * - The blit source is a trajectory of its own, from SRC_X/SRC_Y (8EE8h/8AE8h) to SRC_X_END, then from SRC_X_START
 *   on the next row in the direction of SRC_Y_DIR. (The driver copies a 32 pixel wide screen area to one long
 *   off-screen row and back.)
 * - Pattern: PATT_INDEX is the first pixel of each row, counting down when drawing to the left. PATT_LENGTH bit 14
 *   moves the start by bits 8-12 pixels per row, backwards with bit 13 (not documented; the driver draws diagonal
 *   hatches and vertical dashed lines with it).
 * - Host data through PIX_TRANS (E2E8h) is one stream of bits or pixels, rows do not start at a byte or word.
 *   16-bit transfers have the high byte first unless DP_CONFIG bit 12 is set. 16-bit reads return pairs of pixels,
 *   also across rows, and the last word of an odd number of pixels has a 0 (from 86Box, vid_ati_mach8.c, which says it
 *   was measured on a real card. RADICAL only reads rows of multiples of 4 pixels, or single rows).
 * - Monochrome host data for a blit to the left: the leftmost pixel is the most significant bit, so each byte starts with
 *   bit 0 (Mach32 guide, page 9-42).
 * - A monochrome blit source uses RD_MASK as is, not rotated as for the 8514/A commands. */


Bitu XGA_GetMixResult(Bitu mixmode, Bitu srcval, Bitu dstdata);
void XGA_Write(Bitu port, Bitu val, Bitu len);
Bitu XGA_Read(Bitu port, Bitu len);

/* operation in progress, waiting for host data (or finished) */
struct Mach8Op {
	bool		active;             /* write operation waiting for host data */
	bool		line;
	int		x,y,xend,yend,xstart,xstep,ystep;
	int		srcx,srcy;
	unsigned int	patt_row;           /* pattern index of the first pixel in this row */
	unsigned int	patt;
	/* lines */
	unsigned int	count;
	int		err,e1,e2,majx,majy,diagx,diagy;
	/* host data */
	uint32_t	bits;               /* monochrome data, first pixel in bit (nbits-1) */
	unsigned int	nbits;
	uint16_t	pix[8];             /* color pixels */
	unsigned int	npix;
	uint8_t		half;               /* 16 bpp: first byte of a pixel */
	bool		have_half;
	uint8_t		lo;                 /* 16-bit transfer done as two byte writes */
	bool		fill;               /* polygon fill state in this row */
	unsigned int	rowpix;             /* pixels done in this row */
	bool		fg8514;             /* the foreground source is that of FRGD_MIX (Mach8_StartBlit) */
};

static Mach8Op m8op;
static std::vector<uint8_t> m8_readback;
static size_t m8_readback_pos = 0;

static bool Mach8_ReadPending(void) {
	return m8_readback_pos < m8_readback.size();
}

static void Mach8_EngineReset(void) {
	memset(&m8op,0,sizeof(m8op));
	m8_readback.clear();
	m8_readback_pos = 0;
}

static inline int Mach8_Signed12(uint16_t v) {
	return (v & 0x800u) ? ((int)(v & 0xFFFu) - 0x1000) : (int)(v & 0xFFFu);
}

/* byte address of a pixel and the shift of its bits in that byte (the 512KB banks, or the nibble in 4 bpp); the GE
 * offset counts 4 bytes in every depth. src: the blit source, which has its own pitch and offset on the 68800-6. */
static inline bool Mach8_Address(int x,int y,uint32_t &addr,unsigned int &sh,const bool src=false) {
	if (x < 0 || y < 0) return false;
	/* Graphics Ultra with the 8514/A pitch (ADVFUNC_CNTL written after GE_PITCH): X wraps modulo 1024, and the address
	 * at the end of the memory (86Box, measured on a real card; ATI's TEST.COM Test Sequence 2, the points (555h,2AAh)
	 * and (2AAh,555h) of pairs 16h and 17h end up at (155h,2AAh) and (2AAh,155h) in its signature) */
	const bool wrap = !mach32 && !mach8_packed4;
	if (wrap && mach8.compat_layout) x &= 0x3FF;
	const uint32_t width = src ? (mach8.src_pitch ? mach8.src_pitch : 128u) * 8u : (uint32_t)vga.s3.xga_screen_width;
	const uint32_t off = (src ? mach8.src_offset : mach8.ge_offset) * 4u;
	const uint32_t p = ((uint32_t)y * width) + (uint32_t)x;
	uint32_t a;
	if (mach8_packed4) {
		a = Mach32_Packed4Byte(p) + off;
		sh = (p & 1u) ? 4u : 0u;
	}
	else {
		a = p * mach8_pixel_bytes + off;
		sh = mach8_bank_shift;
	}
	if (wrap) a &= Mach8_MemSize() - 1u;
	if (a + mach8_pixel_bytes > Mach8_MemSize()) return false;
	addr = a;
	return true;
}

/* bits of a pixel: 8 (4 with 512KB) or 16 */
static inline unsigned int Mach8_PixMask(void) {
	return (mach8_pixel_bytes == 2u) ? 0xFFFFu : mach8_planes;
}

static inline unsigned int Mach8_ReadPixel(uint32_t a,unsigned int sh) {
	const uint8_t *mem = Mach8_Mem();
	if (mach8_pixel_bytes == 2u) return mem[a] | ((unsigned int)mem[a+1u] << 8u);
	return (mem[a] >> sh) & mach8_planes;
}

static inline unsigned int Mach8_GetPixel(int x,int y,const bool src=false) {
	uint32_t a;
	unsigned int sh;
	return Mach8_Address(x,y,a,sh,src) ? Mach8_ReadPixel(a,sh) : 0u;
}

static inline unsigned int Mach8_FgSrc(void) {
	return m8op.fg8514 ? ((*m8r.foremix >> 5u) & 3u) : ((mach8.dp_config >> 13u) & 7u);
}
static inline unsigned int Mach8_BgSrc(void) { return (mach8.dp_config >> 7u) & 3u; }
static inline unsigned int Mach8_MonoSrc(void) { return (mach8.dp_config >> 5u) & 3u; }

/* Graphics Ultra foreground sources that the Mach32 guide does not list (86Box, measured on a real card, ATI's TEST.COM
 * Test Sequence 1), 8 bpp only:
 * - 4: destination pixel k of a row is 11h times the number of source pixels 4k..4k+3 of that row that have all RD_MASK
 *   bits set; beyond a quarter of the source width, each of those reads as (k mod 16) * 11h. Always the foreground.
 * - 6: host data like source 2, each byte picks a color pattern byte (Mach8_Src6Byte).
 * - 7: as 6, with the blit source pixel in place of the host data. */
static inline bool Mach8_ExtraSrc(unsigned int sel) {
	return !mach32 && mach8_pixel_bytes == 1u && (sel == 4u || sel == 6u || sel == 7u);
}

/* DP_CONFIG bit 11 clear: ((byte & 7) << 2) | (x & 1), whatever PATT_INDEX and PATT_LENGTH say; set: byte >> 2 (86Box says
 * that this is not right in every case on the card) */
static inline unsigned int Mach8_Src6Byte(unsigned int b,int x) {
	if (mach8.dp_config & 0x800u) return mach8.patt_color[(b >> 2u) & 0x1Fu];
	return mach8.patt_color[((b & 7u) << 2u) | ((unsigned int)x & 1u)];
}

static inline bool Mach8_NeedsHostColor(void) {
	return Mach8_FgSrc() == 2u || (Mach8_MonoSrc() != 0u && Mach8_BgSrc() == 2u) ||
		(Mach8_FgSrc() == 6u && Mach8_ExtraSrc(6u));
}

/* DP_CONFIG bit 1 (polygon fill type C): the blit source is the outline */
static inline bool Mach8_PolyFill(void) {
	return (mach8.dp_config & 2u) != 0 && !m8op.line;
}

/* LINEDRAW_OPT bit 1: one pixel in each row, see XGA_Mach8PolyLine() in vga_xga.cpp */
static inline bool Mach8_PolyLine(void) {
	return (mach8.linedraw_opt & 2u) != 0;
}

static inline bool Mach8_NeedsSource(void) {
	return Mach8_PolyFill() || Mach8_MonoSrc() == 3u || Mach8_FgSrc() == 3u || Mach8_BgSrc() == 3u ||
		((Mach8_FgSrc() == 4u || Mach8_FgSrc() == 7u) && Mach8_ExtraSrc(Mach8_FgSrc()));
}

/* 68800-6: 8x8 mono pattern (PATT_LENGTH bit 7, or bit 15 for block writes with MISC_OPTIONS bit 10) */
static inline bool Mach32_Pattern8x8(void) {
	return mach32_chip6 && ((mach8.patt_length & 0x80u) || ((mach8.patt_length & 0x8000u) && (mach8.fifo_opt & 0x400u)));
}

static inline unsigned int Mach8_PatternPeriod(void) {
	return (mach8.patt_length & 0x1Fu) + 1u;
}

/* one pixel of the drawing trajectory; returns false if host data is needed first */
static bool Mach8_DrawPixel(int x,int y,const bool plot=true) {
	const unsigned int mono = Mach8_MonoSrc();
	const bool hostcolor = Mach8_NeedsHostColor();

	if (mono == 2u && m8op.nbits == 0) return false;
	if (hostcolor && m8op.npix == 0) return false;

	unsigned int hostpix = 0,src = 0,src4 = 0;
	const unsigned int pm = Mach8_PixMask();
	const unsigned int k = m8op.rowpix++;
	bool fg = true;

	if (hostcolor) {
		hostpix = m8op.pix[0];
		m8op.npix--;
		for (unsigned int i=0;i < m8op.npix;i++) m8op.pix[i] = m8op.pix[i+1u];
	}
	if (Mach8_NeedsSource()) {
		const int s = Mach8_Signed12(mach8.src_x_start),e = Mach8_Signed12(mach8.src_x_end);
		const int sstep = (e < s) ? -1 : 1;
		src = Mach8_GetPixel(sstep < 0 ? (m8op.srcx - 1) : m8op.srcx,m8op.srcy,true);
		if (Mach8_FgSrc() == 4u && Mach8_ExtraSrc(4u)) {
			const int row = m8op.srcx - (int)k * sstep,w = (e < s) ? (s - e) : (e - s);
			const unsigned int rm = *m8r.readmask & pm;
			for (unsigned int j=0;j < 4u;j++) {
				const unsigned int px = ((int)k < (w >> 2)) ? Mach8_GetPixel(row + (int)(k * 4u + j),m8op.srcy,true) : ((k & 15u) * 0x11u);
				if ((px & rm) == rm) src4 += 0x11u;
			}
		}
		m8op.srcx += sstep;
		if (m8op.srcx == e) {
			m8op.srcx = s;
			m8op.srcy += (mach8.src_y_dir & 1u) ? 1 : -1;
		}
		/* outline pixels toggle the fill state, the left edge is filled and the right edge is not */
		if (Mach8_PolyFill() && ((src | ~*m8r.readmask) & pm) == pm) m8op.fill = !m8op.fill;
	}

	const unsigned int pi = m8op.patt % Mach8_PatternPeriod();
	switch (mono) {
		case 0: break;
		case 1:
			if (Mach32_Pattern8x8()) /* a byte for each row in 10h-17h, the leftmost pixel in bit 7, aligned to the screen */
				fg = ((mach8.patt_mono[((unsigned int)y & 7u) * 2u] << ((unsigned int)x & 7u)) & 0x80u) != 0;
			else
				fg = ((mach8.patt_mono[(pi >> 3u) & 15u] << (pi & 7u)) & 0x80u) != 0;
			break;
		case 2: m8op.nbits--; fg = ((m8op.bits >> m8op.nbits) & 1u) != 0; break;
		case 3: fg = (src & *m8r.readmask & pm) != 0; break;
	}
	if (Mach8_FgSrc() == 4u && Mach8_ExtraSrc(4u)) fg = true;
	/* the pattern advances with the trajectory. A line advances it by its length, not after its end point (ATI's TEST.COM
	 * Test Sequence 2 pairs 1Ah-1Fh; 86Box) */
	if (!(m8op.line && m8op.count == 1u && !(mach8.linedraw_opt & 0x04u))) {
		const unsigned int p = Mach8_PatternPeriod();
		m8op.patt = (!m8op.line && m8op.xstep < 0) ? ((pi + p - 1u) % p) : ((pi + 1u) % p);
	}

	if (!plot) return true;
	if (x < Mach8_Signed12(*m8r.scissor_x1) || x > Mach8_Signed12(*m8r.scissor_x2) ||
		y < Mach8_Signed12(*m8r.scissor_y1) || y > Mach8_Signed12(*m8r.scissor_y2)) return true;
	xga_inside_scissor = true;
	if (!(mach8.dp_config & 0x10u)) return true; /* DRAW off */
	if (Mach8_PolyFill() && !m8op.fill) return true;

	uint32_t a;
	unsigned int sh;
	if (!Mach8_Address(x,y,a,sh)) return true;

	unsigned int c = 0;
	switch (fg ? Mach8_FgSrc() : Mach8_BgSrc()) {
		case 0: c = *m8r.backcolor; break;
		case 1: c = *m8r.forecolor; break;
		case 2: c = hostpix; break;
		case 3: c = src; break;
		case 5: /* 16 bpp: 16 pixels of two bytes (an assumption, the guide only says 32 bytes) */
			if (mach8_pixel_bytes == 2u) c = mach8.patt_color[(pi*2u) & 31u] | ((unsigned int)mach8.patt_color[(pi*2u+1u) & 31u] << 8u);
			else c = mach8.patt_color[pi];
			break;
		case 4: if (Mach8_ExtraSrc(4u)) c = src4; break;
		case 6: if (Mach8_ExtraSrc(6u)) c = Mach8_Src6Byte(hostpix,x); break;
		case 7: if (Mach8_ExtraSrc(7u)) c = Mach8_Src6Byte(src,x); break;
		default: break;
	}
	/* Graphics Ultra 92EEh bits 3-5: a compare function as in DEST_CMP_FN, of this pixel against EAEEh. Where it is true the
	 * pixel is drawn as a background one (86Box, measured on a real card; TEST.COM Test Sequence 1). */
	if (!mach32 && fg && (mach8.src_cmp_fn & 0x38u)) {
		const unsigned int sc = mach8.src_cmp_color & pm;
		bool t = false;
		switch ((mach8.src_cmp_fn >> 3u) & 7u) {
			case 1: t = true; break;
			case 2: t = (c & pm) >= sc; break;
			case 3: t = (c & pm) < sc; break;
			case 4: t = (c & pm) != sc; break;
			case 5: t = (c & pm) == sc; break;
			case 6: t = (c & pm) <= sc; break;
			case 7: t = (c & pm) > sc; break;
		}
		if (t) {
			fg = false;
			if (Mach8_BgSrc() == 0u) c = *m8r.backcolor;
		}
	}
	c &= pm;

	uint8_t *mem = Mach8_Mem();
	if ((uintptr_t)(mem + a) < mach32_accel_write_low) return true; /* Mach32: below the memory boundary */
	const unsigned int dst = Mach8_ReadPixel(a,sh);
	const unsigned int wm = *m8r.writemask & pm;
	const unsigned int cm = mach32_chip6 ? (mach8.cmp_mask & pm) : wm; /* the planes compared */

	if (mach8_pixel_bytes == 2u) {
		if (Mach32_Compare16(dst,*m8r.color_compare,cm)) return true;
	}
	else if (!mach32 && (mach8.dest_cmp_fn & 0x40u)) {
		/* Graphics Ultra, DEST_CMP_FN bit 6: not a color compare. Bit 4 picks the nibble of the destination (0 high,
		 * 1 low), the test is "that nibble is 0 or Fh", bit 3 the pixels written: 0 those, 1 the others. Bit 5 is
		 * ignored. (86Box, measured on a real card; ATI's TEST.COM Test Sequence 1 uses 40h and 48h.) */
		const unsigned int nib = (mach8.dest_cmp_fn & 0x10u) ? (dst & 0xFu) : ((dst >> 4u) & 0xFu);
		const bool edge = nib == 0u || nib == 0xFu;
		if (edge == ((mach8.dest_cmp_fn & 0x08u) != 0)) return true;
	}
	else if (mach8.dest_cmp_fn & 0x38u) { /* pixels for which the comparison is true are not updated */
		const unsigned int d = dst & cm,cmp = *m8r.color_compare & cm;
		bool t = false;
		switch ((mach8.dest_cmp_fn >> 3u) & 7u) {
			case 1: t = true; break;
			case 2: t = d >= cmp; break;
			case 3: t = d < cmp; break;
			case 4: t = d != cmp; break;
			case 5: t = d == cmp; break;
			case 6: t = d <= cmp; break;
			case 7: t = d > cmp; break;
		}
		if (t) return true;
	}

	const unsigned int r = (unsigned int)XGA_GetMixResult((fg ? *m8r.foremix : *m8r.backmix) & 0x1Fu,c,dst);
	mach8_pixels_written++;
	if (mach8_pixel_bytes == 2u) {
		const unsigned int v = (dst & ~wm) | (r & wm);
		mem[a] = (uint8_t)v;
		mem[a+1u] = (uint8_t)(v >> 8u);
	}
	else mem[a] = (uint8_t)((mem[a] & ~(wm << sh)) | ((r & wm) << sh));
	return true;
}

static void Mach8_StoreCur(int x,int y) {
	mach8.line_curx = (int16_t)x;
	mach8.line_cury = (int16_t)y;
	*m8r.curx = (uint16_t)(x & 0xFFF);
	*m8r.cury = (uint16_t)(y & 0xFFF);
}

static void Mach8_RowStart(void) {
	m8op.fill = false;
	m8op.rowpix = 0;
	/* PATT_LENGTH bit 14: next row starts further on in the pattern */
	if (mach8.patt_length & 0x4000u) {
		const unsigned int p = Mach8_PatternPeriod(),s = ((mach8.patt_length >> 8u) & 0x1Fu) % p;
		m8op.patt_row = (m8op.patt_row + ((mach8.patt_length & 0x2000u) ? (p - s) : s)) % p;
	}
	m8op.patt = m8op.patt_row;
}

/* run the operation until it is finished or needs more host data */
static void Mach8_ReadOut(int px,int py,bool lsb_first,unsigned int &nbits,uint8_t &bits);
static void Mach8_ReadEnd(unsigned int nbits,uint8_t bits);

/* a line with DP_CONFIG bit 0 clear: its pixels go to the host, in the order drawn (ATI's TEST.COM, Test Sequence 2, reads
 * back a row it has written through LINEDRAW) */
static void Mach8_RunLineRead(void) {
	unsigned int nbits = 0;
	uint8_t bits = 0;

	while (m8op.count != 0) {
		int px = m8op.x;
		bool plot = true;
		if (Mach8_PolyLine()) {
			const bool last = m8op.count == 1u && !(mach8.linedraw_opt & 0x04u);
			plot = last || (m8op.err >= 0 ? m8op.diagy : m8op.majy) != 0;
			if (px < Mach8_Signed12(*m8r.scissor_x1)) px = Mach8_Signed12(*m8r.scissor_x1);
		}
		if (plot) Mach8_ReadOut(px,m8op.y,m8op.majx < 0,nbits,bits);
		m8op.count--;
		if (m8op.err >= 0) { m8op.x += m8op.diagx; m8op.y += m8op.diagy; m8op.err += m8op.e2; }
		else { m8op.x += m8op.majx; m8op.y += m8op.majy; m8op.err += m8op.e1; }
	}
	Mach8_ReadEnd(nbits,bits);
	m8op.active = false;
}

static void Mach8_Run(void) {
	if (m8op.active && m8op.line && !(mach8.dp_config & 1u)) Mach8_RunLineRead();
	while (m8op.active) {
		if (m8op.line) {
			if (m8op.count == 0) {
				m8op.active = false;
				mach8.patt_index = (uint16_t)(m8op.patt & 0x1Fu);
				break;
			}
			int px = m8op.x;
			bool plot = true;
			if (Mach8_PolyLine()) {
				const bool last = m8op.count == 1u && !(mach8.linedraw_opt & 0x04u);
				plot = last || (m8op.err >= 0 ? m8op.diagy : m8op.majy) != 0;
				if (px < Mach8_Signed12(*m8r.scissor_x1)) px = Mach8_Signed12(*m8r.scissor_x1);
			}
			if (!Mach8_DrawPixel(px,m8op.y,plot)) return;
			m8op.count--;
			if (m8op.err >= 0) { m8op.x += m8op.diagx; m8op.y += m8op.diagy; m8op.err += m8op.e2; }
			else { m8op.x += m8op.majx; m8op.y += m8op.majy; m8op.err += m8op.e1; }
			continue;
		}

		if (m8op.x != m8op.xend) {
			if (!Mach8_DrawPixel(m8op.xstep < 0 ? (m8op.x - 1) : m8op.x,m8op.y)) return;
			m8op.x += m8op.xstep;
			if (m8op.x != m8op.xend) continue;
		}
		if (m8op.ystep == 0) { /* SCAN_TO_X */
			m8op.active = false;
			Mach8_StoreCur(m8op.x,m8op.y);
			break;
		}
		m8op.y += m8op.ystep;
		m8op.x = m8op.xstart;
		Mach8_RowStart();
		if (m8op.y == m8op.yend) {
			m8op.active = false;
			Mach8_StoreCur(m8op.x,m8op.y);
		}
	}
	/* Mach32: SRC_X/SRC_Y read back as the current source position (R_SRC_X, R_SRC_Y, guide page 9-60). The Mach8
	 * leaves them as written (86Box), which brings ATI's TEST.COM Test Sequence 1 signature five classes closer. */
	if (!m8op.active && Mach8_NeedsSource() && mach32) {
		*m8r.srcx = (uint16_t)(m8op.srcx & 0xFFF);
		*m8r.srcy = (uint16_t)(m8op.srcy & 0xFFF);
	}
	if (!m8op.active) Mach8_EngineDone();
}

static void Mach8_BeginOp(bool line) {
	XGA_Write(0x9AE8,0,2); /* NOP: an unfinished 8514/A host transfer ends here */
	Mach8_EngineReset();
	xga_inside_scissor = false;
	m8op.line = line;
	m8op.srcx = Mach8_Signed12(*m8r.srcx);
	m8op.srcy = Mach8_Signed12(*m8r.srcy);
	m8op.patt_row = m8op.patt = mach8.patt_index & 0x1Fu;
}

/* DP_CONFIG bit 0 clear: the pixels go to the host. READ_MODE (bit 2): monochrome, a pixel is 1 if all planes selected by
 * RD_MASK (not rotated) are set. 8 pixels per byte, the next row follows without padding. The leftmost pixel is the most
 * significant bit in both directions (Mach32 guide, pages 8-47, 8-48 and 9-42). */
static void Mach8_ReadOut(int px,int py,bool lsb_first,unsigned int &nbits,uint8_t &bits) {
	if (mach8.dp_config & 4u) {
		if (((Mach8_GetPixel(px,py) | ~*m8r.readmask) & Mach8_PixMask()) == Mach8_PixMask())
			bits |= (uint8_t)(lsb_first ? (1u << nbits) : (0x80u >> nbits));
		if (++nbits == 8u) {
			m8_readback.push_back(bits);
			nbits = 0;
			bits = 0;
		}
	}
	else {
		/* the Graphics Ultra reads a pixel outside the scissors as FFh (86Box, measured on a real card) */
		const bool outside = !mach32 && (px < Mach8_Signed12(*m8r.scissor_x1) || px > Mach8_Signed12(*m8r.scissor_x2) ||
			py < Mach8_Signed12(*m8r.scissor_y1) || py > Mach8_Signed12(*m8r.scissor_y2));
		const unsigned int p = outside ? 0xFFu : Mach8_GetPixel(px,py);
		m8_readback.push_back((uint8_t)p);
		if (mach8_pixel_bytes == 2u) m8_readback.push_back((uint8_t)(p >> 8u)); /* 16 bpp: low byte first */
	}
	if (px >= Mach8_Signed12(*m8r.scissor_x1) && px <= Mach8_Signed12(*m8r.scissor_x2) &&
		py >= Mach8_Signed12(*m8r.scissor_y1) && py <= Mach8_Signed12(*m8r.scissor_y2))
		xga_inside_scissor = true;
}

static void Mach8_ReadEnd(unsigned int nbits,uint8_t bits) {
	if (nbits != 0) m8_readback.push_back(bits);
	if ((mach8.dp_config & 0x200u) && (m8_readback.size() & 1u)) m8_readback.push_back(0); /* 16-bit transfers */
}

static void Mach8_StartRead(void) {
	unsigned int nbits = 0;
	uint8_t bits = 0;

	for (;;) {
		while (m8op.x != m8op.xend) {
			Mach8_ReadOut(m8op.xstep < 0 ? (m8op.x - 1) : m8op.x,m8op.y,m8op.xstep < 0,nbits,bits);
			m8op.x += m8op.xstep;
		}
		if (m8op.ystep == 0) break;
		m8op.y += m8op.ystep;
		m8op.x = m8op.xstart;
		if (m8op.y == m8op.yend) break;
	}
	Mach8_ReadEnd(nbits,bits);
	Mach8_StoreCur(m8op.x,m8op.y);
}

static void Mach8_StartBlit(bool scan,uint16_t endval) {
	/* SCAN_TO_X with the DRAW bit of DP_CONFIG clear: if CMD or FRGD_MIX was written after DP_CONFIG, the data path is that
	 * of the 8514/A registers. The Graphics Ultra BIOS needs it for the memory addressing test at POST, it never sets
	 * DP_CONFIG for that. The rule is from 86Box (vid_ati_mach8.c), which says it was measured on a real card. Not done
	 * here if it needs host data. */
	if (scan && mach8.dp_compat && !(mach8.dp_config & 0x10u)) {
		const uint16_t fg = (*m8r.foremix >> 5u) & 3u,bg = (*m8r.backmix >> 5u) & 3u,mono = (*m8r.pix_cntl >> 6u) & 3u;

		if (fg != 2u && bg != 2u && mono != 2u) {
			const uint16_t dp = mach8.dp_config;

			mach8.dp_config = (uint16_t)(0x0011u | (fg << 13u) | (bg << 7u) | (mono << 5u));
			Mach8_StartBlit(true,endval);
			mach8.dp_config = dp;
			return;
		}
	}

	Mach8_BeginOp(false);
	/* Graphics Ultra: in a blit (DEST_Y_END) or SCAN_TO_X the foreground source is that of FRGD_MIX if FRGD_MIX or CMD
	 * was written after DP_CONFIG, the background and monochrome sources stay with DP_CONFIG (86Box, measured on a real
	 * card; ATI's ULTRA.DRV writes FRGD_MIX after DP_CONFIG and still feeds host data). For SCAN_TO_X with DRAW set in
	 * DP_CONFIG this is from ATI's TEST.COM Test Sequence 1: entry 607 (DP_CONFIG 6211h, then FRGD_MIX 27h) paints
	 * FRGD_COLOR, its signature has A5h there under the line of entry 616. */
	if (!mach32 && mach8.dp_compat) m8op.fg8514 = true;

	if (scan) {
		mach8.scan_move = !mach8.scan_move;
		if (!mach8.scan_move) { /* second write: move only */
			Mach8_StoreCur(Mach8_Signed12(endval),Mach8_Signed12(*m8r.cury));
			return;
		}
	}
	else {
		mach8.scan_move = false;
	}

	m8op.x = Mach8_Signed12(*m8r.curx);
	m8op.y = Mach8_Signed12(*m8r.cury);
	if (scan) {
		m8op.xend = m8op.xstart = Mach8_Signed12(endval);
		m8op.xstep = (m8op.xend < m8op.x) ? -1 : 1;
		m8op.ystep = 0;
	}
	else {
		m8op.xstart = Mach8_Signed12(mach8.dest_x_start);
		m8op.xend = Mach8_Signed12(mach8.dest_x_end);
		m8op.xstep = (m8op.xend < m8op.xstart) ? -1 : 1;
		m8op.yend = Mach8_Signed12(endval);
		m8op.ystep = (m8op.yend < m8op.y) ? -1 : 1;
		if (m8op.y == m8op.yend) return;
		/* CUR_X outside of the row: nothing left of it, do not run away */
		if ((m8op.xstep > 0) ? (m8op.x > m8op.xend) : (m8op.x < m8op.xend)) m8op.x = m8op.xend;
	}

	if (!(mach8.dp_config & 1u)) {
		Mach8_StartRead();
		return;
	}
	m8op.active = true;
	Mach8_Run();
}

static void Mach8_StartLine(void) {
	const int x1 = mach8.line_curx,y1 = mach8.line_cury;
	const int x2 = mach8.line_x,y2 = mach8.line_y;
	const int dx = (x2 < x1) ? (x1 - x2) : (x2 - x1),dy = (y2 < y1) ? (y1 - y2) : (y2 - y1);
	const int sx = (x2 < x1) ? -1 : 1,sy = (y2 < y1) ? -1 : 1;
	const bool ymajor = dy > dx;
	const int maj = ymajor ? dy : dx,min = ymajor ? dx : dy;

	Mach8_BeginOp(true);
	m8op.x = x1; m8op.y = y1;
	m8op.majx = ymajor ? 0 : sx; m8op.majy = ymajor ? sy : 0;
	m8op.diagx = sx; m8op.diagy = sy;
	m8op.e1 = 2 * min;
	m8op.e2 = 2 * (min - maj);
	m8op.err = (2 * min) - maj - ((x1 < x2) ? 1 : 0);
	m8op.count = (unsigned int)maj + ((mach8.linedraw_opt & 0x04u) ? 0u : 1u);


	m8op.active = true;
	Mach8_Run();
	Mach8_StoreCur(x2,y2);
}

/* 45 degree steps, counterclockwise from 0 = right */
static const int8_t m8_degx[8] = { 1, 1, 0,-1,-1,-1, 0, 1 };
static const int8_t m8_degy[8] = { 0,-1,-1,-1, 0, 1, 1, 1 };

static void Mach8_StartVector(unsigned int dir,unsigned int length,bool draw) {
	const int x = Mach8_Signed12(*m8r.curx),y = Mach8_Signed12(*m8r.cury);

	if (draw) {
		Mach8_BeginOp(true);
		m8op.x = x; m8op.y = y;
		m8op.majx = m8op.diagx = m8_degx[dir];
		m8op.majy = m8op.diagy = m8_degy[dir];
		m8op.count = length + ((mach8.linedraw_opt & 0x04u) ? 0u : 1u);
		m8op.active = true;
		Mach8_Run();
	}
	Mach8_StoreCur(x + (m8_degx[dir] * (int)length),y + (m8_degy[dir] * (int)length));
}

/* BRES_COUNT: line from the Bresenham values in ERR_TERM, 8AE8h (axial) and 8EE8h (diagonal) */
static void Mach8_StartRawLine(unsigned int count) {
	if (mach8.linedraw_opt & 0x08u) { /* DIR_TYPE: degrees */
		Mach8_StartVector((mach8.linedraw_opt >> 5u) & 7u,count,true);
		return;
	}
	const int sx = (mach8.linedraw_opt & 0x20u) ? 1 : -1,sy = (mach8.linedraw_opt & 0x80u) ? 1 : -1;
	const bool ymajor = (mach8.linedraw_opt & 0x40u) != 0;
	/* 13 bits, bit 12 the sign (Mach32 guide pages 8-39, 8-52, 8-53), as XGA_Mach8Signed13() */
	const auto s13 = [](uint16_t r) { return (r & 0x1000u) ? ((int)(r & 0x1FFFu) - 0x2000) : (int)(r & 0x1FFFu); };
	const int err = s13(*m8r.errterm);
	const int ax = s13(*m8r.srcy);
	const int dg = s13(*m8r.srcx);

	Mach8_BeginOp(true);
	m8op.x = Mach8_Signed12(*m8r.curx); m8op.y = Mach8_Signed12(*m8r.cury);
	m8op.majx = ymajor ? 0 : sx; m8op.majy = ymajor ? sy : 0;
	m8op.diagx = sx; m8op.diagy = sy;
	m8op.err = err; m8op.e1 = ax; m8op.e2 = dg;
	m8op.count = count + ((mach8.linedraw_opt & 0x04u) ? 0u : 1u);
	m8op.active = true;
	Mach8_Run();
	Mach8_StoreCur(m8op.x,m8op.y);
}

/* an engine register write during an 8514/A host data transfer (not a read) ends it */
/* val: the register write that ends the host data, see XGA_Mach8EndHostData() */
static void Mach8_EndHostData(const Bitu val) {
	if (XGA_HostWritePending()) {
		XGA_Mach8EndHostData((uint8_t)val);
		Mach8_EngineDone();
	}
}

/* BOUNDS (72EEh-7EEEh): every point written through LINEDRAW, a coordinate outside the device space -512..1535 counts as
 * 2047 beyond it or -2048 before it (ATI's TEST.COM 1.46V1, Test Sequence 2 pairs 11h-17h; 86Box, measured on a real
 * card) */
static void Mach8_BoundsPoint(int x,int y) {
	x = (x > 1535) ? 2047 : ((x < -512) ? -2048 : x);
	y = (y > 1535) ? 2047 : ((y < -512) ? -2048 : y);
	if (x < mach8.bounds_left) mach8.bounds_left = (int16_t)x;
	if (x > mach8.bounds_right) mach8.bounds_right = (int16_t)x;
	if (y < mach8.bounds_top) mach8.bounds_top = (int16_t)y;
	if (y > mach8.bounds_bottom) mach8.bounds_bottom = (int16_t)y;
}

/* Mach8 LINEDRAW pre-clip (Mach32 guide page 7-10, pages 9-29 to 9-34; the details as 86Box has them, fitted there to ATI's
 * TEST.COM Test Sequence 2 on a real Graphics Ultra). CLIP_MODE is LINEDRAW_OPT bits 9-10: 0 none, 1 lines (a line with
 * both ends beyond the same scissor edge is rejected: not drawn, a move), 2 polygon boundaries (as 1, but not for the left
 * edge, those are clamped to the scissor), 3 nothing rejected. A line with an end outside the device space -512..1535 that is not rejected
 * is a clip exception: it and all following line ends are not drawn and counted in CLIP_OVERRUN, until a start point.
 * In CLIP_MODE 0 such a line is dropped. Returns true when the line is not to be drawn. The Mach32 is not done this way
 * (86Box: it counts differently), there it only keeps the point. */
static uint8_t Mach8_ClipOutcode(int x,int y) {
	uint8_t c = 0;
	if (y < Mach8_Signed12(*m8r.scissor_y1)) c |= 8u;
	if (y > Mach8_Signed12(*m8r.scissor_y2)) c |= 4u;
	if (x < Mach8_Signed12(*m8r.scissor_x1)) c |= 2u;
	if (x > Mach8_Signed12(*m8r.scissor_x2)) c |= 1u;
	return c;
}

static bool Mach8_ClipPoint(unsigned int idx,int x,int y) {
	if (mach32) return false;
	const auto in_dev = [](int px,int py) { return px >= -512 && px <= 1535 && py >= -512 && py <= 1535; };
	const unsigned int mode = (mach8.linedraw_opt >> 9u) & 3u;
	const uint8_t rej = (mode == 2u) ? 0x0Du : ((mode == 1u) ? 0x0Fu : 0x00u); /* edges that reject */
	const uint8_t ca = Mach8_ClipOutcode(mach8.clip_x,mach8.clip_y),cb = Mach8_ClipOutcode(x,y);
	const bool a_in = in_dev(mach8.clip_x,mach8.clip_y),b_in = in_dev(x,y);

	mach8.clip_flags = cb;
	if (idx != 3u) { /* start point (index 1) or a point that only moves (index 5) */
		mach8.clip_points_out = !b_in;
		mach8.clip_overrun = 0;
		mach8.clip_exception = false;
		if (idx == 5u || mode == 0u || (cb & rej) != 0u) mach8.clip_inside = false;
		mach8.clip_x = (int16_t)x;
		mach8.clip_y = (int16_t)y;
		return true;
	}

	if (!b_in) mach8.clip_points_out = true;
	if (mach8.clip_exception) {
		mach8.clip_overrun = (uint8_t)((mach8.clip_overrun + 1u) & 0x0Fu);
		return true;
	}
	if (mode == 0u) {
		mach8.clip_inside = false;
		if (!a_in || !b_in) return true;
	}
	else if ((ca & cb & rej) != 0u) {
		mach8.clip_inside = false;
		mach8.clip_x = (int16_t)x;
		mach8.clip_y = (int16_t)y;
		return true;
	}
	else if (a_in && b_in) {
		mach8.clip_inside = !(ca & cb & ((mode == 2u) ? 0x0Du : 0x0Fu)); /* CLIP_MODE 3: all edges, nothing rejected */
	}
	else {
		mach8.clip_exception = true;
		mach8.clip_overrun = 1;
		return true;
	}
	mach8.clip_x = (int16_t)x;
	mach8.clip_y = (int16_t)y;
	return false;
}

static void Mach8_ExtWrite(Bitu port,Bitu val,Bitu len) {
	const uint16_t v = (uint16_t)val;

	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);

	switch (port) {
		/* PATT_DATA_INDEX: 6 bits read back on the Mach8 (ATI's TEST.COM 1.46V1 for the 8514/Ultra and Graphics Ultra) and
		 * the 68800-3, 5 on the 68800-6 and the PCI card (ATI's TEST.EXE) */
		case 0x82EE: mach8.patt_data_index = v & (mach32_chip6 ? 0x1Fu : 0x3Fu); break;
		case 0x8EEE: {
			const unsigned int i = mach8.patt_data_index & 0x1Fu;
			if (i < 0x10u) {
				mach8.patt_color[i*2u] = (uint8_t)v;
				mach8.patt_color[i*2u+1u] = (uint8_t)(v >> 8u);
			}
			else if (i < 0x18u) {
				mach8.patt_mono[(i-0x10u)*2u] = (uint8_t)v;
				mach8.patt_mono[(i-0x10u)*2u+1u] = (uint8_t)(v >> 8u);
			}
			mach8.patt_data_index = (uint16_t)((mach8.patt_data_index & 0x20u) | ((i + 1u) & 0x1Fu));
			} break;
		case 0x96EE: mach8.majcount = v & 0x1FFFu; Mach8_StartRawLine(v & 0x7FFu); break;
		case 0x9AEE: mach8.linedraw_index = v & 7u; break;
		case 0xA2EE:
			mach8.linedraw_opt = v;
			if (v & 0x100u) {
				mach8.bounds_left = mach8.bounds_top = 2047;
				mach8.bounds_right = mach8.bounds_bottom = -2048;
			}
			break;
		case 0xA6EE: mach8.dest_x_start = v; break;
		case 0xAAEE: mach8.dest_x_end = v; break;
		case 0xAEEE: mach8.dest_y_end = v; Mach8_StartBlit(false,v); break;
		case 0xB2EE: mach8.src_x_start = v; break;
		case 0xBEEE: mach8.src_x_end = v; break;
		case 0xC2EE: mach8.src_y_dir = v; break;
		case 0xB6EE: *m8r.backmix = (uint16_t)((*m8r.backmix & ~0x1Fu) | (v & 0x1Fu)); break;
		case 0xBAEE: *m8r.foremix = (uint16_t)((*m8r.foremix & ~0x1Fu) | (v & 0x1Fu)); break;
		case 0xC6EE: { /* two vectors, the low byte first with LSB_FIRST */
			const uint8_t a = (uint8_t)((mach8.dp_config & 0x1000u) ? v : (v >> 8u));
			const uint8_t b = (uint8_t)((mach8.dp_config & 0x1000u) ? (v >> 8u) : v);
			Mach8_StartVector((a >> 5u) & 7u,a & 0xFu,(a & 0x10u) != 0);
			Mach8_StartVector((b >> 5u) & 7u,b & 0xFu,(b & 0x10u) != 0);
			} break;
		case 0xCAEE: Mach8_StartBlit(true,v); break;
		case 0xCEEE:
			mach8.dp_config = v;
			mach8.dp_compat = false;
			/* Graphics Ultra: the foreground source 0-3 (6 counts as 2) also becomes that of the 8514/A FRGD_MIX, so
			 * for 8514/A commands the register written last chooses it (86Box, measured on a real card; ATI's
			 * TEST.COM: a host data rectangle with CMD 43F1h after DP_CONFIG 4211h). Background and monochrome
			 * sources not measured. Without its own polygon fill (bit 1) it also ends the 8514/A polygon fill of
			 * PIX_CNTL bit 2: an inference, TEST.COM Test Sequence 2 pair 0Fh draws that rectangle with PIX_CNTL
			 * still at A004h from pair 02h, into an empty area. */
			if (!mach32) {
				const unsigned int fs = ((v >> 13u) & 7u) == 6u ? 2u : ((v >> 13u) & 7u);
				if (fs <= 3u) *m8r.foremix = (uint16_t)((*m8r.foremix & ~0x60u) | (fs << 5u));
				if (!(v & 2u)) *m8r.pix_cntl = (uint16_t)(*m8r.pix_cntl & ~4u);
			}
			break;
		case 0xD2EE: mach8.patt_length = v; break;
		case 0xD6EE: mach8.patt_index = v & 0x1Fu; break;
		case 0xDAEE: *m8r.scissor_x1 = v & 0xFFFu; break;
		case 0xDEEE: *m8r.scissor_y1 = v & 0xFFFu; break;
		case 0xE2EE: *m8r.scissor_x2 = v & 0xFFFu; break;
		case 0xE6EE: *m8r.scissor_y2 = v & 0xFFFu; break;
		case 0x92EE: mach8.src_cmp_fn = v; break;    /* not in the Mach32 guide, see Mach8_DrawPixel() */
		case 0xEAEE: mach8.src_cmp_color = v; break;
		case 0x86EE: case 0x8AEE:
			break; /* no write registers in the Mach32 guide, the Graphics Ultra BIOS writes them in the FIFO test */
		case 0xEEEE: mach8.dest_cmp_fn = v; break;
		case 0xFEEE:
			mach8.scan_move = false; /* sets CUR_X/CUR_Y as well, directly or as the end of a line */
			switch (mach8.linedraw_index) {
				case 0: case 4: Mach8_StoreCur((int16_t)v,mach8.line_cury); mach8.linedraw_index++; break;
				case 1: case 5:
					Mach8_StoreCur(mach8.line_curx,(int16_t)v);
					Mach8_BoundsPoint(mach8.line_curx,(int16_t)v);
					Mach8_ClipPoint(mach8.linedraw_index,mach8.line_curx,(int16_t)v);
					mach8.linedraw_index = (mach8.linedraw_index == 1) ? 2 : 4;
					break;
				case 2: mach8.line_x = (int16_t)v; mach8.linedraw_index = 3; break;
				case 3:
					mach8.line_y = (int16_t)v;
					mach8.linedraw_index = 2;
					Mach8_BoundsPoint(mach8.line_x,mach8.line_y);
					if (Mach8_ClipPoint(3,mach8.line_x,mach8.line_y)) /* not drawn: CUR where the engine is, the end */
						Mach8_StoreCur(mach8.clip_x,mach8.clip_y);    /* after a rejected line, else the start */
					else
						Mach8_StartLine();
					break;
				default: break;
			}
			break;
		default:
			LOG(LOG_VGAMISC,LOG_NORMAL)("Mach8: write to unhandled extended engine port %04x val %04x",(unsigned int)port,v);
			break;
	}
}

/* CUR_X, CUR_Y */
static void Mach8_CurWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);
	XGA_Write(port,val,len);
	mach8.scan_move = false;
	mach8.line_curx = (int16_t)Mach8_Signed12(*m8r.curx);
	mach8.line_cury = (int16_t)Mach8_Signed12(*m8r.cury);
}

static void Mach8_MajCountWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);
	mach8.majcount = (uint16_t)(val & 0x1FFFu);
	XGA_Write(port,val,len);
}

/* after an 8514/A command and each PIX_TRANS access: the engine is idle when no host data are missing any more. A pixel
 * inside the scissors is reported at once. */
static void Mach8_8514Progress(const bool was_busy) {
	if (was_busy && !XGA_HostDataPending()) Mach8_EngineDone();
	else if (xga_inside_scissor) {
		Mach8_SetIRQStatus(0x02u);
		xga_inside_scissor = false;
	}
}

/* the 8514/A engine registers without a function of their own here */
static void Mach8_RegWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);
	if (port == 0xAAE8) /* 68800-6: WRT_MASK loads DEST_COLOR_CMP_MASK too */
		mach8.cmp_mask = (len == 1) ? (uint16_t)((mach8.cmp_mask & 0xFF00u) | (val & 0xFFu)) : (uint16_t)val;
	XGA_Write(port,val,len);
}

static void Mach8_FrgdMixWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);
	XGA_Write(port,val,len);
	mach8.dp_compat = true;
}

static void Mach8_CmdWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);
	mach8.dp_compat = true;
	Mach8_EngineReset(); /* an 8514/A command ends an extended engine transfer */
	xga_inside_scissor = false;
	XGA_Write(port,val,len);
	Mach8_8514Progress(true);
}

static void Mach8_ShortStrokeWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	Mach8_EndHostData(val);
	(void)port;
	xga_inside_scissor = false;
	XGA_Mach8ShortStroke(val,len);
	Mach8_8514Progress(true);
}

static Bitu Mach8_GPStatRead(Bitu port,Bitu len) {
	const Bitu r = XGA_Read(0x9AE8,2) | (Mach8_ReadPending() ? 0x100u : 0u) /* DATA READY */ | (Mach8_EngineBusy() ? 0x200u : 0u);
	if (port & 1u) return (r >> 8u) & 0xFFu;
	return (len == 1) ? (r & 0xFFu) : r;
}

static void Mach8_HostByte(uint8_t b) {
	if (Mach8_MonoSrc() == 2u) {
		if (!m8op.line && m8op.xstep < 0) { /* to the left: bit 0 first */
			uint8_t r = 0;
			for (unsigned int i=0;i < 8u;i++) if (b & (1u << i)) r |= (uint8_t)(0x80u >> i);
			b = r;
		}
		m8op.bits = (m8op.bits << 8u) | b;
		m8op.nbits += 8u;
	}
	else if (mach8_pixel_bytes == 2u) { /* 16 bpp: two bytes, low byte first, for a pixel */
		if (!m8op.have_half) {
			m8op.half = b;
			m8op.have_half = true;
		}
		else {
			m8op.have_half = false;
			if (m8op.npix < 8u) m8op.pix[m8op.npix++] = (uint16_t)(m8op.half | (b << 8u));
		}
	}
	else if (m8op.npix < 8u) m8op.pix[m8op.npix++] = b;
}

static void Mach8_PixTransWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	if (!m8op.active) {
		/* the 8514/A engine, the high byte port only exists for 16-bit accesses there */
		if (port == 0xE2E8 || port == 0xE2EA) {
			const bool busy = XGA_HostDataPending();
			if (busy) {
				XGA_Write(port,val,len);
				Mach8_8514Progress(busy);
			}
			/* no drawing command: PIX_TRANS is the background color (Mach32 guide, page 8-15), also for data after the
			 * last pixel. 86Box only does this for words, bytes are ignored here as well. */
			else if (len >= 2 && port == 0xE2E8) XGA_Write(0xA2E8,val & 0xFFFFu,2);
		}
		return;
	}
	if (len >= 4) {
		Mach8_PixTransWrite(port,val & 0xFFFFu,2);
		if (m8op.active) Mach8_PixTransWrite(port,(val >> 16u) & 0xFFFFu,2);
		return;
	}

	const bool w16 = (mach8.dp_config & 0x200u) != 0;
	if (!w16) {
		Mach8_HostByte((uint8_t)val); /* 8-bit transfers, through either byte */
	}
	else {
		if (len == 1) {
			if (!(port & 1u)) { m8op.lo = (uint8_t)val; return; }
			val = m8op.lo | ((val & 0xFFu) << 8u);
		}
		const uint8_t lo = (uint8_t)val,hi = (uint8_t)(val >> 8u);
		if (mach8.dp_config & 0x1000u) { Mach8_HostByte(lo); Mach8_HostByte(hi); }
		else { Mach8_HostByte(hi); Mach8_HostByte(lo); }
	}
	Mach8_Run();
	if (m8op.active && xga_inside_scissor) {
		Mach8_SetIRQStatus(0x02u);
		xga_inside_scissor = false;
	}
}

/* E6E8h: PIX_TRANS during a transfer, else the foreground color */
static void Mach8_PixTransFgWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	if (m8op.active || XGA_HostDataPending()) Mach8_PixTransWrite(0xE2E8,val,len);
	else if (len >= 2) XGA_Write(0xA6E8,val,len);
}

/* BKGD_COLOR, FRGD_COLOR: host data during an 8514/A transfer, as PIX_TRANS (Mach32 guide, page 8-14) */
static void Mach8_ColorWrite(Bitu port,Bitu val,Bitu len) {
	if (!Mach8_FIFOWrite(port,val,len)) return;
	if (!m8op.active && XGA_HostWritePending()) {
		if (!(port & 1u)) Mach8_PixTransWrite(0xE2E8,val,len);
	}
	else XGA_Write(port,val,len);
}

static uint8_t Mach8_ReadbackPixel(void) {
	if (!Mach8_ReadPending()) return 0;
	const uint8_t p = m8_readback[m8_readback_pos++];
	if (!Mach8_ReadPending()) Mach8_EngineDone();
	return p;
}

static Bitu Mach8_PixTransRead(Bitu port,Bitu len) {
	if (Mach8_FIFOLocked()) return (len >= 4) ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u); /* the value is a guess */
	if (!Mach8_ReadPending()) {
		if (port == 0xE2E8 || port == 0xE2EA) {
			const bool busy = XGA_HostDataPending();
			/* INVALID_IO: no pixels to read (DATA READY is clear), locks the FIFO */
			if (!(XGA_Read(0x9AE8,2) & 0x100u)) Mach8_SetIRQStatus(0x04u);
			const Bitu r = XGA_Read(port,len);
			Mach8_8514Progress(busy);
			return r;
		}
		return 0xFF;
	}
	if (len >= 4) {
		const Bitu a = Mach8_PixTransRead(port,2);
		return a | (Mach8_PixTransRead(port,2) << 16u);
	}
	if (len == 1) return Mach8_ReadbackPixel();
	if (!(mach8.dp_config & 0x200u)) { const Bitu p = Mach8_ReadbackPixel(); return p | (p << 8u); }
	const Bitu a = Mach8_ReadbackPixel(),b = Mach8_ReadbackPixel();
	return (mach8.dp_config & 0x1000u) ? (a | (b << 8u)) : ((a << 8u) | b);
}

/*----------------------------------------------------------------------------------------------------*/

/* VGA DAC ports: no effect while the monitor shows the Mach8. ATI's RADICAL driver for Windows 3.1 loads its palette
 * through 02ECh/02EDh and then runs the same loop on 3C8h/3C9h with a start index that is not one any more. The ATI
 * BIOS switches passthrough back to the VGA before it loads the VGA palette. */
static void Mach8_VGADACWrite(Bitu port,Bitu val,Bitu iolen) {
	if (Mach8_DisplayActive()) return;
	switch (port) {
		case 0x3C6: write_p3c6(port,val,iolen); break;
		case 0x3C7: write_p3c7(port,val,iolen); break;
		case 0x3C8: write_p3c8(port,val,iolen); break;
		case 0x3C9: write_p3c9(port,val,iolen); break;
	}
}

/* ATI 8514/Ultra next to another VGA: two DACs, the VGA's (3C6h-3C9h) and its own (02EAh-02EDh), and the monitor shows one
 * of them. vga.dac holds the one shown, so that the VGA DAC code makes the colors of the picture; the other one waits in
 * mach8_ultra_dac. Port access to the DAC not shown swaps it in for the access, and the color it sent to the picture is
 * made again from the one shown. */
static void Mach8_UltraSwapDAC(void) {
	std::swap(vga.dac.pel_mask,mach8_ultra_dac.pel_mask);
	std::swap(vga.dac.pel_index,mach8_ultra_dac.pel_index);
	std::swap(vga.dac.state,mach8_ultra_dac.state);
	std::swap(vga.dac.write_index,mach8_ultra_dac.write_index);
	std::swap(vga.dac.read_index,mach8_ultra_dac.read_index);
	for (unsigned int i=0;i < 256u;i++) std::swap(vga.dac.rgb[i],mach8_ultra_dac.rgb[i]);
}

/* the display switched (passthrough): the DAC of the picture into vga.dac */
static void Mach8_UltraSyncDAC(void) {
	if (!ati_8514ultra || Mach8_DisplayActive() == mach8_ultra_dac_shown) return;
	Mach8_UltraSwapDAC();
	mach8_ultra_dac_shown = !mach8_ultra_dac_shown;
	VGA_DAC_UpdateColorPalette();
}

static void Mach8_UltraDACAccess(bool ultra,Bitu port,Bitu val,bool write,Bitu &r) {
	const bool swap = ultra != mach8_ultra_dac_shown;
	if (swap) Mach8_UltraSwapDAC();
	const uint8_t idx = vga.dac.write_index;
	if (write) {
		switch (port & 3u) {
			case 2: write_p3c6(0x3C6,val,1); break;
			case 3: write_p3c7(0x3C7,val,1); break;
			case 0: write_p3c8(0x3C8,val,1); break;
			case 1: write_p3c9(0x3C9,val,1); break;
		}
	}
	else {
		switch (port & 3u) {
			case 2: r = read_p3c6(0x3C6,1); break;
			case 3: r = read_p3c7(0x3C7,1) & (ultra ? 1u : 3u); break; /* 02EBh: only bit 0 (ATI's TEST.COM) */
			case 0: r = read_p3c8(0x3C8,1); break;
			case 1: r = read_p3c9(0x3C9,1); break;
		}
	}
	if (swap) {
		Mach8_UltraSwapDAC();
		if (write && (port & 3u) == 1u) VGA_DAC_UpdateColor(idx);
	}
}

static void Mach8_UltraDACWrite(Bitu port,Bitu val,Bitu iolen) {
	(void)iolen;
	Bitu r = 0;
	Mach8_UltraDACAccess(true,port,val & 0xFFu,true,r);
}

static Bitu Mach8_UltraDACRead(Bitu port,Bitu iolen) {
	(void)iolen;
	Bitu r = 0xFF;
	Mach8_UltraDACAccess(true,port,0,false,r);
	return r;
}

static void Mach8_UltraVGADACWrite(Bitu port,Bitu val,Bitu iolen) {
	(void)iolen;
	Bitu r = 0;
	Mach8_UltraDACAccess(false,port,val & 0xFFu,true,r);
}

static Bitu Mach8_UltraVGADACRead(Bitu port,Bitu iolen) {
	(void)iolen;
	Bitu r = 0xFF;
	Mach8_UltraDACAccess(false,port,0,false,r);
	return r;
}

/*----------------------------------------------------------------------------------------------------*/
/* Mach32 ROM BIOS services (Mach32 register guide, appendix B), far calls to the ROM at offsets 64h, 68h, 6Ch and 70h.
 * ATI's Windows 3.1 driver (31MACH.DRV) calls them from 16-bit protected mode with a code selector for the ROM and
 * ES:BX in its data segment. The ROM code (int10_memory.cpp) runs a callback that works out the register writes, which
 * the ROM code then does itself with OUT so that a virtual display driver sees them:
 *
 *   push bp / push dx / sub sp,200h / mov bp,sp / callback / ...
 *
 * The callback leaves at SS:BP the number of writes, a word that is not zero for an error (carry set on return) and
 * the pairs of port and value. Registers the service returns are set by the callback. */

/* CRT parameters of the modes (appendix D: 640x480 60Hz, 800x600 60Hz, 1024x768 60Hz, 1280x1024 60Hz), with the
 * clocks of the 18811-1 */
struct Mach32Mode {
	uint16_t	width,height;
	uint8_t		h_total,h_disp,h_sync_strt,h_sync_wid;
	uint16_t	v_total,v_disp,v_sync_strt;
	uint8_t		v_sync_wid,disp_cntl;
	uint16_t	clock_sel;          /* bits 11-8 VFIFO_DEPTH, as ATI's BIOS (Query bytes 0Ah-0Bh) */
	uint8_t		max_depth;          /* with the ATI68875 */
	uint8_t		max_depth_68860;    /* with the ATI68860: 1024x768 in 24 bpp, as ATI's PCI BIOS lists it */
};

static const Mach32Mode mach32_modes[4] = {
	{  640, 480, 0x63,0x4F,0x52,0x2C, 0x418,0x3BF,0x3D6, 0x22,0x23,0x0250, 24, 24 },
	{  800, 600, 0x83,0x63,0x68,0x10, 0x4E3,0x4AB,0x4B3, 0x04,0x23,0x0330, 24, 24 },
	{ 1024, 768, 0xA7,0x7F,0x82,0x31, 0x649,0x5FF,0x602, 0x26,0x23,0x053C, 16, 24 },
	{ 1280,1024, 0xD6,0x9F,0xA9,0x2E, 0x852,0x7FF,0x800, 0x25,0x23,0x0628,  8,  8 },
};

uint16_t ATI_EEPROM_GetWord(unsigned int addr); /* vga_ati.cpp */

/* The other timings of the guide's appendix D that the EEPROM can select (words 07h-0Ah, Mach32_Mode), by resolution and
 * enable bit. Their maximum depths are those of the resolution's default mode. CLOCK_SEL bits 11-8 (VFIFO_DEPTH, used
 * with DRAM) are not in appendix D; they are the values ATI's BIOS gives in the Query for the same timings, which grow
 * with the dot clock (2 up to 32MHz, 3 up to 45MHz, 4 at 50MHz, 5 at 65MHz, 6 at 75MHz). ATI's BIOS never offers
 * 1280x1024, its 6 here is the one of the nearest clock. */
struct Mach32Timing {
	uint8_t		res,bit;
	uint8_t		h_total,h_disp,h_sync_strt,h_sync_wid;
	uint16_t	v_total,v_disp,v_sync_strt;
	uint8_t		v_sync_wid,disp_cntl;
	uint16_t	clock_sel;
};

static const Mach32Timing mach32_timings[] = {
	{ 0,0, 0x69,0x4F,0x52,0x25, 0x40B,0x3BF,0x3D0, 0x23,0x23,0x0224 }, /* D-3  640x480 72Hz */
	{ 1,0, 0x84,0x63,0x6D,0x10, 0x580,0x4AB,0x4C2, 0x0C,0x33,0x030C }, /* D-6  800x600 95Hz interlaced */
	{ 1,1, 0x84,0x63,0x6E,0x10, 0x580,0x4AB,0x4C2, 0x2C,0x33,0x027C }, /* D-5  800x600 89Hz interlaced */
	{ 1,2, 0x7F,0x63,0x66,0x09, 0x4E0,0x4AB,0x4B0, 0x02,0x23,0x030C }, /* D-7  800x600 56Hz */
	{ 1,4, 0x7D,0x63,0x64,0x12, 0x4F3,0x4AB,0x4C0, 0x2C,0x23,0x031C }, /* D-9  800x600 70Hz */
	{ 1,5, 0x82,0x63,0x6A,0x0F, 0x531,0x4AB,0x4F8, 0x06,0x23,0x0410 }, /* D-10 800x600 72Hz */
	{ 2,0, 0x9D,0x7F,0x81,0x16, 0x668,0x5FF,0x600, 0x08,0x33,0x031C }, /* D-12 1024x768 87Hz interlaced */
	{ 2,2, 0xA5,0x7F,0x83,0x31, 0x649,0x5FF,0x602, 0x26,0x23,0x0638 }, /* D-15 1024x768 70Hz */
	{ 2,3, 0xA0,0x7F,0x82,0x31, 0x649,0x5FF,0x602, 0x26,0x23,0x0638 }, /* D-16 1024x768 72Hz */
	{ 3,0, 0xC7,0x9F,0xA9,0x0A, 0x8F8,0x7FF,0x861, 0x0A,0x33,0x062C }, /* D-18 1280x1024 87Hz interlaced */
	{ 3,1, 0xC7,0x9F,0xA9,0x0A, 0x838,0x7FF,0x811, 0x0A,0x33,0x062C }, /* D-19 1280x1024 95Hz interlaced */
};

/* Mode i (0 640x480, 1 800x600, 2 1024x768, 3 1280x1024) as DOSBox-X's BIOS sets it up, from the EEPROM as ATI's BIOS
 * does (the guide, appendix C):
 * - words 07h-0Ah, one for each resolution: USE_STORED_PARMS (bit 1 for 640x480, else bit 7) takes a CRT parameter
 *   table (words 0Dh, 1Ch, ... 67h). As ATI's BIOS (Mach32_ISA.BIN 58CEh/597Fh) the table is found by its words 1-2,
 *   which hold the VGA mode numbers it is for (12h 640x480, 6Ah 800x600, 55h 1024x768; the guide calls them reserved
 *   for 8514 tables), not by the offset in bits 15-8. A table with PARM_TYPE 1 (8514 parameters) and CRTC_USAGE 1 gives
 *   the CRT registers (words 3-9) and the maximum pixel depth (word 0 bits 11-9: 0 = 8 bpp, 1 = 16, 2 = 24). ATI's BIOS
 *   has no mode number for 1280x1024 and leaves a mode out when no table is found, we keep it with the enable bits.
 * - else the highest enable bit picks a timing of appendix D: 640x480 bit 0 72Hz; 800x600 bits 0-5 95Hz interlaced,
 *   89Hz interlaced, 56, 60, 70, 72Hz; 1024x768 bits 0-3 87Hz interlaced, 60, 70, 72Hz (bit 4, 66Hz, is "not active");
 *   1280x1024 bits 0-1 87Hz and 95Hz interlaced.
 * - none: 60Hz (mach32_modes), 1280x1024 on the 68800-3 87Hz interlaced: 31MACH.DRV refuses a non-interlaced 1280x1024
 *   in 16 colors below ASIC revision 2 ("Error MACHW3-99").
 * ATI's BIOS converts timings of its own (in VGA form), its sync positions differ from appendix D by a character or a
 * line in some modes. Interlaced modes are shown with both fields as one frame. */
static const Mach32Mode &Mach32_Mode(unsigned int i) {
	static Mach32Mode cur[4];
	Mach32Mode &m = cur[i];
	m = mach32_modes[i];
	const uint16_t w = ATI_EEPROM_GetWord(7u + i);
	static const uint8_t vga_mode[4] = { 0x12, 0x6A, 0x55, 0x00 };
	const unsigned int stored = (i == 0u) ? 0x02u : 0x80u;
	for (unsigned int o=0x0Du;o <= 0x67u && (w & stored) && vga_mode[i] != 0u;o += 0x0Fu) {
		const uint16_t f = ATI_EEPROM_GetWord(o),n1 = ATI_EEPROM_GetWord(o + 1u),n2 = ATI_EEPROM_GetWord(o + 2u);
		const unsigned int c = vga_mode[i];
		if (!((n1 >> 8u) == c || (n1 & 0xFFu) == c || (n2 >> 8u) == c || (n2 & 0xFFu) == c)) continue;
		if (!(f & 0x0100u)) continue; /* VGA parameters: for the VGA mode, not the accelerator */
		if ((f & 0x0040u) && ((f >> 9u) & 7u) <= 2u) {
			static const uint8_t depth[3] = { 8, 16, 24 };
			const uint16_t h = ATI_EEPROM_GetWord(o + 3u),hs = ATI_EEPROM_GetWord(o + 4u),vd = ATI_EEPROM_GetWord(o + 8u);
			m.h_total = (uint8_t)(h >> 8u); m.h_disp = (uint8_t)h;
			m.h_sync_strt = (uint8_t)(hs >> 8u); m.h_sync_wid = (uint8_t)hs;
			m.v_total = ATI_EEPROM_GetWord(o + 5u);
			m.v_disp = ATI_EEPROM_GetWord(o + 6u);
			m.v_sync_strt = ATI_EEPROM_GetWord(o + 7u);
			m.v_sync_wid = (uint8_t)(vd >> 8u); m.disp_cntl = (uint8_t)vd;
			m.clock_sel = ATI_EEPROM_GetWord(o + 9u); /* with its VFIFO_DEPTH, as ATI's BIOS */
			m.max_depth = m.max_depth_68860 = depth[(f >> 9u) & 7u];
			return m;
		}
	}
	static const unsigned int rate_bits[4] = { 0x01u, 0x3Fu, 0x0Fu, 0x03u }; /* 1024x768 bit 4 (66Hz) is "not active" */
	const unsigned int bits = w & rate_bits[i];
	int hb = -1; /* the highest enable bit; the 60Hz bits (800x600 bit 3, 1024x768 bit 1) have no entry: mach32_modes */
	for (int b=5;b >= 0 && hb < 0;b--) if (bits & (1u << (unsigned int)b)) hb = b;
	if (hb < 0 && i == 3u && !mach32_chip6) hb = 0;
	const Mach32Timing *best = NULL;
	for (const Mach32Timing &t : mach32_timings) if (t.res == i && (int)t.bit == hb) best = &t;
	if (best != NULL) {
		m.h_total = best->h_total; m.h_disp = best->h_disp; m.h_sync_strt = best->h_sync_strt; m.h_sync_wid = best->h_sync_wid;
		m.v_total = best->v_total; m.v_disp = best->v_disp; m.v_sync_strt = best->v_sync_strt;
		m.v_sync_wid = best->v_sync_wid; m.disp_cntl = best->disp_cntl; m.clock_sel = best->clock_sel;
	}
	return m;
}

/* the deepest mode the Query offers; a mode that fits only in 4 bpp is offered with depth 4 */
static const unsigned int mach32_max_emulated_depth = 24;

static std::vector<uint16_t> m32_out; /* register writes for the ROM code: port, value, ... */

static void Mach32_Out(uint16_t port,uint16_t val) {
	m32_out.push_back(port);
	m32_out.push_back(val);
}

/* bytes of memory for the accelerator, above the VGA's part if MEM_BNDRY sets one */
static uint32_t Mach32_AccelMemory(void) {
	const uint16_t b = Mach32Reg(0x42EE);
	const uint32_t vga_part = (b & 0x10u) ? ((uint32_t)(b & 0xFu) << 18u) : 0u;
	return (vga.mem.memsize > vga_part) ? (uint32_t)(vga.mem.memsize - vga_part) : 0u;
}

static bool Mach32_ModeFits(const Mach32Mode &m,unsigned int bytes_x4) {
	return ((uint32_t)m.width * m.height * bytes_x4) / 4u <= Mach32_AccelMemory();
}

/* the CRT registers of a mode into shadow set n, locked for 8514 mode */
static void Mach32_OutShadowSet(unsigned int n,const Mach32Mode &m) {
	Mach32_Out(0x5AEE,(uint16_t)n);
	Mach32_Out(0x46EE,0);
	Mach32_Out(0x02E8,m.h_total);
	Mach32_Out(0x06E8,m.h_disp);
	Mach32_Out(0x0AE8,m.h_sync_strt);
	Mach32_Out(0x0EE8,m.h_sync_wid);
	Mach32_Out(0x12E8,m.v_total);
	Mach32_Out(0x16E8,m.v_disp);
	Mach32_Out(0x1AE8,m.v_sync_strt);
	Mach32_Out(0x1EE8,m.v_sync_wid);
	Mach32_Out(0x22E8,m.disp_cntl);
	Mach32_Out(0x4AEE,m.clock_sel);
	Mach32_Out(0x46EE,0x3F);
	Mach32_Out(0x5AEE,0);
	Mach32_Out(0x46EE,0);
}

/* 64h Load Shadow Set: AL = 0 640x480 into set 1 and 1024x768 into set 2, else bits 0-3 the set (1, 2) and bits 4-7 the
 * mode (00h 800x600, 10h 1280x1024, 20h 640x480, 40h 1024x768; 80h, the alternate mode, is not there). AH = 0 8 bpp,
 * else bit 0 set, bits 1-2 pixel width (4, 8, 16, 24 bpp), 3-4 the 16 bpp format, 6 24 bpp in 4 bytes, 7 BGR. BX = pitch:
 * 0 1024, 1 the width rounded up to 128 pixels, 2 1536, 3 not changed. */
/* The pixel format of each shadow set (1, 2) for the Query (bytes 11h, 13h), and bits 4-5 of bytes 10h, 12h, as ATI's BIOS
 * reports them (it keeps them in extended registers 82h, 83h): AH bit 0 clear 8 bpp (03h) and bits 4-5 clear, else the
 * format of AH with only the bits of its pixel width (4 bpp 00h; 8 bpp 03h; 16 bpp 05h and the 16 bpp format; 24 bpp
 * 07h, 4 bytes and BGR) and bits 4-5 set. */
static uint8_t mach32_shadow_fmt[3],mach32_shadow_flags[3];

static void Mach32_SetShadowFormat(unsigned int set,uint8_t ah) {
	uint8_t f = 0x03u,fl = 0x00u;
	if (ah & 1u) {
		static const uint8_t base[4] = { 0x00, 0x03, 0x05, 0x07 },keep[4] = { 0x00, 0x00, 0x18, 0xC0 };
		const unsigned int w = (ah >> 1u) & 3u;
		f = (uint8_t)(base[w] | (ah & keep[w]));
		fl = 0x30u;
	}
	mach32_shadow_fmt[set] = f;
	mach32_shadow_flags[set] = fl;
}

static bool Mach32_LoadShadowSet(uint8_t al,uint8_t ah,uint16_t bx) {
	if (al == 0) ah = 0; /* ATI's BIOS: AL = 0 always 8 bpp (Mach32_ISA.BIN 5432h) */
	unsigned int width = 1u; /* 8 bpp */
	uint16_t cfg = 0;
	if (ah != 0) {
		width = (ah >> 1u) & 3u;
		cfg = (uint16_t)((((ah >> 3u) & 3u) << 6u) | (((ah >> 6u) & 1u) << 9u) | (((ah >> 7u) & 1u) << 10u));
	}
	static const unsigned int depths[4] = { 4, 8, 16, 24 };
	const unsigned int depth = depths[width];
	const unsigned int bytes_x4 = (depth == 24u) ? ((ah & 0x40u) ? 16u : 12u) : depth / 2u;

	const Mach32Mode *m1 = &Mach32_Mode(0),*m2 = &Mach32_Mode(2);
	unsigned int set = 0;
	if (al != 0) {
		set = al & 0xFu;
		if (set < 1u || set > 2u) return false;
		const Mach32Mode *m;
		switch (al & 0xF0u) {
			case 0x00: m = &Mach32_Mode(1); break;
			case 0x10: m = &Mach32_Mode(3); break;
			case 0x20: m = &Mach32_Mode(0); break;
			case 0x40: m = &Mach32_Mode(2); break;
			default: return false;
		}
		if (depth > ((Mach32_DACType() == 5u) ? m->max_depth_68860 : m->max_depth) || !Mach32_ModeFits(*m,bytes_x4)) return false;
		if (set == 1u) m1 = m;
		else m2 = m;
	}

	if (set != 2u) { Mach32_OutShadowSet(1,*m1); Mach32_SetShadowFormat(1,ah); }
	if (set != 1u) { Mach32_OutShadowSet(2,*m2); Mach32_SetShadowFormat(2,ah); }

	const Mach32Mode &pm = (set == 1u) ? *m1 : *m2;
	unsigned int pitch = 0;
	switch (bx) {
		case 0: pitch = 1024; break;
		case 1: pitch = (pm.width + 127u) & ~127u; break;
		case 2: pitch = 1536; break;
		default: break;
	}
	if (pitch != 0) {
		Mach32_Out(0x26EE,(uint16_t)(pitch / 8u));
		Mach32_Out(0x76EE,(uint16_t)(pitch / 8u));
	}
	/* pixel width and format, the monitor alias stays. 8 bits per color for 16 and 24 bpp (appendix F). */
	cfg |= (uint16_t)((mach8.ext_ge_config & 0x000Fu) | (width << 4u) | (depth >= 16u ? 0x4000u : 0u));
	Mach32_Out(0x7AEE,cfg);
	return true;
}

/* 68h Set Mode: AL = 0 VGA, 1 shadow set 1, 2 shadow set 2. The display and drawing start at the memory boundary. */
static bool Mach32_SetMode(uint8_t al) {
	if (al > 2u) return false;
	const uint16_t bndry = Mach32Reg(0x42EE) & 0xFu; /* 256KB = 10000h units of 4 bytes */
	Mach32_Out(0x22E8,0x60);
	Mach32_Out(0x4AE8,(uint16_t)(al == 0 ? 2u : (al == 1 ? 3u : 7u)));
	Mach32_Out(0x2EEE,bndry);
	Mach32_Out(0x72EE,bndry);
	Mach32_Out(0x2AEE,0);
	Mach32_Out(0x6EEE,0);
	Mach32_Out(0x22E8,0x20);
	return true;
}

/* The guide's appendix B has 19h bytes of header and 20h for each mode; ATI's BIOS (ISA and PCI) gives 28h and 22h, the
 * rest zero. Programs take the offset and size from bytes 4-6. */
static const unsigned int mach32_query_header = 0x28,mach32_query_modesize = 0x22;

static unsigned int Mach32_QueryModes(void) {
	unsigned int n = 0;
	for (unsigned int i=0;i < 4u;i++) if (Mach32_ModeFits(Mach32_Mode(i),2u)) n++; /* the modes that fit in 4 bpp */
	return n;
}

/* ASIC revision of the Query services, from CHIP_ID as ATI's ROM computes it (ISA and PCI ROMs alike): CHIP_ID (02F7h if
 * 0) shifted right by 2, then ((AL & F8h) - B0h) & F0h, ORed with AH >> 2. The 68800-3 gives 0, the 68800-6 (22F7h) 2,
 * the 68800AX (0017h) 50h. 31MACH.DRV takes 2 and up as a 68800-6 (1280x1024 in 16 colors without interlace). */
static uint8_t Mach32_ASICRevision(void) {
	unsigned int id = Mach32_ChipID();
	if (id == 0u) id = 0x02F7u;
	id >>= 2u;
	return (uint8_t)(((((id & 0xF8u) - 0xB0u) & 0xF0u) | ((id >> 8u) >> 2u)) & 0xFFu);
}

static uint16_t Mach32_ApertureMB(void) {
	if (mach32_pci) return (uint16_t)(PCI_Mach32ApertureBase() >> 20u);
	return (uint16_t)((Mach32Reg(0x5EEE) >> 8u) & 0x7Fu);
}

/* 6Ch Query: AL = 0 size in AX, 1 the structure at ES:BX, 2 a summary in registers */
static bool Mach32_Query(void) {
	const unsigned int size = mach32_query_header + Mach32_QueryModes() * mach32_query_modesize;
	switch (reg_al) {
		case 0:
			reg_ax = (uint16_t)size;
			return true;
		case 1: {
			std::vector<uint8_t> q(size,0);
			const uint16_t b = Mach32Reg(0x42EE);
			q[0x00] = (uint8_t)size; q[0x01] = (uint8_t)(size >> 8u);
			q[0x03] = (uint8_t)Mach32_QueryModes();
			q[0x04] = mach32_query_header;
			q[0x06] = mach32_query_modesize;
			q[0x07] = Mach32_ASICRevision();
			q[0x08] = (mach8.fifo_opt >> 1u) & 1u; /* host data in 8 bits (MISC_OPTIONS bit 1) */
			q[0x09] = 1; /* VGA enabled */
			q[0x0A] = (b & 0x10u) ? (uint8_t)(b & 0xFu) : 0u; /* VGA boundary */
			q[0x0B] = (uint8_t)(((mach8.fifo_opt >> 2u) & 3u) + 1u); /* memory size, from MEM_SIZE_ALIAS */
			q[0x0C] = (uint8_t)Mach32_DACType();
			q[0x0D] = 1; /* 256Kx4 VRAM */
			q[0x0E] = mach32_pci ? 7u : 0u; /* PCI or 16-bit ISA */
			q[0x0F] = (mach8.ext_ge_config & 0x08u) ? (mach8.ext_ge_config & 7u) : 2u; /* monitor */
			/* shadow set 1 and 2 status, as ATI's BIOS: bits 0-3 the resolution from the set's H_DISP (1 640, 2 800,
			 * 3 1024, 4 1280, else 5), bits 4-5 and the next byte the pixel format of the last Load Shadow Set */
			for (unsigned int s=1;s <= 2u;s++) {
				const unsigned int hd = mach8.set[s].h_disp & 0xFFu;
				const uint8_t r = (hd == 0x4Fu) ? 1u : (hd == 0x63u) ? 2u : (hd == 0x7Fu) ? 3u : (hd == 0x9Fu) ? 4u : 5u;
				q[0x10 + (s - 1u) * 2u] = (uint8_t)(r | mach32_shadow_flags[s]);
				q[0x11 + (s - 1u) * 2u] = mach32_shadow_fmt[s];
			}
			q[0x14] = (uint8_t)Mach32_ApertureMB(); q[0x15] = (uint8_t)(Mach32_ApertureMB() >> 8u);
			q[0x16] = mach8.aperture_cfg;
			/* DAC support: bits 0-3 the 16 bpp formats (664, 655, 565, 555), 5 32 bpp, 6 BGR, 7 RGB. ATI's BIOS takes it
			 * from a table by DAC type: EFh for the ATI68875, 00h for the ATI68860 (also the PCI BIOS). */
			q[0x18] = (Mach32_DACType() == 5u) ? 0x00u : 0xEFu;
			unsigned int o = mach32_query_header;
			for (unsigned int mi=0;mi < 4u;mi++) {
				const Mach32Mode &m = Mach32_Mode(mi);
				if (!Mach32_ModeFits(m,2u)) continue;
				q[o+0x00] = (uint8_t)m.width; q[o+0x01] = (uint8_t)(m.width >> 8u);
				q[o+0x02] = (uint8_t)m.height; q[o+0x03] = (uint8_t)(m.height >> 8u);
				unsigned int d = (Mach32_DACType() == 5u) ? m.max_depth_68860 : m.max_depth;
				if (d > mach32_max_emulated_depth) d = mach32_max_emulated_depth;
				while (d > 4u && !Mach32_ModeFits(m,d == 24u ? 12u : d / 2u)) d = (d == 24u) ? 16u : (d / 2u);
				/* maximum pixel depth coded as in the EEPROM's CRT parameters (0 = 8 bpp, 1 = 16, 2 = 24), as ATI's ROM
				 * writes it. ATI's FlexDesk Control Panel reads it so (any other value as 8 bpp). */
				q[o+0x04] = (d >= 24u) ? 2u : ((d >= 16u) ? 1u : 0u);
				if (((m.clock_sel >> 6u) & 3u) == 1u) q[o+0x05] = 0x80u; /* PCLK divided by 2 (CLOCK_SEL bits 6-7) */
				q[o+0x0A] = (uint8_t)m.clock_sel; q[o+0x0B] = (uint8_t)(m.clock_sel >> 8u);
				q[o+0x0C] = m.h_total;
				q[o+0x0D] = m.h_disp;
				q[o+0x0E] = m.h_sync_strt;
				q[o+0x0F] = m.disp_cntl;
				q[o+0x10] = m.h_sync_wid;
				q[o+0x11] = m.v_sync_wid;
				q[o+0x12] = (uint8_t)m.v_total; q[o+0x13] = (uint8_t)(m.v_total >> 8u);
				q[o+0x14] = (uint8_t)m.v_disp; q[o+0x15] = (uint8_t)(m.v_disp >> 8u);
				q[o+0x16] = (uint8_t)m.v_sync_strt; q[o+0x17] = (uint8_t)(m.v_sync_strt >> 8u);
				o += mach32_query_modesize;
			}
			const PhysPt dst = SegPhys(es) + reg_bx;
			for (unsigned int i=0;i < size;i++) mem_writeb(dst + i,q[i]);
			} return true;
		case 2:
			reg_al = Mach32_ASICRevision();
			reg_ah = mach8.aperture_cfg;
			reg_bx = Mach32_ApertureMB();
			reg_cl = 0; /* no mouse port */
			reg_ch = (uint8_t)Mach32_DACType();
			return true;
		default:
			return false;
	}
}

void ATI_EEPROM_SetWord(unsigned int addr,uint16_t v);

/* 70h accelerator services: AH = 0 reset (both shadow sets loaded, VGA), 1 default DAC colors, 2 EEPROM (AL = 0 read the
 * word BX into AX, 1 write DX to it), 3 memory aperture (AL = 0 off, else the size the setup chose: as the ATI BIOS) */
static bool Mach32_Services(void) {
	switch (reg_ah) {
		case 0:
			return Mach32_LoadShadowSet(0,0,0) && Mach32_SetMode(0);
		case 1:
			return true;
		case 2:
			if (reg_al == 0) { reg_ax = ATI_EEPROM_GetWord(reg_bx); return true; }
			if (reg_al == 1) { ATI_EEPROM_SetWord(reg_bx,reg_dx); return true; }
			return false;
		case 3:
			Mach32_Out(0x5EEE,(uint16_t)((Mach32Reg(0x5EEE) & 0xFFF0u) | (reg_al != 0 ? mach8.aperture_cfg : 0u)));
			return true;
		default:
			return false;
	}
}

/* Where the ROM code (Mach32_WriteROM) finds the result of a service: a word with the number of port writes, a word that is
 * not 0 for an error (carry), then the port and value of each write. In the ROM image, which the ROM code reads through CS:
 * only a few bytes of the caller's stack are used, as in ATI's BIOS (Windows 95's ATI.VXD calls Set Mode in V86 mode with
 * less than 40h bytes of stack). */
static PhysPt mach32_rom_result = 0;
static const size_t mach32_rom_result_max = 127; /* port writes */
static PhysPt mach32_rom_checksum = 0; /* the checksum byte of the ROM image, the last one */

/* sum of the bytes of the result */
static uint8_t Mach32_ROMResultSum(void) {
	uint8_t s = 0;
	for (size_t i=0;i < 4u + mach32_rom_result_max * 4u;i++) s += phys_readb(mach32_rom_result + (PhysPt)i);
	return s;
}

static Bitu Mach32_ROMCall(unsigned int entry) {
	bool ok = false;
	const uint16_t ax = reg_ax,bx = reg_bx;
	m32_out.clear();
	switch (entry) {
		case 0x64: ok = Mach32_LoadShadowSet((uint8_t)ax,(uint8_t)(ax >> 8u),bx); break;
		case 0x68: ok = Mach32_SetMode((uint8_t)ax); break;
		case 0x6C: ok = Mach32_Query(); break;
		case 0x70: ok = Mach32_Services(); break;
	}
	if (!ok) m32_out.clear();
	const size_t n = std::min(m32_out.size() / 2u,mach32_rom_result_max);
	const PhysPt base = mach32_rom_result;
	const uint8_t before = Mach32_ROMResultSum();
	phys_writew(base,(uint16_t)n);
	phys_writew(base + 2u,ok ? 0u : 1u);
	for (size_t i=0;i < n * 2u;i++) phys_writew(base + 4u + (PhysPt)(i * 2u),m32_out[i]);
	/* the ROM checksum stays right (ATI's TEST.EXE checks it, "BIOS checksum error") */
	phys_writeb(mach32_rom_checksum,(uint8_t)(phys_readb(mach32_rom_checksum) + before - Mach32_ROMResultSum()));
	return CBRET_NONE;
}

static Bitu Mach32_CB64(void) { return Mach32_ROMCall(0x64); }
static Bitu Mach32_CB68(void) { return Mach32_ROMCall(0x68); }
static Bitu Mach32_CB6C(void) { return Mach32_ROMCall(0x6C); }
static Bitu Mach32_CB70(void) { return Mach32_ROMCall(0x70); }

/* The ROM code of the four services at rom_base+used, and the jumps to it at 64h, 68h, 6Ch, 70h. Returns the bytes used. */
Bitu Mach32_WriteROM(PhysPt rom_base,Bitu used) {
	static Bitu cb[4] = { 0, 0, 0, 0 };
	static CallBack_Handler const handlers[4] = { Mach32_CB64, Mach32_CB68, Mach32_CB6C, Mach32_CB70 };
	static const char *const names[4] = { "Mach32 Load Shadow Set", "Mach32 Set Mode", "Mach32 Query", "Mach32 Services" };
	/* each service: the callback, then the port writes it left in the result (mach32_rom_result, offset r in the ROM)
	 * done by the CPU so that a V86 monitor sees them, carry from its error word. AX, CX, DX and SI are kept. */
	const Bitu start = used;
	const Bitu r = used;
	mach32_rom_result = rom_base + (PhysPt)r;
	mach32_rom_checksum = rom_base + (PhysPt)VGA_BIOS_Size - 1u;
	for (size_t j=0;j < 4u + mach32_rom_result_max * 4u;j++) phys_writeb(rom_base + (PhysPt)used++,0);
	for (unsigned int i=0;i < 4;i++) {
		if (cb[i] == 0) {
			cb[i] = CALLBACK_Allocate();
			CALLBACK_Setup(cb[i],handlers[i],CB_RETF,names[i]);
		}
		const Bitu entry = 0x64u + i * 4u;
		phys_writeb(rom_base + (PhysPt)entry,0xE9);
		phys_writew(rom_base + (PhysPt)entry + 1u,(uint16_t)(used - (entry + 3u)));
		used += CALLBACK_WriteInstr(rom_base + (PhysPt)used,cb[i]);
		const uint8_t tail[] = {
			0x52,                                   /* push dx */
			0x50,                                   /* push ax */
			0x51,                                   /* push cx */
			0x56,                                   /* push si */
			0xBE,(uint8_t)r,(uint8_t)(r >> 8u),     /* mov si,r */
			0x2E,0x8B,0x0C,                         /* mov cx,cs:[si] */
			0xE3,0x0E,                              /* jcxz done */
			0x2E,0x8B,0x54,0x04,                    /* next: mov dx,cs:[si+4] */
			0x2E,0x8B,0x44,0x06,                    /* mov ax,cs:[si+6] */
			0xEF,                                   /* out dx,ax */
			0x83,0xC6,0x04,                         /* add si,4 */
			0xE2,0xF2,                              /* loop next */
			0x2E,0x80,0x3E,(uint8_t)(r + 2u),(uint8_t)((r + 2u) >> 8u),0x00, /* done: cmp byte cs:[r+2],0 */
			0x5E,                                   /* pop si */
			0x59,                                   /* pop cx */
			0x58,                                   /* pop ax */
			0x5A,                                   /* pop dx */
			0x74,0x02,                              /* jz ok */
			0xF9,                                   /* stc */
			0xCB,                                   /* retf */
			0xF8,                                   /* ok: clc */
			0xCB                                    /* retf */
		};
		for (size_t j=0;j < sizeof(tail);j++) phys_writeb(rom_base + (PhysPt)used++,tail[j]);
	}
	return used - start;
}

/* Registers as the ATI BIOS leaves them after POST: ROM at C000h (SCRATCH_PAD_0), the memory size, no memory boundary,
 * both shadow sets loaded, the VGA displayed, and the linear aperture placed but not enabled (the driver enables it with
 * service 70h). From the EEPROM as ATI's BIOS: the monitor alias (word 5 bits 0-3 to EXT_GE_CONFIG) and the aperture
 * (word 6: location in MB, size for service 70h). A location below the top of the memory (or 0) is not used, the
 * aperture goes on the first 4MB boundary above it then; ISA reaches up to 127MB. */
void Mach32_POST(void) {
	if (!mach32) return;
	extern void ATI_Mach32_POST(void);
	ATI_Mach32_POST();
	IO_WriteW(0x42E8,0x900F); /* engine reset */
	IO_WriteW(0x42E8,0x400F);
	IO_WriteW(0x52EE,0x0000);
	IO_WriteW(0x56EE,0x0000);
	/* MISC_OPTIONS: wait states, the delay latch (bit 7, as ATI's BIOS), the memory size, and the EEPROM's host data
	 * transfer width (word 5 bits 14-15) as ATI's BIOS (Mach32_ISA.BIN) sets it: 0 (auto) and 1 (16 bit) 16-bit 8514 I/O
	 * (bit 5), 2 (8 bit) also HOST_8_ENA (bit 1), 3 ("8 bit host data/16 bit other") neither. */
	const unsigned int host_width = (ATI_EEPROM_GetWord(5) >> 14u) & 3u;
	IO_WriteW(0x36EE,(uint16_t)(0x0081u | (host_width != 3u ? 0x0020u : 0u) | (host_width == 2u ? 0x0002u : 0u) |
		(Mach32_MemSizeCode() << 2u) |
		((mach32_chip6 && vga.mem.memsize >= (2u << 20u)) ? 0x0800u : 0u))); /* 68800-6: 64-bit draw (needs 2MB); no block
										     * write, it needs memory type 5 or 6 */
	if (mach32_chip6) IO_WriteW(0x32EE,(uint16_t)(mach8.local_cntl | 0x0020u)); /* memory mapped registers on */
	IO_WriteW(0x42EE,0x0000);
	IO_WriteW(0x7AEE,(uint16_t)(0x0010u | (ATI_EEPROM_GetWord(5) & 0x000Fu))); /* 8 bpp, monitor alias */
	const uint16_t ap = ATI_EEPROM_GetWord(6);
	const Bitu ram_mb = ((MEM_TotalPages() * 4096u) + (1u << 20u) - 1u) >> 20u;
	Bitu mb = (ap >> 4u) & 0x7Fu;
	if (mb == 0u || mb < ram_mb) {
		mb = ((MEM_TotalPages() * 4096u) + (4u << 20u) - 1u) >> 22u << 2u;
		if (mb < 4u) mb = 4u;
		if (mb > 124u) mb = 124u;
	}
	mach8.aperture_cfg = ((ap & 0xFu) < 3u) ? (uint8_t)(ap & 0xFu) : 0u; /* 0: none, the driver uses its own then */
	if (mach32_pci) { /* PCI: the aperture is at the BAR and 4MB */
		mach8.aperture_cfg = 2;
		mb = 0;
	}
	IO_WriteW(0x5EEE,(uint16_t)(mb << 8u));
	m32_out.clear();
	Mach32_LoadShadowSet(0,0,0);
	Mach32_SetMode(0);
	for (size_t i=0;i + 1u < m32_out.size();i += 2u) IO_WriteW(m32_out[i],m32_out[i+1u]);
	m32_out.clear();
}

static const uint16_t mach8_ports_w[] = {
	0x02E8,0x06E8,0x0AE8,0x0EE8,0x12E8,0x16E8,0x1AE8,0x1EE8,0x22E8,0x42E8,0x46E8,0x4AE8,
	0x4AEE,0x26EE,0x2AEE,0x2EEE,0x6EEE,0x72EE,0x76EE,0x46EE,0x5AEE,0x6AEE,0x36EE,0x7AEE,
	0x52EE,0x56EE,0x32EE
};
static const uint16_t mach8_ports_r[] = {
	0x02E8,0x42E8,0x4AEE,0x6AEE,0x12EE,0x16EE,0x9AEE,0x36EE,0x52EE,0x56EE,0x62EE,0x72EE,
	0x76EE,0x7AEE,0x7EEE,0x96EE,0xA2EE,0x82EE,0x86EE,0x32EE,0x3AEE,0x1AEE,0xB2EE,0xB6EE,0xBAEE,
	0xC2EE,0xC6EE,0xCAEE,0xD2EE,0xD6EE
};
/* ATI extended engine registers: a 16-bit write starts the operation, byte writes are not used */
static const uint16_t mach8_ports_ext[] = {
	0x82EE,0x86EE,0x8AEE,0x8EEE,0x92EE,0x96EE,0x9AEE,0xA2EE,0xA6EE,0xAAEE,0xAEEE,0xB2EE,0xB6EE,0xBAEE,0xBEEE,
	0xC2EE,0xC6EE,0xCAEE,0xCEEE,0xD2EE,0xD6EE,0xDAEE,0xDEEE,0xE2EE,0xE6EE,0xEAEE,0xEEEE,0xFEEE
};

/* Mach32 registers that the Mach8 does not have */
static const uint16_t mach32_ports_w[] = {
	0x02EE,0x06EE,0x0AEE,0x0EEE,0x12EE,0x16EE,0x1AEE,0x1EEE,0x22EE,0x3AEE,0x3EEE,0x42EE,0x5EEE,0x62EE,0x66EE,0x7EEE
};
static const uint16_t mach32_ports_r[] = {
	0x42EE,0x5EEE,0x8EEE,0x92EE,0xCEEE,0xDAEE,0xDEEE,0xFAEE
};

void Mach8_Setup(void) {
	mach8_present = (svgaCard == SVGA_ATI && (atiCard == ATI_Mach8 || atiCard == ATI_Mach32)) || ati_8514ultra;
	mach32 = svgaCard == SVGA_ATI && atiCard == ATI_Mach32;
	if (!mach32) mach32_chip6 = false;
	if (!mach8_present) return;

	/* ATI Mach32 PCI with "enable pci bus" and "pci vga": the 68800AX, a 68800-6 on the PCI bus */
	mach32_pci = mach32 && PCI_AddSVGAMach32_Device();
	if (mach32_pci) {
		mach32_chip6 = true;
		LOG(LOG_VGA,LOG_NORMAL)("ATI Mach32 on the PCI bus (68800AX, PCI device 1002:4158)");
	}

	memset(&mach8,0,sizeof(mach8));
	if (mach32) {
		mach8_mem.clear();
		mach8_512k = false; /* settings of the Mach8 */
		mach8_bus8 = false;
	}
	else mach8_mem.assign(mach8_memsize,0);
	mach8.max_waitstates = 0x00FC; /* hardware reset value */
	/* Mach32 MISC_OPTIONS at power on: wait states on (the guide, 9-12) and MEM_SIZE_ALIAS the installed memory. The
	 * 1992 Graphics Pro BIOS and the 32KB ISA BIOS (MACH32ISA.VBI) never write it and report this size in the Query;
	 * with 0 they took the card for 512KB and offered 640x480 in 16 bpp at most, the others in 8 bpp. ATI's later BIOSes
	 * and DOSBox-X's probe and write it themselves. */
	if (mach32) mach8.fifo_opt = (uint16_t)(0x0001u | (Mach32_MemSizeCode() << 2u));
	Mach8_ResetPitch();

	for (size_t i=0;i < sizeof(mach8_ports_w)/sizeof(mach8_ports_w[0]);i++) {
		IO_RegisterWriteHandler(mach8_ports_w[i],&Mach8_Write,IO_MB | IO_MW);
		IO_RegisterWriteHandler(mach8_ports_w[i]+1u,&Mach8_WriteHi,IO_MB);
	}
	for (size_t i=0;i < sizeof(mach8_ports_r)/sizeof(mach8_ports_r[0]);i++) {
		IO_RegisterReadHandler(mach8_ports_r[i],&Mach8_Read,IO_MB | IO_MW);
		IO_RegisterReadHandler(mach8_ports_r[i]+1u,&Mach8_ReadHi,IO_MB);
	}
	if (!mach32) {
		IO_RegisterReadHandler(0x42EE,&Mach8_Read,IO_MB | IO_MW);
		IO_RegisterReadHandler(0x42EF,&Mach8_ReadHi,IO_MB);
	}
	if (mach32) {
		for (size_t i=0;i < sizeof(mach32_ports_r)/sizeof(mach32_ports_r[0]);i++) {
			IO_RegisterReadHandler(mach32_ports_r[i],&Mach8_Read,IO_MB | IO_MW);
			IO_RegisterReadHandler(mach32_ports_r[i]+1u,&Mach8_ReadHi,IO_MB);
		}
	}
	if (mach32_pci) { /* PCI_CNTL reads back */
		IO_RegisterReadHandler(0x22EE,&Mach8_Read,IO_MB | IO_MW);
		IO_RegisterReadHandler(0x22EF,&Mach8_ReadHi,IO_MB);
	}
	if (ati_8514ultra) {
		/* its own DAC (see Mach8_UltraSwapDAC) and EEPROM */
		memset(&mach8_ultra_dac,0,sizeof(mach8_ultra_dac));
		mach8_ultra_dac.pel_mask = 0xFF;
		mach8_ultra_dac_shown = false;
		for (Bitu p=0x2EA;p <= 0x2ED;p++) {
			IO_RegisterWriteHandler(p,&Mach8_UltraDACWrite,IO_MB);
			IO_RegisterReadHandler(p,&Mach8_UltraDACRead,IO_MB);
		}
		for (Bitu p=0x3C6;p <= 0x3C9;p++) {
			IO_RegisterWriteHandler(p,&Mach8_UltraVGADACWrite,IO_MB);
			IO_RegisterReadHandler(p,&Mach8_UltraVGADACRead,IO_MB);
		}
		extern void ATI_8514Ultra_EEPROMInit(void);
		ATI_8514Ultra_EEPROMInit();
	}
	else {
		for (Bitu p=0x2EA;p <= 0x2ED;p++) {
			IO_RegisterWriteHandler(p,&Mach8_DACWrite,IO_MB);
			IO_RegisterReadHandler(p,&Mach8_DACRead,IO_MB);
		}

		for (Bitu p=0x3C6;p <= 0x3C9;p++)
			IO_RegisterWriteHandler(p,&Mach8_VGADACWrite,IO_MB);
	}

	XGA_Register8514EnginePorts();

	mach8.bounds_left = mach8.bounds_top = 2047;
	mach8.bounds_right = mach8.bounds_bottom = -2048;
	XGA_GetMach8EngineRegs(m8r);
	Mach8_EngineReset();
	for (size_t i=0;i < sizeof(mach8_ports_ext)/sizeof(mach8_ports_ext[0]);i++)
		IO_RegisterWriteHandler(mach8_ports_ext[i],&Mach8_ExtWrite,IO_MB | IO_MW);

	for (Bitu p=0x8AE8;p <= 0xBEE8;p += 0x400) {
		if (p == 0xA2E8 || p == 0xA6E8) IO_RegisterWriteHandler(p,&Mach8_ColorWrite,IO_MB | IO_MW | IO_MD);
		else IO_RegisterWriteHandler(p,&Mach8_RegWrite,IO_MB | IO_MW | IO_MD);
	}
	IO_RegisterWriteHandler(0xA6E9,&Mach8_ColorWrite,IO_MB);

	/* 8514/A registers the two engines share: CMD/GP_STAT, MAJ_AXIS_PCNT and PIX_TRANS */
	IO_RegisterWriteHandler(0x82E8,&Mach8_CurWrite,IO_MB | IO_MW);
	IO_RegisterWriteHandler(0x86E8,&Mach8_CurWrite,IO_MB | IO_MW);
	IO_RegisterWriteHandler(0x96E8,&Mach8_MajCountWrite,IO_MB | IO_MW);
	IO_RegisterWriteHandler(0x9AE8,&Mach8_CmdWrite,IO_MB | IO_MW);
	IO_RegisterWriteHandler(0xBAE8,&Mach8_FrgdMixWrite,IO_MB | IO_MW);
	IO_RegisterWriteHandler(0x9EE8,&Mach8_ShortStrokeWrite,IO_MB | IO_MW);
	IO_RegisterReadHandler(0x9AE8,&Mach8_GPStatRead,IO_MB | IO_MW);
	IO_RegisterReadHandler(0x9AE9,&Mach8_GPStatRead,IO_MB);
	IO_RegisterWriteHandler(0xE6E8,&Mach8_PixTransFgWrite,IO_MW);
	for (Bitu p=0xE2E8;p <= 0xE2EB;p++) {
		IO_RegisterWriteHandler(p,&Mach8_PixTransWrite,IO_MB | IO_MW | IO_MD);
		IO_RegisterReadHandler(p,&Mach8_PixTransRead,IO_MB | IO_MW | IO_MD);
	}

	if (mach32) {
		for (size_t i=0;i < sizeof(mach32_ports_w)/sizeof(mach32_ports_w[0]);i++) {
			IO_RegisterWriteHandler(mach32_ports_w[i],&Mach32_Write,IO_MB | IO_MW);
			IO_RegisterWriteHandler(mach32_ports_w[i]+1u,&Mach32_WriteHi,IO_MB);
		}
		if (mach32_chip6) { /* DEST_COLOR_CMP_MASK */
			IO_RegisterWriteHandler(0xF2EE,&Mach32_Write,IO_MB | IO_MW);
			IO_RegisterWriteHandler(0xF2EF,&Mach32_WriteHi,IO_MB);
			IO_RegisterReadHandler(0xF2EE,&Mach8_Read,IO_MB | IO_MW);
			IO_RegisterReadHandler(0xF2EF,&Mach8_ReadHi,IO_MB);
		}
	}
}

// save state support
/* the pixels not read yet */
void Mach8_SaveReadback(std::ostream &stream,const std::vector<uint8_t> &v,size_t pos) {
	const uint32_t n = (pos < v.size()) ? (uint32_t)(v.size() - pos) : 0u;
	WRITE_POD( &n, n );
	if (n != 0) stream.write(reinterpret_cast<const char*>(v.data() + pos),(std::streamsize)n);
}

void Mach8_LoadReadback(std::istream &stream,std::vector<uint8_t> &v,size_t &pos) {
	uint32_t n = 0;
	v.clear();
	pos = 0;
	READ_POD( &n, n );
	if (!stream || n > 0x1000000u) return; /* 4096x4096, more than one operation can read */
	v.resize(n);
	if (n != 0) stream.read(reinterpret_cast<char*>(v.data()),(std::streamsize)n);
	if (!stream) v.clear();
}

/* the same for the 8514/A read commands of vga_xga.cpp, which keep 16-bit pixels for the Mach32's 16 bpp */
void Mach8_SaveReadback(std::ostream &stream,const std::vector<uint16_t> &v,size_t pos) {
	const uint32_t n = (pos < v.size()) ? (uint32_t)(v.size() - pos) : 0u;
	WRITE_POD( &n, n );
	for (size_t i=pos;i < v.size();i++) WRITE_POD( &v[i], v[i] );
}

void Mach8_LoadReadback(std::istream &stream,std::vector<uint16_t> &v,size_t &pos) {
	uint32_t n = 0;
	v.clear();
	pos = 0;
	READ_POD( &n, n );
	if (!stream || n > 0x1000000u) return;
	v.resize(n);
	for (uint32_t i=0;i < n;i++) READ_POD( &v[i], v[i] );
	if (!stream) v.clear();
}

void POD_Save_VGA_Mach8( std::ostream& stream )
{
	if (!mach8_present) return; /* only a Mach8 save state carries this */
	WRITE_POD( &mach8, mach8 );
	/* the Mach32's memory is the VGA memory, which the VGA saves */
	if (!mach8_mem.empty()) stream.write(reinterpret_cast<const char*>(mach8_mem.data()),(std::streamsize)mach8_mem.size());
	WRITE_POD( &m8op, m8op );
	Mach8_SaveReadback(stream,m8_readback,m8_readback_pos);
	XGA_SaveMach8State(stream);
	if (ati_8514ultra) {
		WRITE_POD( &mach8_ultra_dac, mach8_ultra_dac );
		WRITE_POD( &mach8_ultra_dac_shown, mach8_ultra_dac_shown );
	}
}

void POD_Load_VGA_Mach8( std::istream& stream )
{
	if (!mach8_present) return;
	READ_POD( &mach8, mach8 );
	if (!mach8_mem.empty()) stream.read(reinterpret_cast<char*>(mach8_mem.data()),(std::streamsize)mach8_mem.size());
	READ_POD( &m8op, m8op );
	if (!stream) memset(&m8op,0,sizeof(m8op));
	Mach8_LoadReadback(stream,m8_readback,m8_readback_pos);
	XGA_LoadMach8State(stream);
	if (ati_8514ultra) {
		READ_POD( &mach8_ultra_dac, mach8_ultra_dac );
		READ_POD( &mach8_ultra_dac_shown, mach8_ultra_dac_shown );
	}
	Mach8_UpdateEngine();
	if (mach32) {
		VGA_StartUpdateLFB();
		VGA_SetupHandlers(); /* the memory boundary */
	}
}
