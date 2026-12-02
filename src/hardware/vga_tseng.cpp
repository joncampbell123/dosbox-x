/*
 *  Copyright (C) 2002-2021  The DOSBox Team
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



#include "dosbox.h"
#include "logging.h"
#include "setup.h"
#include "vga.h"
#include "inout.h"
#include "mem.h"
#include "regs.h"
#include "../ints/int10.h"
#include <cstdlib>

/* do not issue CPU-side I/O here -- this code emulates functions that the GDC itself carries out, not on the CPU */
#include "cpu_io_is_forbidden.h"

extern bool vga_enable_3C6_ramdac;
extern bool vga_sierra_lock_565;

extern unsigned int vbe_window_granularity;
extern bool tseng_extension_key;

/* The Tseng KEY: the extended registers can be written only after 03h was written to 3BFh and then A0h to
 * 3D8h (3B8h if the CRTC is at 3B4h). 29h written there locks them again. The Tseng BIOSes unlock them
 * for a mode set and lock them at the end (ET4000 V8.01X: 1038h/1050h, ET3000 V8.00X: 6D9h). Protected:
 * ET4000 CRTC above 18h except 33h and 35h (35h: CRTC 11h bit 7), TS 6, 7, ATC 16h, 17h (ET4000 data book). ET3000 CRTC 24h (the only register the
 * ET3000 BIOS unlocks for). Only writes are locked out: the BIOSes read CRTC 37h (ET4000) and 24h (ET3000)
 * while locked. "tseng extension key=false" keeps them unlocked. */
static uint8_t tseng_p3bf = 0;
static bool tseng_key_unlocked = false;

static inline bool tseng_ext_unlocked(void) {
    return tseng_key_unlocked || !tseng_extension_key;
}

static void tseng_ext_locked_access(const char *what,Bitu reg) {
    LOG(LOG_VGAMISC,LOG_DEBUG)("Tseng: %s index %02Xh while the KEY is locked, ignored",what,(int)reg);
}

static void ET4K_6845ModeWrite(Bitu val);
static void ET4K_6845HercWrite(uint8_t old);

static void write_p3bf_tseng(Bitu port,Bitu val,Bitu iolen) {
    (void)port;
    (void)iolen;
    const uint8_t old = tseng_p3bf;
    tseng_p3bf = (uint8_t)val;
    ET4K_6845HercWrite(old);
}

static void write_p3x8_tseng(Bitu port,Bitu val,Bitu iolen) {
    (void)iolen;
    /* only the port of the current CRTC address (3D8h color, 3B8h mono) */
    if (((vga.misc_output & 1) ? 0x3d8u : 0x3b8u) != port) return;
    if (val == 0xa0) {
        if (tseng_p3bf == 0x03) tseng_key_unlocked = true;
    }
    else if (val == 0x29) {
        tseng_key_unlocked = false;
    }
    /* ET4000 6845 compatibility mode: the same port is the CGA/MDA display mode control register (the KEY
     * values are mode values too: 29h is the 80x25 text mode value of both) */
    ET4K_6845ModeWrite(val);
}

bool Tseng_KeyUnlocked(void) {
    return tseng_ext_unlocked();
}

static void Tseng_RegisterKeyPorts(void) {
    IO_RegisterWriteHandler(0x3bf,write_p3bf_tseng,IO_MB);
    IO_RegisterWriteHandler(0x3b8,write_p3x8_tseng,IO_MB);
    IO_RegisterWriteHandler(0x3d8,write_p3x8_tseng,IO_MB);
    tseng_p3bf = 0;
    tseng_key_unlocked = false;
}

// Tseng ET4K data
typedef struct {
// Current DAC mode
    uint8_t hicolorDACcmdmode;
// HiColor DAC control register. See comments below. Only bits 5-7 are emulated, close to SC11485 version.
    uint8_t hicolorDACcommand;

// Stored exact values of some registers. Documentation only specifies some bits but hardware checks may
// expect other bits to be preserved.
    Bitu store_3d4_31;
    Bitu store_3d4_32;
    Bitu store_3d4_33;
    Bitu store_3d4_34;
    Bitu store_3d4_35;
    Bitu store_3d4_36;
    Bitu store_3d4_37;
    Bitu store_3d4_3f;

    Bitu store_3c0_16;
    Bitu store_3c0_17;

    Bitu store_3c4_06;
    Bitu store_3c4_07;

    Bitu clockFreq[16];
    Bitu biosMode;
} SVGA_ET4K_DATA;

static SVGA_ET4K_DATA et4k = { 0,0,0,0,0,0,0,0,0,0, 0,0, 0,0,
                             { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}, 0 };

#define STORE_ET4K(port, index) \
    case 0x##index: \
    et4k.store_##port##_##index = val; \
        break;

#define RESTORE_ET4K(port, index) \
    case 0x##index: \
        return et4k.store_##port##_##index;

/* ET4000 6845 compatibility (CRTC 34h bit 7; ET4000 data book 2.2.5, 4.2.1 and table 4.3-5). The program loads the
 * VGA registers with the setup values of table 4.3-5 (odd/even text layout at B8000h/B0000h, CRTC 17h A0h) and
 * sets CRTC 34h bit 7. Then CRTC indexes 0-8 are the 6845 registers R0-R8, kept here apart from the VGA registers
 * (R9-R15 are CRTC 09h-0Fh, which mean the same on the VGA), 3D8h/3B8h is the CGA/MDA display mode control
 * register (CGA text, 320x200 4-color, 640x200 2-color; MDA text, Hercules 720x348 graphics with 3BFh bit 1 and
 * the second page at B8000h), 3D9h the CGA color select register and 3DEh the AT&T mode control register (bit 0
 * double scan, with CRTC 34h bits 6 and 7). With the BDA 0487h bit 4 set the Tseng BIOS passes INT 10h to the
 * system BIOS (INT 42h), which sets the CGA/MDA modes on these registers (Tseng TVDIAG "Set CGA/MDA mode").
 *
 * Approximations: the board's translation ROM (CRTC 34h bits 4-5), which rewrites the 6845 values for a VGA
 * monitor, is not available. With CRTC 34h bit 5 set the display runs at the VGA rates (31.5kHz, 70Hz) instead,
 * without it at the 6845 timing (CGA 15.7kHz, MDA 18.4kHz). The display enable bit of the mode register, the AT&T
 * font/page/underline bits, the NMI on mode register writes (Feature Control bit 7) and the MDA underline are
 * not emulated. In EGA/VGA modes with the translation ROM enabled for writes, EGA timings (below 400 lines) run at
 * the VGA rates too (ET4K_6845GetTiming). */
static struct {
    uint8_t reg[9];     /* 6845 R0-R8 */
    uint8_t mode;       /* display mode control, 3D8h (color) or 3B8h (mono) */
    uint8_t color;      /* color select, 3D9h */
    uint8_t att;        /* AT&T mode control, 3DEh */
} et4k6845 = { {0,0,0,0,0,0,0,0,0},0,0,0 };

bool ET4K_6845Active(void) {
    return svgaCard == SVGA_TsengET4K && (et4k.store_3d4_34 & 0x80u);
}

static inline bool et4k6845_mono(void) {
    return !(vga.misc_output & 1u);
}

bool ET4K_6845DoubleScan(void) {
    /* 3DEh bit 0 takes effect with CRTC 34h bits 6 and 7 set, in color mode */
    return ET4K_6845Active() && (et4k.store_3d4_34 & 0x40u) && (et4k6845.att & 1u) && !et4k6845_mono();
}

uint8_t ET4K_6845ModeReg(void) {
    return et4k6845.mode;
}

uint8_t ET4K_6845ColorReg(void) {
    return et4k6845.color;
}

/* one character row of the 6845 is R1 characters of two bytes (the VGA renderers count in plane addresses, the
 * same as CGA byte addresses here) */
Bitu ET4K_6845RowAdd(void) {
    return (Bitu)et4k6845.reg[1] * 2u;
}

/* Hercules second page at B8000h: memory map B0000h-BFFFFh */
bool ET4K_6845HercPage2(void) {
    return ET4K_6845Active() && et4k6845_mono() && (tseng_p3bf & 2u);
}

bool ET4K_6845CrtcWrite(Bitu reg,Bitu val) {
    if (reg > 8u || !ET4K_6845Active()) return false;
    if (et4k6845.reg[reg] != (uint8_t)val) {
        et4k6845.reg[reg] = (uint8_t)val;
        VGA_StartResize();
    }
    return true;
}

bool ET4K_6845CrtcRead(Bitu reg,Bitu &val) {
    if (reg > 8u || !ET4K_6845Active()) return false;
    val = et4k6845.reg[reg];
    return true;
}

/* the display mode, and the row scan counter replacing address bit 13 (CGA graphics) and 14 (Hercules graphics),
 * from the mode register instead of CRTC 17h */
static bool ET4K_6845DetermineMode(void) {
    if (!ET4K_6845Active()) return false;
    const uint8_t m = et4k6845.mode;
    VGAModes nm;
    if (et4k6845_mono()) nm = (m & 0x02u) ? M_HERC_GFX : M_TEXT;
    else nm = (m & 0x02u) ? ((m & 0x10u) ? M_CGA2 : M_CGA4) : M_TEXT;
    vga.tandy.line_mask = (nm == M_HERC_GFX) ? 3u : ((nm == M_TEXT) ? 0u : 1u);
    vga.tandy.line_shift = vga.tandy.line_mask ? 13u : 0u;
    vga.tandy.addr_mask = ~0u & ~(vga.tandy.line_mask << 13u);
    if (nm == M_TEXT && (((vga.attr.mode_control & 0x08u) != 0) != ((m & 0x20u) != 0)))
        VGA_SetBlinking((m & 0x20u) ? 1 : 0);
    VGA_SetMode(nm);
    return true;
}

/* CRTC 17h written: keep the 6845 interleave */
void ET4K_6845Refresh(void) {
    ET4K_6845DetermineMode();
}

/* CRTC 34h bit 7 changed */
static void ET4K_6845Switch(void) {
    if (!ET4K_6845Active()) {
        /* back to the VGA: the interleave of CRTC 17h */
        vga.tandy.line_mask = (~vga.crtc.mode_control) & 3u;
        vga.tandy.line_shift = vga.tandy.line_mask ? 13u : 0u;
        vga.tandy.addr_mask = ~0u & ~(vga.tandy.line_mask << 13u);
    }
    for (uint8_t i=0;i < 0x10;i++) VGA_ATTR_SetPalette(i,vga.attr.palette[i]); /* color plane enable */
    VGA_DetermineMode();
    VGA_SetupHandlers();
    VGA_CheckScanLength();
    VGA_StartResize();
}

static void ET4K_6845ModeWrite(Bitu val) {
    if (!ET4K_6845Active() || et4k6845.mode == (uint8_t)val) return;
    const uint8_t old = et4k6845.mode;
    et4k6845.mode = (uint8_t)val;
    ET4K_6845DetermineMode();
    if ((old ^ val) & 0x80u) VGA_SetupHandlers(); /* Hercules page select */
    VGA_CheckScanLength();
    VGA_StartResize();
}

static void ET4K_6845HercWrite(uint8_t old) {
    if (ET4K_6845Active() && et4k6845_mono() && ((old ^ tseng_p3bf) & 2u)) VGA_SetupHandlers();
}

static void write_p3d9_et4k(Bitu port,Bitu val,Bitu iolen) {
    (void)port;
    (void)iolen;
    if (ET4K_6845Active()) et4k6845.color = (uint8_t)val;
}

static void write_p3de_et4k(Bitu port,Bitu val,Bitu iolen) {
    (void)port;
    (void)iolen;
    if (!ET4K_6845Active() || (vga.misc_output & 1u) == 0) return; /* a color mode register */
    const uint8_t old = et4k6845.att;
    et4k6845.att = (uint8_t)val;
    if ((old ^ val) & 1u) VGA_StartResize();
}

/* the mode register reads back, bit 6 is 3BFh bit 1 */
static Bitu read_p3x8_et4k(Bitu port,Bitu iolen) {
    (void)iolen;
    if (!ET4K_6845Active() || ((vga.misc_output & 1u) ? 0x3d8u : 0x3b8u) != port) return 0xff;
    return (Bitu)((et4k6845.mode & 0xbfu) | ((tseng_p3bf & 2u) << 5u));
}

/* 6845 timing. R3 bits 0-3 is the horizontal sync width (0 = 16), the vertical sync is 16 lines. CGA: 14.318MHz,
 * 8 dots per character in 80x25 text, else 16 (40x25 text, graphics: two bytes per character); MDA: 16.257MHz,
 * 9 dots in text, 16 in Hercules graphics. The AT&T double scan doubles each scan line at twice the rate. With
 * the translation ROM enabled for writes (CRTC 34h bit 5) the board drives a VGA monitor: approximated by the VGA
 * rates (31.47kHz, 449 lines up to 400 displayed lines, 525 above) since the translation ROM is not available. */
bool ET4K_6845GetTiming(Bitu &htotal,Bitu &hdend,Bitu &hbstart,Bitu &hbend,Bitu &hrstart,Bitu &hrend,
    Bitu &vtotal,Bitu &vdend,Bitu &vbstart,Bitu &vbend,Bitu &vrstart,Bitu &vrend,Bitu &clock,Bitu &oscclock) {
    if (svgaCard != SVGA_TsengET4K) return false;
    if (!ET4K_6845Active()) {
        /* EGA/VGA mode with the translation ROM enabled for writes (Tseng TVDIAG "Set EGA mode": CRTC 34h 21h, the
         * Tseng BIOS then sets the EGA 350-line values for the translation ROM to convert for a VGA monitor):
         * EGA frames (below 400 lines) at the VGA rates, blanking from the display end (the EGA blanking end
         * register has fewer bits) */
        if (!(et4k.store_3d4_34 & 0x20u) || vtotal >= 400u || htotal == 0u || clock == 0u) return false;
        const Bitu div = (oscclock >= clock) ? (oscclock / clock) : 1u;
        vtotal = 449u;
        if (vdend > vtotal) vdend = vtotal;
        vbstart = vdend;
        vbend = vtotal;
        vrstart = vdend + (vtotal - vdend) / 4u;
        vrend = vrstart + 2u;
        clock = 31469u * htotal;
        oscclock = clock * div;
        return true;
    }
    const uint8_t *r = et4k6845.reg;
    const uint8_t m = et4k6845.mode;
    const Bitu rows = (vga.crtc.maximum_scan_line & 0x1fu) + 1u;

    htotal = (Bitu)r[0] + 1u;
    hdend = r[1];
    if (hdend > htotal) hdend = htotal;
    hbstart = hdend;
    hbend = htotal;
    hrstart = r[2];
    hrend = hrstart + ((r[3] & 0x0fu) ? (Bitu)(r[3] & 0x0fu) : 16u);

    vtotal = ((Bitu)(r[4] & 0x7fu) + 1u) * rows + (r[5] & 0x1fu);
    vdend = (Bitu)(r[6] & 0x7fu) * rows;
    vrstart = (Bitu)(r[7] & 0x7fu) * rows;
    if (vdend > vtotal) vdend = vtotal;
    vrend = vrstart + 16u;
    vbstart = vdend;
    vbend = vtotal;

    if (et4k6845_mono()) {
        oscclock = 16257000;
        clock = oscclock / ((m & 0x02u) ? 16u : 9u);
    }
    else {
        oscclock = 14318180;
        clock = oscclock / (((m & 0x03u) == 0x01u) ? 8u : 16u);
    }

    if (ET4K_6845DoubleScan()) {
        vtotal *= 2u;   vdend *= 2u;
        vbstart *= 2u;  vbend *= 2u;
        vrstart *= 2u;  vrend *= 2u;
        clock *= 2u;    oscclock *= 2u;
    }

    if (et4k.store_3d4_34 & 0x20u) {
        const Bitu lines = (vdend > 400u) ? 525u : 449u;
        if (vdend < lines) {
            vtotal = lines;
            vbstart = vdend;
            vbend = vtotal;
            vrstart = vdend + (lines - vdend) / 4u;
            vrend = vrstart + 2u;
        }
        const Bitu div = oscclock / clock; /* dots per character */
        clock = 31469u * htotal;
        oscclock = clock * div;
    }
    return true;
}

// Tseng ET4K implementation
/* Register values the Tseng Labs BIOSes program for their extended modes, read back from the ET4000 BIOS
 * V8.01X (1993) and the ET3000 BIOS V8.00X (1989) on DOSBox-X. DOSBox-X's own BIOS programs the same values.
 * ext[] are the extended CRTC registers 31h-36h,3Fh (ET4000) or 1Bh-1Eh,23h-25h (ET3000). */
struct TsengModeRegs {
    uint8_t     mode;
    uint8_t     misc;
    uint8_t     seq[4];         /* 1-4 */
    uint8_t     crtc[25];
    uint8_t     gfx[9];
    uint8_t     attr[16];       /* palette */
    uint8_t     attr10;
    uint8_t     ext[7];
    uint8_t     seq6,seq7;
    uint8_t     attr16,attr17;
    uint8_t     segment;        /* 3CDh */
};

static const uint8_t et4k_ext_crtc[7] = { 0x31,0x32,0x33,0x34,0x35,0x36,0x3f };
static const uint8_t et3k_ext_crtc[7] = { 0x1b,0x1c,0x1d,0x1e,0x23,0x24,0x25 };

static const TsengModeRegs et4k_mode_regs[] = {
	{ 0x21, 0xE3, {0x01,0x03,0x00,0x02},
	  {0x9f,0x83,0x84,0x82,0x8c,0x9f,0xfa,0x1f,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0xe3,0x85,0xdf,0x42,0x1f,0xe2,0xf8,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x28,0x00,0x0a,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x22, 0x63, {0x01,0x03,0x00,0x03},
	  {0x9f,0x83,0x84,0x82,0x8b,0x80,0xb2,0x1f,0x00,0x48,0x07,0x08,0x00,0x00,0x00,0x00,0x94,0x86,0x8b,0x42,0x1f,0x8f,0xaf,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x28,0x00,0x0a,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x23, 0x63, {0x01,0x03,0x00,0x03},
	  {0x9f,0x83,0x84,0x82,0x8b,0x80,0xb2,0x1f,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0x96,0x88,0x8f,0x42,0x1f,0x93,0xaf,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x28,0x00,0x0a,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x24, 0x63, {0x01,0x03,0x00,0x03},
	  {0x9f,0x83,0x84,0x82,0x8b,0x80,0xb2,0x1f,0x00,0x4d,0x0b,0x0c,0x00,0x00,0x00,0x00,0x92,0x84,0x87,0x42,0x1f,0x8f,0xab,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x28,0x00,0x0a,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x25, 0xE3, {0x01,0x0f,0x00,0x06},
	  {0x5f,0x4f,0x50,0x02,0x54,0x80,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x28,0x00,0xe7,0x04,0xe3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x26, 0xE7, {0x00,0x03,0x00,0x02},
	  {0x5f,0x4f,0x50,0x02,0x55,0x81,0x0b,0x3e,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x28,0x1f,0xe7,0x04,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x0C,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x29, 0xEF, {0x01,0x0f,0x00,0x06},
	  {0x7a,0x63,0x64,0x1d,0x68,0x9a,0x78,0xf0,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x5c,0x8e,0x57,0x32,0x00,0x5b,0x75,0xc3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x2A, 0xEF, {0x01,0x03,0x00,0x03},
	  {0x7a,0x63,0x64,0x1d,0x69,0x9b,0x78,0xf0,0x00,0x6e,0x0c,0x0d,0x00,0x00,0x00,0x00,0x5c,0x8e,0x57,0x32,0x1f,0x5b,0x75,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x2D, 0xA3, {0x01,0x0f,0x00,0x0e},
	  {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x83,0x85,0x5d,0x50,0x60,0x63,0xba,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x2E, 0xE3, {0x01,0x0f,0x00,0x0e},
	  {0x5f,0x4f,0x50,0x82,0x54,0x80,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x50,0x60,0xe7,0x04,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x2F, 0x63, {0x01,0x0f,0x00,0x0e},
	  {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x50,0x60,0x96,0xb9,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
	{ 0x30, 0xEF, {0x01,0x0f,0x00,0x0e},
	  {0x7a,0x63,0x64,0x1d,0x68,0x9a,0x78,0xf0,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x5c,0x8e,0x57,0x64,0x60,0x5b,0x75,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x00,0x00, 0x00 },
};

static const TsengModeRegs et3k_mode_regs[] = {
	{ 0x22, 0xA7, {0x03,0x03,0x00,0x03},
	  {0x97,0x83,0x84,0x1a,0x8d,0x16,0x76,0x1f,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0x66,0xa8,0x5f,0x42,0x1f,0x62,0x75,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x00,0x00, 0x40 },
	{ 0x23, 0xA7, {0x03,0x03,0x00,0x03},
	  {0x97,0x83,0x84,0x1a,0x8d,0x16,0x77,0x1f,0x00,0x4d,0x0b,0x0c,0x00,0x00,0x00,0x00,0x64,0xa6,0x5d,0x42,0x1f,0x60,0x75,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x00,0x00, 0x40 },
	{ 0x24, 0xA7, {0x03,0x03,0x00,0x03},
	  {0x97,0x83,0x84,0x1a,0x8d,0x16,0x7a,0x1f,0x00,0x4c,0x0b,0x0c,0x00,0x00,0x00,0x00,0x6e,0xa0,0x6b,0x42,0x1f,0x6c,0x7a,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x08,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x00,0x00, 0x40 },
	{ 0x25, 0xE3, {0x03,0x0f,0x00,0x06},
	  {0x5f,0x4f,0x50,0x02,0x54,0xc0,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0xac,0xdf,0x28,0x00,0xe7,0x04,0xe3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x01,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x00,0x00, 0x40 },
	{ 0x26, 0xE3, {0x03,0x03,0x00,0x02},
	  {0x5f,0x4f,0x50,0x02,0x54,0xc0,0x0b,0x3e,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0xea,0xac,0xdf,0x28,0x1f,0xe7,0x04,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f}, 0x00,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x00,0x00, 0x40 },
	{ 0x2D, 0xA3, {0x03,0x0f,0x00,0x06},
	  {0x5e,0x4f,0x50,0x01,0x54,0x9f,0xc0,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x84,0xa6,0x5d,0x28,0x00,0x69,0xb6,0xc3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x41,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x10,0x00, 0x40 },
	{ 0x2E, 0xE3, {0x03,0x0f,0x00,0x06},
	  {0x5e,0x4f,0x50,0x01,0x54,0x9f,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xeb,0xad,0xdf,0x28,0x00,0xe4,0x08,0xc3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x41,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xA8, 0x10,0x00, 0x40 },
	{ 0x37, 0x2B, {0x01,0x0f,0x00,0x06},
	  {0x4e,0x3f,0x40,0x11,0x44,0x0f,0x26,0xfd,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0xa4,0xff,0x20,0x00,0x04,0x23,0xc3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, 0x00,0xE8, 0x10,0x00, 0x00 },
};

/* The HiColor modes (Sierra DAC) of the ET4000 BIOS V8.01X, INT 10h AX=10F0h: double horizontal timing with
 * TS index 7 bit 6 clear (twice the dot clock) except in 320x200 */
static const TsengModeRegs et4k_hicolor_mode_regs[] = {
	{ 0x2D, 0xA3, {0x01,0x0f,0x00,0x0e},
	  {0xc3,0x9f,0xa1,0x85,0xa7,0x1f,0xbf,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x83,0x85,0x5d,0xa0,0x60,0x63,0xba,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xBC, 0x80,0x00, 0x00 },
	{ 0x2E, 0xE3, {0x01,0x0f,0x00,0x0e},
	  {0xc3,0x9f,0xa1,0x85,0xa7,0x1f,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0xa0,0x60,0xe7,0x04,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xBC, 0x80,0x00, 0x00 },
	{ 0x2F, 0x63, {0x01,0x0f,0x00,0x0e},
	  {0xc3,0x9f,0xa1,0x85,0xa7,0x1f,0xbf,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0xa0,0x60,0x96,0xb9,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xBC, 0x80,0x00, 0x00 },
	{ 0x30, 0xEF, {0x01,0x0f,0x00,0x0e},
	  {0xf9,0xc7,0xc9,0x9b,0xcf,0x8f,0x78,0xf0,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x5c,0x8e,0x57,0xc8,0x60,0x5b,0x75,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xBC, 0x80,0x00, 0x00 },
	{ 0x13, 0x63, {0x01,0x0f,0x00,0x0e},
	  {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0x41,0x00,0x00,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x50,0x60,0x96,0xb9,0xab,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x40,0x05,0x0f,0xff},
	  {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f}, 0x01,
	  {0x00,0x28,0x00,0x08,0x00,0x43,0x00}, 0x00,0xFC, 0x80,0x00, 0x00 },
};

static const TsengModeRegs *Tseng_FindModeRegs(const TsengModeRegs *list,size_t count,Bitu mode) {
    for (size_t i=0;i < count;i++) {
        if (list[i].mode == mode) return &list[i];
    }
    return NULL;
}

/* Program a mode the way the Tseng BIOS does. The VGA registers were written by INT 10h from the mode table,
 * this replaces the timings, clock and the extended registers. */
static void Tseng_WriteModeRegs(Bitu crtc_base,const TsengModeRegs *m,const uint8_t *ext_crtc) {
    IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x01); /* synchronous reset */
    IO_Write(0x3C2,m->misc);
    for (unsigned int i=0;i < 4;i++) { IO_Write(0x3C4,i+1u); IO_Write(0x3C5,m->seq[i]); }
    IO_Write(0x3C4,0x06); IO_Write(0x3C5,m->seq6);
    IO_Write(0x3C4,0x07); IO_Write(0x3C5,m->seq7);
    IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x03);

    IO_Write(crtc_base,0x11); IO_Write(crtc_base+1u,IO_Read(crtc_base+1u) & 0x7Fu); /* unlock */
    /* the extended registers first: CRTC 11h bit 7 write protects ET4000 CRTC 35h */
    for (unsigned int i=0;i < 7;i++) { IO_Write(crtc_base,ext_crtc[i]); IO_Write(crtc_base+1u,m->ext[i]); }
    for (unsigned int i=0;i < 25;i++) { IO_Write(crtc_base,i); IO_Write(crtc_base+1u,m->crtc[i]); }
    for (unsigned int i=0;i < 9;i++) { IO_Write(0x3CE,i); IO_Write(0x3CF,m->gfx[i]); }

    IO_Read(crtc_base+6u);
    /* attr[] (the palette) is not written: it goes with the BIOS's DAC load, INT 10h sets both */
    IO_Write(0x3C0,0x10); IO_Write(0x3C0,m->attr10);
    IO_Write(0x3C0,0x16); IO_Write(0x3C0,m->attr16);
    IO_Write(0x3C0,0x17); IO_Write(0x3C0,m->attr17);
    IO_Write(0x3C0,0x20);

    IO_Write(0x3CD,m->segment);
}

void write_p3d5_et4k(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    // ET4000 data book: the KEY protects CRTC indexes above 18h except 33h and 35h; 35h is protected by
    // CRTC 11h bit 7 like the VGA timing registers
    if (reg == 0x35) {
        if (vga.crtc.read_only) return;
    }
    else if (!tseng_ext_unlocked() && reg!=0x33) {
        tseng_ext_locked_access("CRTC write",reg);
        return;
    }

    switch(reg) {
    /*
    3d4h index 31h (R/W):  General Purpose
    bit  0-3  Scratch pad
         6-7  Clock Select bits 3-4. Bits 0-1 are in 3C2h/3CCh bits 2-3.
    */
        STORE_ET4K(3d4, 31);

    // 3d4h index 32h - RAS/CAS Configuration (R/W)
    // No effect on emulation. Should not be written by software.
    STORE_ET4K(3d4, 32);

    case 0x33:
        // 3d4 index 33h (R/W): Extended start Address
        // 0-1 Display Start Address bits 16-17
        // 2-3 Cursor start address bits 16-17
        // 4-7 zero, does not exist
        // Used by standard Tseng ID scheme
        // The upper 4 bits must remain zero or else VGAKIT based programs will fail to detect ET3000/ET4000.
        // See also [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/Tseng%20Labs/Tseng%20ET4000%20Graphics%20Controller%20%281990%29%2epdf] PDF page 131 "Extended Start Address".
        et4k.store_3d4_33 = val & 0x0F;
        vga.config.display_start = (vga.config.display_start & 0xffff) | ((val & 0x03)<<16);
        vga.config.cursor_start = (vga.config.cursor_start & 0xffff) | ((val & 0x0c)<<14);
        break;

    /*
    3d4h index 34h (R/W): 6845 Compatibility Control Register
    bit    0  Enable CS0 (alternate clock timing)
           1  Clock Select bit 2.  Bits 0-1 in 3C2h bits 2-3, bits 3-4 are in 3d4h
              index 31h bits 6-7
           2  Tristate ET4000 bus and color outputs if set
           3  Video Subsystem Enable Register at 46E8h if set, at 3C3h if clear.
           4  Enable Translation ROM for reading CRTC and MISCOUT if set
           5  Enable Translation ROM for writing CRTC and MISCOUT if set
           6  Enable double scan in AT&T compatibility mode if set
           7  Enable 6845 compatibility if set
    */
    case 0x34: {
        const Bitu old = et4k.store_3d4_34;
        et4k.store_3d4_34 = val;
        if ((old ^ val) & 0x80u) ET4K_6845Switch();
        else if ((old ^ val) & 0x60u) VGA_StartResize(); /* AT&T double scan, translation (6845 timing) */
        break;
    }

    case 0x35:
    /*
    3d4h index 35h (R/W): Overflow High
    bit    0  Vertical Blank Start Bit 10 (3d4h index 15h).
           1  Vertical Total Bit 10 (3d4h index 6).
           2  Vertical Display End Bit 10 (3d4h index 12h).
           3  Vertical Sync Start Bit 10 (3d4h index 10h).
           4  Line Compare Bit 10 (3d4h index 18h).
           5  Gen-Lock Enabled if set (External sync)
           6  (4000) Read/Modify/Write Enabled if set. Currently not implemented.
           7  Vertical interlace if set. The Vertical timing registers are
            programmed as if the mode was non-interlaced!!
    */
        et4k.store_3d4_35 = val;
        vga.config.line_compare = (vga.config.line_compare & 0x3ff) | ((val&0x10)<<6);
    // Abusing s3 ex_ver_overflow field. This is to be cleaned up later.
        {
            uint8_t s3val =
                ((val & 0x01) << 2) | // vbstart
                ((val & 0x02) >> 1) | // vtotal
                ((val & 0x04) >> 1) | // vdispend
                ((val & 0x08) << 1) | // vsyncstart (?)
                ((val & 0x10) << 2); // linecomp
            if ((s3val ^ vga.s3.ex_ver_overflow) & 0x3) {
                vga.s3.ex_ver_overflow=s3val;
                VGA_StartResize();
            } else vga.s3.ex_ver_overflow=s3val;
        }
        break;

    // 3d4h index 36h - Video System Configuration 1 (R/W)
    // Bits 0-2: Refresh count per line - 1
    // Bit 3: Font width control (1=up to 16-bit, 0=8-bit VGA compatible font)
    // Bit 4: Segment/linear system configuration (0=segment 1=linear),
    //        meaning to present the 1MB of the card as a linear framebuffer somewhere on the SSA bus
    // Bit 5: Addressing mode (0=IBM 1=TLI).
    //        If set, enables contiguous address mapping which is a much more efficient use of the card's resources.
    //        If not set, address mapping is compatible with VGA.
    // Bit 6: 16-bit display memory read/write (1=enable)
    // Bit 7: 16-bit I/O read/write (1=enable)
    case 0x36:
        if (val != et4k.store_3d4_36) {
            et4k.store_3d4_36 = val;
            // TODO
        }
        break;

    // 3d4h index 37 - Video System Configuration 2 (R/W)
    // Bits 0,1, and 3 provides information about memory size:
    // 0-1 Bus width (1: 8 bit, 2: 16 bit, 3: 32 bit)
    // 3   Size of RAM chips (0: 64Kx, 1: 256Kx)
    // Other bits have no effect on emulation.
    case 0x37:
        if (val != et4k.store_3d4_37) {
            et4k.store_3d4_37 = val;
            vga.mem.memmask = (((64u*1024u*((val&8u)?4u:1u))<<((val&3u)-1u)) - 1u) & (vga.mem.memsize-1u);
            VGA_SetupHandlers();
        }
        break;

    case 0x3f:
    /*
    3d4h index 3Fh (R/W):
    bit    0  Bit 8 of the Horizontal Total (3d4h index 0)
           2  Bit 8 of the Horizontal Blank Start (3d4h index 3)
           4  Bit 8 of the Horizontal Retrace Start (3d4h index 4)
           7  Bit 8 of the CRTC offset register (3d4h index 13h).
    */
    // The only unimplemented one is bit 7
        et4k.store_3d4_3f = val;
    // Abusing s3 ex_hor_overflow field which very similar. This is
    // to be cleaned up later
        if ((val ^ vga.s3.ex_hor_overflow) & 3) {
            vga.s3.ex_hor_overflow=(val&0x15);
            VGA_StartResize();
        } else vga.s3.ex_hor_overflow=(val&0x15);
        break;
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:CRTC:ET4K:Write to illegal index %2X", (int)reg);
        break;
    }
}

Bitu read_p3d5_et4k(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    RESTORE_ET4K(3d4, 31);
    RESTORE_ET4K(3d4, 32);
    RESTORE_ET4K(3d4, 33);
    RESTORE_ET4K(3d4, 34);
    RESTORE_ET4K(3d4, 35);
    RESTORE_ET4K(3d4, 36);
    RESTORE_ET4K(3d4, 37);
    RESTORE_ET4K(3d4, 3f);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:CRTC:ET4K:Read from illegal index %2X", (int)reg);
        break;
    }
    return 0x0;
}

void write_p3c5_et4k(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    if (!tseng_ext_unlocked()) {
        tseng_ext_locked_access("TS write",reg);
        return;
    }
    switch(reg) {
    /*
    3C4h index  6  (R/W): TS State Control
    bit 1-2  Font Width Select in dots/character
            If 3C4h index 4 bit 0 clear:
                0: 9 dots, 1: 10 dots, 2: 12 dots, 3: 6 dots
            If 3C4h index 5 bit 0 set:
                0: 8 dots, 1: 11 dots, 2: 7 dots, 3: 16 dots
            Only valid if 3d4h index 34h bit 3 set.
    */
    // TODO: Figure out if this has any practical use
    STORE_ET4K(3c4, 06);
    // 3C4h index  7  (R/W): TS Auxiliary Mode
    // Unlikely to be used by games (things like ROM enable/disable and emulation of VGA vs EGA)
    case 0x07:
        if ((et4k.store_3c4_07 ^ val) & 0x40) {
            et4k.store_3c4_07 = val;
            VGA_StartResize();
        }
        else {
            et4k.store_3c4_07 = val;
        }
        break;
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:SEQ:ET4K:Write to illegal index %2X", (int)reg);
        break;
    }
}

Bitu read_p3c5_et4k(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    RESTORE_ET4K(3c4, 06);
    RESTORE_ET4K(3c4, 07);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:SEQ:ET4K:Read from illegal index %2X", (int)reg);
        break;
    }
    return 0x0;
}

/*
3CDh (R/W): Segment Select
bit 0-3  64k Write bank number (0..15)
    4-7  64k Read bank number (0..15)
*/
void write_p3cd_et4k(Bitu port,Bitu val,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
    vga.svga.bank_write = val & 0x0fu;
    vga.svga.bank_read = (val>>4u) & 0x0fu;
    VGA_SetupHandlers();
}

Bitu read_p3cd_et4k(Bitu port,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
    return (Bitu)((vga.svga.bank_read<<4u)|vga.svga.bank_write);
}

void write_p3c0_et4k(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    if (!tseng_ext_unlocked()) {
        tseng_ext_locked_access("ATC write",reg);
        return;
    }
    switch(reg) {
    /* 3c0 index 16h: ATC Miscellaneous
       bit 7: bypass the internal palette
       bit 6: 2-byte character code (ET4000 Rev E) [TODO: See addendum 6.1]
       bit 4-5: Select high resolution/color mode
                00b: Normal
                01b: Reserved
                10b: High resolution mode (up to 256 colors)
                11b: High-color 16-bit/pixel
       bit 0-3: Reserved */
        case 0x16:
            et4k.store_3c0_16 = val;
            break;
    /*
    3C0h index 17h (R/W):  Miscellaneous 1
    bit   7  If set protects the internal palette ram and redefines the attribute
            bits as follows:
            Monochrome:
            bit 0-2  Select font 0-7
                    3  If set selects blinking
                    4  If set selects underline
                    5  If set prevents the character from being displayed
                    6  If set displays the character at half intensity
                    7  If set selects reverse video
            Color:
            bit 0-1  Selects font 0-3
                    2  Foreground Blue
                    3  Foreground Green
                    4  Foreground Red
                    5  Background Blue
                    6  Background Green
                    7  Background Red
    */
    // TODO: Figure out if this has any practical use
    STORE_ET4K(3c0, 17);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:ATTR:ET4K:Write to illegal index %2X", (int)reg);
        break;
    }
}

Bitu read_p3c1_et4k(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    RESTORE_ET4K(3c0, 16);
    RESTORE_ET4K(3c0, 17);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:ATTR:ET4K:Read from illegal index %2X", (int)reg);
        break;
    }
    return 0x0;
}

/*
These ports are used but have little if any effect on emulation:
    3BFh (R/W): Hercules Compatibility Mode
    3CBh (R/W): PEL Address/Data Wd
    3CEh index 0Dh (R/W): Microsequencer Mode
    3CEh index 0Eh (R/W): Microsequencer Reset
    3d8h (R/W): Display Mode Control
    3DEh (W);  AT&T Mode Control Register
*/

static Bitu get_clock_index_et4k() {
    // Ignoring bit 4, using "only" 16 frequencies. Looks like most implementations had only that.
    // CRTC 34h bit 0 (EMCK) inverts CS0 (ET4000 data book, VGA mode).
    return (((vga.misc_output>>2)&3) ^ (et4k.store_3d4_34&1)) | ((et4k.store_3d4_34<<1)&4) | ((et4k.store_3d4_31>>3)&8);
}

static void set_clock_index_et4k(Bitu index) {
    // Shortwiring register reads/writes for simplicity
    IO_Write(0x3c2, (vga.misc_output&~0x0cu)|(((index^(et4k.store_3d4_34&1u))&3u)<<2u));
    et4k.store_3d4_34 = (et4k.store_3d4_34&~0x02u)|((index&4u)>>1u);
    et4k.store_3d4_31 = (et4k.store_3d4_31&~0xc0u)|((index&8u)<<3u); // (index&0x18) if 32 clock frequencies are to be supported
}

static bool et4k_clocks_doubled_get(void);

void FinishSetMode_ET4K(Bitu crtc_base, VGA_ModeExtraData* modeData) {
    tseng_key_unlocked = true; // as the Tseng BIOS: unlock, set the mode, lock
    // Note that switching to a mode always puts the DAC in 15-bit color. An extra BIOS call is necessary to switch to 16-bit color.
    // We are also forcing the mode back to work exactly the way it did on the real hardware
    if (modeData->modeNo & 0x200u) {
        et4k.hicolorDACcommand = 0xa0u;
        modeData->modeNo &= ~0x200u;
    } else {
        et4k.hicolorDACcommand = 0x00u;
    }

    et4k.biosMode = modeData->modeNo;

    IO_Write(0x3cd, 0x00); // both banks to 0

    // Reinterpret hor_overflow. Curiously, three bits out of four are
    // in the same places. Input has hdispend (not supported), output
    // has CRTC offset (also not supported)
    uint8_t et4k_hor_overflow =
        (modeData->hor_overflow & 0x01) |
        (modeData->hor_overflow & 0x04) |
        (modeData->hor_overflow & 0x10);
    IO_Write(crtc_base,0x3f);IO_Write(crtc_base+1,et4k_hor_overflow);

    // Reinterpret ver_overflow
    uint8_t et4k_ver_overflow =
        ((modeData->ver_overflow & 0x01) << 1) | // vtotal10
        ((modeData->ver_overflow & 0x02) << 1) | // vdispend10
        ((modeData->ver_overflow & 0x04) >> 2) | // vbstart10
        ((modeData->ver_overflow & 0x10) >> 1) | // vretrace10 (tseng has vsync start?)
        ((modeData->ver_overflow & 0x40) >> 2);  // line_compare
    // CRTC 35h is write protected by CRTC 11h bit 7
    IO_Write(crtc_base,0x11);
    const uint8_t cr11 = (uint8_t)IO_Read(crtc_base+1);
    IO_Write(crtc_base+1,cr11 & 0x7fu);
    IO_Write(crtc_base,0x35);IO_Write(crtc_base+1,et4k_ver_overflow);
    IO_Write(crtc_base,0x11);IO_Write(crtc_base+1,cr11);

    // Clear remaining ext CRTC registers
    // Values of the Tseng BIOS in the standard VGA modes: CRTC 32h RAS/CAS 28h, 34h 08h (6845 compatibility
    // off, clock select 2 bit), 36h 43h (16-bit display memory, refresh count 3), TS index 7 FCh
    IO_Write(crtc_base,0x31);IO_Write(crtc_base+1,0);
    IO_Write(crtc_base,0x32);IO_Write(crtc_base+1,0x28);
    IO_Write(crtc_base,0x33);IO_Write(crtc_base+1,0);
    IO_Write(crtc_base,0x34);IO_Write(crtc_base+1,0x08);
    IO_Write(crtc_base,0x36);IO_Write(crtc_base+1,0x43);
    IO_Write(crtc_base,0x37);IO_Write(crtc_base+1,0x0c|(vga.mem.memsize==1024*1024?3:vga.mem.memsize==512*1024?2:1));
    // Clear ext SEQ
    IO_Write(0x3c4,0x06);IO_Write(0x3c5,0);
    // TS index 7 bit 6: divide the clock by two with the doubled clock set (as the V8.0x BIOS), not with the
    // standard clocks (as the V1.x BIOS)
    IO_Write(0x3c4,0x07);IO_Write(0x3c5,et4k_clocks_doubled_get() ? 0xfc : 0xbc);
    // Clear ext ATTR
    IO_Write(0x3c0,0x16);IO_Write(0x3c0,0);
    IO_Write(0x3c0,0x17);IO_Write(0x3c0,0);

    // Select SVGA clock to get close to 60Hz (not particularly clean implementation)
    if (modeData->modeNo > 0x13) {
        Bits target = static_cast<Bits>(modeData->vtotal * 8 * modeData->htotal * 60);
        Bitu best = 1;
        int dist = 100000000;
        for (Bitu i = 0; i < 16; i++) {
            const Bitu eff = et4k_clocks_doubled_get() ? et4k.clockFreq[i] / 2u : et4k.clockFreq[i];
            int cdiff = abs( static_cast<int>(target - static_cast<Bits>(eff)) );
            if (cdiff < dist) {
                best = i;
                dist = cdiff;
            }
        }
        set_clock_index_et4k(best);
    }

    // The Tseng BIOS register values for its modes. Not for 1024x768 and 1280x1024: the BIOS defaults to
    // interlaced timings for them (43Hz), DOSBox-X keeps its non-interlaced timings.
    {
        const TsengModeRegs *m;
        if (et4k.hicolorDACcommand != 0)
            m = Tseng_FindModeRegs(et4k_hicolor_mode_regs,sizeof(et4k_hicolor_mode_regs)/sizeof(et4k_hicolor_mode_regs[0]),modeData->modeNo);
        else
            m = Tseng_FindModeRegs(et4k_mode_regs,sizeof(et4k_mode_regs)/sizeof(et4k_mode_regs[0]),modeData->modeNo);
        if (m != NULL) {
            Tseng_WriteModeRegs(crtc_base,m,et4k_ext_crtc);
            if (!et4k_clocks_doubled_get()) {
                // standard clocks: no divide by two; where the BIOS ran the clock undivided (HiColor) use
                // twice the clock (indexes 8-15, CRTC 31h bit 6)
                IO_Write(0x3c4,0x07);IO_Write(0x3c5,m->seq7 & ~0x40u);
                if (!(m->seq7 & 0x40)) { IO_Write(crtc_base,0x31);IO_Write(crtc_base+1,(IO_Read(crtc_base+1) & 0x3fu) | 0x40u); }
            }
        }
    }

    if(svga.determine_mode)
        svga.determine_mode();

    // Verified (on real hardware and in a few games): Tseng ET4000 used chain4 implementation
    // different from standard VGA. It was also not limited to 64K in regular mode 13h.
    vga.config.compatible_chain4 = false;
//    vga.vmemwrap = vga.mem.memsize;

    VGA_SetupHandlers();

    tseng_key_unlocked = false; // lock the extended registers, as the Tseng BIOS does
}

void DetermineMode_ET4K() {
    if (ET4K_6845DetermineMode()) return;
    // Special case for HiColor DAC enabled modes
    if ((et4k.hicolorDACcommand & 0xc0) == 0x80) {
        VGA_SetMode(vga_sierra_lock_565 ? M_LIN16 : M_LIN15);
        return;
    } else if ((et4k.hicolorDACcommand & 0xc0) == 0xc0) {
        VGA_SetMode(M_LIN16);
        return;
    }
    // Close replica from the base implementation. It will stay here
    // until I figure a way to either distinguish M_VGA and M_LIN8 or
    // merge them.
    if (vga.attr.mode_control & 1) {
        if (vga.gfx.mode & 0x40) {
            // NTS: According to a register dump of a real Tseng ET4000, and
            //      the datasheet, mode 0x2E (640x480 256-color) can be differentiated
            //      from 320x200 256-color mode by whether the 8BIT bit is set
            //      in the "mode control" register of the Attribute Controller.
            //      If it is set, we're in standard VGA mode. If not set, but the
            //      256-color bit is set in the Graphics Controller, then we're in
            //      the SVGA modes.
            if (vga.attr.mode_control & 0x40) {
                VGA_SetMode((et4k.biosMode<=0x13)?M_VGA:M_LIN8); // Ugly...
            }
            else {
                VGA_SetMode(M_LIN8);
            }
        }
        else {
            VGA_SetMode((et4k.biosMode<=0x13)?M_EGA:M_LIN4);
        }
    } else {
        VGA_SetMode(M_TEXT);
    }
}

void SetClock_ET4K(Bitu which,Bitu target) {
    et4k.clockFreq[which]=1000*target;
    VGA_StartResize();
}

/* TS index 7 bit 6 (MCLK/2 in the ET4000 data book) set divides the clock by two, see ET4K_SetBoardClocks */
Bitu GetClock_ET4K() {
    const Bitu clk = et4k.clockFreq[get_clock_index_et4k()];
    return (et4k.store_3c4_07 & 0x40) ? clk / 2u : clk;
}

bool AcceptsMode_ET4K(Bitu mode) {
    return VideoModeMemSize(mode) < vga.mem.memsize;
//  return mode != 0x3d;
}

// Support for HiColor DAC
// Support is sufficient for proper detection (WHATVGA detects UMC 70c178, similar to Sierra SC11487, slightly simpler to work with).
// Control over 15/16-bit color is also implemented. Need better documentation and/or test cases to advance the implementation.
/*
REG06 (R/W):  Command Register
bit   0  (SC11487) (R) Set if bits 5-7 is 1 or 3, clear otherwise
    3-4  (SC11487) Accesses bits 3-4 of the PEL Mask registers (REG02)
      5  (not SC11481/6/8)
         If set two pixel clocks are used to latch the two bytes
         needed for each pixel. Low byte is latched first.
         If clear the low byte is latched on the rising edge of the
         pixel clock and the high byte is latched on the falling edge.
         Only some VGA chips (ET4000 and C&T655x0) can handle this.
      6  (SC11485/7/9, OTI66HC, UM70C178) Set in 16bit (64k) modes (Only valid
           if bit 7 set). On the SC11482/3/4 this bit is read/writable, but
           has no function. On the SC11481/6/8 this bit does not exist.
      7  Set in HiColor (32k/64k) modes, clear in palette modes.
Note:  This register can also be accessed at 3C6h by reading 3C6h four times,
       then all accesses to 3C6h will go the this register until one of the
       registers 3C7h, 3C8h or 3C9h is accessed.
*/

// Need to pass-through all DAC registers
void write_p3c6(Bitu port,Bitu val,Bitu iolen);
void write_p3c7(Bitu port,Bitu val,Bitu iolen);
void write_p3c8(Bitu port,Bitu val,Bitu iolen);
void write_p3c9(Bitu port,Bitu val,Bitu iolen);
Bitu read_p3c6(Bitu port,Bitu iolen);
Bitu read_p3c7(Bitu port,Bitu iolen);
Bitu read_p3c8(Bitu port,Bitu iolen);
Bitu read_p3c9(Bitu port,Bitu iolen);

bool et4k_highcolor_half_pixel_rate() {
    /* if highcolor and NOT using two clocks per pixel */
    return (et4k.hicolorDACcommand & 0x80) && (!(et4k.hicolorDACcommand & 0x20));
}

void write_p3c6_et4k(Bitu port,Bitu val,Bitu iolen) {
    if (et4k.hicolorDACcmdmode <= 3) {
        write_p3c6(port, val, iolen);
    } else {
        // Sierra HiColor DAC: only the access after four PEL mask reads reaches the command register, the next
        // write to 3C6h is the PEL mask again (the ET4000 V8.06X BIOS writes the PEL mask after its DAC check)
        uint8_t command = val & 0xe0;
        et4k.hicolorDACcmdmode = 0;
        vga.dac.hidac_counter = 0;
        if (command != et4k.hicolorDACcommand) {
            et4k.hicolorDACcommand = command;
            DetermineMode_ET4K();
        }
    }
}
void write_p3c7_et4k(Bitu port,Bitu val,Bitu iolen) {
    et4k.hicolorDACcmdmode = 0;
    write_p3c7(port, val, iolen);
}
void write_p3c8_et4k(Bitu port,Bitu val,Bitu iolen) {
    et4k.hicolorDACcmdmode = 0;
    write_p3c8(port, val, iolen);
}
void write_p3c9_et4k(Bitu port,Bitu val,Bitu iolen) {
    et4k.hicolorDACcmdmode = 0;
    write_p3c9(port, val, iolen);
}
Bitu read_p3c6_et4k(Bitu port,Bitu iolen) {
    if (et4k.hicolorDACcmdmode <= 3) {
        if (vga_enable_3C6_ramdac)
            et4k.hicolorDACcmdmode++;

        return read_p3c6(port, iolen);
    } else {
        return et4k.hicolorDACcommand;
    }
}
Bitu read_p3c7_et4k(Bitu port,Bitu iolen) {
    et4k.hicolorDACcmdmode = 0;
    return read_p3c7(port, iolen);
}
Bitu read_p3c8_et4k(Bitu port,Bitu iolen) {
    et4k.hicolorDACcmdmode = 0;
    return read_p3c8(port, iolen);
}
Bitu read_p3c9_et4k(Bitu port,Bitu iolen) {
    et4k.hicolorDACcmdmode = 0;
    return read_p3c9(port, iolen);
}

void SetupDAC_ET4K() {
    IO_RegisterWriteHandler(0x3c6,write_p3c6_et4k,IO_MB);
    IO_RegisterReadHandler(0x3c6,read_p3c6_et4k,IO_MB);
    IO_RegisterWriteHandler(0x3c7,write_p3c7_et4k,IO_MB);
    IO_RegisterReadHandler(0x3c7,read_p3c7_et4k,IO_MB);
    IO_RegisterWriteHandler(0x3c8,write_p3c8_et4k,IO_MB);
    IO_RegisterReadHandler(0x3c8,read_p3c8_et4k,IO_MB);
    IO_RegisterWriteHandler(0x3c9,write_p3c9_et4k,IO_MB);
    IO_RegisterReadHandler(0x3c9,read_p3c9_et4k,IO_MB);
}

// BIOS extensions for HiColor-enabled cards
bool INT10_SetVideoMode(uint16_t mode);

void INT10Extensions_ET4K() {
    switch (reg_ax) {
    case 0x10F0: /* ET4000: SET HiColor GRAPHICS MODE */
        /* The Tseng BIOS returns AX=0110h and leaves the current mode alone for a mode it can't set
         * (1024x768 with 1MB) */
        if (vga_enable_3C6_ramdac && AcceptsMode_ET4K(0x200 | uint16_t(reg_bl)) && INT10_SetVideoMode(0x200 | uint16_t(reg_bl)))
            reg_ax = 0x0010;
        else
            reg_ax = 0x0110;
        break;
    case 0x10F1: /* ET4000: GET DAC TYPE */
        /* 02h: Sierra 15/16-bit HiColor DAC (Mark 2/3), as the ET4000 V8.0x BIOS reports. The emulated DAC
         * has the 16-bit mode (command bits 7-5 = 111). */
        reg_ax = 0x0010;
        if (vga_enable_3C6_ramdac)
            reg_bl = 0x02;
        else
            reg_bl = 0x00;
        break;
    case 0x10F2: /* ET4000: CHECK/SET HiColor MODE */
        switch (reg_bl) {
        case 0:
            reg_ax = 0x0010;
            break;
        case 1: case 2:
            {
                uint8_t val = (reg_bl == 1) ? 0xa0 : 0xe0;
                if (val != et4k.hicolorDACcommand) {
                    et4k.hicolorDACcommand = val;
                    DetermineMode_ET4K();
                    reg_ax = 0x0010;
                }
            }
            break;
        }
        switch (et4k.hicolorDACcommand & 0xc0) {
        case 0x80:
            reg_bl = 1;
            break;
        case 0xc0:
            reg_bl = 2;
            break;
        default:
            reg_bl = 0;
            break;
        }
    }
}

extern bool VGA_BIOS_use_rom;
extern std::string tseng_et4000_clocks;
static bool et4k_bios_v1 = false;
static bool et4k_clocks_doubled = true;

/* The clock oscillators of the board (ICS2494 type clock synthesizer). TS index 7 bit 6 set divides the clock by
 * two (GetClock_ET4K). The ET4000 V8.0x BIOSes set it in most modes and leave it clear for 1280x1024 interlaced
 * (3Dh) and the HiColor modes: their boards have the doubled clock set, 50.35-89.8MHz, which gives the timings
 * of the Tseng ET4000 VGA User's Guide (800x600 56Hz at 35.5kHz from 72/2MHz, 1280x1024 interlaced 48kHz
 * from 80MHz, 1024x768 interlaced 35.5kHz from 89.8/2MHz). The Tseng VGA-4000 V1.x BIOSes leave bit 6 clear in
 * all modes: that board has the standard clocks, 25.175-44.9MHz. Clock select bit 3 (CRTC 31h bit 6) is not
 * on the ET4000AX, indexes 8-15 repeat 0-7 at twice the frequency. */
void ET4K_SetBoardClocks(void) {
    static const Bitu standard[8] = { 25175,28322,32514,36000,40000,44900,31500,37500 };
    bool doubled;
    if (tseng_et4000_clocks == "standard") doubled = false;
    else if (tseng_et4000_clocks == "doubled") doubled = true;
    else doubled = !(VGA_BIOS_use_rom && et4k_bios_v1);
    et4k_clocks_doubled = doubled;
    for (Bitu i=0;i < 8;i++) {
        VGA_SetClock(i,standard[i] * (doubled ? 2u : 1u));
        VGA_SetClock(i+8u,standard[i] * (doubled ? 4u : 2u));
    }
}

static bool et4k_clocks_doubled_get(void) {
    return et4k_clocks_doubled;
}

void ET4K_SetBIOSVersion1(bool v1) {
    et4k_bios_v1 = v1;
    if (svgaCard == SVGA_TsengET4K) ET4K_SetBoardClocks();
}

void SVGA_Setup_TsengET4K(void) {
    Tseng_RegisterKeyPorts();
    svga.write_p3d5 = &write_p3d5_et4k;
    svga.read_p3d5 = &read_p3d5_et4k;
    svga.write_p3c5 = &write_p3c5_et4k;
    svga.read_p3c5 = &read_p3c5_et4k;
    svga.write_p3c0 = &write_p3c0_et4k;
    svga.read_p3c1 = &read_p3c1_et4k;

    vga.max_svga_width = 2048; // because Tseng reportedly supports a 1280x1024 mode
    vga.max_svga_height = 1024;

    svga.set_video_mode = &FinishSetMode_ET4K;
    svga.determine_mode = &DetermineMode_ET4K;
    svga.set_clock = &SetClock_ET4K;
    svga.get_clock = &GetClock_ET4K;
    svga.accepts_mode = &AcceptsMode_ET4K;
    svga.setup_dac = &SetupDAC_ET4K;
    svga.int10_extensions = &INT10Extensions_ET4K;
    et4k.store_3c4_07 = 0xfc; // power up: clock divided by two (see GetClock_ET4K)

    ET4K_SetBoardClocks();

    IO_RegisterReadHandler(0x3cd,read_p3cd_et4k,IO_MB);
    IO_RegisterWriteHandler(0x3cd,write_p3cd_et4k,IO_MB);

    /* 6845 compatibility registers */
    IO_RegisterReadHandler(0x3b8,read_p3x8_et4k,IO_MB);
    IO_RegisterReadHandler(0x3d8,read_p3x8_et4k,IO_MB);
    IO_RegisterWriteHandler(0x3d9,write_p3d9_et4k,IO_MB);
    IO_RegisterWriteHandler(0x3de,write_p3de_et4k,IO_MB);

    // Default to 1M of VRAM
    if (vga.mem.memsize == 0)
        vga.mem.memsize = 1024*1024;

    if (vga.mem.memsize < 512*1024)
        vga.mem.memsize = 256*1024;
    else if (vga.mem.memsize < 1024*1024)
        vga.mem.memsize = 512*1024;
    else
        vga.mem.memsize = 1024*1024;
}


// Tseng ET3K implementation
typedef struct {
// Stored exact values of some registers. Documentation only specifies some bits but hardware checks may
// expect other bits to be preserved.
    Bitu store_3d4_1b;
    Bitu store_3d4_1c;
    Bitu store_3d4_1d;
    Bitu store_3d4_1e;
    Bitu store_3d4_1f;
    Bitu store_3d4_20;
    Bitu store_3d4_21;
    Bitu store_3d4_23; // note that 22 is missing
    Bitu store_3d4_24;
    Bitu store_3d4_25;

    Bitu store_3c0_16;
    Bitu store_3c0_17;

    Bitu store_3c4_06;
    Bitu store_3c4_07;

    Bitu clockFreq[8];
    Bitu biosMode;
} SVGA_ET3K_DATA;

static SVGA_ET3K_DATA et3k = { 0,0,0,0,0,0,0,0,0,0, 0,0, 0,0, {0,0,0,0,0,0,0,0}, 0 };

#define STORE_ET3K(port, index) \
    case 0x##index: \
    et3k.store_##port##_##index = val; \
        break;

#define RESTORE_ET3K(port, index) \
    case 0x##index: \
        return et3k.store_##port##_##index;


void write_p3d5_et3k(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    if (reg == 0x24 && !tseng_ext_unlocked()) {
        tseng_ext_locked_access("CRTC write",reg);
        return;
    }
    switch(reg) {
    // 3d4 index 1bh-21h: Hardware zoom control registers
    // I am not sure if there was a piece of software that used these.
    // Not implemented and will probably stay this way.
    STORE_ET3K(3d4, 1b);
    STORE_ET3K(3d4, 1c);
    STORE_ET3K(3d4, 1d);
    STORE_ET3K(3d4, 1e);
    STORE_ET3K(3d4, 1f);
    STORE_ET3K(3d4, 20);
    STORE_ET3K(3d4, 21);

    case 0x23:
    /*
    3d4h index 23h (R/W): Extended start ET3000
    bit   0  Cursor start address bit 16
          1  Display start address bit 16
          2  Zoom start address bit 16
          7  If set memory address 8 is output on the MBSL pin (allowing access to
             1MB), if clear the blanking signal is output.
    */
    // Only bits 1 and 2 are supported. Bit 2 is related to hardware zoom, bit 7 is too obscure to be useful
        et3k.store_3d4_23 = val;
        vga.config.display_start = (vga.config.display_start & 0xffff) | ((val & 0x02)<<15);
        vga.config.cursor_start = (vga.config.cursor_start & 0xffff) | ((val & 0x01)<<16);
        break;


    /*
    3d4h index 24h (R/W): Compatibility Control
    bit   0  Enable Clock Translate if set
        1  Clock Select bit 2. Bits 0-1 are in 3C2h/3CCh.
        2  Enable tri-state for all output pins if set
        3  Enable input A8 of 1MB DRAMs from the INTL output if set
        4  Reserved
        5  Enable external ROM CRTC translation if set
        6  Enable Double Scan and Underline Attribute if set
        7  Enable 6845 compatibility if set.
    */
    // TODO: Some of these may be worth implementing.
        STORE_ET3K(3d4, 24);


    case 0x25:
    /*
    3d4h index 25h (R/W): Overflow High
    bit   0  Vertical Blank Start bit 10
          1  Vertical Total Start bit 10
          2  Vertical Display End bit 10
          3  Vertical Sync Start bit 10
          4  Line Compare bit 10
          5-6  Reserved
          7  Vertical Interlace if set
    */
        if ((et3k.store_3d4_25 ^ val) & 0x80) VGA_StartResize();
        et3k.store_3d4_25 = val;
        vga.config.line_compare = (vga.config.line_compare & 0x3ff) | ((val&0x10)<<6);
    // Abusing s3 ex_ver_overflow field. This is to be cleaned up later.
        {
            uint8_t s3val =
                ((val & 0x01) << 2) | // vbstart
                ((val & 0x02) >> 1) | // vtotal
                ((val & 0x04) >> 1) | // vdispend
                ((val & 0x08) << 1) | // vsyncstart (?)
                ((val & 0x10) << 2); // linecomp
            if ((s3val ^ vga.s3.ex_ver_overflow) & 0x3) {
                vga.s3.ex_ver_overflow=s3val;
                VGA_StartResize();
            } else vga.s3.ex_ver_overflow=s3val;
        }
        break;

    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:CRTC:ET3K:Write to illegal index %2X", (int)reg);
        break;
    }
}

Bitu read_p3d5_et3k(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    RESTORE_ET3K(3d4, 1b);
    RESTORE_ET3K(3d4, 1c);
    RESTORE_ET3K(3d4, 1d);
    RESTORE_ET3K(3d4, 1e);
    RESTORE_ET3K(3d4, 1f);
    RESTORE_ET3K(3d4, 20);
    RESTORE_ET3K(3d4, 21);
    RESTORE_ET3K(3d4, 23);
    RESTORE_ET3K(3d4, 24);
    RESTORE_ET3K(3d4, 25);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:CRTC:ET3K:Read from illegal index %2X", (int)reg);
        break;
    }
    return 0x0;
}

void write_p3c5_et3k(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    // Index 6 deals with hardware zoom which is not implemented.
    STORE_ET3K(3c4, 06);
    // Index 7 bit 6: two pixels per clock in the 16-color planar modes (1024x768 mode 37h), see ET3K_WidePlanar
    case 0x07:
        if ((et3k.store_3c4_07 ^ val) & 0x40) {
            et3k.store_3c4_07 = val;
            VGA_DetermineMode();
            VGA_StartResize();
        }
        else {
            et3k.store_3c4_07 = val;
        }
        break;
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:SEQ:ET3K:Write to illegal index %2X", (int)reg);
        break;
    }
}

Bitu read_p3c5_et3k(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    RESTORE_ET3K(3c4, 06);
    RESTORE_ET3K(3c4, 07);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:SEQ:ET3K:Read from illegal index %2X", (int)reg);
        break;
    }
    return 0x0;
}

/*
3CDh (R/W): Segment Select
bit 0-2  64k Write bank number
    3-5  64k Read bank number
    6-7  Segment Configuration.
           0  128K segments
           1   64K segments
           2  1M linear memory
NOTES: 1M linear memory is not supported
*/
void write_p3cd_et3k(Bitu port,Bitu val,Bitu iolen) {
    (void)port;
    (void)iolen;//UNUSED
    vga.svga.bank_write = val & 0x07;
    vga.svga.bank_read = (val>>3) & 0x07;

    if (vbe_window_granularity < 0x10000/*64KB*/)
        vga.svga.bank_size = vbe_window_granularity; /* allow different sizes for dev testing */
    else
        vga.svga.bank_size = (val&0x40)?64*1024:128*1024;

    VGA_SetupHandlers();
}

Bitu read_p3cd_et3k(Bitu port,Bitu iolen) {
    (void)port;
    (void)iolen;//UNUSED
    return (Bitu)(((Bitu)vga.svga.bank_read<<3u)|(Bitu)vga.svga.bank_write|((vga.svga.bank_size==128u*1024u)?0u:0x40u));
}

void write_p3c0_et3k(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
// See ET4K notes.
    switch(reg) {
    // Index 16h bit 4: the high resolution 256-color mode (2Dh, 2Eh, 30h), see ET3K_PackedAddressShift
    case 0x16:
        if ((et3k.store_3c0_16 ^ val) & 0x10) {
            et3k.store_3c0_16 = val;
            VGA_DetermineMode();
            VGA_StartResize();
        }
        else {
            et3k.store_3c0_16 = val;
        }
        break;
    STORE_ET3K(3c0, 17);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:ATTR:ET3K:Write to illegal index %2X", (int)reg);
        break;
    }
}

Bitu read_p3c1_et3k(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    switch(reg) {
    RESTORE_ET3K(3c0, 16);
    RESTORE_ET3K(3c0, 17);
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:ATTR:ET3K:Read from illegal index %2X", (int)reg);
        break;
    }
    return 0x0;
}

/*
These ports are used but have little if any effect on emulation:
    3B8h (W):  Display Mode Control Register
    3BFh (R/W): Hercules Compatibility Mode
    3CBh (R/W): PEL Address/Data Wd
    3CEh index 0Dh (R/W): Microsequencer Mode
    3CEh index 0Eh (R/W): Microsequencer Reset
    3d8h (R/W): Display Mode Control
    3D9h (W): Color Select Register
    3dAh (W):  Feature Control Register
    3DEh (W);  AT&T Mode Control Register
*/

static Bitu get_clock_index_et3k() {
    return ((vga.misc_output>>2)&3) | ((et3k.store_3d4_24<<1)&4);
}

static void set_clock_index_et3k(Bitu index) {
    // Shortwiring register reads/writes for simplicity
    IO_Write(0x3c2, (vga.misc_output&~0x0cu)|((index&3u)<<2u));
    et3k.store_3d4_24 = (et3k.store_3d4_24&~0x02u)|((index&4u)>>1u);
}

void FinishSetMode_ET3K(Bitu crtc_base, VGA_ModeExtraData* modeData) {
    tseng_key_unlocked = true; // as the Tseng BIOS: unlock, set the mode, lock
    et3k.biosMode = modeData->modeNo;

    IO_Write(0x3cd, 0x40); // both banks to 0, 64K bank size

    // Tseng ET3K does not have horizontal overflow bits
    // Reinterpret ver_overflow
    uint8_t et4k_ver_overflow =
        ((modeData->ver_overflow & 0x01) << 1) | // vtotal10
        ((modeData->ver_overflow & 0x02) << 1) | // vdispend10
        ((modeData->ver_overflow & 0x04) >> 2) | // vbstart10
        ((modeData->ver_overflow & 0x10) >> 1) | // vretrace10 (tseng has vsync start?)
        ((modeData->ver_overflow & 0x40) >> 2);  // line_compare
    IO_Write(crtc_base,0x25);IO_Write(crtc_base+1,et4k_ver_overflow);

    // Clear remaining ext CRTC registers
    for (uint8_t i=0x1b; i<=0x21; i++) {
        IO_Write(crtc_base,i);
        IO_Write(crtc_base+1,0);
    }

    IO_Write(crtc_base,0x23);IO_Write(crtc_base+1,0);
    IO_Write(crtc_base,0x24);IO_Write(crtc_base+1,0);
    // Clear ext SEQ
    IO_Write(0x3c4,0x06);IO_Write(0x3c5,0);
    IO_Write(0x3c4,0x07);IO_Write(0x3c5,0xa8); // value of the Tseng BIOS: VGA compatible, ROM C000-C7FF
    // Clear ext ATTR
    IO_Write(0x3c0,0x16);IO_Write(0x3c0,0);
    IO_Write(0x3c0,0x17);IO_Write(0x3c0,0);

    // Select SVGA clock to get close to 60Hz (not particularly clean implementation)
    if (modeData->modeNo > 0x13) {
        Bits target = static_cast<Bits>(modeData->vtotal * 8 * modeData->htotal * 60);
        Bitu best = 1;
        int dist = 100000000;
        for (Bitu i = 0; i < 8; i++) {
            int cdiff = abs( static_cast<int32_t>(target - static_cast<Bits>(et3k.clockFreq[i])) );
            if (cdiff < dist) {
                best = i;
                dist = cdiff;
            }
        }
        set_clock_index_et3k(best);
    }

    const TsengModeRegs *m = Tseng_FindModeRegs(et3k_mode_regs,sizeof(et3k_mode_regs)/sizeof(et3k_mode_regs[0]),modeData->modeNo);
    if (m != NULL) {
        Tseng_WriteModeRegs(crtc_base,m,et3k_ext_crtc);
    }
    else if (CurMode->type == M_LIN8 && modeData->modeNo > 0x13) {
        // Other 256-color modes (800x600, mode 30h, not in the Tseng ET3000 BIOS) the way the BIOS sets up
        // 2Dh and 2Eh: high resolution 256-color mode (ATC 16h bit 4), chain 4 off, byte mode, half offset
        IO_Write(0x3c4,0x04);IO_Write(0x3c5,0x06);
        IO_Write(crtc_base,0x13);IO_Write(crtc_base+1,(uint8_t)(IO_Read(crtc_base+1) >> 1));
        IO_Write(crtc_base,0x14);IO_Write(crtc_base+1,0x00);
        IO_Write(crtc_base,0x17);IO_Write(crtc_base+1,0xc3);
        IO_Read(crtc_base+6u);
        IO_Write(0x3c0,0x16);IO_Write(0x3c0,0x10);
        IO_Write(0x3c0,0x20);
    }

    if (svga.determine_mode)
        svga.determine_mode();

    // Verified on functioning (at last!) hardware: Tseng ET3000 is the same as ET4000 when
    // it comes to chain4 architecture
    vga.config.compatible_chain4 = false;
//    vga.vmemwrap = vga.mem.memsize;

    VGA_SetupHandlers();

    tseng_key_unlocked = false; // lock the extended registers, as the Tseng BIOS does
}

/* ET3000 high resolution 256-color mode (BIOS modes 2Dh, 2Eh, 30h): 256 colors (graphics controller mode
 * register bit 6) with ATC index 16h bit 4. One 8-bit pixel per dot clock, the CRTC fetches 8 bytes per
 * address (the offset register counts 16 bytes, the start address 8), and the CPU sees the memory as linear
 * bytes although the BIOS leaves chain 4 off. (Tseng ET3000 BIOS register values, WHATVGA IDVGA.PAS.) */
static inline bool et3k_hires256(void) {
    return (vga.attr.mode_control & 1) && (vga.gfx.mode & 0x40) && (et3k.store_3c0_16 & 0x10);
}

unsigned int ET3K_PackedAddressShift(void) {
    return (svgaCard == SVGA_TsengET3K && et3k_hires256()) ? 1u : 0u;
}

bool ET3K_LinearCPU(void) {
    return svgaCard == SVGA_TsengET3K && et3k_hires256();
}

/* ET3000 TS index 7 bit 6 in the 16-color planar modes (1024x768 mode 37h): two pixels per dot clock, so 16
 * pixels and two planar addresses per character clock (WHATVGA IDVGA.PAS doubles pixels and address units) */
/* ET3000 CRTC 25h bit 7: interlace. The Tseng ET3000 BIOS programs the vertical timing per field (its interlaced
 * 1024x768 mode 37h: 409 lines, 384 shown); the ET4000 is programmed for the whole frame (ET4000 data book). */
bool ET3K_Interlaced(void) {
    return svgaCard == SVGA_TsengET3K && (et3k.store_3d4_25 & 0x80);
}

bool ET3K_WidePlanar(void) {
    return svgaCard == SVGA_TsengET3K && (vga.attr.mode_control & 1) && !(vga.gfx.mode & 0x40) && (et3k.store_3c4_07 & 0x40);
}

void DetermineMode_ET3K() {
    /* Decided from the registers, so modes set by a Tseng ROM BIOS work too */
    if (vga.attr.mode_control & 1) {
        if (vga.gfx.mode & 0x40) VGA_SetMode(et3k_hires256() ? M_LIN8 : M_VGA);
        else VGA_SetMode(ET3K_WidePlanar() ? M_LIN4 : M_EGA);
    } else {
        VGA_SetMode(M_TEXT);
    }
    VGA_SetupHandlers();
}

void SetClock_ET3K(Bitu which,Bitu target) {
    et3k.clockFreq[which]=1000*target;
    VGA_StartResize();
}

Bitu GetClock_ET3K() {
    return et3k.clockFreq[get_clock_index_et3k()];
}

bool AcceptsMode_ET3K(Bitu mode) {
    // 21h (132x60) and 2Ah (100x40) are ET4000 BIOS text modes, 2Fh needs more than 256KB
    return mode <= 0x37 && mode != 0x21 && mode != 0x2a && mode != 0x2f && VideoModeMemSize(mode) < vga.mem.memsize;
}

void SVGA_Setup_TsengET3K(void) {
    Tseng_RegisterKeyPorts();
    svga.write_p3d5 = &write_p3d5_et3k;
    svga.read_p3d5 = &read_p3d5_et3k;
    svga.write_p3c5 = &write_p3c5_et3k;
    svga.read_p3c5 = &read_p3c5_et3k;
    svga.write_p3c0 = &write_p3c0_et3k;
    svga.read_p3c1 = &read_p3c1_et3k;

    svga.set_video_mode = &FinishSetMode_ET3K;
    svga.determine_mode = &DetermineMode_ET3K;
    svga.set_clock = &SetClock_ET3K;
    svga.get_clock = &GetClock_ET3K;
    svga.accepts_mode = &AcceptsMode_ET3K;

    // Same clock set as the ET4000 boards. The Tseng ET3000 BIOS uses clock 2 (32.514MHz) for the
    // 1024x768 mode 37h at two pixels per clock (65MHz pixel rate, 60Hz).
    VGA_SetClock(0,CLK_25);
    VGA_SetClock(1,CLK_28);
    VGA_SetClock(2,32514);
    VGA_SetClock(3,36000);
    VGA_SetClock(4,40000);
    VGA_SetClock(5,44900);
    VGA_SetClock(6,31500);
    VGA_SetClock(7,37500);

    IO_RegisterReadHandler(0x3cd,read_p3cd_et3k,IO_MB);
    IO_RegisterWriteHandler(0x3cd,write_p3cd_et3k,IO_MB);

    vga.mem.memsize = 512*1024; // Cannot figure how this was supposed to work on the real card
}

// save state support
void POD_Save_VGA_Tseng( std::ostream& stream )
{
	// static globals


	// - pure struct data
	WRITE_POD( &et4k, et4k );
	WRITE_POD( &et3k, et3k );
	WRITE_POD( &et4k6845, et4k6845 );
	WRITE_POD( &tseng_p3bf, tseng_p3bf );
	WRITE_POD( &tseng_key_unlocked, tseng_key_unlocked );
}


void POD_Load_VGA_Tseng( std::istream& stream )
{
	// static globals


	// - pure struct data
	READ_POD( &et4k, et4k );
	READ_POD( &et3k, et3k );
	READ_POD( &et4k6845, et4k6845 );
	READ_POD( &tseng_p3bf, tseng_p3bf );
	READ_POD( &tseng_key_unlocked, tseng_key_unlocked );
}
