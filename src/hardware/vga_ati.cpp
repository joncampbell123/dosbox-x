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

/* ATI VGA Wonder (ATI 18800, "V3") SVGA emulation.
 *
 * References: "ATI Technologies Super VGA Chipsets" (WHATVGA v2.00 notes, 1995), the WHATVGA Pascal source
 * (IDVGA.PAS, SUPERVGA.PAS), the ATI VGA Wonder Operation Manual (1988), and the register values the
 * ATI VGA Wonder V3-1.02 BIOS programs for each of its video modes.
 *
 * Extended registers are at 1CEh (index) / 1CFh (data), index 80h-BFh. What the 18800 does with them:
 *
 *   B0h  bits 1-2: 256-color mode (640x400, mode 61h), bit 5: ATI extended 256-color mode, bit 4: the
 *        CRTC fetches 8 bytes instead of 4 per address (the 512KB modes 62h, 63h and 65h), bits 6-7:
 *        display start address bits 16-17
 *   B1h  bit 6: vertical timings divided by 2 (used with interlace, modes 65h/67h)
 *   B2h  bit 0: interlace, bits 1-4: 64KB bank (single bank, read and write), bit 6: clock select bit 2
 *   B3h  bits 0-3: EEPROM interface (see ATIEEPROM), bit 6: 1 CRT access per CPU access (800x600 16-color)
 *   B6h  bit 3: 1024x768 4-color mode (67h), bit 4: 16-color packed pixel mode (65h). Both make each
 *        character clock 16 pixels wide.
 *   B7h  bit 3: EEPROM data out
 *   B8h  bits 6-7: video clock divider (1, 2, 3, 4)
 *   BBh  bits 0-3: monitor type, bit 5: 512KB of video memory (both written by the BIOS)
 *
 * Clocks (index = 3C2h bits 2-3 + B2h bit 6 as bit 2): 50.175, 56.644, ?, 44.9, 44.9, 50.175, ?, 36 MHz.
 * Standard VGA modes use clock 0 or 1 divided by 2.
 *
 * ATI VGA Wonder+ (ATI 28800-2) differences: B0h bit 5 alone selects the extended 256-color mode (8 bytes
 * per CRTC address), bits 1-2 are not 256-color bits, bit 4 is the memory size (512KB) and bit 6 display
 * start bit 16, with bit 17 in A3h bit 4. B2h has a read bank in bits 5-7 and 0 when BEh bit 3 enables
 * separate read and write banks. Interlace is BEh bit 1. The clock comes from the 18810 clock chip,
 * selected with B9h bit 1 and BEh bit 4 (see GetClock_ATI). B3h bit 6 is the 1024x768 16-color planar
 * mode 55h (16 pixels and two planar addresses per character clock). A 64KB ROM is paged into
 * C000:4000-7FFF in 4KB pages through A4h/A5h (see ATI_UpdateROMPages).
 *
 * ATI VGA Wonder XL (28800-5) and XL24 (28800-6): up to 1MB, B0h bits 3-4 memory size (0: 256KB,
 * 1: 1MB, 2: 512KB), chip revision in AAh bits 0-3, mode 64h (1024x768x256). The XL has a Sierra
 * HiColor DAC (mode 72h, 640x480 32K colors). The XL24 has its own DAC for 15-bit and 24-bit color (modes
 * 72h, 73h 800x600 32K colors and 75h 640x480 16M colors, see ati_xl24_dac) and the 28800-6 extended
 * horizontal bits in ADh. */

#include <assert.h>

#include "dosbox.h"
#include "logging.h"
#include "setup.h"
#include "video.h"
#include "vga.h"
#include "inout.h"
#include "mem.h"
#include "paging.h"
#include "../ints/int10.h"

#include <string.h>
#include <stdlib.h>
#include <string>
#include <vector>
#include <stdio.h>

/* 93C46 serial EEPROM (64 x 16 bits) on the VGA Wonder, wired to 1CEh index B3h bits 0-3 (data in, clock,
 * interface enable, chip select) and index B7h bit 3 (data out). The BIOS reads it at POST for its setup,
 * ATI's VINSTALL (VSETUP on older disks) writes it. Both send the word number n (0-63) as the 6-bit address
 * n5 n4 n0 n1 n2 n3, so BIOS word n is at EEPROM address (n & 30h) | bitreverse4(n & 0Fh).
 *
 * Contents, from the VGA Wonder XL (28800) BIOS, the VGA Wonder V3 (18800) BIOS, vga88.bin, and what
 * VINSTALL 4.2 writes for each of its settings:
 *
 * word 0   0000h: not configured, the BIOS uses its built-in defaults instead of words 2 and 4. VINSTALL
 *          writes small nonzero values here (seen 0001h-0010h, different from one save to the next); the
 *          BIOS only checks for zero. An erased EEPROM (FFFFh) counts as configured.
 * word 1   monitor
 *          bits 15-12  monitor type bits 0-3, bit 4  monitor type bit 4 (28800). The 5-bit type goes to
 *                      1CEh index BBh bits 0-4: 0 EGA, 1 PS/2 mono, 2 TTL mono, 3 PS/2 color, 4 RGB,
 *                      5 multisync, 7 PS/2 8514, 8 Seiko 1430 / digital multisync, 9 NEC 2A, Ah Gateway
 *                      CS860, Bh NEC 3D, Ch TVM 3M, Dh NEC XL, Eh TVM 2A, Fh TVM 3A, 10h-1Fh more (28800).
 *                      The XL BIOS only takes 05 0D 0B 0A 15 1B 1D 13 1C 14 1A 1E 18 16 17 0C 09 0E 0F 07
 *                      08 from here; any other value gives PS/2 color (or PS/2 mono when it senses one). The
 *                      monitor type decides which extended modes the BIOS allows.
 *          bits 11-8   nonzero: the XL BIOS skips the bus mouse setup (word 3), the V3 BIOS skips the
 *                      power-up setup (word 2). VINSTALL writes 0.
 *          bit 7       XL BIOS: 1CEh index BAh bits 0-2 = 1 if set, 0 if clear
 *          bits 2-0    VINSTALL's monitor variant (its monitor number is type | bits 2-0 << 5, e.g. 53h
 *                      AAMAZING CM-8426 = word 1 3012h); not used by the BIOS
 *          VINSTALL: MULTISYNC 5000h, NEC XL/PLUS/4D/5D D000h, PS2 COLOR 3000h, PS2 MONO 1000h,
 *          EGA 0000h, TTL MONO 2000h, RGB 4000h, DIGITAL MULTISYNC 8000h, PS2 8514 7000h.
 * word 2   power-up video mode
 *          bits 15-12  emulation: 0 VGA, 1 EGA, 2 CGA, 3 MDA 720x350 (Hercules), 4 MDA 640x400
 *          bits 11-8   EGA switch setting, to BDA 0488h bits 0-3 (VINSTALL: VGA C80 7, VGA CV80 9, VGA
 *                      MV80 Bh; CGA and MDA 0, the BIOS sets 9 or Bh itself)
 *          bits 7-6    XL BIOS: to 1CEh index BBh bits 6-7 (both set: 0). VINSTALL MV80: 0 white, 1 green
 *          bit 4       to BDA 0489h bit 4 (VGA: 400-line text; VINSTALL CV80 and MV80)
 *          bit 3       VINSTALL "I/O Access: 16 bits"
 *          bit 2       VINSTALL "RAM Zero Wait State: Enabled" (shown for cards it does not know by name)
 *          bit 1       VINSTALL "ROM Zero Wait State: Enabled" (likewise)
 *          VINSTALL: VGA CV80 0910h, VGA C80 0700h, VGA MV80 white 0B10h, green 0B50h, CGA 2000h,
 *          MDA 720x350 3000h.
 * word 3   ATI bus mouse: 0000h disabled. High byte 18h primary address (23Ch), 08h secondary (238h);
 *          low byte 20h | (5 - IRQ) << 3 for IRQ 2-5 (IRQ 2 38h, 3 30h, 4 28h, 5 20h). The XL BIOS writes
 *          the high byte, then the low byte | 20h, to ports 23Ch and 238h.
 * word 4   bits 2-0    to 1CEh index BAh bits 0-2 (delay chain timing compensation) when the monitor type
 *                      has none of bits 0, 3 and 4 set (EGA, TTL mono, RGB, ...)
 *          VINSTALL leaves this word alone on an unconfigured card and later writes FEF8h-FEFBh, bits 2-0
 *          varying between saves like word 0 (it measures the bus timing, which is also why it refuses
 *          "ROM Configuration: 16 bits" here). The upper bits are not used by these BIOSes.
 * words 5-26   custom monitor timings (VINSTALL "Custom Screen"), used by the XL BIOS after setting a mode
 *          above 13h when the monitor type has one of bits 0, 3 and 4 set. Two blocks of 11 words, at
 *          words 5 and 16. The first word of a block holds two 6-bit monitor types with the sync polarity
 *          in bits 6-7 (high byte for the first entry, low byte for the second); each entry is the next 5
 *          words:
 *            +0, +1  four video mode numbers (high and low bytes) the timings apply to
 *            +2      CRTC 00h (high byte), CRTC 06h (low byte)
 *            +3      CRTC 04h, CRTC 05h
 *            +4      CRTC 10h, CRTC 11h (written with bit 7 set)
 *          the sync polarity goes to 3C2h bits 6-7.
 * words 27-63  not used by these BIOSes; VINSTALL clears them to 0000h.
 *
 * The ATI Graphics Ultra BIOS (Mach8 + 28800, P/N 113-11504-002) sends the word number straight, as does the ROM of the
 * 8514/Ultra through the Mach8 (7AEEh). Its layout differs from word 4 on:
 * word 5   bit 15 and bit 14 select 1CEh/Mach8 wait state settings (6AEEh, 36EEh), bits 3-0 to 7AEEh (monitor alias)
 * word 7   bits 2-0 to 1CEh index BAh bits 0-2
 * word 8   low byte to 56EEh: 800x600 timing of the Mach8 (one bit for each, bit 7: from a block below)
 * word 9   low byte to 56EFh: 1024x768 timing, likewise
 * words 13 and up  custom timings, blocks of 11 words: +0 flags and sync polarity (bit 8 set: a Mach8 block), +1 and +2
 *          the mode numbers, then CRTC values
 *
 * VINSTALL takes word 1 = 5FFFh (with its unknown variant bits) for a new, unconfigured card, so the default
 * contents are what it saves itself for a multisync monitor. */
/* The Mach32 (68800) has a 128-word EEPROM (a 93C56) with 8-bit addresses, sent straight by its BIOS both through
 * MISC_CNTL 7EEEh and through 1CEh index B3h (the read command is 1, 10, then the word number in 8 bits). Its layout is
 * appendix C of the Mach32 register guide, as ATI's Mach32 BIOS (Mach32_ISA.BIN) uses it:
 * word 0   write counter; 0000h: the VGA BIOS takes its built-in defaults instead of word 2
 * word 1   bus mouse (as word 3 of the VGA Wonder)
 * word 2   power-up video mode, as word 2 of the VGA Wonder (bits 15-12 emulation, 11-8 switches, 7-6 to BBh, bit 4
 *          400-line text, bit 3 16-bit VGA I/O, bits 2-1 zero wait states, bit 0 16-bit ROM)
 * word 3   bit 15 scrolling fix, bit 14 Korean BIOS, bits 3-0 table revision
 * word 4   custom monitor indices
 * word 5   bits 15-14 host data width (0 auto, 1 16-bit, 2 8-bit, 3 8-bit host data), 13-8 monitor code, 6-4 VGA
 *          boundary, 3 ALIAS_ENA, 2-0 monitor alias; the BIOS writes bits 3-0 | 10h to EXT_GE_CONFIG at POST
 * word 6   bits 15-4 aperture location in MB (to MEM_CFG bits 8-14 at POST), bits 3-0 aperture size (0 none, 1 1MB, 2
 *          4MB) for service 70h AH=3
 * words 7-0Bh  640x480, 800x600, 1024x768, 1280x1024, alternate: high byte offset of a CRT table in words, bit 7 use
 *          it, low bits the refresh rates allowed
 * words 0Dh-75h  seven CRT parameter tables of 15 words (+0 flags, bit 8 8514 parameters, +1 and +2 the mode numbers
 *          for VGA tables, then CRT values and the overscan)
 * word 7Eh bit 14 VGA enabled, bits 13-11 memory size and 10-8 DAC type (as the Query bytes 0Bh and 0Ch)
 * word 7Fh checksum (the BIOS does not read it): ATI's INSTALL makes the 16-bit sum of all 128 words 0, ATI's TEST.EXE
 *          checks the low byte of that sum */
struct ATIEEPROM {
	uint16_t		data[128];          /* 64 words used, 128 on the Mach32 */
	uint16_t		shift;              /* command bits or data shifting in/out */
	uint8_t			state;              /* EE_* */
	uint8_t			bits;               /* bits received or remaining */
	uint8_t			addr;
	uint8_t			out;                /* DO pin */
	uint8_t			write_enable;
	uint8_t			last;               /* last B3h bits 0-3 seen */
};

enum {
	EE_IDLE=0,          /* waiting for the start bit */
	EE_CMD,             /* shifting in opcode + address */
	EE_READ,            /* shifting out data */
	EE_WRITE,           /* shifting in data for WRITE */
	EE_WRAL,            /* shifting in data for WRAL */
	EE_DONE             /* command finished, wait for CS low */
};

struct ATIState {
	uint8_t			index;
	uint8_t			ext[0x40];          /* extended registers, index 80h-BFh */
	ATIEEPROM		eeprom;
	/* Mach32: I/O address of the extended registers and the index offset (bits 6-7 of the index), set through 3CEh
	 * indexes 50h and 51h. 1CEh and 2 (index 80h-BFh) on the other cards. */
	uint16_t		ext_port;
	uint8_t			ext_offset;
};

static ATIState ati_state;

/* ATI 28800 (VGA Wonder+ and later) instead of the 18800 */
static bool ati28800 = false;

/* Sierra SC11486-type HiColor DAC on the VGA Wonder XL (ROM byte 44h bit 7: 32K color DAC on board).
 * Reading 3C6h four times makes the next access to 3C6h reach the command register; any access to
 * 3C7h-3C9h ends that. Command bits 7-5: 100 15-bit color, two clocks per pixel. */
static bool ati_sierra_dac = false;
static uint8_t ati_dac_cmd = 0;
static uint8_t ati_dac_cmdmode = 0;

/* VGA Wonder XL24 (28800-6) DAC: its command register is 3C6h while 1CEh index B3h bits 2-3 are set (the XL24
 * BIOS writes 0Ch to B3h, the command, then 00h to B3h). Command bits 7-5, as the XL24 BIOS uses them: 101
 * 15-bit color (A0h, modes 72h and 73h), 111 24-bit color, three bytes per pixel in R, G, B order (F0h, mode
 * 75h); 0xx 8-bit color (00h). 110 is taken as 16-bit (5:6:5) like the AT&T 20C49x, which the BIOS does
 * not use. HiColor takes two DAC clocks per pixel and 24-bit color three. ROM byte 47h is 06h on the XL24,
 * which the ATI Windows driver reads as a DAC with R, G, B byte order (04h: B, G, R). */
static bool ati_xl24_dac = false;

static inline bool ATI_XL24DACCommandAccess(void);
static unsigned int ATI_DACDepth(void);

/* machine=svga_ati_egavgawonder without the ATI BIOS: EGA emulation, the extended registers only hold values */
static bool ati_ega_only = false;

static inline uint8_t &ATIReg(const unsigned int idx) {
	return ati_state.ext[(idx - 0x80u) & 0x3Fu];
}

/*----------------------------------------------------------------------------------------------------*/
/* EEPROM */

/* "ati eeprom file": the EEPROM contents, 64 little endian words in EEPROM address order (128 on the Mach32). Loaded
 * at startup, written again whenever a WRITE, WRAL, ERASE or ERAL changes them, so the setup VINSTALL or VSETUP saves
 * stays like on the real card. */
std::string ati_eeprom_file;

static unsigned int ATI_EEPROM_Words(void) {
	return (atiCard == ATI_Mach32) ? 128u : 64u;
}

static unsigned int ATI_EEPROM_AddrBits(void) {
	return (atiCard == ATI_Mach32) ? 8u : 6u;
}

static void ATI_EEPROM_Load(void) {
	if (ati_eeprom_file.empty()) return;
	FILE *fp = fopen(ati_eeprom_file.c_str(),"rb");
	if (fp == NULL) return; /* not created yet: the defaults, saved on the first write */
	const unsigned int n = ATI_EEPROM_Words();
	unsigned char b[256];
	const size_t r = fread(b,1,n*2u,fp);
	fclose(fp);
	if (r != n*2u) {
		LOG_MSG("ATI: EEPROM file %s is not %u bytes, using the default contents",ati_eeprom_file.c_str(),n*2u);
		return;
	}
	for (unsigned int i=0;i < n;i++) ati_state.eeprom.data[i] = (uint16_t)(b[i*2u] | (b[i*2u+1u] << 8u));
}

static void ATI_EEPROM_Save(void) {
	if (ati_eeprom_file.empty()) return;
	const unsigned int n = ATI_EEPROM_Words();
	unsigned char b[256];
	for (unsigned int i=0;i < n;i++) {
		b[i*2u] = (unsigned char)(ati_state.eeprom.data[i] & 0xFFu);
		b[i*2u+1u] = (unsigned char)(ati_state.eeprom.data[i] >> 8u);
	}
	FILE *fp = fopen(ati_eeprom_file.c_str(),"wb");
	if (fp == NULL || fwrite(b,1,n*2u,fp) != n*2u)
		LOG_MSG("ATI: cannot write the EEPROM file %s",ati_eeprom_file.c_str());
	if (fp != NULL) fclose(fp);
}

static void ATI_EEPROM_Reset(void) {
	ATIEEPROM &e = ati_state.eeprom;
	e.state = EE_IDLE;
	e.bits = 0;
	e.shift = 0;
	e.out = 1; /* ready */
}

static void ATI_EEPROM_Clock(unsigned int di) {
	ATIEEPROM &e = ati_state.eeprom;
	const unsigned int abits = ATI_EEPROM_AddrBits(),words = ATI_EEPROM_Words();

	switch (e.state) {
		case EE_IDLE:
			if (di) { e.state = EE_CMD; e.bits = 0; e.shift = 0; }
			break;
		case EE_CMD:
			e.shift = (uint16_t)((e.shift << 1u) | di);
			if (++e.bits == 2u + abits) { /* opcode and address */
				const unsigned int op = (e.shift >> abits) & 3u;
				const unsigned int a = e.shift & ((1u << abits) - 1u);
				e.addr = (uint8_t)(a & (words - 1u)); /* the 93C56 ignores address bit 7 */
				e.bits = 0;
				e.shift = 0;
				switch (op) {
					case 2: /* READ: a dummy zero, then D15-D0 on the following rising edges */
						e.state = EE_READ;
						e.bits = 16;
						e.shift = e.data[e.addr];
						e.out = 0;
						break;
					case 1: /* WRITE */
						e.state = EE_WRITE;
						break;
					case 3: /* ERASE */
						if (e.write_enable) { e.data[e.addr] = 0xFFFF; ATI_EEPROM_Save(); }
						e.state = EE_DONE;
						e.out = 1;
						break;
					default:
						switch (a >> (abits - 2u)) {
							case 0: e.write_enable = 0; e.state = EE_DONE; break; /* EWDS */
							case 1: e.state = EE_WRAL; break;                      /* WRAL */
							case 2: /* ERAL */
								if (e.write_enable) {
									for (unsigned int i=0;i < words;i++) e.data[i] = 0xFFFF;
									ATI_EEPROM_Save();
								}
								e.state = EE_DONE;
								break;
							default: e.write_enable = 1; e.state = EE_DONE; break; /* EWEN */
						}
						e.out = 1;
						break;
				}
			}
			break;
		case EE_READ:
			if (e.bits == 0) { /* sequential read continues with the next word */
				e.addr = (uint8_t)((e.addr + 1u) & (words - 1u));
				e.shift = e.data[e.addr];
				e.bits = 16;
			}
			e.out = (e.shift >> 15u) & 1u;
			e.shift = (uint16_t)(e.shift << 1u);
			e.bits--;
			break;
		case EE_WRITE:
		case EE_WRAL:
			e.shift = (uint16_t)((e.shift << 1u) | di);
			if (++e.bits == 16) {
				if (e.write_enable) {
					if (e.state == EE_WRITE) e.data[e.addr] = e.shift;
					else for (unsigned int i=0;i < words;i++) e.data[i] = e.shift;
					ATI_EEPROM_Save();
				}
				e.state = EE_DONE;
				e.out = 1;
			}
			break;
		default:
			break;
	}
}

/* index B3h bits 0-3 written */
static void ATI_EEPROM_Write(uint8_t val) {
	ATIEEPROM &e = ati_state.eeprom;
	const uint8_t now = val & 0x0Fu;

	if (!(now & 0x08u) || !(now & 0x04u)) { /* chip select or interface enable off */
		if (e.last & 0x08u) ATI_EEPROM_Reset();
	}
	else if ((now & 0x02u) && !(e.last & 0x02u)) { /* rising clock edge */
		ATI_EEPROM_Clock(now & 1u);
	}

	e.last = now;
}

/* The Mach8 reaches the same EEPROM through 7AEEh bits 12-15 (data in, clock, chip select, select) and 62EEh bit 14.
 * On an 8-bit bus ("ati mach8 bus width" = 8) they are 7AEEh bits 0, 1, 2 and 7; vga_mach8.cpp moves them to 12-15.
 * That the Graphics Ultra has one EEPROM for both is an inference: its BIOS reads the Mach8 setup through 1CEh. */
void ATI_Mach8EEPROM_Write(uint16_t v) {
	const uint8_t n = (uint8_t)(((v >> 12u) & 3u) | ((v & 0x8000u) ? 4u : 0u) | ((v & 0x4000u) ? 8u : 0u));
	if ((n | ati_state.eeprom.last) & 0x0Cu) ATI_EEPROM_Write(n);
}

/* 62EEh bit 14 (EE_DATA_IN). The EEPROM's DO pin is driven only while the chip is selected: with the interface off
 * the bit reads 0. ATI's VGRAF waits for the whole EXT_GE_STATUS to read 0 before it draws. */
bool ATI_Mach8EEPROM_Read(void) {
	return (ati_state.eeprom.last & 0x0Cu) == 0x0Cu && ati_state.eeprom.out != 0;
}

/*----------------------------------------------------------------------------------------------------*/
/* Display */

/* 256-color modes: B0h bit 5 (ATI extended 256-color mode), on the 18800 also bits 1-2 (640x400, mode 61h).
 * On the 28800 bits 1-2 are the text mode memory organization and cursor start bit 16. */
static inline bool ATI_256Color(void) {
	return (ATIReg(0xB0) & (ati28800 ? 0x20u : 0x26u)) != 0;
}

/* Memory organization in B0h larger than the installed video memory: the RAM is addressed wrongly and does
 * not keep what is written, like on the real board. The ATI BIOS sizes the memory at POST this way: it selects
 * the largest organization (28800-4 and later: B0h bits 3-4 = 01b 1MB, 10b 512KB; 18800 and 28800-2: bit 4,
 * 512KB, which the 18800 BIOS mode tables also set for the 512KB modes), writes a 55h/AAh pattern to
 * A000:0000 and reads it back, and takes the next smaller size if that fails. Without this the ATI BIOS
 * images find 1MB (or 512KB) on any card and offer modes the memory cannot hold. Not done for the Mach8,
 * whose VGA BIOS is not looked at here. */
bool ATI_MemoryMisconfigured(void) {
	if (svgaCard != SVGA_ATI || ati_ega_only || atiCard == ATI_Mach8) return false;
	const uint8_t b0 = ATIReg(0xB0);
	Bitu need;
	if (ati28800 && atiCard != ATI_VGAWonderPlus)
		need = (b0 & 0x08u) ? (1024u*1024u) : ((b0 & 0x10u) ? (512u*1024u) : (256u*1024u));
	else
		need = (b0 & 0x10u) ? (512u*1024u) : (256u*1024u);
	return need > vga.mem.memsize;
}

bool ATI_Packed4(void) { /* 16-color packed pixels, two per byte, mode 65h (B6h bit 4 with B0h bit 5) */
	return svgaCard == SVGA_ATI && (ATIReg(0xB6) & 0x10u) != 0 && (ATIReg(0xB0) & 0x20u) != 0;
}

/* 28800 1024x768 16-color planar mode 55h: B3h bit 6, 16 pixels (two planar addresses) per character
 * clock, the offset register counts 4 bytes instead of 2 */
bool ATI_WidePlanar(void) {
	return svgaCard == SVGA_ATI && ati28800 && (ATIReg(0xB3) & 0x40u) != 0;
}

bool ATI_4Color(void) { /* 1024x768 4-color planar mode 67h */
	return svgaCard == SVGA_ATI && (ATIReg(0xB6) & 0x18u) == 0x08u;
}

/* 16 pixels per character clock in modes 65h and 67h */
bool ATI_WideCharClock(void) {
	return svgaCard == SVGA_ATI && (ATIReg(0xB6) & 0x18u) != 0;
}

/* 18800: in the 512KB modes (B0h bit 4) the CRTC fetches 8 bytes per address instead of 4, the offset
 * register and the start address count in 8-byte units. 28800: the same in the extended 256-color mode
 * (B0h bit 5), where B0h bit 4 is the memory size instead. Applies to the packed pixel modes
 * (256-color and 65h). */
unsigned int ATI_PackedAddressShift(void) {
	if (svgaCard != SVGA_ATI) return 0;
	return (ATIReg(0xB0) & (ati28800 ? 0x20u : 0x10u)) ? 1u : 0u;
}

static void ATI_UpdateDisplayStart(void) {
	Bitu hi;
	if (ati28800) /* B0h bit 6 is display start bit 16, A3h bit 4 bit 17 */
		hi = ((Bitu)(ATIReg(0xB0) & 0x40u) << 10u) | ((Bitu)(ATIReg(0xA3) & 0x10u) << 13u);
	else /* B0h bits 6-7 are display start address bits 16-17 */
		hi = (Bitu)(ATIReg(0xB0) & 0xC0u) << 10u;
	if (atiCard == ATI_Mach32) /* ADh bits 2-3: bits 18-19 (Mach32 register guide, ATI2D) */
		hi |= (Bitu)(ATIReg(0xAD) & 0x0Cu) << 16u;
	vga.config.display_start = (vga.config.display_start & 0xFFFFu) | hi;

	/* Mach32: the cursor address bits 16-19, B0h bit 2, A3h bit 3, ADh bits 0-1 */
	if (atiCard == ATI_Mach32)
		vga.config.cursor_start = (vga.config.cursor_start & 0xFFFFu) | ((Bitu)(ATIReg(0xB0) & 0x04u) << 14u) |
			((Bitu)(ATIReg(0xA3) & 0x08u) << 14u) | ((Bitu)(ATIReg(0xAD) & 0x03u) << 18u);
}

/* BDh bit 2 (28800-5 and later: the VGA Wonder XL and the Mach32): the CPU window is A0000h-BFFFFh, 128KB, and the
 * page numbers of B2h (and the Mach32's AEh) count 128KB (the guide, ATI3D and ATI32). For VGA_SetupHandlers. */
bool ATI_128KWindow(void) {
	if (svgaCard != SVGA_ATI || ati_ega_only) return false;
	if (!(atiCard == ATI_VGAWonderXL || atiCard == ATI_VGAWonderXL24 || atiCard == ATI_Mach32)) return false;
	return (ATIReg(0xBD) & 0x04u) != 0;
}

static void ATI_UpdateBank(void) {
	const uint8_t b2 = ATIReg(0xB2);
	if (ati28800 && (ATIReg(0xBE) & 0x08u)) {
		/* 28800 read/write bank mode: write bank in B2h bits 1-4, read bank in bits 5-7 and bit 0 */
		vga.svga.bank_write = (uint8_t)((b2 >> 1u) & 0x0Fu);
		vga.svga.bank_read = (uint8_t)(((b2 >> 5u) & 7u) | ((b2 & 1u) << 3u));
	}
	else {
		/* B2h bits 1-4: single 64KB bank for read and write */
		vga.svga.bank_read = vga.svga.bank_write = (uint8_t)((b2 >> 1u) & 0x0Fu);
	}
	/* Mach32: 6-bit pages for its 4MB, AEh bits 0-1 are write page bits 4-5 and bits 2-3 read page bits 4-5 (with
	 * single paging, BEh bit 3 clear, the write page is used for both) */
	if (atiCard == ATI_Mach32) {
		const uint8_t ae = ATIReg(0xAE);
		vga.svga.bank_write = (uint8_t)(vga.svga.bank_write | ((ae & 0x03u) << 4u));
		if (ATIReg(0xBE) & 0x08u) vga.svga.bank_read = (uint8_t)(vga.svga.bank_read | ((ae & 0x0Cu) << 2u));
		else vga.svga.bank_read = vga.svga.bank_write;
	}
	vga.svga.bank_size = ATI_128KWindow() ? 0x20000 : 0x10000;
	VGA_SetupHandlers();
}

void VGA_DAC_UpdateColorPalette();

bool Mach8_DisplayActive(void);
bool Mach32_HighColorDisplay(uint16_t &ext_ge_config);

/* the mode that the VGA registers select, without the 15/16/24-bit modes of the DAC */
static VGAModes ATI_RegisterMode(void) {
	if (!(vga.attr.mode_control & 1)) return M_TEXT;
	if (ATI_Packed4()) return M_PACKED4;
	if (ATI_WidePlanar()) return M_LIN4;
	if (ATIReg(0xB6) & 0x08u) return M_LIN4; /* drawn with the 4-color renderer, see ATI_4Color() */
	if (ATI_256Color()) return M_LIN8;
	if (vga.gfx.mode & 0x40) return M_VGA;
	if (VGA_DetermineMode_IsDCGA()) return M_DCGA;
	return M_EGA;
}

/* Mode for CPU access to the VGA memory. While the monitor shows the Mach8, vga.mode is the mode of that picture, but the
 * VGA memory is still there behind it: Windows drivers save and restore the screen of a DOS program that way. */
VGAModes VGA_CPUAccessMode(void) {
	extern VGAModes vga_mode_behind_8514;
	if (!Mach8_DisplayActive()) return vga.mode;
	return (svgaCard == SVGA_ATI) ? ATI_RegisterMode() : vga_mode_behind_8514/*the 8514/Ultra, vga.cpp*/;
}

void DetermineMode_ATI(void) {
	static bool last_4color = false;

	/* the extended modes have no 256KB wrap and use linear (not chain-4 interleaved) memory */
	vga.config.compatible_chain4 = !(ATI_256Color() || (ATIReg(0xB6) & 0x18u) || ATI_WidePlanar());
	/* Mach32: B6h bit 0 (ATI36, "CRTC display address counter enable") lets the CRTC count above 64KB. ATI's BIOS sets it
	 * in every mode; its mode 55h (1024x768 16 colors) is a plain planar mode of 128 bytes a line, 96KB a plane, and Word
	 * 5.5's driver from ATI draws the lower part through bank 1. Only in the 16-color planar modes: compatible_chain4
	 * also selects the mode 13h memory layout. */
	if (atiCard == ATI_Mach32 && (ATIReg(0xB6) & 0x01u) && ATI_RegisterMode() == M_EGA)
		vga.config.compatible_chain4 = false;

	/* ATI Mach8 (Graphics Ultra): the monitor shows the Mach8, 8 bits per pixel from its own memory. The Mach32 also
	 * shows 16 bpp (M_LIN15 for 555, M_LIN16 for 565, 655 and 664) and 24 bpp (M_LIN24 in 3 bytes, M_LIN32 in 4), all
	 * drawn into 32 bpp by a line function of its own that knows the formats (vga_draw.cpp). */
	if (Mach8_DisplayActive()) {
		uint16_t cfg;
		VGAModes mode = M_LIN8;
		if (Mach32_HighColorDisplay(cfg)) {
			if (((cfg >> 4u) & 3u) == 2u) mode = (((cfg >> 6u) & 3u) == 0u) ? M_LIN15 : M_LIN16;
			else mode = (cfg & 0x0200u) ? M_LIN32 : M_LIN24;
		}
		VGA_SetMode(mode);
		VGA_SetupHandlers();
		return;
	}

	/* Sierra HiColor DAC (VGA Wonder XL): 15/16-bit color. XL24 DAC: 15/16-bit and 24-bit color */
	if (ATI_DACDepth() != 8u && (vga.attr.mode_control & 1)) {
		vga.config.compatible_chain4 = false;
		const unsigned int depth = ATI_DACDepth();
		VGA_SetMode(depth == 24u ? M_LIN24 : (depth == 16u ? M_LIN16 : M_LIN15));
		VGA_SetupHandlers();
		return;
	}

	VGA_SetMode(ATI_RegisterMode());

	/* mode 67h maps pixels straight to DAC entries (see VGA_DAC_UpdateColor) */
	if (last_4color != ATI_4Color()) {
		last_4color = ATI_4Color();
		VGA_DAC_UpdateColorPalette();
	}

	VGA_SetupHandlers();
}

static const uint32_t ati_clocks[8] = {
	50175000, 56644000,
	50175000, /* not documented */
	44900000, 44900000, 50175000,
	56644000, /* not documented */
	36000000
};

/* 28800 with the 18810 clock chip: index = 3C2h bits 2-3, B9h bit 1 as bit 2, BEh bit 4 inverted as bit 3.
 * The WHATVGA notes list BEh bit 4 = 1 for the second half of the table, but the ATI VGA Wonder XL BIOS
 * sets BEh bit 4 and B9h bit 1 for the standard VGA modes, which only come out at 25.175 and 28.322MHz
 * (50.35 and 56.64MHz divided by 2) if the bit is inverted. */
static const uint32_t ati_clocks_18810[16] = {
	42954000, 48771000, 16657000, 36000000, 50350000, 56640000, 28322000, 44900000,
	30240000, 32000000, 37500000, 39000000, 40000000, 56644000, 75000000, 65000000
};

/* 18811-1 clock chip of the Mach32 (vga_mach8.cpp). Its VGA takes index = 3C2h bits 2-3, B9h bit 1 as bit 2 and BEh
 * bit 4 as bit 3, not inverted as on the 28800 with the 18810: ATI's Mach32 BIOS sets BEh = 00h and B9h bit 1 for the
 * standard VGA modes (56.64MHz / 2 = 28.32MHz for 720 pixels) and BEh = 10h, B9h bit 1 clear, 3C2h clock 1 and B8h
 * divider 1 for 640x480 at 72Hz (32MHz, the clock the register guide gives for the 72Hz 8514 mode). */
extern const uint32_t mach32_clocks[16];

Bitu GetClock_ATI(void) {
	Bitu clk;
	if (atiCard == ATI_Mach32) {
		const unsigned int sel = ((vga.misc_output >> 2u) & 3u) | ((ATIReg(0xB9) & 0x02u) ? 4u : 0u) | ((ATIReg(0xBE) & 0x10u) ? 8u : 0u);
		clk = mach32_clocks[sel];
	}
	else if (ati28800) {
		const unsigned int sel = ((vga.misc_output >> 2u) & 3u) | ((ATIReg(0xB9) & 0x02u) ? 4u : 0u) | ((ATIReg(0xBE) & 0x10u) ? 0u : 8u);
		clk = ati_clocks_18810[sel];
	}
	else {
		const unsigned int sel = ((vga.misc_output >> 2u) & 3u) | ((ATIReg(0xB2) & 0x40u) ? 4u : 0u);
		clk = ati_clocks[sel];
	}
	return clk / (((ATIReg(0xB8) >> 6u) & 3u) + 1u);
}

/* 3C2h bit 4 with the internal EGA DIP switches enabled (B2h bit 5): the switch picked by the clock
 * select bits, from the switch settings in BDh bits 4-7, read inverted the way the EGA reads them */
bool ATI_SwitchSense(uint8_t &bit) {
	if (!(ATIReg(0xB2) & 0x20u)) return false;
	const uint8_t setting = (uint8_t)~(ATIReg(0xBD) >> 4u);
	bit = (setting & (1u << ((vga.misc_output >> 2u) & 3u))) ? 0x10 : 0x00;
	return true;
}

void SetClock_ATI(Bitu /*which*/,Bitu /*target*/) {
	/* fixed clock crystals */
}

/*----------------------------------------------------------------------------------------------------*/
/* ROM paging (28800): with a 64KB ROM only C000:0000-7FFF is decoded. Registers A4h and A5h hold four 4-bit
 * page numbers for the 4KB slots at C000:4000, 5000, 6000 and 7000 (A4h bits 0-3, 4-7, A5h bits 0-3,
 * 4-7). The power-on value 54h/76h maps the first 32KB of the ROM. The ATI VGA Wonder XL BIOS pages its
 * extended mode tables into slots 6 and 7 (each of its pages ends with its page and slot number). */

static std::vector<uint8_t> ati_rom_image;

void ATI_SetPagedROM(const unsigned char *rom,size_t size) {
	ati_rom_image.assign(rom,rom+size);
}

static void ATI_UpdateROMPages(void) {
	if (ati_rom_image.size() < 0x10000u) return;
	const uint8_t pages[4] = {
		(uint8_t)(ATIReg(0xA4) & 0xFu), (uint8_t)(ATIReg(0xA4) >> 4u),
		(uint8_t)(ATIReg(0xA5) & 0xFu), (uint8_t)(ATIReg(0xA5) >> 4u)
	};
	for (unsigned int slot=0;slot < 4;slot++) {
		const PhysPt at = 0xC4000u + (slot*0x1000u);
		memcpy((char*)MemBase+at,&ati_rom_image[pages[slot]*0x1000u],0x1000u);
		MEM_CodeWritten(at,0x1000u); /* the BIOS may run code from the page that was there */
	}
}

/*----------------------------------------------------------------------------------------------------*/
/* Sierra HiColor DAC */

void write_p3c6(Bitu port,Bitu val,Bitu iolen);
void write_p3c7(Bitu port,Bitu val,Bitu iolen);
void write_p3c8(Bitu port,Bitu val,Bitu iolen);
void write_p3c9(Bitu port,Bitu val,Bitu iolen);
Bitu read_p3c6(Bitu port,Bitu iolen);
Bitu read_p3c7(Bitu port,Bitu iolen);
Bitu read_p3c8(Bitu port,Bitu iolen);
Bitu read_p3c9(Bitu port,Bitu iolen);

static void write_p3c6_ati(Bitu port,Bitu val,Bitu iolen) {
	if (ATI_XL24DACCommandAccess()) {
		if ((uint8_t)val != ati_dac_cmd) {
			ati_dac_cmd = (uint8_t)val;
			VGA_DetermineMode();
			VGA_StartResize();
		}
		return;
	}
	if (ati_xl24_dac) {
		write_p3c6(port,val,iolen);
		return;
	}
	if (ati_dac_cmdmode < 4) {
		write_p3c6(port,val,iolen);
	}
	else {
		const uint8_t cmd = (uint8_t)(val & 0xE0u);
		ati_dac_cmdmode = 0;
		vga.dac.hidac_counter = 0; /* or read_p3c6() would send the next PEL mask write to its own hidden register */
		if (cmd != ati_dac_cmd) {
			ati_dac_cmd = cmd;
			VGA_DetermineMode();
			VGA_StartResize();
		}
	}
}
static Bitu read_p3c6_ati(Bitu port,Bitu iolen) {
	if (ATI_XL24DACCommandAccess()) return ati_dac_cmd;
	if (ati_xl24_dac) return read_p3c6(port,iolen);
	if (ati_dac_cmdmode < 4) {
		ati_dac_cmdmode++;
		return read_p3c6(port,iolen);
	}
	return ati_dac_cmd;
}
static void write_p3c7_ati(Bitu port,Bitu val,Bitu iolen) { ati_dac_cmdmode = 0; write_p3c7(port,val,iolen); }
static void write_p3c8_ati(Bitu port,Bitu val,Bitu iolen) { ati_dac_cmdmode = 0; write_p3c8(port,val,iolen); }
static void write_p3c9_ati(Bitu port,Bitu val,Bitu iolen) { ati_dac_cmdmode = 0; write_p3c9(port,val,iolen); }
static Bitu read_p3c7_ati(Bitu port,Bitu iolen) { ati_dac_cmdmode = 0; return read_p3c7(port,iolen); }
static Bitu read_p3c8_ati(Bitu port,Bitu iolen) { ati_dac_cmdmode = 0; return read_p3c8(port,iolen); }
static Bitu read_p3c9_ati(Bitu port,Bitu iolen) { ati_dac_cmdmode = 0; return read_p3c9(port,iolen); }

static void SetupDAC_ATI(void) {
	IO_RegisterWriteHandler(0x3c6,write_p3c6_ati,IO_MB);
	IO_RegisterReadHandler(0x3c6,read_p3c6_ati,IO_MB);
	IO_RegisterWriteHandler(0x3c7,write_p3c7_ati,IO_MB);
	IO_RegisterReadHandler(0x3c7,read_p3c7_ati,IO_MB);
	IO_RegisterWriteHandler(0x3c8,write_p3c8_ati,IO_MB);
	IO_RegisterReadHandler(0x3c8,read_p3c8_ati,IO_MB);
	IO_RegisterWriteHandler(0x3c9,write_p3c9_ati,IO_MB);
	IO_RegisterReadHandler(0x3c9,read_p3c9_ati,IO_MB);
}

static inline bool ATI_XL24DACCommandAccess(void) {
	return ati_xl24_dac && (ATIReg(0xB3) & 0x0Cu) == 0x0Cu;
}

/* bits per pixel the DAC takes from video memory in the graphics modes: 8, 15, 16 or 24 */
static unsigned int ATI_DACDepth(void) {
	if (ati_sierra_dac && (ati_dac_cmd & 0x80u)) {
		extern bool vga_sierra_lock_565;
		return ((ati_dac_cmd & 0xC0u) == 0xC0u || vga_sierra_lock_565) ? 16u : 15u;
	}
	if (ati_xl24_dac && (ati_dac_cmd & 0x80u)) {
		switch ((ati_dac_cmd >> 5u) & 7u) {
			case 7: return 24u;
			case 6: return 16u;
			default: return 15u;
		}
	}
	return 8u;
}

/* DAC clocks per pixel: the Sierra HiColor modes take two unless command bit 5 is set, the XL24 DAC two in
 * HiColor and three in 24-bit color */
unsigned int ATI_DACClocksPerPixel(void) {
	if (svgaCard != SVGA_ATI) return 1u;
	if (ati_sierra_dac) return ((ati_dac_cmd & 0x80u) && !(ati_dac_cmd & 0x20u)) ? 2u : 1u;
	if (ati_xl24_dac) {
		const unsigned int depth = ATI_DACDepth();
		return (depth == 24u) ? 3u : ((depth > 8u) ? 2u : 1u);
	}
	return 1u;
}

/* VGA Wonder XL24 24-bit color: R, G, B byte order in video memory */
bool ATI_DAC24RGB(void) {
	return svgaCard == SVGA_ATI && ati_xl24_dac && ATI_DACDepth() == 24u;
}

/* 28800-6 (VGA Wonder XL24) index ADh: with bit 3 set, bits 0-2 are bit 8 of the horizontal total, start
 * blanking and horizontal retrace start (CRTC 00h, 02h, 04h). Modes 73h and 75h need more than 256 characters
 * per line. */
void ATI_ExtHorizontal(Bitu &htotal,Bitu &hbstart,Bitu &hrstart) {
	if (svgaCard != SVGA_ATI || atiCard != ATI_VGAWonderXL24) return;
	const uint8_t ad = ATIReg(0xAD);
	if (!(ad & 0x08u)) return;
	if (ad & 0x01u) htotal += 0x100u;
	if (ad & 0x02u) hbstart += 0x100u;
	if (ad & 0x04u) hrstart += 0x100u;
}

/*----------------------------------------------------------------------------------------------------*/
/* I/O */

Bitu ATIExtIndex_Read(Bitu /*port*/, Bitu /*len*/) {
	return ati_state.index;
}

void ATIExtIndex_Write(Bitu /*port*/, Bitu val, Bitu /*len*/) {
	ati_state.index = (uint8_t)val;
}

/* the register an index selects: bits 0-5 the register, bits 6-7 the index offset, which is 2 (80h-BFh) except on a
 * Mach32 that was set up otherwise. Anything else gives 00h, outside of the registers. */
static uint8_t ATI_ExtIndex(void) {
	const uint8_t i = ati_state.index;
	if ((i >> 6u) != (ati_state.ext_offset & 3u)) return 0x00;
	return (uint8_t)(0x80u | (i & 0x3Fu));
}

Bitu ATIExtData_Read(Bitu /*port*/, Bitu /*len*/) {
	const uint8_t idx = ATI_ExtIndex();

	if (idx < 0x80u || idx > 0xBFu) {
		LOG(LOG_VGAMISC,LOG_NORMAL)("ATI: read from unknown extended register index %02x",idx);
		return 0xFF;
	}

	uint8_t r = ATIReg(idx);
	if (idx == 0xB7) r = (r & ~0x08u) | (ati_state.eeprom.out ? 0x08u : 0x00u); /* bit 3: EEPROM data out */
	if (idx == 0xAA) { /* bits 0-3: chip revision (28800-5 and later) */
		if (atiCard == ATI_VGAWonderXL) r = (r & 0xF0u) | 0x05u;
		else if (atiCard == ATI_VGAWonderXL24) r = (r & 0xF0u) | 0x06u;
	}

	return r;
}

void ATIExtData_Write(Bitu /*port*/, Bitu val, Bitu /*len*/) {
	const uint8_t idx = ATI_ExtIndex();

	if (idx < 0x80u || idx > 0xBFu) {
		LOG(LOG_VGAMISC,LOG_NORMAL)("ATI: write to unknown extended register index %02x val %02x",idx,(unsigned int)val);
		return;
	}

	const uint8_t old = ATIReg(idx);
	ATIReg(idx) = (uint8_t)val;

	if (ati_ega_only) {
		if (idx == 0xB3) ATI_EEPROM_Write((uint8_t)val);
		return;
	}

	switch (idx) {
		case 0xB0:
			ATI_UpdateDisplayStart();
			if ((old ^ val) & 0x3Fu) { VGA_DetermineMode(); VGA_StartResize(); }
			if ((old ^ val) & 0x18u) VGA_SetupHandlers(); /* memory organization, see ATI_MemoryMisconfigured */
			break;
		case 0xB2:
			ATI_UpdateBank();
			if (!ati28800 && ((old ^ val) & 0x41u)) VGA_StartResize(); /* 18800 clock select, interlace */
			break;
		case 0xA3:
			if (ati28800) ATI_UpdateDisplayStart();
			break;
		case 0xAE: /* Mach32: page bits 4-5 */
			if (atiCard == ATI_Mach32) ATI_UpdateBank();
			break;
		case 0xA4:
		case 0xA5:
			if (ati28800 && old != val) ATI_UpdateROMPages();
			break;
		case 0xBE:
			if (ati28800) {
				ATI_UpdateBank();
				if ((old ^ val) & 0x12u) VGA_StartResize(); /* clock select, interlace */
			}
			break;
		case 0xB9:
			if (ati28800 && ((old ^ val) & 0x02u)) VGA_StartResize(); /* clock select */
			break;
		case 0xBD:
			if ((old ^ val) & 0x04u) ATI_UpdateBank(); /* 128KB window */
			break;
		case 0xB3:
			ATI_EEPROM_Write((uint8_t)val);
			if (ati28800 && ((old ^ val) & 0x40u)) { VGA_DetermineMode(); VGA_StartResize(); }
			break;
		case 0xB6:
			if ((old ^ val) & ((atiCard == ATI_Mach32) ? 0x19u : 0x18u)) { VGA_DetermineMode(); VGA_StartResize(); }
			break;
		case 0xB1:
		case 0xB8:
			if (old != val) VGA_StartResize();
			break;
		case 0xAD:
			if (atiCard == ATI_VGAWonderXL24 && ((old ^ val) & 0x0Fu)) VGA_StartResize();
			if (atiCard == ATI_Mach32) ATI_UpdateDisplayStart(); /* start and cursor address bits 18-19 */
			break;
		default:
			break;
	}
}

/*----------------------------------------------------------------------------------------------------*/
/* INT 10h (DOSBox-X's own VGA BIOS) */

/* Register values of the ATI VGA Wonder V3 BIOS for its extended modes (multisync monitor) */
struct ATIModeRegs {
	uint8_t		mode;
	uint8_t		cols,rows,cheight;      /* BIOS data area */
	uint16_t	buffer_size;
	uint8_t		misc;
	uint8_t		seq[4];                 /* 1-4 */
	uint8_t		crtc[25];
	uint8_t		gfx[9];
	uint8_t		attr10;
	uint8_t		b0,b1,b2,b3,b5,b6,b8;   /* ATI extended registers */
};

static const ATIModeRegs ati_mode_regs[] = {
	{ 0x23, 132,25,14, 0x2000, 0xE7, {0x01,0x03,0x00,0x02},
	  {0x9e,0x83,0x85,0x9b,0x91,0x02,0x6d,0x1f,0x00,0x4d,0x0b,0x0c,0x00,0x00,0x00,0x00,0x63,0x89,0x5f,0x42,0x1f,0x62,0x6c,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff}, 0x08, 0x00,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x33, 132,44, 8, 0x4000, 0xE7, {0x01,0x03,0x00,0x02},
	  {0x9e,0x83,0x85,0x9b,0x91,0x02,0x6d,0x1f,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0x63,0x89,0x5f,0x42,0x1f,0x62,0x6c,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff}, 0x08, 0x00,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x27, 132,25,14, 0x2000, 0xE6, {0x01,0x03,0x00,0x02},
	  {0x9e,0x83,0x85,0x9b,0x91,0x02,0x6d,0x1f,0x00,0x4d,0x0b,0x0c,0x00,0x00,0x00,0x00,0x63,0x89,0x5f,0x42,0x1f,0x62,0x6c,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0a,0x00,0xff}, 0x0A, 0x00,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x37, 132,44, 8, 0x4000, 0xE6, {0x01,0x03,0x00,0x03},
	  {0x9e,0x83,0x85,0x9b,0x91,0x02,0x6d,0x1f,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0x63,0x89,0x5f,0x42,0x1f,0x62,0x6c,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0a,0x00,0xff}, 0x0E, 0x00,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x5B,  80,30,16, 0x2000, 0xE3, {0x01,0x03,0x00,0x02},
	  {0x5f,0x4f,0x50,0x82,0x57,0x82,0x08,0x3e,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0xea,0x8f,0xdf,0x28,0x00,0xe7,0x04,0xa3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff}, 0x08, 0x00,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x54, 100,42,14, 0xFA00, 0xEF, {0x01,0x0f,0x00,0x06},
	  {0x7a,0x63,0x65,0x9d,0x69,0x92,0x38,0x1f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x2d,0x8e,0x2c,0x32,0x0f,0x30,0x34,0xe7,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x00,0x00,0x40,0x40,0x00,0x01,0x00 },
	{ 0x61,  80,25,16, 0x0000, 0x63, {0x01,0x0f,0x00,0x0a},
	  {0x5f,0x4f,0x50,0x82,0x55,0x81,0xbf,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x50,0x1f,0x96,0xb9,0xe3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x26,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x62,  80,30,16, 0x0000, 0xE3, {0x01,0x0f,0x00,0x0a},
	  {0x5f,0x4f,0x50,0x82,0x55,0x81,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x28,0x00,0xe7,0x04,0xe3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x41, 0x30,0x00,0x00,0x00,0x00,0x01,0x40 },
	{ 0x63, 100,42,14, 0x0000, 0xEF, {0x01,0x0f,0x00,0x0a},
	  {0x7a,0x63,0x65,0x9d,0x69,0x92,0x38,0x1f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x2d,0x8e,0x2c,0x32,0x0f,0x30,0x34,0xe7,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x41, 0x38,0x00,0x40,0x00,0x00,0x01,0x00 },
	{ 0x65, 128,48,16, 0x0000, 0xEF, {0x01,0x0f,0x00,0x1a},
	  {0x4a,0x3f,0x40,0x8c,0x44,0x00,0x32,0xff,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x8f,0x00,0x20,0x0f,0x05,0x2d,0xe3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x41, 0x30,0x40,0x01,0x00,0x80,0x19,0x00 },
	{ 0x67, 128,48,16, 0x0000, 0xEF, {0x01,0x0f,0x00,0x06},
	  {0x4a,0x3f,0x40,0x8c,0x44,0x00,0x32,0xff,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x8f,0x00,0x20,0x0f,0x05,0x2d,0xe3,0xff},
	  {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x00,0x40,0x01,0x00,0x00,0x09,0x00 },
};

static const ATIModeRegs *ATI_FindModeRegs(Bitu mode) {
	for (size_t i=0;i < sizeof(ati_mode_regs)/sizeof(ati_mode_regs[0]);i++) {
		if (ati_mode_regs[i].mode == mode) return &ati_mode_regs[i];
	}
	return NULL;
}

/* A mode as programmed on this card: the 18800 values above, converted for the 28800 */
struct ATIModeSet {
	ATIModeRegs	r;
	uint8_t		b9,be;
};

/* Register values of the ATI VGA Wonder XL BIOS (28800-5) for its extended modes, used for all 28800 cards.
 * B0h without the XL memory size bits 3-4 (FinishSetMode_ATI sets the memory size bits of the card). The
 * 132x25 text modes 23h/27h have an 8x16 font and 400 lines here (8x14 and 350 lines on the 18800), see
 * INT10_ATI28800_ModeList(). */
static const ATIModeSet ati28800_mode_regs[] = {
	{ { 0x23, 132,25,16, 0x2000, 0x63, {0x01,0x03,0x00,0x02},
	    {0x9a,0x83,0x86,0x9b,0x89,0x18,0xbf,0x1f,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x42,0x1f,0x96,0xb9,0xa3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff}, 0x08, 0x00,0x00,0x00,0x00,0x08,0x00,0x00 }, 0x3b,0x20 },
	{ { 0x27, 132,25,16, 0x2000, 0x62, {0x01,0x03,0x00,0x02},
	    {0x9a,0x83,0x86,0x9b,0x89,0x18,0xbf,0x1f,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x42,0x0f,0x96,0xb9,0xa3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x10,0x0a,0x00,0xff}, 0x0A, 0x00,0x00,0x00,0x00,0x08,0x00,0x00 }, 0x3b,0x20 },
	{ { 0x33, 132,44, 8, 0x4000, 0xA3, {0x01,0x03,0x00,0x02},
	    {0x9a,0x83,0x86,0x9b,0x89,0x18,0xbf,0x1f,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0x83,0x85,0x5f,0x42,0x1f,0x63,0xba,0xa3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff}, 0x08, 0x00,0x00,0x00,0x00,0x08,0x00,0x00 }, 0x3b,0x20 },
	{ { 0x37, 132,44, 8, 0x4000, 0xA2, {0x01,0x03,0x00,0x02},
	    {0x9a,0x83,0x86,0x9b,0x89,0x18,0xbf,0x1f,0x00,0x47,0x06,0x07,0x00,0x00,0x00,0x00,0x83,0x85,0x5f,0x42,0x07,0x63,0xba,0xa3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x10,0x0a,0x00,0xff}, 0x0E, 0x00,0x00,0x00,0x00,0x08,0x00,0x00 }, 0x3b,0x20 },
	{ { 0x5B,  80,30,16, 0x2000, 0xE3, {0x01,0x03,0x00,0x02},
	    {0x5f,0x4f,0x50,0x82,0x57,0x82,0x08,0x3e,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0xea,0x8f,0xdf,0x28,0x00,0xe7,0x04,0xa3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x10,0x0e,0x00,0xff}, 0x08, 0x00,0x00,0x00,0x00,0x08,0x00,0x40 }, 0x3b,0x30 },

	{ { 0x54, 100,42,14, 0x0000, 0x23, {0x01,0x0f,0x00,0x16},
	    {0x7f,0x63,0x65,0x9d,0x6b,0x9c,0x38,0x1f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x2c,0x8e,0x2b,0x32,0x0f,0x32,0x34,0xe7,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x01,0x00,0x00,0x00,0x08,0x00,0x00 }, 0x3b,0x20 },
	{ { 0x55, 128,48,16, 0x0000, 0x2F, {0x01,0x0f,0x00,0x06},
	    {0x4a,0x3f,0x40,0x8c,0x43,0x0e,0x32,0xfd,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x8f,0xff,0x20,0x0f,0x05,0x2d,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x00,0x40,0x00,0x40,0x88,0x19,0x00 }, 0x3b,0x3a },
	{ { 0x61,  80,25,16, 0x0000, 0x63, {0x01,0x0f,0x00,0x0a},
	    {0x5f,0x4f,0x50,0x82,0x54,0x80,0xbf,0x1f,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x28,0x1f,0x96,0xb9,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x20,0x00,0x00,0x00,0x08,0x04,0x40 }, 0x3b,0x30 },
	{ { 0x62,  80,30,16, 0x0000, 0xE3, {0x01,0x0f,0x00,0x0a},
	    {0x5f,0x4f,0x50,0x82,0x54,0x80,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x28,0x00,0xe7,0x04,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x20,0x00,0x00,0x00,0x08,0x04,0x40 }, 0x3b,0x30 },
	{ { 0x63, 100,42,14, 0x0000, 0x23, {0x01,0x0f,0x00,0x1a},
	    {0x7f,0x63,0x65,0x9d,0x6b,0x9c,0x38,0x1f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x2c,0x8e,0x2b,0x32,0x0f,0x32,0x34,0xe7,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x21,0x00,0x00,0x00,0x08,0x04,0x00 }, 0x3b,0x20 },
	{ { 0x64, 128,48,16, 0x0000, 0x2F, {0x01,0x0f,0x00,0x0a},
	    {0x99,0x7f,0x81,0x8c,0x85,0x1b,0x32,0xfd,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x8f,0xff,0x40,0x0f,0x05,0x2d,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x20,0x40,0x00,0x00,0x08,0x05,0x00 }, 0x3b,0x32 },
	{ { 0x65, 128,48,16, 0x0000, 0x2F, {0x01,0x0f,0x00,0x0a},
	    {0x4a,0x3f,0x40,0x8c,0x43,0x0e,0x32,0xfd,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x8f,0xff,0x20,0x0f,0x05,0x2d,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x20,0x40,0x00,0x00,0x88,0x1c,0x00 }, 0x3b,0x32 },
	{ { 0x67, 128,48,16, 0x0000, 0x2F, {0x01,0x0f,0x00,0x06},
	    {0x4a,0x3f,0x40,0x8c,0x43,0x0e,0x32,0xfd,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x8f,0xff,0x20,0x0f,0x05,0x2d,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x00,0x40,0x00,0x00,0x08,0x08,0x00 }, 0x3b,0x32 },
	{ { 0x72,  80,30,16, 0x0000, 0xE3, {0x01,0x0f,0x00,0x1a},
	    {0xc3,0x9f,0xa2,0x86,0xa6,0x1d,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x50,0x00,0xe7,0x04,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x21,0x00,0x00,0x00,0x08,0x05,0x00 }, 0x3b,0x30 },
	/* VGA Wonder XL24 BIOS (P/N 112-14318-102): 800x600 32K colors and 640x480 16M colors, with index ADh = 49h
	 * (horizontal total bit 8), see FinishSetMode_ATI */
	{ { 0x73, 100,42,14, 0x0000, 0x2B, {0x01,0x0f,0x00,0x1a},
	    {0x05,0xc7,0xc9,0x86,0xcf,0x02,0x37,0x1f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x2d,0x8e,0x2b,0x64,0x0f,0x32,0x34,0xe7,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x21,0x00,0x00,0x00,0x08,0x05,0x00 }, 0x3b,0x20 },
	{ { 0x75,  80,30,16, 0x0000, 0xEB, {0x01,0x0f,0x00,0x1a},
	    {0x25,0xef,0xf5,0x83,0xf9,0x98,0x0b,0x3e,0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0xea,0x8c,0xdf,0x80,0x00,0xe7,0x04,0xe3,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x21,0x00,0x00,0x00,0x08,0x05,0x00 }, 0x3b,0x20 },
	{ { 0x6A, 100,42,14, 0x0000, 0x23, {0x01,0x0f,0x00,0x16},
	    {0x7f,0x63,0x65,0x9d,0x6b,0x9c,0x38,0x1f,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x2c,0x8e,0x2b,0x32,0x0f,0x32,0x34,0xe7,0xff},
	    {0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0f,0xff}, 0x01, 0x01,0x00,0x00,0x00,0x08,0x00,0x00 }, 0x3b,0x20 },

};

/* all extended modes, in the order of the ROM mode tables */
static const uint8_t ati_ext_modes[] = { 0x23,0x27,0x33,0x37,0x54,0x55,0x5B,0x61,0x62,0x63,0x64,0x65,0x67,0x6A,0x72,0x73,0x75 };

static bool ATI_GetModeSet(Bitu mode,ATIModeSet &ms) {
	if (ati28800) {
		for (size_t i=0;i < sizeof(ati28800_mode_regs)/sizeof(ati28800_mode_regs[0]);i++) {
			if (ati28800_mode_regs[i].r.mode == mode) {
				ms = ati28800_mode_regs[i];
				return true;
			}
		}
		return false;
	}

	const ATIModeRegs *m = ATI_FindModeRegs(mode);
	if (m == NULL) return false;

	ms.r = *m;
	ms.b9 = 0x38;
	ms.be = 0x00;
	return true;
}

/* Mach32: ATI's BIOS copies EEPROM word 7 bits 0-2 (the 640x480 refresh rates) to BAh bits 0-2 at POST, and with BAh
 * bit 0 set it programs modes 11h, 12h and 62h at 72Hz: its mode table (INT 10h AX=12xxh BX=5506h) has these CRTC
 * values, 3C2h clock 1 and sequencer 4 bits 6-7 set (Mach32 PCI BIOS, tables at the video parameter table + A00h, A40h
 * and A80h). ATI's INSTALL sets BAh bit 0 itself for the "72 Hz" choice before it runs SCRN_ADJ, which takes the CRTC
 * values from the mode table. What BAh bits 1-2 select is not known. */
static const uint8_t ati_mach32_72hz_crtc[][2] = {
	{0x00,0x65},{0x03,0x88},{0x04,0x55},{0x05,0x9a},{0x06,0x06},{0x10,0xe8},{0x11,0x8b},{0x16,0x01}
};

/* Mach32 8-dot text modes (CGA emulation), ATI's Mach32 PCI BIOS video parameter table entries 9, 0Ah and 8 */
struct ATICGAText {
	uint8_t		misc,seq1;
	uint8_t		crtc[25];
	uint8_t		attr10;
};

static const ATICGAText ati_cga_text[3] = {
	{ 0x63, 0x09, {0x2d,0x27,0x28,0x90,0x2b,0xa0,0xbf,0x1f,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x14,0x1f,0x96,0xb9,0xa3,0xff}, 0x08 },
	{ 0x63, 0x01, {0x60,0x4f,0x50,0x82,0x56,0x82,0xbf,0x1f,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x28,0x1f,0x96,0xb9,0xa3,0xff}, 0x08 },
	{ 0x62, 0x01, {0x5f,0x4f,0x50,0x82,0x55,0x81,0xbf,0x1f,0x00,0x4f,0x0d,0x0e,0x00,0x00,0x00,0x00,0x9c,0x8e,0x8f,0x28,0x0f,0x96,0xb9,0xa3,0xff}, 0x0a }
};

static bool ATI_Mach32_72Hz(Bitu mode) {
	return atiCard == ATI_Mach32 && (ATIReg(0xBA) & 0x01u) && (mode == 0x11 || mode == 0x12 || mode == 0x62);
}

uint16_t ATI_EEPROM_GetWord(unsigned int addr);

void ATI_Mach32_POST(void) {
	ATIReg(0xBA) = (uint8_t)((ATIReg(0xBA) & 0xF8u) | (ATI_EEPROM_GetWord(7) & 0x07u));
}

/* B0h memory size bits on the 28800: 28800-2 (VGA Wonder+) bit 4 = 512KB, 28800-4 and later (VGA Wonder XL)
 * bits 3-4 = 0: 256KB, 1: 1MB, 2: 512KB */
static uint8_t ATI_MemBits(void) {
	if (!ati28800) return 0x00;
	if (vga.mem.memsize >= (1024*1024)) return (atiCard == ATI_VGAWonderPlus) ? 0x10 : 0x08;
	if (vga.mem.memsize >= (512*1024)) return 0x10;
	return 0x00;
}

static void ATI_WriteExt(uint8_t idx,uint8_t val) {
	IO_Write(0x1CE,idx);
	IO_Write(0x1CF,val);
}

void FinishSetMode_ATI(Bitu crtc_base, VGA_ModeExtraData* modeData) {
	ATIModeSet ms;
	const ATIModeRegs *m = ATI_GetModeSet(modeData->modeNo,ms) ? &ms.r : NULL;
	/* 28800: B0h bits 3-4 are the memory size */
	const uint8_t b0mem = ATI_MemBits();

	if (m != NULL) {
		/* Program the mode the way the ATI BIOS does: its timings, clock and memory organization */
		IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x01); /* synchronous reset */
		IO_Write(0x3C2,m->misc);
		for (unsigned int i=0;i < 4;i++) { IO_Write(0x3C4,i+1u); IO_Write(0x3C5,m->seq[i]); }
		IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x03);

		IO_Write(crtc_base,0x11); IO_Write(crtc_base+1u,IO_Read(crtc_base+1u) & 0x7Fu); /* unlock */
		for (unsigned int i=0;i < 25;i++) { IO_Write(crtc_base,i); IO_Write(crtc_base+1u,m->crtc[i]); }
		for (unsigned int i=0;i < 9;i++) { IO_Write(0x3CE,i); IO_Write(0x3CF,m->gfx[i]); }

		IO_Read(crtc_base+6u);
		IO_Write(0x3C0,0x10); IO_Write(0x3C0,m->attr10);
		IO_Write(0x3C0,0x20);

		ATI_WriteExt(0xB0,m->b0 | b0mem);
		ATI_WriteExt(0xB1,m->b1);
		ATI_WriteExt(0xB2,m->b2);
		ATI_WriteExt(0xB3,m->b3);
		ATI_WriteExt(0xB5,m->b5);
		ATI_WriteExt(0xB6,m->b6);
		ATI_WriteExt(0xB8,m->b8);
		if (ati28800) {
			ATI_WriteExt(0xB9,ms.b9);
			ATI_WriteExt(0xBE,(atiCard == ATI_Mach32) ? (uint8_t)(ms.be ^ 0x10u) : ms.be); /* the same clock, see GetClock_ATI */
		}
	}
	else {
		/* standard VGA mode: the base clocks are 50.175/56.644MHz (18800) or 50.35/56.64MHz (28800)
		 * divided by 2 */
		ATI_WriteExt(0xB0,b0mem);
		ATI_WriteExt(0xB1,(atiCard == ATI_Mach32) ? (uint8_t)(ATIReg(0xB1) & 0x05u) : 0x00); /* ATI's BIOS keeps bits 0 and 2 */
		ATI_WriteExt(0xB2,0x00);
		ATI_WriteExt(0xB3,0x00);
		ATI_WriteExt(0xB5,0x00);
		ATI_WriteExt(0xB6,0x01);
		ATI_WriteExt(0xB8,0x40);
		if (ati28800) {
			ATI_WriteExt(0xB9,0x3A);
			ATI_WriteExt(0xBE,(atiCard == ATI_Mach32) ? 0x00 : 0x10);
		}
	}

	/* Mach32: B1h bit 2 selects 8-dot text modes (ATI's INSTALL current mode "CGA": 04h, "MDA 640x400": 05h), as ATI's
	 * Mach32 BIOS takes its video parameter table entries 9 (modes 0/1), 0Ah (2/3) and 8 (7) then: 400 lines, the 25MHz
	 * clock, no line graphics. Its table lookup (1085h) checks bit 0 first for modes 0-3 (EGA emulation) and bit 2 first
	 * for mode 7 (10E2h), and ignores the 200/350/400 line choice there. */
	const uint8_t b1emu = (uint8_t)(ATIReg(0xB1) & 0x05u);
	if (atiCard == ATI_Mach32 && CurMode->cheight == 16 &&
		((modeData->modeNo <= 3 && b1emu == 0x04u) || (modeData->modeNo == 7 && (b1emu & 0x04u)))) {
		const ATICGAText &c = ati_cga_text[modeData->modeNo == 7 ? 2 : (modeData->modeNo >> 1u)];
		IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x01); /* synchronous reset */
		IO_Write(0x3C2,c.misc);
		IO_Write(0x3C4,0x01); IO_Write(0x3C5,c.seq1);
		modeData->seq1 = c.seq1;
		IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x03);
		IO_Write(crtc_base,0x11); IO_Write(crtc_base+1u,IO_Read(crtc_base+1u) & 0x7Fu); /* unlock */
		for (unsigned int i=0;i < 25;i++) { IO_Write(crtc_base,i); IO_Write(crtc_base+1u,c.crtc[i]); }
		IO_Read(crtc_base+6u);
		IO_Write(0x3C0,0x10); IO_Write(0x3C0,c.attr10);
		IO_Write(0x3C0,0x13); IO_Write(0x3C0,0x00);
		IO_Write(0x3C0,0x20);
	}

	/* Mach32: 640x480 at 72Hz instead of 60Hz, as ATI's Mach32 BIOS sets modes 11h, 12h and 62h with BAh bit 0 */
	if (ATI_Mach32_72Hz(modeData->modeNo)) {
		IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x01); /* synchronous reset */
		IO_Write(0x3C2,(uint8_t)((IO_Read(0x3CC) & ~0x0Cu) | 0x04u));
		IO_Write(0x3C4,0x00); IO_Write(0x3C5,0x03);
		IO_Write(crtc_base,0x11); IO_Write(crtc_base+1u,IO_Read(crtc_base+1u) & 0x7Fu); /* unlock */
		for (size_t i=0;i < sizeof(ati_mach32_72hz_crtc)/sizeof(ati_mach32_72hz_crtc[0]);i++) {
			IO_Write(crtc_base,ati_mach32_72hz_crtc[i][0]);
			IO_Write(crtc_base+1u,ati_mach32_72hz_crtc[i][1]);
		}
		ATI_WriteExt(0xB8,(uint8_t)(ATIReg(0xB8) & 0x3Fu)); /* clock divider 1 */
		ATI_WriteExt(0xB9,(uint8_t)(ATIReg(0xB9) & ~0x02u));
		ATI_WriteExt(0xBE,(uint8_t)(ATIReg(0xBE) | 0x10u)); /* 18811-1 clock 9: 32MHz */
	}

	/* Sierra HiColor DAC: 15-bit color with two clocks per pixel in mode 72h (640x480 32K colors), off otherwise */
	if (ati_sierra_dac) {
		ati_dac_cmd = (modeData->modeNo == 0x72) ? 0x80 : 0x00;
		ati_dac_cmdmode = 0;
	}
	/* XL24: the DAC command as the XL24 BIOS sets it, and index ADh (extended horizontal bits for 73h/75h)
	 * and A6h bit 0 like that BIOS */
	if (ati_xl24_dac) {
		const Bitu mn = modeData->modeNo;
		const bool ext = (mn == 0x73 || mn == 0x75);
		ati_dac_cmd = (mn == 0x75) ? 0xF0 : ((mn == 0x72 || mn == 0x73) ? 0xA0 : 0x00);
		ATI_WriteExt(0xAD,(uint8_t)((ATIReg(0xAD) & 0xF0u) | (ext ? 0x09u : 0x00u)));
		ATI_WriteExt(0xA6,(uint8_t)((ATIReg(0xA6) & 0xFEu) | (ext ? 0x01u : 0x00u)));
	}

	VGA_DetermineMode();
	VGA_SetupHandlers();
	VGA_StartResize();
}

bool AcceptsMode_ATI(Bitu mode) {
	if (!ati28800 && (mode == 0x55 || mode == 0x64 || mode == 0x6A)) return false; /* 28800 modes */
	if (!ati_sierra_dac && !ati_xl24_dac && mode == 0x72) return false; /* VGA Wonder XL/XL24 HiColor DAC */
	if (!ati_xl24_dac && (mode == 0x73 || mode == 0x75)) return false; /* VGA Wonder XL24 DAC */
	return VideoModeMemSize(mode) <= vga.mem.memsize;
}

/* ROM copies of the extended mode parameter tables, in the format of the VGA video parameter table, returned
 * by INT 10h AX=12xxh BX=5506h (get mode table) */
static RealPt ati_mode_tables = 0;

Bitu ATI_WriteModeTables(PhysPt base,RealPt rbase,RealPt vpt) {
	const size_t count = sizeof(ati_ext_modes);

	ati_mode_tables = rbase;
	for (size_t i=0;i < count;i++) {
		ATIModeSet ms;
		if (!ATI_GetModeSet(ati_ext_modes[i],ms)) continue; /* 28800 modes on the 18800 */
		const ATIModeRegs &m = ms.r;
		const PhysPt t = base + (PhysPt)(i * 0x40u);
		static const uint8_t palette16[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f};

		for (unsigned int j=0;j < 0x40;j++) phys_writeb(t+j,0);
		phys_writeb(t+0x00,m.cols);
		phys_writeb(t+0x01,(uint8_t)(m.rows-1u));
		phys_writeb(t+0x02,m.cheight);
		phys_writew(t+0x03,m.buffer_size);
		for (unsigned int j=0;j < 4;j++) phys_writeb(t+0x05+j,m.seq[j]);
		phys_writeb(t+0x09,m.misc);
		for (unsigned int j=0;j < 25;j++) phys_writeb(t+0x0A+j,m.crtc[j]);
		static const uint8_t palettemono[16] = {0x00,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x10,0x18,0x18,0x18,0x18,0x18,0x18,0x18};
		const uint8_t *pal;
		if (!(m.misc & 1u)) pal = palettemono;                                     /* 27h, 37h */
		else if ((m.b0 & (ati28800 ? 0x20u : 0x26u)) || (m.b6 & 0x18u) == 0x08u) pal = NULL; /* identity: 256-color, 65h, 67h */
		else pal = palette16;
		for (unsigned int j=0;j < 16;j++) phys_writeb(t+0x23+j,pal ? pal[j] : (uint8_t)j);
		phys_writeb(t+0x33,m.attr10);
		phys_writeb(t+0x34,0x00);
		phys_writeb(t+0x35,0x0F);
		phys_writeb(t+0x36,0x00);
		for (unsigned int j=0;j < 9;j++) phys_writeb(t+0x37+j,m.gfx[j]);
	}

	if (atiCard != ATI_Mach32) return (Bitu)(count * 0x40u);

	/* Mach32: the 72Hz tables of modes 11h, 12h and 62h (see ATI_Mach32_72Hz) */
	static const uint8_t modes72[3] = { 0x11,0x12,0x62 };
	for (size_t i=0;i < 3;i++) {
		const PhysPt t = base + (PhysPt)((count + i) * 0x40u);
		PhysPt src = 0;
		if (modes72[i] == 0x62) {
			for (size_t j=0;j < count;j++) if (ati_ext_modes[j] == 0x62) src = base + (PhysPt)(j * 0x40u);
		}
		else if (vpt != 0) {
			src = Real2Phys(vpt) + (PhysPt)((modes72[i] - 0x11u + 0x1Au) * 0x40u); /* VGA parameter table entries 1Ah, 1Bh */
		}
		for (unsigned int j=0;j < 0x40;j++) phys_writeb(t+j,src ? phys_readb(src+j) : 0);
		phys_writeb(t+0x08,(uint8_t)(phys_readb(t+0x08) | 0xC0u));
		phys_writeb(t+0x09,(uint8_t)((phys_readb(t+0x09) & ~0x0Cu) | 0x04u));
		for (size_t j=0;j < sizeof(ati_mach32_72hz_crtc)/sizeof(ati_mach32_72hz_crtc[0]);j++)
			phys_writeb(t+0x0A+ati_mach32_72hz_crtc[j][0],ati_mach32_72hz_crtc[j][1]);
	}
	return (Bitu)((count + 3u) * 0x40u);
}

RealPt ATI_GetModeTable(Bitu mode) {
	ATIModeSet ms;
	if (ati_mode_tables != 0 && ATI_Mach32_72Hz(mode))
		return RealMake(RealSeg(ati_mode_tables),(uint16_t)(RealOff(ati_mode_tables) +
			(sizeof(ati_ext_modes) + (mode == 0x11 ? 0u : (mode == 0x12 ? 1u : 2u))) * 0x40u));
	if (ati_mode_tables == 0 || !ATI_GetModeSet(mode,ms)) return 0;
	for (size_t i=0;i < sizeof(ati_ext_modes);i++) {
		if (ati_ext_modes[i] == mode)
			return RealMake(RealSeg(ati_mode_tables),(uint16_t)(RealOff(ati_mode_tables) + i * 0x40u));
	}
	return 0;
}

/*----------------------------------------------------------------------------------------------------*/

/* the same setup as VINSTALL's in the Graphics Ultra's layout, the built-in timings for the Mach8 */
static void ATI_EEPROM_Mach8Defaults(void) {
	for (unsigned int i=0;i < 64;i++) ati_state.eeprom.data[i] = 0x0000;
	ati_state.eeprom.data[0] = 0x0008;
	ati_state.eeprom.data[1] = 0x5000;
	ati_state.eeprom.data[2] = 0x0910;
}

/* ATI 8514/Ultra next to a VGA from another maker: the EEPROM is on the 8514/Ultra, reached through 7AEEh and 62EEh only.
 * The contents are what ATI's INSTALL 4.00 for the 8514/Ultra saves with its factory defaults (Shift-F7, F10) for the ROM at
 * C600h, read back from "ati eeprom file". INSTALL reads words 0-1Eh and 31h-33h (041D:0244):
 *   words 0 and 1: four entries of an enable bit and a 7-bit ROM location in 2KB steps from C000h (bits 15/14-8, 7/6-0).
 *     INSTALL takes the card for new or unconfigured when none is enabled (041D:0CC7) and saves the ROM's location n in
 *     word 1 as 8000h | (n+1) << 8 | 80h | n, the value ATI's ROM writes to 52EEh. Word 1 follows the ROM here.
 *   word 2: bits 14-15, bits 8-13 the monitor (9 = "70Hz Non-interlaced 1024x768"), bit 3, bits 0-2.
 *   words 3-1Fh: the monitor's CRT timings, words 20h-2Dh its name (two characters per word, the second in the low byte). */
static const uint16_t ati_8514ultra_eeprom[46] = {
	0x0000, 0x8D8C, 0x090A, 0x1E18, 0x0E14, 0x3F3F, 0x2323, 0x0822,
	0x0601, 0x03D6, 0x05FF, 0x03BF, 0x0643, 0x0418, 0x162C, 0x8352,
	0x7F4F, 0xA663, 0xD1CF, 0x001E, 0x0004, 0x003F, 0x0023, 0x0006,
	0x04F8, 0x04AB, 0x0537, 0x000F, 0x006A, 0x0063, 0x0082, 0x0218,
	0x3730, 0x487A, 0x204E, 0x6F6E, 0x2D69, 0x6E74, 0x6572, 0x6C61,
	0x6365, 0x6420, 0x3130, 0x3234, 0x7837, 0x3638
};

void ATI_8514Ultra_EEPROMInit(void) {
	extern Bitu ati_8514ultra_rom;
	const uint16_t n = (uint16_t)((ati_8514ultra_rom >> 11u) & 0x7Fu);
	memset(&ati_state.eeprom,0,sizeof(ati_state.eeprom));
	for (unsigned int i=0;i < 128;i++) ati_state.eeprom.data[i] = 0xFFFF;
	for (unsigned int i=0;i < 64;i++) ati_state.eeprom.data[i] = 0x0000;
	for (unsigned int i=0;i < 46;i++) ati_state.eeprom.data[i] = ati_8514ultra_eeprom[i];
	ati_state.eeprom.data[1] = (uint16_t)(0x8080u | ((n + 1u) << 8u) | n);
	ATI_EEPROM_Load();
	ATI_EEPROM_Reset();
}

static void ATI_InitState(void) {
	memset(&ati_state,0,sizeof(ati_state));
	ati_state.ext_port = 0x1CE;
	ati_state.ext_offset = 2;

	/* EEPROM: erased, apart from the setup words below */
	for (unsigned int i=0;i < 128;i++) ati_state.eeprom.data[i] = 0xFFFF;
	if (atiCard == ATI_EGAVGAWonder) {
		/* EGA/VGA Wonder: set up for an EGA monitor (word 1 monitor type 0) and EGA emulation (word 2
		 * bits 12-15 = 1) with EGA switch setting 9, enhanced color display */
		ati_state.eeprom.data[8/*BIOS word 1*/] = 0x0000;
		ati_state.eeprom.data[4/*BIOS word 2*/] = 0x1900;
	}
	else if (atiCard == ATI_Mach8) {
		ATI_EEPROM_Mach8Defaults();
	}
	else if (atiCard == ATI_Mach32) {
		/* the Mach32 layout (see above), set up as DOSBox-X's own Mach32 POST does: VGA color with 8x16 text, monitor
		 * alias 2, a 4MB aperture on the first 4MB boundary above the memory, the built-in CRT timings */
		uint16_t *d = ati_state.eeprom.data;
		for (unsigned int i=0;i < 128;i++) d[i] = 0x0000;
		Bitu mb = ((MEM_TotalPages() * 4096u) + (4u << 20u) - 1u) >> 22u << 2u;
		if (mb < 4u) mb = 4u;
		if (mb > 124u) mb = 124u;
		const Bitu mem = vga.mem.memsize;
		const uint16_t memcode = (mem >= (4u << 20u)) ? 4u : ((mem >= (2u << 20u)) ? 3u : ((mem >= (1u << 20u)) ? 2u : 1u));
		d[0x00] = 0x0001;                       /* written once: configured */
		d[0x02] = 0x0910;                       /* VGA color, 400-line text */
		d[0x05] = 0x000A;                       /* ALIAS_ENA, monitor alias 2 */
		d[0x06] = (uint16_t)((mb << 4u) | 2u);  /* aperture location, 4MB */
		d[0x08] = 0x0008;                       /* 800x600 60Hz */
		d[0x09] = 0x0002;                       /* 1024x768 60Hz */
		/* VGA enabled, memory size, DAC type: the ATI68860 on the PCI card (the PCI bus and PCI VGA on, as
		 * PCI_AddSVGAMach32_Device decides later), the ATI68875 on the ISA card */
		extern bool pcibus_enable,enable_pci_vga;
		const uint16_t dac = (pcibus_enable && enable_pci_vga) ? 5u : 2u;
		d[0x7E] = (uint16_t)(0x4000u | (memcode << 11u) | (dac << 8u));
		/* checksum: the 16-bit sum of all 128 words is 0, as ATI's INSTALL 2.4 writes it. ATI's TEST.EXE ("BIOS
		 * Services EEPROM Test") checks the low byte. */
		uint16_t sum = 0;
		for (unsigned int i=0;i < 0x7Fu;i++) sum = (uint16_t)(sum + d[i]);
		d[0x7F] = (uint16_t)(0u - sum);
	}
	else {
		/* what ATI's VINSTALL 4.2 saves for the "MULTISYNC" monitor, see the EEPROM layout above */
		for (unsigned int i=0;i < 64;i++) ati_state.eeprom.data[i] = 0x0000;
		ati_state.eeprom.data[0/*BIOS word 0*/] = 0x0008;
		ati_state.eeprom.data[8/*BIOS word 1*/] = 0x5000;
		ati_state.eeprom.data[4/*BIOS word 2*/] = 0x0910;
		ati_state.eeprom.data[2/*BIOS word 4*/] = 0xFEF8;
	}
	ATI_EEPROM_Load();
	ATI_EEPROM_Reset();
}

/* EEPROM words for the Mach32 BIOS service 70h AH=2 (vga_mach8.cpp) */
uint16_t ATI_EEPROM_GetWord(unsigned int addr) {
	return ati_state.eeprom.data[addr & (ATI_EEPROM_Words() - 1u)];
}

void ATI_EEPROM_SetWord(unsigned int addr,uint16_t v) {
	ati_state.eeprom.data[addr & (ATI_EEPROM_Words() - 1u)] = v;
	ATI_EEPROM_Save();
}

static uint16_t ati_io_port = 0; /* where the handlers are */

static void ATI_RegisterIO(void) {
	if (ati_io_port != 0) {
		IO_FreeWriteHandler(ati_io_port,IO_MB,2);
		IO_FreeReadHandler(ati_io_port,IO_MB,2);
	}
	ati_io_port = ati_state.ext_port;
	IO_RegisterWriteHandler(ati_io_port,&ATIExtIndex_Write,IO_MB);
	IO_RegisterReadHandler(ati_io_port,&ATIExtIndex_Read,IO_MB);
	IO_RegisterWriteHandler(ati_io_port+1u,&ATIExtData_Write,IO_MB);
	IO_RegisterReadHandler(ati_io_port+1u,&ATIExtData_Read,IO_MB);
}

/* Mach32: 3CEh index 50h (I/O address bits 0-7) and 51h (bits 8-11 in bits 0-3, the index offset in bits 6-7) move
 * the extended registers (Mach32 register guide, chapter 6). Write only. The ATI BIOS writes CEh and 81h at POST,
 * which is where they are after a reset here. */
static uint8_t ati_gc50 = 0xCE,ati_gc51 = 0x81;

static void ATI_GfxWrite(Bitu reg,Bitu val,Bitu /*iolen*/) {
	if (reg == 0x50u) ati_gc50 = (uint8_t)val;
	else if (reg == 0x51u) ati_gc51 = (uint8_t)val;
	else {
		LOG(LOG_VGAMISC,LOG_NORMAL)("ATI: write to unknown graphics controller index %02x val %02x",(unsigned int)reg,(unsigned int)val);
		return;
	}
	const uint16_t port = (uint16_t)(ati_gc50 | ((ati_gc51 & 0x0Fu) << 8u));
	ati_state.ext_offset = (uint8_t)(ati_gc51 >> 6u);
	if (port != ati_state.ext_port && (port & 1u) == 0 && port != 0) { /* an even address, the data port follows */
		ati_state.ext_port = port;
		ATI_RegisterIO();
	}
}

static Bitu ATI_GfxRead(Bitu reg,Bitu /*iolen*/) {
	LOG(LOG_VGAMISC,LOG_NORMAL)("ATI: read from unknown graphics controller index %02x",(unsigned int)reg);
	return 0xFF;
}

/* machine=svga_ati_egavgawonder without the ATI ROM BIOS: DOSBox-X's EGA emulation, plus the extended
 * registers with the values the ATI BIOS leaves in them in EGA emulation (EGA monitor, EGA I/O and
 * register compatibility, EGA switch setting 9). They only hold values here. */
void SVGA_Setup_ATI_EGA(void) {
	ati_ega_only = true;
	ati28800 = false;
	ATI_InitState();
	ATIReg(0xB1) = 0x03;
	ATIReg(0xB2) = 0x60;
	ATIReg(0xB6) = 0x21;
	ATIReg(0xB8) = 0x80;
	ATIReg(0xB9) = 0x38;
	ATIReg(0xBA) = 0x0F;
	ATIReg(0xBB) = 0x10 | ((vga.mem.memsize >= (512*1024)) ? 0x20 : 0x00); /* EGA monitor, memory size */
	ATIReg(0xBD) = 0x90;
	ATI_RegisterIO();
}

void INT10_ATI28800_ModeList(bool is28800);

void SVGA_Setup_ATI(void) {
	ati_ega_only = false;
	/* the ATI Graphics Ultra (Mach8) has a 28800-4 for its VGA */
	ati28800 = (atiCard == ATI_VGAWonderPlus || atiCard == ATI_VGAWonderXL || atiCard == ATI_VGAWonderXL24 || atiCard == ATI_Mach8 ||
		atiCard == ATI_Mach32/*its VGA is 28800 compatible*/);

	INT10_ATI28800_ModeList(ati28800);

	/* 18800 and 28800-2: 256KB or 512KB. VGA Wonder XL (28800-5/6): up to 1MB */
	const bool xl = (atiCard == ATI_VGAWonderXL || atiCard == ATI_VGAWonderXL24);
	if (vga.mem.memsize == 0)
		vga.mem.memsize = xl ? (1024*1024) : (512*1024);

	if (atiCard == ATI_Mach32) {
		/* Mach32: 1MB to 4MB shared by the VGA and the accelerator, 1MB if not set */
		if (vga.mem.memsize >= (4096*1024)) vga.mem.memsize = (4096*1024);
		else if (vga.mem.memsize >= (2048*1024)) vga.mem.memsize = (2048*1024);
		else vga.mem.memsize = (1024*1024);
	}
	else if (xl && vga.mem.memsize >= (1024*1024))
		vga.mem.memsize = (1024*1024);
	else if (vga.mem.memsize >= (512*1024))
		vga.mem.memsize = (512*1024);
	else
		vga.mem.memsize = (256*1024);

	ATI_InitState();

	/* State after POST of the ATI BIOS, for DOSBox-X's own VGA BIOS */
	ATIReg(0xB6) = 0x01;
	ATIReg(0xB8) = 0x40;
	ATIReg(0xB9) = ati28800 ? 0x3A : 0x38;
	ATIReg(0xBA) = 0x0B;
	if (ati28800) {
		ATIReg(0xBE) = (atiCard == ATI_Mach32) ? 0x00 : 0x10; /* clock select bit, see GetClock_ATI */
		ATIReg(0xA4) = 0x54; /* ROM pages: the first 32KB */
		ATIReg(0xA5) = 0x76;
	}
	ATIReg(0xB0) = ATI_MemBits();
	if (ati28800)
		ATIReg(0xBB) = 0x05; /* multisync monitor (bit 4 is monitor type bit 4 on the 28800) */
	else
		ATIReg(0xBB) = 0x15 | ((vga.mem.memsize >= (512*1024)) ? 0x20 : 0x00); /* multisync monitor, memory size */
	ATIReg(0xBD) = 0x90;

	svga.determine_mode = &DetermineMode_ATI;
	svga.set_video_mode = &FinishSetMode_ATI;
	svga.get_clock = &GetClock_ATI;
	svga.set_clock = &SetClock_ATI;
	svga.accepts_mode = &AcceptsMode_ATI;
	if (atiCard == ATI_Mach32) {
		svga.write_p3cf = &ATI_GfxWrite;
		svga.read_p3cf = &ATI_GfxRead;
		svga.gfx_index8 = true; /* 50h and 51h */
	}

	extern bool vga_enable_3C6_ramdac;
	/* The VGA Wonder XL BIOS programs the Sierra command register (80h for mode 72h). The XL24 BIOS does not
	 * use the Sierra access, its DAC has the command register behind index B3h bits 2-3 (see ati_xl24_dac). */
	ati_sierra_dac = (atiCard == ATI_VGAWonderXL) && vga_enable_3C6_ramdac;
	ati_xl24_dac = (atiCard == ATI_VGAWonderXL24) && vga_enable_3C6_ramdac;
	ati_dac_cmd = 0;
	ati_dac_cmdmode = 0;
	if (ati_sierra_dac || ati_xl24_dac) svga.setup_dac = &SetupDAC_ATI;

	vga.max_svga_width = 1024;
	vga.max_svga_height = 768;

	ATI_RegisterIO();
}

// save state support
void POD_Save_VGA_ATI( std::ostream& stream )
{
	if (svgaCard != SVGA_ATI && !ati_ega_only) return; /* only an ATI save state carries this, so other save states keep their layout */
	WRITE_POD( &ati_state, ati_state );
}

void POD_Load_VGA_ATI( std::istream& stream )
{
	if (svgaCard != SVGA_ATI && !ati_ega_only) return;
	READ_POD( &ati_state, ati_state );
	if (ati_state.ext_port != ati_io_port) ATI_RegisterIO();
	ati_gc50 = (uint8_t)ati_state.ext_port;
	ati_gc51 = (uint8_t)(((ati_state.ext_port >> 8u) & 0x0Fu) | ((ati_state.ext_offset & 3u) << 6u));
}
