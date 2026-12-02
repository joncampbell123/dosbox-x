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
#include "inout.h"
#include "pic.h"
#include "vga.h"
#include "control.h"
#include <math.h>

/* do not issue CPU-side I/O here -- this code emulates functions that the GDC itself carries out, not on the CPU */
#include "cpu_io_is_forbidden.h"

void vsync_poll_debug_notify();

void vga_write_p3d4(Bitu port,Bitu val,Bitu iolen);
Bitu vga_read_p3d4(Bitu port,Bitu iolen);
void vga_write_p3d5(Bitu port,Bitu val,Bitu iolen);
Bitu vga_read_p3d5(Bitu port,Bitu iolen);
extern bool vga_render_wait_for_changes;
extern void DISP2_RegisterPorts(void);
extern bool DISP2_Active(void);

extern bool vga_render_on_demand;
void VGA_RenderOnDemandUpTo(void);

/* allow the user to specify that undefined bits in 3DA/3BA be set to some nonzero value.
 * this is needed for "JOOP #2" by Europe demo, which has some weird retrace tracking code
 * like this:
 *
 *        in    al,dx       ; <- dx = 3DAh
 * l1:    shr   al,1        ; AL >>= 1, CF = bit shifted out
 *        jnc   l1
 *
 * of course, if AL == 0, it becomes an infinite loop. this is why this option exists. */
unsigned char vga_p3da_undefined_bits = 0;

Bitu vga_read_p3da(Bitu port,Bitu iolen) {
	(void)port;//UNUSED
	(void)iolen;//UNUSED
	uint8_t retval = vga_p3da_undefined_bits;
	double timeInFrame = PIC_FullIndex()-vga.draw.delay.framestart;

	if (vga.dosboxig.vga_3da_lockout)
		return 0;

	// If the game or demo is wasting time in a loop polling this register (not merely reading to
	// clear the port 3C0h flip/flop) then now is as good a time as any to render the VGA raster
	// up to the current point.
	if (vga_render_on_demand && !vga_render_wait_for_changes && !vga.attr.disabled/*screen not disabled*/ && !vga.internal.attrindex/*attribute controller flipflop clear*/) VGA_RenderOnDemandUpTo();

	vga.internal.attrindex=false;
	vga.tandy.pcjr_flipflop=false;

	// 3DAh (R):  Status Register
	// bit   0  Display enable inactive (outside the active display, horizontally or vertically)
	//       3  Vertical sync
	//
	// Bit 0 is the inverted display enable signal of the CRTC, not the blanking signal: it is set
	// from the end of the active display in each line (horizontal display end) to the end of the
	// line, which takes in the right border, the blanking, the retrace and the left border. In VGA
	// mode 0Dh, for example, blanking ends two character clocks before the end of the line, and
	// testing blanking made bit 0 read 0 there. Commander Keen 4-6 find the start of vertical
	// blanking by reading 3DAh until the display ends and then several more times, all of which must
	// still read 1: that short gap at the end of the last line made them miss it every frame, so
	// they waited for their timeout and changed the start address and panning in mid-picture.

	if (timeInFrame >= vga.draw.delay.vdend) {
		retval |= 1; // below the active display
	} else {
		const double timeInLine = fmod(timeInFrame,vga.draw.delay.htotal);
		if (timeInLine >= vga.draw.delay.hdend)
			retval |= 1; // after the active display in the line
	}

	if (timeInFrame >= vga.draw.delay.vrstart && timeInFrame <= vga.draw.delay.vrend)
		retval |= 8; // vertical retrace

	/* Tseng ET3000/ET4000 cards have additional documented bits:
	 * [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/Tseng%20Labs/Tseng%20ET4000%20Graphics%20Controller%20%281990%29%2epdf]
	 *
	 * bit   0  ~display enable (hblank | vblank)
	 * bit   1-2 zero
	 * bit   3   vretrace
	 * bit   4-5 diagnostic feedback from attribute controller(?)
	 * bi6   6   zero
	 * bit   7  ~vretrace (invert of bit 3)
	 *
	 * VGAKIT must read bit 7 as a complement of bit 3 to test for ET3000/ET4000 */
	if (IS_VGA_ARCH && (svgaCard == SVGA_TsengET3K || svgaCard == SVGA_TsengET4K))
		retval ^= ((retval & 8u) ^ 8u) << 4u;

	vsync_poll_debug_notify();
	return retval;
}

static void write_p3c2(Bitu port,Bitu val,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED

	if (vga.dosboxig.vga_reg_lockout)
		return;

	if((machine==MCH_EGA) && ((vga.misc_output^val)&0xc)) VGA_StartResize();
	vga.misc_output=(uint8_t)val;
	Bitu base=(val & 0x1) ? 0x3d0 : 0x3b0;
	Bitu free=(val & 0x1) ? 0x3b0 : 0x3d0;
	Bitu first=2, last=2;
	if (machine==MCH_EGA) {first=0; last=3;}

	for (Bitu i=first; i<=last; i++) {
#if C_DEBUG
        if (!(base==0x3b0&&DISP2_Active()))
#endif
        {
            IO_RegisterWriteHandler(base+i*2,vga_write_p3d4,IO_MB);
            IO_RegisterReadHandler(base+i*2,vga_read_p3d4,IO_MB);
            IO_RegisterWriteHandler(base+i*2+1,vga_write_p3d5,IO_MB);
            IO_RegisterReadHandler(base+i*2+1,vga_read_p3d5,IO_MB);
        }
#if C_DEBUG
        if (!(free==0x3b0&&DISP2_Active()))
#endif
        {
            IO_FreeWriteHandler(free+i*2,IO_MB);
            IO_FreeReadHandler(free+i*2,IO_MB);
            IO_FreeWriteHandler(free+i*2+1,IO_MB);
            IO_FreeReadHandler(free+i*2+1,IO_MB);
        }
	}

#if C_DEBUG
    if (!(base==0x3b0&&DISP2_Active()))
#endif
    {
        IO_RegisterReadHandler(base+0xa,vga_read_p3da,IO_MB);
        IO_FreeReadHandler(free+0xa,IO_MB);
    }

	/*
		0	If set Color Emulation. Base Address=3Dxh else Mono Emulation. Base Address=3Bxh.
		2-3	Clock Select. 0: 25MHz, 1: 28MHz
		5	When in Odd/Even modes Select High 64k bank if set
		6	Horizontal Sync Polarity. Negative if set
		7	Vertical Sync Polarity. Negative if set
			Bit 6-7 indicates the number of lines on the display:
			1:  400, 2: 350, 3: 480
			Note: Set to all zero on a hardware reset.
			Note: This register can be read from port 3CCh.
	*/
}


static Bitu read_p3cc(Bitu port,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
	return vga.misc_output;
}

// VGA feature control register
static Bitu read_p3ca(Bitu port,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
	return 0;
}

static Bitu read_p3c8(Bitu port,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
	return 0x10;
}

extern bool ega200;

static Bitu read_p3c2(Bitu port,Bitu iolen) {
    (void)port;//UNUSED
    (void)iolen;//UNUSED
	uint8_t retval=0;

	if (machine==MCH_EGA) retval = 0x0F;
	else if (IS_VGA_ARCH) {
		/* Bits 5-6: feature connector inputs. The ET4000 sets them both. The Tseng ET3000 BIOS reads them at POST:
		 * with both set it uses the EGA switch setting (3C2h bit 4 with clock select 0-3) for an EGA/CGA monitor,
		 * otherwise it sets the card up for a VGA monitor, which is what is emulated here. */
		retval = (svgaCard == SVGA_TsengET3K) ? 0x00 : 0x60;
		/* ET4000 data book: bits 5 and 6 read only with the KEY set */
		if (svgaCard == SVGA_TsengET4K) {
			extern bool Tseng_KeyUnlocked(void);
			if (!Tseng_KeyUnlocked()) retval = 0x00;
		}
	}

	if (IS_VGA_ARCH && (svgaCard == SVGA_ATI || svgaCard == SVGA_TsengET4K || svgaCard == SVGA_TsengET3K)) {
		extern bool ATI_SwitchSense(uint8_t &bit);
		uint8_t bit = 0;
		if (svgaCard == SVGA_ATI && ATI_SwitchSense(bit)) {
			retval |= bit;
		}
		else {
			/* The Tseng ET4000 BIOSes sense the monitor the same way at POST and set up mode 7 for a
			 * monochrome monitor if the bit does not behave as it does with a color monitor. */
			/* The ATI VGA Wonder BIOS senses the monitor at POST from bit 4 with the DAC comparator, the
			 * way the IBM VGA BIOS does: with the PEL mask at 0 the whole screen shows DAC entry 0. A color
			 * analog monitor loads all three guns so the bit reads 1 while R, G and B are below the
			 * reference level (the BIOS tests 12h and 14h for "below", 2Dh for "above"). With nothing on
			 * the analog connector (machine=svga_ati_egavgawonder: EGA monitor on the 9-pin connector)
			 * the outputs are not terminated and come out at about twice the level. */
			const RGBEntry &c = vga.dac.rgb[0];
			const unsigned int m = (svgaCard == SVGA_ATI && atiCard == ATI_EGAVGAWonder) ? 2u : 1u;
			if (c.red*m < 0x20u && c.green*m < 0x20u && c.blue*m < 0x20u) retval |= 0x10;
		}
	}
	else if(IS_EGAVGA_ARCH) {
		uint8_t setting = ~((!IS_VGA_ARCH && ega200)?0x08:0x09)/*bits are inverted*/;
		const uint8_t bit = (vga.misc_output>>2)&3;
		if (setting & (1 << bit)) retval |= 0x10;
	}

	if (vga.draw.vret_triggered) retval |= 0x80;
	return retval;
	/*
		0-3 0xF on EGA, 0x0 on VGA 
		4	Status of the switch selected by the Miscellaneous Output
			Register 3C2h bit 2-3. Switch high if set.
			(apparently always 1 on VGA)
		5	(EGA) Pin 19 of the Feature Connector (FEAT0) is high if set
		6	(EGA) Pin 17 of the Feature Connector (FEAT1) is high if set
			(default differs by card, ET4000 sets them both)
		7	If set IRQ 2 has happened due to Vertical Retrace.
			Should be cleared by IRQ 2 interrupt routine by clearing port 3d4h
			index 11h bit 4.
	*/
}

void VGA_SetupMisc(void) {
	if (IS_EGAVGA_ARCH) {
		vga.draw.vret_triggered=false;
		IO_RegisterReadHandler(0x3c2,read_p3c2,IO_MB);
		IO_RegisterWriteHandler(0x3c2,write_p3c2,IO_MB);
		if (IS_VGA_ARCH) {
			IO_RegisterReadHandler(0x3ca,read_p3ca,IO_MB);
			IO_RegisterReadHandler(0x3cc,read_p3cc,IO_MB);
		} else {
			IO_RegisterReadHandler(0x3c8,read_p3c8,IO_MB);
		}
	} else if (machine==MCH_CGA || machine==MCH_MCGA || machine==MCH_AMSTRAD || machine==MCH_OLIVETTI || machine==MCH_3270PC || IS_TANDY_ARCH) {
		IO_RegisterReadHandler(0x3da,vga_read_p3da,IO_MB);
	}
#if C_DEBUG
	if (control->opt_display2) DISP2_RegisterPorts();
#endif
}

void VGA_UnsetupMisc(void) {
    IO_FreeWriteHandler(0x3b4,IO_MB);
    IO_FreeReadHandler(0x3b4,IO_MB);
    IO_FreeWriteHandler(0x3b5,IO_MB);
    IO_FreeReadHandler(0x3b5,IO_MB);
    IO_FreeWriteHandler(0x3c2,IO_MB);
    IO_FreeReadHandler(0x3c2,IO_MB);
    IO_FreeWriteHandler(0x3c8,IO_MB);
    IO_FreeReadHandler(0x3c8,IO_MB);
    IO_FreeWriteHandler(0x3ca,IO_MB);
    IO_FreeReadHandler(0x3ca,IO_MB);
    IO_FreeWriteHandler(0x3cc,IO_MB);
    IO_FreeReadHandler(0x3cc,IO_MB);
    IO_FreeWriteHandler(0x3d4,IO_MB);
    IO_FreeReadHandler(0x3d4,IO_MB);
    IO_FreeWriteHandler(0x3d5,IO_MB);
    IO_FreeReadHandler(0x3d5,IO_MB);
    IO_FreeWriteHandler(0x3da,IO_MB);
    IO_FreeReadHandler(0x3da,IO_MB);
}

void pc98_clear_text(void) {
	for (unsigned int i = 0; i < 0x2000; i += 2) {
		*((uint16_t*)(vga.mem.linear + i)) = 0;
		*((uint16_t*)(vga.mem.linear + i + 0x2000)) = 0xE1;
	}
}

void pc98_clear_graphics(void) {
	for (unsigned int i = 0; i < 0x8000; i += 2) {
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x00000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x08000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x10000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x18000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x20000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x28000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x30000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x38000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x40000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x48000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x50000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x58000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x60000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x68000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x70000)) = 0;
		*((uint16_t*)(vga.mem.linear + i + PC98_VRAM_GRAPHICS_OFFSET + 0x78000)) = 0;
	}
}
