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
 * Not yet: the ATI extended drawing engine (xxEEh: linedraw, DEST_X_START...), shadow CRTC sets, 4bpp modes.
 * See MACH8-TODO.md. */

#include "dosbox.h"
#include "logging.h"
#include "setup.h"
#include "vga.h"
#include "inout.h"
#include "mem.h"

#include <string.h>
#include <vector>

struct Mach8State {
	/* 8514/A CRTC (8514 mode and ATI mode share these) */
	uint16_t	h_total,h_disp,h_sync_strt,h_sync_wid;
	uint16_t	v_total,v_disp,v_sync_strt,v_sync_wid;
	uint16_t	disp_cntl;
	uint16_t	advfunc_cntl;
	uint16_t	subsys_cntl;
	uint16_t	subsys_stat_irq;    /* SUBSYS_STAT bits 0-3 */
	uint16_t	rom_page_sel;
	uint8_t		hortog;

	/* ATI */
	bool		ati_mode;           /* CRT controller in ATI mode (4AEEh written last) */
	uint16_t	clock_sel;          /* 4AEEh */
	uint16_t	crt_pitch;          /* 26EEh, units of 8 pixels */
	uint32_t	crt_offset;         /* 2AEEh/2EEEh, units of 4 bytes */
	uint16_t	ge_pitch;           /* 76EEh, units of 8 pixels */
	uint32_t	ge_offset;          /* 6EEEh/72EEh, units of 4 bytes */
	uint16_t	shadow_ctl,shadow_set,max_waitstates,fifo_opt,ext_ge_config;
};

static Mach8State mach8;
static std::vector<uint8_t> mach8_mem;
static bool mach8_present = false;

static const unsigned int mach8_memsize = 1024u*1024u;

/* the S3 8514 compatible drawing engine (vga_xga.cpp) */
void XGA_Register8514EnginePorts(void);
void XGA_SetMemory(uint8_t *base,uint32_t size);
void VGA_DAC_UpdateColorPalette();

bool Mach8_Present(void) {
	return mach8_present;
}

/* passthrough: the monitor shows the Mach8 */
bool Mach8_DisplayActive(void) {
	if (!mach8_present) return false;
	if (mach8.ati_mode) return (mach8.clock_sel & 1u) != 0;
	return (mach8.advfunc_cntl & 1u) != 0;
}

/* 18810 clock chip, the same as on the 28800 */
static const uint32_t mach8_clocks[16] = {
	42954000, 48771000, 16657000, 36000000, 50350000, 56640000, 28322000, 44900000,
	30240000, 32000000, 37500000, 39000000, 40000000, 56644000, 75000000, 65000000
};

static uint32_t Mach8_PixelClock(void) {
	if (mach8.ati_mode) {
		uint32_t c = mach8_clocks[(mach8.clock_sel >> 2u) & 15u];
		if (mach8.clock_sel & 0x40u) c /= 2u;
		return c;
	}
	/* 8514/A: ADVFUNC_CNTL bit 2: 44.9MHz (1024x768 interlaced), else 25.175MHz (640x480) */
	return (mach8.advfunc_cntl & 4u) ? 44900000u : 25175000u;
}

/* 8514/A vertical values: (scan modulo * base) + adjust + 1, scan modulo from DISP_CNTL */
static unsigned int Mach8_VertValue(uint16_t reg) {
	static const unsigned int modulo[8] = { 2, 4, 6, 8, 4, 8, 12, 16 };
	const unsigned int m = modulo[((mach8.disp_cntl >> 1u) & 3u) | ((mach8.disp_cntl & 8u) ? 4u : 0u)];
	return (m * ((reg >> 3u) & 0x1FFu)) + (reg & 7u) + 1u;
}

/* Bytes per scan line of the display */
static unsigned int Mach8_DisplayPitch(void) {
	if (mach8.ati_mode) return (mach8.crt_pitch ? mach8.crt_pitch : 128u) * 8u;
	return 1024u;
}

/* Display timing for VGA_SetupDrawing, in character clocks (8 pixels) and scan lines */
bool Mach8_GetTiming(Bitu &htotal,Bitu &hdend,Bitu &hbstart,Bitu &hbend,Bitu &hrstart,Bitu &hrend,
	Bitu &vtotal,Bitu &vdend,Bitu &vbstart,Bitu &vbend,Bitu &vrstart,Bitu &vrend,Bitu &clock,Bitu &oscclock) {
	if (!Mach8_DisplayActive()) return false;

	htotal = (mach8.h_total & 0x1FFu) + 1u;
	hdend = (mach8.h_disp & 0xFFu) + 1u;
	hbstart = hdend;
	hbend = htotal;
	hrstart = (mach8.h_sync_strt & 0xFFu) + 1u;
	hrend = hrstart + (mach8.h_sync_wid & 0x1Fu);

	vtotal = Mach8_VertValue(mach8.v_total);
	vdend = Mach8_VertValue(mach8.v_disp);
	vrstart = Mach8_VertValue(mach8.v_sync_strt);
	vrend = vrstart + (mach8.v_sync_wid & 0x1Fu);
	vbstart = vdend;
	vbend = vtotal;

	if (htotal < hdend + 2u) htotal = hdend + 2u;
	if (vtotal < vdend + 2u) vtotal = vdend + 2u;

	oscclock = Mach8_PixelClock();
	clock = oscclock / 8u;
	return true;
}

/* Memory and layout of the displayed image for the scanline renderer */
bool Mach8_GetDisplayMemory(uint8_t* &base,Bitu &mask,Bitu &start,Bitu &pitch) {
	if (!Mach8_DisplayActive()) return false;
	base = mach8_mem.data();
	mask = mach8_memsize - 1u;
	start = mach8.ati_mode ? (mach8.crt_offset * 4u) : 0u;
	pitch = Mach8_DisplayPitch();
	return true;
}

/* engine memory and pitch */
static void Mach8_UpdateEngine(void) {
	const uint32_t off = (mach8.ge_offset * 4u) & (mach8_memsize - 1u);
	XGA_SetMemory(mach8_mem.data() + off,mach8_memsize - off);
	vga.s3.xga_screen_width = (mach8.ge_pitch ? mach8.ge_pitch : 128u) * 8u;
	vga.s3.xga_color_mode = M_LIN8;
}

static void Mach8_DisplayChanged(bool passthrough_changed) {
	if (passthrough_changed) {
		VGA_DetermineMode();
		VGA_DAC_UpdateColorPalette(); /* the 8514 bypasses the VGA attribute controller */
	}
	VGA_StartResize();
}

/* 8514 mode is selected by writing 4AE8h or MEM_CNTL: CRT and engine pitch go back to 1024 */
static void Mach8_ResetPitch(void) {
	mach8.crt_pitch = 128;
	mach8.ge_pitch = 128;
	Mach8_UpdateEngine();
}

/*----------------------------------------------------------------------------------------------------*/

static bool Mach8_InVBlank(void) {
	extern Bitu vga_read_p3da(Bitu port,Bitu iolen);
	return (vga_read_p3da(0x3da,1) & 8u) != 0;
}

static void Mach8_Write(Bitu port,Bitu val,Bitu len) {
	const bool was_active = Mach8_DisplayActive();
	const uint16_t v = (uint16_t)val;
	(void)len;

	switch (port) {
		case 0x02E8: mach8.h_total = v; break;
		case 0x06E8: mach8.h_disp = v; break;
		case 0x0AE8: mach8.h_sync_strt = v; break;
		case 0x0EE8: mach8.h_sync_wid = v; break;
		case 0x12E8: mach8.v_total = v; break;
		case 0x16E8: mach8.v_disp = v; break;
		case 0x1AE8: mach8.v_sync_strt = v; break;
		case 0x1EE8: mach8.v_sync_wid = v; break;
		case 0x22E8: mach8.disp_cntl = v; break;
		case 0x42E8: /* SUBSYS_CNTL: bits 0-3 clear interrupt requests */
			mach8.subsys_cntl = v;
			mach8.subsys_stat_irq &= (uint16_t)~(v & 0xFu);
			return;
		case 0x46E8: mach8.rom_page_sel = v; return;
		case 0x4AE8: /* ADVFUNC_CNTL: switches the CRT controller to 8514 mode */
			mach8.advfunc_cntl = v;
			mach8.ati_mode = false;
			Mach8_ResetPitch();
			break;
		case 0x4AEE: /* CLOCK_SEL: switches the CRT controller to ATI mode */
			mach8.clock_sel = v;
			mach8.ati_mode = true;
			break;
		case 0x26EE: mach8.crt_pitch = v & 0xFFu; break;
		case 0x2AEE: mach8.crt_offset = (mach8.crt_offset & 0xF0000u) | v; break;
		case 0x2EEE: mach8.crt_offset = (mach8.crt_offset & 0x0FFFFu) | ((uint32_t)(v & 0xFu) << 16u); break;
		case 0x6EEE: mach8.ge_offset = (mach8.ge_offset & 0xF0000u) | v; Mach8_UpdateEngine(); return;
		case 0x72EE: mach8.ge_offset = (mach8.ge_offset & 0x0FFFFu) | ((uint32_t)(v & 0xFu) << 16u); Mach8_UpdateEngine(); return;
		case 0x76EE: mach8.ge_pitch = v & 0xFFu; Mach8_UpdateEngine(); return;
		case 0x46EE: mach8.shadow_ctl = v; return;
		case 0x5AEE: mach8.shadow_set = v; return;
		case 0x6AEE: mach8.max_waitstates = v; return;
		case 0x36EE: mach8.fifo_opt = v; return;
		case 0x7AEE: mach8.ext_ge_config = v; return;
		default:
			LOG(LOG_VGAMISC,LOG_NORMAL)("Mach8: write to unhandled port %04x val %04x",(unsigned int)port,(unsigned int)val);
			return;
	}

	Mach8_DisplayChanged(was_active != Mach8_DisplayActive());
}

static Bitu Mach8_Read(Bitu port,Bitu len) {
	Bitu r;

	switch (port) {
		case 0x02E8: /* DISP_STAT: bit 0 SENSE (color monitor attached), bit 1 vertical blank, bit 2 HORTOG */
			mach8.hortog ^= 1u;
			r = 0x01u | (Mach8_InVBlank() ? 0x02u : 0x00u) | (mach8.hortog ? 0x04u : 0x00u);
			break;
		case 0x42E8: { /* SUBSYS_STAT */
			if (Mach8_InVBlank()) mach8.subsys_stat_irq |= 0x01u; /* VBLNKFLG */
			mach8.subsys_stat_irq |= 0x08u; /* GPIDLE: the engine is always idle */
			r = (mach8.subsys_stat_irq & 0x0Fu) | (2u << 4u)/*MONITORID: IBM 8514 color*/ | 0x80u/*8PLANE*/;
			} break;
		case 0x4AEE: r = mach8.clock_sel; break;
		case 0x6AEE: r = mach8.max_waitstates; break;
		case 0x12EE: /* CONFIG_STATUS_1 */
			r = 0x01u/*clock chip*/ | 0x02u/*16-bit bus*/ | (1u << 5u)/*1MB*/ | 0x80u/*ROM enabled*/;
			break;
		case 0x16EE: /* CONFIG_STATUS_2 */
			r = 0x01u/*shares the clock with the VGA*/ | 0x08u/*write per bit*/;
			break;
		case 0x9AEE: r = 0x0000u; break; /* EXT_FIFO_STATUS: empty */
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
	/* combine with the low byte last written: keep it simple, high byte only matters for a few registers */
	Bitu lo;
	switch (port - 1u) {
		case 0x02E8: lo = mach8.h_total; break;
		case 0x12E8: lo = mach8.v_total; break;
		case 0x16E8: lo = mach8.v_disp; break;
		case 0x1AE8: lo = mach8.v_sync_strt; break;
		case 0x42E8: lo = mach8.subsys_cntl & ~0xFu; break;
		case 0x4AEE: lo = mach8.clock_sel; break;
		case 0x2AEE: lo = mach8.crt_offset; break;
		case 0x6EEE: lo = mach8.ge_offset; break;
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

static void Mach8_DACWrite(Bitu port,Bitu val,Bitu iolen) {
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
	switch (port) {
		case 0x2EA: return read_p3c6(0x3C6,1);
		case 0x2EB: return read_p3c7(0x3C7,1);
		case 0x2EC: return read_p3c8(0x3C8,1);
		case 0x2ED: return read_p3c9(0x3C9,1);
	}
	return 0xFF;
}

static const uint16_t mach8_ports_w[] = {
	0x02E8,0x06E8,0x0AE8,0x0EE8,0x12E8,0x16E8,0x1AE8,0x1EE8,0x22E8,0x42E8,0x46E8,0x4AE8,
	0x4AEE,0x26EE,0x2AEE,0x2EEE,0x6EEE,0x72EE,0x76EE,0x46EE,0x5AEE,0x6AEE,0x36EE,0x7AEE
};
static const uint16_t mach8_ports_r[] = {
	0x02E8,0x42E8,0x4AEE,0x6AEE,0x12EE,0x16EE,0x9AEE
};

void Mach8_Setup(void) {
	mach8_present = (svgaCard == SVGA_ATI && atiCard == ATI_Mach8);
	if (!mach8_present) return;

	memset(&mach8,0,sizeof(mach8));
	mach8_mem.assign(mach8_memsize,0);
	mach8.max_waitstates = 0x00FC; /* hardware reset value */
	Mach8_ResetPitch();

	for (size_t i=0;i < sizeof(mach8_ports_w)/sizeof(mach8_ports_w[0]);i++) {
		IO_RegisterWriteHandler(mach8_ports_w[i],&Mach8_Write,IO_MB | IO_MW);
		IO_RegisterWriteHandler(mach8_ports_w[i]+1u,&Mach8_WriteHi,IO_MB);
	}
	for (size_t i=0;i < sizeof(mach8_ports_r)/sizeof(mach8_ports_r[0]);i++) {
		IO_RegisterReadHandler(mach8_ports_r[i],&Mach8_Read,IO_MB | IO_MW);
		IO_RegisterReadHandler(mach8_ports_r[i]+1u,&Mach8_ReadHi,IO_MB);
	}
	for (Bitu p=0x2EA;p <= 0x2ED;p++) {
		IO_RegisterWriteHandler(p,&Mach8_DACWrite,IO_MB);
		IO_RegisterReadHandler(p,&Mach8_DACRead,IO_MB);
	}

	XGA_Register8514EnginePorts();
}

// save state support
void POD_Save_VGA_Mach8( std::ostream& stream )
{
	if (!mach8_present) return; /* only a Mach8 save state carries this */
	WRITE_POD( &mach8, mach8 );
	stream.write(reinterpret_cast<const char*>(mach8_mem.data()),(std::streamsize)mach8_mem.size());
}

void POD_Load_VGA_Mach8( std::istream& stream )
{
	if (!mach8_present) return;
	READ_POD( &mach8, mach8 );
	stream.read(reinterpret_cast<char*>(mach8_mem.data()),(std::streamsize)mach8_mem.size());
	Mach8_UpdateEngine();
}
