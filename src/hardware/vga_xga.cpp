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


#include <string.h>
#include <vector>
#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "vga.h"
#include <math.h>
#include <stdio.h>
#include "callback.h"
#include "cpu.h"		// for 0x3da delay
#include "mem.h"

/* do not issue CPU-side I/O here -- this code emulates functions that the GDC itself carries out, not on the CPU */
#include "cpu_io_is_forbidden.h"

#define S3_VALIDATE_VIRGE_PORTS

#ifdef S3_VALIDATE_VIRGE_PORTS
#include <assert.h>
#endif

#ifdef _MSC_VER
# define MIN(a,b) ((a) < (b) ? (a) : (b))
#else
# define MIN(a,b) std::min(a,b)
#endif

#define XGA_SCREEN_WIDTH	vga.s3.xga_screen_width
#define XGA_COLOR_MODE		vga.s3.xga_color_mode

#define XGA_SHOW_COMMAND_TRACE 0

struct XGAStatus {
	struct scissorreg {
		uint16_t x1, y1, x2, y2;
	} scissors;

	uint32_t readmask;
	uint32_t writemask;

	uint32_t forecolor;
	uint32_t backcolor;

	uint32_t color_compare;

	Bitu curcommand;

	uint16_t foremix;
	uint16_t backmix;

	uint16_t curx, cury;
	uint16_t curx2, cury2;
	uint16_t destx, desty;
	uint16_t destx2, desty2;

	uint16_t ErrTerm;
	uint16_t MIPcount;
	uint16_t MAPcount;

	uint16_t pix_cntl;
	uint16_t control1;
	uint16_t control2;
	uint16_t read_sel;

	struct XGA_WaitCmd {
		bool newline;
		bool wait;
		uint16_t cmd;
		uint16_t curx, cury, curdx, curdy;
		uint16_t x1, y1, x2, y2, sizex, sizey;
		uint32_t data; /* transient data passed by multiple calls */
		Bitu datasize;
		Bitu buswidth;
		bool bswap16; /* bit 12 of the CMD register (S3 86C928, Trio32/Trio64/Trio64V+): For any 16-bit word, swap hi/lo bytes (including both 16-bit words in 32-bit transfer) */
		/* Incremental S3 WAIT-YES line draw state.  PIX_TRANS may arrive
		 * over many separate I/O writes; unlike immediate lines these
		 * registers must survive between writes. */
		uint16_t line_remaining;
		int32_t line_error, line_axial, line_diagonal;
	} waitcmd;

	/* S3 Virge state */
	struct XGA_VirgeState {
		struct reggroup {
			uint32_t src_base;               /* +00D4 */
			uint32_t dst_base;               /* +00D8 */
			uint32_t right_clip;             /* +00DC [LO WORD] "position of last pixel to be drawn" which means left <= x <= right inclusive, right? */
			uint32_t left_clip;              /* +00DC [HI WORD] */
			uint32_t bottom_clip;            /* +00E0 [LO WORD] "position of last pixel to be drawn" which means top <= y <= bottom inclusive, right? */
			uint32_t top_clip;               /* +00E0 [HI WORD] */
			uint32_t src_stride;             /* +00E4 [LO WORD] */
			uint32_t dst_stride;             /* +00E4 [HI WORD] */
			uint64_t mono_pat;               /* +00E8, +00EC */
			uint32_t mono_pat_bgcolor;       /* +00F0 */
			uint32_t mono_pat_fgcolor;       /* +00F4 */
			uint32_t src_bgcolor;            /* +00F8 */
			uint32_t src_fgcolor;            /* +00FC */
			uint32_t command_set;            /* +0100 */
			uint32_t rect_width;             /* +0104 [LO WORD] */
			uint32_t rect_height;            /* +0104 [HI WORD] */
			uint32_t rect_src_x;             /* +0108 [LO WORD] */
			uint32_t rect_src_y;             /* +0108 [HI WORD] */
			uint32_t rect_dst_x;             /* +010C [LO WORD] */
			uint32_t rect_dst_y;             /* +010C [HI WORD] */
			int32_t  lindrawend0;            /* +016C [LO WORD] first pixel */
			int32_t  lindrawend1;            /* +016C [HI WORD] last pixel */
			int32_t  lindrawxdelta;          /* +0170 */
			int32_t  lindrawstartx;          /* +0174 */
			uint32_t lindrawstarty;          /* +0178 */
			uint32_t lindrawcounty;          /* +017C bit 31 is direction */
			int32_t  polyrdx;                /* +0168 polygon right edge X delta */
			int32_t  polyrxstart;            /* +016C polygon right edge X start */
			int32_t  polyldx;                /* +0170 polygon left edge X delta */
			int32_t  polylxstart;            /* +0174 polygon left edge X start */
			uint32_t polyystart;             /* +0178 polygon Y start */
			uint32_t polyycount;             /* +017C polygon Y count, bit 29 update left, bit 28 update right */
			int32_t  polyledge;              /* current left edge accumulator (S11.20) */
			int32_t  polyredge;              /* current right edge accumulator (S11.20) */

			void set__src_base(uint32_t val); /* +00D4 */
			void set__dst_base(uint32_t val); /* +00D8 */
			void set__src_dest_stride_00e4(uint32_t val); /* +00E4 */
			void set__mono_pat_dword(unsigned int idx,uint32_t val); /* +00E8, +00EC */
			void set__mono_pat_bgcolor(uint32_t val); /* +00F0 */
			void set__mono_pat_fgcolor(uint32_t val); /* +00F4 */
			void set__src_bgcolor(uint32_t val); /* +00F8 */
			void set__src_fgcolor(uint32_t val); /* +00FC */
			void set__command_set(uint32_t val); /* +0100 */
			void set__rect_width_height_0104(uint32_t val); /* +0104 */
			void set__rect_src_xy_0108(uint32_t val); /* +0108 */
			void set__rect_dst_xy_010c(uint32_t val); /* +010C */
			void set__left_right_clip_00dc(uint32_t val); /* +00DC */
			void set__top_bottom_clip_00e0(uint32_t val); /* +00E0 */
			void set__lindrawend_016c(uint32_t val); /* +016C */
			void set__lindrawxdelta_0170(uint32_t val); /* +0170 */
			void set__lindrawstartx_0174(uint32_t val); /* +0174 */
			void set__lindrawstartx_0178(uint32_t val); /* +0178 */
			void set__lindrawcounty_017c(uint32_t val); /* +017C */

			uint32_t command_execute_on_register; /* if command set bit 0 set, writing this register will execute command */
		};
		struct reggroup                  bitblt; /* 0xA400-0xA7FF */
		struct reggroup                  line2d; /* 0xA800-0xABFF */
		struct reggroup                  poly2d; /* 0xAC00-0xAFFF */

		/* ViRGE image transfer register */
		struct reggroup*                 imgxferport;
		void                             (*imgxferportfunc)(uint32_t val);

		/* BitBlt state */
		struct BitBltState {
			uint32_t                 startx;
			uint32_t                 starty;
			uint32_t                 stopy;
			uint32_t                 src_stride;
			uint32_t                 src_xrem;
			uint32_t                 src_drem;
			uint64_t                 itf_buffer; /* we shift in 32 bits at a time, making this 64-bit simplifies code */
			uint8_t                  itf_buffer_bytecount;
			uint8_t                  itf_buffer_initskip;
		} bitbltstate;

		union colorpat_t {
			/* NTS: extra 4 bytes so a typecast to pat8 to read 24 bits does not overread the buffer */
			uint8_t                  pat8[68];    /* +A100-A13C 8bpp */
			uint16_t                 pat16[68];   /* +A100-A17C 16bpp */
			uint8_t                  pat24[68*3]; /* +A100-A1BC 24bpp */
			uint32_t                 raw[48];     /* raw DWORD access for I/O handler, ((64*3)/4) == 48 */
		};

		colorpat_t                       colorpat;
		unsigned int                     truecolor_bypp; /* ViRGE cards seem to prefer 24bpp? Windows drivers act like it */
		uint32_t                         truecolor_mask;

		/* Subsystem Status/Control (MM8504) */
		uint32_t                         subsys_stat;    /* interrupt status bits 6-0 */
		uint32_t                         subsys_ctl;     /* last value written, interrupt enables in bits 13-7 */

		/* S3d Engine command DMA (MM8590-MM859C) */
		uint32_t                         cmd_dma_base;
		uint32_t                         cmd_dma_wp;
		uint32_t                         cmd_dma_rp;
		uint32_t                         cmd_dma_enable;
		uint32_t                         cmd_dma_remain; /* doublewords left in the block being transferred */
		uint32_t                         cmd_dma_reg;    /* next register offset, or image data if bit 31 */

		/* Streams Processor registers MM8180-MM81FF as last written, for read back */
		uint32_t                         streams_raw[0x20];

		/* ViRGE/VX MMIO registers stored for read back only (not acted on), see S3_ViRGE_MiscReg():
		 * Memory Port Controller MM8200-MM820C, DMA read MM8220-MM8224, video DMA MM8580-MM8588,
		 * LPB (Local Peripheral Bus) MMFF00-MMFF5C */
		uint32_t                         mpc_raw[4];
		uint32_t                         dmard_raw[2];
		uint32_t                         vdma_raw[3];
		uint32_t                         lpb_raw[0x18];

		inline struct reggroup &bitblt_validate_port(const uint32_t port) {
#ifdef S3_VALIDATE_VIRGE_PORTS
			assert((port&0xFC00) == 0xA400);
#endif
			return bitblt;
		}

		inline struct reggroup &line2d_validate_port(const uint32_t port) {
#ifdef S3_VALIDATE_VIRGE_PORTS
			assert((port&0xFC00) == 0xA800);
#endif
			return line2d;
		}

		inline struct reggroup &poly2d_validate_port(const uint32_t port) {
#ifdef S3_VALIDATE_VIRGE_PORTS
			assert((port&0xFC00) == 0xAC00);
#endif
			return poly2d;
		}
	} virge;
} xga;

void XGAStatus::XGA_VirgeState::reggroup::set__src_base(uint32_t val) {
	src_base = val & 0x003FFFF8; /* bits [21:3] base address in vmem source data for 2D operations */
}

void XGAStatus::XGA_VirgeState::reggroup::set__dst_base(uint32_t val) {
	dst_base = val & 0x003FFFF8; /* bits [21:3] base address in vmem source data for 2D operations */
}

void XGAStatus::XGA_VirgeState::reggroup::set__src_dest_stride_00e4(uint32_t val) {
	src_stride = val & 0x0FF8; /* bits [11:3] byte stride */
	dst_stride = (val >> 16u) & 0x0FF8; /* bits [27:19] (11+16,3+16) byte stride */
}

void XGAStatus::XGA_VirgeState::reggroup::set__mono_pat_dword(unsigned int idx,uint32_t val) {
	/* idx == 0, low 32 bits.
	 * idx == 1, high 32 bits.
	 * This trick only works if the host processor is little Endian */
	((uint32_t*)(&mono_pat))[idx&1] = val;
}

void XGAStatus::XGA_VirgeState::reggroup::set__mono_pat_bgcolor(uint32_t val) {
	mono_pat_bgcolor = val & 0x00FFFFFFul;
}

void XGAStatus::XGA_VirgeState::reggroup::set__mono_pat_fgcolor(uint32_t val) {
	mono_pat_fgcolor = val & 0x00FFFFFFul;
}

void XGAStatus::XGA_VirgeState::reggroup::set__src_bgcolor(uint32_t val) {
	src_bgcolor = val & 0x00FFFFFFul;
}

void XGAStatus::XGA_VirgeState::reggroup::set__src_fgcolor(uint32_t val) {
	src_fgcolor = val & 0x00FFFFFFul;
}

void XGAStatus::XGA_VirgeState::reggroup::set__command_set(uint32_t val) {
	command_set = val;
}

void XGAStatus::XGA_VirgeState::reggroup::set__rect_width_height_0104(uint32_t val) {
	rect_height = val & 0x07FF;
	rect_width = ((val >> 16ul) & 0x07FF) + 1; /* <- What? But then the height field is THE number of pixels. Why? */
}

void XGAStatus::XGA_VirgeState::reggroup::set__rect_src_xy_0108(uint32_t val) {
	rect_src_y = val & 0x07FF;
	rect_src_x = (val >> 16ul) & 0x07FF;
}

void XGAStatus::XGA_VirgeState::reggroup::set__rect_dst_xy_010c(uint32_t val) {
	rect_dst_y = val & 0x07FF;
	rect_dst_x = (val >> 16ul) & 0x07FF;
}

void XGAStatus::XGA_VirgeState::reggroup::set__left_right_clip_00dc(uint32_t val) {
	right_clip = val & 0x07FF;
	left_clip = (val >> 16ul) & 0x07FF;
}

void XGAStatus::XGA_VirgeState::reggroup::set__top_bottom_clip_00e0(uint32_t val) {
	bottom_clip = val & 0x07FF;
	top_clip = (val >> 16ul) & 0x07FF;
}

void XGAStatus::XGA_VirgeState::reggroup::set__lindrawend_016c(uint32_t val) {
	lindrawend0 = (int32_t)((int16_t)((val >> 16lu) & 0xFFFFu));
	lindrawend1 = (int32_t)((int16_t)(val & 0xFFFFu));
}

void XGAStatus::XGA_VirgeState::reggroup::set__lindrawxdelta_0170(uint32_t val) {
	lindrawxdelta = (int32_t)val;
}

void XGAStatus::XGA_VirgeState::reggroup::set__lindrawstartx_0174(uint32_t val) {
	lindrawstartx = (int32_t)val;
}

void XGAStatus::XGA_VirgeState::reggroup::set__lindrawstartx_0178(uint32_t val) {
	lindrawstarty = val & 0x3FFFu; /* bits [10:0] */
}

void XGAStatus::XGA_VirgeState::reggroup::set__lindrawcounty_017c(uint32_t val) {
	lindrawcounty = val & 0x80003FFFu; /* bit [31], bits [10:0] */
}

/* Memory the 8514 compatible engine draws into: the VGA memory, or the ATI Mach8's own memory (vga_mach8.cpp) */
static uint8_t *xga_mem_base = NULL;
static uint32_t xga_mem_size = 0;

/* ATI Mach8 (8514/A): the top and left scissors (BEE8h functions 1 and 2) are 11 bits signed, -1024 to 1023, kept as 12
 * bits signed like the ATI registers DAEEh and DEEEh. The Graphics Ultra BIOS sets them to -1024 (400h) at POST. */
static uint16_t XGA_ScissorTopLeft(Bitu v) {
	if (xga_mem_base == NULL) return (uint16_t)v;
	return (uint16_t)((v & 0x400u) ? ((v & 0x7FFu) | 0x800u) : (v & 0x7FFu));
}

static inline Bitu XGA_ScissorLow(uint16_t v) {
	return (xga_mem_base != NULL && (v & 0x800u)) ? 0u : v;
}

/* 8514/A (ATI Mach8) monochrome pattern, PATTERN_L and PATTERN_H (BEE8h functions 8 and 9), bits 4-1 each. Pixel x uses
 * pixel x mod 8 of it, the pattern is aligned to the screen: Windows 3.1's 8514.DRV writes the same pattern whatever X
 * the spans of its hatched brushes start at. Stored with pixel 0 in bit 7. Not in XGAStatus, to keep the save state
 * layout. */
static uint8_t xga_mono_pattern = 0;

void Mach8_MemCntlWritten(uint16_t v); /* vga_mach8.cpp */
void Mach8_CmdWritten(uint16_t v); /* vga_mach8.cpp */
bool Mach8_Present(void); /* vga_mach8.cpp */

void XGA_Write_Multifunc(Bitu val, Bitu len) {
    (void)len;//UNUSED
	Bitu regselect = val >> 12ul;
	Bitu dataval = val & 0xfff;
	switch(regselect) {
		case 0: // minor axis pixel count
			xga.MIPcount = (uint16_t)dataval;
			break;
		case 1: // top scissors
			xga.scissors.y1 = XGA_ScissorTopLeft(dataval);
			break;
		case 2: // left
			xga.scissors.x1 = XGA_ScissorTopLeft(dataval);
			break;
		case 3: // bottom
			xga.scissors.y2 = (uint16_t)dataval;
			break;
		case 4: // right
			xga.scissors.x2 = (uint16_t)dataval;
			break;
		case 5: // 8514/A MEM_CNTL: engine addressing. GE_Y_CONTROL 1 is linear, 0 the 512KB 640x480x256 banks (vga_mach8.cpp)
			if (xga_mem_base == NULL) goto unhandled;
			if ((dataval & 0x0Cu) > 0x04u)
				LOG(LOG_VGAMISC,LOG_NORMAL)("Mach8: MEM_CNTL %03x, reserved GE_Y_CONTROL",(unsigned int)dataval);
			Mach8_MemCntlWritten((uint16_t)dataval);
			break;
		case 8: // 8514/A PATTERN_L, pixels 0-3
			if (xga_mem_base == NULL) goto unhandled;
			xga_mono_pattern = (uint8_t)((xga_mono_pattern & 0x0Fu) | ((dataval & 0x1Eu) << 3u));
			break;
		case 9: // 8514/A PATTERN_H, pixels 4-7
			if (xga_mem_base == NULL) goto unhandled;
			xga_mono_pattern = (uint8_t)((xga_mono_pattern & 0xF0u) | ((dataval & 0x1Eu) >> 1u));
			break;
		case 0xa: // data manip control
			xga.pix_cntl = (uint16_t)dataval;
			break;
		case 0xd: // misc 2
			xga.control2 = (uint16_t)dataval;
			break;
		case 0xe:
			xga.control1 = (uint16_t)dataval;
			break;
		case 0xf:
			xga.read_sel = (uint16_t)dataval;
			break;
		default:
		unhandled:
			LOG_MSG("XGA: Unhandled multifunction command %x", (int)regselect);
			break;
	}
}

Bitu XGA_Read_Multifunc() {
	switch(xga.read_sel++) {
		case 0: return xga.MIPcount;
		case 1: return xga.scissors.y1;
		case 2: return xga.scissors.x1;
		case 3: return xga.scissors.y2;
		case 4: return xga.scissors.x2;
		case 5: return xga.pix_cntl;
		case 6: return xga.control1;
		case 7: return 0; // TODO
		case 8: return 0; // TODO
		case 9: return 0; // TODO
		case 10: return xga.control2;
		default: return 0;
	}
}


/* ERR_TERM as written (not in XGAStatus, to keep the save state layout) */
static uint16_t xga_errterm_raw = 0;

void XGA_SetMemory(uint8_t *base,uint32_t size) {
	xga_mem_base = base;
	xga_mem_size = size;
}

void XGA_GetMach8EngineRegs(Mach8EngineRegs &r) {
	r.curx = &xga.curx; r.cury = &xga.cury;
	r.srcx = &xga.destx; r.srcy = &xga.desty;
	r.forecolor = &xga.forecolor; r.backcolor = &xga.backcolor;
	r.writemask = &xga.writemask; r.readmask = &xga.readmask;
	r.color_compare = &xga.color_compare;
	r.foremix = &xga.foremix; r.backmix = &xga.backmix;
	r.pix_cntl = &xga.pix_cntl;
	r.scissor_x1 = &xga.scissors.x1; r.scissor_y1 = &xga.scissors.y1;
	r.scissor_x2 = &xga.scissors.x2; r.scissor_y2 = &xga.scissors.y2;
	r.errterm = &xga.ErrTerm;
}

/* Mix to use for a pixel if PIX_CNTL does not select CPU or video memory data. Mix select 1 (the pattern) becomes 0.
 * Only on the Mach8, the S3 has no such registers as far as known. */
static inline uint16_t XGA_PatternMix(Bitu &mixselect,const Bits x) {
	if (mixselect == 1u && xga_mem_base != NULL) {
		mixselect = 0;
		if (!((xga_mono_pattern << (x & 7)) & 0x80)) return xga.backmix;
	}
	return xga.foremix;
}

static inline uint8_t *XGA_Mem(void) {
	return xga_mem_base ? xga_mem_base : vga.mem.linear;
}

static inline uint32_t XGA_MemSize(void) {
	return xga_mem_base ? xga_mem_size : (uint32_t)vga.mem.memsize;
}

/* RD_MASK as used to pick the source plane(s). On the 8514/A (ATI Mach8) RD_MASK bit n+1 selects plane n (bit 0
 * plane 7): Windows 3.1's 8514.DRV writes its glyph and cursor images with WRT_MASK = 01h and draws them with
 * RD_MASK = 02h. The S3 uses RD_MASK as is. */
static inline uint32_t XGA_ReadMask(void) {
	if (xga_mem_base != NULL && XGA_COLOR_MODE == M_LIN8)
		return ((xga.readmask & 0xFEu) >> 1u) | ((xga.readmask & 0x01u) << 7u);
	if (xga_mem_base != NULL && XGA_COLOR_MODE == M_LIN4) /* the Mach32's 4 bpp: the same rotation on 4 planes */
		return ((xga.readmask & 0x0Eu) >> 1u) | ((xga.readmask & 0x01u) << 3u);
	return xga.readmask;
}

bool xga_inside_scissor = false;

/* 8514/A polygon fill state, cleared at the start of each row. Not in the save state: it only matters if the state is
 * saved within a row of a polygon fill with host data. */
static bool xga_poly_fill = false;

/* ATI Mach8/Mach32 pixel write at byte address a: 8 bpp (planes, the 512KB banks), the Mach32's 16 bpp, or its 4 bpp with
 * the pixel at bit shift sh4 (0 for the even pixel of a byte, 4 for the odd one) */
static void XGA_Mach8Point(uint8_t * const mem,const uint32_t a,const Bitu c,const unsigned int sh4=0) {
	const bool w16 = mach8_pixel_bytes == 2u;
	if ((uintptr_t)(mem + a) < mach32_accel_write_low) return; /* Mach32: below the memory boundary (MEM_BNDRY) */
	const unsigned int sh = w16 ? 0u : (mach8_packed4 ? sh4 : mach8_bank_shift); /* 512KB SKIP1: the bank PLANE_SELECT picks */
	const unsigned int pm = w16 ? 0xFFFFu : mach8_planes;
	unsigned int wm = (unsigned int)xga.writemask & pm;
	unsigned int cur = w16 ? (mem[a] | ((unsigned int)mem[a+1u] << 8u)) : mem[a];

	/* 8514/A polygon fill, PIX_CNTL bit 2, bit 1 selects type A or B (Mach32 register guide, tables on pages 7-10 and
	 * 8-35): outline pixels in the destination toggle the fill state. Type A finds them with RD_MASK, clears those planes
	 * and leaves out the right edge, type B finds them with WRT_MASK and includes both edges. Only pixels inside the
	 * scissors get here, polygon boundary lines are clamped to the left scissor for that. 16 bpp: all 16 planes. */
	if (xga.pix_cntl & 4u) {
		const unsigned int all = w16 ? 0xFFFFu : 0xFFu;
		/* RD_MASK as is, not rotated as for "source selects mix": ATI's MACH.DRV 2.4 (Crystal Fonts) draws a glyph
		 * outline with WRT_MASK = 08h, fills it with RD_MASK = 08h and WRT_MASK = 84h, then reads the result with
		 * the extended engine and RD_MASK = 04h */
		const unsigned int rm = (unsigned int)xga.readmask & all,dst = (cur >> sh) & all;
		const bool typeb = (xga.pix_cntl & 2u) != 0;
		const bool outline = rm != 0 && (typeb ? ((dst & wm) == wm) : ((dst & rm) == rm));

		if (outline) xga_poly_fill = !xga_poly_fill;
		if (!typeb) {
			cur &= ~((wm & rm) << sh);
			wm &= ~rm;
		}
		if (!xga_poly_fill && !(typeb && outline)) {
			if (w16) { mem[a] = (uint8_t)cur; mem[a+1u] = (uint8_t)(cur >> 8u); }
			else mem[a] = (uint8_t)cur;
			return;
		}
	}

	/* destination color compare: pixels for which the comparison is true are not updated. 8514/A PIX_CNTL bits 3-5 in the
	 * planes of WRT_MASK; Mach32 16 bpp: the three compare functions of DEST_CMP_FN for red, green and blue. */
	const unsigned int dst = (cur >> sh) & pm;
	if (w16) {
		if (Mach32_Compare16(dst,(unsigned int)xga.color_compare,wm)) return;
	}
	else if (xga.pix_cntl & 0x38u) {
		const unsigned int d = dst & wm,cmp = xga.color_compare & wm;
		bool t = false;
		switch ((xga.pix_cntl >> 3u) & 7u) {
			case 1: t = true; break;
			case 2: t = d >= cmp; break;
			case 3: t = d < cmp; break;
			case 4: t = d != cmp; break;
			case 5: t = d == cmp; break;
			case 6: t = d <= cmp; break;
			case 7: t = d > cmp; break;
			default: break;
		}
		if (t) {
			mem[a] = (uint8_t)cur;
			return;
		}
	}
	cur = (cur & ~(wm << sh)) | (((unsigned int)c & wm) << sh);
	mem[a] = (uint8_t)cur;
	if (w16) mem[a+1u] = (uint8_t)(cur >> 8u);
	mach8_pixels_written++;
}

void XGA_DrawPoint(Bitu x, Bitu y, Bitu c) {
	/* 8514/A: also set with the DRAW bit off, programs find what is at the mouse pointer this way */
	if (xga_mem_base != NULL && x >= XGA_ScissorLow(xga.scissors.x1) && x <= xga.scissors.x2 && y >= XGA_ScissorLow(xga.scissors.y1) && y <= xga.scissors.y2)
		xga_inside_scissor = true;

	if(!(xga.curcommand & 0x1)) return;
	if(!(xga.curcommand & 0x10)) return;

	if(x < XGA_ScissorLow(xga.scissors.x1)) return;
	if(x > xga.scissors.x2) return;
	if(y < XGA_ScissorLow(xga.scissors.y1)) return;
	if(y > xga.scissors.y2) return;

	uint32_t memaddr = (uint32_t)((y * XGA_SCREEN_WIDTH) + x);
	uint8_t * const mem = XGA_Mem();
	const uint32_t memsize = XGA_MemSize();
	/* Need to zero out all unused bits in modes that have any (15-bit or "32"-bit -- the last
	   one is actually 24-bit. Without this step there may be some graphics corruption (mainly,
	   during windows dragging. */
	switch(XGA_COLOR_MODE) {
		case M_LIN4:
			{
				uint8_t shf = ((memaddr^1u)&1u)*4u;
				if (GCC_UNLIKELY((memaddr/2) >= memsize)) break;
				if (xga_mem_base != NULL) XGA_Mach8Point(mem,Mach32_Packed4Byte(memaddr),c,shf ^ 4u); /* Mach32 4 bpp */
				else mem[memaddr/2] = (mem[memaddr/2] & (0xF0 >> shf)) + ((c&0xF) << shf);
			}
			break;
		case M_LIN8:
			if (GCC_UNLIKELY(memaddr >= memsize)) break;
			/* 8514/A (ATI Mach8): planes not set in WRT_MASK are not modified. Windows 3.1's 8514.DRV keeps eight
			 * 1-bit glyph images in the eight planes of its off-screen font cache. Not applied on the S3, where it
			 * has not been checked against the drivers (the engine state starts with WRT_MASK = 0). */
			if (xga_mem_base != NULL) XGA_Mach8Point(mem,memaddr,c);
			else
				mem[memaddr] = (uint8_t)c;
			break;
		case M_LIN15:
			if (GCC_UNLIKELY(memaddr*2 >= memsize)) break;
			((uint16_t*)(mem))[memaddr] = (uint16_t)(c&0x7fff);
			break;
		case M_LIN16:
			if (GCC_UNLIKELY(memaddr*2 >= memsize)) break;
			if (xga_mem_base != NULL) XGA_Mach8Point(mem,memaddr*2u,c); /* Mach32 16 bpp */
			else ((uint16_t*)(mem))[memaddr] = (uint16_t)(c&0xffff);
			break;
		case M_LIN32:
			if (GCC_UNLIKELY(memaddr*4 >= memsize)) break;
			((uint32_t*)(mem))[memaddr] = (uint32_t)c;
			break;
		default:
			break;
	}
}

Bitu XGA_PointMask() {
	switch(XGA_COLOR_MODE) {
		case M_LIN4:
			return 0xFul;
		case M_LIN8:
			return 0xFFul;
		case M_LIN15:
		case M_LIN16:
			return 0xFFFFul;
		case M_LIN32:
			return 0xFFFFFFFFul;
		default:
			break;
	}
	return 0;
}

Bitu XGA_GetPoint(Bitu x, Bitu y) {
	uint32_t memaddr = (uint32_t)((y * XGA_SCREEN_WIDTH) + x);
	const uint8_t * const mem = XGA_Mem();
	const uint32_t memsize = XGA_MemSize();

	switch(XGA_COLOR_MODE) {
		case M_LIN4:
			if (GCC_UNLIKELY((memaddr/2) >= memsize)) break;
			if (xga_mem_base != NULL) return (mem[Mach32_Packed4Byte(memaddr)] >> ((memaddr&1)*4)) & 0xF; /* Mach32 4 bpp */
			return (mem[memaddr/2] >> (((memaddr&1)^1)*4)) & 0xF;
		case M_LIN8:
			if (GCC_UNLIKELY(memaddr >= memsize)) break;
			if (xga_mem_base != NULL) return (mem[memaddr] >> mach8_bank_shift) & mach8_planes; /* Mach8: 4 planes on 512KB */
			return mem[memaddr];
		case M_LIN15:
		case M_LIN16:
			if (GCC_UNLIKELY(memaddr*2 >= memsize)) break;
			return ((uint16_t*)(mem))[memaddr];
		case M_LIN32:
			if (GCC_UNLIKELY(memaddr*4 >= memsize)) break;
			return ((uint32_t*)(mem))[memaddr];
		default:
			break;
	}

	return 0;
}


/* ATI Mach8: arithmetic mix functions 10h-1Fh (Mach32 register guide pages 8-24, 8-25, 9-46 and 9-47). Planes that
 * WRT_MASK protects do not take part, carries and borrows pass through them. The divisions by two shift the carry or
 * borrow in. */
static uint8_t XGA_Mach8ArithMix(const unsigned int fn,const uint8_t s,const uint8_t d) {
	const unsigned int m = xga.writemask & mach8_planes,nm = m ^ 0xFFu;
	const bool rev = (fn & 3u) == 2u; /* S-D */
	unsigned int r,carry;

	if (fn == 0x10u || fn == 0x14u) { /* MIN, MAX */
		const bool less = (d & m) < (s & m);
		return (less == (fn == 0x10u)) ? d : s;
	}
	if ((fn & 3u) == 3u) { /* D+S */
		const unsigned int t = (d & m) + (s | nm);
		carry = t >> 8u;
		r = (t ^ nm) & 0xFFu;
	}
	else { /* D-S, S-D */
		const unsigned int t = rev ? ((s & m) - (d & m)) : ((d & m) - (s & m));
		carry = (t >> 8u) & 1u;
		r = t & 0xFFu;
	}
	if (fn & 8u) { /* saturated */
		if (carry) return ((fn & 3u) == 3u) ? 0xFFu : 0x00u;
	}
	if (fn & 4u) r = (r >> 1u) | (carry << 7u);
	return (uint8_t)r;
}

Bitu XGA_GetMixResult(Bitu mixmode, Bitu srcval, Bitu dstdata) {
	Bitu destval = 0;

	/* the arithmetic functions are for 4 and 8 bpp, the Mach32 has only the 16 logical ones in 16 bpp (and (S+D)/2 on the
	 * 68800-6) */
	if (xga_mem_base != NULL && (mixmode & 0x10u)) {
		if (mach8_pixel_bytes == 1u) return XGA_Mach8ArithMix((unsigned int)mixmode & 0x1Fu,(uint8_t)srcval,(uint8_t)dstdata);
		if (mach32_chip6 && (mixmode & 0x1Fu) == 0x17u) return Mach32_Average16((unsigned int)srcval,(unsigned int)dstdata);
	}

	switch(mixmode &  0xf) {
		case 0x00: /* not DST */
			destval = ~dstdata;
			break;
		case 0x01: /* 0 (false) */
			destval = 0;
			break;
		case 0x02: /* 1 (true) */
			destval = 0xffffffff;
			break;
		case 0x03: /* 2 DST */
			destval = dstdata;
			break;
		case 0x04: /* not SRC */
			destval = ~srcval;
			break;
		case 0x05: /* SRC xor DST */
			destval = srcval ^ dstdata;
			break;
		case 0x06: /* not (SRC xor DST) */
			destval = ~(srcval ^ dstdata);
			break;
		case 0x07: /* SRC */
			destval = srcval;
			break;
		case 0x08: /* not (SRC and DST) */
			destval = ~(srcval & dstdata);
			break;
		case 0x09: /* (not SRC) or DST */
			destval = (~srcval) | dstdata;
			break;
		case 0x0a: /* SRC or (not DST) */
			destval = srcval | (~dstdata);
			break;
		case 0x0b: /* SRC or DST */
			destval = srcval | dstdata;
			break;
		case 0x0c: /* SRC and DST */
			destval = srcval & dstdata;
			break;
		case 0x0d: /* SRC and (not DST) */
			destval = srcval & (~dstdata);
			break;
		case 0x0e: /* (not SRC) and DST */
			destval = (~srcval) & dstdata;
			break;
		case 0x0f: /* not (SRC or DST) */
			destval = ~(srcval | dstdata);
			break;
		default:
			LOG_MSG("XGA: GetMixResult: Unknown mix.  Shouldn't be able to get here!");
			break;
	}
	return destval;
}

void XGA_DrawLineVector(Bitu val) {
	Bits xat, yat;
	Bitu srcval;
	Bitu destval;
	Bitu dstdata;
	bool skiplast;
	Bits i;

	Bits dx, sx, sy;

	dx = xga.MAPcount; 
	xat = xga.curx;
	yat = xga.cury;

	switch((val >> 5) & 0x7) {
		case 0x00: /* 0 degrees */
			sx = 1;
			sy = 0;
			break;
		case 0x01: /* 45 degrees */
			sx = 1;
			sy = -1;
			break;
		case 0x02: /* 90 degrees */
			sx = 0;
			sy = -1;
			break;
		case 0x03: /* 135 degrees */
			sx = -1;
			sy = -1;
			break;
		case 0x04: /* 180 degrees */
			sx = -1;
			sy = 0;
			break;
		case 0x05: /* 225 degrees */
			sx = -1;
			sy = 1;
			break;
		case 0x06: /* 270 degrees */
			sx = 0;
			sy = 1;
			break;
		case 0x07: /* 315 degrees */
			sx = 1;
			sy = 1;
			break;
		default:  // Should never get here
			sx = 0;
			sy = 0;
			break;
	}

	/* Do we skip drawing the last pixel? (bit 2), Trio64 documentation.
	 * This is needed to correctly draw polylines in Windows */
	skiplast = (val >> 2) & 1;
	if (skiplast) {
		if (dx > 0) dx--;
		else return;
	}

	for (i=0;i<=dx;i++) {
		Bitu mixmode = (xga.pix_cntl >> 6) & 0x3;
		const uint16_t usemix = XGA_PatternMix(mixmode,xat);
		switch (mixmode) {
			case 0x00: /* FOREMIX always used */
				mixmode = usemix;
				switch((mixmode >> 5) & 0x03) {
					case 0x00: /* Src is background color */
						srcval = xga.backcolor;
						break;
					case 0x01: /* Src is foreground color */
						srcval = xga.forecolor;
						break;
					case 0x02: /* Src is pixel data from PIX_TRANS register */
						//srcval = tmpval;
						//LOG_MSG("XGA: DrawRect: Wants data from PIX_TRANS register");
						srcval = 0;
						break;
					case 0x03: /* Src is bitmap data */
						LOG_MSG("XGA: DrawRect: Wants data from srcdata");
						//srcval = srcdata;
						srcval = 0;
						break;
					default:
						LOG_MSG("XGA: DrawRect: Shouldn't be able to get here!");
						srcval = 0;
						break;
				}
				dstdata = XGA_GetPoint((Bitu)xat,(Bitu)yat);

				destval = XGA_GetMixResult(mixmode, srcval, dstdata);

				XGA_DrawPoint((Bitu)xat, (Bitu)yat, destval);
				break;
			default: 
				LOG_MSG("XGA: DrawLine: Needs mixmode %x", (int)mixmode);
				break;
		}
		xat += sx;
		yat += sy;
	}

	xga.curx = (uint16_t)(xat-1);
	xga.cury = (uint16_t)yat;
}

static int32_t XGA_Signed14(const uint16_t value);

/* ATI Mach8/Mach32: ERR_TERM, DESTX_DIASTP and DESTY_AXSTP have 13 bits, bit 12 is the sign (Mach32 guide, pages 8-39,
 * 8-52, 8-53: bits 15-13 reserved, -4096..4096). ATI's TEST.COM writes 1FFEh to them for -2. */
static inline int32_t XGA_Mach8Signed13(const uint16_t value) {
	const uint32_t v = value & 0x1FFFu;
	return (v & 0x1000u) ? (int32_t)(v | 0xFFFFE000u) : (int32_t)v;
}

static inline int XGA_Signed12(const uint16_t v) {
	return (v & 0x800u) ? ((int)(v & 0xFFFu) - 0x1000) : (int)(v & 0xFFFu);
}

/* ATI Mach8 (8514/A): position and error term of a line. CMD bit 3 set: direction in bits 5-7 in steps of 45 degrees.
 * Clear: Bresenham, octant in bits 5-7. The step is diagonal if the error term is 0 or more: the start values in the
 * Mach32 guide (one less if the line goes to the right) give the same pixels in both directions that way. Windows 3.1's
 * 8514.DRV writes them too, and with "more than 0" the one less would never make a difference. */
struct XGA_Mach8LinePos {
	int x,y,err,axial,diagonal;

	void Load(void) {
		x = XGA_Signed12(xga.curx); y = XGA_Signed12(xga.cury);
		err = XGA_Mach8Signed13(xga.ErrTerm); axial = XGA_Mach8Signed13(xga.desty); diagonal = XGA_Mach8Signed13(xga.destx);
	}
	void Store(const bool degree) const {
		xga.curx = (uint16_t)(x & 0xFFF);
		xga.cury = (uint16_t)(y & 0xFFF);
		if (!degree) xga.ErrTerm = xga_errterm_raw = (uint16_t)(err & 0x3FFF);
	}
	void Step(const bool degree,const unsigned int octant) {
		static const int8_t dirx[8] = { 1, 1, 0,-1,-1,-1, 0, 1 };
		static const int8_t diry[8] = { 0,-1,-1,-1, 0, 1, 1, 1 };
		if (degree) {
			x += dirx[octant & 7u];
			y += diry[octant & 7u];
			return;
		}
		const int sx = (octant & 1u) ? 1 : -1,sy = (octant & 4u) ? 1 : -1;
		if (err >= 0) { x += sx; y += sy; err += diagonal; }
		else { if (octant & 2u) y += sy; else x += sx; err += axial; }
	}
};

/* host data byte for the pixels of a line drawn without waiting for it (first short stroke of a pair), -1: none */
static int xga_line_hostbyte = -1;
/* a short stroke is waiting for host data (see XGA_Mach8EndHostData()) */
static bool xga_stroke_wait = false;

static void XGA_Mach8LinePixel(const int x,const int y) {
	const Bitu ax = (Bitu)(x & 0xFFF),ay = (Bitu)(y & 0xFFF);
	Bitu mixselect = (xga.pix_cntl >> 6u) & 3u;
	const uint16_t mix = XGA_PatternMix(mixselect,(Bits)x);
	const unsigned int sel = (mix >> 5u) & 3u;
	const Bitu src = (sel == 2u && xga_line_hostbyte >= 0) ? (Bitu)xga_line_hostbyte : (sel == 1u ? xga.forecolor : xga.backcolor);
	XGA_DrawPoint(ax,ay,XGA_GetMixResult(mix,src,XGA_GetPoint(ax,ay)));
}

/* "count" steps from CUR_X/CUR_Y to the end of the line, the last pixel is only drawn if CMD bit 2 is clear. CUR_X, CUR_Y
 * and ERR_TERM are those of the end in any case. */
static void XGA_Mach8Line(const unsigned int octant,const unsigned int count,const bool draw) {
	const bool degree = (xga.curcommand & 8u) != 0;
	XGA_Mach8LinePos l;

	l.Load();
	for (unsigned int i=0;i < count;i++) {
		if (draw) XGA_Mach8LinePixel(l.x,l.y);
		l.Step(degree,octant);
	}
	if (draw && !(xga.curcommand & 4u)) XGA_Mach8LinePixel(l.x,l.y);
	l.Store(degree);
}

/* NTS: The Windows 3.1 driver does not use this XGA command for horizontal and vertical lines */
void XGA_DrawLineBresenham(Bitu val) {
	Bits xat, yat;
	Bitu srcval;
	Bitu destval;
	Bitu dstdata;
	Bits i;
	Bits tmpswap;
	bool skiplast;
	bool steep;

#define SWAP(a,b) { tmpswap = a; a = b; b = tmpswap; }

	Bits dx, sx, dy, sy, e, dmajor, dminor, destxtmp;

	// Probably a lot easier way to do this, but this works.

	/* S3 Trio64 documentation: The "desty" register is both a destination Y for BitBlt (hence the name)
	 * and "Line Parameter Axial Step Constant" for line drawing, in case the name of the variable is
	 * confusing here. The "desty" variable name exists as inherited from DOSBox SVN source code.
	 *
	 * lpast = 2 * min(abs(dx),abs(dy)) */
	dminor = (Bits)((int16_t)xga.desty);
	if(xga.desty&0x2000) dminor |= ~((Bits)0x1fff);
	dminor >>= 1;

	/* S3 Trio64 documentation: The "destx" register is both a destination X for BitBlt (hence the name)
	 * and "Line Parameter Diagonal Step Constant" for line drawing, in case the name of the variable is
	 * confusing here. The "destx" variable name exists as inherited from DOSBox SVN source code.
	 *
	 * lpdst = 2 * min(abs(dx),abs(dy)) - max(abs(dx),abs(dy)) */
	destxtmp = (Bits)((int16_t)xga.destx);
	if(xga.destx&0x2000) destxtmp |= ~((Bits)0x1fff);

	dmajor = -(destxtmp - (dminor << (Bits)1)) >> (Bits)1;

	dx = dmajor;
	if ((val >> 5) & 0x1)
		sx = 1;
	else
		sx = -1;

	dy = dminor;
	if ((val >> 7) & 0x1)
		sy = 1;
	else
		sy = -1;

	/* Do we skip drawing the last pixel? (bit 2), Trio64 documentation.
	 * This is needed to correctly draw polylines in Windows */
	skiplast = (val >> 2) & 1;

	/* S3 Trio64 documentation:
	 * if x1 < x2: 2 * min(abs(dx),abs(dy)) - max(abs(dx),abs(dy))
	 * if x1 >= x2: 2 * min(abs(dx),abs(dy)) - max(abs(dx),abs(dy)) - 1 */
	e = (Bits)((int16_t)xga.ErrTerm);
	if (xga.ErrTerm&0x2000) e |= ~((Bits)0x1fff); /* sign extend 13-bit error term */

	xat = xga.curx;
	yat = xga.cury;

	if ((val >> 6) & 0x1) {
		steep = false;
		SWAP(xat, yat);
		SWAP(sx, sy);
	} else {
		steep = true;
	}

#if 0
	LOG_MSG("XGA: Bresenham: ASC %ld, LPDSC %ld, sx %ld, sy %ld, err %ld, steep %ld, length %ld, dmajor %ld, dminor %ld, xstart %ld, ystart %ld, skiplast %u",
		(signed long)dx, (signed long)dy, (signed long)sx, (signed long)sy, (signed long)e,
		(signed long)steep, (signed long)xga.MAPcount, (signed long)dmajor, (signed long)dminor,
		(signed long)xat, (signed long)yat, skiplast?1:0);
#endif

	const Bits run = xga.MAPcount - (skiplast ? 1 : 0);

	for (i=0;i<=run;i++) {
		Bitu mixmode = (xga.pix_cntl >> 6) & 0x3;
		const uint16_t usemix = XGA_PatternMix(mixmode,steep ? xat : yat);

		switch (mixmode) {
			case 0x00: /* FOREMIX always used */
				mixmode = usemix;
				switch((mixmode >> 5) & 0x03) {
					case 0x00: /* Src is background color */
						srcval = xga.backcolor;
						break;
					case 0x01: /* Src is foreground color */
						srcval = xga.forecolor;
						break;
					case 0x02: /* Src is pixel data from PIX_TRANS register */
						//srcval = tmpval;
						LOG_MSG("XGA: DrawRect: Wants data from PIX_TRANS register");
						srcval = 0;
						break;
					case 0x03: /* Src is bitmap data */
						LOG_MSG("XGA: DrawRect: Wants data from srcdata");
						//srcval = srcdata;
						srcval = 0;
						break;
					default:
						LOG_MSG("XGA: DrawRect: Shouldn't be able to get here!");
						srcval = 0;
						break;
				}

				if (steep)
					dstdata = XGA_GetPoint((Bitu)xat,(Bitu)yat);
				else
					dstdata = XGA_GetPoint((Bitu)yat,(Bitu)xat);

				destval = XGA_GetMixResult(mixmode, srcval, dstdata);

				if (steep)
					XGA_DrawPoint((Bitu)xat,(Bitu)yat, destval);
				else
					XGA_DrawPoint((Bitu)yat,(Bitu)xat, destval);

				break;
			default: 
				LOG_MSG("XGA: DrawLine: Needs mixmode %x", (int)mixmode);
				break;
		}

		while (e > 0) {
			yat += sy;
			e -= (dx << 1);
		}

		xat += sx;
		e += (dy << 1);
	}

	if (steep) {
		xga.curx = (uint16_t)xat;
		xga.cury = (uint16_t)yat;
	} else {
		xga.curx = (uint16_t)yat;
		xga.cury = (uint16_t)xat;
	}
#undef SWAP
}

void XGA_DrawRectangle(Bitu val) {
	uint32_t xat, yat, xrun;
	Bitu srcval;
	Bitu destval;
	Bitu dstdata;
	bool skiplast;

	Bits srcx, srcy, dx, dy;

	skiplast = (val >> 2) & 1;

	dx = -1;
	dy = -1;

	if(((val >> 5) & 0x01) != 0) dx = 1;
	if(((val >> 7) & 0x01) != 0) dy = 1;

	srcy = xga.cury;

	/* Undocumented, but seen with Windows 3.1 drivers: Horizontal lines are drawn with this XGA command and "skip last pixel" set, else they are one pixel too wide */
	xrun = xga.MAPcount;
	if (skiplast) {
		if (xrun > 0u) xrun--;
		else return;
	}

	for(yat=0;yat<=xga.MIPcount;yat++) {
		srcx = xga.curx;
		xga_poly_fill = false;
		for(xat=0;xat<=xrun;xat++) {
			Bitu mixmode = (xga.pix_cntl >> 6) & 0x3;
			const uint16_t usemix = XGA_PatternMix(mixmode,srcx);
			switch (mixmode) {
				case 0x00: /* FOREMIX always used */
					mixmode = usemix;
					switch((mixmode >> 5) & 0x03) {
						case 0x00: /* Src is background color */
							srcval = xga.backcolor;
							break;
						case 0x01: /* Src is foreground color */
							srcval = xga.forecolor;
							break;
						case 0x02: /* Src is pixel data from PIX_TRANS register */
							//srcval = tmpval;
							LOG_MSG("XGA: DrawRect: Wants data from PIX_TRANS register");
							srcval = 0;
							break;
						case 0x03: /* Src is bitmap data */
							LOG_MSG("XGA: DrawRect: Wants data from srcdata");
							//srcval = srcdata;
							srcval = 0;
							break;
						default:
							LOG_MSG("XGA: DrawRect: Shouldn't be able to get here!");
							srcval = 0;
							break;
					}
					dstdata = XGA_GetPoint((Bitu)srcx,(Bitu)srcy);

					destval = XGA_GetMixResult(mixmode, srcval, dstdata);

					XGA_DrawPoint((Bitu)srcx,(Bitu)srcy, destval);
					break;
				default: 
					LOG_MSG("XGA: DrawRect: Needs mixmode %x", (int)mixmode);
					break;
			}
			srcx += dx;
		}
		srcy += dy;
	}
	xga.curx = (uint16_t)srcx;
	xga.cury = (uint16_t)srcy;

	//LOG_MSG("XGA: Draw rect (%d, %d)-(%d, %d), %d", x1, y1, x2, y2, xga.forecolor);
}

bool XGA_CheckX(void) {
	bool newline = false;
	if(!xga.waitcmd.newline) {
	
	if((xga.waitcmd.curx<2048) && xga.waitcmd.curx > (xga.waitcmd.x2)) {
		xga.waitcmd.curx = xga.waitcmd.x1;
		xga.waitcmd.cury += xga.waitcmd.curdy;
		xga.waitcmd.cury&=0x0fff;
		newline = true;
		xga.waitcmd.newline = true;
		if((xga.waitcmd.cury<2048)&&(xga.waitcmd.cury > xga.waitcmd.y2))
			xga.waitcmd.wait = false;
	} else if(xga.waitcmd.curx>=2048) {
		uint16_t realx = 4096-xga.waitcmd.curx;
		if(xga.waitcmd.x2>2047) { // x end is negative too
			uint16_t realxend=4096-xga.waitcmd.x2;
			if(realx==realxend) {
				xga.waitcmd.curx = xga.waitcmd.x1;
				xga.waitcmd.cury += xga.waitcmd.curdy;
				xga.waitcmd.cury&=0x0fff;
				newline = true;
				xga.waitcmd.newline = true;
				if((xga.waitcmd.cury<2048)&&(xga.waitcmd.cury > xga.waitcmd.y2))
					xga.waitcmd.wait = false;
			}
		} else { // else overlapping
			if(realx==xga.waitcmd.x2) {
				xga.waitcmd.curx = xga.waitcmd.x1;
				xga.waitcmd.cury += xga.waitcmd.curdy;
				xga.waitcmd.cury&=0x0fff;
				newline = true;
				xga.waitcmd.newline = true;
				if((xga.waitcmd.cury<2048)&&(xga.waitcmd.cury > xga.waitcmd.y2))
					xga.waitcmd.wait = false;
				}
			}
		}
	} else {
		xga.waitcmd.newline = false;
	}
	return newline;
}

/* ATI Mach8: the host data of FILL_RECT_VPIX/VNIB go down the columns (XGA_Mach8VerticalFill) */
static bool xga_host_vertical = false;

/* ATI Mach8 (8514/A): end of a row and of the rectangle, in any direction. XGA_CheckX() only knows right and down. */
static void XGA_Mach8HostNextPixel(void) {
	if (xga_host_vertical) {
		xga.waitcmd.curx = (uint16_t)((xga.waitcmd.curx - xga.waitcmd.curdx) & 0xFFFu);
		xga.waitcmd.cury = (uint16_t)((xga.waitcmd.cury + xga.waitcmd.curdy) & 0xFFFu);
		const unsigned int row = (unsigned int)((xga.waitcmd.curdy == 1) ?
			(xga.waitcmd.cury - xga.waitcmd.y1) : (xga.waitcmd.y1 - xga.waitcmd.cury)) & 0xFFFu;
		if (row == (xga.waitcmd.sizey & 0xFFFu)) {
			xga.waitcmd.cury = xga.waitcmd.y1;
			xga.waitcmd.curx = (uint16_t)((xga.waitcmd.curx + xga.waitcmd.curdx) & 0xFFFu);
			xga.waitcmd.newline = true;
			const unsigned int col = (unsigned int)((xga.waitcmd.curdx == 1) ?
				(xga.waitcmd.curx - xga.waitcmd.x1) : (xga.waitcmd.x1 - xga.waitcmd.curx)) & 0xFFFu;
			if (col == ((xga.waitcmd.sizex + 1u) & 0xFFFu)) xga.waitcmd.wait = false;
		}
		return;
	}

	const unsigned int col = (unsigned int)((xga.waitcmd.curdx == 1) ?
		(xga.waitcmd.curx - xga.waitcmd.x1) : (xga.waitcmd.x1 - xga.waitcmd.curx)) & 0xFFFu;

	if (col == ((xga.waitcmd.sizex + 1u) & 0xFFFu)) {
		xga.waitcmd.curx = xga.waitcmd.x1;
		xga.waitcmd.cury = (uint16_t)((xga.waitcmd.cury + xga.waitcmd.curdy) & 0xFFFu);
		xga.waitcmd.newline = true;
		const unsigned int row = (unsigned int)((xga.waitcmd.curdy == 1) ?
			(xga.waitcmd.cury - xga.waitcmd.y1) : (xga.waitcmd.y1 - xga.waitcmd.cury)) & 0xFFFu;
		if (row == (xga.waitcmd.sizey & 0xFFFu)) xga.waitcmd.wait = false;
	}
}

/* ATI Mach8 FILL_RECT_VNIB with host data: mix and source of each pixel of the first two columns of a nibble, see
 * XGA_DrawWaitSub() */
static std::vector<uint16_t> xga_vnib_cols;
static bool xga_host_vnib = false; /* the host data rectangle is FILL_RECT_VNIB */

static void XGA_DrawWaitPixel(Bitu mixmode, Bitu srcval) {
	Bitu destval;
	Bitu dstdata;
	dstdata = XGA_GetPoint(xga.waitcmd.curx, xga.waitcmd.cury);
	destval = XGA_GetMixResult(mixmode, srcval, dstdata);
	//LOG_MSG("XGA: DrawPattern: Mixmode: %x srcval: %x", mixmode, srcval);

	XGA_DrawPoint(xga.waitcmd.curx, xga.waitcmd.cury, destval);
	xga.waitcmd.curx += xga.waitcmd.curdx;
	xga.waitcmd.curx&=0x0fff;
	const uint16_t row = xga.waitcmd.cury;
	if (xga_mem_base != NULL) XGA_Mach8HostNextPixel();
	else XGA_CheckX();
	if (xga.waitcmd.cury != row) xga_poly_fill = false;
}

/* host data column of the rectangle, 0 = the first one */
static unsigned int XGA_Mach8HostColumn(void) {
	return (unsigned int)((xga.waitcmd.curdx == 1) ?
		(xga.waitcmd.curx - xga.waitcmd.x1) : (xga.waitcmd.x1 - xga.waitcmd.curx)) & 0xFFFu;
}

void XGA_DrawWaitSub(Bitu mixmode, Bitu srcval) {
	/* ATI Mach8 FILL_RECT_VNIB (nibble mode) with host data: only the first two columns of each nibble take host data,
	 * the third and fourth repeat them. ATI's TEST.COM Test Sequence 1 (entries 531-554) fills 3x3 rectangles with 6
	 * bytes, and its signature has the first column again in the third. */
	const bool vnib = xga_mem_base != NULL && xga_host_vertical && xga_host_vnib;
	if (vnib && (XGA_Mach8HostColumn() & 3u) < 2u) {
		xga_vnib_cols.push_back((uint16_t)mixmode);
		xga_vnib_cols.push_back((uint16_t)srcval);
	}
	XGA_DrawWaitPixel(mixmode,srcval);
	if (vnib && xga.waitcmd.wait && (XGA_Mach8HostColumn() & 3u) == 2u && xga.waitcmd.cury == xga.waitcmd.y1) {
		for (size_t i=0;i + 1u < xga_vnib_cols.size() && xga.waitcmd.wait;i += 2u)
			XGA_DrawWaitPixel(xga_vnib_cols[i],xga_vnib_cols[i + 1u]);
		xga_vnib_cols.clear();
	}
}

/* An S3 enhanced-engine parameter occupies 14 bits with bit 13 signed.
 * Mask first because an MMIO/port write can carry unrelated high bits. */
static int32_t XGA_Signed14(const uint16_t value) {
    const uint32_t v = value & 0x3fffu;
    return (v & 0x2000u) ? (int32_t)(v | 0xffffc000u) : (int32_t)v;
}

/* Called once per pixel consumed from the CPU data stream.  The S3 line
 * engine must retain both its Bresenham accumulator and its position across
 * separate PIX_TRANS writes.  The stepping follows the 86Box S3 model. */
static void XGA_DrawWaitLinePixel(const bool foreground, const Bitu cpu_pixel) {
    if (!xga.waitcmd.wait || xga.waitcmd.line_remaining == 0) return;

    const Bitu mixmode = foreground ? xga.foremix : xga.backmix;
    Bitu source;
    switch ((mixmode >> 5u) & 3u) {
        case 0: source = xga.backcolor; break;
        case 1: source = xga.forecolor; break;
        case 2: source = cpu_pixel; break;
        case 3: source = 0; break; /* bitmap source in a line is not used by ATP */
        default: source = 0; break;
    }

    const Bitu x = xga.waitcmd.curx;
    const Bitu y = xga.waitcmd.cury;
    const Bitu dest = XGA_GetPoint(x, y);
    XGA_DrawPoint(x, y, XGA_GetMixResult(mixmode, source, dest));

    if (--xga.waitcmd.line_remaining == 0) {
        /* On the last pixel the S3 leaves CUR_X/Y at that pixel, rather
         * than advancing once more past the end of the line. */
        xga.curx = (uint16_t)x;
        xga.cury = (uint16_t)y;
        xga.waitcmd.wait = false;
        return;
    }

    const Bitu c = xga.curcommand;
    int32_t nx = (int32_t)x;
    int32_t ny = (int32_t)y;
    if (c & 8u) { /* radial (vector) line */
        static const int8_t delta_x[8] = {1,1,0,-1,-1,-1,0,1};
        static const int8_t delta_y[8] = {0,-1,-1,-1,0,1,1,1};
        const unsigned int direction = (unsigned int)((c >> 5u) & 7u);
        nx += delta_x[direction];
        ny += delta_y[direction];
    } else { /* Bresenham / axial line */
        const int32_t dx = (c & 0x20u) ? 1 : -1;
        const int32_t dy = (c & 0x80u) ? 1 : -1;
        if (c & 0x40u) ny += dy; else nx += dx;
        if (xga.waitcmd.line_error >= (int32_t)xga.MAPcount) {
            xga.waitcmd.line_error = (int16_t)(xga.waitcmd.line_error + xga.waitcmd.line_diagonal);
            if (c & 0x40u) nx += dx; else ny += dy;
        } else {
            xga.waitcmd.line_error = (int16_t)(xga.waitcmd.line_error + xga.waitcmd.line_axial);
        }
    }
    xga.waitcmd.curx = (uint16_t)(nx & 0x0fff);
    xga.waitcmd.cury = (uint16_t)(ny & 0x0fff);
}

/* CPU source for S3 Draw Line, command bit 8 = WAIT YES.  In the 8-bpp
 * modes used by 3DAGS the PIXEL_CNTL register distinguishes texture masks
 * (CPU-supplied bits select fore/back mixes) from literal 8-bit pixels.
 * The incoming 'val' was already byte-swapped by XGA_DrawWait when needed. */
static void XGA_DrawWaitLine(const Bitu val, const Bitu len) {
    if (XGA_COLOR_MODE != M_LIN8) {
        static bool warned = false;
        if (!warned) {
            LOG_MSG("XGA: CPU-fed line: only 8bpp implemented in this compatibility patch");
            warned = true;
        }
        xga.waitcmd.wait = false;
        return;
    }

    const unsigned int bus = (unsigned int)(xga.waitcmd.buswidth & 0x60u);
    const unsigned int bits = (unsigned int)MIN((Bitu)(len * 8u),
                                            (Bitu)((bus == 0x40u) ? 32u :
                                                   (bus == 0x20u) ? 16u :
                                                   (bus == 0x60u) ? (len * 8u) : 8u));
    const unsigned int mixselect = (xga.pix_cntl >> 6u) & 3u;
    const bool cpu_mask = ((mixselect == 2u) || (xga.curcommand & 2u)) &&
                          (((xga.foremix & 0x60u) != 0x40u) ||
                           ((xga.backmix & 0x60u) != 0x40u));
    if (cpu_mask) { /* bit-plane mask from CPU */
        for (unsigned int n = 0; n < bits && xga.waitcmd.wait; ++n) {
            const bool foreground = !!((val >> (bits - n - 1u)) & 1u);
            XGA_DrawWaitLinePixel(foreground, 0u);
        }
    } else if (mixselect == 0u) { /* foreground mix; CPU may supply pixel color */
        for (unsigned int n = 0; n < bits / 8u && xga.waitcmd.wait; ++n) {
            const Bitu pixel = (val >> (8u * n)) & 0xffu;
            XGA_DrawWaitLinePixel(true, pixel);
        }
    } else if (mixselect == 3u) { /* active VRAM planes choose mix */
        for (unsigned int n = 0; n < bits / 8u && xga.waitcmd.wait; ++n) {
            const Bitu old = XGA_GetPoint(xga.waitcmd.curx, xga.waitcmd.cury);
            XGA_DrawWaitLinePixel((old & XGA_ReadMask()) == XGA_ReadMask(), 0u);
        }
    } else { /* mask source 01 is reserved on these S3 chips */
        static bool warned = false;
        if (!warned) {
            LOG_MSG("XGA: CPU-fed line with unsupported PIXEL_CNTL mask source 01");
            warned = true;
        }
        xga.waitcmd.wait = false;
    }
}

/* ATI Mach8 (8514/A), one pixel of a line with host data. A polygon boundary line (CMD opcode 5) takes data for the pixels
 * it skips as well. */
static void XGA_Mach8HostLinePixel(const bool foreground,const Bitu cpu_pixel) {
	const Bitu c = xga.curcommand;
	const bool degree = (c & 8u) != 0;
	const bool last = (xga.waitcmd.line_remaining == 1u);
	XGA_Mach8LinePos l;

	l.x = XGA_Signed12(xga.waitcmd.curx); l.y = XGA_Signed12(xga.waitcmd.cury);
	l.err = xga.waitcmd.line_error; l.axial = xga.waitcmd.line_axial; l.diagonal = xga.waitcmd.line_diagonal;
	int x = l.x;
	const int y = l.y;

	if (!last || (c & 4u)) l.Step(degree,(unsigned int)(c >> 5u) & 7u);

	bool plot = true;
	if (((c >> 13u) & 7u) == 5u) {
		const int left = XGA_Signed12(xga.scissors.x1);
		plot = l.y != y || (last && !(c & 4u));
		if (x < left) x = left;
	}
	if (plot) {
		const Bitu ax = (Bitu)(x & 0xFFF),ay = (Bitu)(y & 0xFFF);
		const Bitu mix = foreground ? xga.foremix : xga.backmix;
		Bitu src = 0;
		switch ((mix >> 5u) & 3u) {
			case 0: src = xga.backcolor; break;
			case 1: src = xga.forecolor; break;
			case 2: src = cpu_pixel; break;
			default: break;
		}
		XGA_DrawPoint(ax,ay,XGA_GetMixResult(mix,src,XGA_GetPoint(ax,ay)));
	}

	xga.waitcmd.line_error = l.err;
	xga.waitcmd.curx = (uint16_t)(l.x & 0xFFF);
	xga.waitcmd.cury = (uint16_t)(l.y & 0xFFF);
	if (--xga.waitcmd.line_remaining == 0) {
		xga.waitcmd.wait = false;
		l.Store(degree);
	}
}

/* Host data for a line. Pixels: one per byte, Mach32 16 bpp: one per word. Monochrome (PIX_CNTL mix select 2 without a CPU data mix source): bits 4-1
 * are the pixels with X mod 4 = 0-3, a byte for each group of 4 in a row (CMD bit 1, nibble mode) or for each pixel. */
static void XGA_Mach8HostLine(const Bitu val,const Bitu len) {
	const unsigned int mixselect = (xga.pix_cntl >> 6u) & 3u;
	const bool mono = mixselect == 2u && ((xga.foremix & 0x60u) != 0x40u || (xga.backmix & 0x60u) != 0x40u);
	const bool w16 = mach8_pixel_bytes == 2u && !mono;
	const unsigned int n = w16 ? ((len >= 4) ? 2u : 1u) : ((len >= 2 && (xga.curcommand & 0x200u)) ? 2u : 1u);

	for (unsigned int b=0;b < n && xga.waitcmd.wait;b++) {
		const Bitu byte = w16 ? ((val >> (16u * b)) & 0xFFFFu) : ((val >> (8u * b)) & 0xFFu);

		if (mono) {
			const uint16_t y = xga.waitcmd.cury;
			const unsigned int group = xga.waitcmd.curx >> 2u;
			do {
				XGA_Mach8HostLinePixel(((byte << (xga.waitcmd.curx & 3u)) & 0x10u) != 0,byte);
			} while ((xga.curcommand & 2u) && xga.waitcmd.wait && xga.waitcmd.cury == y && (xga.waitcmd.curx >> 2u) == group);
		}
		else if (mixselect == 1u)
			XGA_Mach8HostLinePixel(((xga_mono_pattern << (xga.waitcmd.curx & 7u)) & 0x80u) != 0,byte);
		else if (mixselect == 3u)
			XGA_Mach8HostLinePixel((XGA_GetPoint(xga.waitcmd.curx,xga.waitcmd.cury) & XGA_ReadMask()) == XGA_ReadMask(),byte);
		else
			XGA_Mach8HostLinePixel(true,byte);
	}
}

/* ATI Mach8 (8514/A), rectangle: 8-bit pixels from the host, one or two for each write, Mach32 16 bpp: a 16-bit pixel for
 * each word. Without a host source in FRGD_MIX the data only count the pixels. */
static void XGA_Mach8HostPixels(Bitu val,Bitu len) {
	const bool w16 = mach8_pixel_bytes == 2u;
	const unsigned int n = w16 ? ((len >= 4) ? 2u : 1u) : ((len >= 2 && (xga.waitcmd.buswidth & 0x60u)) ? 2u : 1u);
	for (unsigned int b=0;b < n && xga.waitcmd.wait;b++) {
		Bitu src = w16 ? ((val >> (16u * b)) & 0xFFFFu) : ((val >> (8u * b)) & 0xFFu);
		if (((xga.pix_cntl >> 6u) & 3u) == 0u) {
			switch ((xga.foremix >> 5u) & 3u) {
				case 0: src = xga.backcolor; break;
				case 1: src = xga.forecolor; break;
				default: break;
			}
		}
		xga.waitcmd.newline = false;
		XGA_DrawWaitSub(xga.foremix, src);
		if((xga.waitcmd.cury<2048) && (xga.waitcmd.cury >= xga.waitcmd.y2))
			xga.waitcmd.wait = false;
	}
}

void XGA_DrawWait(Bitu val, Bitu len) {
	if (s3Card >= S3_ViRGE) {
		if (xga.virge.imgxferport != NULL && xga.virge.imgxferportfunc != NULL)
			xga.virge.imgxferportfunc((uint32_t)val);
	}

	if(!xga.waitcmd.wait) return;
	Bitu mixmode = (xga.pix_cntl >> 6) & 0x3;
	Bitu srcval;

	// 86C928/Trio32/Trio64/Trio64V+ byte swap option
	if (xga.waitcmd.bswap16 && len >= 2)
		val = ((val & 0xFF00FF00u) >> 8u) | ((val & 0x00FF00FFu) << 8u);

	switch(xga.waitcmd.cmd) {
		case 1: /* CPU-fed line */
			if (xga_mem_base != NULL) XGA_Mach8HostLine(val, len);
			else XGA_DrawWaitLine(val, len);
			break;		
		case 2: /* Rectangle */
			switch(mixmode) {
				case 0x00: /* FOREMIX always used */
					/* ATI Mach8: vga.mode (in buswidth) is the mode of the VGA, not of the 8514/A */
					if (xga_mem_base != NULL) {
						XGA_Mach8HostPixels(val,len);
						break;
					}
					mixmode = xga.foremix;

/*					switch((mixmode >> 5) & 0x03) {
						case 0x00: // Src is background color
							srcval = xga.backcolor;
							break;
						case 0x01: // Src is foreground color
							srcval = xga.forecolor;
							break;
						case 0x02: // Src is pixel data from PIX_TRANS register
*/
					if(((mixmode >> 5) & 0x03) != 0x2) {
						// those cases don't seem to occur
						LOG_MSG("XGA: unsupported drawwait operation");
						break;
					}
					switch(xga.waitcmd.buswidth) {
						case M_LIN8:		//  8 bit
							XGA_DrawWaitSub(mixmode, val);
							break;
						case 0x20 | M_LIN8: // 16 bit 
							for(Bitu i = 0; i < len; i++) {
								XGA_DrawWaitSub(mixmode, (val>>(8*i))&0xff);
								if(xga.waitcmd.newline) break;
							}
							break;
						case 0x40 | M_LIN8: // 32 bit
							for(int i = 0; i < 4; i++)
								XGA_DrawWaitSub(mixmode, (val>>(8*i))&0xff);
							break;
						case (0x20 | M_LIN32):
							if(len!=4) { // In case of two 16-bit transfers, first combine both WORDs into a 32-bit DWORD and then operate
								// Needed for Windows 3.1 with S386c928 drivers, and Windows NT/2000 to display 16x16 radio buttons and icons properly
								if(xga.waitcmd.datasize == 0) {
									// set it up to wait for the next word
									xga.waitcmd.data = (uint32_t)val;
									xga.waitcmd.datasize = 2;
									return;
								} else {
									srcval = (val<<16)|xga.waitcmd.data;
									xga.waitcmd.data = 0;
									xga.waitcmd.datasize = 0;
									XGA_DrawWaitSub(mixmode, srcval);
								}
								break;
							} // fall-through
						case 0x40 | M_LIN32: // 32 bit
							XGA_DrawWaitSub(mixmode, val);
							break;
						case 0x20 | M_LIN15: // 16 bit 
						case 0x20 | M_LIN16: // 16 bit 
							XGA_DrawWaitSub(mixmode, val&0xffff);
							/* A DWORD is two 16-bit transfers, also if the row ends between them. The Windows 3.1 drivers upload
							 * 8x8 pattern brushes for ellipses this way (CMD 53B1h). */
							if(len == 4) {
								if((xga.waitcmd.cury<2048) && (xga.waitcmd.cury >= xga.waitcmd.y2)) {
									xga.waitcmd.wait = false;
									break;
								}
								xga.waitcmd.newline = false;
								XGA_DrawWaitSub(mixmode, val>>16);
							}
							break;
						case 0x40 | M_LIN15: // 32 bit 
						case 0x40 | M_LIN16: // 32 bit 
							XGA_DrawWaitSub(mixmode, val&0xffff);
							if(!xga.waitcmd.newline)
								XGA_DrawWaitSub(mixmode, val>>16);
							break;
						default:
							// Let's hope they never show up ;)
							LOG_MSG("XGA: unsupported bpp / datawidth combination %x",
								(int)xga.waitcmd.buswidth);
							break;
					}
					break;
			
				case 0x02: // Data from PIX_TRANS selects the mix
					/* ATI Mach8 (8514/A): with a CPU data mix source the data are 8-bit pixels, not a mask */
					if (xga_mem_base != NULL && (((xga.foremix >> 5) & 3) == 2 || ((xga.backmix >> 5) & 3) == 2)) {
						XGA_Mach8HostPixels(val,len);
						break;
					}
					/* ATI Mach8 (Graphics Ultra), across plane mode on a 16-bit bus: each byte holds one group of
					 * 4 pixels aligned to X mod 4, in bits 4, 3, 2, 1 for X mod 4 = 0, 1, 2, 3. A row ending inside
					 * a group drops the rest of that byte. (The same as 86Box's 8514/A emulation.) Windows 3.1's
					 * 8514.DRV uploads its font cache this way. The word is already in byte order here. */
					if (xga_mem_base != NULL && (xga.curcommand & 0x0202u) == 0x0202u && !(xga.curcommand & 0x8u) && len >= 2) {
						for (unsigned int b=0;b < 2 && xga.waitcmd.wait;b++) {
							const unsigned int bytev = (unsigned int)((val >> (8u * b)) & 0xFFu);
							xga.waitcmd.newline = false;
							for (;;) {
								const unsigned int ph = xga.waitcmd.curx & 3u;
								mixmode = ((bytev >> (4u - ph)) & 1u) ? xga.foremix : xga.backmix;
								switch((mixmode >> 5) & 0x03) {
									case 0x00: srcval = xga.backcolor; break;
									case 0x01: srcval = xga.forecolor; break;
									default: srcval = 0; break;
								}
								XGA_DrawWaitSub(mixmode, srcval);
								if((xga.waitcmd.cury<2048) && (xga.waitcmd.cury >= xga.waitcmd.y2)) {
									xga.waitcmd.wait = false;
									break;
								}
								if (xga.waitcmd.newline || ph == 3u) break;
							}
						}
						break;
					}

					/* ATI Mach8, single pixel mode (CMD bit 1 clear): one byte of host data for each pixel, of which only the
					 * bit for the position of the pixel in its group of 4 counts, the same bits as above (Mach32
					 * register guide, CMD and PIX_TRANS). 8-bit data use the low byte of the word only. Windows 3.1's
					 * 8514.DRV uploads its mouse pointer this way. */
					if (xga_mem_base != NULL && !(xga.curcommand & 0x2u)) {
						const unsigned int n = (len >= 2 && (xga.curcommand & 0x200u)) ? 2u : 1u;
						for (unsigned int b=0;b < n && xga.waitcmd.wait;b++) {
							const unsigned int bytev = (unsigned int)((val >> (8u * b)) & 0xFFu);
							xga.waitcmd.newline = false;
							mixmode = ((bytev >> (4u - (xga.waitcmd.curx & 3u))) & 1u) ? xga.foremix : xga.backmix;
							switch((mixmode >> 5) & 0x03) {
								case 0x00: srcval = xga.backcolor; break;
								case 0x01: srcval = xga.forecolor; break;
								default: srcval = 0; break;
							}
							XGA_DrawWaitSub(mixmode, srcval);
							if((xga.waitcmd.cury<2048) && (xga.waitcmd.cury >= xga.waitcmd.y2))
								xga.waitcmd.wait = false;
						}
						break;
					}

					Bitu chunksize;
					Bitu chunks;
					switch(xga.waitcmd.buswidth&0x60) {
						case 0x0: // 8 bit
							chunksize=8;
							chunks=1;
							break;
						case 0x20: // 16 bit
							chunksize=16;
							if(len==4) chunks=2;
							else chunks=1;
							break;
						case 0x40: // 32 bit
							chunksize=32;
							chunks=1;
							break;
						case 0x60: // 32 bits, byte alignment
							chunksize=8;
							chunks=len;
							break;
						default:
							chunksize=0;
							chunks=0;
							break;
					}

					for(Bitu k = 0; k < chunks; k++) { // chunks counter
						xga.waitcmd.newline = false;
						for(Bitu n = 0; n < chunksize; n++) { // pixels
							// This formula can rule the world ;)
							Bitu mask = (Bitu)1ul << (Bitu)((((n&0xF8u)+(8u-(n&0x7u)))-1u)+chunksize*k);
							if(val&mask) mixmode = xga.foremix;
							else mixmode = xga.backmix;
							
							switch((mixmode >> 5) & 0x03) {
								case 0x00: // Src is background color
									srcval = xga.backcolor;
									break;
								case 0x01: // Src is foreground color
									srcval = xga.forecolor;
									break;
								default:
									LOG_MSG("XGA: DrawBlitWait: Unsupported src %x",
										(int)((mixmode >> 5) & 0x03));
									srcval=0;
									break;
							}
							XGA_DrawWaitSub(mixmode, srcval);

							if((xga.waitcmd.cury<2048) &&
							   (xga.waitcmd.cury >= xga.waitcmd.y2)) {
								xga.waitcmd.wait = false;
								k=1000; // no more chunks
								break;
							}
							// next chunk goes to next line
							if(xga.waitcmd.newline) break; 
						} // pixels loop
					} // chunks loop
					break;

				default:
					LOG_MSG("XGA: DrawBlitWait: Unhandled mixmode: %d", (int)mixmode);
					break;
			} // switch mixmode
			break;
		default:
			LOG_MSG("XGA: Unhandled draw command %x", (int)xga.waitcmd.cmd);
			break;
	}
}

/* One row of a S3 blit, n pixels from src to dst (the first pixels to do; step is +1 or -1). The mix is a
 * truth table of source and destination: m[0] where both are 1, m[1] source only, m[2] destination
 * only, m[3] none. */
template <typename T> static void XGA_BlitRow(T *dst,const T *src,const uint32_t n,const intptr_t step,const T pixmask,const bool copy,const T m[4],const bool solid,const T color) {
	if (copy && !solid) {
		const T *s0 = step > 0 ? src : src-(n-1u);
		T *d0 = step > 0 ? dst : dst-(n-1u);
		if (pixmask == (T)~(T)0 && (s0+n <= d0 || d0+n <= s0)) {
			memcpy(d0,s0,n*sizeof(T));
			return;
		}
		/* overlapping: pixel by pixel in the direction of the blit, as the hardware does */
		for (uint32_t i=0;i < n;i++,src+=step,dst+=step) *dst = (T)(*src & pixmask);
		return;
	}
	if (solid) {
		for (uint32_t i=0;i < n;i++,dst+=step) {
			const T d = *dst;
			*dst = (T)(((color & d & m[0]) | (color & ~d & m[1]) | (~color & d & m[2]) | (~color & ~d & m[3])) & pixmask);
		}
		return;
	}
	for (uint32_t i=0;i < n;i++,src+=step,dst+=step) {
		const T s = *src, d = *dst;
		*dst = (T)(((s & d & m[0]) | (s & ~d & m[1]) | (~s & d & m[2]) | (~s & ~d & m[3])) & pixmask);
	}
}

template <typename T> static bool XGA_BlitRectFast(const Bitu val,const unsigned int mixmode,const T pixmask) {
	const int64_t w = (int64_t)xga.MAPcount+1, h = (int64_t)xga.MIPcount+1;
	const bool right = (val & 0x20u) != 0, down = (val & 0x80u) != 0;
	const int64_t pixels = (int64_t)(XGA_MemSize()/sizeof(T)), pitch = (int64_t)XGA_SCREEN_WIDTH;
	const bool solid = (mixmode & 0x60u) != 0x60u;
	const T color = (T)((mixmode & 0x20u) ? xga.forecolor : xga.backcolor);

	/* the part inside the scissors, in steps from the first pixel and row */
	const int64_t dx = xga.destx, dy = xga.desty;
	int64_t x0 = right ? (int64_t)xga.scissors.x1-dx : dx-(int64_t)xga.scissors.x2;
	int64_t x1 = right ? (int64_t)xga.scissors.x2-dx : dx-(int64_t)xga.scissors.x1;
	int64_t y0 = down ? (int64_t)xga.scissors.y1-dy : dy-(int64_t)xga.scissors.y2;
	int64_t y1 = down ? (int64_t)xga.scissors.y2-dy : dy-(int64_t)xga.scissors.y1;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > w-1) x1 = w-1;
	if (y1 > h-1) y1 = h-1;
	if (x0 > x1 || y0 > y1) return true;	/* nothing to draw */

	/* all of it in video memory, source and destination, else the pixel loop decides */
	const int64_t sx = right ? 1 : -1, sy = down ? 1 : -1;
	const int64_t srcpos = (int64_t)xga.cury*pitch + (int64_t)xga.curx, dstpos = dy*pitch + dx;
	const int64_t cols[2] = { x0*sx, x1*sx }, rows[2] = { y0*sy*pitch, y1*sy*pitch };
	for (unsigned int i=0;i < 4;i++) {
		const int64_t o = cols[i & 1u] + rows[i >> 1u];
		if (dstpos+o < 0 || dstpos+o >= pixels) return false;
		if (!solid && (srcpos+o < 0 || srcpos+o >= pixels)) return false;
	}
	/* a source left of or above 0: the pixel loop too */
	if (!solid && ((int64_t)xga.curx+cols[0] < 0 || (int64_t)xga.curx+cols[1] < 0)) return false;

	/* destination bits for source/destination = 1/1, 1/0, 0/1, 0/0 of XGA_GetMixResult() */
	static const uint8_t table[16] = { 0x5,0x0,0xF,0xA,0x3,0x6,0x9,0xC,0x7,0xB,0xD,0xE,0x8,0x4,0x2,0x1 };
	const uint8_t t = table[mixmode & 0xFu];
	const T m[4] = { (T)((t & 8u) ? ~(T)0 : 0), (T)((t & 4u) ? ~(T)0 : 0), (T)((t & 2u) ? ~(T)0 : 0), (T)((t & 1u) ? ~(T)0 : 0) };

	T * const mem = (T*)vga.mem.linear;
	for (int64_t y=y0;y <= y1;y++) {
		const int64_t o = x0*sx + y*sy*pitch;
		XGA_BlitRow<T>(mem+dstpos+o,solid ? nullptr : mem+srcpos+o,(uint32_t)(x1-x0+1),(intptr_t)sx,pixmask,(mixmode & 0xFu) == 7u,m,solid,color);
	}
	return true;
}

/* S3 blits with one mix for all pixels and no color compare, a row at a time: the same result as the pixel
 * loop of XGA_BlitRect(). Returns false, nothing done, for those that need the loop. */
static bool XGA_BlitRectRows(const Bitu val) {
	if (xga_mem_base != NULL || ((xga.pix_cntl >> 6) & 3u) != 0 || (xga.control1 & 0x100u)) return false;
	if ((xga.curcommand & 0x11u) != 0x11u) return false;
	const unsigned int mixmode = (unsigned int)xga.foremix;
	if ((mixmode & 0x60u) == 0x40u) return false;	/* host data */
	switch (XGA_COLOR_MODE) {
		case M_LIN8:	return XGA_BlitRectFast<uint8_t>(val,mixmode,0xFFu);
		case M_LIN15:	return XGA_BlitRectFast<uint16_t>(val,mixmode,0x7FFFu);
		case M_LIN16:	return XGA_BlitRectFast<uint16_t>(val,mixmode,0xFFFFu);
		case M_LIN32:	return XGA_BlitRectFast<uint32_t>(val,mixmode,0xFFFFFFFFu);
		default:	return false;
	}
}

void XGA_BlitRect(Bitu val) {
	uint32_t xat, yat;
	Bitu srcdata;
	Bitu dstdata;
	Bitu colorcmpdata;

	Bitu srcval;
	Bitu destval;

	Bits srcx, srcy, tarx, tary, dx, dy;

	xga_poly_fill = false;
	if (XGA_BlitRectRows(val)) return;

	dx = -1;
	dy = -1;

	if(((val >> 5) & 0x01) != 0) dx = 1;
	if(((val >> 7) & 0x01) != 0) dy = 1;

	colorcmpdata = xga.color_compare & XGA_PointMask();

	srcx = xga.curx;
	srcy = xga.cury;
	tarx = xga.destx;
	tary = xga.desty;

	Bitu mixselect = (xga.pix_cntl >> 6) & 0x3;
	Bitu mixmode = 0x67; /* Source is bitmap data, mix mode is src */
	switch(mixselect) {
		case 0x00: /* Foreground mix is always used */
			mixmode = xga.foremix;
			break;
		case 0x02: /* CPU Data determines mix used */
			LOG_MSG("XGA: DrawPattern: Mixselect data from PIX_TRANS register");
			break;
		case 0x03: /* Video memory determines mix */
			//LOG_MSG("XGA: Srcdata: %x, Forecolor %x, Backcolor %x, Foremix: %x Backmix: %x", srcdata, xga.forecolor, xga.backcolor, xga.foremix, xga.backmix);
			break;
		case 0x01: /* 8514/A pattern registers determine mix used, see below */
			if (xga_mem_base != NULL) break;
			/* fall through */
		default:
			LOG_MSG("XGA: BlitRect: Unknown mix select register");
			break;
	}


	/* Copy source to video ram */
	for(yat=0;yat<=xga.MIPcount ;yat++) {
		srcx = xga.curx;
		tarx = xga.destx;
		xga_poly_fill = false;

		for(xat=0;xat<=xga.MAPcount;xat++) {
			srcdata = XGA_GetPoint((Bitu)srcx, (Bitu)srcy);
			dstdata = XGA_GetPoint((Bitu)tarx, (Bitu)tary);

			if (mixselect == 0x1 && xga_mem_base != NULL) {
				Bitu sel = mixselect;
				mixmode = XGA_PatternMix(sel,tarx);
			}
			if(mixselect == 0x3) {
				/* Explanation in XGA_DrawPattern */
				if ((srcdata&XGA_ReadMask()) == XGA_ReadMask())
					mixmode = xga.foremix;
				else
					mixmode = xga.backmix;
			}

			switch((mixmode >> 5) & 0x03) {
				case 0x00: /* Src is background color */
					srcval = xga.backcolor;
					break;
				case 0x01: /* Src is foreground color */
					srcval = xga.forecolor;
					break;
				case 0x02: /* Src is pixel data from PIX_TRANS register */
					LOG_MSG("XGA: DrawPattern: Wants data from PIX_TRANS register");
					srcval = 0;
					break;
				case 0x03: /* Src is bitmap data */
					srcval = srcdata;
					break;
				default:
					LOG_MSG("XGA: DrawPattern: Shouldn't be able to get here!");
					srcval = 0;
					break;
			}

			bool doit = true;

			/* For more information, see the "S3 Vision864 Graphics Accelerator" datasheet
			 * [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20Vision864%20Graphics%20Accelerator%20(1994-10).pdf]
			 * Page 203 for "Multifunction Control Miscellaneous Register (MULT_MISC)" which this code holds as xga.control1, and
			 * Page 198 for "Color Compare Register (COLOR_CMP)" which this code holds as xga.color_compare. */
			if (xga.control1 & 0x100) { /* COLOR_CMP enabled. control1 corresponds to XGA register BEE8h */
				/* control1 bit 7 is SRC_NE.
				 * If clear, don't update if source value == COLOR_CMP.
				 * If set, don't update if source value != COLOR_CMP */
				doit = !!(((srcval == colorcmpdata)?0:1)^((xga.control1>>7u)&1u));
			}

			if (doit) {
				destval = XGA_GetMixResult(mixmode, srcval, dstdata);
				//LOG_MSG("XGA: DrawPattern: Mixmode: %x Mixselect: %x", mixmode, mixselect);

				XGA_DrawPoint((Bitu)tarx, (Bitu)tary, destval);
			}

			srcx += dx;
			tarx += dx;
		}
		srcy += dy;
		tary += dy;
	}
}

void XGA_DrawPattern(Bitu val) {
	Bitu srcdata;
	Bitu dstdata;

	Bitu srcval;
	Bitu destval;

	Bits xat, yat, srcx, srcy, tary, dx, dy;

	dx = -1;
	dy = -1;

	if(((val >> 5) & 0x01) != 0) dx = 1;
	if(((val >> 7) & 0x01) != 0) dy = 1;

	srcx = xga.curx;
	srcy = xga.cury;

	tary = xga.desty;

	Bitu mixselect = (xga.pix_cntl >> 6) & 0x3;
	Bitu mixmode = 0x67; /* Source is bitmap data, mix mode is src */
	switch(mixselect) {
		case 0x00: /* Foreground mix is always used */
			mixmode = xga.foremix;
			break;
		case 0x02: /* CPU Data determines mix used */
			LOG_MSG("XGA: DrawPattern: Mixselect data from PIX_TRANS register");
			break;
		case 0x03: /* Video memory determines mix */
			//LOG_MSG("XGA: Pixctl: %x, Srcdata: %x, Forecolor %x, Backcolor %x, Foremix: %x Backmix: %x",xga.pix_cntl, srcdata, xga.forecolor, xga.backcolor, xga.foremix, xga.backmix);
			break;
		default:
			LOG_MSG("XGA: DrawPattern: Unknown mix select register");
			break;
	}

	for(yat=0;yat<=xga.MIPcount;yat++) {
		Bits tarx = xga.destx;
		for(xat=0;xat<=xga.MAPcount;xat++) {

			srcdata = XGA_GetPoint((Bitu)srcx + (tarx & 0x7), (Bitu)srcy + (tary & 0x7));
			//LOG_MSG("patternpoint (%3d/%3d)v%x",srcx + (tarx & 0x7), srcy + (tary & 0x7),srcdata);
			dstdata = XGA_GetPoint((Bitu)tarx, (Bitu)tary);
			

			if (mixselect == 0x3) {
				/* S3 Trio32/Trio64 Integrated Graphics Accelerators, section 13.2 Bitmap Access Through The Graphics Engine.
				 *
				 * [https://jon.nerdgrounds.com/jmcs/docs/browse/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20Trio32%e2%88%95Trio64%20Integrated%20Graphics%20Accelerators%20%281995%2d03%29%2epdf]
				 *
				 * "If bits 7-6 are set to 11b, the current display bit map is selected as the mask bit source. The Read Mask"
				 * "register (AAE8H) is set up to indicate the active planes. When all bits of the read-enabled planes for a"
				 * "pixel are a 1, the mask bit 'ONE' is generated. If anyone of the read-enabled planes is a 0, then a mask"
				 * "bit 'ZERO' is generated. If the mask bit is 'ONE', the Foreground Mix register is used. If the mask bit is"
				 * "'ZERO', the Background Mix register is used."
				 *
				 * Notice that when an application in Windows 3.1 draws a black rectangle, I see foreground=0 background=ff
				 * and in this loop, srcdata=ff and readmask=ff. While the original DOSBox SVN "guess" code here would
				 * misattribute that to the background color (and erroneously draw a white rectangle), what should actually
				 * happen is that we use the foreground color because (srcdata&readmask)==readmask (all bits 1).
				 *
				 * This fixes visual bugs when running Windows 3.1 and Microsoft Creative Writer, and navigating to the
				 * basement and clicking around in the dark to reveal funny random things, leaves white rectangles on the
				 * screen where the image was when you released the mouse. Creative Writer clears the image by drawing a
				 * BLACK rectangle, while the DOSBox SVN "guess" mistakenly chose the background color and therefore a
				 * WHITE rectangle. */
				if ((srcdata&XGA_ReadMask()) == XGA_ReadMask())
					mixmode = xga.foremix;
				else
					mixmode = xga.backmix;
			}

			switch((mixmode >> 5) & 0x03) {
				case 0x00: /* Src is background color */
					srcval = xga.backcolor;
					break;
				case 0x01: /* Src is foreground color */
					srcval = xga.forecolor;
					break;
				case 0x02: /* Src is pixel data from PIX_TRANS register */
					LOG_MSG("XGA: DrawPattern: Wants data from PIX_TRANS register");
					srcval = 0;
					break;
				case 0x03: /* Src is bitmap data */
					srcval = srcdata;
					break;
				default:
					LOG_MSG("XGA: DrawPattern: Shouldn't be able to get here!");
					srcval = 0;
					break;
			}

			destval = XGA_GetMixResult(mixmode, srcval, dstdata);

			XGA_DrawPoint((Bitu)tarx, (Bitu)tary, destval);
			
			tarx += dx;
		}
		tary += dy;
	}
}

/* 8514/A "read" commands (PCDATA set, WRITE clear): the pixels go to the CPU through PIX_TRANS (E2E8h).
 * Windows 3.1's 8514.DRV reads back off-screen memory this way and waits for DATA READY (GP_STAT bit 8).
 * Not in XGAStatus so the save state layout stays the same. */
static std::vector<uint16_t> xga_readback;
static size_t xga_readback_pos = 0;
static bool xga_readback_16 = false;      /* 16-bit bus: two pixels per read */
static bool xga_readback_hifirst = false; /* 16-bit bus without BYTE SWAP: first pixel in the high byte */
static bool xga_readback_pix16 = false;   /* Mach32 16 bpp color read: one 16-bit pixel per read */

/* engine depths with read commands: 8 bpp, and the Mach32's 4 bpp (one pixel in each byte, as host data writes have
 * it) and 16 bpp (one pixel in each word) */
static bool XGA_ReadbackDepth(void) {
	return XGA_COLOR_MODE == M_LIN8 || (xga_mem_base != NULL && (XGA_COLOR_MODE == M_LIN4 || XGA_COLOR_MODE == M_LIN16));
}

static bool XGA_ReadbackPending(void) {
	return xga_readback_pos < xga_readback.size();
}

static uint16_t XGA_ReadbackPixel(void) {
	return XGA_ReadbackPending() ? xga_readback[xga_readback_pos++] : 0;
}

bool XGA_HostDataPending(void) {
	return xga.waitcmd.wait || XGA_ReadbackPending();
}

void XGA_Write(Bitu port, Bitu val, Bitu len);

/* only writes, not reads */
bool XGA_HostWritePending(void) {
	return xga.waitcmd.wait;
}

/* ATI Mach8 (8514/A): a register write ends the host data of a drawing command, the rest is drawn as if CPU_WAIT (CMD bit
 * 8) was clear (Mach32 guide, page 8-14). The guide does not tell what a host data source gives then, 0 is a guess. A short
 * stroke waiting for host data takes the low byte of that write for all its remaining pixels, and the write still goes to
 * its register (86Box, measured on a Graphics Ultra; ATI's TEST.COM Test Sequence 1, entries 624-627: CUR_X = 5678h gives
 * three pixels of 78h). */
void XGA_Mach8EndHostData(const uint8_t byte) {
	const unsigned int d = xga_stroke_wait ? (byte | ((unsigned int)byte << 8u)) : 0u;
	/* each write draws at least one pixel, the limit is only for safety */
	for (unsigned int i=0;i < 0x1000000u && xga.waitcmd.wait;i++) XGA_Write(0xE2E8,d,2);
	xga.waitcmd.wait = false;
	xga_stroke_wait = false;
}

/* engine reset: what is left of a transfer is neither drawn nor read */
void XGA_Mach8CancelHostData(void) {
	xga.waitcmd.wait = false;
	xga_stroke_wait = false;
	xga_readback.clear();
	xga_readback_pos = 0;
}

/* nibble being collected by a monochrome read, only used within XGA_StartReadback() */
static bool xga_readback_group = false;
static int xga_readback_gx = 0,xga_readback_gy = 0;

/* Color reads return FFh outside of the scissors. Monochrome reads are not clipped: a pixel is 1 if all planes selected by
 * RD_MASK are set, in bits 4-1 for X mod 4 = 0-3. In nibble mode (CMD bit 1) the pixels of a row within an aligned group of
 * 4 share a byte. From the Mach32 guide (pages 8-22, 8-29, 8-47, 8-48). 86Box (vid_ati_mach8.c) has the reserved bit 0 set
 * and takes every nibble mode read as monochrome, also done here. Without nibble mode PIX_CNTL bit 2 selects it, one byte
 * for each pixel, that is only an interpretation of the guide. */
static void XGA_ReadbackPoint(int x,int y) {
	x &= 0xFFF;
	y &= 0xFFF;
	/* a pixel inside the scissors sets INSIDE_SCISSOR as for drawing */
	const bool inside = x >= (int)XGA_ScissorLow(xga.scissors.x1) && x <= xga.scissors.x2 &&
		y >= (int)XGA_ScissorLow(xga.scissors.y1) && y <= xga.scissors.y2;
	if (inside) xga_inside_scissor = true;

	const bool nibble = (xga.curcommand & 2u) != 0;
	if (!nibble && !(xga.pix_cntl & 4u)) {
		xga_readback.push_back(inside ? (uint16_t)XGA_GetPoint((Bitu)x,(Bitu)y) : 0xFFFFu);
		return;
	}

	const uint8_t mask = (uint8_t)XGA_ReadMask();
	const bool set = ((uint8_t)XGA_GetPoint((Bitu)x,(Bitu)y) & mask) == mask;
	if (!nibble || !xga_readback_group || xga_readback_gx != (x >> 2) || xga_readback_gy != y) {
		xga_readback.push_back(0x01u);
		xga_readback_group = true;
		xga_readback_gx = x >> 2;
		xga_readback_gy = y;
	}
	if (set) xga_readback.back() |= (uint8_t)(0x10u >> (x & 3));
}

static void XGA_StartReadback(Bitu val) {
	const unsigned int type = (unsigned int)(val >> 13u) & 7u;

	xga_readback.clear();
	xga_readback_pos = 0;
	xga_readback_group = false;
	xga_readback_16 = (val & 0x200u) != 0;
	xga_readback_hifirst = xga_readback_16 && !(val & 0x1000u);
	xga_readback_pix16 = XGA_COLOR_MODE == M_LIN16 && type != 6u/*blits read nibbles*/ && !(val & 2u) && !(xga.pix_cntl & 4u);

	if (type == 1 || type == 5) {
		/* Line. Polygon boundary line (5): one pixel in each row, see XGA_Mach8PolyLine(), color reads return FFh for
		 * the others. */
		const bool degree = (val & 8u) != 0;
		const int left = XGA_Signed12(xga.scissors.x1);
		XGA_Mach8LinePos l;

		l.Load();
		for (unsigned int i=0;i <= xga.MAPcount;i++) {
			const bool last = (i == xga.MAPcount);
			const int x = l.x,y = l.y;

			if (!last) l.Step(degree,(unsigned int)(val >> 5u) & 7u);
			else if (val & 4u) break; /* last pixel off */

			if (type == 1) XGA_ReadbackPoint(x,y);
			else if (last || l.y != y) XGA_ReadbackPoint((x < left) ? left : x,y);
			else if (!(val & 2u) && !(xga.pix_cntl & 4u)) xga_readback.push_back(0xFFFFu);
		}
		l.Store(degree);
	}
	else if (type == 6) {
		/* Blit: reads the source and also draws, see XGA_DrawCmd(). Always in nibble mode, the byte is the AND of the
		 * pixels in an aligned group of 4 (from 86Box, vid_ati_mach8.c; the Mach32 guide only has the nibble mode) */
		const int stepx = (val & 0x20u) ? 1 : -1;
		const int stepy = (val & 0x80u) ? 1 : -1;
		int y = xga.cury;
		for (unsigned int r=0;r <= xga.MIPcount;r++,y += stepy) {
			int x = xga.curx;
			for (unsigned int c=0;c <= xga.MAPcount;c++,x += stepx) {
				if (c == 0 || (x >> 2) != ((x - stepx) >> 2)) xga_readback.push_back(0xFFu);
				xga_readback.back() &= (uint8_t)XGA_GetPoint((Bitu)(x & 0xFFF),(Bitu)(y & 0xFFF));
			}
		}
	}
	else if (type == 2) {
		/* rectangle: rows, x and y direction in bits 5 and 7 */
		const int stepx = (val & 0x20u) ? 1 : -1;
		const int stepy = (val & 0x80u) ? 1 : -1;
		int y = xga.cury;
		for (unsigned int r=0;r <= xga.MIPcount;r++,y += stepy) {
			int x = xga.curx;
			for (unsigned int c=0;c <= xga.MAPcount;c++,x += stepx)
				XGA_ReadbackPoint(x,y);
		}
	}
}

static Bitu XGA_ReadPixTrans(Bitu len) {
	if (xga_readback_pix16) return XGA_ReadbackPixel();
	if (xga_readback_16 && len >= 2) {
		const unsigned int a = XGA_ReadbackPixel() & 0xFFu, b = XGA_ReadbackPixel() & 0xFFu;
		return xga_readback_hifirst ? ((a << 8u) | b) : (a | (b << 8u));
	}
	return XGA_ReadbackPixel() & 0xFFu;
}

/* 8514/A (ATI Mach8) FILL_RECT_VPIX and FILL_RECT_VNIB: rectangles filled in columns of one or four pixels. Without host
 * data the result is that of the normal rectangle fill. "Last pixel off" drops the last pixel of each column in the
 * first and has no effect in the second, which also ignores the DRAW bit and leaves CUR_X and CUR_Y unchanged.
 * Windows 3.1's 8514.DRV fills the background of opaque text with FILL_RECT_VNIB. */
static void XGA_Mach8VerticalFill(Bitu val,const bool nibble) {
	const uint16_t x = xga.curx,y = xga.cury,rows = xga.MIPcount;

	xga.waitcmd.wait = false;
	if (!(val & 1u)) {
		LOG_MSG("XGA: 8514/A vertical fill as a read not emulated, CMD %04x",(unsigned int)val);
		return;
	}
	if (val & 0x100u) {
		/* host data: one pixel each, down each column and then on to the next one, the same data formats as the
		 * normal rectangle fill. ATI's TEST.EXE ends these with a register write (XGA_Mach8EndHostData()). The
		 * column order fits ATI's TEST.COM Test Sequence 1 signature for FILL_RECT_VNIB, for FILL_RECT_VPIX it is a
		 * guess. FILL_RECT_VNIB takes data for two columns of each nibble only (XGA_DrawWaitSub()). */
		const unsigned int h = rows + 1u - ((!nibble && (val & 4u)) ? 1u : 0u);
		if (h == 0) return;
		if (nibble) xga.curcommand |= 0x10u;
		xga_host_vertical = true;
		xga_host_vnib = nibble;
		xga_vnib_cols.clear();
		xga.waitcmd.wait = true;
		xga.waitcmd.newline = true;
		xga.waitcmd.cmd = 2;
		xga.waitcmd.curx = xga.waitcmd.x1 = x;
		xga.waitcmd.cury = xga.waitcmd.y1 = y;
		xga.waitcmd.curdx = (val & 0x20u) ? 1 : uint16_t(~0u);
		xga.waitcmd.curdy = (val & 0x80u) ? 1 : uint16_t(~0u);
		xga.waitcmd.sizex = xga.MAPcount;
		xga.waitcmd.sizey = (uint16_t)h;
		xga.waitcmd.x2 = (uint16_t)((x + xga.MAPcount) & 0x0FFFu);
		xga.waitcmd.y2 = 0xFFFFu; /* the rows end in XGA_Mach8HostNextPixel() */
		xga.waitcmd.buswidth = (Bitu)vga.mode | (Bitu)((val & 0x200u) >> 4u);
		xga.waitcmd.bswap16 = (val & 0x1200u) == 0x0200u;
		xga.waitcmd.data = 0;
		xga.waitcmd.datasize = 0;
		return;
	}
	if (nibble) {
		xga.curcommand |= 0x10u;
	}
	else if (val & 4u) {
		if (rows == 0) return;
		xga.MIPcount = rows - 1u;
	}
	XGA_DrawRectangle(val & ~(Bitu)4u);
	xga.MIPcount = rows;
	if (nibble) {
		xga.curx = x;
		xga.cury = y;
	}
}

/* 8514/A (ATI Mach8) DRAW_POLY_LINE: a line with only one pixel in each row, the last one of the row. The Mach32 register
 * guide does not tell which one, but it wants "last pixel off" for polygons "so as to disable the last scan line", and
 * that is only right with the last pixel. Horizontal lines draw nothing then, as the fill needs it. Pixels left of the
 * scissors are drawn on the left scissor. CUR_X, CUR_Y move to the end of the line in any case. */
static void XGA_Mach8PolyLine(Bitu val) {
	const bool degree = (val & 8u) != 0;
	const int left = XGA_Signed12(xga.scissors.x1);
	XGA_Mach8LinePos l;

	xga.waitcmd.wait = false;
	l.Load();
	for (unsigned int i=0;i <= xga.MAPcount;i++) {
		const bool last = (i == xga.MAPcount);
		const int x = l.x,y = l.y;

		if (!last) l.Step(degree,(unsigned int)(val >> 5u) & 7u);
		if (last ? !(val & 4u) : (l.y != y)) XGA_Mach8LinePixel((x < left) ? left : x,y);
	}
	l.Store(degree);
}

/* Line with host data: drawing begins as data is written to PIX_TRANS (E2E8h) */
static void XGA_Mach8StartHostLine(Bitu val) {
	xga.waitcmd.wait = true;
	xga.waitcmd.newline = false;
	xga.waitcmd.cmd = 1;
	xga.waitcmd.curx = xga.curx;
	xga.waitcmd.cury = xga.cury;
	xga.waitcmd.line_remaining = (uint16_t)(xga.MAPcount + 1u - ((val & 4u) ? 1u : 0u));
	xga.waitcmd.line_error = XGA_Mach8Signed13(xga.ErrTerm);
	xga.waitcmd.line_axial = XGA_Mach8Signed13(xga.desty);
	xga.waitcmd.line_diagonal = XGA_Mach8Signed13(xga.destx);
	xga.waitcmd.buswidth = (Bitu)vga.mode | ((val & 0x200u) >> 4u);
	/* CMD bit 12 clear: the high byte first. Windows 3.1's 8514.DRV does that with 16 colors (CMD 2319h), with 256 colors
	 * it sets the bit (3319h). */
	xga.waitcmd.bswap16 = (val & 0x1200u) == 0x0200u;
	xga.waitcmd.data = 0;
	xga.waitcmd.datasize = 0;
	if (!xga.waitcmd.line_remaining) xga.waitcmd.wait = false;
}

void XGA_DrawCmd(Bitu val, Bitu len);

/* ATI Mach8 (8514/A): one short stroke vector (9EE8h), bits 0-3 length, bit 4 draw, bits 5-7 direction or octant. With
 * host data or as a read it is a line command with the length of the vector. Mach32 guide, page 8-31: the first vector of
 * a pair "does not consume host data correctly" when writing and should be a NOP. It is drawn without waiting, its pixels
 * take hostbyte, the low byte of the SHORT_STROKE word, as host data (86Box, measured on a Graphics Ultra). */
static void XGA_Mach8Stroke(const uint8_t v,const bool first,const uint8_t hostbyte=0) {
	const uint16_t cmd = (uint16_t)xga.curcommand;
	const bool draw = (v & 0x10u) != 0; /* replaces the DRAW bit of CMD */

	if (draw && (cmd & 0x100u) && !((cmd & 1u) && first)) {
		const std::vector<uint16_t> before(xga_readback); /* pixels of the first vector of a pair */
		const uint16_t count = xga.MAPcount;

		xga.MAPcount = v & 0xFu;
		XGA_DrawCmd((cmd & 0x1F0Fu) | 0x2010u | (v & 0xE0u),2);
		xga.MAPcount = count;
		xga_readback.insert(xga_readback.begin(),before.begin(),before.end());
		if ((cmd & 1u) && xga.waitcmd.wait) xga_stroke_wait = true;
	}
	else {
		xga.curcommand |= 0x10u;
		if (draw && (cmd & 0x101u) == 0x101u && first) xga_line_hostbyte = hostbyte;
		XGA_Mach8Line(v >> 5u,v & 0xFu,draw);
		xga_line_hostbyte = -1;
	}
	xga.curcommand = (cmd & ~(Bitu)0xF0u) | 0x10u | (v & 0xE0u); /* a line with host data still needs the direction */
}

/* SHORT_STROKE: two vectors, the low byte first if CMD bit 12 is set */
void XGA_Mach8ShortStroke(Bitu val,Bitu len) {
	xga.waitcmd.wait = false;
	xga_readback.clear();
	xga_readback_pos = 0;
	if (len < 2) { XGA_Mach8Stroke((uint8_t)val,false); return; }
	const uint8_t lo = (uint8_t)val,hi = (uint8_t)(val >> 8u);
	const bool lsb = (xga.curcommand & 0x1000u) != 0;
	XGA_Mach8Stroke(lsb ? lo : hi,true,lo);
	XGA_Mach8Stroke(lsb ? hi : lo,false);
}

/* a rectangle filled with host data at (x,y), width + 1 pixels wide */
static void XGA_StartHostRect(Bitu val,const uint16_t x,const uint16_t y,const uint16_t width) {
	xga.waitcmd.newline = true;
	xga.waitcmd.wait = true;
	xga.waitcmd.curx = x;
	xga.waitcmd.cury = y;

	/* Windows will always use 101b (+X +Y) to draw left to right, top to bottom.
	 * Apparently there is an MS-DOS CAD program out there that wants to draw
	 * (+X -Y) left to right, bottom to top. */
	xga.waitcmd.curdx = ((val>>5)&1) ? 1 : uint16_t(~0u)/*equiv -1*/;
	xga.waitcmd.curdy = ((val>>7)&1) ? 1 : uint16_t(~0u)/*equiv -1*/;

	xga.waitcmd.x1 = x;
	xga.waitcmd.y1 = y;
	xga.waitcmd.x2 = (uint16_t)((x + width)&0x0fff);
	xga.waitcmd.y2 = (uint16_t)((y + xga.MIPcount + 1)&0x0fff);
	xga.waitcmd.sizex = width;
	xga.waitcmd.sizey = xga.MIPcount + 1;
	xga.waitcmd.cmd = 2;
	if (s3Card >= S3_Vision864) /* this is when bit 10 became part of bit 9 to allow BUS SIZE == 32 (2-bit value == binary 10 == decimal 2) */
		xga.waitcmd.buswidth = (Bitu)vga.mode | (Bitu)((val&0x600u) >> 4u);
	else /* S3 86C928 datasheet lists bit 10 as reserved, therefore BUS WIDTH can only be 8 or 16 */
		xga.waitcmd.buswidth = (Bitu)vga.mode | (Bitu)((val&0x200u) >> 4u);
	xga.waitcmd.data = 0;
	xga.waitcmd.datasize = 0;

	if (s3Card < S3_ViRGE) /* NTS: ViRGE datasheets do not mention port 9AE8H except in passing, maybe it was dropped? FIXME: How does this work with BUS SIZE == 32? */
		xga.waitcmd.bswap16 = (val&0x1200u) == 0x0200u; // BYTE SWP(12):  0=High byte first (big endian)  1=Low byte first (little endian)  and BUS SIZE  1=16-bit  0-8-bit
	else
		xga.waitcmd.bswap16 = false; // we're little endian, dammit!
}

void XGA_DrawCmd(Bitu val, Bitu len) {
    (void)len;//UNUSED
	uint16_t cmd;

	/* any new command ends a read that was not finished */
	xga_readback.clear();
	xga_readback_pos = 0;
	xga_host_vertical = false;
	xga_stroke_wait = false;

	/* 8514/A read commands (8bpp, Mach32 4 and 16 bpp): pixels to the CPU. The S3 has them as well. */
	if ((val & 0x100u) && !(val & 1u) && (((val >> 13u) & 7u) == 1u || ((val >> 13u) & 7u) == 2u || ((val >> 13u) & 7u) == 5u) &&
		XGA_ReadbackDepth() && Mach8_Present()/*only tested with the Mach8 so far*/) {
		xga.curcommand = val;
		xga.waitcmd.wait = false;
		XGA_StartReadback(val);
		return;
	}

	xga_poly_fill = false;
	cmd = (uint16_t)(val >> 13ul);
	if (val & 0x800) cmd |= 0x8u; // S3 CMD bit 3
#if XGA_SHOW_COMMAND_TRACE == 1
	//LOG_MSG("XGA: Draw command %x", cmd);
#endif
	xga.curcommand = val;
	switch(cmd) {
		case 0: /* 8514/A NOP */
			xga.waitcmd.wait = false;
			break;
		case 1: /* Draw line */
			/* Any new line command replaces the previous CPU-fed operation. */
			xga.waitcmd.wait = false;		
			if((val & 0x100) == 0) {
				if (xga_mem_base != NULL) {
					XGA_Mach8Line((unsigned int)(val >> 5u) & 7u,xga.MAPcount,true);
				} else if((val & 0x8) == 0) {
#if XGA_SHOW_COMMAND_TRACE == 1
					LOG_MSG("XGA: Drawing Bresenham line");
#endif
					XGA_DrawLineBresenham(val);
				} else {
#if XGA_SHOW_COMMAND_TRACE == 1
					LOG_MSG("XGA: Drawing vector line");
#endif
					XGA_DrawLineVector(val);
				}
			} else if (xga_mem_base != NULL) {
				XGA_Mach8StartHostLine(val);
			} else {
				/* WAIT YES: drawing begins only as data is written to E2E8h. */
				xga.waitcmd.wait = true;
				xga.waitcmd.newline = false;
				xga.waitcmd.cmd = 1;
				xga.waitcmd.curx = xga.curx;
				xga.waitcmd.cury = xga.cury;
				xga.waitcmd.line_remaining = (uint16_t)(xga.MAPcount + 1u - ((val & 4u) ? 1u : 0u));
				xga.waitcmd.line_error = XGA_Signed14(xga.ErrTerm);
				xga.waitcmd.line_axial = XGA_Signed14(xga.desty);
				xga.waitcmd.line_diagonal = XGA_Signed14(xga.destx);
				/* For Trio-class cards CMD bits 10:9 select 8/16/32-bit
				 * transfers; earlier 86C928 only supports bits 9. */
				const Bitu busbits = (s3Card >= S3_Vision864) ? (val & 0x600u) : (val & 0x200u);
				xga.waitcmd.buswidth = (Bitu)vga.mode | (busbits >> 4u);
				xga.waitcmd.bswap16 = (val & 0x1000u) != 0u &&
				    (((xga.pix_cntl & 0xc0u) == 0x80u) || (val & 2u)) &&
				    (((xga.foremix & 0x60u) != 0x40u) ||
				     ((xga.backmix & 0x60u) != 0x40u));
				xga.waitcmd.data = 0;
				xga.waitcmd.datasize = 0;
				if (!xga.waitcmd.line_remaining) xga.waitcmd.wait = false;
			}
			break;
		case 2: /* Rectangle fill */
			if((val & 0x100) == 0) {
				xga.waitcmd.wait = false;
#if XGA_SHOW_COMMAND_TRACE == 1
				LOG_MSG("XGA: Draw immediate rect: xy(%3d/%3d), len(%3d/%3d)",
					xga.curx,xga.cury,xga.MAPcount,xga.MIPcount);
#endif
				XGA_DrawRectangle(val);

			} else {
				/* ATI Mach8/Mach32: LAST_PEL_OFF drops the last pixel of each row with host data as well (Mach32 guide,
				 * page 8-32; ATI's TEST.COM Test Sequence 1 sends 6 bytes for 3x3 rectangles with it set) */
				uint16_t width = xga.MAPcount;
				if (xga_mem_base != NULL && (val & 4u)) {
					if (width == 0u) { xga.waitcmd.wait = false; break; }
					width--;
				}
				XGA_StartHostRect(val,xga.curx,xga.cury,width);
#if XGA_SHOW_COMMAND_TRACE == 1
				LOG_MSG("XGA: Draw wait rect, w/h(%3d/%3d), x/y1(%3d/%3d), x/y2(%3d/%3d), %4x",
					xga.MAPcount+1, xga.MIPcount+1,xga.curx,xga.cury,
					(xga.curx + xga.MAPcount)&0x0fff,
					(xga.cury + xga.MIPcount + 1)&0x0fff,val&0xffff);
#endif
			
			}
			break;
		case 3: /* Polygon fill (Trio64), 8514/A: rectangle fill in columns */
			if (xga_mem_base != NULL) {
				XGA_Mach8VerticalFill(val,false);
				break;
			}
			if (s3Card == S3_Trio64) {
#if XGA_SHOW_COMMAND_TRACE == 1
				LOG_MSG("XGA: Polygon fill (Trio64)");
#endif
				/* From the datasheet [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20Trio32%e2%88%95Trio64%20Integrated%20Graphics%20Accelerators%20%281995%2d03%29%2epdf]
				 * Section 13.3.3.12 Polygon Fill Solid (Trio64 only)
				 *
				 * The idea is that there are two current/dest X/Y pairs and this command
				 * is used to draw the polygon top to bottom as a series of trapezoids,
				 * sending new x/y coordinates for each left or right edge as the polygon
				 * continues. The acceleration function is described as rendering to the
				 * minimum of the two Y coordinates, and stopping. One side or the other
				 * is updated, and the command starts the new edge and continues the other
				 * edge.
				 *
				 * The card requires that the first and last segments have equal Y values,
				 * though not X values in order to allow polygons with flat top and/or
				 * bottom.
				 *
				 * That would imply that there's some persistent error term here, and it
				 * would also imply that the card updates current Y position to the minimum
				 * of either side so the new coordinates continue properly.
				 *
				 * NTS: The Windows 3.1 Trio64 driver likes to send this command every single
				 *      time it updates any coordinate, contrary to the Trio64 datasheet that
				 *      suggests setting cur/dest X/Y and cur2/dest2 X/Y THEN sending this
				 *      command, then setting either dest X/Y and sending the command until
				 *      the polygon has been rasterized. We can weed those out here by ignoring
				 *      any command where the cur/dest Y coordinates would result in no movement.
				 *
				 *      The Windows 3.1 driver also seems to use cur/dest X/Y for the RIGHT side,
				 *      and cur2/dest2 X/Y for the LEFT side, which is completely opposite from
				 *      the example given in the datasheet. This also implies that whatever order
				 *      the vertices end up, they draw a span when rasterizing, and the sides can
				 *      cross one another if necessary.
				 *
				 * NTS: You can test this code by bringing up Paintbrush, and drawing with the
				 *      brush tool. Despite drawing a rectangle, the S3 Trio64 driver uses the
				 *      Polygon fill command to draw it.
				 *
				 *      More testing is possible in Microsoft Word 2.0 using the shapes/graphics
				 *      editor, adding solid rectangles or rounded rectangles (but not circles).
				 *
				 * Vertex at (*)
				 *
				 *                       *             *     *
				 *                       +             +-----+
				 *                      / \           /       \
				 *                     /   \         /         \
				 *                    /_____\ *     /___________\ *
				 *                   /      /      /            |
				 *                * /______/    * /_____________|
				 *                  \     /       \             |
				 *                   \   /         \            |
				 *                    \ /           \           |
				 *                     +             \__________|
				 *                     *             *          *
				 *
				 * Windows 3.1 driver behavior suggests this is also possible?
				 *
				 *                   *
				 *                  / \
				 *                 /   \
				 *                /     \
				 *             * /_______\
				 *               \________\ *
				 *                \       /
				 *                 \     /
				 *                  \   /
				 *                   \ /
				 *                    X      <- crossover point
				 *                   / \
				 *                  /   \
				 *               * /_____\
				 *                 \      \
				 *                  \______\
				 *                  *       *
				 */

				if (xga.cury < xga.desty && xga.cury2 < xga.desty2) {
					LOG(LOG_MISC,LOG_DEBUG)("Trio64 Polygon fill: leftside=(%d,%d)-(%d,%d) rightside=(%d,%d)-(%d,%d)",
						xga.curx, xga.cury, xga.destx, xga.desty,
						xga.curx2,xga.cury2,xga.destx2,xga.desty2);

					// Not quite accurate, good enough for now.
					xga.curx = xga.destx;
					xga.cury = xga.desty;
					xga.curx2 = xga.destx2;
					xga.cury2 = xga.desty2;
				}
				else {
					LOG(LOG_MISC,LOG_DEBUG)("Trio64 Polygon fill (nothing done)");

					// Windows 3.1 Trio64 driver behavior suggests that if Y doesn't move,
					// the X coordinate may change if cur Y == dest Y, else the result
					// when actual rendering doesn't make sense.
					if (xga.cury == xga.desty) xga.curx = xga.destx;
					if (xga.cury2 == xga.desty2) xga.curx2 = xga.destx2;
				}
			}
			break;
		case 4: /* 8514/A: rectangle fill in columns 4 pixels wide */
			if (xga_mem_base == NULL) goto unhandled;
			XGA_Mach8VerticalFill(val,true);
			break;
		case 5: /* 8514/A: polygon boundary line */
			if (xga_mem_base == NULL) goto unhandled;
			if (val & 0x100u) XGA_Mach8StartHostLine(val);
			else XGA_Mach8PolyLine(val);
			break;
		case 6: /* BitBLT */
#if XGA_SHOW_COMMAND_TRACE == 1
			LOG_MSG("XGA: Blit Rect");
#endif
			/* 8514/A (ATI Mach8): a blit draws whatever the RW and DRAW bits are (Mach32 register guide, CMD). Windows
			 * 3.1's 8514.DRV saves and restores the screen under the mouse pointer with CMD C0B2h. */
			if (xga_mem_base != NULL) {
				if ((val & 0x101u) == 0x100u && XGA_ReadbackDepth()) XGA_StartReadback(val);
				xga.curcommand |= 0x11u;
			}
			if (xga_mem_base != NULL && (val & 0x101u) == 0x101u) {
				/* write with host data: the pixels come from PIX_TRANS, drawn at the destination as a rectangle with
				 * host data (LAST_PEL_OFF has no effect on blits). ATI's TEST.COM Test Sequence 1, entries 559-561 (CMD
				 * C3F5h, FRGD_MIX 47h); its later blits copy that square. */
				XGA_StartHostRect(val,xga.destx & 0xFFFu,xga.desty & 0xFFFu,xga.MAPcount);
			}
			else XGA_BlitRect(val);
			if (xga_mem_base != NULL) { /* side effect: DEST_Y moves on by the height, the other registers stay */
				const uint16_t h = (uint16_t)(xga.MIPcount + 1u);
				xga.desty = (uint16_t)((xga.desty + ((val & 0x80u) ? h : (uint16_t)(0u - h))) & 0x3FFFu);
			}
			break;
		case 7: /* Pattern fill */
#if XGA_SHOW_COMMAND_TRACE == 1
			LOG_MSG("XGA: Pattern fill: src(%3d/%3d), dest(%3d/%3d), fill(%3d/%3d)",
				xga.curx,xga.cury,xga.destx,xga.desty,xga.MAPcount,xga.MIPcount);
#endif
			XGA_DrawPattern(val);
			break;
		default:
		unhandled:
			LOG_MSG("XGA: Unhandled draw command %x", cmd);
			break;
	}
}

void XGA_SetDualReg(uint32_t& reg, Bitu val) {
	/* ATI Mach8/Mach32: the colors and masks are 16-bit registers in every depth, the pixel writes use the planes of
	 * the depth. ATI's VGRAF sets WRT_MASK to FFFFh in 8 bpp and draws in 16 bpp afterwards. */
	if (xga_mem_base != NULL) {
		reg = (uint16_t)val;
		return;
	}
	switch(XGA_COLOR_MODE) {
	case M_LIN4:
		reg = (uint8_t)(val&0xf); break;
	case M_LIN8:
		reg = (uint8_t)(val&0xff); break;
	case M_LIN15:
	case M_LIN16:
		reg = (uint16_t)(val&0xffff); break;
	case M_LIN32:
		if (xga.control1 & 0x200)
			reg = (uint32_t)val;
		else if (xga.control1 & 0x10)
			reg = (reg&0x0000ffff)|((uint32_t)(val<<16));
		else
			reg = (reg&0xffff0000)|((uint32_t)(val&0x0000ffff));
		xga.control1 ^= 0x10;
		break;
	default:
		break;
	}
}

Bitu XGA_GetDualReg(uint32_t reg) {
	switch(XGA_COLOR_MODE) {
	case M_LIN4:
		return (uint8_t)(reg&0xf);
	case M_LIN8:
		return (uint8_t)(reg&0xff);
	case M_LIN15: case M_LIN16:
		return (uint16_t)(reg&0xffff);
	case M_LIN32:
		if (xga.control1 & 0x200) return reg;
		xga.control1 ^= 0x10;
		if (xga.control1 & 0x10) return reg&0x0000ffff;
		else return reg>>16;
	default:
		break;
	}
	return 0;
}

extern Bitu vga_read_p3da(Bitu port,Bitu iolen);

extern void vga_write_p3d4(Bitu port,Bitu val,Bitu iolen);
extern Bitu vga_read_p3d4(Bitu port,Bitu iolen);

extern void vga_write_p3d5(Bitu port,Bitu val,Bitu iolen);
extern Bitu vga_read_p3d5(Bitu port,Bitu iolen);

uint32_t XGA_MixVirgePixel(uint32_t srcpixel,uint32_t patpixel,uint32_t dstpixel,uint8_t rop) {
	switch (rop) {
		/* S3 ViRGE Integrated 3D Accelerator Appendix A Listing of Raster Operations. Common cases first. */
		case 0x00/*0           */: return 0;
		case 0x55/*Dn          */: return ~dstpixel;
		case 0x5A/*DPx         */: return dstpixel ^ patpixel;
		case 0x66/*DSx         */: return dstpixel ^ srcpixel;
		case 0x88/*DSa         */: return dstpixel & srcpixel;
		case 0xAA/*D           */: return dstpixel;
		case 0xCC/*S           */: return srcpixel;
		case 0xEE/*DSo         */: return dstpixel | srcpixel;
		case 0xF0/*P           */: return patpixel;
		case 0xFF/*1           */: return 0xFFFFFFFF;
		default:
			break;
	};

	/* Any ternary raster operation: bit (P*4 + S*2 + D) of the ROP code is the result for
	 * that combination of pattern, source and destination bits (Microsoft/S3 ROP3 encoding). */
	uint32_t r = 0;
	if (rop & 0x01) r |= ~patpixel & ~srcpixel & ~dstpixel;
	if (rop & 0x02) r |= ~patpixel & ~srcpixel &  dstpixel;
	if (rop & 0x04) r |= ~patpixel &  srcpixel & ~dstpixel;
	if (rop & 0x08) r |= ~patpixel &  srcpixel &  dstpixel;
	if (rop & 0x10) r |=  patpixel & ~srcpixel & ~dstpixel;
	if (rop & 0x20) r |=  patpixel & ~srcpixel &  dstpixel;
	if (rop & 0x40) r |=  patpixel &  srcpixel & ~dstpixel;
	if (rop & 0x80) r |=  patpixel &  srcpixel &  dstpixel;
	return r;
}

uint32_t XGA_VirgePatPixelMono(unsigned int x,unsigned int y) {
	const uint8_t rb = ((unsigned char*)(&xga.virge.bitblt.mono_pat))[y&7]; /* WARNING: Only works on little Endian CPUs */
	return (rb & (0x80 >> (x & 7))) ? xga.virge.bitblt.mono_pat_fgcolor : xga.virge.bitblt.mono_pat_bgcolor;
}

uint32_t XGA_VirgePatPixel(unsigned int x,unsigned int y) {
	switch((xga.virge.bitblt.command_set >> 2u) & 7u) {
		case 0: // 8 bit/pixel
			return xga.virge.colorpat.pat8[((y&7u)<<3u)+(x&7u)];
		case 1: // 16 bits/pixel
			return xga.virge.colorpat.pat16[((y&7u)<<3u)+(x&7u)];
		case 2: // 24/32 bits/pixel
			return *((uint32_t*)(&xga.virge.colorpat.pat8[(((y&7u)<<3u)+(x&7u))*3u])) & 0xFFFFFF;
		default:
			break;
	}

	return 0;
}

uint32_t XGA_ReadSourceVirgePixel(XGAStatus::XGA_VirgeState::reggroup &rset,unsigned int x,unsigned int y) {
	uint32_t memaddr;

	switch((rset.command_set >> 2u) & 7u) {
		case 0: // 8 bit/pixel
			memaddr = (uint32_t)((y * rset.src_stride) + x) + rset.src_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			return vga.mem.linear[memaddr];
			break;
		case 1: // 16 bits/pixel
			memaddr = (uint32_t)((y * rset.src_stride) + (x*2)) + rset.src_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			return *((uint16_t*)(vga.mem.linear+memaddr));
			break;
		case 2: // 24/32 bits/pixel
			memaddr = (uint32_t)((y * rset.src_stride) + (x*xga.virge.truecolor_bypp)) + rset.src_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			return *((uint32_t*)(vga.mem.linear+memaddr)) & xga.virge.truecolor_mask;
			break;
		default:
			break;
	}

	return 0;
}

uint32_t XGA_ReadDestVirgePixel(XGAStatus::XGA_VirgeState::reggroup &rset,unsigned int x,unsigned int y) {
	uint32_t memaddr;

	switch((rset.command_set >> 2u) & 7u) {
		case 0: // 8 bit/pixel
			memaddr = (uint32_t)((y * rset.dst_stride) + x) + rset.dst_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			return vga.mem.linear[memaddr];
			break;
		case 1: // 16 bits/pixel
			memaddr = (uint32_t)((y * rset.dst_stride) + (x*2)) + rset.dst_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			return *((uint16_t*)(vga.mem.linear+memaddr));
			break;
		case 2: // 24/32 bits/pixel
			memaddr = (uint32_t)((y * rset.dst_stride) + (x*xga.virge.truecolor_bypp)) + rset.dst_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			return *((uint32_t*)(vga.mem.linear+memaddr)) & xga.virge.truecolor_mask;
			break;
		default:
			break;
	}

	return 0;
}

void XGA_DrawVirgePixel(XGAStatus::XGA_VirgeState::reggroup &rset,unsigned int x,unsigned int y,uint32_t c) {
	uint32_t memaddr;

	if (!(rset.command_set & 0x20)) return; /* bit 5 draw enable == 0 means don't update screen */

	/* Need to zero out all unused bits in modes that have any (15-bit or "32"-bit -- the last
	   one is actually 24-bit. Without this step there may be some graphics corruption (mainly,
	   during windows dragging. */
	switch((rset.command_set >> 2u) & 7u) {
		case 0: // 8 bit/pixel
			memaddr = (uint32_t)((y * rset.dst_stride) + x) + rset.dst_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			vga.mem.linear[memaddr] = (uint8_t)c;
			break;
		case 1: // 16 bits/pixel
			memaddr = (uint32_t)((y * rset.dst_stride) + (x*2)) + rset.dst_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			*((uint16_t*)(vga.mem.linear+memaddr)) = (uint16_t)(c&0xffff);
			break;
		case 2: // 24/32 bits/pixel
			memaddr = (uint32_t)((y * rset.dst_stride) + (x*xga.virge.truecolor_bypp)) + rset.dst_base;
			if (GCC_UNLIKELY(memaddr >= vga.mem.memsize)) break;
			if (xga.virge.truecolor_mask == 0xFFFFFFFFu) {
				*((uint32_t*)(vga.mem.linear+memaddr)) = (uint32_t)c;
			}
			else {
				vga.mem.linear[memaddr+0] = (uint8_t)c;
				vga.mem.linear[memaddr+1] = (uint8_t)(c >> 8u);
				vga.mem.linear[memaddr+2] = (uint8_t)(c >> 16u);
			}
			break;
		default:
			break;
	}
}

inline void XGA_DrawVirgePixelCR(XGAStatus::XGA_VirgeState::reggroup &rset,unsigned int x,unsigned int y,uint32_t c) {
	if (rset.command_set & 2) { /* clip enable */
		if (x >= rset.left_clip && x <= rset.right_clip && y >= rset.top_clip && y <= rset.bottom_clip)
			XGA_DrawVirgePixel(rset,x,y,c);
	}
	else {
		XGA_DrawVirgePixel(rset,x,y,c);
	}
}

void XGA_ViRGE_BitBlt_xferport(uint32_t val) {
	uint32_t srcpixel,mixpixel,dstpixel,patpixel;
	uint8_t valbytes = 4;
	unsigned int x,y;
	uint8_t msk;

//	LOG_MSG("BitBlt write %08x",(unsigned int)val);

	if (xga.virge.bitbltstate.itf_buffer_initskip > 0) {
		assert(valbytes >= xga.virge.bitbltstate.itf_buffer_initskip);
		valbytes -= xga.virge.bitbltstate.itf_buffer_initskip;
		val >>= (uint64_t)(8u * xga.virge.bitbltstate.itf_buffer_initskip);
		xga.virge.bitbltstate.itf_buffer_initskip = 0;
	}

	assert(xga.virge.bitbltstate.itf_buffer_bytecount <= 4u); /* we should be flushing data */

	if (xga.virge.bitbltstate.itf_buffer_bytecount > 0) {
		xga.virge.bitbltstate.itf_buffer |= ((uint64_t)val) << (8u * xga.virge.bitbltstate.itf_buffer_bytecount);
		xga.virge.bitbltstate.itf_buffer_bytecount += valbytes;
	}
	else {
		xga.virge.bitbltstate.itf_buffer = (uint64_t)val;
		xga.virge.bitbltstate.itf_buffer_bytecount = valbytes;
	}

	/* shifted in, write it out now */
	x = xga.virge.bitblt.rect_dst_x;
	y = xga.virge.bitblt.rect_dst_y;

	if (xga.virge.imgxferport->command_set & 0x40) {
		/* mono image bitmap */
		assert(xga.virge.bitbltstate.src_xrem != 0);
		while (xga.virge.bitbltstate.itf_buffer_bytecount > 0) {
#if 0
			LOG_MSG("BitBlt mono t=%u x=%u y=%u srm=%u/%u sw=%u patb=%02x srcb=%02x ctrl=%08x",
				(xga.virge.imgxferport->command_set & 0x200) ? 1 : 0,
				x,y,xga.virge.bitbltstate.src_xrem,xga.virge.bitbltstate.src_stride,
				xga.virge.bitblt.rect_width,
				pb,(uint8_t)xga.virge.bitbltstate.itf_buffer & 0xFFu,
				xga.virge.bitblt.command_set);
#endif

			msk = 0x80u;
			if (xga.virge.imgxferport->command_set & 0x100) { /* mono pattern, mono bitmap */
				if (xga.virge.imgxferport->command_set & 0x200) { /* transparent */
					do {
						if (xga.virge.bitbltstate.src_drem > 0) {
							if ((uint8_t)xga.virge.bitbltstate.itf_buffer & msk) {
								srcpixel = xga.virge.bitblt.src_fgcolor;
								dstpixel = XGA_ReadDestVirgePixel(xga.virge.bitblt,x,y);
								patpixel = XGA_VirgePatPixelMono(x,y);
								mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(xga.virge.bitblt.command_set>>17u)&0xFFu);
								XGA_DrawVirgePixelCR(xga.virge.bitblt,x,y,mixpixel);
							}
							xga.virge.bitbltstate.src_drem--;
						}

						msk >>= 1u;
						x++;
					} while (msk != 0u);
				}
				else {
					do {
						if (xga.virge.bitbltstate.src_drem > 0) {
							srcpixel = ((uint8_t)xga.virge.bitbltstate.itf_buffer & msk) ? xga.virge.bitblt.src_fgcolor : xga.virge.bitblt.src_bgcolor;
							dstpixel = XGA_ReadDestVirgePixel(xga.virge.bitblt,x,y);
							patpixel = XGA_VirgePatPixelMono(x,y);
							mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(xga.virge.bitblt.command_set>>17u)&0xFFu);
							XGA_DrawVirgePixelCR(xga.virge.bitblt,x,y,mixpixel);
							xga.virge.bitbltstate.src_drem--;
						}

						msk >>= 1u;
						x++;
					} while (msk != 0u);
				}
			}
			else { /* color pattern, mono bitmap */
				if (xga.virge.imgxferport->command_set & 0x200) { /* transparent */
					do {
						if (xga.virge.bitbltstate.src_drem > 0) {
							if ((uint8_t)xga.virge.bitbltstate.itf_buffer & msk) {
								srcpixel = xga.virge.bitblt.src_fgcolor;
								dstpixel = XGA_ReadDestVirgePixel(xga.virge.bitblt,x,y);
								patpixel = XGA_VirgePatPixel(x,y);
								mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(xga.virge.bitblt.command_set>>17u)&0xFFu);
								XGA_DrawVirgePixelCR(xga.virge.bitblt,x,y,mixpixel);
							}
							xga.virge.bitbltstate.src_drem--;
						}

						msk >>= 1u;
						x++;
					} while (msk != 0u);
				}
				else {
					do {
						if (xga.virge.bitbltstate.src_drem > 0) {
							srcpixel = ((uint8_t)xga.virge.bitbltstate.itf_buffer & msk) ? xga.virge.bitblt.src_fgcolor : xga.virge.bitblt.src_bgcolor;
							dstpixel = XGA_ReadDestVirgePixel(xga.virge.bitblt,x,y);
							patpixel = XGA_VirgePatPixel(x,y);
							mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(xga.virge.bitblt.command_set>>17u)&0xFFu);
							XGA_DrawVirgePixelCR(xga.virge.bitblt,x,y,mixpixel);
							xga.virge.bitbltstate.src_drem--;
						}

						msk >>= 1u;
						x++;
					} while (msk != 0u);
				}
			}

			xga.virge.bitbltstate.itf_buffer >>= (uint64_t)8;
			xga.virge.bitbltstate.itf_buffer_bytecount--;
			xga.virge.bitbltstate.src_xrem--;

			if (xga.virge.bitbltstate.src_xrem == 0) {
				if (y == xga.virge.bitbltstate.stopy) {
					xga.virge.bitbltstate.itf_buffer_bytecount = 0;
					xga.virge.bitbltstate.itf_buffer = 0;
					xga.virge.imgxferportfunc = NULL;
					xga.virge.imgxferport = NULL;
					break;
				}
				else {
					xga.virge.bitbltstate.src_drem = xga.virge.bitblt.rect_width;
					xga.virge.bitbltstate.src_xrem = xga.virge.bitbltstate.src_stride;
					x = xga.virge.bitbltstate.startx;
					y++;
				}
			}
		}
	}
	else {
		uint32_t bypmsk = 0x000000FF;
		unsigned char bypp = 1;

		switch((xga.virge.bitblt.command_set >> 2u) & 7u) {
			case 1: bypp = 2u; bypmsk = 0x0000FFFF; break; // 16 bits/pixel
			case 2: bypp = xga.virge.truecolor_bypp; bypmsk = xga.virge.truecolor_mask; break; // 24/32 bits/pixel
			default: break;
		}

		/* color image bitmap */
		assert(xga.virge.bitbltstate.src_xrem != 0);
		while (xga.virge.bitbltstate.itf_buffer_bytecount >= bypp) {
#if 0
			LOG_MSG("BitBlt color t=%u x=%u y=%u srm=%u/%u sw=%u patb=%02x srcb=%02x ctrl=%08x",
				(xga.virge.imgxferport->command_set & 0x200) ? 1 : 0,
				x,y,xga.virge.bitbltstate.src_xrem,xga.virge.bitbltstate.src_stride,
				xga.virge.bitblt.rect_width,
				pb,(uint8_t)xga.virge.bitbltstate.itf_buffer & 0xFFu,
				xga.virge.bitblt.command_set);
#endif

			/* Transparent color image transfers leave the destination alone wherever the image color
			 * matches the source foreground color. Per the datasheet this works for 8 and 16 bits/pixel
			 * but not 24 bits/pixel, where the TP bit is ignored. */
			const bool transparent = (xga.virge.imgxferport->command_set & 0x200) && bypp <= 2;

			if (xga.virge.bitbltstate.src_drem > 0) {
				srcpixel = (uint32_t)xga.virge.bitbltstate.itf_buffer & bypmsk;
				if (!transparent || srcpixel != (xga.virge.bitblt.src_fgcolor & bypmsk)) {
					dstpixel = XGA_ReadDestVirgePixel(xga.virge.bitblt,x,y);
					if (xga.virge.imgxferport->command_set & 0x100) /* mono pattern, color bitmap */
						patpixel = XGA_VirgePatPixelMono(x,y);
					else /* color pattern, color bitmap */
						patpixel = XGA_VirgePatPixel(x,y);
					mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(xga.virge.bitblt.command_set>>17u)&0xFFu);
					XGA_DrawVirgePixelCR(xga.virge.bitblt,x,y,mixpixel);
				}
				xga.virge.bitbltstate.src_drem--;
			}

			x++;

			xga.virge.bitbltstate.itf_buffer >>= (uint64_t)(8u * bypp);
			xga.virge.bitbltstate.itf_buffer_bytecount -= bypp;
			xga.virge.bitbltstate.src_xrem -= bypp;

			if (xga.virge.bitbltstate.src_xrem < bypp) {
				if (y == xga.virge.bitbltstate.stopy) {
					xga.virge.bitbltstate.itf_buffer_bytecount = 0;
					xga.virge.bitbltstate.itf_buffer = 0;
					xga.virge.imgxferportfunc = NULL;
					xga.virge.imgxferport = NULL;
					break;
				}
				else {
					if (xga.virge.bitbltstate.src_xrem > 0) {
						if (xga.virge.bitbltstate.src_xrem > xga.virge.bitbltstate.itf_buffer_bytecount) {
							xga.virge.bitbltstate.src_xrem -= xga.virge.bitbltstate.itf_buffer_bytecount;
							xga.virge.bitbltstate.itf_buffer_initskip = xga.virge.bitbltstate.src_xrem;
							break;
						}
						else {
							xga.virge.bitbltstate.itf_buffer >>= (uint64_t)(8u * xga.virge.bitbltstate.src_xrem);
							xga.virge.bitbltstate.itf_buffer_bytecount -= xga.virge.bitbltstate.src_xrem;
						}
					}

					xga.virge.bitbltstate.src_drem = xga.virge.bitblt.rect_width;
					xga.virge.bitbltstate.src_xrem = xga.virge.bitbltstate.src_stride;
					x = xga.virge.bitbltstate.startx;
					y++;
				}
			}
		}
	}

	xga.virge.bitblt.rect_dst_x = x;
	xga.virge.bitblt.rect_dst_y = y;
}

void XGA_ViRGE_BitBlt(XGAStatus::XGA_VirgeState::reggroup &rset) {
	uint32_t srcpixel,mixpixel,dstpixel,patpixel;

	if (rset.command_set & 0x80) { /* data will be coming in from the image transfer port */
		xga.virge.imgxferport = &rset;
		xga.virge.imgxferportfunc = XGA_ViRGE_BitBlt_xferport;

		xga.virge.bitbltstate.itf_buffer = 0;
		xga.virge.bitbltstate.itf_buffer_bytecount = 0;
		xga.virge.bitbltstate.itf_buffer_initskip = (rset.command_set >> 12u) & 3u;
		xga.virge.bitbltstate.startx = rset.rect_dst_x;
		xga.virge.bitbltstate.starty = rset.rect_dst_y;
		xga.virge.bitbltstate.stopy = rset.rect_dst_y + rset.rect_height - 1u;
		if (rset.command_set & 0x40) {
			/* mono image */
			xga.virge.bitbltstate.src_stride = (rset.rect_width + 7u) / 8u;
		}
		else {
			/* color image */
			xga.virge.bitbltstate.src_stride = rset.rect_width;
			switch((rset.command_set >> 2u) & 7u) {
				case 1: xga.virge.bitbltstate.src_stride *= 2u; break; // 16 bits/pixel
				case 2: xga.virge.bitbltstate.src_stride *= xga.virge.truecolor_bypp; break; // 24/32 bits/pixel
				default: break;
			}
		}

		switch((rset.command_set >> 10u) & 3u) {
			case 1: xga.virge.bitbltstate.src_stride = (xga.virge.bitbltstate.src_stride + 1u) & (~1u); break; // WORD align
			case 2: xga.virge.bitbltstate.src_stride = (xga.virge.bitbltstate.src_stride + 3u) & (~3u); break; // DWORD align
			default: break;
		}

		xga.virge.bitbltstate.src_drem = xga.virge.bitblt.rect_width;
		xga.virge.bitbltstate.src_xrem = xga.virge.bitbltstate.src_stride;

		if (xga.virge.bitbltstate.src_stride == 0) {
			xga.virge.imgxferport = NULL;
			xga.virge.imgxferportfunc = NULL;
		}
	}
	else { /* source data is video memory */
		xga.virge.imgxferport = NULL;
		xga.virge.imgxferportfunc = NULL;

		/* NTS: The datasheet says the TP (transparent) bit is only effective for image transfers
		 *      (bit 7 IDS set), so a VRAM to VRAM BitBlt is always opaque. This used to draw nothing. */
		{
			unsigned int sxa,sya;
			unsigned int rx,ry;
			unsigned int dx,dy;
			unsigned int ex,ey;
			unsigned int sx,sy;
			unsigned int x,y;

			if (xga.virge.bitblt.rect_width != 0 && xga.virge.bitblt.rect_height != 0) {
				if (!(xga.virge.bitblt.command_set & (1u << 25u))) {
					/* X-negative */
					rx = -1;
					dx = xga.virge.bitblt.rect_dst_x;
					ex = xga.virge.bitblt.rect_dst_x - (xga.virge.bitblt.rect_width - 1);
					if ((int)ex < 0) ex = 0;
				}
				else {
					rx = 1;
					dx = xga.virge.bitblt.rect_dst_x;
					ex = xga.virge.bitblt.rect_dst_x + (xga.virge.bitblt.rect_width - 1);
				}

				if (!(xga.virge.bitblt.command_set & (1u << 26u))) {
					/* Y-negative */
					ry = -1;
					dy = xga.virge.bitblt.rect_dst_y;
					ey = xga.virge.bitblt.rect_dst_y - (xga.virge.bitblt.rect_height - 1);
					if ((int)ey < 0) ey = 0;
				}
				else {
					ry = 1;
					dy = xga.virge.bitblt.rect_dst_y;
					ey = xga.virge.bitblt.rect_dst_y + (xga.virge.bitblt.rect_height - 1);
				}

				sxa = xga.virge.bitblt.rect_src_x - xga.virge.bitblt.rect_dst_x;
				sya = xga.virge.bitblt.rect_src_y - xga.virge.bitblt.rect_dst_y;

				sy = dy + sya;
				y = dy;
				do {
					sx = dx + sxa;
					x = dx;
					do {
						srcpixel = XGA_ReadSourceVirgePixel(xga.virge.bitblt,sx,sy);
						dstpixel = XGA_ReadDestVirgePixel(xga.virge.bitblt,x,y);

						if (xga.virge.bitblt.command_set & 0x100)
							patpixel = XGA_VirgePatPixelMono(x,y);
						else
							patpixel = XGA_VirgePatPixel(x,y);

						mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(xga.virge.bitblt.command_set>>17u)&0xFFu);
						XGA_DrawVirgePixelCR(xga.virge.bitblt,x,y,mixpixel);

						if (x == ex) break;
						sx += rx;
						x += rx;
					} while (1);

					if (y == ey) break;
					sy += ry;
					y += ry;
				} while (1);
			}
		}
	}
}

void XGA_ViRGE_DrawRect(XGAStatus::XGA_VirgeState::reggroup &rset) {
	uint32_t srcpixel,mixpixel,dstpixel,patpixel;
	unsigned int bex,bey,enx,eny;/*inclusive*/
	unsigned int x,y;
	unsigned char rb;

	if (rset.rect_width == 0 || rset.rect_height == 0)
		return;

	bex = rset.rect_dst_x;
	bey = rset.rect_dst_y;
	enx = bex + rset.rect_width - 1;
	eny = bey + rset.rect_height -1;

	if (rset.command_set & 2) { /* hardware clipping enable */
		if (bex < rset.left_clip)
			bex = rset.left_clip;
		if (bey < rset.top_clip)
			bey = rset.top_clip;
		if (enx > rset.right_clip)
			enx = rset.right_clip;
		if (eny > rset.bottom_clip)
			eny = rset.bottom_clip;
	}

	// NTS: I don't know if the monochrome pattern is being drawn properly because I can't get Windows 3.1
	//      to use this case for anything other than solid color rectangles. I don't know if I am reading
	//      out the monochrome pattern correctly here. --J.C.

	// NTS: always use mono pattern as documented by S3.
	//      Command set MP bit must be set anyway.
	for (y=bey;y <= eny;y++) {
		rb = ((unsigned char*)(&rset.mono_pat))[(y-rset.rect_dst_y)&7]; /* WARNING: Only works on little Endian CPUs */
		if (bex != rset.rect_dst_x) {
			unsigned char r = (bex - rset.rect_dst_x) & 7;
			if (r != 0) rb = (rb << r) | (rb >> (8 - r));
		}

		if (rset.command_set & 0x200) { /* TP - Transparent */
			for (x=bex;x <= enx;x++) {
				if (rb & 0x80) {
					srcpixel = rset.mono_pat_fgcolor;
					dstpixel = XGA_ReadDestVirgePixel(rset,x,y);
					patpixel = rset.mono_pat_fgcolor/*See notes*/;
					mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(rset.command_set>>17u)&0xFFu);
					XGA_DrawVirgePixel(rset,x,y,mixpixel);
				}
				rb = (rb << 1u) | (rb >> 7u);
			}
		}
		else {
			for (x=bex;x <= enx;x++) {
				srcpixel = (rb & 0x80) ? rset.mono_pat_fgcolor : rset.mono_pat_bgcolor;
				dstpixel = XGA_ReadDestVirgePixel(rset,x,y);
				patpixel = rset.mono_pat_fgcolor/*See notes*/;
				mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(rset.command_set>>17u)&0xFFu);
				XGA_DrawVirgePixel(rset,x,y,mixpixel);
				rb = (rb << 1u) | (rb >> 7u);
			}
		}
	}

	/* NTS: From the S3 datasheet "Command Set Register": "The full range of 256 ROPs are available for BitBlt. Other operations like Rectangle, Line, etc.
	 *      can only use a subset of the ROPs that does not have a source. When a ROP contains a pattern, the pattern must be mono and the hardware forces
	 *      the pattern value to the pattern foreground color regardless of the values programmed in the Mono Pattern registers."
	 *
	 *      True to this statement, Windows 3.1 Virge drivers like to issue XGA rectangle commands with the ROP set to 0xF0 (pattern fill) when drawing
	 *      solid color rectangles. */

	rset.rect_dst_x = enx + 1;
	rset.rect_dst_y = eny + 1;
}

void XGA_ViRGE_BitBlt_Execute(bool commandwrite) {
	auto &rset = xga.virge.bitblt;

	xga.virge.imgxferport = NULL;
	xga.virge.imgxferportfunc = NULL;

	if (commandwrite)
		rset.command_execute_on_register = 0;

	switch ((rset.command_set >> 27u) & 0x1F) { /* bits [31:31] 3D command if set, 2D else. bits [30:27] command */
		case 0x00: /* 2D BitBlt */
			XGA_ViRGE_BitBlt(rset);
			break;
		case 0x02: /* 2D Rectangle Fill */
			XGA_ViRGE_DrawRect(rset);
			break;
		case 0x0F: /* NOP */
			break;
		default:
			LOG(LOG_VGA,LOG_DEBUG)("BitBlt unhandled command %08x",(unsigned int)rset.command_set);
			break;
	}
}

void XGA_ViRGE_BitBlt_Execute_deferred(void) {
	auto &rset = xga.virge.bitblt;

	xga.virge.imgxferport = NULL;
	xga.virge.imgxferportfunc = NULL;
	switch ((rset.command_set >> 27u) & 0x1F) { /* bits [31:31] 3D command if set, 2D else. bits [30:27] command */
		case 0x00: /* 2D BitBlt */
		case 0x02: /* 2D Rectangle Fill */
			rset.command_execute_on_register = 0x010C; /* A50C, etc */
			break;
		default:
			if (rset.command_set & (1u << 31u))
				LOG(LOG_VGA,LOG_DEBUG)("BitBlt execute 3D unhandled command %08x def",(unsigned int)rset.command_set);
			else
				LOG(LOG_VGA,LOG_DEBUG)("BitBlt execute 2D unhandled command %08x def",(unsigned int)rset.command_set);
			rset.command_execute_on_register = 0;
			break;
	};
}

struct VIRGELineDDA {
	int32_t		xf,xdelta;	/* 1<<20 X delta and fractional */

	void		adv(void);
	int		read_xtr(void);
};

void VIRGELineDDA::adv(void) {
	xf += xdelta;
}

int VIRGELineDDA::read_xtr(void) {
	return xf >> 20;
}

void XGA_ViRGE_DrawLine(XGAStatus::XGA_VirgeState::reggroup &rset) {
	uint32_t srcpixel,mixpixel,dstpixel,patpixel;
	int y,x,ycount,xend,xto,xdir,xstart;
	unsigned int safety;
	VIRGELineDDA ldda;

	/* NTS: The Windows 98 S3 ViRGE driver never sets the stride through the line2d registers.
	 *      It doesn't have to: the base, stride and clip registers are shared by all 2D commands
	 *      (see XGA_Write), so rset already holds what was programmed through the BitBLT registers. */

	xdir = (rset.lindrawcounty & 0x80000000u) ? 1/*left to right*/ : -1/*right to left*/;
	ycount = (int)(rset.lindrawcounty & 0x1FFFu); /* bits [10:0] */
	y = (int)(rset.lindrawstarty & 0x1FFFu); /* bits [10:0] */
	ldda.xf = rset.lindrawstartx; /* S11.20 fixed point signed, 1.0 = 1 << 20 */
	ldda.xdelta = rset.lindrawxdelta; /* S11.20 fixed point signed, 1.0 = 1 << 20      -(dX / dY) */
	xend = (int)rset.lindrawend1;/*last pixel*/
	xstart = (int)rset.lindrawend0;/*first pixel*/

	// unused for now
	(void)safety;

	/* S3 ViRGE Integrated 3D Accelerator [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20ViRGE%20Integrated%203D%20Accelerator%20%281996%2d08%29%2epdf]
	 * PDF page 238 Line Draw X Start Register.
	 *
	 * For X major line, +XDELTA, value = (x1 << 20) + (XDELTA/2)
	 * For X major line, -XDELTA, value = (x1 << 20) + (XDELTA/2) + ((1 << 20) - 1)
	 * For Y major line, value = x1 << 20
	 *
	 * NTS: Windows 3.1 S3 ViRGE drivers use (x1 << 20) + (1 << 19) equiv (x1 + 0.5) for Y major lines.
	 *
	 * Line Draw X Delta Register: XDELTA = -(changeInX << 20) / changeInY
	 *
	 * Also notice that based on how this line rendering works, is it vital to turn on
	 * clipping and set the clip region to the area you intend for the line to sit within,
	 * else when changeInX is large and changeInY is small, the line segment will extend
	 * some pixels past the end pixel. So in reality the XDELTA and start X registers
	 * describe horizontal line segments that extend slightly past the clipping region.
	 * At least that's how the Windows 3.1 treats this hardware acceleration function. */

	x = xstart;
#if 0//DEBUG
	LOG(LOG_VGA,LOG_DEBUG)("TODO: ViRGE Line Draw xdir=%d src_base=%x dst_base=%x ycount=%d y=%d xf=%d(%.3f) xdelta=%d(%.3f) xstart=%d xend=%d x=%d cmd=%x lc=%d rc=%d tc=%d bc=%d sstr=%d dstr=%d",
		xdir,rset.src_base,rset.dst_base,ycount,y,ldda.xf,(double)ldda.xf / (1<<20),ldda.xdelta,(double)ldda.xdelta / (1<<20),xstart,xend,x,rset.command_set,
		rset.left_clip,rset.right_clip,rset.top_clip,rset.bottom_clip,
		rset.src_stride,rset.dst_stride);
#endif

	/* NTS: Drawing completely horizontal lines according to S3 documentation:
	 *      - Set XDELTA to 0, as if changeInY == 0
	 *
	 *      Drawing completely horizontal lines, Windows 3.1 style (ViRGE drivers);
	 *      - Set ycount == 1, XDELTA to (xend + 1 - xstart) without the 20-bit shift, which
	 *        is then a value that is very close to zero, but not quite you lazy hack of a driver.
	 *        xstart <= x <= xend are the extents of the horizontal line to draw.
	 *
	 *      Note that small to zero XDELTA values ALSO represent a vertical or near vertical line,
	 *      so that value alone isn't enough to determine if we're being asked to draw horizontal
	 *      lines, however when Windows 3.1 does it, ycount == 1, XDELTA is some small value,
	 *      XF is right in the middle of xstart-xend, and xstart-end are far wider than one pixel.
	 *      Not sure by what logic or special case S3 would have handled horizontal lines here.
	 *      Based on driver behavior, if the intent was to draw a 1-pixel high vertical line,
	 *      then the xstart/xend values would equal (xf >> 20) without any additional room. */

	if (ycount <= 1) {
		do {
			if ((xdir > 0 && x > xend) || (xdir < 0 && x < xend)) break;
			srcpixel = 0;
			dstpixel = XGA_ReadDestVirgePixel(rset,x,y);
			patpixel = rset.mono_pat_fgcolor/*See notes*/;
			mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(rset.command_set>>17u)&0xFFu);
			XGA_DrawVirgePixelCR(rset,x,y,mixpixel);
			x += xdir;
		} while (1);
	}
	else if (ldda.xdelta >= -(1 << 20) && ldda.xdelta <= (1 << 20)) { // Y-major
		/* NTS: xstart/xend must be considered to render Y-major lines correctly when the guest driver
		 *      wants to draw a line but omit the last pixel when drawing line segments of a polygon or shape.
		 *      This is needed to correctly render the shape in progress for example when drawing circles or
		 *      rounded rectangles in Microsoft Word (uses XOR raster operation), and to render curves in
		 *      Windows 98 correctly (Curves And Colors screen saver). Without the option to NOT render the
		 *      last pixel, XOR-based poly lines will be missing pixels, since the overlapping pixels cancel
		 *      each other out. */

		/* check: xstart skip last pixel, when drawing a line going downard, with XGA hardware that only draws upward */
		x = ldda.read_xtr();
		if ((xdir > 0 && x < xstart) || (xdir < 0 && x > xstart)) {
			ldda.adv();
			ycount--;
			y--;
		}

		while (ycount > 0) {
			x = ldda.read_xtr();
			if (ycount == 1) { /* check: xend skip last pixel, when drawing a line going upward */
				if ((xdir > 0 && x > xend) || (xdir < 0 && x < xend)) {
					break;
				}
			}

			srcpixel = 0;
			dstpixel = XGA_ReadDestVirgePixel(rset,x,y);
			patpixel = rset.mono_pat_fgcolor/*See notes*/;
			mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(rset.command_set>>17u)&0xFFu);
			XGA_DrawVirgePixelCR(rset,x,y,mixpixel);
			ldda.adv();
			y--;

			/* lines are drawn bottom-up */
			ycount--;
		}
	}
	else if (ldda.xdelta >= 0) { // X-major going to the left (draws bottom up, remember?)
		while (ycount > 0) {
			xto = ldda.read_xtr();
			while (x <= xto) {
				if (x >= xstart && x <= xend) {
					srcpixel = 0;
					dstpixel = XGA_ReadDestVirgePixel(rset,x,y);
					patpixel = rset.mono_pat_fgcolor/*See notes*/;
					mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(rset.command_set>>17u)&0xFFu);
					XGA_DrawVirgePixelCR(rset,x,y,mixpixel);
				}

				x++;
			}
			ldda.adv();
			y--;

			/* lines are drawn bottom-up */
			ycount--;
		}
	}
	else { // X-major going to the right, xdelta < 0 (draws bottom up, remember?)
		std::swap(xstart,xend);
		while (ycount > 0) {
			xto = ldda.read_xtr();
			while (x >= xto) {
				if (x >= xstart && x <= xend) {
					srcpixel = 0;
					dstpixel = XGA_ReadDestVirgePixel(rset,x,y);
					patpixel = rset.mono_pat_fgcolor/*See notes*/;
					mixpixel = XGA_MixVirgePixel(srcpixel,patpixel,dstpixel,(rset.command_set>>17u)&0xFFu);
					XGA_DrawVirgePixelCR(rset,x,y,mixpixel);
				}

				x--;
			}
			ldda.adv();
			y--;

			/* lines are drawn bottom-up */
			ycount--;
		}
	}
}

void XGA_ViRGE_Line2D_Execute(bool commandwrite) {
	auto &rset = xga.virge.line2d;

	xga.virge.imgxferport = NULL;
	xga.virge.imgxferportfunc = NULL;

	if (commandwrite)
		rset.command_execute_on_register = 0;

	switch ((rset.command_set >> 27u) & 0x1F) { /* bits [31:31] 3D command if set, 2D else. bits [30:27] command */
		case 0x03: /* 2D Line Draw */
			XGA_ViRGE_DrawLine(rset);
			break;
		case 0x0F: /* NOP */
			break;
		default:
			LOG(LOG_VGA,LOG_DEBUG)("Line2D unhandled command %08x",(unsigned int)rset.command_set);
			break;
	}
}

void XGA_ViRGE_Line2D_Execute_deferred(void) {
	auto &rset = xga.virge.line2d;

	xga.virge.imgxferport = NULL;
	xga.virge.imgxferportfunc = NULL;
	switch ((rset.command_set >> 27u) & 0x1F) { /* bits [31:31] 3D command if set, 2D else. bits [30:27] command */
		case 0x03: /* 2D Line Draw */
			rset.command_execute_on_register = 0x017C; /* A97C, etc */
			break;
		default:
			if (rset.command_set & (1u << 31u))
				LOG(LOG_VGA,LOG_DEBUG)("Line2D execute 3D unhandled command %08x def",(unsigned int)rset.command_set);
			else
				LOG(LOG_VGA,LOG_DEBUG)("Line2D execute 2D unhandled command %08x def",(unsigned int)rset.command_set);
			rset.command_execute_on_register = 0;
			break;
	};
}

/* 2D polygon (trapezoid) fill. S3 ViRGE datasheet section 15.4.4 "Polygon Fill" and the PYCNT register:
 * the engine keeps a left and a right edge accumulator (S11.20) and fills every scanline between them,
 * bottom up. Bits 29/28 of PYCNT reload the left/right accumulator from PLXSTART/PRXSTART, so that
 * consecutive trapezoids of one polygon only need to respecify the edge that changed. Like the other
 * non-BitBLT operations only the ROP and clipping apply, and a pattern in the ROP is forced to the
 * pattern foreground color. */
void XGA_ViRGE_DrawPoly(XGAStatus::XGA_VirgeState::reggroup &rset) {
	uint32_t mixpixel,dstpixel;
	int y,ycount;

	if (rset.polyycount & (1u << 28u)) rset.polyredge = rset.polyrxstart;
	if (rset.polyycount & (1u << 29u)) rset.polyledge = rset.polylxstart;

	ycount = (int)(rset.polyycount & 0x7FFu);
	y = (int)(rset.polyystart & 0x7FFu);

	while (ycount > 0) {
		int x = rset.polyledge >> 20;
		int xend = rset.polyredge >> 20;
		if (x > xend) std::swap(x,xend);
		if (xend - x > 4095) xend = x + 4095;

		for (;x <= xend;x++) {
			if (x < 0) continue;
			dstpixel = XGA_ReadDestVirgePixel(rset,(unsigned int)x,(unsigned int)y);
			mixpixel = XGA_MixVirgePixel(0,rset.mono_pat_fgcolor/*See notes*/,dstpixel,(rset.command_set>>17u)&0xFFu);
			XGA_DrawVirgePixelCR(rset,(unsigned int)x,(unsigned int)y,mixpixel);
		}

		rset.polyledge += rset.polyldx;
		rset.polyredge += rset.polyrdx;
		y = (y - 1) & 0x7FF;
		ycount--;
	}

	rset.polyystart = (uint32_t)y;
}

void XGA_ViRGE_Poly2D_Execute(bool commandwrite) {
	auto &rset = xga.virge.poly2d;

	xga.virge.imgxferport = NULL;
	xga.virge.imgxferportfunc = NULL;

	if (commandwrite)
		rset.command_execute_on_register = 0;

	switch ((rset.command_set >> 27u) & 0x1F) { /* bits [31:31] 3D command if set, 2D else. bits [30:27] command */
		case 0x05: /* 2D Polygon Fill */
			XGA_ViRGE_DrawPoly(rset);
			break;
		case 0x0F: /* NOP */
			break;
		default:
			LOG(LOG_VGA,LOG_DEBUG)("Poly2D unhandled command %08x",(unsigned int)rset.command_set);
			break;
	}
}

void XGA_ViRGE_Poly2D_Execute_deferred(void) {
	auto &rset = xga.virge.poly2d;

	xga.virge.imgxferport = NULL;
	xga.virge.imgxferportfunc = NULL;
	switch ((rset.command_set >> 27u) & 0x1F) { /* bits [31:31] 3D command if set, 2D else. bits [30:27] command */
		case 0x05: /* 2D Polygon Fill */
			rset.command_execute_on_register = 0x017C; /* AD7C */
			break;
		default:
			if (rset.command_set & (1u << 31u))
				LOG(LOG_VGA,LOG_DEBUG)("Poly2D execute 3D command %08x def",(unsigned int)rset.command_set);
			else
				LOG(LOG_VGA,LOG_DEBUG)("Poly2D execute 2D command %08x def",(unsigned int)rset.command_set);
			rset.command_execute_on_register = 0;
			break;
	};
}

/* apply a register setter to all three ViRGE 2D register groups (see the NTS in XGA_Write) */
#define XGA_VIRGE_2D_ALL(setter) do { \
		xga.virge.bitblt.setter; \
		xga.virge.line2d.setter; \
		xga.virge.poly2d.setter; \
	} while (0)

bool S3D_Write(Bitu port, uint32_t val, Bitu len);
bool S3D_Read(Bitu port, Bitu len, uint32_t &val);
void S3D_Reset(void);
void XGA_Write(Bitu port, Bitu val, Bitu len);

/* S3 Trio64V+/ViRGE new MMIO: the VGA registers 3B0h-3DFh are also at MMIO offsets 83B0h-83DFh
 * (ViRGE/VX datasheet, Table 15-1). 83D4h, 83D5h and 83DAh have their own cases in XGA_Write and
 * XGA_Read. The Windows 98 S3V.DRV reads SR10/SR11 (MCLK) and SR18 through 83C4h/83C5h when it
 * decides whether to offer the DirectDraw overlay; reading FFh there turned the overlay off. */
static bool XGA_IsVGARegMMIO(Bitu port) {
	return port >= 0x83B0 && port < 0x83E0 && (s3Card == S3_Trio64V || s3Card >= S3_ViRGE);
}

static void XGA_VGARegMMIOWrite(Bitu port, Bitu val, Bitu len) {
	for (Bitu i=0;i < len && (port+i) < 0x83E0;i++)
		IO_WriteB(0x300u + ((port+i) & 0xFFu), (uint8_t)(val >> (i * 8u)));
}

static Bitu XGA_VGARegMMIORead(Bitu port, Bitu len) {
	Bitu r = 0;
	for (Bitu i=0;i < len;i++) {
		const Bitu b = ((port+i) < 0x83E0) ? IO_ReadB(0x300u + ((port+i) & 0xFFu)) : 0xFFu;
		r |= b << (i * 8u);
	}
	return r;
}

/* Set interrupt status bits in the ViRGE Subsystem Status register (MM8504 read, bits 6-0).
 * FIXME: The PCI interrupt line is not asserted even if the matching enable bit is set;
 *        software that polls the status bits (such as the S3D Toolkit's flip wait) works. */
void S3_ViRGE_SetSubsysStatus(uint32_t bits) {
	xga.virge.subsys_stat |= bits & 0x7Fu;
}

/* Called on every vertical retrace: bit 0 of MM8504 is the VSY INT status */
void S3_ViRGE_VSync(void) {
	if (svgaCard == SVGA_S3Trio && s3Card >= S3_ViRGE)
		S3_ViRGE_SetSubsysStatus(0x01u);
}

/* S3 ViRGE Subsystem Control Register (MM8504 write) */
void XGA_ViRGE_SubsysControl(uint32_t val) {
	/* bits 6-0 clear the corresponding interrupt status bits */
	xga.virge.subsys_stat &= ~(val & 0x7Fu);
	xga.virge.subsys_ctl = val & 0xFFFFu;

	/* bits 15-14: S3d Engine software reset. 10b = reset, 01b = enable */
	if (((val >> 14u) & 3u) == 2u) {
		xga.virge.imgxferport = NULL;
		xga.virge.imgxferportfunc = NULL;
		xga.virge.cmd_dma_remain = 0;
		S3D_Reset();
	}
}

/* S3d Engine command DMA, S3 ViRGE datasheet section 15.6.2.
 * The guest writes blocks into a circular buffer in system memory, each starting with a header
 * doubleword (bits 15-0 count, bits 29-16 register offset >> 2, bit 31 image data), then updates
 * the write pointer. Like the rest of the S3d Engine emulation this completes immediately: all
 * data between the read and write pointers is consumed before the write pointer update returns. */
void XGA_ViRGE_CommandDMA(void) {
	if (!xga.virge.cmd_dma_enable) return;

	const uint32_t bufmask = (xga.virge.cmd_dma_base & 2u) ? 0xFFFCu : 0x0FFCu;
	const uint32_t base = xga.virge.cmd_dma_base & ((xga.virge.cmd_dma_base & 2u) ? 0xFFFF0000u : 0xFFFFF000u);
	const uint32_t wp = xga.virge.cmd_dma_wp & bufmask;
	unsigned int guard = 0x10000u / 4u; /* one full trip around the largest buffer */

	while ((xga.virge.cmd_dma_rp & bufmask) != wp && guard-- > 0) {
		const uint32_t rp = xga.virge.cmd_dma_rp & bufmask;
		const uint32_t data = phys_readd((PhysPt)(base + rp));
		xga.virge.cmd_dma_rp = (rp + 4u) & bufmask;

		if (xga.virge.cmd_dma_remain == 0) {
			/* header */
			xga.virge.cmd_dma_remain = data & 0xFFFFu;
			if (data & 0x80000000u) xga.virge.cmd_dma_reg = 0x80000000u;
			else xga.virge.cmd_dma_reg = ((data >> 16u) & 0x3FFFu) << 2u;
		}
		else {
			if (xga.virge.cmd_dma_reg & 0x80000000u) {
				/* image data goes to the image transfer port */
				XGA_Write(0x0000, data, 4);
			}
			else {
				XGA_Write(xga.virge.cmd_dma_reg & 0xFFFCu, data, 4);
				xga.virge.cmd_dma_reg = (xga.virge.cmd_dma_reg + 4u) & 0xFFFCu;
			}
			xga.virge.cmd_dma_remain--;
		}
	}

	if ((xga.virge.cmd_dma_rp & bufmask) == wp)
		S3_ViRGE_SetSubsysStatus(0x20u); /* CD DON: command DMA done */
}

/* ViRGE/VX MMIO registers that DOSBox-X keeps for read back but does not act on (ViRGE/VX datasheet
 * sections 21 and 24): Memory Port Controller MM8200-MM820C, DMA read MM8220-MM8224, video DMA
 * MM8580-MM8588 and the LPB (Local Peripheral Bus, video capture input) MMFF00-MMFF5C. Drivers
 * read-modify-write some of them (the Windows 3.1 ViRGE/VX driver does MM8200, MM8208 and MMFF00
 * when XingMPEG starts the overlay), and used to get 0xFFFFFFFF back.
 * Returns the register storage for a port, or NULL if the port is not one of these. */
static uint32_t *S3_ViRGE_MiscReg(Bitu port) {
	if (s3Card < S3_ViRGE) return NULL;
	if (port >= 0x8200 && port < 0x8210) return &xga.virge.mpc_raw[(port - 0x8200u) >> 2u];
	if (port >= 0x8220 && port < 0x8228) return &xga.virge.dmard_raw[(port - 0x8220u) >> 2u];
	if (port >= 0x8580 && port < 0x858C) return &xga.virge.vdma_raw[(port - 0x8580u) >> 2u];
	if (port >= 0xFF00 && port < 0xFF60) return &xga.virge.lpb_raw[(port - 0xFF00u) >> 2u];
	return NULL;
}

static void S3_ViRGE_MiscRegWrite(Bitu port, Bitu val, Bitu len) {
	uint32_t *reg = S3_ViRGE_MiscReg(port);
	const unsigned int sh = ((unsigned int)port & 3u) * 8u;
	const uint32_t msk = ((len >= 4) ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u)) << sh;
	uint32_t v = (*reg & ~msk) | (((uint32_t)val << sh) & msk);

	switch (port & ~3u) {
		case 0xFF00: v &= ~0x3800u; break;              /* LPB Mode: CVS/CHS/LBA (bits 13-11) are write-only strobes */
		case 0xFF04: return;                            /* LPB FIFO Status: read only */
		case 0xFF08: v &= 0x010F0000u; break;           /* LPB Interrupt Flags: keep the masks and SPW; no LPB events
		                                                 * happen, so the status bits (written 1 to clear) stay 0 */
		case 0xFF20: v &= 0x13u; break;                 /* Serial Port: SCW, SDW, SPE are writable */
		case 0xFF40: case 0xFF44: case 0xFF48: case 0xFF4C:
		case 0xFF50: case 0xFF54: case 0xFF58: case 0xFF5C:
			return;                                     /* LPB Output FIFO: data goes nowhere, the FIFO is always empty */
		default: break;
	}
	*reg = v;
}

static Bitu S3_ViRGE_MiscRegRead(Bitu port, Bitu len) {
	uint32_t v = *S3_ViRGE_MiscReg(port);

	switch (port & ~3u) {
		case 0xFF04:
			/* 8 output FIFO slots free, output FIFO and video FIFOs 0/1 empty (nothing is ever queued) */
			v = 0x8u | (1u << 12u) | (1u << 21u) | (1u << 30u);
			break;
		case 0xFF20: {
			/* DDC/I2C lines (serial clock C6, serial data B4): low only while ViRGE drives them low
			 * (SPE set and SCW/SDW clear). No monitor or other device is on the bus. */
			const bool spe = (v & 0x10u) != 0;
			const uint32_t scl = (spe && !(v & 1u)) ? 0u : 1u;
			const uint32_t sda = (spe && !(v & 2u)) ? 0u : 1u;
			v = (v & 0x13u) | (scl << 2u) | (sda << 3u);
			v |= (v & 0x1Fu) << 8u;                     /* bits 12-8 mirror bits 4-0 */
			break; }
		case 0xFF40: case 0xFF44: case 0xFF48: case 0xFF4C:
		case 0xFF50: case 0xFF54: case 0xFF58: case 0xFF5C:
			v = 0;
			break;
		default:
			break;
	}

	v >>= ((unsigned int)port & 3u) * 8u;
	if (len < 4) v &= (1u << (len * 8u)) - 1u;
	return v;
}

void XGA_Write(Bitu port, Bitu val, Bitu len) {
//	LOG_MSG("XGA: Write to port %x, val %8x, len %x", (unsigned int)port, (unsigned int)val, (unsigned int)len);

	/* keep a copy of Streams Processor register writes so they can be read back (see XGA_Read) */
	if (port >= 0x8180 && port < 0x8200 && (s3Card == S3_Trio64V || s3Card >= S3_ViRGE)) {
		uint32_t &raw = xga.virge.streams_raw[(port - 0x8180u) >> 2u];
		const unsigned int sh = ((unsigned int)port & 3u) * 8u;
		const uint32_t msk = ((len >= 4) ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u)) << sh;
		raw = (raw & ~msk) | (((uint32_t)val << sh) & msk);
	}

	if (S3_ViRGE_MiscReg(port) != NULL) {
		S3_ViRGE_MiscRegWrite(port, val, len);
		return;
	}

	if (port != 0x83d4 && port != 0x83d5 && XGA_IsVGARegMMIO(port)) {
		XGA_VGARegMMIOWrite(port, val, len);
		return;
	}

#if 0
	// streams processing debug
	if (port >= 0x8180 && port <= 0x81FF)
		LOG_MSG("XGA streams processing: Write to port %x, val %8x, len %x",(unsigned int)port,(unsigned int)val,(unsigned int)len);
#endif

	switch(port) {
		case 0x8100:// drawing control: row (low word), column (high word)
					// "CUR_X" and "CUR_Y" (see PORT 82E8h,PORT 86E8h)
			xga.cury = (uint16_t)(val & 0x0fff);
			if(len==4) xga.curx = (uint16_t)((val>>16)&0x0fff);
			break;
		case 0x8102:
			xga.curx = (uint16_t)(val& 0x0fff);
			break;
		case 0x8104:// drawing control: row (low word), column (high word)
					// "CUR_X2" and "CUR_Y2" (see PORT 82EAh,PORT 86EAh)
			if (s3Card == S3_Trio64) { // Only on Trio64, not Trio64V+, not ViRGE
				xga.cury2 = (uint16_t)(val & 0x0fff);
				if(len==4) xga.curx2 = (uint16_t)((val>>16)&0x0fff);
			}
			break;
		case 0x8106:
			if (s3Card == S3_Trio64) { // Only on Trio64, not Trio64V+, not ViRGE
				xga.curx2 = (uint16_t)(val& 0x0fff);
			}
			break;
		case 0x8108:// DWORD drawing control: destination Y and axial step
					// constant (low word), destination X and axial step
					// constant (high word) (see PORT 8AE8h,PORT 8EE8h)
			xga.desty = (uint16_t)(val&0x3FFF);
			if(len==4) xga.destx = (uint16_t)((val>>16)&0x3fff);
			break;
		case 0x810a:
			xga.destx = (uint16_t)(val&0x3fff);
			break;
		case 0x810c:// DWORD drawing control: destination Y and axial step
					// constant (low word), destination X and axial step
					// constant (high word) (see PORT 8AEAh,PORT 8EEAh)
			if (s3Card == S3_Trio64) { // Only on Trio64, not Trio64V+, not ViRGE
				xga.desty2 = (uint16_t)(val&0x3FFF);
				if(len==4) xga.destx2 = (uint16_t)((val>>16)&0x3fff);
			}
			break;
		case 0x810e:
			if (s3Card == S3_Trio64) { // Only on Trio64, not Trio64V+, not ViRGE
				xga.destx2 = (uint16_t)(val&0x3fff);
			}
			break;
		case 0x8110: // WORD error term (see PORT 92E8h)
			xga.ErrTerm = (uint16_t)(val&0x3FFF);
			break;

		case 0x8120: // packed MMIO: DWORD background color (see PORT A2E8h)
			xga.backcolor = (uint16_t)val;
			break;
		case 0x8124: // packed MMIO: DWORD foreground color (see PORT A6E8h)
			xga.forecolor = (uint16_t)val;
			break;
		case 0x8128: // DWORD	write mask (see PORT AAE8h)
			xga.writemask = (uint16_t)val;
			break;
		case 0x812C: // DWORD	read mask (see PORT AEE8h)
			xga.readmask = (uint16_t)val;
			break;
		case 0x8134: // packed MMIO: DWORD	background mix (low word) and
					 // foreground mix (high word)	(see PORT B6E8h,PORT BAE8h)
			xga.backmix = val&0xFFFF;
			if(len==4) xga.foremix = (uint16_t)(val>>16ul);
			break;
		case 0x8136:
			xga.foremix = (uint16_t)val;
			break;
		case 0x8138:// DWORD top scissors (low word) and left scissors (high
					// word) (see PORT BEE8h,#P1047)
			xga.scissors.y1=val&0x0fff;
			if(len==4) xga.scissors.x1 = (val>>16)&0x0fff;
			break;
		case 0x813a:
			xga.scissors.x1 = val&0x0fff;
			break;
		case 0x813C:// DWORD bottom scissors (low word) and right scissors
					// (high word) (see PORT BEE8h,#P1047)
			xga.scissors.y2=val&0x0fff;
			if(len==4) xga.scissors.x2 = (val>>16)&0x0fff;
			break;
		case 0x813e:
			xga.scissors.x2 = val&0x0fff;
			break;
		case 0x8140:// DWORD data manipulation control (low word) and
			// miscellaneous 2 (high word) (see PORT BEE8h,#P1047)
			xga.pix_cntl=val&0xFFFF;
			if(len==4) xga.control2=(val>>16)&0x0fff;
			break;
		case 0x8144:// DWORD miscellaneous (low word) and read register select
			// (high word)(see PORT BEE8h,#P1047)
			xga.control1=val&0xffff;
			if(len==4)xga.read_sel=(val>>16)&0x7;
			break; 
		case 0x8148:// DWORD minor axis pixel count (low word) and major axis
			// pixel count (high word) (see PORT BEE8h,#P1047,PORT 96E8h)
			xga.MIPcount = val&0x0fff;
			if(len==4) xga.MAPcount = (val>>16)&0x0fff;
			break;
		case 0x814a:
			xga.MAPcount = val&0x0fff;
			break;

		// Streams processing a.k.a overlays (0x8180-0x81FF)
		// Commonly used in Windows 3.1 through ME for the hardware YUV overlay,
		// such as playing MPEG files in ActiveMovie or XingMPEG.
		// S3 Trio64V+ and ViRGE cards have this.
		// Vision868 and Vision968 cards have a different register set for the same.

		case 0x8180: // S3 Trio64V+ streams processor, Primary Stream Control (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.psctl_psidf = (val >> 24u) & 7u;
				vga.s3.streams.psctl_psfc = (val >> 28u) & 7u;
			}
			break;
		case 0x8184: // S3 Trio64V+ streams processor, Color/Chroma Key Control (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ckctl_b_lb = val & 0xFFu;
				vga.s3.streams.ckctl_g_lb = (val >> 8u) & 0xFFu;
				vga.s3.streams.ckctl_r_lb = (val >> 16u) & 0xFFu;
				vga.s3.streams.ckctl_rgb_cc = (val >> 24u) & 7u;
				vga.s3.streams.ckctl_kc = (val >> 28u) & 1u;
			}
			break;
		case 0x8190: // S3 Trio64V+ streams processor, Secondary Stream Control (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ssctl_dda_haccum = val & 0xFFFu; // signed 12-bit value
				if (vga.s3.streams.ssctl_dda_haccum &  0x0800u)
					vga.s3.streams.ssctl_dda_haccum -= 0x1000u;
				vga.s3.streams.ssctl_sdif = (val >> 24u) & 7u;
				vga.s3.streams.ssctl_sfc = (val >> 28u) & 7u;
			}
			break;
		case 0x8194: // S3 Trio64V+ streams processor, Chroma Key Upper Bound (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ckctl_b_ub = val & 0xFFu;
				vga.s3.streams.ckctl_g_ub = (val >> 8u) & 0xFFu;
				vga.s3.streams.ckctl_r_ub = (val >> 16u) & 0xFFu;
			}
			break;
		case 0x8198: // S3 Trio64V+ streams processor, Secondary Stream Stretch/Filter Constants (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				uint32_t regmask;

				if (s3Card >= S3_ViRGEVX) /* ViRGE/VX datasheet says the register is 12 bits large */
					regmask = 0xFFFu;
				else /* earlier cards say the register is 11 bits large */
					regmask = 0x7FFu;

				/* Whoah, wait a minute! The S3 ViRGE and S3 Trio64V+ datasheets have a rather irritating error!
				 * They say K1 is bits 10-0 and K2 bits 26-16, but the visual diagram says K2 is bits 10-0 and
				 * K1 is bits 26-16!
				 *
				 * Based on what the S3 driver DCI driver writes for a 320x240 YUV overlay, it appears that K1
				 * (initial output window before scaling - 1) is the lower 16 bits.
				 *
				 * K2 is signed 2's complement */
				vga.s3.streams.ssctl_k1_hscale = (uint16_t)(val & regmask);
				vga.s3.streams.ssctl_k2_hscale = (uint16_t)((val >> 16u) & regmask);
				if (vga.s3.streams.ssctl_k2_hscale &  ((regmask+1u)>>1u))   /* (0x7FF+1)>>1 = 0x400 */
					vga.s3.streams.ssctl_k2_hscale -= (regmask+1u);         /* (0x7FF+1)    = 0x800 */
			}
			break;
		case 0x81A0: // S3 Trio64V+ streams processor, Blend Control (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.blendctl_ks = (val >> 2u) & 7u;
				vga.s3.streams.blendctl_kp = (val >> 10u) & 7u;
				vga.s3.streams.blendctl_composemode = (val >> 24u) & 7u;
			}
			break;
		case 0x81C0: // S3 Trio64V+ streams processor, Primary Stream Frame Buffer Address 0 (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ps_fba[0] = val & 0x3FFFFFu;
			}
			break;
		case 0x81C4: // S3 Trio64V+ streams processor, Primary Stream Frame Buffer Address 1 (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ps_fba[1] = val & 0x3FFFFFu;
			}
			break;
		case 0x81C8: // S3 Trio64V+ streams processor, Primary Stream Stride (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ps_stride = val & 0x1FFFu;
			}
			break;
		case 0x81CC: // S3 Trio64V+ streams processor, Double Buffer/LPB Support (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ps_bufsel = val & 1u;
				vga.s3.streams.ss_bufsel = (val >> 1u) & 3u;
				vga.s3.streams.lpb_in_bufsel = (val >> 4u) & 1u;
				vga.s3.streams.lpb_in_bufselloading = (val >> 5u) & 1u;
				vga.s3.streams.lpb_in_bufseltoggle = (val >> 6u) & 1u;
			}
			break;
		case 0x81D0: // S3 Trio64V+ streams processor, Secondary Stream Frame Buffer Address 0 (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ss_fba[0] = val & 0x3FFFFFu;
			}
			break;
		case 0x81D4: // S3 Trio64V+ streams processor, Secondary Stream Frame Buffer Address 1 (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ss_fba[1] = val & 0x3FFFFFu;
			}
			break;
		case 0x81D8: // S3 Trio64V+ streams processor, Secondary Stream Stride (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ss_stride = val & 0x1FFFu;
			}
			break;
		case 0x81DC: // S3 Trio64V+ streams processor, Opaque Overlay Control (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.ooc_pixfetch_stop = val & 0xFFFu;
				vga.s3.streams.ooc_pixfetch_resume = (val >> 16u) & 0xFFFu;
				vga.s3.streams.ooc_tss = (val >> 30u) & 1u;
				vga.s3.streams.ooc_ooc_enable = (val >> 31u) & 1u;
			}
			break;
		case 0x81E0: // S3 Trio64V+ streams processor, K1 Vertical Scale Factor (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.k1_vscale_factor = val & 0x7FFu;
			}
			break;
		case 0x81E4: // S3 Trio64V+ streams processor, K2 Vertical Scale Factor (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.k2_vscale_factor = val & 0x7FFu;
				if (vga.s3.streams.k2_vscale_factor & 0x400u)
					vga.s3.streams.k2_vscale_factor -= 0x800u;
			}
			break;
		case 0x81E8: // S3 Trio64V+ streams processor, DDA Vertical Accumulator Initial Value (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.dda_vaccum_iv = val & 0xFFFu;
				if (vga.s3.streams.dda_vaccum_iv & 0x0800u)
					vga.s3.streams.dda_vaccum_iv -= 0x1000u;
			}
			if (s3Card >= S3_ViRGE) {
				vga.s3.streams.evf = (val >> 15u) & 1u;
			}
			break;
		case 0x81EC: // S3 Trio64V+ streams processor, Streams FIFO and RAS Controls (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				/* bits [4:0] should be a value from 0 to 24 to shift priority between primary and secondary.
				 * The larger the value, the more slots allotted to secondary layer.
				 * Allocation is out of 24 slots, therefore values larger than 24 are invalid. */
				uint8_t thr = val & 0x1Fu;
				if (thr > 24u) thr -= 16u; // assume some kind of odd malfunction happens on real hardware, check later
				vga.s3.streams.fifo_alloc_ps = 24 - thr;
				vga.s3.streams.fifo_alloc_ss = thr;
				vga.s3.streams.fifo_ss_threshhold = (val >> 5u) & 0x1Fu;
				vga.s3.streams.fifo_ps_threshhold = (val >> 10u) & 0x1Fu;
				vga.s3.streams.ras_rl = (val >> 15u) & 1u;
				vga.s3.streams.ras_rp = (val >> 16u) & 1u;
				vga.s3.streams.edo_wsctl = (val >> 18u) & 1u;
			}
			break;
		case 0x81F0: // S3 Trio64V+ streams processor, Primary Stream Window Start Coordinates (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.pswnd_start_y = val & 0x3FFu;
				vga.s3.streams.pswnd_start_x = (val >> 16u) & 0x3FFu;
			}
			break;
		case 0x81F4: // S3 Trio64V+ streams processor, Primary Stream Window Size (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.pswnd_height = val & 0x3FFu;
				vga.s3.streams.pswnd_width = (val >> 16u) & 0x3FFu;
			}
			break;
		case 0x81F8: // S3 Trio64V+ streams processor, Secondary Stream Window Start Coordinates (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.sswnd_start_y = val & 0x3FFu;
				vga.s3.streams.sswnd_start_x = (val >> 16u) & 0x3FFu;
			}
			break;
		case 0x81FC: // S3 Trio64V+ streams processor, Primary Stream Window Size (MMIO only)
			if (s3Card == S3_Trio64V || s3Card >= S3_ViRGE) {
				vga.s3.streams.sswnd_height = val & 0x3FFu;
				vga.s3.streams.sswnd_width = (val >> 16u) & 0x3FFu;
			}
			break;

		case 0x92e8:
			xga.ErrTerm = val&0x3FFF;
			xga_errterm_raw = (uint16_t)val;
			break;
		case 0x96e8:
			xga.MAPcount = val&0x0fff;
			break;
		case 0x9ae8:
			if (Mach8_Present()) Mach8_CmdWritten((uint16_t)val);
			/* fall through */
		case 0x8118: // Trio64V+ packed MMIO
			XGA_DrawCmd(val, len);
			break;
		case 0xa2e8:
			XGA_SetDualReg(xga.backcolor, val);
			break;
		case 0xa6e8:
			XGA_SetDualReg(xga.forecolor, val);
			break;
		case 0xaae8:
			XGA_SetDualReg(xga.writemask, val);
			break;
		case 0xaee8:
			XGA_SetDualReg(xga.readmask, val);
			break;
		case 0x82e8:
			xga.cury = val&0x0fff;
			break;
		case 0x86e8:
			xga.curx = val&0x0fff;
			break;
		case 0x8ae8:
			xga.desty = val&0x3fff;
			break;
		case 0x8ee8:
			xga.destx = val&0x3fff;
			break;
		case 0xb2e8:
			XGA_SetDualReg(xga.color_compare, val);
			break;
		case 0xb6e8:
			xga.backmix = (uint16_t)val;
			break;
		case 0xbae8:
			xga.foremix = (uint16_t)val;
			break;
		case 0xbee8:
			XGA_Write_Multifunc(val, len);
			break;
		case 0xe2e8:
			xga.waitcmd.newline = false;
			XGA_DrawWait(val, len);
			break;
		case 0x83d4:
			/* NTS: A doubleword write covers 3D4h-3D7h; 3D6h/3D7h do nothing here. This used to E_Exit(),
			 *      which let any guest terminate the emulator with a single MMIO write. */
			vga_write_p3d4(0,val&0xff,1);
			if (len >= 2) vga_write_p3d5(0,(val>>8)&0xff,1);
			break;
		case 0x83d5:
			vga_write_p3d5(0,val&0xff,1);
			break;
		/* S3 ViRGE S3d Engine 2D registers.
		 *
		 * The datasheet (section 19.1) says "All registers with the same mnemonic for different
		 * commands are the same register with multiple addresses", so SRC_BASE, DEST_BASE, the clip
		 * registers, DEST_SRC_STR, the mono pattern, the colors and the rectangle registers written
		 * through the BitBLT, 2D Line or 2D Polygon address are visible to all three. The Windows 98
		 * driver depends on this (it never programs the stride through the 2D Line registers).
		 * CMD_SET is kept per command type because the command it holds decides which register
		 * autoexecutes it. */
		case 0xa4d4: case 0xa8d4: case 0xacd4:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__src_base(val)); }
			else goto default_case;
			break;
		case 0xa4d8: case 0xa8d8: case 0xacd8:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__dst_base(val)); }
			else goto default_case;
			break;
		case 0xa4dc: case 0xa8dc: case 0xacdc:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__left_right_clip_00dc(val)); }
			else goto default_case;
			break;
		case 0xa4e0: case 0xa8e0: case 0xace0:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__top_bottom_clip_00e0(val)); }
			else goto default_case;
			break;
		case 0xa4e4: case 0xa8e4: case 0xace4:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__src_dest_stride_00e4(val)); }
			else goto default_case;
			break;
		case 0xa4e8: case 0xa4ec: case 0xace8: case 0xacec:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__mono_pat_dword((port>>2u)&1u,val)); }
			else goto default_case;
			break;
		case 0xa4f0: case 0xacf0:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__mono_pat_bgcolor(val)); }
			else goto default_case;
			break;
		case 0xa4f4: case 0xa8f4: case 0xacf4:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__mono_pat_fgcolor(val)); }
			else goto default_case;
			break;
		case 0xa4f8:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__src_bgcolor(val)); }
			else goto default_case;
			break;
		case 0xa4fc:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__src_fgcolor(val)); }
			else goto default_case;
			break;
		case 0xa500:
			if (s3Card >= S3_ViRGE) {
				auto &rg = xga.virge.bitblt_validate_port(port);
				rg.set__command_set(val);
				if (rg.command_set & 1) XGA_ViRGE_BitBlt_Execute_deferred();
				else XGA_ViRGE_BitBlt_Execute(true);
			}
			else goto default_case;
			break;
		case 0xa900:
			if (s3Card >= S3_ViRGE) {
				auto &rg = xga.virge.line2d_validate_port(port);
				rg.set__command_set(val);
				if (rg.command_set & 1) XGA_ViRGE_Line2D_Execute_deferred();
				else XGA_ViRGE_Line2D_Execute(true);
			}
			else goto default_case;
			break;
		case 0xad00:
			if (s3Card >= S3_ViRGE) {
				auto &rg = xga.virge.poly2d_validate_port(port);
				rg.set__command_set(val);
				if (rg.command_set & 1) XGA_ViRGE_Poly2D_Execute_deferred();
				else XGA_ViRGE_Poly2D_Execute(true);
			}
			else goto default_case;
			break;
		case 0xa504: case 0xa904: case 0xad04:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__rect_width_height_0104(val)); }
			else goto default_case;
			break;
		case 0xa508: case 0xa908: case 0xad08:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__rect_src_xy_0108(val)); }
			else goto default_case;
			break;
		case 0xa50c: case 0xa90c: case 0xad0c:
			if (s3Card >= S3_ViRGE) { XGA_VIRGE_2D_ALL(set__rect_dst_xy_010c(val)); }
			else goto default_case;
			break;
		case 0xA96C:
			if (s3Card >= S3_ViRGE) xga.virge.line2d_validate_port(port).set__lindrawend_016c(val);
			else goto default_case;
			break;
		case 0xA970:
			if (s3Card >= S3_ViRGE) xga.virge.line2d_validate_port(port).set__lindrawxdelta_0170(val);
			else goto default_case;
			break;
		case 0xA974:
			if (s3Card >= S3_ViRGE) xga.virge.line2d_validate_port(port).set__lindrawstartx_0174(val);
			else goto default_case;
			break;
		case 0xA978:
			if (s3Card >= S3_ViRGE) xga.virge.line2d_validate_port(port).set__lindrawstartx_0178(val);
			else goto default_case;
			break;
		case 0xA97C:
			if (s3Card >= S3_ViRGE) xga.virge.line2d_validate_port(port).set__lindrawcounty_017c(val);
			else goto default_case;
			break;
		case 0xAD68: /* PRdX: right edge X delta */
			if (s3Card >= S3_ViRGE) xga.virge.poly2d_validate_port(port).polyrdx = (int32_t)val;
			else goto default_case;
			break;
		case 0xAD6C: /* PRXSTART: right edge X start */
			if (s3Card >= S3_ViRGE) xga.virge.poly2d_validate_port(port).polyrxstart = (int32_t)val;
			else goto default_case;
			break;
		case 0xAD70: /* PLdX: left edge X delta */
			if (s3Card >= S3_ViRGE) xga.virge.poly2d_validate_port(port).polyldx = (int32_t)val;
			else goto default_case;
			break;
		case 0xAD74: /* PLXSTART: left edge X start */
			if (s3Card >= S3_ViRGE) xga.virge.poly2d_validate_port(port).polylxstart = (int32_t)val;
			else goto default_case;
			break;
		case 0xAD78: /* PYSTART */
			if (s3Card >= S3_ViRGE) xga.virge.poly2d_validate_port(port).polyystart = (uint32_t)val & 0x7FFu;
			else goto default_case;
			break;
		case 0xAD7C: /* PYCNT */
			if (s3Card >= S3_ViRGE) xga.virge.poly2d_validate_port(port).polyycount = (uint32_t)val & 0x300007FFu;
			else goto default_case;
			break;
		case 0x850C: /* S3 ViRGE Advanced Function Control Register */
			if (s3Card >= S3_ViRGE) {
				/* bit 0 ENB EHFC (ORed with CR66 bit 0), bit 1 RST DM, bit 4 LA ENB (ORed with CR58 bit 4) */
				const uint16_t nv = (uint16_t)(val & 0x13u);
				if ((nv ^ vga.s3.virge_advfunc) & 0x10u) {
					vga.s3.virge_advfunc = nv;
					VGA_StartUpdateLFB();
				}
				else {
					vga.s3.virge_advfunc = nv;
				}
			}
			else goto default_case;
			break;
		case 0x8504: /* S3 ViRGE Subsystem Control Register (write) */
			if (s3Card >= S3_ViRGE) XGA_ViRGE_SubsysControl((uint32_t)val);
			else goto default_case;
			break;
		case 0x8590: /* S3 ViRGE Command DMA Base Address */
			if (s3Card >= S3_ViRGE) xga.virge.cmd_dma_base = (uint32_t)val & 0xFFFFF002u;
			else goto default_case;
			break;
		case 0x8594: /* S3 ViRGE Command DMA Write Pointer */
			if (s3Card >= S3_ViRGE) {
				xga.virge.cmd_dma_wp = (uint32_t)val & 0xFFFCu;
				if (val & 0x10000u) XGA_ViRGE_CommandDMA();
			}
			else goto default_case;
			break;
		case 0x8598: /* S3 ViRGE Command DMA Read Pointer */
			if (s3Card >= S3_ViRGE) {
				xga.virge.cmd_dma_rp = (uint32_t)val & 0xFFFCu;
				xga.virge.cmd_dma_remain = 0;
			}
			else goto default_case;
			break;
		case 0x859C: /* S3 ViRGE Command DMA Enable */
			if (s3Card >= S3_ViRGE) {
				xga.virge.cmd_dma_enable = (uint32_t)val & 1u;
				if (xga.virge.cmd_dma_enable) XGA_ViRGE_CommandDMA();
			}
			else goto default_case;
			break;
		default:
		default_case:
			if (s3Card >= S3_ViRGE) {
				if (port < 0x8000 || (port >= 0xD000 && port < 0xF000)) {
					/* Image transfer data port: MMIO offsets 0000-7FFF and the alternate range D000-EFFF */
					xga.waitcmd.newline = false;
					XGA_DrawWait(val, len);
				}
				else if (port >= 0xA100 && port < 0xA1C0) {
					/* color pattern registers */
					const unsigned int i = (port-0xA100u)>>2u;
					assert(i < 48);
					xga.virge.colorpat.raw[i] = (uint32_t)val;
				}
				else if (!S3D_Write(port, (uint32_t)val, len)) {
					LOG(LOG_VGA,LOG_DEBUG)("XGA: Wrote to port %x with %x, len %x", (int)port, (int)val, (int)len);
				}
			}
			else if(port <= 0x4000) {
				//LOG_MSG("XGA: Wrote to port %4x with %08x, len %x", port, val, len);
				xga.waitcmd.newline = false;
				XGA_DrawWait(val, len);

			}
			else LOG_MSG("XGA: Wrote to port %x with %x, len %x", (int)port, (int)val, (int)len);
			break;
	}

	if (s3Card >= S3_ViRGE) {
		switch (port&0xFC00) {
			case 0xA400:
				{
					auto &rset = xga.virge.bitblt_validate_port(port);
					if (rset.command_execute_on_register != 0 && rset.command_execute_on_register == (port&0x3FF))
						XGA_ViRGE_BitBlt_Execute(false);
				}
				break;
			case 0xA800:
				{
					auto &rset = xga.virge.line2d_validate_port(port);
					if (rset.command_execute_on_register != 0 && rset.command_execute_on_register == (port&0x3FF))
						XGA_ViRGE_Line2D_Execute(false);
				}
				break;
			case 0xAC00:
				{
					auto &rset = xga.virge.poly2d_validate_port(port);
					if (rset.command_execute_on_register != 0 && rset.command_execute_on_register == (port&0x3FF))
						XGA_ViRGE_Poly2D_Execute(false);
				}
				break;
		}
	}
}

/* Read back a ViRGE S3d Engine 2D register (MMIO A100-A1BF color pattern, A4D4-AD7C) as the
 * doubleword containing 'port'. The datasheet documents these registers as Read/Write; software
 * such as the S3D Toolkit's initialization may write a register and read it back. */
static bool XGA_ViRGE_Read2D(Bitu port, uint32_t &val) {
	const unsigned int off = (unsigned int)port & 0x3FCu;
	const unsigned int blk = (unsigned int)port & 0xFC00u;

	if (blk == 0xA000u) {
		if (off >= 0x100u && off < 0x1C0u) { val = xga.virge.colorpat.raw[(off - 0x100u) >> 2u]; return true; }
		return false;
	}
	if (blk != 0xA400u && blk != 0xA800u && blk != 0xAC00u) return false;

	const auto &r = (blk == 0xA400u) ? xga.virge.bitblt : ((blk == 0xA800u) ? xga.virge.line2d : xga.virge.poly2d);
	switch (off) {
		case 0x0D4: val = r.src_base; return true;
		case 0x0D8: val = r.dst_base; return true;
		case 0x0DC: val = (r.left_clip << 16u) | r.right_clip; return true;
		case 0x0E0: val = (r.top_clip << 16u) | r.bottom_clip; return true;
		case 0x0E4: val = (r.dst_stride << 16u) | r.src_stride; return true;
		case 0x0E8: val = (uint32_t)(r.mono_pat & 0xFFFFFFFFu); return true;
		case 0x0EC: val = (uint32_t)(r.mono_pat >> 32u); return true;
		case 0x0F0: val = r.mono_pat_bgcolor; return true;
		case 0x0F4: val = r.mono_pat_fgcolor; return true;
		case 0x0F8: val = r.src_bgcolor; return true;
		case 0x0FC: val = r.src_fgcolor; return true;
		case 0x100: val = r.command_set; return true;
		case 0x104: val = (((r.rect_width - 1u) & 0x7FFu) << 16u) | r.rect_height; return true; /* width is stored +1 */
		case 0x108: val = (r.rect_src_x << 16u) | r.rect_src_y; return true;
		case 0x10C: val = (r.rect_dst_x << 16u) | r.rect_dst_y; return true;
		default: break;
	}
	if (blk == 0xA800u) {
		switch (off) {
			case 0x16C: val = (((uint32_t)r.lindrawend0 & 0xFFFFu) << 16u) | ((uint32_t)r.lindrawend1 & 0xFFFFu); return true;
			case 0x170: val = (uint32_t)r.lindrawxdelta; return true;
			case 0x174: val = (uint32_t)r.lindrawstartx; return true;
			case 0x178: val = r.lindrawstarty; return true;
			case 0x17C: val = r.lindrawcounty; return true;
			default: break;
		}
	}
	if (blk == 0xAC00u) {
		switch (off) {
			case 0x168: val = (uint32_t)r.polyrdx; return true;
			case 0x16C: val = (uint32_t)r.polyrxstart; return true;
			case 0x170: val = (uint32_t)r.polyldx; return true;
			case 0x174: val = (uint32_t)r.polylxstart; return true;
			case 0x178: val = r.polyystart; return true;
			case 0x17C: val = r.polyycount; return true;
			default: break;
		}
	}
	return false;
}

Bitu XGA_Read(Bitu port, Bitu len) {
	/* S3 Trio64V+/ViRGE Streams Processor registers read back what was written. The S3D Toolkit
	 * (e.g. Battlerace) reads them to save and check the display setup before 3D rendering. */
	if (port >= 0x8180 && port < 0x8200 && (s3Card == S3_Trio64V || s3Card >= S3_ViRGE)) {
		uint32_t r = xga.virge.streams_raw[(port - 0x8180u) >> 2u] >> ((port & 3u) * 8u);
		if (len < 4) r &= (1u << (len * 8u)) - 1u;
		return r;
	}

	if (S3_ViRGE_MiscReg(port) != NULL)
		return S3_ViRGE_MiscRegRead(port, len);

	if (port != 0x83d4 && port != 0x83d5 && port != 0x83da && XGA_IsVGARegMMIO(port))
		return XGA_VGARegMMIORead(port, len);

	switch(port) {
		case 0x8118:
		case 0x9ae8:
			/* bit 8: DATA READY, pixels of a read command waiting in PIX_TRANS */
			return 0x400 | (XGA_ReadbackPending() ? 0x100u : 0x000u); // nothing busy
		case 0x81ec: // S3 video data processor
			return 0x00007000;
		case 0x8504: // S3 ViRGE Subsystem Status Register
		case 0x8505:
			if (s3Card >= S3_ViRGE) {
				/* The S3d Engine is emulated synchronously, so it is always idle with all FIFO slots free.
				 * (Reporting busy here would also hang Windows 98 at startup.) */
				const uint32_t st = (16u << 8u)/*S3D FIFO SLOTS FREE*/ | 0x2000u/*S3D ENGINE IDLE*/ | 0x40u/*S3D FIFO EMPTY*/ | xga.virge.subsys_stat;
				return (st >> ((port & 1u) * 8u)) & ((len == 1) ? 0xFFu : 0xFFFFFFFFu);
			}
			else
				return 0xffffffff;
		case 0x8590:
			if (s3Card >= S3_ViRGE) return xga.virge.cmd_dma_base;
			else return 0xffffffff;
		case 0x8594:
			if (s3Card >= S3_ViRGE) return xga.virge.cmd_dma_wp;
			else return 0xffffffff;
		case 0x8598:
			if (s3Card >= S3_ViRGE) return xga.virge.cmd_dma_rp;
			else return 0xffffffff;
		case 0x859c:
			if (s3Card >= S3_ViRGE) return xga.virge.cmd_dma_enable;
			else return 0xffffffff;
		case 0x850c: // S3 ViRGE Advanced Function Control Register
			if (s3Card >= S3_ViRGE) /* HACK: Always say not busy, or Windows 98 will hang at startup */
				return (8 << 6)/*COMMAND FIFO STATUS*/ | 1/*Enable SVGA*/ | 0x10/*Linear address enable*/ | (vga.s3.virge_advfunc & 2u)/*RST DM*/;
			else
				return 0xffffffff;
		case 0x83da:
			{
				Bits delaycyc = CPU_CycleMax/5000;
				if(GCC_UNLIKELY(CPU_Cycles < 3*delaycyc)) delaycyc = 0;
				CPU_Cycles -= delaycyc;
				CPU_IODelayRemoved += delaycyc;
				return vga_read_p3da(0,0);
			}
		case 0x83d4:
			if(len==1) return vga_read_p3d4(0,0);
			return vga_read_p3d4(0,0) | (vga_read_p3d5(0,0) << 8u);
		case 0x83d5:
			return vga_read_p3d5(0,0);
		case 0x9ae9:
			if(xga.waitcmd.wait) return 0x4;
			else return 0x0 | (XGA_ReadbackPending() ? 0x1u : 0x0u);
		case 0xbee8:
			return XGA_Read_Multifunc();
		case 0xb2e8:
			return XGA_GetDualReg(xga.color_compare);
		case 0xa2e8:
			return XGA_GetDualReg(xga.backcolor);
		case 0xa6e8:
			return XGA_GetDualReg(xga.forecolor);
		case 0xaae8:
			return XGA_GetDualReg(xga.writemask);
		case 0xaee8:
			return XGA_GetDualReg(xga.readmask);
		/* 8514/A: the position, step, error term and pixel count registers read back. 8514/A detection
		 * (IBM, Windows 8514 driver, ATI) writes ERR_TERM and checks the value read back. */
		case 0xe2e8:
			if (XGA_ReadbackPending()) return XGA_ReadPixTrans(len);
			break;
		/* ATI Mach8/Mach32: 11 bits read back, as on the 8514/A (ATI's TEST.EXE checks it) */
		case 0x82e8:
			return (xga_mem_base != NULL) ? (xga.cury & 0x7FFu) : xga.cury;
		case 0x86e8:
			return (xga_mem_base != NULL) ? (xga.curx & 0x7FFu) : xga.curx;
		case 0x8ae8:
			return xga.desty;
		case 0x8ee8:
			return xga.destx;
		case 0x92e8:
			return xga_errterm_raw; /* 8514/A: bits 13-15 have no function but read back */
		case 0x96e8:
			return xga.MAPcount;
		default:
			if (s3Card >= S3_ViRGE) {
				uint32_t r;
				if (S3D_Read(port, len, r)) return r;
				if (XGA_ViRGE_Read2D(port, r)) {
					r >>= (port & 3u) * 8u;
					if (len < 4) r &= (1u << (len * 8u)) - 1u;
					return r;
				}
			}
			//LOG_MSG("XGA: Read from port %x, len %x", port, len);
			break;
	}
	return 0xffffffff;
}

void XGA_Register8514EnginePorts(void);

void VGA_SetupXGA(void) {
	if (!IS_VGA_ARCH) return;

	memset(&xga, 0, sizeof(XGAStatus));

	/* FIXME: ViRGE cards like 24bpp rather than 32bpp? Or is that just Windows driver laziness? Leave the option open for 32bpp ViRGE acceleration. */
	if (s3Card >= S3_ViRGE && s3Card <= S3_ViRGEVX) {
		xga.virge.truecolor_bypp = 3;
		xga.virge.truecolor_mask = 0xFFFFFF;
	}
	else {
		xga.virge.truecolor_bypp = 4;
		xga.virge.truecolor_mask = 0xFFFFFFFF;
	}

	xga.scissors.y1 = 0;
	xga.scissors.x1 = 0;
	xga.scissors.y2 = 0xFFF;
	xga.scissors.x2 = 0xFFF;

	xga.virge.streams_raw[(0x81ECu - 0x8180u) >> 2u] = 0x00007000; /* previous hardcoded read value */

	/* ViRGE/VX datasheet power-on defaults: FIFO Control, Streams Timeout, Miscellaneous Timeout */
	xga.virge.mpc_raw[(0x8200u - 0x8200u) >> 2u] = 0x00010400;
	xga.virge.mpc_raw[(0x8208u - 0x8200u) >> 2u] = 0x00000808;
	xga.virge.mpc_raw[(0x820Cu - 0x8200u) >> 2u] = 0x08080810;

	xga_mem_base = NULL;
	xga_mem_size = 0;

	/* ATI Mach8: 8514/A compatible, with its own memory. The 8514/Ultra is one next to a VGA from another maker. */
	extern bool ati_8514ultra;
	if (svgaCard == SVGA_ATI || ati_8514ultra) {
		extern void Mach8_Setup(void);
		xga.writemask = xga.readmask = 0xFF;
		Mach8_Setup();
		return;
	}

	if (svgaCard != SVGA_S3Trio) return;

	IO_RegisterWriteHandler(0x42e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x42e8,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x46e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x4ae8,&XGA_Write,IO_MB | IO_MW | IO_MD);

	XGA_Register8514EnginePorts();

	IO_RegisterWriteHandler(0xe2e0,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xe2e0,&XGA_Read,IO_MB | IO_MW | IO_MD);
}

/* The 8514/A drawing engine registers, shared by the S3 and the ATI Mach8 */
void XGA_Register8514EnginePorts(void) {
	IO_RegisterWriteHandler(0x82e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x82e8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x82e9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x82e9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x86e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x86e8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x86e9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x86e9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x8ae8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x8ae8,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x8ee8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x8ee8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x8ee9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x8ee9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x92e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x92e8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x92e9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x92e9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x96e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x96e8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x96e9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x96e9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x9ae8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x9ae8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x9ae9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x9ae9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0x9ee8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x9ee8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0x9ee9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0x9ee9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xa2e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xa2e8,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xa6e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xa6e8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0xa6e9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xa6e9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xaae8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xaae8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0xaae9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xaae9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xaee8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xaee8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0xaee9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xaee9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xb2e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xb2e8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0xb2e9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xb2e9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xb6e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xb6e8,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xbee8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xbee8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0xbee9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xbee9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xbae8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xbae8,&XGA_Read,IO_MB | IO_MW | IO_MD);
	IO_RegisterWriteHandler(0xbae9,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xbae9,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xe2e8,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xe2e8,&XGA_Read,IO_MB | IO_MW | IO_MD);

	IO_RegisterWriteHandler(0xe2ea,&XGA_Write,IO_MB | IO_MW | IO_MD);
	IO_RegisterReadHandler(0xe2ea,&XGA_Read,IO_MB | IO_MW | IO_MD);
}

// save state support
/* Part of the Mach8 save state (vga_mach8.cpp), the layout for the other cards does not change */
void XGA_SaveMach8State(std::ostream &stream) {
	WRITE_POD( &xga_mono_pattern, xga_mono_pattern );
	WRITE_POD( &xga_errterm_raw, xga_errterm_raw );
	WRITE_POD( &xga_inside_scissor, xga_inside_scissor );
	WRITE_POD( &xga_readback_16, xga_readback_16 );
	WRITE_POD( &xga_readback_hifirst, xga_readback_hifirst );
	WRITE_POD( &xga_readback_pix16, xga_readback_pix16 );
	WRITE_POD( &xga_host_vertical, xga_host_vertical );
	WRITE_POD( &xga_stroke_wait, xga_stroke_wait );
	WRITE_POD( &xga_line_hostbyte, xga_line_hostbyte );
	WRITE_POD( &xga_host_vnib, xga_host_vnib );
	Mach8_SaveReadback(stream,xga_readback,xga_readback_pos);
	Mach8_SaveReadback(stream,xga_vnib_cols,0);
}

void XGA_LoadMach8State(std::istream &stream) {
	READ_POD( &xga_mono_pattern, xga_mono_pattern );
	READ_POD( &xga_errterm_raw, xga_errterm_raw );
	READ_POD( &xga_inside_scissor, xga_inside_scissor );
	READ_POD( &xga_readback_16, xga_readback_16 );
	READ_POD( &xga_readback_hifirst, xga_readback_hifirst );
	READ_POD( &xga_readback_pix16, xga_readback_pix16 );
	READ_POD( &xga_host_vertical, xga_host_vertical );
	READ_POD( &xga_stroke_wait, xga_stroke_wait );
	READ_POD( &xga_line_hostbyte, xga_line_hostbyte );
	READ_POD( &xga_host_vnib, xga_host_vnib );
	Mach8_LoadReadback(stream,xga_readback,xga_readback_pos);
	{ size_t pos = 0; Mach8_LoadReadback(stream,xga_vnib_cols,pos); }
}

void POD_Save_VGA_S3D( std::ostream& stream );
void POD_Load_VGA_S3D( std::istream& stream );

void POD_Save_VGA_XGA( std::ostream& stream )
{
	// static globals


	// - pure struct data
	WRITE_POD( &xga, xga );

	POD_Save_VGA_S3D( stream );
}


void POD_Load_VGA_XGA( std::istream& stream )
{
	// static globals


	// - pure struct data
	READ_POD( &xga, xga );

	/* These are host pointers of the session that saved the state. All they tell is that a ViRGE image transfer was
	 * active, which is always one of the BitBlt registers: go on with it, the guest sends the rest of the image. */
	const bool transfer = xga.virge.imgxferport != NULL && xga.virge.bitbltstate.src_xrem != 0;
	xga.virge.imgxferport = transfer ? &xga.virge.bitblt : NULL;
	xga.virge.imgxferportfunc = transfer ? XGA_ViRGE_BitBlt_xferport : NULL;

	POD_Load_VGA_S3D( stream );
}

/* CR66 bit 1: software reset of the S3d Engine and memory controller */
void SD3_Reset(bool enable) {
	LOG(LOG_VGA,LOG_DEBUG)("S3D reset %s",enable?"begin":"end");
	if (enable) {
		xga.virge.imgxferport = NULL;
		xga.virge.imgxferportfunc = NULL;
		xga.virge.cmd_dma_remain = 0;
		S3D_Reset();
	}
}

