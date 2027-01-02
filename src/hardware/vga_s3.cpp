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
#include "logging.h"
#include "vga.h"
#include "mem.h"
#include "pci_bus.h"

/* do not issue CPU-side I/O here -- this code emulates functions that the GDC itself carries out, not on the CPU */
#include "cpu_io_is_forbidden.h"

void S3_UpdateXGAColorMode(void) {
	switch (vga.s3.reg_50 & S3_XGA_CMASK) {
		case S3_XGA_32BPP: vga.s3.xga_color_mode = M_LIN32; break;
		case S3_XGA_16BPP: vga.s3.xga_color_mode = M_LIN16; break;
		case S3_XGA_8BPP:
			/* FIXME: 4/8bpp packed is controlled by the advanced function control register (0x4AE8) bit 2 which is not yet emulated here */
			vga.s3.xga_color_mode = M_LIN8;
			if ((vga.s3.misc_control_2 >> 4) == 0xF/*hacked 4bpp*/) vga.s3.xga_color_mode = M_LIN4;
			break;
	}
}

extern bool vga_render_on_demand;
void VGA_RenderOnDemandUpTo(void);

void SVGA_S3_WriteCRTC(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    switch (reg) {
    case 0x31:  /* CR31 Memory Configuration */
//TODO Base address
        vga.s3.reg_31 = (uint8_t)val;
        vga.config.compatible_chain4 = !(val&0x08);
//        if (vga.config.compatible_chain4) vga.vmemwrap = 256*1024;
//        else vga.vmemwrap = vga.mem.memsize;
        {
            const Bitu old_start = vga.config.display_start;
            vga.config.display_start = (vga.config.display_start&~0x30000ul)|((val&0x30u)<<12ul);
            /* also the memory configuration: a start address write only if those bits change */
            if (vga.config.display_start != old_start) VGA_StartAddressWritten(VGA_START_REG_S3_31);
        }
        VGA_DetermineMode();
        VGA_SetupHandlers();
        break;
        /*
            0   Enable Base Address Offset (CPUA BASE). Enables bank operation if
                set, disables if clear.
            1   Two Page Screen Image. If set enables 2048 pixel wide screen setup
            2   VGA 16bit Memory Bus Width. Set for 16bit, clear for 8bit
            3   Use Enhanced Mode Memory Mapping (ENH MAP). Set to enable access to
                video memory above 256k.
            4-5 Bit 16-17 of the Display Start Address. For the 801/5,928 see index
                51h, for the 864/964 see index 69h.
            6   High Speed Text Display Font Fetch Mode. If set enables Page Mode
                for Alpha Mode Font Access.
            7   (not 864/964) Extended BIOS ROM Space Mapped out. If clear the area
                C6800h-C7FFFh is mapped out, if set it is accessible.
        */
    case 0x35:  /* CR35 CRT Register Lock */
        if (vga.s3.reg_lock1 != 0x48) return;   //Needed for uvconfig detection
        vga.s3.reg_35=val & 0xf0;
        if ((vga.svga.bank_read & 0xf) ^ (val & 0xf)) {
            vga.svga.bank_read&=0xf0;
            vga.svga.bank_read|=val & 0xf;
            vga.svga.bank_write = vga.svga.bank_read;
            VGA_SetupHandlers();
        }
        break;
        /*
            0-3 CPU Base Address. 64k bank number. For the 801/5 and 928 see 3d4h
                index 51h bits 2-3. For the 864/964 see index 6Ah.
            4   Lock Vertical Timing Registers (LOCK VTMG). Locks 3d4h index 6, 7
                (bits 0,2,3,5,7), 9 bit 5, 10h, 11h bits 0-3, 15h, 16h if set
            5   Lock Horizontal Timing Registers (LOCK HTMG). Locks 3d4h index
                0,1,2,3,4,5,17h bit 2 if set
            6   (911/924) Lock VSync Polarity.
            7   (911/924) Lock HSync Polarity.
        */
    case 0x38:  /* CR38 Register Lock 1 */
        vga.s3.reg_lock1=(uint8_t)val;
        break;
    case 0x39:  /* CR39 Register Lock 2 */
        vga.s3.reg_lock2=(uint8_t)val;
        break;
    case 0x3a:
        vga.s3.reg_3a = (uint8_t)val;
        break;
    case 0x40:  /* CR40 System Config */
        vga.s3.reg_40 = (uint8_t)val;
        break;
    case 0x41:  /* CR41 BIOS flags */
        vga.s3.reg_41 = (uint8_t)val;
        break;
    case 0x42:  /* CR42 Mode Control */
        if ((val ^ vga.s3.reg_42) & 0x20) {
            vga.s3.reg_42= (uint8_t)val;
            VGA_StartResize();
        } else vga.s3.reg_42= (uint8_t)val;
        /*
        3d4h index 42h (R/W):  CR42 Mode Control
        bit  0-3  DCLK Select. These bits are effective when the VGA Clock Select
                  (3C2h/3CCh bit 2-3) is 3.
               5  Interlaced Mode if set.
       */
        break;
    case 0x43:  /* CR43 Extended Mode */
        vga.s3.reg_43= (uint8_t)val & ~0x4u;
        if ((((uint8_t)val & 0x4u) ^ (vga.config.scan_len >> 6u)) & 0x4u) {
            vga.config.scan_len&=0x2ffu;
            vga.config.scan_len|=((uint8_t)val & 0x4u) << 6u;
            VGA_CheckScanLength();
        }
        break;
        /*
            2  Logical Screen Width bit 8. Bit 8 of the Display Offset Register/
            (3d4h index 13h). (801/5,928) Only active if 3d4h index 51h bits 4-5
            are 0
        */
    case 0x45:  /* Hardware cursor mode */
        vga.s3.hgc.curmode = (uint8_t)val;
        // Activate hardware cursor code if needed
        VGA_ActivateHardwareCursor();
        break;
    case 0x46:
        vga.s3.hgc.originx = (vga.s3.hgc.originx & 0x00ff) | ((uint8_t)val << 8u);
        break;
    case 0x47:  /*  HGC orgX */
        vga.s3.hgc.originx = (vga.s3.hgc.originx & 0xff00) | (uint8_t)val;
        break;
    case 0x48:
        vga.s3.hgc.originy = (vga.s3.hgc.originy & 0x00ff) | ((uint8_t)val << 8u);
        break;
    case 0x49:  /*  HGC orgY */
        vga.s3.hgc.originy = (vga.s3.hgc.originy & 0xff00) | (uint8_t)val;
        break;
    case 0x4A:  /* HGC foreground stack */
        if (vga.s3.hgc.fstackpos > 2) vga.s3.hgc.fstackpos = 0;
        vga.s3.hgc.forestack[vga.s3.hgc.fstackpos] = (uint8_t)val;
        vga.s3.hgc.fstackpos++;
        break;
    case 0x4B:  /* HGC background stack */
        if (vga.s3.hgc.bstackpos > 2) vga.s3.hgc.bstackpos = 0;
        vga.s3.hgc.backstack[vga.s3.hgc.bstackpos] = (uint8_t)val;
        vga.s3.hgc.bstackpos++;
        break;
    case 0x4c:  /* HGC start address high byte*/
        vga.s3.hgc.startaddr &=0xff;
        vga.s3.hgc.startaddr |= (((uint8_t)val & 0xf) << 8);
        if ((((Bitu)vga.s3.hgc.startaddr)<<10)+((64*64*2)/8) > vga.mem.memsize) {
            vga.s3.hgc.startaddr &= 0xff;   // put it back to some sane area;
                                            // if read back of this address is ever implemented this needs to change
            LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:S3:CRTC: HGC pattern address beyond video memory" );
        }
        break;
    case 0x4d:  /* HGC start address low byte*/
        vga.s3.hgc.startaddr &=0xff00;
        vga.s3.hgc.startaddr |= ((uint8_t)val & 0xff);
        break;
    case 0x4e:  /* HGC pattern start X */
        vga.s3.hgc.posx = (uint8_t)val & 0x3f;   // bits 0-5
        break;
    case 0x4f:  /* HGC pattern start Y */
        vga.s3.hgc.posy = (uint8_t)val & 0x3f;   // bits 0-5
        break;
    case 0x50:  // Extended System Control 1
        vga.s3.reg_50 = (uint8_t)val;
        S3_UpdateXGAColorMode();
        switch (val & S3_XGA_WMASK) {
            case S3_XGA_1024: vga.s3.xga_screen_width = 1024; break;
            case S3_XGA_1152: vga.s3.xga_screen_width = 1152; break;
            case S3_XGA_640:  vga.s3.xga_screen_width = 640; break;
            case S3_XGA_800:  vga.s3.xga_screen_width = 800; break;
            case S3_XGA_1280: vga.s3.xga_screen_width = 1280; break;
            case S3_XGA_1600: vga.s3.xga_screen_width = 1600; break;
            default:  vga.s3.xga_screen_width = 1024; break;
        }
        break;
    case 0x51:  /* Extended System Control 2 */
        vga.s3.reg_51= (uint8_t)val & 0xc0;       //Only store bits 6,7
        {
            const Bitu old_start = vga.config.display_start;
            vga.config.display_start&=0xF3FFFF;
            vga.config.display_start|=((uint8_t)val & 3u) << 18u;
            /* also the bank: a start address write only if those bits change */
            if (vga.config.display_start != old_start) VGA_StartAddressWritten(VGA_START_REG_S3_51);
        }
        if ((vga.svga.bank_read&0x30u) ^ (((uint8_t)val&0xcu)<<2u)) {
            vga.svga.bank_read&=0xcfu;
            vga.svga.bank_read|=((uint8_t)val&0xcu)<<2u;
            vga.svga.bank_write = vga.svga.bank_read;
            VGA_SetupHandlers();
        }
        if (((val & 0x30u) ^ (vga.config.scan_len >> 4u)) & 0x30u) {
            vga.config.scan_len&=0xffu;
            vga.config.scan_len|=((uint8_t)val & 0x30u) << 4u;
            VGA_CheckScanLength();
        }
        break;
        /*
            0   (80x) Display Start Address bit 18
            0-1 (928 +) Display Start Address bit 18-19
                Bits 16-17 are in index 31h bits 4-5, Bits 0-15 are in 3d4h index
                0Ch,0Dh. For the 864/964 see 3d4h index 69h
            2   (80x) CPU BASE. CPU Base Address Bit 18.
            2-3 (928 +) Old CPU Base Address Bits 19-18.
                64K Bank register bits 4-5. Bits 0-3 are in 3d4h index 35h.
                For the 864/964 see 3d4h index 6Ah
            4-5 Logical Screen Width Bit [8-9]. Bits 8-9 of the CRTC Offset register
                (3d4h index 13h). If this field is 0, 3d4h index 43h bit 2 is active
            6   (928,964) DIS SPXF. Disable Split Transfers if set. Spilt Transfers
                allows transferring one half of the VRAM shift register data while
                the other half is being output. For the 964 Split Transfers
                must be enabled in enhanced modes (4AE8h bit 0 set). Guess: They
                probably can't time the VRAM load cycle closely enough while the
                graphics engine is running.
            7   (not 864/964) Enable EPROM Write. If set enables flash memory write
                control to the BIOS ROM address
        */
    case 0x52:  // Extended System Control 1
        vga.s3.reg_52 = (uint8_t)val;
        break;
    case 0x53:
        // Map or unmap MMIO
        // bit 4 = MMIO at A0000
        // bit 3 = MMIO at LFB + 16M (should be fine if its always enabled for now)
        if(vga.s3.ext_mem_ctrl != (uint8_t)val) {
            vga.s3.ext_mem_ctrl = (uint8_t)val;
            VGA_SetupHandlers();
        }
        break;
    case 0x55:  /* Extended Video DAC Control */
        vga.s3.reg_55=(uint8_t)val;
        break;
        /*
            0-1 DAC Register Select Bits. Passed to the RS2 and RS3 pins on the
                RAMDAC, allowing access to all 8 or 16 registers on advanced RAMDACs.
                If this field is 0, 3d4h index 43h bit 1 is active.
            2   Enable General Input Port Read. If set DAC reads are disabled and the
                STRD strobe for reading the General Input Port is enabled for reading
                while DACRD is active, if clear DAC reads are enabled.
            3   (928) Enable External SID Operation if set. If set video data is
                passed directly from the VRAMs to the DAC rather than through the
                VGA chip
            4   Hardware Cursor MS/X11 Mode. If set the Hardware Cursor is in X11
                mode, if clear in MS-Windows mode
            5   (80x,928) Hardware Cursor External Operation Mode. If set the two
                bits of cursor data ,is output on the HC[0-1] pins for the video DAC
                The SENS pin becomes HC1 and the MID2 pin becomes HC0.
            6   ??
            7   (80x,928) Disable PA Output. If set PA[0-7] and VCLK are tristated.
                (864/964) TOFF VCLK. Tri-State Off VCLK Output. VCLK output tri
                -stated if set
        */
    case 0x58:  /* Linear Address Window Control */
        vga.s3.reg_58=(uint8_t)val;
        VGA_StartUpdateLFB();
        break;
        /*
            0-1 Linear Address Window Size. Must be less than or equal to video
                memory size. 0: 64K, 1: 1MB, 2: 2MB, 3: 4MB (928)/8Mb (864/964)
            2   (not 864/964) Enable Read Ahead Cache if set
            3   (80x,928) ISA Latch Address. If set latches address during every ISA
                cycle, unlatches during every ISA cycle if clear.
                (864/964) LAT DEL. Address Latch Delay Control (VL-Bus only). If set
                address latching occurs in the T1 cycle, if clear in the T2 cycle
                (I.e. one clock cycle delayed).
            4   ENB LA. Enable Linear Addressing if set.
            5   (not 864/964) Limit Entry Depth for Write-Post. If set limits Write
                -Post Entry Depth to avoid ISA bus timeout due to wait cycle limit.
            6   (928,964) Serial Access Mode (SAM) 256 Words Control. If set SAM
                control is 256 words, if clear 512 words.
            7   (928) RAS 6-MCLK. If set the random read/write cycle time is 6MCLKs,
                if clear 7MCLKs
        */
    case 0x59:  /* Linear Address Window Position High */
        if ((vga.s3.la_window&0xff00) ^ ((uint8_t)val << 8)) {
            vga.s3.la_window=(vga.s3.la_window&0x00ff) | ((uint8_t)val << 8);
            VGA_StartUpdateLFB();
        }
        break;
    case 0x5a:  /* Linear Address Window Position Low */
        if ((vga.s3.la_window&0x00ff) ^ (uint8_t)val) {
            vga.s3.la_window=(vga.s3.la_window&0xff00) | (uint8_t)val;
            VGA_StartUpdateLFB();
        }
        break;
    case 0x5D:  /* Extended Horizontal Overflow */
        if ((val ^ vga.s3.ex_hor_overflow) & 3) {
            vga.s3.ex_hor_overflow=(uint8_t)val;
            VGA_StartResize();
        } else vga.s3.ex_hor_overflow=(uint8_t)val;
        break;
        /*
            0   Horizontal Total bit 8. Bit 8 of the Horizontal Total register (3d4h
                index 0)
            1   Horizontal Display End bit 8. Bit 8 of the Horizontal Display End
                register (3d4h index 1)
            2   Start Horizontal Blank bit 8. Bit 8 of the Horizontal Start Blanking
                register (3d4h index 2).
            3   (864,964) EHB+64. End Horizontal Blank +64. If set the /BLANK pulse
                is extended by 64 DCLKs. Note: Is this bit 6 of 3d4h index 3 or
                does it really extend by 64 ?
            4   Start Horizontal Sync Position bit 8. Bit 8 of the Horizontal Start
                Retrace register (3d4h index 4).
            5   (864,964) EHS+32. End Horizontal Sync +32. If set the HSYNC pulse
                is extended by 32 DCLKs. Note: Is this bit 5 of 3d4h index 5 or
                does it really extend by 32 ?
            6   (928,964) Data Transfer Position bit 8. Bit 8 of the Data Transfer
                Position register (3d4h index 3Bh)
            7   (928,964) Bus-Grant Terminate Position bit 8. Bit 8 of the Bus Grant
                Termination register (3d4h index 5Fh).
        */
    case 0x5e:  /* Extended Vertical Overflow */
        vga.config.line_compare=(vga.config.line_compare & 0x3ffu) | ((uint8_t)val & 0x40u) << 4u;
        if ((val ^ vga.s3.ex_ver_overflow) & 0x3u) {
            vga.s3.ex_ver_overflow=(uint8_t)val;
            VGA_StartResize();
        } else vga.s3.ex_ver_overflow=(uint8_t)val;
        break;
        /*
            0   Vertical Total bit 10. Bit 10 of the Vertical Total register (3d4h
                index 6). Bits 8 and 9 are in 3d4h index 7 bit 0 and 5.
            1   Vertical Display End bit 10. Bit 10 of the Vertical Display End
                register (3d4h index 12h). Bits 8 and 9 are in 3d4h index 7 bit 1
                and 6
            2   Start Vertical Blank bit 10. Bit 10 of the Vertical Start Blanking
                register (3d4h index 15h). Bit 8 is in 3d4h index 7 bit 3 and bit 9
                in 3d4h index 9 bit 5
            4   Vertical Retrace Start bit 10. Bit 10 of the Vertical Start Retrace
                register (3d4h index 10h). Bits 8 and 9 are in 3d4h index 7 bit 2
                and 7.
            6   Line Compare Position bit 10. Bit 10 of the Line Compare register
                (3d4h index 18h). Bit 8 is in 3d4h index 7 bit 4 and bit 9 in 3d4h
                index 9 bit 6.
        */
    case 0x63:  /* Extended Control Register CR63 */
        if (s3Card == S3_86C928 || 
			s3Card == S3_Vision864 ||
			s3Card == S3_Vision868 ||
			s3Card == S3_Vision964 ||
			s3Card == S3_Vision968)
		return; /* not mentioned in datasheet, does not exist */
        if (s3Card >= S3_ViRGE && ((val ^ vga.s3.reg_63) & 2u/*RST*/)) SD3_Reset(!!(val & 2u));
        vga.s3.reg_63 = (uint8_t)val;
        break;
        /* S3 Vision864 [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20Vision864%20Graphics%20Accelerator%20%281994%2d10%29%2epdf]
         *
         *      Datasheet does not mention this register, so it probably does not exist.
         */
        /* S3 Trio32/Trio64 [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20Trio32%e2%88%95Trio64%20Integrated%20Graphics%20Accelerators%20%281995%2d03%29%2epdf]
         *
         * 3-0  HSYNC-RESET-ADJST - HSYNC Reset Adjust
         *      This value specifies the number of character clocks the HSYNC reset in the slave is de-
         *      layed from the falling edge of the VSYNC input from the master during genlocking.
         *      Remote mode (bit 0 of CRS6 set to 1) must be enabled for this field to take effect.
         * 7-4  CHAR-CLK-RST-DELAY - Character clock reset delay
         *      This specifies the number of DCLKs to delay the resetting of the character clock at the
         *      end of the scan line. This is  used to sync the master and slave character clocks during
         *      genlocking. Remote mode (bit 0 of CR56 set to 1) must be enabled for this field to
         *      take effect.
         */
        /* S3 ViRGE/VX [http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20ViRGE%e2%88%95VX%20Integrated%203D%20Accelerator%20%281996%2d06%29%2epdf]
         *
         *  0   ENBL ENH - Enable Enhanced Functions
         *      0 = Enable VGA and VESA planar (4 bits/pixel) modes
         *      1 = Enable all other modes (Enhanced and VESA non-planar)
         *  1   RST - Reset
         *      0 = No operation
         *      1 = Software reset of the S3D Engine and memory controller
         *  2   Reserved
         *  3   PCI DISC - PCI Disconnects
         *      0 = No effect
         *      1 = An attempt to write data with the Command FIFO or LPB Output FIFO full or to
         *          read data with the Command FIFO not empty generates a PCI bus disconnect
         *          cycle
         * 7-4  DELAY HSYNC/VSYNC
         *      value = number of DCLKs the HSYNC and VSYNC active pulses are delayed
         */
    case 0x66:  /* Extended Miscellaneous Control 1 */
        /* S3 ViRGE (86C325) datasheet: bit 0 ENBL ENH (same as MM850C bit 0), bit 1 RST (software reset
         * of the S3d Engine, same as MM8504 bits 15-14 = 10b), bit 3 PCI DISC, bits 7-6 PCI/pixel bus controls.
         * The ViRGE/VX moved ENBL ENH and RST to CR63 and uses CR66 for SC/SE/ICLK control, which isn't emulated. */
        if (S3_IsViRGE325(s3Card) && ((val ^ vga.s3.reg_66) & 2u/*RST*/)) SD3_Reset(!!(val & 2u));
        vga.s3.reg_66 = (uint8_t)val;
        break;
    case 0x67:  /* Extended Miscellaneous Control 2 */
        /*
            0   VCLK PHS. VCLK Phase With Respect to DCLK. If clear VLKC is inverted
                DCLK, if set VCLK = DCLK.
            2-3 (Trio64V+) streams mode
                    00 disable Streams Processor
                    01 overlay secondary stream on VGA-mode background
                    10 reserved
                    11 full Streams Processor operation
            4-7 Pixel format.
                    0  Mode  0: 8bit (1 pixel/VCLK)
                    1  Mode  8: 8bit (2 pixels/VCLK)
                    3  Mode  9: 15bit (1 pixel/VCLK)
                    5  Mode 10: 16bit (1 pixel/VCLK)
                    7  Mode 11: 24/32bit (2 VCLKs/pixel)
                    13  (732/764) 32bit (1 pixel/VCLK)
        */
        vga.s3.misc_control_2=(uint8_t)val;
        S3_UpdateXGAColorMode();
        VGA_DetermineMode();
        break;
    case 0x69:  /* Extended System Control 3 */
        if (((vga.config.display_start & 0x1f0000u)>>16u) ^ (val & 0x1fu)) {
            vga.config.display_start&=0xffffu;
            vga.config.display_start|=((uint8_t)val & 0x1fu) << 16u;
        }
        VGA_StartAddressWritten(VGA_START_REG_S3_69);
        break;
    case 0x6a:  /* Extended System Control 4 */
	/* S3 cards think only in 64KB bank granularity. */
	vga.svga.bank_read = (uint8_t)val & 0x7f;
	vga.svga.bank_write = vga.svga.bank_read;
        VGA_SetupHandlers();
        break;
    case 0x6b:  // BIOS scratchpad: LFB address
        vga.s3.reg_6b=(uint8_t)val;
        break;
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:S3:CRTC:Write to illegal index %2X", (int)reg );
        break;
    }
}

Bitu SVGA_S3_ReadCRTC( Bitu reg, Bitu iolen) {
    (void)iolen;//UNUSED
    switch (reg) {
    case 0x24:  /* attribute controller index (read only) */
    case 0x26:
        return ((vga.attr.disabled & 1u)?0x00u:0x20u) | (vga.attr.index & 0x1fu);
    case 0x2d:  /* Extended Chip ID (high byte of PCI device ID) */
        /* NTS: As the high byte of the PCI ID, this should match the device ID in src/hardware/pci_bus.cpp regarding PCI VGA emulation */
        /* NTS: Windows 98 S3 drivers will refuse to talk to the card if these registers (0x2D-0x2F) do not match the PCI ID or specific values */
        switch (s3Card) {
            case S3_86C928:
                return 0x00; // not mentioned in datasheet, does not exist
            case S3_Vision864:
            case S3_Vision868:
            case S3_Vision964:
            case S3_Vision968:
            case S3_Trio32:
            case S3_Trio64:
            case S3_Trio64V:
            case S3_ViRGEVX:
                return 0x88;
            case S3_ViRGE:
                return 0x56;
            case S3_ViRGEDX:
            case S3_ViRGEGX:
                return 0x8A;
            default:
                break;
        };

        return 0x88;
    case 0x2e:  /* New Chip ID  (low byte of PCI device ID) */
        /* NTS: Windows 98 S3 drivers will refuse to talk to the card if these registers (0x2D-0x2F) do not match the PCI ID or specific values */
        /* "TESTING FOR THE PRESENCE OF A ViRGE/VX CHIP" section 13.3 PDF page 98 of 394
         * "After unlocking, an ViRGENX chip can be identified via CR2E."
         * (ASM code reading via 3D4h index 2Eh, comparing to 3Dh)
         * Ref: [http://nas.jmc/jmcs/docs/browse/Computer/Platform/PC%2c%20IBM%20compatible/Video/VGA/SVGA/S3%20Graphics%2c%20Ltd/S3%20ViRGE%e2%88%95VX%20Integrated%203D%20Accelerator%20%281996%2d06%29%2epdf] */
        /* NTS: As the low byte of the PCI ID, this should match the device ID in src/hardware/pci_bus.cpp regarding PCI VGA emulation */
        switch (s3Card) {
            case S3_86C928:
                return 0x00; // not mentioned in datasheet, does not exist
            case S3_Vision864:
                return 0xC0; // Vision864, 0x88C0 or 0x88C1
            case S3_Vision868:
                return 0x80; // Vision868, 0x8880 or 0x8881. S3 didn't list this in their datasheet, but Windows 95 INF files listed it anyway
            case S3_Vision964:
                return 0xd0; // Vision964, 0x88d0, 0x88d1, 0x88d2 or 0x88d3
            case S3_Vision968:
                return 0xf0; // Vision968, 0x88f0, 0x88f1, 0x88f2 or 0x88f3
            case S3_Trio32:
                return 0x10; // Trio32. 0x8810 or 0x8811
            case S3_Trio64:
            case S3_Trio64V:
                return 0x11; // Trio64 (rev 00h) / Trio64V+ (rev 40h)
            case S3_ViRGE:
                return 0x31;
            case S3_ViRGEVX:
                return 0x3D;
            case S3_ViRGEDX:
            case S3_ViRGEGX:
                return 0x01; // ViRGE/DX and ViRGE/GX, PCI ID 8A01h
            default:
                break;
        };

        return 0x11; // Trio64 DOSBox SVN default even though SVN is closer to Vision864 functionally
    case 0x2f:  /* Revision */
        /* NTS: As the low byte of the PCI ID, this should match the revision in src/hardware/pci_bus.cpp regarding PCI VGA emulation */
        // revision ID
        if (s3Card == S3_86C928)
            return 0x0;  // not mentioned in datasheet, does not exist
        else if (s3Card == S3_Trio64V)
            return 0x40; // Trio64V+ datasheet, page 280, PCI "class code". "Hardwired to 0300004xh" (revision is 40h or more)
        else
            return 0x00; // Trio32/Trio64 datasheet, page 242, PCI "class code". "Hardwired to 03000000h"
        //      return 0x44;    // Trio64 V+
    case 0x30:  /* CR30 Chip ID/REV register */
        if (s3Card >= S3_Trio32)
            return 0xe1;    // Trio+ dual byte, ViRGE cards also report this
        else if (s3Card >= S3_Vision864)
            return 0xc0;    // Vision864 (Vision868 not mentioned but assume the same)
        else if (s3Card == S3_86C928) /* PCI and ISA versions differ here according to @TC1995 */
            return (enable_pci_vga && has_pcibus_enable()) ? 0xb0/*PCI*/ : 0x90/*ISA/EISA*/;
        else
            return 0x00;
    case 0x31:  /* CR31 Memory Configuration */
//TODO mix in bits from baseaddress;
        return  vga.s3.reg_31;
    case 0x35:  /* CR35 CRT Register Lock */
        return vga.s3.reg_35|(vga.svga.bank_read & 0xfu);
    case 0x36: /* CR36 Reset State Read 1 */
        return vga.s3.reg_36;
    case 0x37: /* Reset state read 2 */
        /* ViRGE/VX: bits 6-5 are the amount of memory reserved off-screen, which the drivers
         * subtract from the CR36 size. Only 11 means none to both the Windows 3.1 VX driver
         * (00/11 = none, 01 = 4MB, 10 = 2MB) and the Windows 98 S3V.DRV ((bits ^ 3) * 2MB,
         * so 00 = 6MB). The 0x2b value has 01 there: the Windows 3.1 driver computed a negative
         * memory size and Windows exited, and the Windows 98 S3.VXD/S3V.DRV wrapped it around to
         * 62MB, which ended in a Windows protection error in 640x480 256 colors. */
        if (s3Card == S3_ViRGEVX)
            return 0x6b;
        return 0x2b;
    case 0x38: /* CR38 Register Lock 1 */
        return vga.s3.reg_lock1;
    case 0x39: /* CR39 Register Lock 2 */
        return vga.s3.reg_lock2;
    case 0x3a:
        return vga.s3.reg_3a;
    case 0x40: /* CR40 system config */
        return vga.s3.reg_40;
    case 0x41: /* CR40 system config */
        return vga.s3.reg_41;
    case 0x42: // not interlaced
        return 0x0d;
    case 0x43:  /* CR43 Extended Mode */
        return vga.s3.reg_43|((vga.config.scan_len>>6)&0x4);
    case 0x45:  /* Hardware cursor mode */
        vga.s3.hgc.bstackpos = 0;
        vga.s3.hgc.fstackpos = 0;
        return vga.s3.hgc.curmode|0xa0u;
    case 0x46:
        return (unsigned int)vga.s3.hgc.originx>>8u;
    case 0x47:  /*  HGC orgX */
        return vga.s3.hgc.originx&0xffu;
    case 0x48:
        return (unsigned int)vga.s3.hgc.originy>>8u;
    case 0x49:  /*  HGC orgY */
        return vga.s3.hgc.originy&0xffu;
    case 0x4A:  /* HGC foreground stack */
        return vga.s3.hgc.forestack[vga.s3.hgc.fstackpos];
    case 0x4B:  /* HGC background stack */
        return vga.s3.hgc.backstack[vga.s3.hgc.bstackpos];
    case 0x50:  // CR50 Extended System Control 1
        return vga.s3.reg_50;
    case 0x51:  /* Extended System Control 2 */
        return ((vga.config.display_start >> 18u) & 1u) |
                ((vga.svga.bank_read & 0x30u) >> 2u) |
                ((vga.config.scan_len & 0x300u) >> 4u) |
                vga.s3.reg_51;
    case 0x52:  // CR52 Extended BIOS flags 1
        return vga.s3.reg_52;
    case 0x53:
        return vga.s3.ext_mem_ctrl;
    case 0x55:  /* Extended Video DAC Control */
        return vga.s3.reg_55;
    case 0x58:  /* Linear Address Window Control */
        return  vga.s3.reg_58;
    case 0x59:  /* Linear Address Window Position High */
        return ((unsigned int)vga.s3.la_window >> 8u);
    case 0x5a:  /* Linear Address Window Position Low */
        return (vga.s3.la_window & 0xff);
    case 0x5D:  /* Extended Horizontal Overflow */
        return vga.s3.ex_hor_overflow;
    case 0x5e:  /* Extended Vertical Overflow */
        return vga.s3.ex_ver_overflow;
    case 0x63:  /* Extended Control Register CR63 */
        if (s3Card == S3_86C928 ||
			s3Card == S3_Vision864 ||
			s3Card == S3_Vision868 ||
			s3Card == S3_Vision964 ||
			s3Card == S3_Vision968)
		return 0x00; /* not mentioned in datasheet, does not exist */
        return vga.s3.reg_63;
    case 0x66:  /* Extended Miscellaneous Control 1 */
        return vga.s3.reg_66;
    case 0x67:  /* Extended Miscellaneous Control 2 */
        return vga.s3.misc_control_2;
    case 0x69:  /* Extended System Control 3 */
        return (uint8_t)((vga.config.display_start & 0x1f0000)>>16);
    case 0x6a:  /* Extended System Control 4 */
        return (uint8_t)(vga.svga.bank_read & 0x7f);
    case 0x6b:  // BIOS scratchpad: LFB address
        return vga.s3.reg_6b;
    case 0x6c:  /* BIOS flags (S3 BIOS scratch). ViRGE/DX and ViRGE/GX: the Windows 98 mini-VDD S3.VXD takes
                 * an 8A0xh chip only with bit 0 set and CR6D 0 or 1 (0 = the ViRGE's path), otherwise the
                 * display adapter fails to start (Device Manager code 24). Fixed, as an S3 BIOS leaves it. */
        return (s3Card == S3_ViRGEDX || s3Card == S3_ViRGEGX) ? 0x01 : 0x00;
    case 0x6d:  /* BIOS flags (S3 BIOS scratch), see CR6C */
        return 0x00;
    case 0x6f:  /* ViRGE/DX and ViRGE/GX share PCI ID 8A01h: bit 0 is set on the GX (Linux s3fb tells them
                 * apart by it). Other bits are not emulated. */
        return (s3Card == S3_ViRGEGX) ? 0x01 : 0x00;
    default:
        return 0x00;
    }
}

/* Horizontal (bits 5-4) and vertical (bits 7-6) sync control, as in SR0D of the S3 cards: 0 normal, 1 or 2 the signal
 * stays low or high. The monitor turns its picture off without one of them (VESA DPMS: standby without the horizontal,
 * suspend without the vertical sync, off without both). Kept in bits 7-4 of vga.attr.disabled, any of which turns the
 * screen off here. */
void VGA_SetSyncControl(uint8_t val) {
    if ((vga.attr.disabled ^ val) & 0xF0u) {
        if (vga_render_on_demand) VGA_RenderOnDemandUpTo();
        vga.attr.disabled = (vga.attr.disabled & 0x0Fu) | (val & 0xF0u);
    }
}

uint8_t VGA_GetSyncControl(void) {
    return vga.attr.disabled & 0xF0u;
}

void SVGA_S3_WriteSEQ(Bitu reg,Bitu val,Bitu iolen) {
    (void)iolen;//UNUSED
    if (reg>0x8 && vga.s3.pll.lock!=0x6) return;
    switch (reg) {
    case 0x08:
        vga.s3.pll.lock=(uint8_t)val;
        break;
    case 0x0D:      /* Extended Sequencer D: sync control for DPMS (bits 3-0, feature connector: not emulated) */
        VGA_SetSyncControl((uint8_t)val);
        break;
    case 0x10:      /* Memory PLL Data Low */
        // NTS: based on C++14 code as shown in the comment
        vga.s3.mclk.n=/*(val & 0b000'11111)*/(uint8_t)val & 0x1f;
        vga.s3.mclk.r=/*(val & 0b111'00000) >> 5*/(uint8_t)val >> 5;
        break;
    case 0x11:      /* Memory PLL Data High */
        vga.s3.mclk.m=(uint8_t)val & 0x7f;
        break;
    case 0x12:      /* Video PLL Data Low */
        // NTS: based on C++14 code as shown in the comment
        vga.s3.clk[3].n=/*(val & 0b000'11111)*/(uint8_t)val & 0x1f;
        vga.s3.clk[3].r=/*(val & 0b111'00000) >> 5*/(uint8_t)val >> 5;
        break;
    case 0x13:      /* Video PLL Data High */
        vga.s3.clk[3].m=(uint8_t)val & 0x7f;
        break;
    case 0x15:
        vga.s3.pll.cmd=(uint8_t)val;
        VGA_StartResize();
        break;
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:S3:SEQ:Write to illegal index %2X", (int)reg );
        break;
    }
}

// to make the S3 Trio64 BIOS work
const uint8_t reg17ret[] ={0x7b, 0xc0, 0x0, 0xda};
uint8_t reg17index=0;

Bitu SVGA_S3_ReadSEQ(Bitu reg,Bitu iolen) {
    (void)iolen;//UNUSED
    /* S3 specific group */
    if (reg>0x8 && vga.s3.pll.lock!=0x6) {
        if (reg<0x1b) return 0;
        else return reg;
    }
    switch (reg) {
    case 0x08:      /* PLL Unlock */
        return vga.s3.pll.lock;
    case 0x0D:      /* Extended Sequencer D */
        return VGA_GetSyncControl();
    case 0x10:      /* Memory PLL Data Low */
        return vga.s3.mclk.n | (vga.s3.mclk.r << 5);
    case 0x11:      /* Memory PLL Data High */
        return vga.s3.mclk.m;
    case 0x12:      /* Video PLL Data Low */
        return vga.s3.clk[3].n | (vga.s3.clk[3].r << 5);
    case 0x13:      /* Video Data High */
        return vga.s3.clk[3].m;
    case 0x15:
        return vga.s3.pll.cmd;
    case 0x17: {
            uint8_t retval = reg17ret[reg17index];
            reg17index++;
            if(reg17index>3)reg17index=0;
            return retval;
        }
    default:
        LOG(LOG_VGAMISC,LOG_NORMAL)("VGA:S3:SEQ:Read from illegal index %2X", (int)reg);
        return 0;
    }
}

Bitu SVGA_S3_GetClock(void) {
    Bitu clock = (vga.misc_output >> 2) & 3;
    if (clock == 0)
        clock = 25175000;
    else if (clock == 1)
        clock = 28322000;
    else
        clock=1000ul * S3_CLOCK(vga.s3.clk[clock].m,vga.s3.clk[clock].n,vga.s3.clk[clock].r);
    /* Check for dual transfer, master clock/2 */
    if (vga.s3.pll.cmd & 0x10) clock/=2;
    return clock;
}

bool SVGA_S3_HWCursorActive(void) {
    return (vga.s3.hgc.curmode & 0x1) != 0;
}

bool SVGA_S3_AcceptsMode(Bitu mode) {
    return VideoModeMemSize(mode) < vga.mem.vbe_memsize;
}

extern bool VGA_BIOS_use_rom;

void SVGA_Setup_S3Trio(void) {
    svga.write_p3d5 = &SVGA_S3_WriteCRTC;
    svga.read_p3d5 = &SVGA_S3_ReadCRTC;
    svga.write_p3c5 = &SVGA_S3_WriteSEQ;
    svga.read_p3c5 = &SVGA_S3_ReadSEQ;
    svga.write_p3c0 = nullptr; /* no S3-specific functionality */
    svga.read_p3c1 = nullptr; /* no S3-specific functionality */

    vga.max_svga_width = 2048;
    vga.max_svga_height = 2048;

    svga.set_video_mode = nullptr; /* implemented in core */
    svga.determine_mode = &VGA_DetermineMode_S3;
    svga.set_clock = &SetClock_S3;
    svga.get_clock = &SVGA_S3_GetClock;
    svga.hardware_cursor_active = &SVGA_S3_HWCursorActive;
    svga.accepts_mode = &SVGA_S3_AcceptsMode;

    if (vga.mem.memsize == 0)
        vga.mem.memsize = vga.mem.memsize_original = 2*1024*1024; // the most common S3 configuration

    // Set CRTC 36 to specify amount of VRAM and PCI.
    // NTS: Apparently this register can't count beyond 4MB.
    // The Windows 98 driver appears to read bits [7:5] as 4MB - (x * 512KB),
    // for example x = 2 for 3MB, x = 7 for 512KB. Unusual sizes can be indicated
    // such as x = 3 for 2.5MB which is what older versions of this code did.
    if (vga.mem.memsize_original < 1024*1024) {
        vga.mem.memsize = 512*1024;
        vga.s3.reg_36 = 0xfa;       // less than 1mb fast page mode
    } else if (vga.mem.memsize_original < 2048*1024)    {
        vga.mem.memsize = 1024*1024;
        vga.s3.reg_36 = 0xda;       // 1mb fast page mode
    } else if (vga.mem.memsize_original < 3072*1024)    {
        vga.mem.memsize = 2048*1024;
        vga.s3.reg_36 = 0x9a;       // 2mb fast page mode
    } else if (vga.mem.memsize_original < 4096*1024)    {
        vga.mem.memsize = 4096*1024; // must be power of 2
        vga.s3.reg_36 = 0x5a;       // 3mb fast page mode
    } else if (vga.mem.memsize_original < 6144*1024) {
        vga.mem.memsize = 4096*1024;
        vga.s3.reg_36 = 0x1a;       // 4mb fast page mode
    } else if (vga.mem.memsize_original < 8192*1024) {
        vga.mem.memsize = 8192*1024; // must be power of 2
        if (s3Card == S3_Vision964 || s3Card == S3_Vision968) 
            vga.s3.reg_36 = 0xba;       // 6mb fast page mode
        else
            vga.s3.reg_36 = 0x1a;       // 4mb fast page mode
    } else if (vga.mem.memsize_original < 16384*1024) {
        vga.mem.memsize = 8192*1024;
        if (s3Card == S3_Vision964 || s3Card == S3_Vision968 || s3Card == S3_ViRGEVX)
            vga.s3.reg_36 = 0x7a;       // 8mb fast page mode
        else
            vga.s3.reg_36 = 0x1a;       // 4mb fast page mode
    } else {
        vga.mem.memsize = 16384*1024;
        if (s3Card == S3_ViRGEVX)
            vga.s3.reg_36 = 0x7a;       // 8mb fast page mode
        else
            vga.s3.reg_36 = 0x1a;       // 4mb fast page mode
    }

    /* ViRGE family: memory clock and memory type as an S3 video BIOS leaves them.
     *
     * The MCLK PLL (SR10/SR11) was left at 0/0 because DOSBox-X's BIOS does not program it. The
     * Windows 3.1 S3 DCI library (RFMK2V.DLL) sizes the overlay source by looking up the minimum
     * overlay stretch in its 5631_*.INI tables (ViRGE) by resolution, depth, refresh, memory type
     * (CR36 bits 3-2: 00 = 1-cycle EDO, 10 = 2-cycle EDO, 11 = fast page), MCLK and memory size, and
     * XingMPEG draws its video that much narrower for the overlay to stretch back. The library knows
     * the S3 BIOS MCLK settings 40h/1Ah and 41h/28h (50MHz), 43h/36h (40MHz) and 42h/41h (60MHz);
     * its tables pair 1-cycle EDO with 40/50MHz and 2-cycle EDO with 60MHz.
     *
     * ViRGE: 1-cycle EDO at 40MHz (SR10/SR11 = 43h/36h). At 40MHz the 800x600 64K
     * color rows at 56/60Hz allow a 1.0x overlay, so XingMPEG plays a 352-pixel video at full width
     * in a 1:1 window under both the Windows 3.1 (RFMK2V.DLL) and Windows 98 (S3V.DRV) drivers. At
     * 50MHz the 800x600 64K row asks for 1.5x, and the Windows 98 driver reports that as the minimum
     * DirectDraw overlay stretch, so XingMPEG doesn't use the overlay at 1:1.
     * ViRGE/DX and ViRGE/GX: the ViRGE values, for lack of their own reference.
     * ViRGE/VX: the datasheet power-on default of 45MHz (M=99, N=2, R=3); with MCLK 0 XingMPEG drew
     * its 352-pixel video 132 pixels wide in 800x600 64K colors, with 45MHz it gets the full width.
     * MCLK = (M + 2) * 14.318MHz / ((N + 2) * 2^R).
     *
     * The refresh rate also matters, see the S3 BIOS refresh flags CR41/CR52 below and in
     * INT10_SetVideoMode. (SYSTEM.INI [display] decimation=0 is no way around the tables: the
     * library then stops using the overlay.) */
    if (S3_IsViRGE325(s3Card)) {
        vga.s3.mclk.n = 0x43 & 0x1f;    /* SR10 = 43h */
        vga.s3.mclk.r = 0x43 >> 5;
        vga.s3.mclk.m = 0x36;           /* SR11 = 36h */
        vga.s3.reg_36 &= ~0x0cu;        /* 1-cycle EDO */
    }
    else if (s3Card == S3_ViRGEVX) {
        vga.s3.mclk.m = 99;
        vga.s3.mclk.n = 2;
        vga.s3.mclk.r = 3;
    }

    /* ViRGE family: the S3 BIOS refresh rate flags (CR52, CR41) as DOSBox-X's BIOS has always set them.
     * INT10_SetVideoMode reads them for the refresh rate and leaves them alone on these cards, the way
     * Windows 3.1 S3VIRGE.DRV (SYSTEM.INI REFRESH=) and S3 refresh utilities expect. */
    if (S3_IsViRGE(s3Card)) {
        vga.s3.reg_41 = 0x88;
        vga.s3.reg_52 = 0x80;
    }

    /* ViRGE/VX: CR36 bits 6-5 are the memory size: 00 = 2MB, 01 = 4MB, 10 = 6MB, 11 = 8MB.
     * The values above follow older S3 chips, where 0x1a meant 4MB, but the VX reads that
     * as 2MB. The VX comes with 2MB to 8MB. */
    if (s3Card == S3_ViRGEVX) {
        if (vga.mem.memsize < 2048*1024)
            vga.mem.memsize = 2048*1024;
        if (vga.mem.memsize > 8192*1024)
            vga.mem.memsize = 8192*1024;

        vga.s3.reg_36 &= ~0x60u;
        if (vga.mem.memsize >= 8192*1024)
            vga.s3.reg_36 |= 0x60u; // 8MB
        else if (vga.mem.memsize >= 4096*1024)
            vga.s3.reg_36 |= 0x20u; // 4MB
        /* else 2MB: 00 */
    }

    PCI_AddSVGAS3_Device();
}

void VGA_DetermineMode_S3(void) {
	/* Test for VGA output active or direct color modes */
	switch (vga.s3.misc_control_2 >> 4) {
		case 0:
			if (vga.attr.mode_control & 1) { // graphics mode
				if (IS_VGA_ARCH && ((vga.gfx.mode & 0x40)||(vga.s3.reg_3a&0x10))) {
					// access above 256k?
					if (vga.s3.reg_31 & 0x8) VGA_SetMode(M_LIN8);
					else VGA_SetMode(M_VGA);
				}
				// NTS: Also handled by M_EGA case
				//          else if (vga.gfx.mode & 0x20) VGA_SetMode(M_CGA4);

				// NTS: Two things here. One is that CGA 2-color mode (and the MCGA 640x480 2-color mode)
				//      are just EGA planar modes with fewer bitplanes enabled. The planar render mode can
				//      display them just fine. The other is that checking for 2-color CGA mode entirely by
				//      whether video RAM is mapped to B8000h is a really lame way to go about it.
				//
				//      The only catch here is that a contributor (Wengier, I think?) tied a DOS/V CGA rendering
				//      mode into M_CGA2 that we need to watch for.
				//
				else if (VGA_DetermineMode_IsDCGA()) {
					VGA_SetMode(M_DCGA);
				}
				else {
					// access above 256k?
					if (vga.s3.reg_31 & 0x8) VGA_SetMode(M_LIN4);
					else VGA_SetMode(M_EGA);
				}
			} else {
				VGA_SetMode(M_TEXT);
			}
			break;
		case 1:VGA_SetMode(M_LIN8);break;
		case 2:/* ViRGE/VX: 15-bit color, 135MHz */
			if (s3Card == S3_ViRGEVX) VGA_SetMode(M_LIN15);
			break;
		case 3:VGA_SetMode(M_LIN15);break;
		case 4:/* ViRGE/VX: 16-bit color, 135MHz */
			if (s3Card == S3_ViRGEVX) VGA_SetMode(M_LIN16);
			break;
		case 5:VGA_SetMode(M_LIN16);break;
		case 7:
			/* ViRGE family: not a hardware value (the ViRGE has no 32bpp display mode). DOSBox-X's
			 * own VESA BIOS uses it for its 32bpp modes, see INT10_SetVideoMode */
			if (S3_IsViRGE(s3Card)) VGA_SetMode(M_LIN32);
			else VGA_SetMode(M_LIN24);
			break;
		case 13:
			/* ViRGE family: 1101b is 24-bit color (ViRGE/VX datasheet CR67 bits 7-4). The VESA BIOS
			 * writes it for the 24bpp modes the Windows 3.1 S3VIRGE.DRV "16.7M" settings use. */
			if (S3_IsViRGE(s3Card)) VGA_SetMode(M_LIN24);
			else VGA_SetMode(M_LIN32);
			break;
		case 15:VGA_SetMode(M_PACKED4);break;// hacked
	}
}

void SetClock_S3(Bitu which,Bitu target) {
	struct{
		Bitu n,m;
		Bits err;
	} best;
	best.err=(Bits)target;
	best.m=1u;
	best.n=1u;
	Bitu r;

	for (r = 0; r <= 3; r++) {
		Bitu f_vco = target * ((Bitu)1u << (Bitu)r);
		if (MIN_VCO <= f_vco && f_vco < MAX_VCO) break;
	}
	for (Bitu n=1;n<=31;n++) {
		Bits m=(Bits)((target * (n + 2u) * ((Bitu)1u << (Bitu)r) + (S3_CLOCK_REF / 2u)) / S3_CLOCK_REF) - 2;
		if (0 <= m && m <= 127) {
			Bitu temp_target = (Bitu)S3_CLOCK(m,n,r);
			Bits err = (Bits)(target - temp_target);
			if (err < 0) err = -err;
			if (err < best.err) {
				best.err = err;
				best.m = (Bitu)m;
				best.n = (Bitu)n;
			}
		}
	}
	/* Program the s3 clock chip */
	vga.s3.clk[which].m=best.m;
	vga.s3.clk[which].r=r;
	vga.s3.clk[which].n=best.n;
	VGA_StartResize();
}

// save state support
void POD_Save_VGA_S3( std::ostream& stream )
{
	// - pure struct data
	WRITE_POD( &vga.s3, vga.s3 );

	//*****************************************
	//*****************************************

	// static globals
}

void POD_Load_VGA_S3( std::istream& stream )
{
	// - pure struct data
	READ_POD( &vga.s3, vga.s3 );

	//*****************************************
	//*****************************************

	// static globals
}
