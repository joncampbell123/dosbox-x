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


#include <stdlib.h>
#include <string.h>

#include "dosbox.h"
#include "logging.h"
#include "mem.h"
#include "inout.h"
#include "int10.h"
#include "vga.h"
#include "bios.h"
#include "programs.h"
#include "render.h"
#include "menu.h"
#include "jfont.h"
#include "control.h"
#include "sdlmain.h"
#include "bitop.h"

#include <output/output_ttf.h>

#define DOSBOX_INCLUDE
#include "iglib.h"

void dosbox_integration_trigger_write_direct32(const uint32_t reg,const uint32_t val);
bool dosbox_int_push_save_state(void);
bool dosbox_int_pop_save_state(void);

#define SEQ_REGS 0x05
#define GFX_REGS 0x09
#define ATT_REGS 0x15

void J3_GetPalette(uint8_t no, uint8_t &r, uint8_t &g, uint8_t &b);
void ttf_switch_on(bool ss=true), ttf_switch_off(bool ss=true);
extern bool enable_vga_8bit_dac;
extern bool int10_vesa_map_as_128kb;
extern bool allow_vesa_lowres_modes;
extern bool allow_vesa_4bpp_packed;
extern bool allow_explicit_vesa_24bpp;
extern bool vesa12_modes_32bpp;
extern bool allow_vesa_32bpp;
extern bool allow_vesa_24bpp;
extern bool allow_vesa_16bpp;
extern bool allow_vesa_15bpp;
extern bool allow_vesa_8bpp;
extern bool allow_vesa_4bpp;
extern bool allow_vesa_tty;
extern bool vga_8bit_dac;
extern bool blinking;
extern bool ega200;
extern bool mcga200;
extern bool finish_prepare;
bool toOutput(const char* what);
static std::string conf_output;


/* This list includes non-explicitly 24bpp modes (in the 0x100-0x11F range) that are available
 * when the VBE1.2 setting indicates they should be 24bpp.
 *
 * Explicitly 24bpp modes (numbered 0x120 or higher) are available regardless of the VBE1.2
 * setting but only if enabled in dosbox-x.conf.
 *
 * Disabling the explicit 24bpp modes is intended to reflect actual SVGA hardware that tends
 * to support either 24bpp or 32bpp, but not both. */

VideoModeBlock ModeList_VGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 , 0,	0},
{ 0x003  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 , 0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN | _REPEAT1, 0},
{ 0x007  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB0000 ,0x1000 ,100 ,449 ,80 ,400 , 0, 0},

{ 0x00D  ,M_EGA    ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xA0000 ,0x2000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN, 0},
{ 0x00E  ,M_EGA    ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xA0000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0},
{ 0x00F  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 , 0, 0},/*was EGA_2*/
{ 0x010  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 , 0, 0},
{ 0x011  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 , 0, 0},/*was EGA_2 */
{ 0x012  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 , 0, 0},
{ 0x013  ,M_VGA    ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x2000 ,100 ,449 ,80 ,400 ,_REPEAT1, 0},

{ 0x019  ,M_TEXT   ,720 ,688, 80 ,43, 9, 16 ,1 ,0xB8000 ,0x4000, 100, 688, 80, 688, 0, 0},
/* Olivetti M24, AT&T 6300 */
{ 0x040  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,100 ,449 ,80 ,400 , 0, 0},
{ 0x043  ,M_TEXT   ,640 ,480, 80 ,60, 8,  8 ,2 ,0xB8000 ,0x4000, 100 ,525 ,80 ,480 , 0, 0},
{ 0x054  ,M_TEXT   ,1056,344, 132,43, 8,  8 ,1 ,0xB8000 ,0x4000, 160, 449, 132,344, 0, 0},
{ 0x055  ,M_TEXT   ,1056,400, 132,25, 8, 16 ,1 ,0xB8000 ,0x2000, 160, 449, 132,400, 0, 0},
{ 0x064  ,M_TEXT   ,1056,480, 132,60, 8,  8 ,2 ,0xB8000 ,0x4000, 160, 531, 132,480, 0, 0},

/* Alias of mode 100 */
{ 0x068  ,M_LIN8   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 ,0, 0},
/* Alias of mode 101 */
{ 0x069  ,M_LIN8   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
/* Alias of mode 102 */
{ 0x06A  ,M_LIN4   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0}, // NTS: This is supposed to be the same mode as ox102!

/* Toshiba T3100, J-3100 */
{ 0x074  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x075  ,M_EGA    ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,400 ,0, 0},

/* Follow vesa 1.2 for first 0x20 */
{ 0x100  ,M_LIN8   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 ,0, 0},
{ 0x101  ,M_LIN8   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 , _VGA_PIXEL_DOUBLE, 0},
{ 0x102  ,M_LIN4   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x103  ,M_LIN8   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x104  ,M_LIN4   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x105  ,M_LIN8   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x106  ,M_LIN4   ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},
{ 0x107  ,M_LIN8   ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},

/* VESA text modes */ 
{ 0x108  ,M_TEXT   ,640 ,480,  80,60, 8,  8 ,2 ,0xB8000 ,0x4000, 100 ,525 ,80 ,480 ,0, 0},
{ 0x109  ,M_TEXT   ,1056,400, 132,25, 8, 16, 1 ,0xB8000 ,0x2000, 160, 449, 132,400, 0, 0},
{ 0x10A  ,M_TEXT   ,1056,688, 132,43, 8, 16, 1 ,0xB8000 ,0x4000, 160, 806, 132,688, 0, 0},
{ 0x10B  ,M_TEXT   ,1056,400, 132,50, 8,  8, 1 ,0xB8000 ,0x4000, 160, 449, 132,400, 0, 0},
{ 0x10C  ,M_TEXT   ,1056,480, 132,60, 8,  8, 2 ,0xB8000 ,0x4000, 160, 531, 132,480, 0, 0},

/* VESA higher color modes.
 * Note v1.2 of the VESA BIOS extensions explicitly states modes 0x10F, 0x112, 0x115, 0x118 are 8:8:8 (24-bit) not 8:8:8:8 (32-bit).
 * This also fixes COMA "Parhaat" 1997 demo, by offering a true 24bpp mode so that it doesn't try to draw 24bpp on a 32bpp VESA linear framebuffer.
 * NTS: The 24bpp modes listed here will not be available to the DOS game/demo if the user says that the VBE 1.2 modes are 32bpp,
 *      instead the redefinitions in the next block will apply to allow M_LIN32. To use the 24bpp modes here, you must set 'vesa vbe 1.2 modes are 32bpp=false' */
{ 0x10D  ,M_LIN15  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 , _REPEAT1, 0},
{ 0x10E  ,M_LIN16  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 , _REPEAT1, 0},
{ 0x10F  ,M_LIN24  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,50  ,449 ,40 ,400 , _REPEAT1, 0},
{ 0x110  ,M_LIN15  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,525 ,160,480 ,0, 0},
{ 0x111  ,M_LIN16  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,525 ,160,480 ,0, 0},
{ 0x112  ,M_LIN24  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
{ 0x113  ,M_LIN15  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,628 ,200,600 ,0, 0},
{ 0x114  ,M_LIN16  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,628 ,200,600 ,0, 0},
{ 0x115  ,M_LIN24  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x116  ,M_LIN15  ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,336 ,806 ,256,768 ,0, 0},
{ 0x117  ,M_LIN16  ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,336 ,806 ,256,768 ,0, 0},
{ 0x118  ,M_LIN24  ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x119  ,M_LIN15  ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,424 ,1066,320,1024,0, 0},
{ 0x11A  ,M_LIN16  ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,424 ,1066,320,1024,0, 0},
{ 0x11B  ,M_LIN24  ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},

/* But of course... there are other demos that assume mode 0x10F is 32bpp!
 * So we have another definition of those modes that overlaps some of the same mode numbers above.
 * This allows "Phenomena" demo to use 32bpp 320x200 mode if you set 'vesa vbe 1.2 modes are 32bpp=true'.
 * The code will allow either this block's mode 0x10F (LIN32), or the previous block's mode 0x10F (LIN24), but not both. */
{ 0x10F  ,M_LIN32  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,50  ,449 ,40 ,400 , _REPEAT1, 0},
{ 0x112  ,M_LIN32  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
{ 0x115  ,M_LIN32  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x118  ,M_LIN32  ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x11B  ,M_LIN32  ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},

/* RGBX 8:8:8:8 modes. These were once the M_LIN32 modes DOSBox mapped to 0x10F-0x11B prior to implementing M_LIN24. */
{ 0x1F0  ,M_LIN32  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,50  ,449 ,40 ,400 , _REPEAT1, 0},
{ 0x1F1  ,M_LIN32  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
{ 0x1F2  ,M_LIN32  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x1F3  ,M_LIN32  ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},

{ 0x215  ,M_LIN24  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,50  ,449 ,40 ,400 , _REPEAT1, 0},
{ 0x216  ,M_LIN24  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
{ 0x217  ,M_LIN24  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x218  ,M_LIN24  ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},

{ 0x11C  ,M_LIN8   ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x10000,100 ,449 ,80 ,350 ,_UNUSUAL_MODE, 0},
// special mode for Birth demo by Incognita
{ 0x11D  ,M_LIN15  ,640 ,350 ,80 ,25 ,8 ,14 ,1 ,0xA0000 ,0x10000,200 ,449 ,160,350 ,_UNUSUAL_MODE, 0},
{ 0x11F  ,M_LIN16  ,640 ,350 ,80 ,25 ,8 ,14 ,1 ,0xA0000 ,0x10000,200 ,449 ,160,350 ,_UNUSUAL_MODE, 0},
{ 0x120  ,M_LIN8   ,1600,1200,200,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1240,200,1200,0, 0},
{ 0x142  ,M_LIN32  ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x10000 ,100 ,449 ,80 ,350,_UNUSUAL_MODE, 0},

// FIXME: Find an old S3 Trio and dump the VESA modelist, then arrange this modelist to match
{ 0x150  ,M_LIN8   ,320 ,480 ,40 ,60 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 , _S3_PIXEL_DOUBLE | _UNUSUAL_MODE, 0},
{ 0x151  ,M_LIN8   ,320 ,240 ,40 ,30 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 , _S3_PIXEL_DOUBLE | _REPEAT1, 0},
{ 0x152  ,M_LIN8   ,320 ,400 ,40 ,50 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 , _S3_PIXEL_DOUBLE | _UNUSUAL_MODE, 0},
// For S3 Trio emulation this mode must exist as mode 0x153 else RealTech "Countdown" will crash
// if you select VGA 320x200 with S3 acceleration.
{ 0x153  ,M_LIN8   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 , _S3_PIXEL_DOUBLE | _REPEAT1, 0},

{ 0x15C ,M_LIN8,    512 ,384 ,64 ,48 ,8, 8  ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 , _S3_PIXEL_DOUBLE | _DOUBLESCAN, 0},
{ 0x159 ,M_LIN8,    400 ,300 ,50 ,37 ,8 ,8  ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 , _S3_PIXEL_DOUBLE | _DOUBLESCAN, 0},
{ 0x15D ,M_LIN16,   512 ,384 ,64 ,48 ,8, 16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 , _S3_PIXEL_DOUBLE | _DOUBLESCAN, 0},
{ 0x15A ,M_LIN16,   400 ,300 ,50 ,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 , _S3_PIXEL_DOUBLE | _DOUBLESCAN, 0},

{ 0x160  ,M_LIN15  ,320 ,240 ,40 ,30 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 , 80 ,480 , _REPEAT1, 0},
{ 0x161  ,M_LIN15  ,320 ,400 ,40 ,50 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 , 80 ,400 ,0, 0},
{ 0x162  ,M_LIN15  ,320 ,480 ,40 ,60 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 , 80 ,480 ,0, 0},
{ 0x165  ,M_LIN15  ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,449 ,160 ,400 ,0, 0},

// hack: 320x200x16bpp for "Process" demo (1997) with apparently hard-coded VBE mode
{ 0x136  ,M_LIN16  ,320 ,240 ,40 ,30 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 , 80 ,480 , _REPEAT1, 0},

// hack: 320x480x256-color alias for Habitual demo. doing this removes the need to run S3VBE20.EXE before running the demo.
//       the reason it has to be this particular video mode is because HABITUAL.EXE does not query modes, it simply assumes
//       that mode 0x166 is this particular mode and errors out if it can't set it.
{ 0x166  ,M_LIN8   ,320 ,480 ,40 ,60 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 , _S3_PIXEL_DOUBLE | _UNUSUAL_MODE, 0},

{ 0x170  ,M_LIN16  ,320 ,240 ,40 ,30 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 , 80 ,480 , _REPEAT1, 0},
{ 0x171  ,M_LIN16  ,320 ,400 ,40 ,50 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 , 80 ,400 , _UNUSUAL_MODE, 0},
{ 0x172  ,M_LIN16  ,320 ,480 ,40 ,60 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,525 , 80 ,480 ,0, 0},
{ 0x175  ,M_LIN16  ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,449 ,160 ,400 ,0, 0},

{ 0x190  ,M_LIN32  ,320 ,240 ,40 ,30 ,8 ,8  ,1 ,0xA0000 ,0x10000, 50 ,525 ,40 ,480 , _REPEAT1, 0},
{ 0x191  ,M_LIN32  ,320 ,400 ,40 ,50 ,8 ,8  ,1 ,0xA0000 ,0x10000, 50 ,449 ,40 ,400 ,_UNUSUAL_MODE, 0},
{ 0x192  ,M_LIN32  ,320 ,480 ,40 ,60 ,8 ,8  ,1 ,0xA0000 ,0x10000, 50 ,525 ,40 ,480 ,_UNUSUAL_MODE, 0},

// S3 specific modes (OEM modes). See also [http://www.ctyme.com/intr/rb-0275.htm]
// NTS: The 4bpp modes are PACKED not PLANAR. The Windows 95 S3 driver expects the 4bpp modes to provide
//      a PACKED structure and M_LIN4 will result in an incorrect display. It is impossible to test these
//      with Windows 98 and higher because the Display settings in Windows 98 REFUSES to let you select
//      any 16-color mode other than 640x480 even if the driver allows it (this was also when Microsoft
//      made it impossible to select monochrome display modes that Windows 95 once allowed i.e. 640x400
//      monochrome 2-color mode).
//
//      These modes are needed for the Windows 95 driver and are provided regardless of the dosbox.conf
//      "allow 4bpp packed vesa modes" option.
//
// FIXME: These don't work with the S3 Windows 3.1 drivers though.
{ 0x201  ,M_LIN8	,640 ,480, 80,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 , _VGA_PIXEL_DOUBLE, 0},
{ 0x202  ,M_PACKED4	,800 ,600,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x203  ,M_LIN8	,800 ,600,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0}, // Line Wars II, S3 accelerated 800x600
{ 0x204  ,M_PACKED4	,1024,768,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x205  ,M_LIN8	,1024,768,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x206  ,M_PACKED4	,1280,960,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1024,160,960 ,0, 0}, // TODO VERIFY THIS
{ 0x207  ,M_LIN8	,1152,864,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,182 ,948 ,144,864 ,0, 0},
{ 0x208  ,M_PACKED4	,1280,1024,160,64,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},
{ 0x209  ,M_LIN15	,1152,864,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,364 ,948 ,288,864 ,0, 0},
{ 0x20A  ,M_LIN16	,1152,864,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,364 ,948 ,288,864 ,0, 0},
{ 0x20B  ,M_LIN32	,1152,864,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,182 ,948 ,144,864 ,0, 0},

// Windows 3.1 + S386C928 driver expects this AND 2048 bytes per scanline. This is a 640x480 24bpp mode but the Windows 3.1
// driver assumes 2048 bytes per scanline and assumes this video mode is there. It will select this mode if you go into
// Windows SETUP and select "640x480 (1Meg)16 million colors". It was probably a budget mode for cards with only 1MB of
// video RAM since 32bpp 640x480 would need more than 1MB of RAM. There is already a 640x480 24bpp packed mode 0x216 without
// the rounding up. To avoid confusing VBEMP, and because the S3 driver ASSUMES this is here, it is marked as DO NOT LIST
// and will not appear in VBE mode enumeration.
{ 0x212  ,M_LIN24	,640 ,480,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,_S3_POW2_STRIDE | _DO_NOT_LIST, 0},

{ 0x213  ,M_LIN32	,640 ,400,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 ,0, 0},

// Some custom modes

// 720x480 3:2 modes
{ 0x21B  ,M_LIN4   ,720 ,480 ,90 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,90  ,480 ,_UNUSUAL_MODE, 0},
{ 0x21C  ,M_LIN8   ,720 ,480 ,90 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,90  ,480 ,_UNUSUAL_MODE, 0},
{ 0x21D  ,M_LIN15  ,720 ,480 ,90 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,525 ,180 ,480 ,_UNUSUAL_MODE, 0},
{ 0x21E  ,M_LIN16  ,720 ,480 ,90 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,525 ,180 ,480 ,_UNUSUAL_MODE, 0},
{ 0x21F  ,M_LIN32  ,720 ,480 ,90 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,90  ,480 ,_UNUSUAL_MODE, 0},

// 848x480 16:9 modes
{ 0x220  ,M_LIN4   ,848 ,480 ,106,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,106 ,480 ,_UNUSUAL_MODE, 0},
{ 0x221  ,M_LIN8   ,848 ,480 ,106,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,106 ,480 ,_UNUSUAL_MODE, 0},
{ 0x222  ,M_LIN15  ,848 ,480 ,106,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,525 ,212 ,480 ,_UNUSUAL_MODE, 0},
{ 0x223  ,M_LIN16  ,848 ,480 ,106,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,525 ,212 ,480 ,_UNUSUAL_MODE, 0},
{ 0x224  ,M_LIN32  ,848 ,480 ,106,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,106 ,480 ,_UNUSUAL_MODE, 0},

// 1280x800 8:5 modes
{ 0x225  ,M_LIN4   ,1280,800 ,160,50 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,880 ,160 ,800 ,_UNUSUAL_MODE, 0},
{ 0x226  ,M_LIN8   ,1280,800 ,160,50 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,880 ,160 ,800 ,_UNUSUAL_MODE, 0},
{ 0x227  ,M_LIN15  ,1280,800 ,160,50 ,8 ,16 ,1 ,0xA0000 ,0x10000,400 ,880 ,320 ,800 ,_UNUSUAL_MODE, 0},
{ 0x228  ,M_LIN16  ,1280,800 ,160,50 ,8 ,16 ,1 ,0xA0000 ,0x10000,400 ,880 ,320 ,800 ,_UNUSUAL_MODE, 0},
{ 0x229  ,M_LIN32  ,1280,800 ,160,50 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,880 ,160 ,800 ,_UNUSUAL_MODE, 0},
{ 0x300  ,M_LIN24  ,1280,800 ,160,50 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,880 ,160 ,800 ,_UNUSUAL_MODE, 0},

// 1280x960 4:3 modes
{ 0x22a  ,M_LIN4   ,1280,960 ,160,60 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1020,160 ,960 ,_UNUSUAL_MODE, 0},
{ 0x22b  ,M_LIN8   ,1280,960 ,160,60 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1020,160 ,960 ,_UNUSUAL_MODE, 0},
{ 0x22c  ,M_LIN15  ,1280,960 ,160,60 ,8 ,16 ,1 ,0xA0000 ,0x10000,400 ,1020,320 ,960 ,_UNUSUAL_MODE, 0},
{ 0x22d  ,M_LIN16  ,1280,960 ,160,60 ,8 ,16 ,1 ,0xA0000 ,0x10000,400 ,1020,320 ,960 ,_UNUSUAL_MODE, 0},
{ 0x22e  ,M_LIN32  ,1280,960 ,160,60 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1020,160 ,960 ,_UNUSUAL_MODE, 0},
{ 0x301  ,M_LIN24  ,1280,960 ,160,60 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1020,160 ,960 ,_UNUSUAL_MODE, 0},

// 1400x1050 4:3 - 4bpp requires a hdisplayend value that is even, so round up
{ 0x250  ,M_LIN4   ,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 ,1100,176 ,1050,_UNUSUAL_MODE, 0},
{ 0x230  ,M_LIN8   ,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 ,1100,175 ,1050,_UNUSUAL_MODE, 0},
{ 0x231  ,M_LIN15  ,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,440 ,1100,350 ,1050,_UNUSUAL_MODE, 0},
{ 0x232  ,M_LIN16  ,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,440 ,1100,350 ,1050,_UNUSUAL_MODE, 0},
{ 0x233  ,M_LIN32  ,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 ,1100,175 ,1050,_UNUSUAL_MODE, 0},
{ 0x303  ,M_LIN24  ,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 ,1100,175 ,1050,_UNUSUAL_MODE, 0},

// 1440x900 8:5 modes
{ 0x234  ,M_LIN4   ,1440, 900,180,56 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 , 980,180 , 900,_UNUSUAL_MODE, 0},
{ 0x235  ,M_LIN8   ,1440, 900,180,56 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 , 980,180 , 900,_UNUSUAL_MODE, 0},
{ 0x236  ,M_LIN15  ,1440, 900,180,56 ,8 ,16 ,1 ,0xA0000 ,0x10000,440 , 980,360 , 900,_UNUSUAL_MODE, 0},
{ 0x237  ,M_LIN16  ,1440, 900,180,56 ,8 ,16 ,1 ,0xA0000 ,0x10000,440 , 980,360 , 900,_UNUSUAL_MODE, 0},
{ 0x238  ,M_LIN32  ,1440, 900,180,56 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 , 980,180 , 900,_UNUSUAL_MODE, 0},

// 1600x1200 4:3 rest - 32bpp needs more than 4 megs
{ 0x239  ,M_LIN4   ,1600,1200,200,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1240,200, 1200,0, 0},
{ 0x23a  ,M_LIN15  ,1600,1200,200,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,1240,400 ,1200,0, 0},
{ 0x23b  ,M_LIN16  ,1600,1200,200,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,1240,400 ,1200,0, 0},
{ 0x23c  ,M_LIN32  ,1600,1200,200,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1240,200 ,1200,0, 0},

// 1280x720 16:9 modes
{ 0x23D  ,M_LIN4   ,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,176 ,792 ,160 ,720 ,_HIGH_DEFINITION, 0},
{ 0x23E  ,M_LIN8   ,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,176 ,792 ,160 ,720 ,_HIGH_DEFINITION, 0},
{ 0x23F  ,M_LIN15  ,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,352 ,792 ,320 ,720 ,_HIGH_DEFINITION, 0},
{ 0x240  ,M_LIN16  ,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,352 ,792 ,320 ,720 ,_HIGH_DEFINITION, 0},
{ 0x241  ,M_LIN32  ,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,176 ,792 ,160 ,720 ,_HIGH_DEFINITION, 0},
{ 0x303  ,M_LIN24  ,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,176 ,792 ,160 ,720 ,_HIGH_DEFINITION, 0},

// 1920x1080 16:9 modes
{ 0x242  ,M_LIN4   ,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1188,240 ,1080,_HIGH_DEFINITION, 0},
{ 0x243  ,M_LIN8   ,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1188,240 ,1080,_HIGH_DEFINITION, 0},
{ 0x244  ,M_LIN15  ,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,528 ,1188,480 ,1080,_HIGH_DEFINITION, 0},
{ 0x245  ,M_LIN16  ,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,528 ,1188,480 ,1080,_HIGH_DEFINITION, 0},
{ 0x246  ,M_LIN32  ,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1188,240 ,1080,_HIGH_DEFINITION, 0},
{ 0x304  ,M_LIN24  ,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1188,240 ,1080,_HIGH_DEFINITION, 0},

// 960x720 4:3 modes
{ 0x247  ,M_LIN4   ,960,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,144 ,792 ,120 ,720 ,_HIGH_DEFINITION, 0},
{ 0x248  ,M_LIN8   ,960,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,144 ,792 ,120 ,720 ,_HIGH_DEFINITION, 0},
{ 0x249  ,M_LIN15  ,960,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,288 ,792 ,240 ,720 ,_HIGH_DEFINITION, 0},
{ 0x24A  ,M_LIN16  ,960,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,288 ,792 ,240 ,720 ,_HIGH_DEFINITION, 0},
{ 0x24B  ,M_LIN32  ,960,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,144 ,792 ,120 ,720 ,_HIGH_DEFINITION, 0},

// 1440x1080 4:3 modes
{ 0x24C  ,M_LIN4   ,1440,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1188,180 ,1080,_HIGH_DEFINITION, 0},
{ 0x24D  ,M_LIN8   ,1440,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1188,180 ,1080,_HIGH_DEFINITION, 0},
{ 0x24E  ,M_LIN15  ,1440,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,400 ,1188,360 ,1080,_HIGH_DEFINITION, 0},
{ 0x24F  ,M_LIN16  ,1440,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,400 ,1188,360 ,1080,_HIGH_DEFINITION, 0},
{ 0x2F0  ,M_LIN32  ,1440,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,1188,180 ,1080,_HIGH_DEFINITION, 0},

// 1920x1440 4:3 modes
{ 0x350  ,M_LIN4   ,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1584,240 ,1440,_HIGH_DEFINITION, 0},
{ 0x351  ,M_LIN8   ,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1584,240 ,1440,_HIGH_DEFINITION, 0},
{ 0x352  ,M_LIN15  ,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,528 ,1584,480 ,1440,_HIGH_DEFINITION, 0},
{ 0x353  ,M_LIN16  ,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,528 ,1584,480 ,1440,_HIGH_DEFINITION, 0},
{ 0x354  ,M_LIN32  ,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1584,240 ,1440,_HIGH_DEFINITION, 0},
{ 0x355  ,M_LIN24  ,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1584,240 ,1440,_HIGH_DEFINITION, 0},

// 1920x1200 16:10 modes
{ 0x360  ,M_LIN4   ,1920,1200,240,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1300,240 ,1200,_HIGH_DEFINITION, 0},
{ 0x361  ,M_LIN8   ,1920,1200,240,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1300,240 ,1200,_HIGH_DEFINITION, 0},
{ 0x362  ,M_LIN15  ,1920,1200,240,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,528 ,1300,480 ,1200,_HIGH_DEFINITION, 0},
{ 0x363  ,M_LIN16  ,1920,1200,240,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,528 ,1300,480 ,1200,_HIGH_DEFINITION, 0},
{ 0x364  ,M_LIN32  ,1920,1200,240,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1300,240 ,1200,_HIGH_DEFINITION, 0},
{ 0x365  ,M_LIN24  ,1920,1200,240,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1300,240 ,1200,_HIGH_DEFINITION, 0},

// 2560x1600 16:10 modes
{ 0x370  ,M_LIN4   ,2560,1600,320,100,8 ,16 ,1 ,0xA0000 ,0x10000,340 ,1700,320 ,1600,_HIGH_DEFINITION, 0},
{ 0x371  ,M_LIN8   ,2560,1600,320,100,8 ,16 ,1 ,0xA0000 ,0x10000,340 ,1700,320 ,1600,_HIGH_DEFINITION, 0},
{ 0x372  ,M_LIN15  ,2560,1600,320,100,8 ,16 ,1 ,0xA0000 ,0x10000,680 ,1700,640 ,1600,_HIGH_DEFINITION, 0},
{ 0x373  ,M_LIN16  ,2560,1600,320,100,8 ,16 ,1 ,0xA0000 ,0x10000,680 ,1700,640 ,1600,_HIGH_DEFINITION, 0},
{ 0x374  ,M_LIN32  ,2560,1600,320,100,8 ,16 ,1 ,0xA0000 ,0x10000,340 ,1700,320 ,1600,_HIGH_DEFINITION, 0},
{ 0x375  ,M_LIN24  ,2560,1600,320,100,8 ,16 ,1 ,0xA0000 ,0x10000,340 ,1700,320 ,1600,_HIGH_DEFINITION, 0},

// 2880x2160 4:3 modes
{ 0x380  ,M_LIN4   ,2880,2160,360,135,8 ,16 ,1 ,0xA0000 ,0x10000,380 ,2260,360 ,2160,_HIGH_DEFINITION, 0},
{ 0x381  ,M_LIN8   ,2880,2160,360,135,8 ,16 ,1 ,0xA0000 ,0x10000,380 ,2260,360 ,2160,_HIGH_DEFINITION, 0},
{ 0x382  ,M_LIN15  ,2880,2160,360,135,8 ,16 ,1 ,0xA0000 ,0x10000,760 ,2260,720 ,2160,_HIGH_DEFINITION, 0},
{ 0x383  ,M_LIN16  ,2880,2160,360,135,8 ,16 ,1 ,0xA0000 ,0x10000,760 ,2260,720 ,2160,_HIGH_DEFINITION, 0},
{ 0x384  ,M_LIN32  ,2880,2160,360,135,8 ,16 ,1 ,0xA0000 ,0x10000,380 ,2260,360 ,2160,_HIGH_DEFINITION, 0},
{ 0x385  ,M_LIN24  ,2880,2160,360,135,8 ,16 ,1 ,0xA0000 ,0x10000,380 ,2260,360 ,2160,_HIGH_DEFINITION, 0},

// 3840x2160 16:9 modes
{ 0x390  ,M_LIN4   ,3840,2160,480,135,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2260,480 ,2160,_HIGH_DEFINITION, 0},
{ 0x391  ,M_LIN8   ,3840,2160,480,135,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2260,480 ,2160,_HIGH_DEFINITION, 0},
{ 0x392  ,M_LIN15  ,3840,2160,480,135,8 ,16 ,1 ,0xA0000 ,0x10000,1000,2260,960 ,2160,_HIGH_DEFINITION, 0},
{ 0x393  ,M_LIN16  ,3840,2160,480,135,8 ,16 ,1 ,0xA0000 ,0x10000,1000,2260,960 ,2160,_HIGH_DEFINITION, 0},
{ 0x394  ,M_LIN32  ,3840,2160,480,135,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2260,480 ,2160,_HIGH_DEFINITION, 0},
{ 0x395  ,M_LIN24  ,3840,2160,480,135,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2260,480 ,2160,_HIGH_DEFINITION, 0},

// 4096x2160 modes
{ 0x3A0  ,M_LIN4   ,4096,2160,512,135,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,2260,512 ,2160,_HIGH_DEFINITION, 0},
{ 0x3A1  ,M_LIN8   ,4096,2160,512,135,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,2260,512 ,2160,_HIGH_DEFINITION, 0},
{ 0x3A2  ,M_LIN15  ,4096,2160,512,135,8 ,16 ,1 ,0xA0000 ,0x10000,1224,2260,1024,2160,_HIGH_DEFINITION, 0},
{ 0x3A3  ,M_LIN16  ,4096,2160,512,135,8 ,16 ,1 ,0xA0000 ,0x10000,1224,2260,1024,2160,_HIGH_DEFINITION, 0},
{ 0x3A4  ,M_LIN32  ,4096,2160,512,135,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,2260,512 ,2160,_HIGH_DEFINITION, 0},
{ 0x3A5  ,M_LIN24  ,4096,2160,512,135,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,2260,512 ,2160,_HIGH_DEFINITION, 0},

// 3840x2880 4:3 modes
{ 0x3B0  ,M_LIN4   ,3840,2880,480,180,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2960,480 ,2880,_HIGH_DEFINITION, 0},
{ 0x3B1  ,M_LIN8   ,3840,2880,480,180,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2960,480 ,2880,_HIGH_DEFINITION, 0},
{ 0x3B2  ,M_LIN15  ,3840,2880,480,180,8 ,16 ,1 ,0xA0000 ,0x10000,1000,2960,960 ,2880,_HIGH_DEFINITION, 0},
{ 0x3B3  ,M_LIN16  ,3840,2880,480,180,8 ,16 ,1 ,0xA0000 ,0x10000,1000,2960,960 ,2880,_HIGH_DEFINITION, 0},
{ 0x3B4  ,M_LIN32  ,3840,2880,480,180,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2960,480 ,2880,_HIGH_DEFINITION, 0},
{ 0x3B5  ,M_LIN24  ,3840,2880,480,180,8 ,16 ,1 ,0xA0000 ,0x10000,500 ,2960,480 ,2880,_HIGH_DEFINITION, 0},

// 4096x3072 4:3 modes
{ 0x3C0  ,M_LIN4   ,4096,3072,512,192,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,3172,512 ,3072,_HIGH_DEFINITION, 0},
{ 0x3C1  ,M_LIN8   ,4096,3072,512,192,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,3172,512 ,3072,_HIGH_DEFINITION, 0},
{ 0x3C2  ,M_LIN15  ,4096,3072,512,192,8 ,16 ,1 ,0xA0000 ,0x10000,1224,3172,1024,3072,_HIGH_DEFINITION, 0},
{ 0x3C3  ,M_LIN16  ,4096,3072,512,192,8 ,16 ,1 ,0xA0000 ,0x10000,1224,3172,1024,3072,_HIGH_DEFINITION, 0},
{ 0x3C4  ,M_LIN32  ,4096,3072,512,192,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,3172,512 ,3072,_HIGH_DEFINITION, 0},
{ 0x3C5  ,M_LIN24  ,4096,3072,512,192,8 ,16 ,1 ,0xA0000 ,0x10000,612 ,3172,512 ,3072,_HIGH_DEFINITION, 0},

// packed 16-color (4bpp) modes seen on a Toshiba Libretto VESA BIOS (Chips & Technologies 65550)
{ 0x25F  ,M_PACKED4,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,50  ,449 ,40  ,400 , _REPEAT1, 0},
{ 0x260  ,M_PACKED4,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80  ,400 ,0, 0},
{ 0x261  ,M_PACKED4,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80  ,480 ,0, 0},
{ 0x262  ,M_PACKED4,720 ,480 ,90 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,90  ,480 ,_UNUSUAL_MODE, 0},
{ 0x263  ,M_PACKED4,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,128 ,663 ,100 ,600 ,0, 0},
{ 0x264  ,M_PACKED4,848 ,480 ,106,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,525 ,106 ,480 ,_UNUSUAL_MODE, 0},
{ 0x265  ,M_PACKED4,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128 ,768 ,0, 0},
{ 0x266  ,M_PACKED4,1280,720 ,160,45 ,8 ,16 ,1 ,0xA0000 ,0x10000,176 ,792 ,160 ,720 ,_HIGH_DEFINITION, 0},
{ 0x267  ,M_PACKED4,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160 ,1024,0, 0},
{ 0x268  ,M_PACKED4,1440,900 ,180,56 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 ,980 ,180 ,900 ,_UNUSUAL_MODE, 0},
{ 0x269  ,M_PACKED4,1400,1050,175,66 ,8 ,16 ,1 ,0xA0000 ,0x10000,220 ,1100,176 ,1050,_UNUSUAL_MODE, 0},
{ 0x26A  ,M_PACKED4,1600,1200,200,75 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1240,200 ,1200,0, 0},
{ 0x26B  ,M_PACKED4,1920,1080,240,67 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1188,240 ,1080,_HIGH_DEFINITION, 0},
{ 0x356  ,M_PACKED4,1920,1440,240,90 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,1584,240 ,1440,_HIGH_DEFINITION, 0},

// dosbox IG 1bpp monochrome modes. 640x480 is already provided by MCGA 640x480 mode
{ 0x400  ,M_CGA2   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 ,0, 0},
{ 0x401  ,M_CGA2   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
{ 0x402  ,M_CGA2   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},
{ 0x403  ,M_CGA2   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
{ 0x404  ,M_CGA2   ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

VideoModeBlock ModeList_VGA_Text_200lines[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,320 ,200 ,40 ,25 ,8 , 8 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK | _DOUBLESCAN, 0},
{ 0x001  ,M_TEXT   ,320 ,200 ,40 ,25 ,8 , 8 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK | _DOUBLESCAN, 0},
{ 0x002  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 , 8 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0},
{ 0x003  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 , 8 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0}
};

VideoModeBlock ModeList_VGA_Text_350lines[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,320 ,350 ,40 ,25 ,8 ,14 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,350 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,320 ,350 ,40 ,25 ,8 ,14 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,350 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,640 ,350 ,80 ,25 ,8 ,14 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x003  ,M_TEXT   ,640 ,350 ,80 ,25 ,8 ,14 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x007  ,M_TEXT   ,720 ,350 ,80 ,25 ,9 ,14 ,8 ,0xB0000 ,0x1000 ,100 ,449 ,80 ,350 ,0, 0}
};

VideoModeBlock ModeList_VGA_Tseng[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x003  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN | _REPEAT1, 0},
{ 0x007  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB0000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},

{ 0x00D  ,M_EGA    ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xA0000 ,0x2000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN, 0},
{ 0x00E  ,M_EGA    ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xA0000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0},
{ 0x00F  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x010  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x011  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x012  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x013  ,M_VGA    ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x2000 ,100 ,449 ,80 ,400 ,_REPEAT1, 0},
{ 0x018  ,M_TEXT   ,1056 ,352, 132,44, 8, 8, 1 ,0xB0000 ,0x4000, 166, 428, 132, 352, 0, 0},
{ 0x019  ,M_TEXT   ,1056 ,350, 132,25, 8, 14,1 ,0xB0000 ,0x2000, 166, 428, 132, 350, 0, 0},
{ 0x01A  ,M_TEXT   ,1056 ,364, 132,28, 8, 13,1 ,0xB0000 ,0x2000, 192, 429, 132, 364, 0, 0},
/* 21h-24h, 26h, 2Ah: values for the ET3000, Tseng_SetupModeList changes them for the ET4000 BIOS */
{ 0x021  ,M_TEXT   ,1056 ,480, 132,60, 8, 8, 1 ,0xB8000 ,0x4000, 164, 508, 132, 480, 0, 0},/* ET4000 only */
{ 0x022  ,M_TEXT   ,1056 ,352, 132,44, 8, 8, 1 ,0xB8000 ,0x4000, 166, 428, 132, 352, 0, 0},
{ 0x023  ,M_TEXT   ,1056 ,350, 132,25, 8, 14,1 ,0xB8000 ,0x2000, 166, 428, 132, 350, 0, 0},
{ 0x024  ,M_TEXT   ,1056 ,364, 132,28, 8, 13,1 ,0xB8000 ,0x2000, 192, 429, 132, 364, 0, 0},
{ 0x025  ,M_LIN4   ,640 ,480 ,80 ,60 ,8 ,8  ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 , 0, 0},
{ 0x026  ,M_TEXT   ,640 ,480 ,80 ,60 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,100 ,525 ,80 ,480 , 0, 0},
{ 0x029  ,M_LIN4   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0xA000, 128 ,663 ,100,600 , 0, 0},
{ 0x02A  ,M_TEXT   ,800 ,600 ,100,40 ,8 ,15 ,1 ,0xB8000 ,0x2000 ,127 ,634 ,100,600 , 0, 0},/* ET4000 only */
{ 0x02D  ,M_LIN8   ,640 ,350 ,80 ,25 ,8 ,14 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,350 , 0, 0},
{ 0x02E  ,M_LIN8   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 , 0, 0},
{ 0x02F  ,M_LIN8   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 , 0, 0},/* ET4000 only */
{ 0x030  ,M_LIN8   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,128 ,663 ,100,600 , 0, 0},
{ 0x036  ,M_LIN4   ,960 , 720,120,45 ,8 ,16 ,1 ,0xA0000 ,0xA000, 120 ,800 ,120,720 , 0, 0},/* STB only */
{ 0x037  ,M_LIN4   ,1024, 768,128,48 ,8 ,16 ,1 ,0xA0000 ,0xA000, 128 ,800 ,128,768 , 0, 0},
{ 0x038  ,M_LIN8   ,1024 ,768,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,800 ,128,768 , 0, 0},/* ET4000 only */
{ 0x03D  ,M_LIN4   ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0xA000, 160 ,1152,160,1024, 0, 0},/* newer ET4000 */
{ 0x03E  ,M_LIN4   ,1280, 960,160,60 ,8 ,16 ,1 ,0xA0000 ,0xA000, 160 ,1024,160,960 , 0, 0},/* Definicon only */ 
/* Olivetti M24, AT&T 6300 */
{ 0x040  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x06A  ,M_LIN4   ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0xA000, 128 ,663 ,100,600 , 0, 0},/* newer ET4000 */

/* Toshiba T3100, J-3100 */
{ 0x074  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x075  ,M_EGA    ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,400 ,0, 0},

// Sierra SC1148x Hi-Color DAC modes
{ 0x213  ,M_LIN15  ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 , _VGA_PIXEL_DOUBLE | _REPEAT1, 0},
{ 0x22D  ,M_LIN15  ,640 ,350 ,80 ,25 ,8 ,14 ,1 ,0xA0000 ,0x10000,200 ,449 ,160,350 , 0, 0},
{ 0x22E  ,M_LIN15  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,525 ,160,480 , 0, 0},
{ 0x22F  ,M_LIN15  ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,449 ,160,400 , 0, 0},
{ 0x230  ,M_LIN15  ,800 ,600 ,100,37 ,8 ,16 ,1 ,0xA0000 ,0x10000,264 ,628 ,200,600 , 0, 0},

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

/* The ET4000 BIOS text modes 22h-24h use other font heights than the ET3000 BIOS, and 26h is 720 dots wide */
static VideoModeBlock *Tseng_ModeList(void) {
	static int setup_for = -1;
	if (setup_for != (int)svgaCard) {
		const bool et4k = (svgaCard == SVGA_TsengET4K);
		setup_for = (int)svgaCard;
		for (VideoModeBlock *b = ModeList_VGA_Tseng;b->mode != 0xffff;b++) {
			switch (b->mode) {
				case 0x22: b->sheight = et4k ? 396 : 352; b->cheight = et4k ? 9 : 8; b->vtotal = et4k ? 436 : 428; b->vdispend = b->sheight; break;
				case 0x23: b->sheight = et4k ? 400 : 350; b->cheight = et4k ? 16 : 14; b->vtotal = et4k ? 436 : 428; b->vdispend = b->sheight; break;
				case 0x24: b->sheight = et4k ? 392 : 364; b->cheight = et4k ? 14 : 13; b->vtotal = et4k ? 436 : 429; b->vdispend = b->sheight; break;
				case 0x26: b->swidth = et4k ? 720 : 640; b->cwidth = et4k ? 9 : 8; break;
				default: break;
			}
		}
	}
	return ModeList_VGA_Tseng;
}

VideoModeBlock ModeList_VGA_Paradise[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x003  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN | _REPEAT1, 0},
{ 0x007  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB0000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},

{ 0x00D  ,M_EGA    ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xA0000 ,0x2000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN, 0},
{ 0x00E  ,M_EGA    ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xA0000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0},
{ 0x00F  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x010  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x011  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x012  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x013  ,M_VGA    ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x2000 ,100 ,449 ,80 ,400 ,_REPEAT1, 0},

/* Olivetti M24, AT&T 6300 */
{ 0x040  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,100 ,449 ,80 ,400 ,0, 0},

{ 0x054  ,M_TEXT   ,1056 ,688, 132,43, 8, 9, 1, 0xB0000, 0x4000, 192, 720, 132,688, 0, 0},
{ 0x055  ,M_TEXT   ,1056 ,400, 132,25, 8, 16,1, 0xB0000, 0x2000, 192, 449, 132,400, 0, 0},
{ 0x056  ,M_TEXT   ,1056 ,688, 132,43, 8, 9, 1, 0xB0000, 0x4000, 192, 720, 132,688, 0, 0},
{ 0x057  ,M_TEXT   ,1056 ,400, 132,25, 8, 16,1, 0xB0000, 0x2000, 192, 449, 132,400, 0, 0},
{ 0x058  ,M_LIN4   ,800 , 600, 100,37, 8, 16,1, 0xA0000, 0xA000, 128 ,663 ,100,600, 0, 0},
{ 0x05C  ,M_LIN8   ,800 , 600 ,100,37 ,8 ,16,1 ,0xA0000 ,0x10000,128 ,663 ,100,600, 0, 0},
{ 0x05D  ,M_LIN4   ,1024, 768, 128,48 ,8, 16,1, 0xA0000, 0x10000,128 ,800 ,128,768 ,0, 0}, // documented only on C00 upwards
{ 0x05E  ,M_LIN8   ,640 , 400, 80 ,25, 8, 16,1, 0xA0000, 0x10000,100 ,449 ,80 ,400, 0, 0},
{ 0x05F  ,M_LIN8   ,640 , 480, 80 ,30, 8, 16,1, 0xA0000, 0x10000,100 ,525 ,80 ,480, 0, 0},

/* Toshiba T3100, J-3100 */
{ 0x074  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,100 ,449 ,80 ,400 ,0, 0},

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

/* ATI VGA Wonder (18800). The extended modes are programmed with the ATI BIOS register values, see
 * FinishSetMode_ATI(); the timings here only feed the generic part of the mode set. */
VideoModeBlock ModeList_VGA_ATI[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x003  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB8000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN | _REPEAT1, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN | _REPEAT1, 0},
{ 0x007  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB0000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},

{ 0x00D  ,M_EGA    ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xA0000 ,0x2000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK	| _DOUBLESCAN, 0},
{ 0x00E  ,M_EGA    ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xA0000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0},
{ 0x00F  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x010  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
{ 0x011  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x012  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x013  ,M_VGA    ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x2000 ,100 ,449 ,80 ,400 ,_REPEAT1, 0},

{ 0x023  ,M_TEXT   ,1056,350 ,132,25 ,8 ,14 ,1 ,0xB8000 ,0x2000 ,163 ,367 ,132,350 ,0, 0},
{ 0x027  ,M_TEXT   ,1056,350 ,132,25 ,8 ,14 ,1 ,0xB0000 ,0x2000 ,163 ,367 ,132,350 ,0, 0},
{ 0x033  ,M_TEXT   ,1056,352 ,132,44 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,163 ,367 ,132,352 ,0, 0},
{ 0x037  ,M_TEXT   ,1056,352 ,132,44 ,8 ,8  ,1 ,0xB0000 ,0x4000 ,163 ,367 ,132,352 ,0, 0},
{ 0x054  ,M_LIN4   ,800 ,600 ,100,42 ,8 ,14 ,1 ,0xA0000 ,0x10000,127 ,628 ,100,600 ,0, 0},
{ 0x055  ,M_LIN4   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,79  ,838 ,64 ,768 ,0, 0},/* 28800 only */
{ 0x05B  ,M_TEXT   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xB8000 ,0x2000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x061  ,M_LIN8   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,449 ,80 ,400 ,0, 0},
{ 0x062  ,M_LIN8   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,100 ,525 ,80 ,480 ,0, 0},
{ 0x063  ,M_LIN8   ,800 ,600 ,100,42 ,8 ,14 ,1 ,0xA0000 ,0x10000,127 ,628 ,100,600 ,0, 0},
{ 0x064  ,M_LIN8   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,158 ,838 ,128,768 ,0, 0},/* 28800, 1MB */
{ 0x065  ,M_PACKED4,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,79  ,838 ,64 ,768 ,0, 0},
{ 0x067  ,M_LIN4   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,79  ,838 ,64 ,768 ,0, 0},
{ 0x06A  ,M_LIN4   ,800 ,600 ,100,42 ,8 ,14 ,1 ,0xA0000 ,0x10000,132 ,628 ,100,600 ,0, 0},/* 28800 only */
{ 0x072  ,M_LIN15  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,200 ,525 ,160,480 ,0, 0},/* VGA Wonder XL, HiColor DAC */
{ 0x073  ,M_LIN15  ,800 ,600 ,100,42 ,8 ,14 ,1 ,0xA0000 ,0x10000,266 ,626 ,200,600 ,0, 0},/* VGA Wonder XL24 */
{ 0x075  ,M_LIN24  ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0x10000,298 ,525 ,240,480 ,0, 0},/* VGA Wonder XL24 */

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

/* The ATI 28800 BIOS has the 132x25 text modes 23h/27h with an 8x16 font and 400 lines, the 18800 BIOS with
 * an 8x14 font and 350 lines (vga_ati.cpp has the register values) */
void INT10_ATI28800_ModeList(bool is28800) {
	for (VideoModeBlock *m = ModeList_VGA_ATI; m->mode != 0xFFFF; m++) {
		if (m->mode == 0x23 || m->mode == 0x27) {
			m->sheight = m->vdispend = is28800 ? 400 : 350;
			m->cheight = is28800 ? 16 : 14;
			m->htotal = is28800 ? 159 : 163;
			m->vtotal = is28800 ? 449 : 367;
		}
	}
}

VideoModeBlock ModeList_EGA_200[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x0800 ,61  ,262 ,40 ,200 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x0800 ,61  ,262 ,40 ,200 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xB8000 ,0x1000 ,118 ,262 ,80 ,200 ,0, 0},
{ 0x003  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xB8000 ,0x1000 ,118 ,262 ,80 ,200 ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,61  ,262 ,40 ,200 ,_EGA_HALF_CLOCK	| _REPEAT1},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,61  ,262 ,40 ,200 ,_EGA_HALF_CLOCK	| _REPEAT1},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,118 ,262 ,80 ,200 ,_REPEAT1, 0},
{ 0x007  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 ,8  ,8 ,0xB0000 ,0x1000 ,118 ,262 ,80 ,200 ,0, 0},
{ 0x00D  ,M_EGA    ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xA0000 ,0x2000 ,61  ,262 ,40 ,200 ,_EGA_HALF_CLOCK, 0},
{ 0x00E  ,M_EGA    ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xA0000 ,0x4000 ,118 ,262 ,80 ,200 ,0, 0},

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

/* NTS: I will *NOT* set the double scanline flag for 200 line modes.
 *      The modes listed here are intended to reflect the actual raster sent to the EGA monitor,
 *      not what you think looks better. EGA as far as I know, is either sent a 200-line mode,
 *      or a 350-line mode. There is no VGA-like 200 to 400 line doubling. */
VideoModeBlock ModeList_EGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,320 ,350 ,40 ,25 ,8 ,14 ,8 ,0xB8000 ,0x0800 ,50  ,366 ,40 ,350 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,320 ,350 ,40 ,25 ,8 ,14 ,8 ,0xB8000 ,0x0800 ,50  ,366 ,40 ,350 ,_EGA_HALF_CLOCK, 0},
{ 0x002  ,M_TEXT   ,640 ,350 ,80 ,25 ,8 ,14 ,8 ,0xB8000 ,0x1000 ,96  ,366 ,80 ,350 ,0, 0},
{ 0x003  ,M_TEXT   ,640 ,350 ,80 ,25 ,8 ,14 ,8 ,0xB8000 ,0x1000 ,96  ,366 ,80 ,350 ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,60  ,262 ,40 ,200 ,_EGA_HALF_CLOCK	| _REPEAT1},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,60  ,262 ,40 ,200 ,_EGA_HALF_CLOCK	| _REPEAT1},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,117 ,262 ,80 ,200 ,_REPEAT1},
{ 0x007  ,M_TEXT   ,720 ,350 ,80 ,25 ,9 ,14 ,8 ,0xB0000 ,0x1000 ,101 ,370 ,80 ,350 ,0, 0},

{ 0x00D  ,M_EGA    ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xA0000 ,0x2000 ,60  ,262 ,40 ,200 ,_EGA_HALF_CLOCK, 0},
{ 0x00E  ,M_EGA    ,640 ,200 ,80 ,25 ,8 ,8  ,4 ,0xA0000 ,0x4000 ,117 ,262 ,80 ,200 ,0, 0},
{ 0x00F  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,101 ,370 ,80 ,350 ,0, 0},
{ 0x010  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,96  ,366 ,80 ,350 ,0, 0},

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

VideoModeBlock ModeList_JEGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x000  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x001  ,M_TEXT   ,360 ,400 ,40 ,25 ,9 ,16 ,8 ,0xB8000 ,0x0800 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK | _DOUBLESCAN, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,50  ,449 ,40 ,400 ,_EGA_HALF_CLOCK | _DOUBLESCAN, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,100 ,449 ,80 ,400 ,_DOUBLESCAN, 0},
{ 0x007  ,M_TEXT   ,720 ,400 ,80 ,25 ,9 ,16 ,8 ,0xB0000 ,0x1000 ,100 ,449 ,80 ,400 ,0, 0},
{ 0x010  ,M_EGA    ,640 ,350 ,80 ,25 ,8 ,14 ,2 ,0xA0000 ,0x8000 ,100 ,449 ,80 ,350 ,0, 0},
// JEGA modes for AX
//{ 0x002  ,M_JEGA_TEXT   ,640 ,480 ,80 ,25 ,8 ,19 ,8 ,0xB8000 ,0x1000 ,96  ,525 ,80 ,480 ,0, 0},//AX-2 is not implemented;
{ 0x003  ,M_TEXT   ,640 ,480 ,80 ,25 ,8 ,19 ,8 ,0xB8000 ,0x1000 ,96  ,525 ,80 ,480 ,0, 0},
//{ 0x052  ,M_JEGA_GFX   ,640 ,480 ,80 ,25 ,8 ,19 ,8 ,0xA0000 ,0x10000 ,96  ,525 ,80 ,480 ,0, 0},//AX-2 is not implemented;
//{ 0x053  ,M_EGA    ,640 ,480 ,80 ,25 ,8 ,19 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x053  ,M_EGA    ,640 ,480 ,80 ,25 ,8 ,19 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},

{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

VideoModeBlock ModeList_OTHER[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde ,special flags */
{ 0x000  ,M_TEXT   ,320 ,400 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x0800 ,56  ,31  ,40 ,25  ,0, 0},
{ 0x001  ,M_TEXT   ,320 ,400 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x0800 ,56  ,31  ,40 ,25  ,0, 0},
{ 0x002  ,M_TEXT   ,640 ,400 ,80 ,25 ,8 ,8  ,4 ,0xB8000 ,0x1000 ,113 ,31  ,80 ,25  ,0, 0},
{ 0x003  ,M_TEXT   ,640 ,400 ,80 ,25 ,8 ,8  ,4 ,0xB8000 ,0x1000 ,113 ,31  ,80 ,25  ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,56  ,127 ,40 ,100 ,0, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,56  ,127 ,40 ,100 ,0, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,56  ,127 ,40 ,100 ,0, 0},
{ 0x008  ,M_TANDY16,160 ,200 ,20 ,25 ,8 ,8  ,8 ,0xB8000 ,0x2000 ,56  ,127 ,40 ,100 ,0, 0},
{ 0x009  ,M_TANDY16,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x2000 ,113 ,63  ,80 ,50  ,0, 0},
{ 0x00A  ,M_CGA4   ,640 ,200 ,80 ,25 ,8 ,8  ,8 ,0xB8000 ,0x2000 ,113 ,63  ,80 ,50  ,0, 0},
//{ 0x00E  ,M_TANDY16,640 ,200 ,80 ,25 ,8 ,8  ,8 ,0xA0000 ,0x10000 ,113 ,256 ,80 ,200 ,0, 0},
/* Olivetti M24 / AT&T 6300 native 640x400 mono. vde(100)*(max_scanline+1=4)=400 visible lines. */
{ 0x040  ,M_DCGA   ,640 ,400 ,80 ,25 ,8 ,16 ,1 ,0xB8000 ,0x8000 ,113 ,110 ,80 ,100 ,0, 0},
/* IBM 3270 PC APA modes (LINEAR, 350 lines of 90 bytes at B8000). vde(25)*(cheight=14)=350 lines.
 * hde=90 char-clocks; mode 0x30 renders 8 px/byte (720 wide), mode 0x31 renders 4 px/byte (360 wide). */
{ 0x030  ,M_CGA2   ,720 ,350 ,90 ,25 ,8 ,14 ,1 ,0xB8000 ,0x8000 ,110 ,30  ,90 ,25  ,0, 0},
{ 0x031  ,M_CGA4   ,360 ,350 ,45 ,25 ,8 ,14 ,1 ,0xB8000 ,0x8000 ,110 ,30  ,90 ,25  ,0, 0},
{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0 , 0},
};

/* MCGA mode list.
 * These are based off of a register capture of actual MCGA hardware for each mode.
 * According to register captures, all modes seem to be consistently programmed as if
 * for 40x25 CGA modes, including 80x25 modes.
 *
 * These modes should generally make a 70Hz VGA compatible output, except 640x480 2-color MCGA
 * mode, which should make a 60Hz VGA compatible mode.
 *
 * Register values are CGA-like, meaning that the modes are defined in character clocks
 * horizontally and character cells vertically and the actual scan line numbers are determined
 * by the vertical param times max scanline.
 *
 * According to the register dump I made, vertical total values don't fully make sense and
 * may be nonsensical and handled differently for emulation purposes. They're weird.
 *
 * When I can figure out which ones are directly handled, doubled, or just ignored, I can
 * update this table and the emulation to match it.
 *
 * Until then, this is close enough. */
VideoModeBlock ModeList_MCGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde ,special flags */
{ 0x000  ,M_TEXT   ,320 ,400 ,40 ,25 ,8 ,16 ,8 ,0xB8000 ,0x0800 ,49  ,26  ,40 ,25  ,0, 0},
{ 0x001  ,M_TEXT   ,320 ,400 ,40 ,25 ,8 ,16 ,8 ,0xB8000 ,0x0800 ,49  ,26  ,40 ,25  ,0, 0},
{ 0x002  ,M_TEXT   ,640 ,400 ,80 ,25 ,8 ,16 ,8 ,0xB8000 ,0x1000 ,49  ,26  ,40 ,25  ,0, 0},
{ 0x003  ,M_TEXT   ,640 ,400 ,80 ,25 ,8 ,16 ,8 ,0xB8000 ,0x1000 ,49  ,26  ,40 ,25  ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,49  ,108 ,40 ,100 ,0, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,49  ,108 ,40 ,100 ,0, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,49  ,108 ,40 ,100 ,0, 0},
{ 0x011  ,M_CGA2   ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,49  ,127 ,40 ,120 ,0, 0}, // note 1
{ 0x013  ,M_VGA    ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x2000 ,49  ,108 ,40 ,100 ,0, 0}, // note 1
{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0, 0},
};
/* MCGA with a 200-line monitor (machine=mcga200; the IBM PS/2 Model 30 BIOS senses monitor ID 0 and uses its
 * 200-line parameter table, 8x8 text font, char height 8). Mode 11h needs a 400-line monitor and is rejected.
 * The BIOS programs the vertical registers in scan lines (displayed C7h, 200 lines); this emulation takes them
 * in character rows as the CGA, so the CGA's vertical values: 262 lines, 200 displayed, about 60Hz. */
VideoModeBlock ModeList_MCGA_200[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde ,special flags */
{ 0x000  ,M_TEXT   ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x0800 ,55  ,31  ,40 ,25  ,0, 0},
{ 0x001  ,M_TEXT   ,320 ,200 ,40 ,25 ,8 ,8  ,8 ,0xB8000 ,0x0800 ,55  ,31  ,40 ,25  ,0, 0},
{ 0x002  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 ,8  ,8 ,0xB8000 ,0x1000 ,55  ,31  ,40 ,25  ,0, 0},
{ 0x003  ,M_TEXT   ,640 ,200 ,80 ,25 ,8 ,8  ,8 ,0xB8000 ,0x1000 ,55  ,31  ,40 ,25  ,0, 0},
{ 0x004  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,55  ,127 ,40 ,100 ,0, 0},
{ 0x005  ,M_CGA4   ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,55  ,127 ,40 ,100 ,0, 0},
{ 0x006  ,M_CGA2   ,640 ,200 ,80 ,25 ,8 ,8  ,1 ,0xB8000 ,0x4000 ,55  ,127 ,40 ,100 ,0, 0},
{ 0x013  ,M_VGA    ,320 ,200 ,40 ,25 ,8 ,8  ,1 ,0xA0000 ,0x2000 ,55  ,127 ,40 ,100 ,0, 0},
{0xFFFF  ,M_ERROR  ,0   ,0   ,0  ,0  ,0 ,0  ,0 ,0x00000 ,0x0000 ,0   ,0   ,0  ,0   ,0, 0},
};

// note 1: CGA-like 200-line vertical timing is programmed into the registers, and then the
//         hardware doubles them again. The max scanline row is zero in these modes, so
//         doubling twice is the only way it could work.

VideoModeBlock Hercules_Mode=
{ 0x007  ,M_TEXT   ,640 ,350 ,80 ,25 ,8 ,14 ,1 ,0xB0000 ,0x1000 ,97 ,25  ,80 ,25  ,0, 0};

VideoModeBlock PC98_Mode=
{ 0x000  ,M_PC98   ,640 ,400 ,80 ,25 ,8 ,14 ,1 ,0xA0000 ,0x1000 ,97 ,25  ,80 ,25  ,0, 0};

static uint8_t text_palette[64][3]=
{
  {0x00,0x00,0x00},{0x00,0x00,0x2a},{0x00,0x2a,0x00},{0x00,0x2a,0x2a},{0x2a,0x00,0x00},{0x2a,0x00,0x2a},{0x2a,0x2a,0x00},{0x2a,0x2a,0x2a},
  {0x00,0x00,0x15},{0x00,0x00,0x3f},{0x00,0x2a,0x15},{0x00,0x2a,0x3f},{0x2a,0x00,0x15},{0x2a,0x00,0x3f},{0x2a,0x2a,0x15},{0x2a,0x2a,0x3f},
  {0x00,0x15,0x00},{0x00,0x15,0x2a},{0x00,0x3f,0x00},{0x00,0x3f,0x2a},{0x2a,0x15,0x00},{0x2a,0x15,0x2a},{0x2a,0x3f,0x00},{0x2a,0x3f,0x2a},
  {0x00,0x15,0x15},{0x00,0x15,0x3f},{0x00,0x3f,0x15},{0x00,0x3f,0x3f},{0x2a,0x15,0x15},{0x2a,0x15,0x3f},{0x2a,0x3f,0x15},{0x2a,0x3f,0x3f},
  {0x15,0x00,0x00},{0x15,0x00,0x2a},{0x15,0x2a,0x00},{0x15,0x2a,0x2a},{0x3f,0x00,0x00},{0x3f,0x00,0x2a},{0x3f,0x2a,0x00},{0x3f,0x2a,0x2a},
  {0x15,0x00,0x15},{0x15,0x00,0x3f},{0x15,0x2a,0x15},{0x15,0x2a,0x3f},{0x3f,0x00,0x15},{0x3f,0x00,0x3f},{0x3f,0x2a,0x15},{0x3f,0x2a,0x3f},
  {0x15,0x15,0x00},{0x15,0x15,0x2a},{0x15,0x3f,0x00},{0x15,0x3f,0x2a},{0x3f,0x15,0x00},{0x3f,0x15,0x2a},{0x3f,0x3f,0x00},{0x3f,0x3f,0x2a},
  {0x15,0x15,0x15},{0x15,0x15,0x3f},{0x15,0x3f,0x15},{0x15,0x3f,0x3f},{0x3f,0x15,0x15},{0x3f,0x15,0x3f},{0x3f,0x3f,0x15},{0x3f,0x3f,0x3f}
};

static uint8_t mtext_palette[64][3]=
{
  {0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},
  {0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},
  {0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},
  {0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},
  {0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},
  {0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},
  {0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},
  {0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f} 
};

static uint8_t mtext_s3_palette[64][3]=
{
  {0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},
  {0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},
  {0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},
  {0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},
  {0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},{0x00,0x00,0x00},
  {0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},
  {0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},{0x2a,0x2a,0x2a},
  {0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f},{0x3f,0x3f,0x3f} 
};

static uint8_t ega_palette[64][3]=
{
  {0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
  {0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
  {0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
  {0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
  {0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
  {0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
  {0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
  {0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f}
};

static uint8_t cga_palette[16][3]=
{
	{0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
	{0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
};

static uint8_t cga_palette_2[64][3]=
{
	{0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
	{0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
	{0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
	{0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
	{0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
	{0x00,0x00,0x00}, {0x00,0x00,0x2a}, {0x00,0x2a,0x00}, {0x00,0x2a,0x2a}, {0x2a,0x00,0x00}, {0x2a,0x00,0x2a}, {0x2a,0x15,0x00}, {0x2a,0x2a,0x2a},
	{0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
	{0x15,0x15,0x15}, {0x15,0x15,0x3f}, {0x15,0x3f,0x15}, {0x15,0x3f,0x3f}, {0x3f,0x15,0x15}, {0x3f,0x15,0x3f}, {0x3f,0x3f,0x15}, {0x3f,0x3f,0x3f},
};

static uint8_t vga_palette[248][3]=
{
  {0x00,0x00,0x00},{0x00,0x00,0x2a},{0x00,0x2a,0x00},{0x00,0x2a,0x2a},{0x2a,0x00,0x00},{0x2a,0x00,0x2a},{0x2a,0x15,0x00},{0x2a,0x2a,0x2a},
  {0x15,0x15,0x15},{0x15,0x15,0x3f},{0x15,0x3f,0x15},{0x15,0x3f,0x3f},{0x3f,0x15,0x15},{0x3f,0x15,0x3f},{0x3f,0x3f,0x15},{0x3f,0x3f,0x3f},
  {0x00,0x00,0x00},{0x05,0x05,0x05},{0x08,0x08,0x08},{0x0b,0x0b,0x0b},{0x0e,0x0e,0x0e},{0x11,0x11,0x11},{0x14,0x14,0x14},{0x18,0x18,0x18},
  {0x1c,0x1c,0x1c},{0x20,0x20,0x20},{0x24,0x24,0x24},{0x28,0x28,0x28},{0x2d,0x2d,0x2d},{0x32,0x32,0x32},{0x38,0x38,0x38},{0x3f,0x3f,0x3f},
  {0x00,0x00,0x3f},{0x10,0x00,0x3f},{0x1f,0x00,0x3f},{0x2f,0x00,0x3f},{0x3f,0x00,0x3f},{0x3f,0x00,0x2f},{0x3f,0x00,0x1f},{0x3f,0x00,0x10},
  {0x3f,0x00,0x00},{0x3f,0x10,0x00},{0x3f,0x1f,0x00},{0x3f,0x2f,0x00},{0x3f,0x3f,0x00},{0x2f,0x3f,0x00},{0x1f,0x3f,0x00},{0x10,0x3f,0x00},
  {0x00,0x3f,0x00},{0x00,0x3f,0x10},{0x00,0x3f,0x1f},{0x00,0x3f,0x2f},{0x00,0x3f,0x3f},{0x00,0x2f,0x3f},{0x00,0x1f,0x3f},{0x00,0x10,0x3f},
  {0x1f,0x1f,0x3f},{0x27,0x1f,0x3f},{0x2f,0x1f,0x3f},{0x37,0x1f,0x3f},{0x3f,0x1f,0x3f},{0x3f,0x1f,0x37},{0x3f,0x1f,0x2f},{0x3f,0x1f,0x27},

  {0x3f,0x1f,0x1f},{0x3f,0x27,0x1f},{0x3f,0x2f,0x1f},{0x3f,0x37,0x1f},{0x3f,0x3f,0x1f},{0x37,0x3f,0x1f},{0x2f,0x3f,0x1f},{0x27,0x3f,0x1f},
  {0x1f,0x3f,0x1f},{0x1f,0x3f,0x27},{0x1f,0x3f,0x2f},{0x1f,0x3f,0x37},{0x1f,0x3f,0x3f},{0x1f,0x37,0x3f},{0x1f,0x2f,0x3f},{0x1f,0x27,0x3f},
  {0x2d,0x2d,0x3f},{0x31,0x2d,0x3f},{0x36,0x2d,0x3f},{0x3a,0x2d,0x3f},{0x3f,0x2d,0x3f},{0x3f,0x2d,0x3a},{0x3f,0x2d,0x36},{0x3f,0x2d,0x31},
  {0x3f,0x2d,0x2d},{0x3f,0x31,0x2d},{0x3f,0x36,0x2d},{0x3f,0x3a,0x2d},{0x3f,0x3f,0x2d},{0x3a,0x3f,0x2d},{0x36,0x3f,0x2d},{0x31,0x3f,0x2d},
  {0x2d,0x3f,0x2d},{0x2d,0x3f,0x31},{0x2d,0x3f,0x36},{0x2d,0x3f,0x3a},{0x2d,0x3f,0x3f},{0x2d,0x3a,0x3f},{0x2d,0x36,0x3f},{0x2d,0x31,0x3f},
  {0x00,0x00,0x1c},{0x07,0x00,0x1c},{0x0e,0x00,0x1c},{0x15,0x00,0x1c},{0x1c,0x00,0x1c},{0x1c,0x00,0x15},{0x1c,0x00,0x0e},{0x1c,0x00,0x07},
  {0x1c,0x00,0x00},{0x1c,0x07,0x00},{0x1c,0x0e,0x00},{0x1c,0x15,0x00},{0x1c,0x1c,0x00},{0x15,0x1c,0x00},{0x0e,0x1c,0x00},{0x07,0x1c,0x00},
  {0x00,0x1c,0x00},{0x00,0x1c,0x07},{0x00,0x1c,0x0e},{0x00,0x1c,0x15},{0x00,0x1c,0x1c},{0x00,0x15,0x1c},{0x00,0x0e,0x1c},{0x00,0x07,0x1c},

  {0x0e,0x0e,0x1c},{0x11,0x0e,0x1c},{0x15,0x0e,0x1c},{0x18,0x0e,0x1c},{0x1c,0x0e,0x1c},{0x1c,0x0e,0x18},{0x1c,0x0e,0x15},{0x1c,0x0e,0x11},
  {0x1c,0x0e,0x0e},{0x1c,0x11,0x0e},{0x1c,0x15,0x0e},{0x1c,0x18,0x0e},{0x1c,0x1c,0x0e},{0x18,0x1c,0x0e},{0x15,0x1c,0x0e},{0x11,0x1c,0x0e},
  {0x0e,0x1c,0x0e},{0x0e,0x1c,0x11},{0x0e,0x1c,0x15},{0x0e,0x1c,0x18},{0x0e,0x1c,0x1c},{0x0e,0x18,0x1c},{0x0e,0x15,0x1c},{0x0e,0x11,0x1c},
  {0x14,0x14,0x1c},{0x16,0x14,0x1c},{0x18,0x14,0x1c},{0x1a,0x14,0x1c},{0x1c,0x14,0x1c},{0x1c,0x14,0x1a},{0x1c,0x14,0x18},{0x1c,0x14,0x16},
  {0x1c,0x14,0x14},{0x1c,0x16,0x14},{0x1c,0x18,0x14},{0x1c,0x1a,0x14},{0x1c,0x1c,0x14},{0x1a,0x1c,0x14},{0x18,0x1c,0x14},{0x16,0x1c,0x14},
  {0x14,0x1c,0x14},{0x14,0x1c,0x16},{0x14,0x1c,0x18},{0x14,0x1c,0x1a},{0x14,0x1c,0x1c},{0x14,0x1a,0x1c},{0x14,0x18,0x1c},{0x14,0x16,0x1c},
  {0x00,0x00,0x10},{0x04,0x00,0x10},{0x08,0x00,0x10},{0x0c,0x00,0x10},{0x10,0x00,0x10},{0x10,0x00,0x0c},{0x10,0x00,0x08},{0x10,0x00,0x04},
  {0x10,0x00,0x00},{0x10,0x04,0x00},{0x10,0x08,0x00},{0x10,0x0c,0x00},{0x10,0x10,0x00},{0x0c,0x10,0x00},{0x08,0x10,0x00},{0x04,0x10,0x00},

  {0x00,0x10,0x00},{0x00,0x10,0x04},{0x00,0x10,0x08},{0x00,0x10,0x0c},{0x00,0x10,0x10},{0x00,0x0c,0x10},{0x00,0x08,0x10},{0x00,0x04,0x10},
  {0x08,0x08,0x10},{0x0a,0x08,0x10},{0x0c,0x08,0x10},{0x0e,0x08,0x10},{0x10,0x08,0x10},{0x10,0x08,0x0e},{0x10,0x08,0x0c},{0x10,0x08,0x0a},
  {0x10,0x08,0x08},{0x10,0x0a,0x08},{0x10,0x0c,0x08},{0x10,0x0e,0x08},{0x10,0x10,0x08},{0x0e,0x10,0x08},{0x0c,0x10,0x08},{0x0a,0x10,0x08},
  {0x08,0x10,0x08},{0x08,0x10,0x0a},{0x08,0x10,0x0c},{0x08,0x10,0x0e},{0x08,0x10,0x10},{0x08,0x0e,0x10},{0x08,0x0c,0x10},{0x08,0x0a,0x10},
  {0x0b,0x0b,0x10},{0x0c,0x0b,0x10},{0x0d,0x0b,0x10},{0x0f,0x0b,0x10},{0x10,0x0b,0x10},{0x10,0x0b,0x0f},{0x10,0x0b,0x0d},{0x10,0x0b,0x0c},
  {0x10,0x0b,0x0b},{0x10,0x0c,0x0b},{0x10,0x0d,0x0b},{0x10,0x0f,0x0b},{0x10,0x10,0x0b},{0x0f,0x10,0x0b},{0x0d,0x10,0x0b},{0x0c,0x10,0x0b},
  {0x0b,0x10,0x0b},{0x0b,0x10,0x0c},{0x0b,0x10,0x0d},{0x0b,0x10,0x0f},{0x0b,0x10,0x10},{0x0b,0x0f,0x10},{0x0b,0x0d,0x10},{0x0b,0x0c,0x10}
};
VideoModeBlock * CurMode = NULL;

static bool SetCurMode(VideoModeBlock modeblock[],uint16_t mode) {
	Bitu i=0;
	while (modeblock[i].mode!=0xffff) {
		if (modeblock[i].mode!=mode)
			i++;
		/* Hack for VBE 1.2 modes and 24/32bpp ambiguity UNLESS the user changed the mode */
		else if (modeblock[i].mode >= 0x100 && modeblock[i].mode <= 0x11F &&
			!(modeblock[i].special & _USER_MODIFIED) &&
			((modeblock[i].type == M_LIN32 && !vesa12_modes_32bpp) ||
			 (modeblock[i].type == M_LIN24 && vesa12_modes_32bpp))) {
			/* ignore */
			i++;
		}
		/* ignore deleted modes */
		else if (modeblock[i].type == M_ERROR) {
			/* ignore */
			i++;
		}
		/* ignore disabled modes */
		else if (modeblock[i].special & (_USER_DISABLED|_BIOS_DISABLED)) {
			/* ignore */
			i++;
		}
		else {
			if ((!int10.vesa_oldvbe) || (ModeList_VGA[i].mode<0x120)) {
				CurMode=&modeblock[i];
#if defined(USE_TTF)
				conf_output = static_cast<Section_prop*>(control->GetSection("sdl"))->Get_string("output");
				if(conf_output.empty())conf_output = "default";
				if(finish_prepare) ttf_switch_off();
#endif
				return true;
			}
			return false;
		}
	}
	return false;
}

static void SetTextLines(void) {
	// check for scanline backwards compatibility (VESA text modes??)
	switch (real_readb(BIOSMEM_SEG,BIOSMEM_MODESET_CTL)&0x90) {
	case 0x80: // 200 lines emulation
		if (CurMode->mode <= 3) {
			CurMode = &ModeList_VGA_Text_200lines[CurMode->mode];
		} else if (CurMode->mode == 7) {
			CurMode = &ModeList_VGA_Text_350lines[4];
		}
		break;
	case 0x00: // 350 lines emulation
		if (CurMode->mode <= 3) {
			CurMode = &ModeList_VGA_Text_350lines[CurMode->mode];
		} else if (CurMode->mode == 7) {
			CurMode = &ModeList_VGA_Text_350lines[4];
		}
		break;
	}
}

bool DISP2_Active(void);
bool INT10_SetCurMode(void) {
	// bug fix: This code might match a VBE mode properly, but then revert it to some entirely different mode.
	//          This fixes a bug where VBETEST was getting weird wacky incorrect results for mode 0x10D (320x200 15bpp)
	//          because mode 0x10D is INT 10h mode 0x75, and mode 0x75 is also a JEGA mode in the modelist, causing
	//          VBE scanling and panning to behave as if M_CGA4.
	if (CurMode && CurMode->mode >= 0x100)
		return false;

	bool mode_changed=false;
	uint16_t bios_mode=(uint16_t)real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_MODE);
	if (CurMode == NULL || CurMode->mode != bios_mode) {
#if C_DEBUG
		if (bios_mode==7 && DISP2_Active()) {
			if ((real_readw(BIOSMEM_SEG,BIOSMEM_INITIAL_MODE)&0x30)!=0x30) return false;
			CurMode=&Hercules_Mode;
			return true;
		}
#endif
		switch (machine) {
		case MCH_CGA:
			if (bios_mode<7) mode_changed=SetCurMode(ModeList_OTHER,bios_mode);
			break;
		case MCH_OLIVETTI:
			if (bios_mode<7 || bios_mode==0x40) mode_changed=SetCurMode(ModeList_OTHER,bios_mode);
			break;
		case MCH_3270PC:
			if (bios_mode<7 || bios_mode==0x30 || bios_mode==0x31) mode_changed=SetCurMode(ModeList_OTHER,bios_mode);
			break;
		case MCH_MCGA:
			mode_changed=SetCurMode(mcga200?ModeList_MCGA_200:ModeList_MCGA,bios_mode);
			break;
		case TANDY_ARCH_CASE:
			if (bios_mode!=7 && bios_mode<=0xa) mode_changed=SetCurMode(ModeList_OTHER,bios_mode);
			break;
		case MCH_MDA:
		case MCH_HERC:
			break;
		case MCH_EGA:
			mode_changed=SetCurMode(ega200?ModeList_EGA_200:ModeList_EGA,bios_mode);
			break;
		case VGA_ARCH_CASE:
			switch (svgaCard) {
			case SVGA_TsengET4K:
			case SVGA_TsengET3K:
				mode_changed=SetCurMode(Tseng_ModeList(),bios_mode);
				break;
			case SVGA_ParadisePVGA1A:
				mode_changed=SetCurMode(ModeList_VGA_Paradise,bios_mode);
				break;
			case SVGA_ATI:
				mode_changed=SetCurMode(ModeList_VGA_ATI,bios_mode);
				break;
			case SVGA_S3Trio:
				if (bios_mode>=0x68 && CurMode->mode==(bios_mode+0x98)) break;
			default:
				mode_changed=SetCurMode(ModeList_VGA,bios_mode);
				break;
			}
			if (mode_changed && bios_mode<=3) {
				switch (real_readb(BIOSMEM_SEG,BIOSMEM_MODESET_CTL)&0x90) {
				case 0x00:
					CurMode=&ModeList_VGA_Text_350lines[bios_mode];
					break;
				case 0x80:
					CurMode=&ModeList_VGA_Text_200lines[bios_mode];
					break;
				}
			}
			break;
		default:
			break;
		}
	}
	return mode_changed;
}

#if defined(USE_TTF)
extern int switchoutput;
extern bool firstset;
#endif
/* monochrome modes: CRTC at 3B4h, text at B000h */
static bool INT10_IsMonoMode(Bitu mode) {
	if (mode == 7 || mode == 0xf) return true;
	if (svgaCard == SVGA_ATI && (mode == 0x27 || mode == 0x37)) return true; /* ATI 132-column monochrome text */
	return false;
}

static void FinishSetMode(bool clearmem) {
	/* Clear video memory if needs be */
	if (clearmem) {
        switch (CurMode->type) {
        case M_TANDY16:
        case M_CGA4:
            if ((machine==MCH_PCJR) && (CurMode->mode >= 9)) {
                // PCJR cannot access the full 32k at 0xb800
                for (uint16_t ct=0;ct<16*1024;ct++) {
                    // 0x1800 is the last 32k block in 128k, as set in the CRTCPU_PAGE register 
                    real_writew(0x1800,ct*2,0x0000);
                }
                break;
            }
            // fall-through
		case M_DCGA:
		case M_CGA2:
            if (machine == MCH_MCGA && CurMode->mode == 0x11) {
                for (uint16_t ct=0;ct<32*1024;ct++) {
                    real_writew( 0xa000,ct*2,0x0000);
                }
            }
            else {
                for (uint16_t ct=0;ct<((CurMode->type == M_DCGA || CurMode->type == M_TANDY16 || machine==MCH_3270PC)?32:16)*1024;ct+=2) {
                    real_writew( 0xb800,ct,0x0000);
                }
            }
			break;
		case M_TEXT: {
			uint16_t max = (uint16_t)(CurMode->ptotal*CurMode->plength)>>1;
			if (INT10_IsMonoMode(CurMode->mode)) {
				for (uint16_t ct=0;ct<max;ct++) real_writew(0xB000,ct*2,0x0720);
			}
			else {
				for (uint16_t ct=0;ct<max;ct++) real_writew(0xB800,ct*2,0x0720);
			}
			break;
		}
		case M_EGA:	
		case M_VGA:
		case M_LIN8:
		case M_LIN4:
		case M_LIN15:
		case M_LIN16:
		case M_LIN24:
		case M_LIN32:
        case M_PACKED4:
			/* Hack we just access the memory directly */
			memset(vga.mem.linear,0,vga.mem.memsize);
			break;
		default:
			break;
		}
	}
	/* Setup the BIOS */
	if (CurMode->mode<128) real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MODE,(uint8_t)CurMode->mode);
	/* Tseng HiColor modes (INT 10h AX=10F0h): the Tseng BIOS keeps the 256-color mode number (2Eh for 22Eh) */
	else if ((svgaCard == SVGA_TsengET4K || svgaCard == SVGA_TsengET3K) && (CurMode->mode & 0xff00) == 0x200)
		real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MODE,(uint8_t)(CurMode->mode & 0xff));
	else real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MODE,(uint8_t)(CurMode->mode-0x98));	//Looks like the s3 bios
#if 0
//#if defined(USE_TTF)
    if (TTF_using() && CurMode->type==M_TEXT) {
        if (ttf.inUse) {
            ttf.cols = (int)CurMode->twidth;
            ttf.lins = (int)CurMode->theight;
        } else if (ttf.lins && ttf.cols && !IS_PC98_ARCH && !IS_VGA_ARCH && CurMode->mode == 3) {
            CurMode->twidth = ttf.cols;
            CurMode->theight = ttf.lins;
        }
    }
#endif
	real_writew(BIOSMEM_SEG,BIOSMEM_NB_COLS,(uint16_t)CurMode->twidth);
	real_writew(BIOSMEM_SEG,BIOSMEM_PAGE_SIZE,(uint16_t)CurMode->plength);
	real_writew(BIOSMEM_SEG,BIOSMEM_CRTC_ADDRESS,INT10_IsMonoMode(CurMode->mode) ? 0x3b4 : 0x3d4);

	/* NTS: According to the IBM PS/2 BIOS interface Technical Reference (1987), BIOS DATA area fields
	 *      for number of rows and so on DO exist even for MCGA. */
	if (IS_EGAVGA_ARCH || machine == MCH_MCGA) {
		real_writeb(BIOSMEM_SEG,BIOSMEM_NB_ROWS,(uint8_t)(CurMode->theight-1));
		real_writew(BIOSMEM_SEG,BIOSMEM_CHAR_HEIGHT,(uint16_t)CurMode->cheight);
		real_writeb(BIOSMEM_SEG,BIOSMEM_VIDEO_CTL,(0x60|(clearmem?0:0x80)));
		// this is an index into the dcc table:
#if C_DEBUG
		if(IS_VGA_ARCH) real_writeb(BIOSMEM_SEG,BIOSMEM_DCC_INDEX,DISP2_Active()?0x0c:0x0b);
#else
		if(IS_VGA_ARCH) real_writeb(BIOSMEM_SEG,BIOSMEM_DCC_INDEX,0x0b);
#endif

		/* Set font pointer */
		if ((isJEGAEnabled()) && (CurMode->mode == 0x03 || CurMode->mode == 0x53))
			RealSetVec(0x43, int10.rom.font_19);
		else if (CurMode->mode<=3 || CurMode->mode==7)
			RealSetVec(0x43,int10.rom.font_8_first);
		else {
			switch (CurMode->cheight) {
			case 8:RealSetVec(0x43,int10.rom.font_8_first);break;
			case 14:RealSetVec(0x43,int10.rom.font_14);break;
			case 16:RealSetVec(0x43,int10.rom.font_16);break;
			}
		}
	}

	// Set cursor shape
	if (CurMode->type==M_TEXT) {
		INT10_SetCursorShape(CURSOR_SCAN_LINE_NORMAL, CURSOR_SCAN_LINE_END);
	}
	// Set cursor pos for page 0..7
	for (uint8_t ct=0;ct<8;ct++) INT10_SetCursorPos(0,0,ct);
	// Set active page 0
	INT10_SetActivePage(0);
	int10.text_row = real_readb(BIOSMEM_SEG, BIOSMEM_NB_ROWS);
	/* FIXME */
	VGA_DAC_UpdateColorPalette();
}

uint8_t TandyGetCRTPage(void) {
	uint16_t tom = mem_readw(BIOS_MEMORY_SIZE+2);

	if (CurMode->mode>=0x9)
		tom -= 32;
	else
		tom -= 16;

	const uint8_t bank = (tom >> 4u) & 7; /* KB to 16KB bank paying attention only to 16KB page in 128KB region */

	/* NTS: Some games like "Ducktales: Quest for Gold" require the bank value to be nonzero, or else it will
	 *      assume the machine is not Tandy and use CGA mode instead. */

	return ((CurMode->mode>=0x9) ? 0xc0 : 0x00) + (bank * 0x09);    /* 0x09 = 001001 equiv bank | (bank << 3) */
}

extern bool en_int33;
extern std::string j3type;
void SetVal(const std::string& secname, const std::string& preval, const std::string& val);

// IBM 3270 PC (5271) palette: it approximates each CGA colour with 4 primary levels (#30/#80/#A0/#C0).
// ponytail: these are John Elliott's measured approximations for colours 0-7; tune if colours look off.
static const uint8_t palette_5271[8][3] = {
	{0x00,0x00,0x00}, // 0 black
	{0x60,0x80,0xA8}, // 1 blue
	{0x00,0x80,0x00}, // 2 green
	{0x60,0xC0,0xA8}, // 3 cyan
	{0xA8,0x30,0x00}, // 4 red
	{0xC0,0x60,0x80}, // 5 magenta
	{0xA0,0x80,0x00}, // 6 yellow/brown
	{0xA0,0xA0,0x80}, // 7 white
};

bool INT10_SetVideoMode_OTHER(uint16_t mode,bool clearmem) {
	switch (machine) {
		case MCH_OLIVETTI:
			// Olivetti M24 / AT&T 6300: CGA modes 0-6 plus native 640x400 mono (mode 0x40)
			if (mode>6 && mode!=0x40) return false;
			if (!SetCurMode(ModeList_OTHER,mode)) {
				LOG(LOG_INT10,LOG_ERROR)("Trying to set illegal mode %X",mode);
				return false;
			}
			break;
		case MCH_3270PC:
			// IBM 3270 PC: CGA modes 0-6 plus APA modes 0x30 (720x350 mono) / 0x31 (360x350 4-color)
			if (mode>6 && mode!=0x30 && mode!=0x31) return false;
			if (!SetCurMode(ModeList_OTHER,mode)) {
				LOG(LOG_INT10,LOG_ERROR)("Trying to set illegal mode %X",mode);
				return false;
			}
			break;
		case MCH_CGA:
		case MCH_AMSTRAD:
			if (mode>6) return false;
		case TANDY_ARCH_CASE:
			if (mode>0xa) return false;
			if (mode==7) mode=0; // PCJR defaults to 0 on illegal mode 7
			if (!SetCurMode(ModeList_OTHER,mode)) {
				LOG(LOG_INT10,LOG_ERROR)("Trying to set illegal mode %X",mode);
				return false;
			}
			break;
		case MCH_MCGA:
			if (!SetCurMode(mcga200?ModeList_MCGA_200:ModeList_MCGA,mode)) {
				LOG(LOG_INT10,LOG_ERROR)("Trying to set illegal mode %X",mode);
				return false;
			}
			break;
		case MCH_MDA:
		case MCH_HERC:
			// Allow standard color modes if equipment word is not set to mono (Victory Road)
			if ((real_readw(BIOSMEM_SEG,BIOSMEM_INITIAL_MODE)&0x30)!=0x30 && mode<7) {
				SetCurMode(ModeList_OTHER,mode);
				FinishSetMode(clearmem);
				return true;
			}
			CurMode=&Hercules_Mode;
			mode=7; // in case the video parameter table is modified
			break;
		default:
			break;
	}
	LOG(LOG_INT10,LOG_NORMAL)("Set Video Mode %X",mode);

	/* Setup the CRTC */
	uint16_t crtc_base=(machine==MCH_HERC || machine==MCH_MDA) ? 0x3b4 : 0x3d4;

	if (machine == MCH_MCGA) {
		// unlock CRTC regs 0-7
		unsigned char x;

		IO_WriteB(crtc_base,0x10);
		x = IO_ReadB(crtc_base+1);
		IO_WriteB(crtc_base+1,x & 0x7F);
	}

	//Horizontal total
	IO_WriteW(crtc_base,(uint16_t)(0x00 | (CurMode->htotal) << 8));
	if (machine == MCH_MCGA) {
		//Horizontal displayed
		IO_WriteW(crtc_base,(uint16_t)(0x01 | (CurMode->hdispend-1) << 8));
		//Horizontal sync position
		IO_WriteW(crtc_base,(uint16_t)(0x02 | (CurMode->hdispend) << 8));
	}
	else {
		//Horizontal displayed
		IO_WriteW(crtc_base,(uint16_t)(0x01 | (CurMode->hdispend) << 8));
		//Horizontal sync position
		IO_WriteW(crtc_base,(uint16_t)(0x02 | (CurMode->hdispend+1) << 8));
	}
	//Horizontal sync width, seems to be fixed to 0xa, for cga at least, hercules has 0xf
	// PCjr doubles sync width in high resolution modes, good for aspect correction
	// newer "compatible" CGA BIOS does the same
	// The IBM CGA card seems to limit retrace pulse widths
	Bitu syncwidth;
	if(machine==MCH_HERC || machine==MCH_MDA) syncwidth = 0xf;
	else if(CurMode->hdispend==80) syncwidth = 0xc;
	else syncwidth = 0x6;

	IO_WriteW(crtc_base,(uint16_t)(0x03 | syncwidth << 8));
	////Vertical total
	IO_WriteW(crtc_base,(uint16_t)(0x04 | (CurMode->vtotal) << 8));
	//Vertical total adjust, 6 for cga,hercules,tandy
	IO_WriteW(crtc_base,(uint16_t)(0x05 | (6) << 8));
	//Vertical displayed
	IO_WriteW(crtc_base,(uint16_t)(0x06 | (CurMode->vdispend) << 8));
	//Vertical sync position
	IO_WriteW(crtc_base,(uint16_t)(0x07 | (CurMode->vdispend + ((CurMode->vtotal - CurMode->vdispend)/2)-1) << 8));
	//Maximum scanline
	uint8_t scanline,crtpage;
	scanline=8;
	switch(CurMode->type) {
		case M_TEXT: // text mode character height
			if (machine==MCH_HERC || machine==MCH_MDA) scanline=14;
			else scanline=8;
			break;
		case M_CGA2: // graphics mode: even/odd banks interleaved
			// This switch is on CurMode->type, and plain CGA mode 6 is M_CGA2 as well (cheight 8).
			// Gate on the mode number, or mode 6 gets max_scanline 7 -> address_line_total 8, and the
			// CGA bank walk (line & line_mask=3) reaches the never-written banks 2/3 -> half the raster black.
			if (machine == MCH_3270PC && CurMode->mode == 0x30) // 3270 APA 720x350 is linear; use the mode's cell height (14) as row height
				scanline = CurMode->cheight;
			else if (machine == MCH_MCGA && CurMode->mode >= 0x11)
				scanline = 1; // as seen on real hardware, modes 0x11 and 0x13 have max scanline register == 0x00
			else
				scanline = 2;
			break;
		case M_VGA: // MCGA
			if (machine == MCH_MCGA)
				scanline = 1; // as seen on real hardware, modes 0x11 and 0x13 have max scanline register == 0x00
			else
				scanline = 2;
			break;
		case M_CGA4:
			// Same as M_CGA2 above: plain CGA modes 4/5 are M_CGA4 too, so gate on the mode number.
			if (machine == MCH_3270PC && CurMode->mode == 0x31) // 3270 APA 360x350 is linear; use the mode's cell height (14)
				scanline = CurMode->cheight;
			else if (CurMode->mode!=0xa) scanline=2;
			else scanline=4;
			break;
		case M_TANDY16:
			if (CurMode->mode!=0x9) scanline=2;
			else scanline=4;
			break;
		case M_DCGA: // Olivetti M24 / AT&T 6300 640x400 mono: 4 scanlines per char row (max_scanline=3)
			scanline=4;
			break;
		default:
			break;
	}

	if (machine == MCH_MCGA) {
		IO_Write(0x3c8,0);
		for (unsigned int i=0;i<248;i++) {
			IO_Write(0x3c9,vga_palette[i][0]);
			IO_Write(0x3c9,vga_palette[i][1]);
			IO_Write(0x3c9,vga_palette[i][2]);
		}
		IO_Write(0x3c6,0xff); //Reset Pelmask
	}

	IO_WriteW(crtc_base,0x09 | (scanline-1u) << 8u);
	//Setup the CGA palette using VGA DAC palette
	for (uint8_t ct=0;ct<16;ct++) VGA_DAC_SetEntry(ct,cga_palette[ct][0],cga_palette[ct][1],cga_palette[ct][2]);
	//Setup the tandy palette
	for (uint8_t ct=0;ct<16;ct++) VGA_DAC_CombineColor(ct,ct);
	//Setup the special registers for each machine type
	uint8_t mode_control_list[0xa+1]={
		0x2c,0x28,0x2d,0x29,	//0-3
		0x2a,0x2e,0x1e,0x29,	//4-7
		0x2a,0x2b,0x3b			//8-a
	};
	uint8_t mode_control_list_pcjr[0xa+1]={
		0x0c,0x08,0x0d,0x09,	//0-3
		0x0a,0x0e,0x0e,0x09,	//4-7		
		0x1a,0x1b,0x0b			//8-a
	};
	uint8_t mode_control,color_select;
	switch (machine) {
		case MCH_MDA:
		case MCH_HERC:
			IO_WriteB(0x3b8,0x28);	// TEXT mode and blinking characters

			if (hercCard >= HERC_InColor) {
				VGA_ATTR_SetEGAMonitorPalette(EGA);
			}
			else {
				Herc_Palette();
				VGA_DAC_CombineColor(0,0);
			}

			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x29); // attribute controls blinking
			break;
		case MCH_AMSTRAD:
			IO_WriteB( 0x3d9, 0x0f );
		case MCH_OLIVETTI:
		case MCH_3270PC:
		case MCH_CGA:
		case MCH_MCGA:
			if (machine == MCH_3270PC && (CurMode->mode == 0x30 || CurMode->mode == 0x31)) {
				// 3270 PC APA graphics: linear framebuffer, set the render mode + 5271 palette directly
				// (these modes are programmed via the SCN2672 ports, not the CGA 0x3D8 register).
				VGA_SetMode(CurMode->mode == 0x30 ? M_CGA2 : M_CGA4);
				for (uint8_t ct=0;ct<8;ct++)
					VGA_DAC_SetEntry(ct,palette_5271[ct][0]>>2,palette_5271[ct][1]>>2,palette_5271[ct][2]>>2);
				for (uint8_t ct=0;ct<16;ct++) VGA_DAC_CombineColor(ct,ct&7);
				if (CurMode->mode == 0x30) VGA_SetCGA2Table(0,7);       // mono: 0=black, 1=white
				else                       VGA_SetCGA4Table(0,1,2,3);   // 4-color subset of the 5271 palette
				break;
			}
			if (machine == MCH_OLIVETTI && CurMode->mode == 0x40) {
				// M24 640x400 mono: enable OGC 640x400 (0x3DE bit0), then CGA graphics+hi-res control
				IO_WriteB(0x3de,vga.olivetti_ctrl | 0x01);
				mode_control=0x1e; // graphics + hi-res + video-enable (as CGA mode 6)
			}
			else if (CurMode->mode == 0x13 && machine == MCH_MCGA)
				mode_control=0x0a;
			else if (CurMode->mode == 0x11 && machine == MCH_MCGA)
				mode_control=0x1e;
			else if (CurMode->mode < sizeof(mode_control_list))
				mode_control=mode_control_list[CurMode->mode];
			else
				mode_control=0x00;

			if (CurMode->mode == 0x6) color_select=0x3f;
			else if (CurMode->mode == 0x11) color_select=0x3f;
			else if (machine == MCH_OLIVETTI && CurMode->mode == 0x40) color_select=0x3f;
			else color_select=0x30;
			IO_WriteB(0x3d8,mode_control);
			IO_WriteB(0x3d9,color_select);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,mode_control);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAL,color_select);
			if (mono_cga) Mono_CGA_Palette();

			if (machine == MCH_MCGA) {
				unsigned char mcga_mode = 0x10;

				if (CurMode->type == M_VGA)
					mcga_mode |= 0x01;//320x200 256-color
				else if (CurMode->type == M_CGA2 && CurMode->sheight > 240)
					mcga_mode |= 0x02;//640x480 2-color

				/* real hardware: BIOS sets the "hardware computes horizontal timings" bits for mode 0-3 */
				if (CurMode->mode <= 0x03)
					mcga_mode |= 0x08;//hardware computes horizontal timing

				/* real hardware: unknown bit 2 is set for all modes except 640x480 2-color */
				if (CurMode->mode != 0x11)
					mcga_mode |= 0x04;//unknown bit?

				/* real hardware: unknown bit 5 if set for all 640-wide modes */
				if (CurMode->swidth >= 500)
					mcga_mode |= 0x20;//unknown bit?

				/* write protect registers 0-7 if INT 10h mode 2 or 3 to mirror real hardware
				 * behavior observed through CRTC register dumps on MCGA hardware */
				if (CurMode->mode == 2 || CurMode->mode == 3)
					mcga_mode |= 0x80;

				IO_WriteW(crtc_base,0x10 | mcga_mode << 8);

				/* text modes: the ROM font into font block 0, then into the character generator (the PS/2 Model 30
				 * BIOS: 8x16, 8x8 with a 200-line monitor) */
				if (CurMode->type == M_TEXT) {
					if (mcga200) INT10_MCGA_FontToRAM(int10_font_08,256,0,0,8);
					else INT10_MCGA_FontToRAM(int10_font_16_mcga,256,0,0,16);
					INT10_MCGA_FontLoad(0,0);
				}
			}
			break;
		case MCH_TANDY:
			/* Init some registers */
			IO_WriteB(0x3da,0x1);IO_WriteB(0x3de,0xf);		//Palette mask always 0xf
			IO_WriteB(0x3da,0x2);IO_WriteB(0x3de,0x0);		//black border
			IO_WriteB(0x3da,0x3);							//Tandy color overrides?
			switch (CurMode->mode) {
				case 0x8:	
					IO_WriteB(0x3de,0x14);break;
				case 0x9:
					IO_WriteB(0x3de,0x14);break;
				case 0xa:
					IO_WriteB(0x3de,0x0c);break;
				default:
					IO_WriteB(0x3de,0x0);break;
			}
			// write palette
			for(uint8_t i = 0; i < 16; i++) {
				IO_WriteB(0x3da,i+0x10);
				IO_WriteB(0x3de,i);
			}
			//Clear extended mapping
			IO_WriteB(0x3da,0x5);
			IO_WriteB(0x3de,0x0);
			//Clear monitor mode
			IO_WriteB(0x3da,0x8);
			IO_WriteB(0x3de,0x0);
			crtpage=TandyGetCRTPage();
			IO_WriteB(0x3df,crtpage);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CRTCPU_PAGE,crtpage);
			mode_control=mode_control_list[CurMode->mode];
			if (CurMode->mode == 0x6 || CurMode->mode==0xa) color_select=0x3f;
			else color_select=0x30;
			IO_WriteB(0x3d8,mode_control);
			IO_WriteB(0x3d9,color_select);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,mode_control);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAL,color_select);
			break;
		case MCH_PCJR:
			/* Init some registers */
			IO_ReadB(0x3da);
			IO_WriteB(0x3da,0x1);IO_WriteB(0x3da,0xf);		//Palette mask always 0xf
			IO_WriteB(0x3da,0x2);IO_WriteB(0x3da,0x0);		//black border
			IO_WriteB(0x3da,0x3);
			if (CurMode->mode<=0x04) IO_WriteB(0x3da,0x02);
			else if (CurMode->mode==0x06) IO_WriteB(0x3da,0x08);
			else IO_WriteB(0x3da,0x00);

			/* set CRT/Processor page register */
			if (CurMode->mode<0x04) crtpage=0x3f;
			else if (CurMode->mode>=0x09) crtpage=0xf6;
			else crtpage=0x7f;
			IO_WriteB(0x3df,crtpage);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CRTCPU_PAGE,crtpage);

			mode_control=mode_control_list_pcjr[CurMode->mode];
			IO_WriteB(0x3da,0x0);IO_WriteB(0x3da,mode_control);
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,mode_control);

			if (CurMode->mode == 0x6 || CurMode->mode==0xa) color_select=0x3f;
			else color_select=0x30;
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAL,color_select);
			INT10_SetColorSelect(1);
			INT10_SetBackgroundBorder(0);
			break;
		default:
			break;
	}

	// Check if the program wants us to use a custom mode table
	RealPt vparams = RealGetVec(0x1d);
	if (vparams != 0 && (vparams != BIOS_VIDEO_TABLE_LOCATION) && (mode < 8)) {
		// load crtc parameters from video params table
		uint16_t crtc_block_index = 0;
		if (mode < 2) crtc_block_index = 0;
		else if (mode < 4) crtc_block_index = 1;
		else if (mode < 7) crtc_block_index = 2;
		else if (mode == 7) crtc_block_index = 3; // MDA mono mode; invalid for others
		else if (mode < 9) crtc_block_index = 2;
		else crtc_block_index = 3; // Tandy/PCjr modes

		// init CRTC registers
		for (uint16_t i = 0; i < 16; i++)
			IO_WriteW(crtc_base, (uint16_t)(i | (real_readb(RealSeg(vparams),
				RealOff(vparams) + i + crtc_block_index*16) << 8)));
	}
	INT10_ToggleBlinkingBit(blinking?1:0);
	FinishSetMode(clearmem);

	if (en_int33) INT10_SetCurMode();

	return true;
}

extern bool int10_vp_use_always;
extern bool int10_vp_use_auto;

static bool ShouldUseVPT(void) {
	if (int10_vp_use_always)
		return true;
	if (!int10_vp_use_auto)
		return false;

	/* If the VPT points into ROM, no.
	 * Otherwise a DOS program wants to override it, yes. */
	RealPt r_vsopt = real_readd(BIOSMEM_SEG,0xA8);
	if (r_vsopt != 0) {
		RealPt r_vpt = real_readd(RealSeg(r_vsopt),RealOff(r_vsopt));
		if (RealSeg(r_vpt) < 0xC000) return true;
	}

	return false;
}

bool unmask_irq0_on_int10_setmode = true;
/* Refresh rate for an S3 SVGA mode set. DOSBox-X has always used 70Hz. On the ViRGE family the
 * S3 BIOS refresh flags select it per resolution, coded as Windows 3.1 S3VIRGE.DRV (SYSTEM.INI
 * [display] REFRESH=) programs them: 640x480 CR52 bits 6-4, 800x600 CR52 bit 7 + CR41 bits 1-0 as
 * the high bits, 1024x768 CR41 bits 4-2, 1280x1024 CR41 bits 7-5, 1600x1200 CR52 bits 2-0.
 * Codes: 0 = lowest (56Hz at 800x600, 43Hz interlaced at 1024x768/1280x1024, which is not emulated,
 * so 60Hz), 1 = 60Hz, 2 = 72Hz (70Hz at 1024x768), 3 = 75Hz, 4 = 85Hz. The default flags (CR41=88h,
 * CR52=80h) give 60Hz at 640x480 and 800x600, 70Hz at 1024x768 and 85Hz at 1280x1024.
 * S3's Windows 3.1 DCI library chooses the video overlay's horizontal decimation by refresh rate. */
static unsigned int S3_ModeRefreshHz(void) {
	if (!(S3_IsViRGE(s3Card))) return 70;

	const uint8_t c41 = vga.s3.reg_41, c52 = vga.s3.reg_52;
	const Bitu w = CurMode->swidth, h = CurMode->sheight;
	unsigned int code;

	if (w == 640 && h == 480) {
		code = (c52 >> 4u) & 7u;
		static const unsigned int hz[8] = { 60, 60, 72, 75, 85, 60, 60, 60 };
		return hz[code];
	}
	else if (w == 800 && h == 600) {
		code = ((c52 >> 7u) & 1u) | ((unsigned int)(c41 & 3u) << 1u);
		static const unsigned int hz[8] = { 56, 60, 72, 75, 85, 60, 60, 60 };
		return hz[code];
	}
	else if (w == 1024 && h == 768) {
		code = (c41 >> 2u) & 7u;
		static const unsigned int hz[8] = { 60, 60, 70, 75, 85, 60, 60, 60 };
		return hz[code];
	}
	else if (w == 1280 && h == 1024) {
		code = (c41 >> 5u) & 7u;
		static const unsigned int hz[8] = { 60, 60, 60, 75, 85, 60, 60, 60 };
		return hz[code];
	}
	else if (w == 1600 && h == 1200) {
		code = c52 & 7u;
		static const unsigned int hz[8] = { 60, 60, 60, 75, 85, 60, 60, 60 };
		return hz[code];
	}

	return 70;
}

void VGA_SetSyncControl(uint8_t val);

bool INT10_SetVideoMode(uint16_t mode) {
	if (IS_VGA_ARCH) VGA_SetSyncControl(0); /* the monitor comes back on */

	if (IS_EGA_ARCH) {
		/* "After The War" forces EGA into 200-line CGA 8x8 text mode by
		 * modifying the 16-bits at 0x487-0x488 to alter the EGA switches
		 * and other info. For this trick to work here, we have to check
		 * those bits every modeset. */
		uint8_t egasw = real_readb(BIOSMEM_SEG,BIOSMEM_SWITCHES)&0xF;
		bool newega200 = (egasw == 0 || egasw == 1 || egasw == 2 || egasw == 6 || egasw == 7 || egasw == 8);

		if (ega200 != newega200) {
			LOG(LOG_MISC,LOG_DEBUG)(
				"EGA: Guest application changed BIOS DATA AREA EGA switches, %s 200-line EGA modes (sw=0x%x)",
				newega200?"enabled":"disabled",egasw);

			ega200 = newega200;
		}
	}

	if (CurMode&&CurMode->mode==7&&!IS_PC98_ARCH) {
		VideoModeBlock *modelist;

		if (svgaCard == SVGA_TsengET4K || svgaCard == SVGA_TsengET3K)
			modelist = Tseng_ModeList();
		else if (svgaCard == SVGA_ParadisePVGA1A)
			modelist = ModeList_VGA_Paradise;
		else if (svgaCard == SVGA_ATI)
			modelist = ModeList_VGA_ATI;
		else if (IS_VGA_ARCH)
			modelist = ModeList_VGA;
		else
			modelist = ega200 ? ModeList_EGA_200 : ModeList_EGA;

		for (Bitu i = 0; modelist[i].mode != 0xffff; i++) {
			if (modelist[i].mode == mode) {
				if (modelist[i].type != M_TEXT) {
					SetCurMode(modelist,3);
					FinishSetMode(true);
				}
				break;
			}
		}
	}
	//LOG_MSG("set mode %x",mode);
	bool clearmem=true;Bitu i;
	bool lfb=false;
	if (mode>=0x100) {
		lfb = !!(mode & 0x4000);
		if (lfb && int10.vesa_nolfb) return false;
		if (mode & 0x8000) clearmem=false;
		mode&=0xfff;
	}
	if ((mode<0x100) && (mode & 0x80)) {
		clearmem=false;
		mode-=0x80;
	}

	if (IS_VGA_ARCH && svgaCard == SVGA_None && mode > 0x13) return false; /* Standard VGA does not have anything above 0x13 */

	if (IS_VGA_ARCH && svgaCard == SVGA_DOSBoxIG) {
		/* switch off Integration Graphics */
		dosbox_int_push_save_state();
		dosbox_integration_trigger_write_direct32(DOSBOX_ID_REG_VGAIG_CTL,0);
		dosbox_int_pop_save_state();
	}

	if (unmask_irq0_on_int10_setmode) {
		/* setting the video mode unmasks certain IRQs as a matter of course */
		PIC_SetIRQMask(0,false); /* Enable system timer */
	}

	int10.vesa_setmode=0xffff;
	LOG(LOG_INT10,LOG_NORMAL)("Set Video Mode %X",mode);
#if C_DEBUG
	if (mode==7 && DISP2_Active()) {
		if ((real_readw(BIOSMEM_SEG,BIOSMEM_INITIAL_MODE)&0x30)!=0x30) return false;
		CurMode=&Hercules_Mode;
		FinishSetMode(clearmem);
		// EGA/VGA inactive
		if (IS_EGAVGA_ARCH) real_writeb(BIOSMEM_SEG,BIOSMEM_VIDEO_CTL,(0x68|(clearmem?0:0x80)));
		INT10_SetCursorShape(0x0b,0x0c);
		return true;
	}
#endif
	if (!IS_EGAVGA_ARCH) return INT10_SetVideoMode_OTHER(mode,clearmem);

	/* Whether to use video parameter table to set the mode */
	bool vptable = false;
	PhysPt vptp = 0;

	if (IS_EGAVGA_ARCH && mode <= 0x13/*standard EGA/VGA modes only*/ && ShouldUseVPT()) {
		RealPt r_vpt = 0;
		RealPt r_vsopt = real_readd(BIOSMEM_SEG,0xA8);
		if (r_vsopt != 0) r_vpt = real_readd(RealSeg(r_vsopt),RealOff(r_vsopt));

		if (r_vpt != 0) {
			PhysPt vptp_base;

			vptp = vptp_base = Real2Phys(r_vpt);
			vptable = true;

			/* map video mode to table */
			switch (mode) {
				case 0: case 1: case 2: case 3: /* text mode */
					if (IS_VGA_ARCH) vptp += ((mode & 2) ? 0x18 : 0x17) * 0x40; /* high res text VGA (0/1 and 2/3 are the same) */
					else if (IS_EGA_ARCH && !ega200) vptp += (mode + 0x13) * 0x40; /* high res text EGA */
					else vptp += mode * 0x40; /* low res text CGA */
					break;
				case 7: /* 80x25 mono text mode */
					if (IS_VGA_ARCH) vptp += 0x19 * 0x40;
					else vptp += 0x07 * 0x40;
					break;
				case 4: case 5: case 6: /* CGA graphics, the unused modes, EGA 320x200 and 640x200 16-color */
				case 8: case 9: case 10:case 11:
				case 12:case 13:case 14:
					vptp += mode * 0x40;
					break;
				case 15:case 16: /* EGA 640x350 mono, 16-color mode */
					if (IS_VGA_ARCH || (IS_EGA_ARCH && vga.mem.memsize >= 0x20000)) vptp += (mode + 2) * 0x40; /* >64KB configuration */
					else vptp += mode * 0x40; /* 64KB configuration */
					break;
				case 17:case 18:case 19: /* MCGA 640x480, VGA 640x480, VGA 320x200x256 */
					vptp += ((mode - 17) + 0x1A) * 0x40;
					break;
				default:
					abort();
					break;
			}

			LOG(LOG_MISC,LOG_DEBUG)("Using VPT table at 0x%x (entry 0x%02x) to set mode %u",
				(unsigned int)vptp,
				(unsigned int)((vptp - vptp_base) / 0x40),
				(unsigned int)mode);
		}
	}

	/* First read mode setup settings from bios area */
	//	uint8_t video_ctl=real_readb(BIOSMEM_SEG,BIOSMEM_VIDEO_CTL);
	//	uint8_t vga_switches=real_readb(BIOSMEM_SEG,BIOSMEM_SWITCHES);
	uint8_t modeset_ctl=real_readb(BIOSMEM_SEG,BIOSMEM_MODESET_CTL);

	if (IS_JEGA_ARCH) {
		IO_WriteB(0x3d4, 0xb9);
		Bitu tmp = IO_ReadB(0x3d5);
		tmp |= 0x40;
		IO_WriteB(0x3d5, tmp);
		real_writeb(BIOSMEM_AX_SEG, BIOSMEM_AX_JEGA_RMOD1, tmp);
	}
	if (INT10_AX_GetCRTBIOSMode() == 0x51) {
		if (mode == 0x02) mode = 0x03;//Video mode 02h redirect to 03h (AX-1)
		if (mode == 0x52) mode = 0x53;//Video mode 52h redirect to 53h (AX-1)
		if (mode == 0x03 || mode == 0x53)
		{
			//Enable JEGA Display Out only in video mode 03h or 53h
			IO_WriteB(0x3d4, 0xb9);
			Bitu tmp = IO_ReadB(0x3d5);
			tmp &= 0xbf;
			IO_WriteB(0x3d5, tmp);
			real_writeb(BIOSMEM_AX_SEG, BIOSMEM_AX_JEGA_RMOD1, tmp);;
		}
		if (!SetCurMode(ModeList_JEGA, mode)) {
			LOG(LOG_INT10, LOG_ERROR)("JEGA:Trying to set illegal mode %X", mode);
			return false;
		}
	}
	else if (IS_VGA_ARCH) {
		if (svga.accepts_mode) {
			if (!svga.accepts_mode(mode)) return false;
		}

		switch(svgaCard) {
			case SVGA_TsengET4K:
			case SVGA_TsengET3K:
				if (!SetCurMode(Tseng_ModeList(),mode)){
					LOG(LOG_INT10,LOG_ERROR)("VGA:Trying to set illegal mode %X",mode);
					return false;
				}
				break;
			case SVGA_ParadisePVGA1A:
				if (!SetCurMode(ModeList_VGA_Paradise,mode)){
					LOG(LOG_INT10,LOG_ERROR)("VGA:Trying to set illegal mode %X",mode);
					return false;
				}
				break;
			case SVGA_ATI:
				if (!SetCurMode(ModeList_VGA_ATI,mode)){
					LOG(LOG_INT10,LOG_ERROR)("VGA:Trying to set illegal mode %X",mode);
					return false;
				}
				break;
			default:
				if (!SetCurMode(ModeList_VGA,mode)){
					LOG(LOG_INT10,LOG_ERROR)("VGA:Trying to set illegal mode %X",mode);
					return false;
				}
		}
		if (CurMode->type==M_TEXT) SetTextLines();

		// if the mode says to require LFB, reject non-LFB modeset
		if (mode >= 0x100 && !lfb && (CurMode->special & _REQUIRE_LFB)) {
			LOG(LOG_INT10,LOG_ERROR)("Attempt to set VESA mode %X as non-LFB, but mode requires LFB",mode);
			return false;
		}

		// INT 10h modeset will always clear 8-bit DAC mode (by VESA BIOS standards)
		vga_8bit_dac = false;
		VGA_DAC_UpdateColorPalette();
	} else {
		if (!SetCurMode(ega200?ModeList_EGA_200:ModeList_EGA,mode)){
			LOG(LOG_INT10,LOG_ERROR)("EGA:Trying to set illegal mode %X",mode);
			return false;
		}
	}

	/* Setup the VGA to the correct mode */
	// turn off video
	IO_Write(0x3c4,0); IO_Write(0x3c5,1); // reset
	IO_Write(0x3c4,1); IO_Write(0x3c5,0x20); // screen off

	uint16_t crtc_base;
	bool mono_mode=INT10_IsMonoMode(mode);
	if (mono_mode) crtc_base=0x3b4;
	else crtc_base=0x3d4;

	/* Setup MISC Output Register */
	uint8_t misc_output=0x2 | (mono_mode ? 0x0 : 0x1);

	if (machine==MCH_EGA) {
		// 16MHz clock for 350-line EGA modes except mode F
		if ((CurMode->vdispend==350) && (mode!=0xf)) misc_output|=0x4;
	} else {
		// 28MHz clock for 9-pixel wide chars
		if ((CurMode->type==M_TEXT) && (CurMode->cwidth==9)) misc_output|=0x4;
	}

	switch (CurMode->vdispend) {
		case 400: 
			misc_output|=0x60;
			break;
		case 480:
			misc_output|=0xe0;
			break;
		case 350:
			misc_output|=0xa0;
			break;
		case 200:
		default:
			misc_output|=0x20;
	}

	if (vptable)
		misc_output = phys_readb(vptp+0x09);

	IO_Write(0x3c2,misc_output);		//Setup for 3b4 or 3d4
	real_writew(BIOSMEM_SEG,BIOSMEM_CRTC_ADDRESS,INT10_IsMonoMode(CurMode->mode) ? 0x3b4 : 0x3d4); // update immediately

	if (IS_VGA_ARCH && (svgaCard == SVGA_S3Trio)) {
		// unlock the S3 registers
		IO_Write(crtc_base,0x38);IO_Write(crtc_base+1u,0x48);	//Register lock 1
		IO_Write(crtc_base,0x39);IO_Write(crtc_base+1u,0xa5);	//Register lock 2
		IO_Write(0x3c4,0x8);IO_Write(0x3c5,0x06);
		// Disable MMIO here so we can read / write memory
		IO_Write(crtc_base,0x53);IO_Write(crtc_base+1u,0x0);
	}

	/* Program Sequencer */
	uint8_t seq_data[SEQ_REGS];
	memset(seq_data,0,SEQ_REGS);

	seq_data[0] = 0x3;	// not reset
	seq_data[1] = 0x21;	// screen still disabled, will be enabled at end of setmode
	seq_data[4] = 0x04;	// odd/even disable

	if (CurMode->special & _EGA_HALF_CLOCK) seq_data[1]|=0x08; //Check for half clock
	if ((machine==MCH_EGA) && (CurMode->special & _EGA_HALF_CLOCK)) seq_data[1]|=0x02;

	if (IS_VGA_ARCH || (IS_EGA_ARCH && vga.mem.memsize >= 0x20000))
		seq_data[4]|=0x02;	//More than 64kb
	else if (IS_EGA_ARCH && CurMode->vdispend==350 && CurMode->type == M_EGA) {
		seq_data[4] &= ~0x04; // turn on odd/even
		seq_data[1] |= 0x04; // half clock
	}

	switch (CurMode->type) {
		case M_TEXT:
			if (CurMode->cwidth==9) seq_data[1] &= ~1;
			seq_data[2]|=0x3;				//Enable plane 0 and 1
			seq_data[4]|=0x01;				//Alphanumeric
			seq_data[4]&=~0x04;				//odd/even enable
			break;
		case M_DCGA:
		case M_CGA2:
			if (IS_EGAVGA_ARCH) {
				seq_data[2]|=0x1;			//Enable plane 0. Most VGA cards treat it as a 640x200 variant of the MCGA 2-color mode, with bit 13 remapped for interlace
			}
			break;
		case M_CGA4:
			if (IS_EGAVGA_ARCH) {
				seq_data[2]|=0x3;			//Enable plane 0 and 1
				seq_data[4]&=~0x04;			//odd/even enable
			}
			break;
		case M_LIN4:
		case M_EGA:
			// All must be enabled even for EGA 640x350 4-color mode in order for bitplanes 2-3 to chain alongside bitplanes 0-1
			seq_data[2]|=0xf;				//Enable all planes for writing
			break;
		case M_LIN8:						//Seems to have the same reg layout from testing
		case M_LIN15:
		case M_LIN16:
		case M_LIN24:
		case M_LIN32:
		case M_PACKED4:
		case M_VGA:
			seq_data[2]|=0xf;				//Enable all planes for writing
			seq_data[4]|=0x8;				//Graphics - Chained
			break;
		default:
			break;
	}

	if (vptable) {
		for (unsigned int i=1;i < 5;i++)
			seq_data[i] = phys_readb(vptp+0x05+(i-1)); /* sequencer registers 1-4 */
	}

	for (uint8_t ct=0;ct<SEQ_REGS;ct++) {
		IO_Write(0x3c4,ct);
		IO_Write(0x3c5,seq_data[ct]);
	}

	/* NTS: S3 INT 10 modesetting code below sets this bit anyway when writing CRTC register 0x31.
	 *      It needs to be done as I/O port write so that Windows 95 can virtualize it properly when
	 *      we're called to set INT10 mode 3 (from within virtual 8086 mode) when opening a DOS box.
	 *
	 *      If we just set it directly, then the generic S3 driver in Windows 95 cannot trap the I/O
	 *      and prevent our own INT 10h handler from setting the VGA memory mapping into "compatible
	 *      chain 4" mode, and then any non accelerated drawing from the Windows driver becomes a
	 *      garbled mess spread out across the screen (due to the weird way that VGA planar memory
	 *      is "chained" on SVGA chipsets).
	 *
	 *      The S3 linear framebuffer isn't affected by VGA chained mode, which is why only the
	 *      generic S3 driver was affected by this bug, since the generic S3 driver is the one that
	 *      uses only VGA access (0xA0000-0xAFFFF) and SVGA bank switching while the more specific
	 *      "S3 Trio32 PCI" driver uses the linear framebuffer.
	 *
	 *      But to avoid breaking other SVGA emulation in DOSBox-X, we still set this manually for
	 *      other VGA/SVGA emulation cases, just not S3 Trio emulation. */
	if (svgaCard != SVGA_S3Trio)
		vga.config.compatible_chain4 = true; // this may be changed by SVGA chipset emulation

	if( machine==MCH_AMSTRAD )
	{
		vga.amstrad.mask_plane = 0x07070707;
		vga.amstrad.write_plane = 0x0F;
		vga.amstrad.read_plane = 0x00;
		vga.amstrad.border_color = 0x00;
	}

	/* Program CRTC */
	/* First disable write protection */
	IO_Write(crtc_base,0x11);
	IO_Write(crtc_base+1u,IO_Read(crtc_base+1u)&0x7f);
	/* Clear all the regs */
	for (uint8_t ct=0x0;ct<=0x18;ct++) {
		IO_Write(crtc_base,ct);IO_Write(crtc_base+1u,0);
	}
	uint8_t overflow=0;uint8_t max_scanline=0;
	uint8_t ver_overflow=0;uint8_t hor_overflow=0;
	/* Horizontal Total */
	IO_Write(crtc_base,0x00);IO_Write(crtc_base+1u,(uint8_t)(CurMode->htotal-5));
	hor_overflow|=((CurMode->htotal-5) & 0x100) >> 8;
	/* Horizontal Display End */
	IO_Write(crtc_base,0x01);IO_Write(crtc_base+1u,(uint8_t)(CurMode->hdispend-1));
	hor_overflow|=((CurMode->hdispend-1) & 0x100) >> 7;
	/* Start horizontal Blanking */
	IO_Write(crtc_base,0x02);IO_Write(crtc_base+1u,(uint8_t)CurMode->hdispend);
	hor_overflow|=((CurMode->hdispend) & 0x100) >> 6;
	/* End horizontal Blanking */
	Bitu blank_end=(CurMode->htotal-2) & 0x7f;
	IO_Write(crtc_base,0x03);IO_Write(crtc_base+1u,0x80|(blank_end & 0x1f));

	/* Start Horizontal Retrace */
	Bitu ret_start;
	if ((CurMode->special & _EGA_HALF_CLOCK) && (CurMode->type!=M_CGA2)) ret_start = (CurMode->hdispend+3);
	else if (CurMode->type==M_TEXT) ret_start = (CurMode->hdispend+5);
	else ret_start = (CurMode->hdispend+4);
	IO_Write(crtc_base,0x04);IO_Write(crtc_base+1u,(uint8_t)ret_start);
	hor_overflow|=(ret_start & 0x100) >> 4;

	/* End Horizontal Retrace */
	Bitu ret_end;
	if (CurMode->special & _EGA_HALF_CLOCK) {
		if (CurMode->type==M_CGA2) ret_end=0;	// mode 6
		else if (CurMode->special & _DOUBLESCAN) ret_end = (CurMode->htotal-18) & 0x1f;
		else ret_end = ((CurMode->htotal-18) & 0x1f) | 0x20; // mode 0&1 have 1 char sync delay
	} else if (CurMode->type==M_TEXT) ret_end = (CurMode->htotal-3) & 0x1f;
	else ret_end = (CurMode->htotal-4) & 0x1f;

	IO_Write(crtc_base,0x05);IO_Write(crtc_base+1u,(uint8_t)(ret_end | (blank_end & 0x20) << 2));

	/* Vertical Total */
	IO_Write(crtc_base,0x06);IO_Write(crtc_base+1u,(uint8_t)(CurMode->vtotal-2));
	overflow|=((CurMode->vtotal-2) & 0x100) >> 8;
	overflow|=((CurMode->vtotal-2) & 0x200) >> 4;
	ver_overflow|=((CurMode->vtotal-2) & 0x400) >> 10;

	Bitu vretrace;
	if (IS_VGA_ARCH) {
		switch (CurMode->vdispend) {
			case 400: vretrace=CurMode->vdispend+12;
				  break;
			case 480: vretrace=CurMode->vdispend+10;
				  break;
			case 350: vretrace=CurMode->vdispend+37;
				  break;
			default: vretrace=CurMode->vdispend+12;
		}
	} else {
		switch (CurMode->vdispend) {
			case 350: vretrace=CurMode->vdispend;
				  break;
			default: vretrace=CurMode->vdispend+24;
		}
	}

	/* Vertical Retrace Start */
	IO_Write(crtc_base,0x10);IO_Write(crtc_base+1u,(uint8_t)vretrace);
	overflow|=(vretrace & 0x100) >> 6;
	overflow|=(vretrace & 0x200) >> 2;
	ver_overflow|=(vretrace & 0x400) >> 6;

	/* Vertical Retrace End */
	IO_Write(crtc_base,0x11);IO_Write(crtc_base+1u,(vretrace+2) & 0xF);

	/* Vertical Display End */
	IO_Write(crtc_base,0x12);IO_Write(crtc_base+1u,(uint8_t)(CurMode->vdispend-1));
	overflow|=((CurMode->vdispend-1) & 0x100) >> 7;
	overflow|=((CurMode->vdispend-1) & 0x200) >> 3;
	ver_overflow|=((CurMode->vdispend-1) & 0x400) >> 9;

	Bitu vblank_trim;
	if (IS_VGA_ARCH) {
		switch (CurMode->vdispend) {
			case 400: vblank_trim=6;
				  break;
			case 480: vblank_trim=7;
				  break;
			case 350: vblank_trim=5;
				  break;
			default: vblank_trim=8;
		}
	} else {
		switch (CurMode->vdispend) {
			case 350: vblank_trim=0;
				  break;
			default: vblank_trim=23;
		}
	}

	/* Vertical Blank Start */
	IO_Write(crtc_base,0x15);IO_Write(crtc_base+1u,(uint8_t)(CurMode->vdispend+vblank_trim));
	overflow|=((CurMode->vdispend+vblank_trim) & 0x100) >> 5;
	max_scanline|=((CurMode->vdispend+vblank_trim) & 0x200) >> 4;
	ver_overflow|=((CurMode->vdispend+vblank_trim) & 0x400) >> 8;

	/* Vertical Blank End */
	IO_Write(crtc_base,0x16);IO_Write(crtc_base+1u,(uint8_t)(CurMode->vtotal-vblank_trim-2));

	/* Line Compare */
	Bitu line_compare=(CurMode->vtotal < 1024) ? 1023 : 2047;
	IO_Write(crtc_base,0x18);IO_Write(crtc_base+1u,line_compare&0xff);
	overflow|=(line_compare & 0x100) >> 4;
	max_scanline|=(line_compare & 0x200) >> 3;
	ver_overflow|=(line_compare & 0x400) >> 4;
	uint8_t underline=0;
	/* Maximum scanline / Underline Location */
	if (CurMode->special & _DOUBLESCAN) max_scanline|=0x80;
	if (CurMode->special & _REPEAT1) max_scanline|=0x01;

	switch (CurMode->type) {
		case M_TEXT:
			if(IS_VGA_ARCH) {
				switch(modeset_ctl & 0x90) {
					case 0x0: // 350-lines mode: 8x14 font
						max_scanline |= (14-1);
						break;
					default: // reserved
					case 0x10: // 400 lines 8x16 font
						max_scanline|=CurMode->cheight-1;
						break;
					case 0x80: // 200 lines: 8x8 font and doublescan
						max_scanline |= (8-1);
						max_scanline |= 0x80;
						break;
				}
			} else max_scanline |= CurMode->cheight-1;
			underline=(uint8_t)(mono_mode ? CurMode->cheight-1 : 0x1f); // mode 7 uses underline position
			break;
		case M_VGA:
			underline=0x40;
			break;
		case M_LIN8:
		case M_LIN15:
		case M_LIN16:
		case M_LIN24:
		case M_LIN32:
			underline=0x60;			//Seems to enable the every 4th clock on my s3
			break;
		case M_DCGA:
			max_scanline&=~0x80;
			max_scanline|=0x03;
			break;
		default:
			/* do NOT apply this to VESA BIOS modes */
			if (CurMode->mode < 0x100 && CurMode->vdispend==350) underline=0x0f;
			break;
	}

	IO_Write(crtc_base,0x09);IO_Write(crtc_base+1u,max_scanline);
	IO_Write(crtc_base,0x14);IO_Write(crtc_base+1u,underline);

	/* OverFlow */
	IO_Write(crtc_base,0x07);IO_Write(crtc_base+1u,overflow);

	if (svgaCard == SVGA_S3Trio) {
		/* Extended Horizontal Overflow */
		IO_Write(crtc_base,0x5d);IO_Write(crtc_base+1u,hor_overflow);
		/* Extended Vertical Overflow */
		IO_Write(crtc_base,0x5e);IO_Write(crtc_base+1u,ver_overflow);
	}

	/* Offset Register */
	Bitu offset,ouwidth = (CurMode->pitch != 0) ? CurMode->pitch : CurMode->swidth;
	switch (CurMode->type) {
		case M_LIN8:
			offset = ouwidth/8;
			break;
		case M_LIN15:
		case M_LIN16:
			offset = 2 * ouwidth/8;
			break;
		case M_LIN24:
			offset = 3 * ouwidth/8;
			break;
		case M_LIN32:
			offset = 4 * ouwidth/8;
			break;
		case M_EGA:
			if (CurMode->pitch != 0)
				offset = ouwidth/(2*8);
			else if (IS_EGA_ARCH && vga.mem.memsize < 0x20000 && CurMode->vdispend==350 && CurMode->type == M_EGA)
				offset = CurMode->hdispend/4; /* = 0x14, See EGA BIOS listing for entry 10h 16K mode [https://ibmmuseum.com/Adapters/Video/EGA/IBM_EGA_Manual.pdf] */
			else
				offset = CurMode->hdispend/2;
			break;
		default:
			if (CurMode->pitch != 0)
				offset = ouwidth/(2*8);
			else
				offset = CurMode->hdispend/2;
			break;
	}

	if (CurMode->special & _S3_POW2_STRIDE) {
		if (!bitop::ispowerof2(offset))
			offset = bitop::bit2mask(bitop::log2(offset) + 1u);
	}

	IO_Write(crtc_base,0x13);
	IO_Write(crtc_base + 1u,offset & 0xff);

	if (svgaCard == SVGA_S3Trio) {
		/* Extended System Control 2 Register  */
		/* This register actually has more bits but only use the extended offset ones */
		IO_Write(crtc_base,0x51);
		IO_Write(crtc_base + 1u,(uint8_t)((offset & 0x300) >> 4));
		/* Clear remaining bits of the display start */
		IO_Write(crtc_base,0x69);
		IO_Write(crtc_base + 1u,0);
		/* Extended Vertical Overflow */
		IO_Write(crtc_base,0x5e);IO_Write(crtc_base+1u,ver_overflow);
	}

	/* Mode Control */
	uint8_t mode_control=0;

	bool dosboxIGsvga = (svgaCard == SVGA_DOSBoxIG) && CurMode->mode >= 0x100;

	switch (CurMode->type) {
		case M_DCGA:
			mode_control=0xc4;
			break;
		case M_CGA2:
			mode_control=0xc2; // 0x06 sets address wrap.
			break;
		case M_CGA4:
			mode_control=0xa2;
			break;
		case M_LIN4:
		case M_EGA:
			if (CurMode->mode==0x11) // 0x11 also sets address wrap.  thought maybe all 2 color modes did but 0x0f doesn't.
				mode_control=0xc3; // so.. 0x11 or 0x0f a one off?
			else
				mode_control=0xe3;

			if (IS_EGA_ARCH && vga.mem.memsize < 0x20000 && CurMode->vdispend==350 && CurMode->type == M_EGA) {
				mode_control &= ~0x40; // word mode
				mode_control |=  0x08; // increment only every other clock
			}
			break;
		case M_TEXT:
		case M_VGA:
		case M_LIN8:
		case M_LIN15:
		case M_LIN16:
		case M_LIN24:
		case M_LIN32:
		case M_PACKED4:
			mode_control=0xa3;
			if (CurMode->special & _VGA_PIXEL_DOUBLE)
				mode_control |= 0x08;
			break;
		default:
			break;
	}

	if (IS_EGA_ARCH && vga.mem.memsize < 0x20000) {
		mode_control &= ~0x20; // address wrap bit 13
	}

	IO_Write(crtc_base, 0x17); IO_Write(crtc_base + 1u, mode_control);

	if (vptable) {
		for (unsigned int i=0;i < 0x19;i++) {
			IO_Write(crtc_base,i);
			IO_Write(crtc_base+1,phys_readb(vptp+0x0A+i)); /* CRTC registers 0-18h */
		}
	}

	/* Renable write protection */
	IO_Write(crtc_base,0x11);
	IO_Write(crtc_base+1u,IO_Read(crtc_base+1u)|0x80);

	if (svgaCard == SVGA_S3Trio) {
		/* Setup the correct clock */
		if (CurMode->mode>=0x100 || CurMode->mode > 0x13) {
			if (CurMode->vdispend>480)
				misc_output|=0xc0;	//480-line sync

			misc_output|=0x0c;		//Select clock 3
			Bitu clock=CurMode->vtotal*8*CurMode->htotal*S3_ModeRefreshHz();
			if(CurMode->type==M_LIN15 || CurMode->type==M_LIN16) clock/=2;
			VGA_SetClock(3,clock/1000);
		}
		uint8_t misc_control_2;
		/* Setup Pixel format */
		switch (CurMode->type) {
			case M_LIN8:
			default:
				misc_control_2=0x00;
				break;
			case M_LIN15:
				misc_control_2=0x30;
				break;
			case M_LIN16:
				misc_control_2=0x50;
				break;
			case M_LIN24:
				/* ViRGE family: 1101b is 24-bit color (ViRGE/VX datasheet) */
				if (S3_IsViRGE(s3Card))
					misc_control_2=0xd0;
				else
					misc_control_2=0x70; /* FIXME: Is this right? I have no other reference than comments in vga_s3.cpp and s3freak's patch */
				break;
			case M_LIN32:
				/* ViRGE family: no 32bpp display mode in hardware, 0111b is a DOSBox-X value (see VGA_DetermineMode_S3) */
				if (S3_IsViRGE(s3Card))
					misc_control_2=0x70;
				else
					misc_control_2=0xd0;
				break;
		case M_PACKED4://HACK
			misc_control_2=0xf0;
			break;
		}
		IO_WriteB(crtc_base,0x67);IO_WriteB(crtc_base+1u,misc_control_2);
	}

	/* Write Misc Output */
	IO_Write(0x3c2,misc_output);
	/* Program Graphics controller */
	uint8_t gfx_data[GFX_REGS];
	memset(gfx_data,0,GFX_REGS);
	gfx_data[0x7]=0xf;				/* Color don't care */
	gfx_data[0x8]=0xff;				/* BitMask */
	switch (CurMode->type) {
		case M_TEXT:
			gfx_data[0x5]|=0x10;		//Odd-Even Mode
			gfx_data[0x6]|=mono_mode ? 0x0a : 0x0e;		//Either b800 or b000, chain odd/even enable
			break;
		case M_LIN8:
		case M_LIN15:
		case M_LIN16:
		case M_LIN24:
		case M_LIN32:
		case M_PACKED4:
			gfx_data[0x5] |= 0x40;		//256 color mode
			if (int10_vesa_map_as_128kb)
				gfx_data[0x6] |= 0x01;	//graphics mode at 0xa000-bffff
			else
				gfx_data[0x6] |= 0x05;	//graphics mode at 0xa000-affff
			break;
		case M_VGA:
			gfx_data[0x5]|=0x40;		//256 color mode
			gfx_data[0x6]|=0x05;		//graphics mode at 0xa000-affff
			break;
		case M_LIN4:
		case M_EGA:
			if (IS_EGA_ARCH && vga.mem.memsize < 0x20000 && CurMode->vdispend==350 && CurMode->type == M_EGA) {
				gfx_data[0x5]|=0x10;		//Odd-Even Mode
				gfx_data[0x6]|=0x02;		//Odd-Even Mode
				gfx_data[0x7]=0xF;			/* Color don't care */
			}
			gfx_data[0x6]|=0x05;		//graphics mode at 0xa000-affff
			break;
		case M_CGA4:
			gfx_data[0x5]|=0x20;		//CGA mode
			gfx_data[0x6]|=0x0f;		//graphics mode at 0xb800=0xbfff
			if (IS_EGAVGA_ARCH) gfx_data[0x5]|=0x10;
			break;
		case M_DCGA:
		case M_CGA2:
			if (dosboxIGsvga)
				gfx_data[0x6]|=0x05;		//graphics mode at 0xa000-affff
			else
				gfx_data[0x6]|=0x0d;		//graphics mode at 0xb800=0xbfff, chain odd/even disabled
			break;
		default:
			break;
	}

	if (vptable) {
		for (unsigned int i=1;i < 9;i++)
			gfx_data[i] = phys_readb(vptp+0x37+i); /* graphics controller regs 0-8 */
	}

	for (uint8_t ct=0;ct<GFX_REGS;ct++) {
		IO_Write(0x3ce,ct);
		IO_Write(0x3cf,gfx_data[ct]);
	}
	uint8_t att_data[ATT_REGS];
	memset(att_data,0,ATT_REGS);
	if (IS_EGA_ARCH && vga.mem.memsize < 0x20000 && CurMode->vdispend==350 && CurMode->type == M_EGA)
		att_data[0x12]=0x5;				//Bitplanes 0 and 2 only
	else
		att_data[0x12]=0xf;				//Always have all color planes enabled
	/* Program Attribute Controller */
	switch (CurMode->type) {
		case M_EGA:
		case M_LIN4:
			att_data[0x10]=0x01;		//Color Graphics
			switch (CurMode->mode) {
				case 0x0f:
					att_data[0x12]=0x05;	// planes 0 and 2 enabled
					att_data[0x10]|=0x0a;	// monochrome and blinking

					att_data[0x01]=0x08; // low-intensity
					att_data[0x04]=0x18; // blink-on case
					att_data[0x05]=0x18; // high-intensity
					att_data[0x09]=0x08; // low-intensity in blink-off case
					att_data[0x0d]=0x18; // high-intensity in blink-off
					break;
				case 0x11:
					for (i=1;i<16;i++) att_data[i]=0x3f;
					break;
				case 0x10:
				case 0x12: 
					goto att_text16;
				case 0x75: 
					if(IS_J3100) goto att_text16;
				default:
					if ( CurMode->type == M_LIN4 )
						goto att_text16;
					for (uint8_t ct=0;ct<8;ct++) {
						att_data[ct]=ct;
						att_data[ct+8]=ct+0x10;
					}
					break;
			}
			break;
		case M_TANDY16:
			att_data[0x10]=0x01;		//Color Graphics
			for (uint8_t ct=0;ct<16;ct++) att_data[ct]=ct;
			break;
		case M_TEXT:
			if (CurMode->cwidth==9) {
				att_data[0x13]=0x08;	//Pel panning on 8, although we don't have 9 dot text mode
				att_data[0x10]=0x0C;	//Color Text with blinking, 9 Bit characters
			} else {
				att_data[0x13]=0x00;
				att_data[0x10]=0x08;	//Color Text with blinking, 8 Bit characters
			}
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAL,0x30);
att_text16:
			if (INT10_IsMonoMode(CurMode->mode) && CurMode->type == M_TEXT) {
				att_data[0]=0x00;
				att_data[8]=0x10;
				for (i=1; i<8; i++) {
					att_data[i]=0x08;
					att_data[i+8]=0x18;
				}
			} else if (IS_EGA_ARCH && vga.mem.memsize < 0x20000 && CurMode->vdispend==350 && CurMode->type == M_EGA) {
				for (i=0;i < 16;i += 8) {
					att_data[i+0]=0x00;
					att_data[i+1]=0x01;
					att_data[i+2]=0x00;
					att_data[i+3]=0x00;
					att_data[i+4]=0x04;
					att_data[i+5]=0x07;
					att_data[i+6]=0x00;
					att_data[i+7]=0x00;
				}
			} else if (IS_EGAVGA_ARCH && CurMode->sheight == 200) {
				for (uint8_t ct=0;ct<8;ct++) {
					att_data[ct]=ct;
					att_data[ct+8]=ct+0x10;
				}
			} else {
				for (uint8_t ct=0;ct<8;ct++) {
					att_data[ct]=ct;
					att_data[ct+8]=ct+0x38;
				}
				att_data[0x06]=0x14;		//Odd Color 6 yellow/brown.
			}
			break;
		case M_DCGA:
		case M_CGA2:
			att_data[0x10]=0x01;		//Color Graphics
			att_data[0]=0x0;
			for (i=1;i<0x10;i++) att_data[i]=0x17;
			att_data[0x12]=0x1;			//Only enable 1 plane
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAL,0x3f);
			break;
		case M_CGA4:
			att_data[0x12]=0x3;			//Only enable 2 planes
			att_data[0x10]=0x01;		//Color Graphics
			att_data[0]=0x0;
			att_data[1]=0x13;
			att_data[2]=0x15;
			att_data[3]=0x17;
			att_data[4]=0x02;
			att_data[5]=0x04;
			att_data[6]=0x06;
			att_data[7]=0x07;
			for (uint8_t ct=0x8;ct<0x10;ct++) 
				att_data[ct] = ct + 0x8;
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAL,0x30);
			break;
		case M_VGA:
		case M_LIN8:
		case M_LIN15:
		case M_LIN16:
		case M_LIN24:
		case M_LIN32:
		case M_PACKED4:
			for (uint8_t ct=0;ct<16;ct++) att_data[ct]=ct;
			att_data[0x10]=0x41;		//Color Graphics 8-bit

			// Tseng ET3000/ET4000 256-color mode sets 256-color mode in the graphics controller
			// but turns off the 8BIT bit in the attribute controller. Furthermore to work with
			// Windows 98 I/O virtualization the setting must be applied through CPU I/O.
			if (CurMode->type == M_LIN8 && (svgaCard == SVGA_TsengET3K || svgaCard == SVGA_TsengET4K))
				att_data[0x10]&=~0x40;	// turn off 8BIT

			break;
		default:
			break;
	}
	IO_Read(mono_mode ? 0x3ba : 0x3da);

	if (vptable) {
		for (unsigned int i=1;i < 0x14;i++)
			att_data[i] = phys_readb(vptp+0x23+i); /* contents of attribute controller regs 0-13h */
	}

	if (dosboxIGsvga && CurMode->type == M_CGA2) {
		for (uint8_t ct=0;ct<10;ct++)
			att_data[ct] = (ct & 1) ? 1 : 0;
	}

	if ((modeset_ctl & 8)==0) {
		for (uint8_t ct=0;ct<ATT_REGS;ct++) {
			IO_Write(0x3c0,ct);
			IO_Write(0x3c0,att_data[ct]);
		}
		vga.config.pel_panning = 0;
		IO_Write(0x3c0,0x20); IO_Write(0x3c0,0x00); //Disable palette access
		IO_Write(0x3c6,0xff); //Reset Pelmask
		/* Setup the DAC */
		IO_Write(0x3c8,0);
		switch (CurMode->type) {
			case M_EGA:
				if (CurMode->mode>0xf) {
					goto dac_text16;
				} else if (CurMode->mode==0xf) {
					for (i=0;i<64;i++) {
						IO_Write(0x3c9,mtext_s3_palette[i][0]);
						IO_Write(0x3c9,mtext_s3_palette[i][1]);
						IO_Write(0x3c9,mtext_s3_palette[i][2]);
					}
				} else {
					for (i=0;i<64;i++) {
						IO_Write(0x3c9,ega_palette[i][0]);
						IO_Write(0x3c9,ega_palette[i][1]);
						IO_Write(0x3c9,ega_palette[i][2]);
					}
				}
				break;
			case M_DCGA:
				if (IS_J3100) {
					uint8_t r, g, b;
					uint8_t vmode = GetTrueVideoMode();
					J3_GetPalette(0, r, g, b);
					IO_Write(0x3c9, r);
					IO_Write(0x3c9, g);
					IO_Write(0x3c9, b);
					J3_GetPalette(1, r, g, b);
					for(i = 1 ; i < 64 ; i++) {
						if(vmode != 0x74 || (vmode == 0x74 && i == 23)) {
							IO_Write(0x3c9, r);
							IO_Write(0x3c9, g);
							IO_Write(0x3c9, b);
						} else {
							IO_Write(0x3c9,cga_palette_2[i][0]);
							IO_Write(0x3c9,cga_palette_2[i][1]);
							IO_Write(0x3c9,cga_palette_2[i][2]);
						}
					}
					break;
				}
			case M_CGA2:
				if (dosboxIGsvga) {
					for (i=0;i<64;i++) {
						IO_Write(0x3c9,i&1?63:0);
						IO_Write(0x3c9,i&1?63:0);
						IO_Write(0x3c9,i&1?63:0);
					}
					break;
				}
				if(IS_J3100) {
					uint8_t r, g, b;
					J3_GetPalette(0, r, g, b);
					IO_Write(0x3c9, r);
					IO_Write(0x3c9, g);
					IO_Write(0x3c9, b);
					J3_GetPalette(1, r, g, b);
					for(i = 1 ; i < 64 ; i++) {
						IO_Write(0x3c9, r);
						IO_Write(0x3c9, g);
						IO_Write(0x3c9, b);
					}
					break;
				}
			case M_CGA4:
			case M_TANDY16:
				for (i=0;i<64;i++) {
					IO_Write(0x3c9,cga_palette_2[i][0]);
					IO_Write(0x3c9,cga_palette_2[i][1]);
					IO_Write(0x3c9,cga_palette_2[i][2]);
				}
				break;
			case M_TEXT:
				if (INT10_IsMonoMode(CurMode->mode)) {
					if ((IS_VGA_ARCH) && (svgaCard == SVGA_S3Trio)) {
						for (i=0;i<64;i++) {
							IO_Write(0x3c9,mtext_s3_palette[i][0]);
							IO_Write(0x3c9,mtext_s3_palette[i][1]);
							IO_Write(0x3c9,mtext_s3_palette[i][2]);
						}
					} else {
						for (i=0;i<64;i++) {
							IO_Write(0x3c9,mtext_palette[i][0]);
							IO_Write(0x3c9,mtext_palette[i][1]);
							IO_Write(0x3c9,mtext_palette[i][2]);
						}
					}
					break;
				}
				else if (CurMode->sheight == 200) {
					/* 200-line text modes need the CGA RGBI type palette, same as 200-line EGA 16-color */
					for (i=0;i<64;i++) {
						IO_Write(0x3c9,ega_palette[i][0]);
						IO_Write(0x3c9,ega_palette[i][1]);
						IO_Write(0x3c9,ega_palette[i][2]);
					}
					break;
				} //FALLTHROUGH!!!!
			case M_LIN4: //Added for CAD Software
dac_text16:
				for (i=0;i<64;i++) {
					IO_Write(0x3c9,text_palette[i][0]);
					IO_Write(0x3c9,text_palette[i][1]);
					IO_Write(0x3c9,text_palette[i][2]);
				}
				break;
			case M_VGA:
			case M_LIN8:
			case M_LIN15:
			case M_LIN16:
			case M_LIN24:
			case M_LIN32:
			case M_PACKED4:
				// IBM and clones use 248 default colors in the palette for 256-color mode.
				// The last 8 colors of the palette are only initialized to 0 at BIOS init.
				// Palette index is left at 0xf8 as on most clones, IBM leaves it at 0x10.
				for (i=0;i<248;i++) {
					IO_Write(0x3c9,vga_palette[i][0]);
					IO_Write(0x3c9,vga_palette[i][1]);
					IO_Write(0x3c9,vga_palette[i][2]);
				}
				break;
			default:
				break;
		}
		if (IS_VGA_ARCH) {
			/* check if gray scale summing is enabled */
			if (modeset_ctl & 2) INT10_PerformGrayScaleSumming(0,256);
		}
		/* make sure the DAC index is reset on modeset */
		IO_Write(0x3c7,0); /* according to src/hardware/vga_dac.cpp this sets read_index=0 and write_index=1 */
		IO_Write(0x3c8,0); /* so set write_index=0 */
	} else {
		for (uint8_t ct=0x10;ct<ATT_REGS;ct++) {
			if (ct==0x11) continue;	// skip overscan register
			IO_Write(0x3c0,ct);
			IO_Write(0x3c0,att_data[ct]);
		}
		vga.config.pel_panning = 0;
	}
	/* Write palette register data to dynamic save area if pointer is non-zero */
	RealPt vsavept=real_readd(BIOSMEM_SEG,BIOSMEM_VS_POINTER);
	if (vsavept)
	{
		RealPt dsapt=real_readd(RealSeg(vsavept),RealOff(vsavept)+4);
		if (dsapt) {
			for (uint8_t ct=0;ct<0x10;ct++) {
				real_writeb(RealSeg(dsapt),RealOff(dsapt)+ct,att_data[ct]);
			}
			real_writeb(RealSeg(dsapt),RealOff(dsapt)+0x10,0); // overscan
		}
	}
	/* Setup some special stuff for different modes */
	switch (CurMode->type) {
		case M_DCGA:
		case M_CGA2:
			real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x1e);
			break;
		case M_CGA4:
			if (CurMode->mode==4) real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x2a);
			else if (CurMode->mode==5) real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x2e);
			else real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x2);
			break;
		case M_TEXT:
			switch (CurMode->mode) {
				case 0:real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x2c);break;
				case 1:real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x28);break;
				case 2:real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x2d);break;
				case 3:
				case 7:real_writeb(BIOSMEM_SEG,BIOSMEM_CURRENT_MSR,0x29);break;
			}
			break;
		default:
			break;
	}

	if (svgaCard == SVGA_S3Trio) {
		/* Setup the CPU Window */
		IO_Write(crtc_base,0x6a);
		IO_Write(crtc_base+1u,0);
		/* Setup the linear frame buffer */
		IO_Write(crtc_base,0x59);
		IO_Write(crtc_base+1u,(uint8_t)((S3_LFB_BASE >> 24)&0xff));
		IO_Write(crtc_base,0x5a);
		IO_Write(crtc_base+1u,(uint8_t)((S3_LFB_BASE >> 16)&0xff));
		/* BIOS scratchpad (Extended BIOS Flag 3). ViRGE: 0, the Windows XP driver (s3mvirge.dll) takes bit 7 as the flat
		 * panel of a laptop chip and waits for its second display, long enough to be stopped (bug check EAh) */
		IO_Write(crtc_base,0x6b);
		IO_Write(crtc_base+1u,S3_IsViRGE(s3Card) ? 0x00u : (uint8_t)((S3_LFB_BASE >> 24)&0xff));

		/* Setup some remaining S3 registers */
		if (!(S3_IsViRGE(s3Card))) { /* ViRGE: refresh flags, kept (see S3_ModeRefreshHz) */
			IO_Write(crtc_base,0x41); // BIOS scratchpad
			IO_Write(crtc_base+1u,0x88);
			IO_Write(crtc_base,0x52); // extended BIOS scratchpad
			IO_Write(crtc_base+1u,0x80);
		}

		IO_Write(0x3c4,0x15);
		IO_Write(0x3c5,0x03);

		IO_Write(crtc_base,0x45);
		IO_Write(crtc_base+1u,0x00);

		// Accelerator setup 
		Bitu reg_50=S3_XGA_8BPP;
		switch (CurMode->type) {
			case M_LIN15:
			case M_LIN16: reg_50|=S3_XGA_16BPP; break;
			case M_LIN32: reg_50|=S3_XGA_32BPP; break;
			default: break;
		}
		unsigned int xgawidth = (CurMode->pitch != 0) ? CurMode->pitch : CurMode->swidth;
		switch(xgawidth) {
			case 640:  reg_50|=S3_XGA_640; break;
			case 800:  reg_50|=S3_XGA_800; break;
			case 1024: reg_50|=S3_XGA_1024; break;
			case 1152: reg_50|=S3_XGA_1152; break;
			case 1280: reg_50|=S3_XGA_1280; break;
			case 1600: reg_50|=S3_XGA_1600; break;
			default: break;
		}
		IO_WriteB(crtc_base,0x50); IO_WriteB(crtc_base+1u,(uint8_t)reg_50);

		uint8_t reg_31, reg_3a;
		switch (CurMode->type) {
			case M_LIN15:
			case M_LIN16:
			case M_LIN24:
			case M_LIN32:
			case M_PACKED4:
				reg_3a=0x15;
				break;
			case M_LIN8:
				// S3VBE20 does it this way. The other double pixel bit does not
				// seem to have an effect on the Trio64.
				if(CurMode->special&_S3_PIXEL_DOUBLE) reg_3a=0x5;
				else reg_3a=0x15;
				break;
			default:
				reg_3a=5;
				break;
		}

		unsigned char s3_mode = 0x00;

		switch (CurMode->type) {
			case M_LIN4: // <- There's a discrepancy with real hardware on this
			case M_LIN8:
			case M_LIN15:
			case M_LIN16:
			case M_LIN24:
			case M_LIN32:
			case M_PACKED4:
				reg_31 = 9;
				break;
			default:
				reg_31 = 5;
				break;
		}

		/* SVGA text modes need the 256k+ access bit */
		if (CurMode->mode >= 0x100 && !int10.vesa_nolfb) {
			reg_31 |= 8; /* enable 256k+ access */
			s3_mode |= 0x10; /* enable LFB */
		}

		IO_Write(crtc_base,0x3a);IO_Write(crtc_base+1u,reg_3a);
		IO_Write(crtc_base,0x31);IO_Write(crtc_base+1u,reg_31);	//Enable banked memory and 256k+ access

		IO_Write(crtc_base,0x58);
		if (vga.mem.memsize >= (4*1024*1024))
			IO_Write(crtc_base+1u,0x3 | s3_mode);		// 4+ MB window
		else if (vga.mem.memsize >= (2*1024*1024))
			IO_Write(crtc_base+1u,0x2 | s3_mode);		// 2 MB window
		else
			IO_Write(crtc_base+1u,0x1 | s3_mode);		// 1 MB window

		IO_Write(crtc_base,0x38);IO_Write(crtc_base+1u,0x48);	//Register lock 1
		IO_Write(crtc_base,0x39);IO_Write(crtc_base+1u,0xa5);	//Register lock 2
	} else if (svga.set_video_mode) {
		VGA_ModeExtraData modeData;
		modeData.ver_overflow = ver_overflow;
		modeData.hor_overflow = hor_overflow;
		modeData.offset = offset;
		modeData.modeNo = CurMode->mode;
		modeData.htotal = CurMode->htotal;
		modeData.vtotal = CurMode->vtotal;
		modeData.seq1 = -1;
		svga.set_video_mode(crtc_base, &modeData);
		if (modeData.seq1 >= 0) seq_data[1] = (uint8_t)modeData.seq1;
	}

	if(IS_J3100) {
		J3_SetBiosArea(mode);
	}

	INT10_ToggleBlinkingBit(blinking?1:0); // WARNING: The CRTC I/O port in the BDA must have been written by this point or the Attribute Controller will be mis-programmed
	FinishSetMode(clearmem);

	/* Set vga attrib register into defined state */
	IO_Read(mono_mode ? 0x3ba : 0x3da);
	IO_Write(0x3c0,0x20);
	IO_Read(mono_mode ? 0x3ba : 0x3da);

	/* Load text mode font */
    if(CurMode->type == M_TEXT) {
        INT10_ReloadFont();

#if defined(USE_TTF)
        if(ttf.inUse)
            ttf_reset();
        else {
            if(!finish_prepare && conf_output == "ttf") { // Workaround for blank BIOS screen in TTF mode
                toOutput("surface");
                toOutput("ttf");
            }
            if(finish_prepare) ttf_switch_on(true); // M_TEXT modes can switch to TTF mode is initialization is completed
            else ttf_switch_off(true); // Workaround for blank BIOS screen in TTF mode
        }
#endif
    }
#if defined(USE_TTF)
    else ttf_switch_off(true);
#endif
	// Enable screen memory access
	IO_Write(0x3c4,1); IO_Write(0x3c5,seq_data[1] & ~0x20);
	//LOG_MSG("setmode end");

	if (en_int33) INT10_SetCurMode();

	return true;
}

Bitu VideoModeMemSize(VideoModeBlock* vmodeBlock,Bitu mode) {
	switch(vmodeBlock->type) {
		case M_PACKED4:
			if (mode >= 0x100 && !(mode >= 0x202 && mode <= 0x208)/*S3 Windows 95 driver needs these*/ && !allow_vesa_4bpp_packed) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight/2;
		case M_LIN4:
			if (mode >= 0x100 && !allow_vesa_4bpp) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight/2;
		case M_LIN8:
			if (mode >= 0x100 && !allow_vesa_8bpp) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight;
		case M_LIN15:
			if (mode >= 0x100 && !allow_vesa_15bpp) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight*2;
		case M_LIN16:
			if (mode >= 0x100 && !allow_vesa_16bpp) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight*2;
		case M_LIN24:
			if (mode >= 0x100 && !allow_vesa_24bpp) return ~0ul;
			if (mode >= 0x120 && !allow_explicit_vesa_24bpp) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight*3;
		case M_LIN32:
			if (mode >= 0x100 && !allow_vesa_32bpp) return ~0ul;
			return vmodeBlock->swidth*vmodeBlock->sheight*4;
		case M_TEXT:
			if (mode >= 0x100 && !allow_vesa_tty) return ~0ul;
			return vmodeBlock->twidth*vmodeBlock->theight*2;
		default:
			break;
	}

	// Return 0 for all other types, those always fit in memory
	return 0;
}

/* true if INT 10h can set this mode on the emulated card (mode list and video memory) */
bool INT10_ModeExists(Bitu mode) {
	const Bitu sz = VideoModeMemSize(mode);
	if (sz == ~((Bitu)0)) return false;
	if (svga.accepts_mode && !svga.accepts_mode(mode)) return false;
	return true;
}

/* Entry of the video parameter table (40:A8h save pointer table) for standard VGA modes 0-13h, or 0 */
RealPt INT10_GetVideoParameterTableEntry(Bitu mode) {
	if (!IS_VGA_ARCH || mode > 0x13) return 0;

	RealPt r_vsopt = real_readd(BIOSMEM_SEG,0xA8);
	if (r_vsopt == 0) return 0;
	RealPt r_vpt = real_readd(RealSeg(r_vsopt),RealOff(r_vsopt));
	if (r_vpt == 0) return 0;

	Bitu entry;
	switch (mode) {
		case 0: case 1: case 2: case 3: entry = (mode & 2) ? 0x18 : 0x17; break; /* 400-line text */
		case 7: entry = 0x19; break;
		case 15: case 16: entry = mode + 2; break; /* >64KB configuration */
		case 17: case 18: case 19: entry = (mode - 17) + 0x1A; break;
		default: entry = mode; break;
	}

	return RealMake(RealSeg(r_vpt),(uint16_t)(RealOff(r_vpt) + entry * 0x40u));
}

Bitu VideoModeMemSize(Bitu mode) {
	if (!IS_VGA_ARCH)
		return 0;

	VideoModeBlock* modelist = NULL;

	switch (svgaCard) {
	case SVGA_TsengET4K:
	case SVGA_TsengET3K:
		modelist = Tseng_ModeList();
		break;
	case SVGA_ParadisePVGA1A:
		modelist = ModeList_VGA_Paradise;
		break;
	case SVGA_ATI:
		modelist = ModeList_VGA_ATI;
		break;
	default:
		modelist = ModeList_VGA;
		break;
	}

	VideoModeBlock* vmodeBlock = NULL;
	Bitu i=0;

	while (modelist[i].mode!=0xffff) {
		if (modelist[i].mode==mode) {
			/* Hack for VBE 1.2 modes and 24/32bpp ambiguity */
			if (modelist[i].mode >= 0x100 && modelist[i].mode <= 0x11F &&
				!(modelist[i].special & _USER_MODIFIED) &&
				((modelist[i].type == M_LIN32 && !vesa12_modes_32bpp) ||
				 (modelist[i].type == M_LIN24 && vesa12_modes_32bpp))) {
				/* ignore */
			}
			else {
				vmodeBlock = &modelist[i];
				break;
			}
		}
		i++;
	}

	if (!vmodeBlock)
	        return ~0ul;

	return VideoModeMemSize(vmodeBlock,mode);
}

VideoModeBlock ModeList_DOSV[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x003  ,M_EGA    ,640 ,480 ,80 ,25 ,8 ,19 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
{ 0x070  ,M_EGA    ,640 ,480 ,80 ,30 ,8 ,16 ,1 ,0xA0000 ,0xA000 ,100 ,525 ,80 ,480 ,0, 0},
};

VideoModeBlock ModeList_DOSV_SVGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4   ,800 ,600 ,100 ,37 ,8 ,16 ,1 ,0xA0000 ,0x10000 ,128 ,663 ,100 ,600 ,0, 0},
};

VideoModeBlock ModeList_DOSV_XGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4   ,1024,768 ,128 ,48 ,8 ,16 ,1 ,0xA0000 ,0xA000  ,128 ,800 ,128 ,768 ,0, 0},
};

VideoModeBlock ModeList_DOSV_XGA_24[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4   ,1024,768 ,85  ,32 ,12,24 ,1 ,0xA0000 ,0xA000  ,128 ,800 ,128 ,768 ,0, 0},
};

VideoModeBlock ModeList_DOSV_SXGA[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4  ,1280,1024,160  ,64 ,8 ,16 ,1 ,0xA0000 ,0xA000, 160 ,1152,160  ,1024,0, 0},
};

VideoModeBlock ModeList_DOSV_SXGA_24[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4  ,1280,1024,106  ,42 ,12,24 ,1 ,0xA0000 ,0xA000, 160 ,1152,160  ,1024,0, 0},
};

VideoModeBlock ModeList_DOSV_XGA_S3[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4   ,1024,768 ,128,48 ,8 ,16 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
};

VideoModeBlock ModeList_DOSV_XGA_24_S3[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x070  ,M_LIN4   ,1024,768 ,85 ,32 ,12,24 ,1 ,0xA0000 ,0x10000,168 ,806 ,128,768 ,0, 0},
};

VideoModeBlock ModeList_DOSV_SXGA_S3[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x70  ,M_LIN4   ,1280,1024,160,64 ,8 ,16 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},
};

VideoModeBlock ModeList_DOSV_SXGA_24_S3[]={
/* mode  ,type     ,sw  ,sh  ,tw ,th ,cw,ch ,pt,pstart  ,plength,htot,vtot,hde,vde special flags */
{ 0x70  ,M_LIN4   ,1280,1024,106 ,42 ,12,24 ,1 ,0xA0000 ,0x10000,212 ,1066,160,1024,0, 0},
};

static VideoModeBlock *ModeListVtext[] = {
	ModeList_DOSV,
	ModeList_DOSV,
	ModeList_DOSV_SVGA,
	ModeList_DOSV_XGA,
	ModeList_DOSV_XGA_24,
	ModeList_DOSV_SXGA,
	ModeList_DOSV_SXGA_24,
};

static VideoModeBlock *ModeListVtextS3[] = {
	ModeList_DOSV,
	ModeList_DOSV,
	ModeList_DOSV_SVGA,
	ModeList_DOSV_XGA_S3,
	ModeList_DOSV_XGA_24_S3,
	ModeList_DOSV_SXGA_S3,
	ModeList_DOSV_SXGA_24_S3,
};

#if defined(WIN32) && !defined(HX_DOS) && defined(C_SDL2)
extern void IME_SetFontSize(int size);
#endif

void AdjustIMEFontSize()
{
	int cheight = CurMode->cheight;
#if !defined(MACOSX)
	if(IS_DOSV && cheight == 19) {
		cheight = 16;
	}
#endif
#if defined(USE_TTF)
	if(dos.im_enable_flag && ttf.inUse) {
		cheight = TTF_FontAscent(ttf.SDL_font);
	}
#endif
#if (defined(WIN32) && !defined(HX_DOS) || defined(MACOSX)) && !defined(C_SDL2) && defined(SDL_DOSBOX_X_SPECIAL)
	SDL_SetIMValues(SDL_IM_FONT_SIZE, cheight, NULL);
#elif defined(WIN32) && !defined(HX_DOS) && defined(C_SDL2)
	IME_SetFontSize(cheight);
#endif
	(void)cheight;
}

bool INT10_SetDOSVModeVtext(uint16_t mode, enum DOSV_VTEXT_MODE vtext_mode)
{
	if(SetCurMode((svgaCard == SVGA_TsengET4K) ? ModeListVtext[vtext_mode] : ModeListVtextS3[vtext_mode], mode)) {
		FinishSetMode(true);
		INT10_SetCursorShape(6, 7);
		AdjustIMEFontSize();
	} else {
		LOG(LOG_INT10, LOG_ERROR)("DOS/V:Trying to set illegal mode %X", mode);
		return false;
	}
	return true;
}

void INT10_SetJ3ModeCGA4(uint16_t mode)
{
	if(SetCurMode(ModeList_VGA, mode)) {
		FinishSetMode(true);
	}
}

Bitu INT10_WriteVESAModeList(Bitu max_modes);

/* ====================== VESAMOED.COM ====================== */
/* NOTES:
 *
 * - Line Wars II: If you use the S3 acceleration mode (800x600)
 *   use "VESAMOED -mode 0x203 -pitch 1024" to make 800x600 behave
 *   as the game expects, or else you will get garbled graphics.
 */
class VESAMOED : public Program {
public:
	void Run(void) override {
        size_t array_i = 0;
        std::string arg,tmp;
		bool got_opt=false;
        int pitch = -1;
        int mode = -1;
        int fmt = -1;
        int w = -1,h = -1;
        int ch = -1;
        int newmode = -1;
        signed char enable = -1;
        signed char lfbreq = -1;
        bool doDelete = false;
        bool modefind = false;
		
        cmd->BeginOpt();
        while (cmd->GetOpt(/*&*/arg)) {
            got_opt=true;
            if (arg == "?" || arg == "help") {
                doHelp();
                return;
            }
            else if (arg == "mode") {
                cmd->NextOptArgv(/*&*/tmp);

                if (tmp == "find") {
                    modefind = true;
                }
                else if (isdigit(tmp[0])) {
                    mode = (int)strtoul(tmp.c_str(),NULL,0);
                }
                else {
                    WriteOut("Unknown mode '%s'\n",tmp.c_str());
                    return;
                }
            }
            else if (arg == "require-lfb") {
                cmd->NextOptArgv(/*&*/tmp);
                lfbreq = (int)strtoul(tmp.c_str(),NULL,0);
            }
            else if (arg == "fmt") {
                cmd->NextOptArgv(/*&*/tmp);

                if (tmp == "LIN4")
                    fmt = M_LIN4;
                else if (tmp == "LIN8")
                    fmt = M_LIN8;
                else if (tmp == "LIN15")
                    fmt = M_LIN15;
                else if (tmp == "LIN16")
                    fmt = M_LIN16;
                else if (tmp == "LIN24")
                    fmt = M_LIN24;
                else if (tmp == "LIN32")
                    fmt = M_LIN32;
                else if (tmp == "TEXT")
                    fmt = M_TEXT;
                else {
                    WriteOut("Unknown format '%s'\n",tmp.c_str());
                    return;
                }
            }
            else if (arg == "pitch") {
                cmd->NextOptArgv(/*&*/tmp);
                pitch = (int)strtoul(tmp.c_str(),NULL,0);
            }
            else if (arg == "w") {
                cmd->NextOptArgv(/*&*/tmp);
                w = (int)strtoul(tmp.c_str(),NULL,0);
            }
            else if (arg == "h") {
                cmd->NextOptArgv(/*&*/tmp);
                h = (int)strtoul(tmp.c_str(),NULL,0);
            }
            else if (arg == "ch") {
                cmd->NextOptArgv(/*&*/tmp);
                ch = (int)strtoul(tmp.c_str(),NULL,0);
            }
            else if (arg == "newmode") {
                cmd->NextOptArgv(/*&*/tmp);

                if (isdigit(tmp[0])) {
                    newmode = (int)strtoul(tmp.c_str(),NULL,0);
                }
                else {
                    WriteOut("Unknown newmode '%s'\n",tmp.c_str());
                    return;
                }
            }
            else if (arg == "delete") {
                doDelete = true;
            }
            // NTS: If you're wondering why we support disabled modes (modes listed but cannot be set),
            //      there are plenty of scenarios on actual hardware where this occurs. Laptops, for
            //      example, have SVGA chipsets that can go up to 1600x1200, but the BIOS will disable
            //      anything above the native resolution of the laptop's LCD display unless an
            //      external monitor is attached at boot-up.
            else if (arg == "disable") {
                enable = 0;
            }
            else if (arg == "enable") {
                enable = 1;
            }
            else {
                WriteOut("Unknown switch %s",arg.c_str());
                return;
            }
        }
        cmd->EndOpt();
        if(!got_opt) {
            doHelp();
            return;
        }

        if (modefind) {
            if (w < 0 && h < 0 && fmt < 0)
                return;

            while (ModeList_VGA[array_i].mode != 0xFFFF) {
                bool match = true;

                if (w > 0 && (Bitu)w != ModeList_VGA[array_i].swidth)
                    match = false;
                else if (h > 0 && (Bitu)h != ModeList_VGA[array_i].sheight)
                    match = false;
                else if (fmt >= 0 && (Bitu)fmt != ModeList_VGA[array_i].type)
                    match = false;
                else if (ModeList_VGA[array_i].type == M_ERROR)
                    match = false;
                else if (ModeList_VGA[array_i].mode <= 0x13)
                    match = false;

                if (!match)
                    array_i++;
                else
                    break;
            }
        }
        else {
            while (ModeList_VGA[array_i].mode != 0xFFFF) {
                if (ModeList_VGA[array_i].mode == (Bitu)mode)
                    break;

                array_i++;
            }
        }

        if (ModeList_VGA[array_i].mode == 0xFFFF) {
            WriteOut("Mode not found\n");
            return;
        }
        else if (ModeList_VGA[array_i].mode <= 0x13) {
            WriteOut("Editing base VGA modes is not allowed\n");
            return;
        }
        else if (modefind) {
            WriteOut("Found mode 0x%x\n",(unsigned int)ModeList_VGA[array_i].mode);
        }

        if (enable == 0)
            ModeList_VGA[array_i].special |= (Bitu)  _USER_DISABLED;
        else if (enable == 1)
            ModeList_VGA[array_i].special &= (Bitu)(~_USER_DISABLED);

        if (lfbreq == 0)
            ModeList_VGA[array_i].special &= (Bitu)(~_REQUIRE_LFB);
        else if (lfbreq == 1)
            ModeList_VGA[array_i].special |= (Bitu)  _REQUIRE_LFB;

	LOG_MSG("%x %x",(unsigned int)ModeList_VGA[array_i].mode,(unsigned int)ModeList_VGA[array_i].special);

        if (doDelete) {
            if (ModeList_VGA[array_i].type != M_ERROR)
                WriteOut("Mode 0x%x deleted\n",ModeList_VGA[array_i].mode);
            else
                WriteOut("Mode 0x%x already deleted\n",ModeList_VGA[array_i].mode);

            ModeList_VGA[array_i].type = M_ERROR;
            INT10_WriteVESAModeList(int10.rom.vesa_alloc_modes);
            return;
        }

        if (fmt < 0 && ModeList_VGA[array_i].type == M_ERROR) {
            WriteOut("Mode 0x%x is still deleted. Set a format with -fmt to un-delete\n",ModeList_VGA[array_i].mode);
            return;
        }

        if (!modefind && (w > 0 || h > 0 || fmt >= 0 || ch > 0 || pitch >= 0)) {
            WriteOut("Changing mode 0x%x parameters\n",(unsigned int)ModeList_VGA[array_i].mode);

            ModeList_VGA[array_i].special |= (Bitu)_USER_MODIFIED;

	    LOG_MSG("pitch %d",pitch);
            if (pitch >= 0) {
                ModeList_VGA[array_i].pitch = (unsigned int)pitch;
            }
            if (fmt >= 0) {
                ModeList_VGA[array_i].type = (VGAModes)fmt;
                /* will require reprogramming width in some cases! */
                if (w < 0) w = (int)ModeList_VGA[array_i].swidth;
            }
            if (w > 0) {
                /* enforce alignment to avoid problems with modesetting code */
                {
                    unsigned int aln = 8;

                    if (ModeList_VGA[array_i].type == M_LIN4)
                        aln = 16u;

                    w += (int)(aln / 2u);
                    w -= (int)((unsigned int)w % aln);
                    if (w == 0u) w = (int)aln;
                }

                ModeList_VGA[array_i].swidth = (Bitu)w;
                if (ModeList_VGA[array_i].type == M_LIN15 || ModeList_VGA[array_i].type == M_LIN16) {
                    ModeList_VGA[array_i].hdispend = (Bitu)w / 4;
                    ModeList_VGA[array_i].htotal = ModeList_VGA[array_i].hdispend + 40;
                }
                else {
                    ModeList_VGA[array_i].hdispend = (Bitu)w / 8;
                    ModeList_VGA[array_i].htotal = ModeList_VGA[array_i].hdispend + 20;
                }
            }
            if (h > 0) {
                ModeList_VGA[array_i].sheight = (Bitu)h;

                if (h >= 340)
                    ModeList_VGA[array_i].special &= (uint16_t)(~_REPEAT1);
                else
                    ModeList_VGA[array_i].special |= (uint16_t)  _REPEAT1;

                if (ModeList_VGA[array_i].special & _REPEAT1)
                    ModeList_VGA[array_i].vdispend = (Bitu)h * 2u;
                else
                    ModeList_VGA[array_i].vdispend = (Bitu)h;

                ModeList_VGA[array_i].vtotal = ModeList_VGA[array_i].vdispend + 49;
            }
            if (ch == 8 || ch == 14 || ch == 16)
                ModeList_VGA[array_i].cheight = (Bitu)ch;

            ModeList_VGA[array_i].twidth = ModeList_VGA[array_i].swidth / ModeList_VGA[array_i].cwidth;
            ModeList_VGA[array_i].theight = ModeList_VGA[array_i].sheight / ModeList_VGA[array_i].cheight;
            INT10_WriteVESAModeList(int10.rom.vesa_alloc_modes);
        }

        if (newmode >= 0x40) {
            WriteOut("Mode 0x%x moved to mode 0x%x\n",(unsigned int)ModeList_VGA[array_i].mode,(unsigned int)newmode);
            ModeList_VGA[array_i].mode = (uint16_t)newmode;
            INT10_WriteVESAModeList(int10.rom.vesa_alloc_modes);
        }

        /* if the new mode cannot fit in available memory, then mark as disabled */
        {
            unsigned int pitch = 0;
	    unsigned int cwidth = (ModeList_VGA[array_i].pitch != 0) ? ModeList_VGA[array_i].pitch : ModeList_VGA[array_i].swidth;

            switch (ModeList_VGA[array_i].type) {
                case M_LIN4:
                case M_PACKED4:
                    pitch = (unsigned int)(cwidth / 8) * 4u; /* not totally accurate but close enough */
                    break;
                case M_LIN8:
                    pitch = (unsigned int)cwidth;
                    break;
                case M_LIN15:
                case M_LIN16:
                    pitch = (unsigned int)cwidth * 2u;
                    break;
                case M_LIN24:
                    pitch = (unsigned int)cwidth * 3u;
                    break;
                case M_LIN32:
                    pitch = (unsigned int)cwidth * 4u;
                    break;
                default:
                    break;
            }

            if ((pitch * ModeList_VGA[array_i].sheight) > vga.mem.memsize) {
                /* NTS: Actually we don't mark as disabled, the VESA mode query function will
                 *      report as disabled automatically for the same check we do. This just
                 *      lets the user know. */
                WriteOut("WARNING: Mode %u x %u as specified exceeds video memory, will be disabled\n",
                        ModeList_VGA[array_i].swidth,
                        ModeList_VGA[array_i].sheight);
            }
        }
    }
    void doHelp(void) {
        WriteOut("VESAMOED VESA BIOS mode editor utility\n");
        WriteOut("\n");
        WriteOut("NOTE: Due to architectural limitations of VBE emulation,\n");
        WriteOut("      Adding new modes is not allowed.\n");
        WriteOut("\n");
        WriteOut("  -mode <x>               VBE video mode to edit.\n");
        WriteOut("                            Specify video mode in decimal or hexadecimal,\n");
        WriteOut("                            or specify 'find' to match by fmt, width, height.\n");
        WriteOut("  -fmt <x>                Change pixel format, or mode to find.\n");
        WriteOut("                            LIN4, LIN8, LIN15, LIN16,\n");
        WriteOut("                            LIN24, LIN32, TEXT\n");
        WriteOut("  -w <x>                  Change width (in pixels), or mode to find.\n");
        WriteOut("  -h <x>                  Change height (in pixels), or mode to find.\n");
        WriteOut("  -ch <x>                 Change char height (in pixels), or mode to find.\n");
        WriteOut("  -newmode <x>            Change video mode number\n");
        WriteOut("  -delete                 Delete video mode\n");
        WriteOut("  -disable                Disable video mode (list but do not allow setting)\n");
        WriteOut("  -enable                 Enable video mode\n");
        WriteOut("  -pitch <x>              Change display pitch (pixels per scanline).\n");
        WriteOut("                          A value of zero will restore normal calculation.\n");
        WriteOut("  -require-lfb <x>        Set/clear flag to require LFB for mode\n");
    }
};

void VESAMOED_ProgramStart(Program * * make) {
	*make=new VESAMOED;
}
