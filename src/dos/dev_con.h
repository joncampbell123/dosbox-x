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

#include <assert.h>

#include "dos_inc.h"
#include "logging.h"
#include "../ints/int10.h"
#include <string.h>
#include "inout.h"
#include "jfont.h"
#include "timer.h"
#include "shiftjis.h"
#include "callback.h"

#define NUMBER_ANSI_DATA 21 /* PC-98 IO.SYS: 20 parameters (IBM PC: 10), plus one for the 20th ";" */

extern bool inshell;
extern bool DOS_BreakFlag;
extern bool INT28_AllowOnce;
extern bool DOS_BreakConioFlag;
extern unsigned char pc98_function_row_mode;

Bitu INT10_Handler(void);
Bitu INT16_Handler_Wrap(void);

bool inhibited_ControlFn(void);
void pc98_function_row_user_toggle(void);
void update_pc98_function_row(unsigned char setting,bool force_redraw=false);
void PC98_GetFuncKeyEscape(size_t &len,unsigned char buf[16],const unsigned int i);
void PC98_GetShiftFuncKeyEscape(size_t &len,unsigned char buf[16],const unsigned int i);
void PC98_GetEditorKeyEscape(size_t &len,unsigned char buf[16],const unsigned int scan);
bool PC98_DataKeyLookup(const uint8_t c,unsigned char *buf,size_t &len,const size_t max);
uint16_t PC98_DataKeyAdd(const uint8_t *rec);
void PC98_GetVFuncKeyEscape(size_t &len,unsigned char buf[16],const unsigned int i);
void PC98_GetShiftVFuncKeyEscape(size_t &len,unsigned char buf[16],const unsigned int i);
void PC98_GetCtrlFuncKeyEscape(size_t &len,unsigned char buf[16],const unsigned int i);
void PC98_GetCtrlXferKeyEscape(size_t &len,unsigned char buf[16]);
void PC98_SetTextDisplayAreas(const uint8_t first,const unsigned int count,const uint16_t *areas,const unsigned int n_areas);
void PC98_GetCtrlVFuncKeyEscape(size_t &len,unsigned char buf[16],const unsigned int i);

ShiftJISDecoder con_sjis;

uint16_t last_int16_code = 0;

static size_t dev_con_pos=0,dev_con_max=0;
static unsigned char dev_con_readbuf[64];
static bool pc98_column_over;

/* PC-98: after scrolling up, IO.SYS waits in a "nop; loop" loop of 0060:011Fh rounds: 1 normally,
 * E000h with slow scrolling (Ctrl+F9, 0060:0118h). set_speed: the scroll-up routine sets 011Fh first;
 * deleting lines (ESC [ M) uses the value left by the last scroll. The wait is counted as two
 * instructions (cycles) per round at the current CPU speed. */
static void PC98_ScrollDelay(const bool set_speed,const unsigned int times=1) {
    if (!IS_PC98_ARCH) return;
    if (set_speed) real_writew(0x60,0x11F,(real_readb(0x60,0x118) != 0) ? 0xE000 : 0x0001);

    const unsigned int rounds = real_readw(0x60,0x11F);
    if (rounds <= 1 || CPU_CycleMax <= 0) return;

    const double ms = ((double)rounds * 2.0 * (double)times) / (double)CPU_CycleMax;
    const double start = PIC_FullIndex();
    while ((PIC_FullIndex() - start) < ms) CALLBACK_Idle();
}
extern bool CheckHat(uint8_t code);
extern bool isDBCSCP();
extern bool inshell;
#if defined(USE_TTF)
extern bool ttf_dosv;
#endif

uint8_t DefaultANSIAttr() {
	return IS_PC98_ARCH ? 0xE1 : 0x07;
}

class device_CON : public DOS_Device {
public:
	device_CON();
	bool Read(uint8_t * data,uint16_t * size) override;
	bool Write(const uint8_t * data,uint16_t * size) override;
	bool Seek(uint32_t * pos,uint32_t type) override;
	bool Close() override;
	uint8_t GetAnsiAttr(void) {
		return ansi.attr;
	}
	void SetAnsiAttr(uint8_t attr) {
		ansi.attr = attr;
	}
	uint16_t GetInformation(void) override;
	void SetInformation(uint16_t info) override {
		binary = info & DeviceInfoFlags::Binary;
	}
	bool ReadFromControlChannel(PhysPt bufptr,uint16_t size,uint16_t * retcode) override { (void)bufptr; (void)size; (void)retcode; return false; }
	bool WriteToControlChannel(PhysPt bufptr,uint16_t size,uint16_t * retcode) override { (void)bufptr; (void)size; (void)retcode; return false; }
    bool ANSI_SYS_installed();
	bool PeekKey(uint8_t &chr);
	void ClearKeyMap() {
		key_map.clear();
	}
	void SetKeyMap(uint16_t src, uint16_t dst) {
		struct key_change key;
		key.src = src;
		key.dst = dst;
		key_map.push_back(key);
	}
private:
	void ClearAnsi(void);
	void Output(uint8_t chr);
	uint8_t readcache;
	uint8_t pc98_kcode_first = 0;       // kanji code input mode: the first byte of the JIS code
	bool lasthat;
	struct ansi { /* should create a constructor, which would fill them with the appropriate values */
        bool installed;     // ANSI.SYS is installed (and therefore escapes are handled)
		bool esc;
		bool sci;
        bool equcurp;       // ????? ESC = Y X      cursor pos    (not sure if PC-98 specific or general to DOS ANSI.SYS)
        bool pc98rab;       // PC-98 ESC [ > ...    (right angle bracket) I will rename this variable if MS-DOS ANSI.SYS also supports this sequence
        bool pc98rparen;    // PC-98 ESC ) ...
        bool pc98lparen;    // PC-98 ESC ( ...      (one more character, ignored)
        uint8_t pc98prefix; // PC-98 ESC [ prefix character '>', '?' or '='
        uint8_t pc98bytes;  // PC-98 bytes after ESC [ (IO.SYS 0060:0128h ends the sequence when it wraps)
        bool pc98quote;     // PC-98 inside a quoted string (IO.SYS 0060:012Ah = FFh)
        uint8_t pc98under;  // PC-98 parameter slots the IO.SYS pointer is below the first one (after quotes)
		bool enabled;
		uint8_t attr;         // machine-specific
		uint16_t data[NUMBER_ANSI_DATA]; // words on PC-98 like IO.SYS, bytes on IBM PC
		uint8_t numberofarg;
		uint16_t nrows;
		uint16_t ncols;
		uint8_t savecol;
		uint8_t saverow;
		bool warned;
		bool key;
	} ansi;
	uint16_t binary;

	struct key_change {
		uint16_t	src;
		uint16_t	dst;
	};
	std::vector<struct key_change> key_map;

    // ESC M
    void ESC_M(void) {
        LineFeedRev();
        ClearAnsi();
    }

    // ESC D
    void ESC_D(void) {
        LineFeed();
        ClearAnsi();
    }

    // ESC E
    void ESC_E(void) {
        if (IS_PC98_ARCH) { /* carriage return, then line feed */
            uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
            Real_INT10_SetCursorPos(CURSOR_POS_ROW(page),0,page);
            LineFeed();
        }
        else {
            Real_INT10_TeletypeOutputAttr('\n',ansi.attr,ansi.enabled);
        }
        ClearAnsi();
    }

    /* PC-98 control code 0Ch: cursor right, to the start of the next line (scrolling at the
     * bottom of the scroll range) from the last column */
    void PC98_CursorRight(void) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        uint8_t col=CURSOR_POS_COL(page);
        uint8_t row=CURSOR_POS_ROW(page);

        if (pc98_column_over || (col+1u) >= ansi.ncols) {
            pc98_column_over = false;
            Real_INT10_SetCursorPos(row,0,page);
            LineFeed();
        }
        else {
            Real_INT10_SetCursorPos(row,col+1,page);
        }
    }

    /* PC-98 ESC [ ... m. Every parameter adds bits to a new attribute that starts out visible:
     * 1 sets all color bits (white), 2 the bit 4 attribute, 4 underline, 5 blink, 7 reverse,
     * 8 and 16 make the text secret. The colors 17-23, 30-37 and 40-47 replace the color bits,
     * and so do 24-29, 38 and 39 (with no color); 40-47 also set reverse. 0 adds nothing.
     * Without color bits the color of the erase attribute (0060:0114h) is used, except after
     * 30 or 40 (black). Parameters from 48 on are ignored. */
    void PC98_SGR(void) {
        static const uint8_t alt_color[7] = { 1/*red*/, 4/*blue*/, 5/*magenta*/, 2/*green*/, 3/*yellow*/, 6/*cyan*/, 7/*white*/ };
        uint8_t a = 0x01,mask = 0xFF;

        /* no parameters at all when the IO.SYS pointer is below the first slot (after a quote) */
        for (unsigned int i=0;ansi.pc98under == 0 && i <= ansi.numberofarg && i < NUMBER_ANSI_DATA;i++) {
            const unsigned int v = ansi.data[i];
            unsigned int color = 0;
            uint8_t bits = 0;

            if (v >= 48) continue;

            if (v >= 17 && v <= 23) color = alt_color[v - 17];
            else if (v >= 30 && v <= 37) color = v - 30;
            else if (v >= 40 && v <= 47) color = v - 40;
            /* ANSI color order (bit 0 red, 1 green, 2 blue) to PC-98 attribute bits (G R B) */
            const uint8_t grb = ((color & 1) ? 0x40 : 0x00) | ((color & 2) ? 0x80 : 0x00) | ((color & 4) ? 0x20 : 0x00);

            switch (v) {
                case 1: bits = 0xE0; break;
                case 2: bits = 0x10; break;
                case 4: bits = 0x08; break;
                case 5: bits = 0x02; break;
                case 7: bits = 0x04; break;
                case 8: case 16: a &= 0xFE; break;
                default:
                    if ((v >= 17 && v <= 23) || (v >= 30 && v <= 37)) bits = grb;
                    else if (v >= 40 && v <= 47) bits = grb | 0x04;
                    break;
            }
            if (v == 30 || v == 40) mask = 0x1F;
            if (v > 16) a &= 0x1F;
            a |= bits;
        }
        if ((a & 0xE0) == 0) a = (a | (real_readb(0x60,0x114) & 0xFE)) & mask;

        ansi.attr = a;
        real_writeb(0x60,0x11D,a);
        real_writew(0x60,0x13C,a);
    }

    /* PC-98 ESC [ > 3 h (20 lines) and ESC [ > 3 l (25 lines). IO.SYS sets the line mode with
     * INT 18h AH=0Bh/0Ah, shows or hides the cursor again as 0060:011Bh says (AH=11h/12h),
     * clears the screen, redraws the function key row and homes the cursor. */
    void PC98_SetConsoleLines(const bool twenty) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        const uint16_t oldax=reg_ax;

        real_writeb(0x60,0x113,twenty ? 0x00 : 0x01);
        reg_ah=0x0B;
        CALLBACK_RunRealInt(0x18);
        reg_al=(reg_al & 0x7E) | (twenty ? 0x01 : 0x00);
        reg_ah=0x0A;
        CALLBACK_RunRealInt(0x18);
        reg_ah=(real_readb(0x60,0x11B) != 0) ? 0x11 : 0x12;
        CALLBACK_RunRealInt(0x18);
        reg_ax=oldax;

        const uint8_t erase_attr = real_readb(0x60,0x114);
        for (unsigned int i=0;i < 80u*25u;i++) {
            mem_writew(0xA0000+(i*2u),0x0020);
            mem_writeb(0xA2000+(i*2u),erase_attr);
        }
        update_pc98_function_row(pc98_function_row_mode,true);
        ansi.nrows = real_readb(0x60,0x112)+1;
        Real_INT10_SetCursorPos(0,0,page);
    }

    /* PC-98 kanji code input mode (Ctrl+XFER/NFER, 0060:0106h = FFh). IO.SYS shows a label line
     * from the hidden text VRAM line at A000:1F00h in place of the bottom line, using two display
     * areas (INT 18h AH=0Fh), then takes four hexadecimal digits as a JIS code. 0060:00B8h counts
     * the digits (1 = none yet), 0060:00B9h is 2 when the screen is shown one line higher. */
    void PC98_KanjiCodeDisplay(const bool on) {
        const bool hires = (real_readb(0x60,0x37) & 0x08) != 0;
        const unsigned int lines25 = real_readb(0x60,0x113) & 1u;
        uint16_t areas[4];

        if (on) {
            static const uint16_t rows_on[2][2] = { { 19, 24 }, { 24, 30 } }; /* [hires][25 lines] */
            uint8_t page = real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
            uint8_t shift = 0;

            /* without the function key row the bottom line would be covered: keep the cursor line visible */
            if (real_readb(0x60,0x111) == 0 && CURSOR_POS_ROW(page) >= real_readb(0x60,0x112)) shift = 2;
            real_writeb(0x60,0xB9,shift);
            areas[0] = shift ? 0xA0 : 0x00;
            areas[1] = rows_on[hires][lines25];
        }
        else {
            static const uint16_t rows_off[2][2] = { { 25, 25 }, { 24, 30 } };
            real_writeb(0x60,0xB9,0);
            areas[0] = 0x00;
            areas[1] = rows_off[hires][lines25];
        }
        areas[2] = on ? 0x1F00 : (lines25 ? 0x12C0 : 0x0F00);
        areas[3] = 1;
        PC98_SetTextDisplayAreas(0,2,areas,2);
    }

    /* PC-98 25-line spaced text mode (640x480, ESC [ ? 3 h/l, INT DCh CL=14h AX=10h/11h). IO.SYS
     * offers it when 0000:045Ch bit 6 is set (or 0060:05DAh bit 6 on machines with the PC-H98 attribute
     * modes, not emulated). It keeps "off" in 0060:05D8h bit 0; that address is inside DOSBox-X's DOS
     * data, so the flag lives here. */
    static bool PC98_SpacedTextAvailable(void) {
        return (mem_readb(0x45C) & 0x40) != 0;
    }

    static bool PC98_SpacedTextActive(void) { /* INT 18h AH=31h: BH bits 4-5 = 11b for 640x480 */
        const uint16_t oldax=reg_ax,oldbx=reg_bx;
        reg_ah=0x31;
        CALLBACK_RunRealInt(0x18);
        const bool r = (reg_bh & 0x30) == 0x30;
        reg_ax=oldax; reg_bx=oldbx;
        return r;
    }

    void PC98_SpacedTextMode(const bool on) {
        const uint16_t oldax=reg_ax,oldbx=reg_bx;
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);

        reg_ah=0x31;
        CALLBACK_RunRealInt(0x18);
        if (on) {
            if ((reg_bh & 0x30) == 0x30) { /* already on */
                pc98_spaced_text_off = false;
                reg_ax=oldax; reg_bx=oldbx;
                return;
            }
            /* back to 25 normal lines first, then 640x480 at 31KHz */
            const uint8_t al = reg_al;
            PC98_SetConsoleLines(false);
            reg_al=al | 0x0C;
            reg_bh=0x31;
        }
        else {
            if (!(reg_al & 0x04) && !(reg_bh & 0x1E)) { /* already off */
                pc98_spaced_text_off = true;
                reg_ax=oldax; reg_bx=oldbx;
                return;
            }
            reg_al=reg_al & ~0x04u;
            reg_bh=0x01;
        }
        reg_ah=0x30;
        CALLBACK_RunRealInt(0x18);

        /* text display on, the cursor as 0060:011Bh says, clear the screen and reset the attribute */
        reg_ah=0x0C;
        CALLBACK_RunRealInt(0x18);
        if (real_readb(0x60,0x11B) == 0x01) {
            reg_ah=0x11;
            CALLBACK_RunRealInt(0x18);
        }
        reg_ax=oldax; reg_bx=oldbx;

        update_pc98_function_row(pc98_function_row_mode,true);
        INT10_ScrollWindow(0,0,255,255,0,ansi.attr,page);
        Real_INT10_SetCursorPos(0,0,page);
        ansi.attr = real_readb(0x60,0x114);
        real_writeb(0x60,0x11D,ansi.attr);
        real_writew(0x60,0x13C,real_readw(0x60,0x13E));

        /* check the result; if the mode is not 640x480, IO.SYS sets up 25 normal lines again */
        pc98_spaced_text_off = !PC98_SpacedTextActive();
        if (pc98_spaced_text_off) PC98_SetConsoleLines(false);
    }

public:
    bool pc98_spaced_text_off = true;

    // INT DCh CL=14h AX=10h/11h/8010h
    void INTDC_CL14h(void) {
        if (!PC98_SpacedTextAvailable()) return;
        if (reg_ax == 0x10) PC98_SpacedTextMode(true);
        else if (reg_ax == 0x11) PC98_SpacedTextMode(false);
        else if (reg_ax == 0x8010) reg_ax = PC98_SpacedTextActive() ? 0 : 1;
    }
private:

    void PC98_KanjiCodeModeOn(void) {
        /* the label: two blanks, then "[16 shin]" (hexadecimal) in JIS codes; 2921h-2B7Eh are half-width */
        static const uint16_t label[] = { 0x0000, 0x0000, 0x214C, 0x2931, 0x2936, 0x3F4A, 0x214D };
        unsigned int cell = 0;

        real_writeb(0x60,0x106,0xFF);
        real_writew(0x60,0x10A,0x0958); /* IO.SYS input handler offset */
        real_writeb(0x60,0xB8,0x01);
        for (unsigned int i=0;i < 80;i++) {
            mem_writew(0xA1F00+(i*2u),0x0020);
            mem_writew(0xA3F00+(i*2u),0x00C1);
        }
        for (const uint16_t jis : label) {
            const uint8_t lo = (uint8_t)((jis >> 8) - 0x20);
            const uint8_t hi = (uint8_t)(jis & 0xFF);

            if (jis == 0x0000) {
                mem_writew(0xA1F00+(cell++*2u),0x0020);
            }
            else if (jis >= 0x2921 && jis <= 0x2B7E) {
                mem_writew(0xA1F00+(cell++*2u),(uint16_t)(lo | (hi << 8)));
            }
            else { /* full width: left and right half */
                mem_writew(0xA1F00+(cell++*2u),(uint16_t)(lo | (hi << 8)));
                mem_writew(0xA1F00+(cell++*2u),(uint16_t)((lo | 0x80) | (hi << 8)));
            }
        }
        PC98_KanjiCodeDisplay(true);
    }

    void PC98_KanjiCodeModeOff(void) {
        real_writeb(0x60,0x106,0x00);
        real_writeb(0x60,0xB8,0x01);
        PC98_KanjiCodeDisplay(false);
    }

    /* PC-98 special input modes (0060:0106h): 01h/02h Ctrl+F5 hexadecimal input, FFh kanji code input.
     * Returns -1 if the character is not handled here, 0 if it was consumed, 1 if it produced input in
     * dev_con_readbuf. GetInformation() calls this too, so that it never reports a key that is consumed. */
    int PC98_SpecialInputKey(const uint8_t c) {
        const uint8_t mode = real_readb(0x60,0x106);
        unsigned int digit;

        if (c == 3) return -1; /* Ctrl+C is handled before these modes */
        if (mode == 0xFF) {
            if (c < 0x20) return -1; /* control codes are typed as usual */
        }
        else if (mode != 0x01 && mode != 0x02) {
            return -1;
        }

        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10u;
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10u;
        else digit = 0x100;

        if (mode != 0xFF) {
            /* hexadecimal input: 0060:0106h counts the digits, 0060:0109h holds the first.
             * Two digits type one byte. Any other key beeps, ends the mode and is typed as is. */
            if (digit == 0x100) {
                Real_INT10_TeletypeOutputAttr(7,ansi.attr,true);
                real_writeb(0x60,0x106,0x00);
                dev_con_readbuf[0] = c;
            }
            else if (mode == 0x01) {
                real_writeb(0x60,0x109,(uint8_t)(digit << 4u));
                real_writeb(0x60,0x106,0x02);
                return 0;
            }
            else {
                dev_con_readbuf[0] = real_readb(0x60,0x109) | (uint8_t)digit;
                real_writeb(0x60,0x106,0x00);
            }
            dev_con_pos = 0;
            dev_con_max = 1;
            return 1;
        }

        /* kanji code input: four hexadecimal digits give a JIS code, typed as Shift-JIS.
         * A first byte of 00h selects the half-width characters (21h-DFh in rows 29h/2Ah).
         * Wrong digits or codes beep and start over. 0060:00B8h is 1 + the digits so far. */
        const uint8_t n = real_readb(0x60,0xB8);

        if (digit == 0x100) {
            Real_INT10_TeletypeOutputAttr(7,ansi.attr,true);
            real_writeb(0x60,0xB8,0x01);
            return 0;
        }
        if (n & 1) { /* first digit of a byte */
            real_writeb(0x60,0x109,(uint8_t)(digit << 4u));
            real_writeb(0x60,0xB8,n + 1);
            return 0;
        }

        const uint8_t b = real_readb(0x60,0x109) | (uint8_t)digit;
        if (n < 4) {
            pc98_kcode_first = b;
            real_writeb(0x60,0xB8,n + 1);
            return 0;
        }

        uint8_t j1 = pc98_kcode_first,j2 = b;
        if (j1 == 0x00) {
            if (j2 < 0xA1) j1 = 0x29;
            else if (j2 < 0xE0) { j1 = 0x2A; j2 -= 0x80; }
            else j1 = 0xFF;
        }
        if (j1 < 0x21 || j1 > 0x7E || j2 < 0x21 || j2 > 0x7E) {
            Real_INT10_TeletypeOutputAttr(7,ansi.attr,true);
            real_writeb(0x60,0xB8,0x01);
            return 0;
        }

        /* JIS to Shift-JIS */
        dev_con_readbuf[0] = (uint8_t)(((j1 + 1u) >> 1u) + ((j1 <= 0x5E) ? 0x70u : 0xB0u));
        if (j1 & 1) dev_con_readbuf[1] = (uint8_t)(j2 + ((j2 >= 0x60) ? 0x20u : 0x1Fu));
        else dev_con_readbuf[1] = (uint8_t)(j2 + 0x7Eu);
        dev_con_pos = 0;
        dev_con_max = 2;
        PC98_KanjiCodeModeOff();
        return 1;
    }

    // ESC [ A
    void ESC_BRACKET_A(void) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        unsigned int tempdata;
        uint8_t col,row;

        col=CURSOR_POS_COL(page) ;
        row=CURSOR_POS_ROW(page) ;
        tempdata = (ansi.data[0]? ansi.data[0] : 1);
        if(tempdata > row) { row=0; } 
        else { row-=tempdata;}
        Real_INT10_SetCursorPos(row,col,page);
        ClearAnsi();
    }

    // ESC [ B
    void ESC_BRACKET_B(void) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        unsigned int tempdata;
        uint8_t col,row;

        col=CURSOR_POS_COL(page) ;
        row=CURSOR_POS_ROW(page) ;
        if (!IS_PC98_ARCH)
            ansi.nrows = IS_EGAVGA_ARCH ? (real_readb(BIOSMEM_SEG,BIOSMEM_NB_ROWS) + 1) : 25;
        tempdata = (ansi.data[0]? ansi.data[0] : 1);
        if(tempdata + static_cast<Bitu>(row) >= ansi.nrows)
        { row = ansi.nrows - 1;}
        else	{ row += tempdata; }
        Real_INT10_SetCursorPos(row,col,page);
        ClearAnsi();
    }

    // ESC [ C
    void ESC_BRACKET_C(void) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        unsigned int tempdata;
        uint8_t col,row;

        col=CURSOR_POS_COL(page);
        row=CURSOR_POS_ROW(page);
        if (IS_PC98_ARCH && pc98_column_over) { /* past the last column (IO.SYS column 80): no change */
            ClearAnsi();
            return;
        }
        if (!IS_PC98_ARCH)
            ansi.ncols = real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
        tempdata=(ansi.data[0]? ansi.data[0] : 1);
        if(tempdata + static_cast<Bitu>(col) >= ansi.ncols) 
        { col = ansi.ncols - 1;} 
        else	{ col += tempdata;}
        Real_INT10_SetCursorPos(row,col,page);
        ClearAnsi();
    }

    // ESC [ D
    void ESC_BRACKET_D(void) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        unsigned int tempdata;
        uint8_t col,row;

        col=CURSOR_POS_COL(page);
        row=CURSOR_POS_ROW(page);
        if (IS_PC98_ARCH && pc98_column_over) { /* past the last column: IO.SYS counts from column 80 */
            pc98_column_over = false;
            col = 80;
        }
        tempdata=(ansi.data[0]? ansi.data[0] : 1);
        if(tempdata > col) {col = 0;}
        else { col -= tempdata;}
        Real_INT10_SetCursorPos(row,col,page);
        ClearAnsi();
    }

    // ESC [ J
    void ESC_BRACKET_J() {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        if(IS_PC98_ARCH) {
            uint8_t col = CURSOR_POS_COL(page);
            uint8_t row = CURSOR_POS_ROW(page);
            if(ansi.data[0] == 0) {
                INT10_ScrollWindow(row, col, row, (uint8_t)ansi.ncols, 0, ansi.attr, page);
                INT10_ScrollWindow(row + 1, 0, (uint8_t)ansi.nrows, (uint8_t)ansi.ncols, 0, ansi.attr, page);
            } else if(ansi.data[0] == 1) {
                INT10_ScrollWindow(0, 0, row - 1, (uint8_t)ansi.ncols, 0, ansi.attr, page);
                INT10_ScrollWindow(row, 0, row, col, 0, ansi.attr, page);
            } else if(ansi.data[0] == 2) {
                INT10_ScrollWindow(0, 0, (uint8_t)ansi.nrows, (uint8_t)ansi.ncols, 0, ansi.attr,page);
                Real_INT10_SetCursorPos(0, 0, page);
            }
            ClearAnsi();
        } else {
            if(ansi.data[0]==0) ansi.data[0]=2;
            if(ansi.data[0]!=2) {/* every version behaves like type 2 */
                LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: esc[%dJ called : not supported handling as 2",ansi.data[0]);
            }
            INT10_ScrollWindow(0,0,255,255,0,ansi.attr,page);
            ClearAnsi();
            Real_INT10_SetCursorPos(0,0,page);
        }
    }

    // ESC [ K
    void ESC_BRACKET_K() {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        uint8_t col = CURSOR_POS_COL(page);
        uint8_t row = CURSOR_POS_ROW(page);
        if(IS_PC98_ARCH) {
            if(ansi.data[0] == 0) {
                INT10_WriteChar(' ', ansi.attr, page, ansi.ncols - col, true);
            } else if(ansi.data[0] == 1) {
                Real_INT10_SetCursorPos(row, 0, page);
                INT10_WriteChar(' ', ansi.attr, page, col + 1, true);
            } else if(ansi.data[0] == 2) {
                Real_INT10_SetCursorPos(row, 0, page);
                INT10_WriteChar(' ', ansi.attr, page, ansi.ncols, true);
            }
        } else {
            ansi.ncols = real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
            INT10_WriteChar(' ',ansi.attr,page,ansi.ncols-col,true);
        }
        Real_INT10_SetCursorPos(row,col,page);
        ClearAnsi();
    }

    // ESC [ L
    void ESC_BRACKET_L() {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        uint8_t row = CURSOR_POS_ROW(page);
        if(!IS_PC98_ARCH) {
            ansi.ncols = real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
            ansi.nrows = IS_EGAVGA_ARCH ? (real_readb(BIOSMEM_SEG,BIOSMEM_NB_ROWS) + 1) : 25;
        }
        if (IS_PC98_ARCH) { /* the count is a word: more lines than the screen has clear the rest */
            const unsigned int lines = std::min<unsigned int>(ansi.data[0] ? ansi.data[0] : 1u,ansi.nrows);
            INT10_ScrollWindow(row,0,ansi.nrows-1,ansi.ncols-1,(int8_t)lines,ansi.attr,0xFF);
        }
        else
            INT10_ScrollWindow(row,0,ansi.nrows-1,ansi.ncols-1,ansi.data[0]? ansi.data[0] : 1,ansi.attr,0xFF);
        ClearAnsi();
        Real_INT10_SetCursorPos(row, 0, page);
    }

    // ESC [ M
    void ESC_BRACKET_M() {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        uint8_t row = CURSOR_POS_ROW(page);
        if(!IS_PC98_ARCH) {
            ansi.ncols = real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
            ansi.nrows = IS_EGAVGA_ARCH ? (real_readb(BIOSMEM_SEG,BIOSMEM_NB_ROWS) + 1) : 25;
        }
        if (IS_PC98_ARCH) { /* the count is a word: more lines than the screen has clear the rest */
            const unsigned int lines = std::min<unsigned int>(ansi.data[0] ? ansi.data[0] : 1u,ansi.nrows);
            INT10_ScrollWindow(row,0,ansi.nrows-1,ansi.ncols-1,-(int8_t)lines,ansi.attr,0xFF);
            PC98_ScrollDelay(false,lines);
        }
        else
            INT10_ScrollWindow(row,0,ansi.nrows-1,ansi.ncols-1,ansi.data[0]? -ansi.data[0] : -1,ansi.attr,0xFF);
        ClearAnsi();
        Real_INT10_SetCursorPos(row, 0, page);
    }

    // ESC = Y X
    void ESC_EQU_cursor_pos(void) {
        uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);

        /* This is what the PC-98 ANSI driver does */
        if(ansi.data[0] >= 0x20) ansi.data[0] -= 0x20;
        else ansi.data[0] = 0;
        if(ansi.data[1] >= 0x20) ansi.data[1] -= 0x20;
        else ansi.data[1] = 0;

        if (!IS_PC98_ARCH) {
            ansi.ncols = real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
            ansi.nrows = IS_EGAVGA_ARCH ? (real_readb(BIOSMEM_SEG,BIOSMEM_NB_ROWS) + 1) : 25;
        }
        /* Turn them into positions that are on the screen */
        if(ansi.data[0] >= ansi.nrows) ansi.data[0] = (uint8_t)ansi.nrows - 1;
        if(ansi.data[1] >= ansi.ncols) ansi.data[1] = (uint8_t)ansi.ncols - 1;
        Real_INT10_SetCursorPos(ansi.data[0],ansi.data[1],page);
        pc98_column_over = false;

        ClearAnsi();
    }

	static void Real_INT10_SetCursorPos(uint8_t row,uint8_t col,uint8_t page) {
		uint16_t		oldax,oldbx,olddx;

		oldax=reg_ax;
		oldbx=reg_bx;
		olddx=reg_dx;

		reg_ah=0x2;
		reg_dh=row;
		reg_dl=col;
		reg_bh=page;

        /* FIXME: PC-98 emulation should eventually use CONIO emulation that
         *        better emulates the actual platform. The purpose of this
         *        hack is to allow our code to call into INT 10h without
         *        setting up an INT 10h vector */
        if (IS_PC98_ARCH) {
            INT10_Handler();
            if(pc98_column_over && CURSOR_POS_COL(page) != 80 - 1) pc98_column_over = false;
        } else
            CALLBACK_RunRealInt(0x10);

		reg_ax=oldax;
		reg_bx=oldbx;
		reg_dx=olddx;
	}

    /* Common function to turn specific scan codes into ANSI codes.
     * This is a separate function so that both Read() and GetInformation() can use it.
     * GetInformation needs to handle the scan code on entry in order to correctly
     * assert whether Read() will return data or not. Some scan codes are ignored by
     * the CON driver, therefore even though the BIOS says there is key data, Read()
     * will not return anything and will block. */
    bool CommonPC98ExtScanConversionToReadBuf(unsigned char code) {
        size_t esclen;

        switch (code) {
            case 0x36: // ROLL UP
            case 0x37: // ROLL DOWN
            case 0x38: // INS
            case 0x39: // DEL
            case 0x3A: // UP ARROW
            case 0x3B: // LEFT ARROW
            case 0x3C: // RIGHT ARROW
            case 0x3D: // DOWN ARROW
            case 0x3E: // HOME/CLR
            case 0x3F: // HELP
                PC98_GetEditorKeyEscape(/*&*/esclen,dev_con_readbuf,code); dev_con_pos=0; dev_con_max=esclen;
                return (dev_con_max != 0)?true:false;
            case 0xAE: // SHIFT+HOME/CLR (last entry of the editor key table)
                PC98_GetEditorKeyEscape(/*&*/esclen,dev_con_readbuf,0x40); dev_con_pos=0; dev_con_max=esclen;
                return (dev_con_max != 0)?true:false;
            case 0x52: // VF1
            case 0x53: // VF2
            case 0x54: // VF3
            case 0x55: // VF4
            case 0x56: // VF5
                PC98_GetVFuncKeyEscape(/*&*/esclen,dev_con_readbuf,code+1u-0x52u); dev_con_pos=0; dev_con_max=esclen;
                return (dev_con_max != 0)?true:false;
            case 0x62: // F1
            case 0x63: // F2
            case 0x64: // F3
            case 0x65: // F4
            case 0x66: // F5
            case 0x67: // F6
            case 0x68: // F7
            case 0x69: // F8
            case 0x6A: // F9
            case 0x6B: // F10
                PC98_GetFuncKeyEscape(/*&*/esclen,dev_con_readbuf,code+1u-0x62u); dev_con_pos=0; dev_con_max=esclen;
                return (dev_con_max != 0)?true:false;
            case 0x82: // Shift+F1
            case 0x83: // Shift+F2
            case 0x84: // Shift+F3
            case 0x85: // Shift+F4
            case 0x86: // Shift+F5
            case 0x87: // Shift+F6
            case 0x88: // Shift+F7
            case 0x89: // Shift+F8
            case 0x8A: // Shift+F9
            case 0x8B: // Shift+F10
                PC98_GetShiftFuncKeyEscape(/*&*/esclen,dev_con_readbuf,code+1u-0x82u); dev_con_pos=0; dev_con_max=esclen;
                return (dev_con_max != 0)?true:false;
            case 0x92: // Control+F1
            case 0x93: // Control+F2
            case 0x94: // Control+F3
            case 0x95: // Control+F4
            case 0x96: // Control+F5
            case 0x97: // Control+F6
            case 0x98: // Control+F7
            case 0x99: // Control+F8
            case 0x9A: // Control+F9
            case 0x9B: // Control+F10
                if (inhibited_ControlFn()) {
                    PC98_GetCtrlFuncKeyEscape(/*&*/esclen,dev_con_readbuf,code+1u-0x92u); dev_con_pos=0; dev_con_max=esclen;
                    return (dev_con_max != 0)?true:false;
                }
                else if (real_readb(0x60,0x106) == 0xFF) {
                    /* IO.SYS ignores these in the kanji code input mode */
                }
                else if (code == 0x95) {// CTRL+F4   Toggle kanji/graph mode     HANDLED INTERNALLY, NEVER RETURNED TO CONSOLE
                    void pc98_toggle_char_mode(void);
                    pc98_toggle_char_mode();
                }
                else if (code == 0x96) {// CTRL+F5   Hexadecimal input           HANDLED INTERNALLY, NEVER RETURNED TO CONSOLE
                    /* the next two hexadecimal digits typed become one input byte (see Read) */
                    real_writeb(0x60,0x106,0x01);
                    real_writew(0x60,0x10A,0x0714); /* IO.SYS input handler offset */
                }
                else if (code == 0x97) {// CTRL+F6   Toggle 20/25-line text      HANDLED INTERNALLY, NEVER RETURNED TO CONSOLE
                    /* the same as ESC [ > 3 h / l, the other way round from the current mode */
                    PC98_SetConsoleLines((real_readb(0x60,0x113) & 0x01) != 0);
                }
                else if (code == 0x98) {// CTRL+F7   Toggle function key row     HANDLED INTERNALLY, NEVER RETURNED TO CONSOLE
                    void pc98_function_row_user_toggle(void);
                    pc98_function_row_user_toggle();
                }
                else if (code == 0x99) {// CTRL+F8   Clear screen, home cursor   HANDLED INTERNALLY, NEVER RETURNED TO CONSOLE
                    uint8_t page = real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);

                    /* it also redraws the function key row */
                    update_pc98_function_row(pc98_function_row_mode,true);

                    INT10_ScrollWindow(0,0,255,255,0,ansi.attr,page);
                    Real_INT10_SetCursorPos(0,0,page);
                    ClearAnsi();
                }
                else if (code == 0x9A) {// CTRL+F9   Toggle the scroll mode      HANDLED INTERNALLY, NEVER RETURNED TO CONSOLE
                    /* slow scrolling when 0060:0118h is set (see PC98_ScrollDelay) */
                    real_writeb(0x60,0x118,real_readb(0x60,0x118) ^ 0x01);
                }
                break;

            case 0xB1: // Control+NFER
            case 0xB5: // Control+XFER
                /* With INT DCh CL=0Fh AX=2 (0060:010Ch bit 1) the key types its string (INT DCh key 0039h).
                 * Otherwise it switches the kanji code input mode on and off; in graph mode or with
                 * kana lock (0000:053Ah bit 2) it beeps instead. */
                if (real_readb(0x60,0x10C) & 0x02) {
                    PC98_GetCtrlXferKeyEscape(/*&*/esclen,dev_con_readbuf); dev_con_pos=0; dev_con_max=esclen;
                    return (dev_con_max != 0)?true:false;
                }
                if (real_readb(0x60,0x8A) == 0 || (mem_readb(0x53A) & 0x04))
                    Real_INT10_TeletypeOutputAttr(7,ansi.attr,true);
                else if (real_readb(0x60,0x106) == 0xFF)
                    PC98_KanjiCodeModeOff();
                else
                    PC98_KanjiCodeModeOn();
                break;

            case 0xC2: // VF1
            case 0xC3: // VF2
            case 0xC4: // VF3
            case 0xC5: // VF4
            case 0xC6: // VF5
                PC98_GetShiftVFuncKeyEscape(/*&*/esclen,dev_con_readbuf,code+1u-0xC2u); dev_con_pos=0; dev_con_max=esclen;
                return (dev_con_max != 0)?true:false;

            case 0xD2: // VF1
            case 0xD3: // VF2
            case 0xD4: // VF3
            case 0xD5: // VF4
            case 0xD6: // VF5
                if (inhibited_ControlFn()) {
                    PC98_GetCtrlVFuncKeyEscape(/*&*/esclen,dev_con_readbuf,code+1u-0xD2u); dev_con_pos=0; dev_con_max=esclen;
                    return (dev_con_max != 0)?true:false;
                }
                break;
#if 0
                // ROLL UP  --          --          --
                // POLL DOWN--          --          --
                // COPY     --          --          --
                // HOME/CLR 0x1A        0x1E        --
                // HELP     --          --          --
#endif
        }

        return false;
    }

	static void Real_INT10_TeletypeOutput(uint8_t xChar,uint8_t xAttr) {
        if (IS_PC98_ARCH && (real_readb(0x60, 0x8A) == 1)) {
            if (con_sjis.take(xChar)) {
                BIOS_NCOLS;
                uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
                uint8_t cur_row=CURSOR_POS_ROW(page);
                uint8_t cur_col=CURSOR_POS_COL(page);
                unsigned char cw = con_sjis.doublewide ? 2 : 1;

                /* FIXME: I'm not sure what NEC's ANSI driver does if a doublewide character is printed at column 79 */
                if ((cur_col+cw) > ncols) {
                    cur_col = (uint8_t)ncols;
                    AdjustCursorPosition(cur_col,cur_row);
                }

                /* JIS conversion to WORD value appropriate for text RAM */
                if (con_sjis.b2 != 0) con_sjis.b1 -= 0x20;

                INT10_WriteChar((con_sjis.b2 << 8) + con_sjis.b1,xAttr,0,1,true);

                cur_col += cw;
                AdjustCursorPosition(cur_col,cur_row);
                Real_INT10_SetCursorPos(cur_row,cur_col,page);	
            }
        }
        else {
            uint16_t oldax,oldbx;
            oldax=reg_ax;
            oldbx=reg_bx;

            reg_ah=0xE;
            reg_al=xChar;
            reg_bl=xAttr;

            CALLBACK_RunRealInt(0x10);

            reg_ax=oldax;
            reg_bx=oldbx;
        }
	}


	static void Real_WriteChar(uint8_t cur_col,uint8_t cur_row,
					uint8_t page,uint8_t chr,uint8_t attr,uint8_t useattr) {
		//Cursor position
		Real_INT10_SetCursorPos(cur_row,cur_col,page);

		//Write the character
		uint16_t		oldax,oldbx,oldcx;
		oldax=reg_ax;
		oldbx=reg_bx;
		oldcx=reg_cx;

		reg_al=chr;
		reg_bl=attr;
		reg_bh=page;
		reg_cx=1;
		if(useattr)
				reg_ah=0x9;
		else	reg_ah=0x0A;

        /* FIXME: PC-98 emulation should eventually use CONIO emulation that
         *        better emulates the actual platform. The purpose of this
         *        hack is to allow our code to call into INT 10h without
         *        setting up an INT 10h vector */
        if (IS_PC98_ARCH)
            INT10_Handler();
        else
            CALLBACK_RunRealInt(0x10);

		reg_ax=oldax;
		reg_bx=oldbx;
		reg_cx=oldcx;
	}//static void Real_WriteChar(cur_col,cur_row,page,chr,attr,useattr)

    static void LineFeedRev(void) { // ESC M
		BIOS_NCOLS;BIOS_NROWS;
		auto defattr = DefaultANSIAttr();
		uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
		uint8_t cur_row=CURSOR_POS_ROW(page);
		uint8_t cur_col=CURSOR_POS_COL(page);

		if(cur_row==0) 
		{
            INT10_ScrollWindow(0,0,(uint8_t)(nrows-1),(uint8_t)(ncols-1),1,defattr,0);
        }
        else {
            cur_row--;
        }

		Real_INT10_SetCursorPos(cur_row,cur_col,page);	
    }

    static void LineFeed(void) { // ESC D
		BIOS_NCOLS;BIOS_NROWS;
		auto defattr = DefaultANSIAttr();
		uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
		uint8_t cur_row=CURSOR_POS_ROW(page);
		uint8_t cur_col=CURSOR_POS_COL(page);

        if (cur_row < nrows) cur_row++;

		if(cur_row==nrows) 
		{
            INT10_ScrollWindow(0,0,(uint8_t)(nrows-1),(uint8_t)(ncols-1),-1,defattr,0);
            PC98_ScrollDelay(true);
            cur_row--;
		}

		Real_INT10_SetCursorPos(cur_row,cur_col,page);	
    }
	
	static void AdjustCursorPosition(uint8_t& cur_col,uint8_t& cur_row,const bool keep_column_over=false) {
		BIOS_NCOLS;BIOS_NROWS;
		auto defattr = DefaultANSIAttr();
		//Need a new line?
		if(cur_col==ncols) 
		{
            if (!IS_PC98_ARCH) {
				cur_col=0;
				cur_row++;
				Real_INT10_TeletypeOutput('\r',defattr);
			} else {
				if(!pc98_column_over) {
					pc98_column_over = true;
					cur_col--;
				}
			}
        } else if (!keep_column_over) pc98_column_over = false;
		
		//Reached the bottom?
		if(cur_row==nrows) 
		{
            if (IS_PC98_ARCH) {
		        INT10_ScrollWindow(0,0,(uint8_t)(nrows-1),(uint8_t)(ncols-1),-1,defattr,0);
		        PC98_ScrollDelay(true);
            }
            else
                Real_INT10_TeletypeOutput('\n',defattr);	//Scroll up

            cur_row--;
		}
	}


	void Real_INT10_TeletypeOutputAttr(uint8_t chr,uint8_t attr,bool useattr) {
		//TODO Check if this page thing is correct
		uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
//		BIOS_NCOLS;BIOS_NROWS;
		uint8_t cur_row=CURSOR_POS_ROW(page);
		uint8_t cur_col=CURSOR_POS_COL(page);
		bool keep_column_over=false;
		switch (chr) 
		{
		case 7: {
			if (IS_PC98_ARCH) {
				const unsigned int div = (unsigned int)PIT_TICK_RATE / (unsigned int)2000;
				// set timer (this should not be needed as the timer already is programmed 
				// with those values, but the speaker stays silent without it)
				IO_Write(0x77,0xb6);
				IO_Write(0x73,div&0xff);
				IO_Write(0x73,div>>8);
				// enable speaker
				IO_Write(0x35,IO_Read(0x35) & ~0x08);
				double start,dur = BeepDuration();
				start = PIC_FullIndex();
				while ((PIC_FullIndex() - start) < dur) CALLBACK_Idle();
				IO_Write(0x35,IO_Read(0x35) |  0x08);
			}
			else { /* Let INT 10h do it for us */
				uint16_t oldax,oldbx,oldcx;
				oldax=reg_ax;
				oldbx=reg_bx;
				oldcx=reg_cx;
				reg_al=7;
				reg_bh=0;
				reg_ah=0x0E;
				CALLBACK_RunRealInt(0x10);
				reg_ax=oldax;
				reg_bx=oldbx;
				reg_cx=oldcx;
			}
			break;
		}
		case 8:
			if (IS_PC98_ARCH && pc98_column_over)
				pc98_column_over = false; /* back from past the last column, where the cursor already is */
			else if(cur_col>0)
				cur_col--;
			else if (IS_PC98_ARCH && cur_row > 0) { /* PC-98: to the last column of the line above */
				BIOS_NCOLS;
				cur_row--;
				cur_col = (uint8_t)(ncols - 1);
			}
			break;
		case '\r':
			cur_col=0;
			break;
		case '\n':
			cur_row++;
			keep_column_over = IS_PC98_ARCH; /* IO.SYS only changes the row: past the last column stays so */
			break;
		case '\t':
			do {
				Real_INT10_TeletypeOutputAttr(' ',attr,useattr);
				cur_row=CURSOR_POS_ROW(page);
				cur_col=CURSOR_POS_COL(page);
			} while(cur_col%8);
			break;
		default:
			//* Draw the actual Character
            if (IS_PC98_ARCH && pc98_column_over && real_readb(0x60,0x117) != 0)
                return; /* line wrap off (ESC [ ? 7 l): characters past the last column are dropped */
            if (IS_PC98_ARCH && (real_readb(0x60, 0x8A) == 1)) {
                if (con_sjis.take(chr)) {
                    BIOS_NCOLS;
                    unsigned char cw = con_sjis.doublewide ? 2 : 1;

                    if(pc98_column_over || (cw == 2 && (cur_col+cw) > ncols)) {
                        BIOS_NROWS;
                        auto defattr = DefaultANSIAttr();
                        pc98_column_over = false;
                        cur_col=0;
                        cur_row++;
                        if(cur_row==nrows) {
                            INT10_ScrollWindow(0,0,(uint8_t)(nrows-1),(uint8_t)(ncols-1),-1,defattr,0);
                            PC98_ScrollDelay(true);
                            cur_row--;
                        }
                        Real_INT10_SetCursorPos(cur_row,cur_col,page);
                    }
                    /* JIS conversion to WORD value appropriate for text RAM */
                    if (con_sjis.b2 != 0) con_sjis.b1 -= 0x20;

                    INT10_WriteChar((con_sjis.b2 << 8) + con_sjis.b1,attr,0,1,true);

                    cur_col += cw;
                }
            }
            else {
                if (IS_PC98_ARCH && pc98_column_over) { /* past the last column: continue on the next line */
                    BIOS_NROWS;BIOS_NCOLS;
                    auto defattr = DefaultANSIAttr();
                    pc98_column_over = false;
                    cur_col=0;
                    cur_row++;
                    if(cur_row==nrows) {
                        INT10_ScrollWindow(0,0,(uint8_t)(nrows-1),(uint8_t)(ncols-1),-1,defattr,0);
                        PC98_ScrollDelay(true);
                        cur_row--;
                    }
                    Real_INT10_SetCursorPos(cur_row,cur_col,page);
                }
                Real_WriteChar(cur_col,cur_row,page,chr,attr,useattr);
                cur_col++;
            }
		}
		
		AdjustCursorPosition(cur_col,cur_row,keep_column_over);
		Real_INT10_SetCursorPos(cur_row,cur_col,page);	
	}//void Real_INT10_TeletypeOutputAttr(uint8_t chr,uint8_t attr,bool useattr) 
public:
    // INT DC interface: CL=0x10 AH=0x03
    void INTDC_CL10h_AH03h(uint16_t raw) {
        /* NTS: This emulates translation behavior seen in INT DCh interface:
         *
         *      DX = raw
         *      DX += 0x2020
         *      XCHG DL, DH
         *      CX = DX
         *      CALL "ESC = HANDLING CODE"
         *
         * Technically this means there is a bug where if DL(X) is 0xE0 or larger it will carry into DH(Y) */
        raw += 0x2020;

        ansi.data[0] = (raw >> 8); // Y
        ansi.data[1] = raw & 0xFF; // X
        ESC_EQU_cursor_pos();
    }

    void INTDC_CL10h_AH04h(void) {
        ESC_D();
    }

    void INTDC_CL10h_AH05h(void) {
        ESC_M();
    }

    void INTDC_CL10h_AH06h(uint16_t count) {
        ansi.data[0] = (uint8_t)count; /* truncation is deliberate, just like the actual ANSI driver */
        ESC_BRACKET_A();
    }

    void INTDC_CL10h_AH07h(uint16_t count) {
        ansi.data[0] = (uint8_t)count; /* truncation is deliberate, just like the actual ANSI driver */
        ESC_BRACKET_B();
    }

    void INTDC_CL10h_AH08h(uint16_t count) {
        ansi.data[0] = (uint8_t)count; /* truncation is deliberate, just like the actual ANSI driver */
        ESC_BRACKET_C();
    }

    void INTDC_CL10h_AH09h(uint16_t count) {
        ansi.data[0] = (uint8_t)count; /* truncation is deliberate, just like the actual ANSI driver */
        ESC_BRACKET_D();
    }

    void INTDC_CL10h_AH0Ah(uint16_t pattern) {
        ansi.data[0] = (uint8_t)pattern;
        ESC_BRACKET_J();
    }

    void INTDC_CL10h_AH0Bh(uint16_t pattern) {
        ansi.data[0] = (uint8_t)pattern;
        ESC_BRACKET_K();
    }

    void INTDC_CL10h_AH0Ch(uint16_t count) {
        ansi.data[0] = (uint8_t)count;
        ESC_BRACKET_L();
    }

    void INTDC_CL10h_AH0Dh(uint16_t count) {
        ansi.data[0] = (uint8_t)count;
        ESC_BRACKET_M();
    }

};

// NEC-PC98 keyboard input notes
//
// on a system with KKCFUNC.SYS, NECAIK1.SYS, NECAIK2.SYS, NECAI.SYS loaded
//
// Key      Normal      Shift       CTRL
// -------------------------------------
// ESC      0x1B        0x1B        0x1B
// TAB      0x09        0x09        0x09
// F1       0x1B 0x53   <shortcut>  --
// F2       0x1B 0x54   <shortcut>  --
// F3       0x1B 0x55   <shortcut>  --
// F4       0x1B 0x56   <shortcut>  Toggles 'g'
// F5       0x1B 0x57   <shortcut>  --
// F6       0x1B 0x45   <shortcut>  Toggle 20/25-line text mode
// F7       0x1B 0x4A   <shortcut>  Toggle function row (C1/CU/etc, shortcuts, or off)
// F8       0x1B 0x50   <shortcut>  Clear screen, home cursor
// F9       0x1B 0x51   <shortcut>  --
// F10      0x1B 0x5A   <shortcut>  --
// INS      0x1B 0x50   0x1B 0x50   0x1B 0x50
// DEL      0x1B 0x44   0x1B 0x44   0x1B 0x44
// ROLL UP  --          --          --
// POLL DOWN--          --          --
// COPY     --          --          --
// HOME/CLR 0x1A        0x1E        --
// HELP     --          --          --
// UP ARROW 0x0B        0x0B        0x0B
// LF ARROW 0x08        0x08        0x08
// RT ARROW 0x0C        0x0C        0x0C
// DN ARROW 0x0A        0x0A        0x0A
// VF1      --          --          --
// VF2      --          --          --
// VF3      --          --          --
// VF4      --          --          --
// VF5      --          --          --

// TODO for PC-98 mode:
//
// According to:
//
// http://hackipedia.org/browse.cgi/Computer/Platform/PC%2c%20NEC%20PC%2d98/Collections/PC%2d9801%20Bible%20%e6%9d%b1%e4%ba%ac%e7%90%86%e7%a7%91%e5%a4%a7%e5%ad%a6EIC%20%281994%29%2epdf
//
// Section 4-8.
//
// The PDF documents ANSI codes defined on PC-98, which may or may not be a complete listing.
DOS_ConWait dos_con_wait = {};

bool device_CON::Read(uint8_t * data,uint16_t * size) {
	struct Wait {
		const DOS_ConWait before = dos_con_wait; /* a program's interrupt handler can call DOS too */
		void Set(bool active, bool polls) { dos_con_wait = { active, polls, SegValue(ss), reg_sp, data, count }; }
		const uint8_t * const data;
		const uint16_t &count;
		Wait(const uint8_t *d,const uint16_t &c) : data(d), count(c) {}
		~Wait() { dos_con_wait = before; }
	};
	uint16_t oldax=reg_ax;
	uint16_t count=0;
	Wait wait(data,count);
	auto defattr=DefaultANSIAttr();
	INT10_SetCurMode();
	if (DOS_ResumeConRead(data,*size,count)) {
		/* the rest of a line, after a save state was loaded */
	}
	else if ((readcache) && (*size)) {
		data[count++]=readcache;
		if (dos.echo) {
#if defined(USE_TTF)
			if (IS_DOSV || ttf_dosv || IS_PC98_ARCH) {
#else
			if (IS_DOSV || IS_PC98_ARCH) {
#endif
				reg_al = readcache;
				CALLBACK_RunRealInt(0x29);
			} else
                Real_INT10_TeletypeOutput(readcache,defattr);
        }
		readcache=0;
	}
	while (*size>count) {
        if (dev_con_pos < dev_con_max) {
            data[count++] = (uint8_t)dev_con_readbuf[dev_con_pos++];
            continue;
        }

        const uint8_t int16_poll_function=(IS_EGAVGA_ARCH)?0x11:0x1;
        const uint8_t int16_read_function=(IS_EGAVGA_ARCH)?0x10:0x0;

        static const bool idle_enabled = ((Section_prop*)control->GetSection("dos"))->Get_bool("dos idle api");
        if (idle_enabled) {
            // Poll the keyboard until there is a key-press ready to read. If there
            // is no input (ZF=0) then call INT 28h to release the rest of our
            // timeslice to host system.
            while (true) {
                reg_ah=int16_poll_function;
                wait.Set(true,true);
                if (IS_PC98_ARCH)
                    INT16_Handler_Wrap();
                else
                    CALLBACK_RunRealInt(0x16);
                wait.Set(false,false);
                if (GETFLAG(ZF) == 0) {
                    break;
                } else {
                    INT28_AllowOnce=true;
                    CALLBACK_RunRealInt(0x28);
                }
            }
        }

		reg_ah=int16_read_function;
		wait.Set(true,false);

        /* FIXME: PC-98 emulation should eventually use CONIO emulation that
         *        better emulates the actual platform. The purpose of this
         *        hack is to allow our code to call into INT 16h without
         *        setting up an INT 16h vector */
        if (IS_PC98_ARCH)
            INT16_Handler_Wrap();
        else
            CALLBACK_RunRealInt(0x16);

		wait.Set(false,false);

        /* hack for DOSKEY emulation */
        last_int16_code = reg_ax;

		switch(reg_al) {
		case 13:
			data[count++]=0x0D;
			if (*size>count) data[count++]=0x0A;    // it's only expanded if there is room for it. (NO cache)
			*size=count;
			reg_ax=oldax;
			if(dos.echo) { 
#if defined(USE_TTF)
				if (IS_DOSV || ttf_dosv || IS_PC98_ARCH) {
#else
				if (IS_DOSV || IS_PC98_ARCH) {
#endif
					reg_al = 13;
					CALLBACK_RunRealInt(0x29);
					reg_al = 10;
					CALLBACK_RunRealInt(0x29);
				} else {
					Real_INT10_TeletypeOutput(13,defattr); //maybe don't do this ( no need for it actually ) (but it's compatible)
					Real_INT10_TeletypeOutput(10,defattr);
				}
			}
			return true;
			break;
		case 8:
			if(*size==1) data[count++]=reg_al;  //one char at the time so give back that BS
			else if(count) {                    //Remove data if it exists (extended keys don't go right)
				uint8_t flag = 0;
				if(IS_PC98_ARCH || isDBCSCP()) {
					if(count > 1) {
						for(uint16_t pos = 0 ; pos < count ; pos++) {
							if(flag == 1) {
								flag = 2;
							} else {
								flag = 0;
								if(isKanji1(data[pos])) {
									flag = 1;
								}
							}
						}
					}
				}
				if(flag == 2) {
					data[count--]=0;
					data[count--]=0;
					if(IS_PC98_ARCH) {
						reg_al = 8; CALLBACK_RunRealInt(0x29);
						reg_al = 8; CALLBACK_RunRealInt(0x29);
						reg_al = ' '; CALLBACK_RunRealInt(0x29);
						reg_al = ' '; CALLBACK_RunRealInt(0x29);
						reg_al = 8; CALLBACK_RunRealInt(0x29);
						reg_al = 8; CALLBACK_RunRealInt(0x29);
						continue;
					} else {
						Real_INT10_TeletypeOutput(8, defattr);
						Real_INT10_TeletypeOutput(8, defattr);
						Real_INT10_TeletypeOutput(' ', defattr);
						Real_INT10_TeletypeOutput(' ', defattr);
						Real_INT10_TeletypeOutput(8, defattr);
					}
				} else {
					data[count--]=0;
					if(IS_PC98_ARCH) {
						reg_al = 8; CALLBACK_RunRealInt(0x29);
						reg_al = ' '; CALLBACK_RunRealInt(0x29);
						reg_al = 8; CALLBACK_RunRealInt(0x29);
						continue;
					} else {
						Real_INT10_TeletypeOutput(8, defattr);
						Real_INT10_TeletypeOutput(' ', defattr);
					}
				}
			} else {
				continue;                       //no data read yet so restart whileloop.
			}
			break;
		case 0xe0: /* Extended keys in the  int 16 0x10 case */
#if defined(USE_TTF)
			if((isJEGAEnabled() || IS_PC98_ARCH || IS_DOSV || ttf_dosv) && (reg_ah == 0xf0 || reg_ah == 0xf1)) {
#else
			if((isJEGAEnabled() || IS_PC98_ARCH || IS_DOSV) && (reg_ah == 0xf0 || reg_ah == 0xf1)) {
#endif
				data[count++]=reg_al;
			} else if(!reg_ah) { /*extended key if reg_ah isn't 0 */
				data[count++] = reg_al;
			} else {
				data[count++] = 0;
				if (*size>count) data[count++] = reg_ah;
				else readcache = reg_ah;
			}
			break;
		case 0: /* Extended keys in the int 16 0x0 case */
			for(std::vector<key_change>::iterator key = key_map.begin() ; key != key_map.end() ; ++key) {
				if(key->src == reg_ah << 8) {
					reg_al = (uint8_t)key->dst;
					reg_ah = (uint8_t)(key->dst >> 8);
					break;
				}
			}
            if (reg_ax == 0) { /* CTRL+BREAK hackery (inserted as 0x0000) */
				data[count++]=0x03; // CTRL+C
                if (*size > 1 || !inshell) {
                    dos.errorcode=77;
                    *size=count;
                    reg_ax=oldax;
                    return false;
                }
            }
            else if (IS_PC98_ARCH) {
                /* PC-98 does NOT return scan code, but instead returns nothing or
                 * control/escape code */
                CommonPC98ExtScanConversionToReadBuf(reg_ah);
            }
            else {
                /* IBM PC/XT/AT signals extended code by entering AL, AH.
                 * Arrow keys for example become 0x00 0x48, 0x00 0x50, etc. */
    			data[count++]=reg_al;
	    		if (*size>count) data[count++]=reg_ah;
		    	else readcache=reg_ah;
            }
			break;
		default:
            if(reg_al == 3 && !binary) {
                data[count++] = reg_al;
                if(*size > 1 || !inshell) {
                    dos.errorcode = 77;
                    *size = count;
                    reg_ax = oldax;
                    return false;
                }
                break;
            }

            if (IS_PC98_ARCH && PC98_SpecialInputKey(reg_al) >= 0)
                continue; /* consumed by the hexadecimal or kanji code input mode */

            if (IS_PC98_ARCH && !(real_readb(0x60,0x8A) != 0 && isKanji1(reg_al))) {
                /* MS-DOS data key: the key types the string assigned to it (not Shift-JIS lead bytes in kanji mode) */
                size_t dklen = 0;
                if (PC98_DataKeyLookup(reg_al,dev_con_readbuf,dklen,sizeof(dev_con_readbuf))) {
                    dev_con_pos = 0;
                    dev_con_max = dklen;
                    continue;
                }
            }

            for(std::vector<key_change>::iterator key = key_map.begin() ; key != key_map.end() ; ++key) {
				if(key->src == reg_al) {
					reg_al = (uint8_t)key->dst;
				}
			}
			data[count++]=reg_al;
			break;
		}

		if(dos.echo && !binary) { //what to do if *size==1 and character is BS ?????
			// TODO: If CTRL+C checking is applicable do not echo (reg_al == 3)
#if defined(USE_TTF)
			if (IS_DOSV || ttf_dosv) {
#else
			if (IS_DOSV) {
#endif
				if(inshell && CheckHat(reg_al)) {
					uint8_t ch = reg_al + 0x40;
					reg_al = '^';
					CALLBACK_RunRealInt(0x29);
					reg_al = ch;
					CALLBACK_RunRealInt(0x29);
					lasthat = true;
				} else {
					CALLBACK_RunRealInt(0x29);
					if(lasthat && reg_al == 0x08) {
						CALLBACK_RunRealInt(0x29);
						reg_al = 0x20;
						CALLBACK_RunRealInt(0x29);
						reg_al = 0x08;
						CALLBACK_RunRealInt(0x29);
					}
					lasthat = false;
				}
			} else
				Real_INT10_TeletypeOutput(reg_al,defattr);
		}
	}
	INT28_AllowOnce=true;
	dos.errorcode=0;
	*size=count;
	reg_ax=oldax;
	return true;
}

extern bool ctrlbrk;
extern int log_dev_con;
std::string log_dev_con_str;
bool logging_con = false;
bool DOS_BreakTest(bool print);
void DOS_BreakAction();
bool read_kanji1 = false;
uint8_t temp_char = 0;
void WriteChar(uint16_t col, uint16_t row, uint8_t page, uint16_t chr, uint8_t attr, bool useattr);
extern bool dbcs_sbcs;

bool device_CON::Write(const uint8_t * data,uint16_t * size) {
	uint16_t count=0;
#if defined(USE_TTF)
	if (IS_DOSV || ttf_dosv) {
#else
	if (IS_DOSV) {
#endif
		while (*size > count) {
			reg_al = data[count];
			if(reg_al == 0x07) {
				INT10_TeletypeOutput(reg_al, 7);
			} else {
				if(inshell && CheckHat(reg_al)) {
					uint8_t ch = reg_al + 0x40;
					reg_al = '^';
					CALLBACK_RunRealInt(0x29);
					reg_al = ch;
					CALLBACK_RunRealInt(0x29);
				} else {
					CALLBACK_RunRealInt(0x29);
				}
			}
			count++;
		}
		*size = count;
		return true;
	}
    Bitu i;
    uint8_t col,row,page;

    INT10_SetCurMode();

    if (IS_PC98_ARCH) {
        ansi.enabled = true; // ANSI is enabled at all times
        ansi.attr = real_readb(0x60,0x11D);
    }

    while (*size>count) {
        if (ctrlbrk && !inshell) {
            ctrlbrk=false;
            DOS_BreakAction();
            if (!DOS_BreakTest(false)) {
                Output('^');Output('C');Output('\r');Output('\n');
                dos.errorcode=77;
                return false;
            }
        }
        if (log_dev_con) {
            if (log_dev_con_str.size() >= 255 || data[count] == '\n' || data[count] == 27) {
                logging_con = true;
                LOG_MSG(log_dev_con==2?"%s":"DOS CON: %s",log_dev_con_str.c_str());
                logging_con = false;
                log_dev_con_str.clear();
            }

            if (data[count] != '\n' && data[count] != '\r')
                log_dev_con_str += (char)data[count];
        }

        page = real_readb(BIOSMEM_SEG, BIOSMEM_CURRENT_PAGE);
        col = CURSOR_POS_COL(page);
        BIOS_NCOLS;

        if(isDBCSCP() && !dos.direct_output
#if defined(USE_TTF)
            && dbcs_sbcs
#endif
            ) { // Consideration of first byte of DBCS characters at the end of line 
            if(!read_kanji1 && isKanji1(data[count])) {
                read_kanji1 = true;
                temp_char = data[count];
                count++;
                continue;
            }
            else if(read_kanji1) {
                if(col == ncols - 1 && isKanji2(data[count])) {
                    BIOS_NROWS;
                    row = CURSOR_POS_ROW(page);
                    WriteChar(col, row, page, ' ', ansi.attr, true);
                    if(nrows == row + 1) {
                        INT10_ScrollWindow(0, 0, (uint8_t)(nrows - 1), (uint8_t)(ncols - 1), -1, ansi.attr, page);
                        PC98_ScrollDelay(true);
                        INT10_SetCursorPos(row, 0, page);
                    }
                    else INT10_SetCursorPos(row + 1, 0, page);
                    Output(temp_char);
                    Output(data[count]);
                    count++;
                    read_kanji1 = false;
                    continue;
                }
                Output(temp_char);
                read_kanji1 = false;
            }
        }

        if (!ansi.esc){
            if(data[count]=='\033' && ansi.installed) {
                /*clear the datastructure */
                ClearAnsi();
                /* start the sequence */
                ansi.esc=true;
                count++;
                continue;
            } else if(data[count] == '\t' && IS_PC98_ARCH) {
                /* TAB that reaches the driver (the kernel expands it in cooked mode, see DOS_Device::Write): IO.SYS only moves the
                 * cursor to the next multiple of 8. Past column 78 it moves right from column 79,
                 * which goes to the next line and scrolls at the bottom. */
                const unsigned int from = pc98_column_over ? 80u : col;
                const unsigned int to = ((from + 8u) >> 3u) << 3u;
                if (to >= 79u) {
                    pc98_column_over = false;
                    Real_INT10_SetCursorPos(CURSOR_POS_ROW(page),79,page);
                    PC98_CursorRight();
                }
                else {
                    Real_INT10_SetCursorPos(CURSOR_POS_ROW(page),(uint8_t)to,page);
                }
                count++;
                continue;
            } else if(data[count] == '\t' && !dos.direct_output && (IS_DOSV || IS_JEGA_ARCH
#if defined(USE_TTF)
                || ttf_dosv
#endif
                )) {
                /* expand tab if not direct output. On the IBM PC the kernel expands TAB in cooked mode
                 * (see DOS_Device::Write) and the console driver shows a TAB that reaches it (INT 29h,
                 * raw mode, INT 21h AH=06h) as a character, like MS-DOS 5.0 with or without ANSI.SYS. */
                do {
                    Output(' ');
                    col=CURSOR_POS_COL(page);
                } while(col%8);
                count++;
                continue;
            } else if (data[count] == 0x1A && IS_PC98_ARCH) {
                /* it also redraws the function key row */
                update_pc98_function_row(pc98_function_row_mode,true);

                INT10_ScrollWindow(0,0,255,255,0,ansi.attr,page);
                Real_INT10_SetCursorPos(0,0,page);
            } else if (data[count] == 0x1E && IS_PC98_ARCH) {
                Real_INT10_SetCursorPos(0,0,page);
            } else if (data[count] == 0x0B && IS_PC98_ARCH) { /* cursor up, no scrolling */
                row = CURSOR_POS_ROW(page);
                if (row > 0) Real_INT10_SetCursorPos(row-1,col,page);
                count++;
                continue;
            } else if (data[count] == 0x0C && IS_PC98_ARCH) { /* cursor right */
                PC98_CursorRight();
                count++;
                continue;
            } else { 
                Output(data[count]);
                count++;
                continue;
            }
        }

        if(ansi.pc98lparen){
            /* PC-98: ESC ( takes one more character and does nothing */
            ClearAnsi();
            count++;
            continue;
        }

        if(ansi.pc98rparen){
            /* PC-98: change between graph and kanji modes */
            if(data[count] == '3' || data[count] == '0'){
                bool new_mode = (data[count] == '0');
                void pc98_set_char_mode(bool mode);
                pc98_set_char_mode(new_mode);
            }
            ClearAnsi();
            count++;
            continue;
        }

        if(!ansi.sci){

            switch(data[count]){
                case '[': 
                    ansi.sci=true;
                    break;
                case '*':/* PC-98: clear screen (same code path as CTRL+Z) */
                    if (IS_PC98_ARCH) {
                        page = real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);

                        /* it also redraws the function key row */
                        update_pc98_function_row(pc98_function_row_mode,true);

                        INT10_ScrollWindow(0,0,255,255,0,ansi.attr,page);
                        Real_INT10_SetCursorPos(0,0,page);
                        ClearAnsi();
                    }
                    else {
                        LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: unknown char %c after an esc",data[count]); /*prob () */
                        ClearAnsi();
                    }
                    break;
                case '(':/* PC-98: ignored, with the character after it */
                    if (IS_PC98_ARCH) {
                        ansi.pc98lparen = true;
                    }
                    else {
                        LOG(LOG_IOCTL, LOG_NORMAL)("ANSI: unknown char %c after an esc", data[count]);
                        ClearAnsi();
                    }
                    break;
                case ')':/* PC-98 kanji/graph mode */
                    if (IS_PC98_ARCH) {
                        ansi.pc98rparen = true;
                    }
                    else {
                        LOG(LOG_IOCTL, LOG_NORMAL)("ANSI: unknown char %c after an esc", data[count]); /*prob () */
                        ClearAnsi();
                    }
                    break;
                case 'D':/* cursor DOWN (with scrolling) */
                    ESC_D();
                    break;
                case 'E':/* cursor DOWN, carriage return (with scrolling) */
                    ESC_E();
                    break;
                case 'M':/* cursor UP (with scrolling) */ 
                    ESC_M();
                    break;
                case '=':/* cursor position */
                    ansi.equcurp=true;
                    ansi.sci=true;
                    break;
                case '7': /* save cursor pos + attr TODO */
                case '8': /* restore this TODO */
                default:
                    LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: unknown char %c after an esc",data[count]); /*prob () */
                    ClearAnsi();
                    break;
            }
            count++;
            continue;
        }
        /*ansi.esc and ansi.sci are true */
        if (!dos.internal_output) ansi.enabled=true;
        page = real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
        if (IS_PC98_ARCH && !ansi.equcurp) ansi.pc98bytes++;

        /* PC-98: after a prefix (>, ? or =) only h, l, H, f, L and > 3 n end the sequence. Any other
         * final acts as without the prefix and IO.SYS keeps the sequence open with the same parameters. */
        /* IO.SYS takes any byte below ':' (except quotes) as a digit of its low 4 bits, if those are 0-9 */
        const bool pc98_digit = IS_PC98_ARCH && !ansi.equcurp && data[count] < 0x3A && (data[count] & 0x0F) <= 9 &&
            data[count] != '"' && data[count] != '\'';
        bool pc98_keep_open = false;
        uint16_t keep_data[NUMBER_ANSI_DATA];
        uint8_t keep_numberofarg = 0,keep_prefix = 0,keep_under = 0;
        if (ansi.pc98rab) {
            const uint8_t c = data[count];
            if (!(pc98_digit || c == ';' || c == '"' || c == '\'' || c == 'h' || c == 'l' || c == 'H' || c == 'f' ||
                  c == 'L' || c == '>' || c == '?' || c == '=' || c == 'n')) {
                pc98_keep_open = true;
                memcpy(keep_data,ansi.data,sizeof(keep_data));
                keep_numberofarg = ansi.numberofarg;
                keep_prefix = ansi.pc98prefix;
                keep_under = ansi.pc98under;
                ansi.pc98rab = false;
                ansi.pc98prefix = 0;
            }
        }
        /* PC-98 IO.SYS parameters: up to 20 words, ';' moves to the next one and the sequence ends
         * with the 20th ';'. A quote toggles 0060:012Ah with FFh: without a prefix that starts or
         * ends a quoted string, whose bytes (';' included, which leaves a zero) each go into the
         * next parameter. Whenever the toggle leaves 012Ah non-zero (a quoted string starts, or
         * any quote after a prefix), the pointer first steps back one parameter. */
        bool pc98_param = false;
        if (IS_PC98_ARCH && !ansi.equcurp) {
            const uint8_t c = data[count];

            if (c == ';' || c == '"' || c == '\'' || ansi.pc98quote) {
                pc98_param = true;
                if (c == '"' || c == '\'') {
                    bool step_back;
                    if (ansi.pc98rab) { /* 012Ah becomes the prefix XOR FFh: no prefix matches any more */
                        ansi.pc98prefix ^= 0x80;
                        step_back = true;
                    }
                    else {
                        ansi.pc98quote = !ansi.pc98quote;
                        step_back = ansi.pc98quote;
                    }
                    if (step_back) {
                        if (ansi.pc98under == 0 && ansi.numberofarg > 0) ansi.numberofarg--;
                        else if (ansi.pc98under < 0xFF) ansi.pc98under++;
                    }
                }
                else { /* ';', or a byte of a quoted string */
                    if (ansi.pc98under != 0) ansi.pc98under--;
                    else ansi.numberofarg++;
                    if (ansi.pc98under == 0 && ansi.numberofarg >= 20) /* more than 20 parameters */
                        ClearAnsi();
                    else if (c != ';' && ansi.pc98under == 0) /* IO.SYS stores the low byte only */
                        ansi.data[ansi.numberofarg] = (uint16_t)((ansi.data[ansi.numberofarg] & 0xFF00u) | c);
                }
            }
        }
        if (pc98_param) {
            /* done above */
        }
        else if (ansi.equcurp) { /* proprietary ESC = Y X command */
            ansi.data[ansi.numberofarg++] = data[count];
            if (ansi.numberofarg >= 2) {
                ESC_EQU_cursor_pos(); /* clears ANSI state */
            }
        }
        else if (isdigit(data[count]) || pc98_digit) {
            assert(ansi.numberofarg < NUMBER_ANSI_DATA);
            if (IS_PC98_ARCH) { /* a word; below the first parameter IO.SYS writes outside its buffer */
                if (ansi.pc98under == 0)
                    ansi.data[ansi.numberofarg] = (uint16_t)(10u*ansi.data[ansi.numberofarg]+(data[count]&0x0Fu));
            }
            else
                ansi.data[ansi.numberofarg] = (uint8_t)(10u*ansi.data[ansi.numberofarg]+(data[count]&0x0Fu));
        }
        else if (data[count] == ';') { /* IBM PC (PC-98 is handled above): 10 parameters */
            if ((ansi.numberofarg+1) < 10)
                ansi.numberofarg++;
        }
        else if (ansi.pc98rab) {
            assert(IS_PC98_ARCH);

            switch(data[count]){
                case '>': case '?': case '=': /* another prefix */
                    ansi.pc98prefix = data[count];
                    break;
                case 'H': case 'f': case 'L': /* end the sequence without doing anything */
                    ClearAnsi();
                    break;
                case 'n':
                    if (ansi.pc98prefix == '>' && ansi.numberofarg == 0 && ansi.data[0] == 3) {
                        /* 25 lines on a high resolution machine, which is not emulated: the sequence ends */
                        ClearAnsi();
                    }
                    else if (ansi.numberofarg == 0 && ansi.pc98under == 0 && ansi.data[0] == 6) { /* position report, sequence stays open */
                        dev_con_pos = 0;
                        dev_con_max = sprintf((char*)dev_con_readbuf,"\x1B[%02d;%02dR",CURSOR_POS_ROW(page)+1,CURSOR_POS_COL(page)+(pc98_column_over ? 2 : 1));
                    }
                    break;
                case 'h': /* SET   MODE */
                case 'l': /* RESET MODE */
                    /* IO.SYS acts on one parameter only. ESC [ = ... h/l does nothing. */
                    if (ansi.numberofarg != 0 || ansi.pc98under != 0) {
                    }
                    else if (ansi.pc98prefix == '>') {
                        switch (ansi.data[0]) {
                            case 1: // show/hide function key row
                                update_pc98_function_row(data[count] == 'l');
                                ansi.nrows = real_readb(0x60,0x112)+1;
                                break;
                            case 3: // 20-line (h) or 25-line (l) mode
                                PC98_SetConsoleLines(data[count] == 'h');
                                break;
                            case 5: // show/hide cursor
                                void PC98_show_cursor(bool show);
                                PC98_show_cursor(data[count] == 'l');
                                real_writeb(0x60,0x11B,data[count] == 'l' ? 0x01 : 0x00); /* cursor display state */
                                break;
                            default:
                                LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: unhandled esc [ > %d %c",ansi.data[0],data[count]);
                                break;
                        };
                    }
                    else if (ansi.pc98prefix == '?') {
                        if (ansi.data[0] == 7) /* line wrap at the last column: on (h) or off (l) */
                            real_writeb(0x60,0x117,data[count] == 'h' ? 0x00 : 0x01);
                        else if (ansi.data[0] == 3) { /* 25-line spaced text mode: on (h) or off (l) */
                            if (PC98_SpacedTextAvailable() && pc98_spaced_text_off == (data[count] == 'h'))
                                PC98_SpacedTextMode(data[count] == 'h');
                        }
                        /* ?5: PC-H98 extended attribute mode, which IO.SYS skips on other machines */
                    }

                    ClearAnsi();
                    break;
                default:
                    break;
            }
        }
        else {
            bool ignored = false;
            if (IS_PC98_ARCH && (ansi.numberofarg != 0 || ansi.pc98under != 0)) {
                /* IO.SYS ignores these without exactly one parameter */
                switch (data[count]) {
                    case 'A': case 'B': case 'C': case 'D': case 'J': case 'K':
                    case 'L': case 'M': case 'n': case 's': case 'u':
                        ClearAnsi();
                        ignored = true;
                        break;
                    default:
                        break;
                }
            }
            if (!ignored) switch(data[count]){
                case 'm':               /* SGR */
                    if (IS_PC98_ARCH) {
                        PC98_SGR();
                        ClearAnsi();
                        break;
                    }
                    // NEC's ANSI driver always resets at the beginning
                    if(IS_PC98_ARCH) {
                        ansi.attr = DefaultANSIAttr();
                    }
                    for(i=0;i<=ansi.numberofarg;i++){ 
                        const uint8_t COLORFLAGS[][8] = {
                        //  Black   Red Green Yellow Blue  Pink  Cyan  White
                            { 0x0,  0x4,  0x2,  0x6,  0x1,  0x5,  0x3,  0x7 }, /*   IBM */
                            { 0x0, 0x40, 0x80, 0xC0, 0x20, 0x60, 0xA0, 0xE0 }, /* PC-98 */
                        };
                        const auto &flagset = COLORFLAGS[IS_PC98_ARCH];

                        if(IS_PC98_ARCH) {
                            // Convert alternate color codes to regular ones
                            if(ansi.data[i] >= 17 && ansi.data[i] <= 23) {
                                const uint8_t convtbl[] = {
                                    31, 34, 35, 32, 33, 36, 37
                                };
                                ansi.data[i] = convtbl[ansi.data[i] - 17];
                            }
                        }

                        switch(ansi.data[i]){
                            case 0: /* normal */
                                //Real ansi does this as well. (should do current defaults)
                                ansi.attr = DefaultANSIAttr();
                                break;
                            case 1: /* bold mode on*/
                                // FIXME: According to http://www.ninton.co.jp/?p=11, this
                                // should set some sort of "highlight" flag in monochrome
                                // mode, but I have no idea how to even enter that mode.
                                ansi.attr |= IS_PC98_ARCH ? 0 : 0x08;
                                break;
                            case 2: /* PC-98 "Bit 4" */
                                ansi.attr |= IS_PC98_ARCH ? 0x10 : 0;
                                break;
                            case 4: /* underline */
                                if(IS_PC98_ARCH) {
                                    ansi.attr |= 0x08;
                                } else {
                                    LOG(LOG_IOCTL, LOG_NORMAL)("ANSI:no support for underline yet");
                                }
                                break;
                            case 5: /* blinking */
                                ansi.attr |= IS_PC98_ARCH ? 0x02 : 0x80;
                                break;
                            case 7: /* reverse */
                                //Just like real ansi. (should do use current colors reversed)
                                if(IS_PC98_ARCH) {
                                    ansi.attr |= 0x04;
                                } else {
                                    ansi.attr = 0x70;
                                }
                                break;
                            case 8: /* PC-98 secret */
                            case 16:
                                ansi.attr &= IS_PC98_ARCH ? 0xFE : 0xFF;
                                break;
                            case 30: /* fg color black */
                            case 31: /* fg color red */
                            case 32: /* fg color green */
                            case 33: /* fg color yellow */
                            case 34: /* fg color blue */
                            case 35: /* fg color magenta */
                            case 36: /* fg color cyan */
                            case 37: /* fg color white */
                                ansi.attr &= ~(flagset[7]);
                                ansi.attr |= (flagset[ansi.data[i] - 30]);
                                break;
                            case 40:
                            case 41:
                            case 42:
                            case 43:
                            case 44:
                            case 45:
                            case 46:
                            case 47: {
                                uint8_t shift = IS_PC98_ARCH ? 0 : 4;
                                ansi.attr &= ~(flagset[7] << shift);
                                ansi.attr |= (flagset[ansi.data[i] - 40] << shift);
                                ansi.attr |= IS_PC98_ARCH ? 0x04 : 0;
                                break;
                            }
                            default:
                                break;
                        }
                    }
                    if (IS_PC98_ARCH) real_writeb(0x60,0x11D,ansi.attr);
                    ClearAnsi();
                    break;
                case 'f':
                case 'H':/* Cursor Pos*/
                    if (IS_PC98_ARCH) {
                        /* Two or more parameters: 0 and 1 both mean the first line or column, and
                         * the position stops at the last line of the scroll range and the last
                         * column. One parameter: 0 homes the cursor, other values do nothing. */
                        if (ansi.pc98under != 0) {
                            /* no parameters: nothing */
                        }
                        else if (ansi.numberofarg != 0) {
                            const unsigned int maxrow = real_readb(0x60,0x112);
                            const unsigned int maxcol = ansi.ncols - 1u;
                            unsigned int r = (ansi.data[0] > 1) ? (ansi.data[0] - 1u) : 0u;
                            unsigned int c = (ansi.data[1] > 1) ? (ansi.data[1] - 1u) : 0u;
                            if (r > maxrow) r = maxrow;
                            if (c > maxcol) c = maxcol;
                            Real_INT10_SetCursorPos((uint8_t)r,(uint8_t)c,page);
                            pc98_column_over = false;
                        }
                        else if (ansi.data[0] == 0) {
                            Real_INT10_SetCursorPos(0,0,page);
                        }
                        ClearAnsi();
                        break;
                    }
                    if(!ansi.warned) { //Inform the debugger that ansi is used.
                        ansi.warned = true;
                        LOG(LOG_IOCTL,LOG_WARN)("ANSI SEQUENCES USED");
                    }
                    if (!IS_PC98_ARCH) {
                        ansi.ncols = real_readw(BIOSMEM_SEG,BIOSMEM_NB_COLS);
                        ansi.nrows = IS_EGAVGA_ARCH ? (real_readb(BIOSMEM_SEG,BIOSMEM_NB_ROWS) + 1) : 25;
                    }
                    /* Turn them into positions that are on the screen */
                    if(ansi.data[0] == 0) ansi.data[0] = 1;
                    if(ansi.data[1] == 0) ansi.data[1] = 1;
                    if(ansi.data[0] > ansi.nrows) ansi.data[0] = (uint8_t)ansi.nrows;
                    if(ansi.data[1] > ansi.ncols) ansi.data[1] = (uint8_t)ansi.ncols;
                    Real_INT10_SetCursorPos(--(ansi.data[0]),--(ansi.data[1]),page); /*ansi=1 based, int10 is 0 based */
                    ClearAnsi();
                    break;
                    /* cursor up down and forward and backward only change the row or the col not both */
                case 'A': /* cursor up*/
                    ESC_BRACKET_A();
                    break;
                case 'B': /*cursor Down */
                    ESC_BRACKET_B();
                    break;
                case 'C': /*cursor forward */
                    ESC_BRACKET_C();
                    break;
                case 'D': /*Cursor Backward  */
                    ESC_BRACKET_D();
                    break;
                case 'J': /*erase screen and move cursor home*/
                    ESC_BRACKET_J();
                    break;
                case 'h': /* SET   MODE (if code =7 enable linewrap) */
                case 'I': /* RESET MODE */
                    LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: set/reset mode called(not supported)");
                    ClearAnsi();
                    break;
                case 'u': /* Restore Cursor Pos */
                    if (IS_PC98_ARCH) {
                        /* parameter 0 only; the attribute is restored too */
                        if (ansi.data[0] == 0) {
                            const uint16_t pos = real_readw(0x60,0x126); /* low byte: line, high byte: column */
                            real_writew(0x60,0x13C,real_readw(0x60,0x140));
                            ansi.attr = real_readb(0x60,0x12B);
                            real_writeb(0x60,0x11D,ansi.attr);
                            Real_INT10_SetCursorPos((uint8_t)(pos & 0xFF),(uint8_t)(pos >> 8),page);
                            pc98_column_over = false;
                        }
                        ClearAnsi();
                        break;
                    }
                    Real_INT10_SetCursorPos(ansi.saverow,ansi.savecol,page);
                    ClearAnsi();
                    break;
                case 's': /* SAVE CURSOR POS */
                    if (IS_PC98_ARCH) {
                        /* parameter 0 only; the attribute is saved too */
                        if (ansi.data[0] == 0) {
                            real_writew(0x60,0x126,(uint16_t)(CURSOR_POS_ROW(page) | (CURSOR_POS_COL(page) << 8)));
                            real_writew(0x60,0x140,real_readw(0x60,0x13C));
                            real_writeb(0x60,0x12B,real_readb(0x60,0x11D));
                        }
                        ClearAnsi();
                        break;
                    }
                    ansi.savecol=CURSOR_POS_COL(page);
                    ansi.saverow=CURSOR_POS_ROW(page);
                    ClearAnsi();
                    break;
                case 'K': /* erase till end of line (don't touch cursor) */
                    ESC_BRACKET_K();
                    break;
                case 'L': /* insert line (PC-98) */
                    ESC_BRACKET_L();
                    break;
                case 'M': /* delete line (NANSI,PC-98) */
                    ESC_BRACKET_M();
                    break;
                case '>':/* proprietary NEC PC-98 MS-DOS codes (??) */
                case '?':/* PC-98: ESC [ ? 7 h/l line wrap */
                case '=':/* PC-98: accepted, ESC [ = ... h/l does nothing */
                    if (IS_PC98_ARCH) {
                        ansi.pc98rab = true;
                        ansi.pc98prefix = data[count];
                    }
                    else {
                        LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: ESC [ %c not supported outside PC-98 mode",data[count]);
                        ClearAnsi();
                    }
                    break;
                case 'n':/* Device Status Report */
                    switch (ansi.data[0]) {
                        case 6: /* report active position */
                            dev_con_pos = 0;
                            /* PC-98 IO.SYS always reports two digits, and column 81 past the last column */
                            dev_con_max = sprintf((char*)dev_con_readbuf,IS_PC98_ARCH ? "\x1B[%02d;%02dR" : "\x1B[%d;%dR",CURSOR_POS_ROW(page)+1,CURSOR_POS_COL(page)+((IS_PC98_ARCH && pc98_column_over) ? 2 : 1));
                            break;
                        default:
                            LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: unhandled Device Status Report code %d",ansi.data[0]);
                            break;
                    };
                    ClearAnsi();
                    break;
                case 'l':/* (if code =7) disable linewrap */
                    if (IS_PC98_ARCH) { /* without a prefix, IO.SYS does nothing */
                        ClearAnsi();
                        break;
                    }
                    /* fall through */
                case 'p':/* reassign keys (needs strings) */
                    if (IS_PC98_ARCH) {
                        /* data key: IO.SYS ignores the parameter count. The parameters up to the first
                         * zero word after the first one give the bytes (low bytes of the words). A first
                         * byte (key code) of 0 makes the second byte the other key byte of the record. */
                        uint8_t b[NUMBER_ANSI_DATA],rec[NUMBER_ANSI_DATA+2];
                        unsigned int nb = 1;

                        while (nb < 20 && ansi.data[nb] != 0) nb++;
                        for (unsigned int j=0;j < nb;j++) b[j] = (uint8_t)ansi.data[j];
                        if (b[0] != 0) {
                            rec[0] = (uint8_t)(nb + 2u); rec[1] = 0x00; rec[2] = b[0];
                            for (unsigned int j=1;j < nb;j++) rec[2+j] = b[j];
                        }
                        else {
                            rec[0] = (uint8_t)(nb + 1u); rec[1] = (nb > 1) ? b[1] : 0x00; rec[2] = 0x00;
                            for (unsigned int j=2;j < nb;j++) rec[1+j] = b[j];
                        }
                        PC98_DataKeyAdd(rec);
                        ClearAnsi();
                        break;
                    }
                    {
                        struct key_change key;
                        i = 0;
                        if(ansi.data[i] == 0) {
                            i++;
                            key.src = ansi.data[i++] << 8;
                        } else {
                            key.src = ansi.data[i++];
                        }
                        if(ansi.data[i] == 0) {
                            i++;
                            key.dst = ansi.data[i++] << 8;
                        } else {
                            key.dst = ansi.data[i++];
                        }
                        key_map.push_back(key);
                        ClearAnsi();
                    }
                    break;
                case '"':
                    if(!ansi.key) {
                        ansi.key = true;
                        ansi.numberofarg = 0;
                    }
                    break;
                case 'i':/* printer stuff */
                default:
                    if (!pc98_keep_open) LOG(LOG_IOCTL,LOG_NORMAL)("ANSI: unhandled char %c in esc[",data[count]);
                    ClearAnsi();
                    break;
            }
        }
        if (pc98_keep_open) { /* the sequence stays open, the prefix and parameters as they were */
            const uint8_t bytes = ansi.pc98bytes;
            ClearAnsi();
            ansi.esc = ansi.sci = ansi.pc98rab = true;
            memcpy(ansi.data,keep_data,sizeof(keep_data));
            ansi.numberofarg = keep_numberofarg;
            ansi.pc98prefix = keep_prefix;
            ansi.pc98under = keep_under;
            ansi.pc98bytes = bytes;
        }
        if (IS_PC98_ARCH && ansi.sci && !ansi.equcurp && ansi.pc98bytes >= 254) ClearAnsi();
        count++;
    }
    *size=count;
    return true;
}

bool device_CON::Seek(uint32_t * pos,uint32_t type) {
    (void)type; // UNUSED
	// seek is valid
	*pos = 0;
	return true;
}

bool device_CON::Close() {
	return true;
}

extern bool dos_con_use_int16_to_detect_input;

/* The next character that Read() would return, without taking it. False if there is none. */
bool device_CON::PeekKey(uint8_t &chr) {
	const uint16_t saved_ax = reg_ax;
	bool avail = false;

	if (IS_PC98_ARCH) GetInformation(); /* turns keys without a character into the string they type */

	if (readcache) {
		chr = readcache;
		return true;
	}
	if (dev_con_pos < dev_con_max) {
		chr = (uint8_t)dev_con_readbuf[dev_con_pos];
		return true;
	}

	reg_ah = (IS_EGAVGA_ARCH)?0x11:0x1;
	if (IS_PC98_ARCH)
		INT16_Handler_Wrap();
	else
		CALLBACK_RunRealInt(0x16);

	if (!GETFLAG(ZF)) {
		avail = true;
		if (reg_ax == 0) chr = 0x03; /* CTRL+BREAK */
		else if (reg_al == 0 || (reg_al == 0xE0 && reg_ah != 0 && reg_ah != 0xF0 && reg_ah != 0xF1)) {
			chr = 0; /* extended key, the scan code follows */
			for (const auto &key : key_map)
				if (reg_al == 0 && key.src == reg_ah << 8) { chr = (uint8_t)key.dst; break; }
		}
		else {
			chr = reg_al;
			for (const auto &key : key_map)
				if (key.src == chr) chr = (uint8_t)key.dst;
		}
	}

	reg_ax = saved_ax;
	return avail;
}

uint16_t device_CON::GetInformation(void) {
    static constexpr auto deviceWord = DeviceInfoFlags::Device | DeviceInfoFlags::Special | DeviceInfoFlags::StdIn |
                                       DeviceInfoFlags::StdOut;

	if (dos_con_use_int16_to_detect_input || IS_PC98_ARCH) {
        uint16_t ret = deviceWord | DeviceInfoFlags::EofOnInput;  /* No Key Available */

		/* DOSBox-X behavior: Use INT 16h AH=0x11 Query keyboard status/preview key.
		 * The reason we do this is some DOS programs actually rely on hooking INT 16h
		 * to manipulate, hide, or transform what the DOS CON driver sees as well as
		 * itself. Perhaps the most disgusting example of this behavior would be the
		 * SCANDISK.EXE utility in Microsoft MS-DOS 6.22, which apparently relies on
		 * hooking INT 16h in this way to catch the Escape, CTRL+C, and some other
		 * scan codes in order to "eat" the scan codes before they get back to DOS.
		 * The reason they can get away with it apparently and still respond properly
		 * to those keys, is because the MS-DOS 6.22 CON driver always calls INT 16h
		 * AH=0x11 first before calling INT 16h AH=0x10 to fetch the scan code.
		 *
		 * Without this fix, SCANDISK.EXE does not respond properly to Escape and
		 * a few other keys. Pressing Escape will do nothing until you hit any other
		 * key, at which point it suddenly acts upon the Escape key.
		 *
		 * Since Scandisk is using INT 21h AH=0x0B to query STDIN during this time,
		 * this implementation is a good "halfway" compromise in that this call
		 * will trigger the INT 16h AH=0x11 hook it relies on. */
		if (readcache || dev_con_pos < dev_con_max) return deviceWord; /* key available */

		if (DOS_BreakConioFlag) return deviceWord; /* key available */

		uint16_t saved_ax = reg_ax;

		reg_ah = (IS_EGAVGA_ARCH)?0x11:0x1; // check for keystroke

        /* FIXME: PC-98 emulation should eventually use CONIO emulation that
         *        better emulates the actual platform. The purpose of this
         *        hack is to allow our code to call into INT 16h without
         *        setting up an INT 16h vector */
        if (IS_PC98_ARCH)
            INT16_Handler_Wrap();
        else
            CALLBACK_RunRealInt(0x16);

        if (!GETFLAG(ZF)) { /* key is present, waiting to be returned on AH=0x10 or AH=0x00 */
            if (IS_PC98_ARCH && reg_al == 0) {
                /* some scan codes are ignored by CON, and wouldn't read anything.
                 * while we're at it, take the scan code and convert it into ANSI here
                 * so that Read() returns it immediately instead of doing this conversion itself.
                 * This way we never block when we SAID a key was available that gets ignored. */
                if (CommonPC98ExtScanConversionToReadBuf(reg_ah))
                    ret = deviceWord; /* Key Available */
                else
                    ret = deviceWord | DeviceInfoFlags::EofOnInput; /* No Key Available */

                /* need to consume the key. if it generated anything it will be returned to Read()
                 * through dev_con_readbuf[] */
                reg_ah=0x0;

                /* FIXME: PC-98 emulation should eventually use CONIO emulation that
                 *        better emulates the actual platform. The purpose of this
                 *        hack is to allow our code to call into INT 16h without
                 *        setting up an INT 16h vector */
                INT16_Handler_Wrap();
            }
            else if (IS_PC98_ARCH && real_readb(0x60,0x106) != 0 && PC98_SpecialInputKey(reg_al) >= 0) {
                /* taken by the hexadecimal or kanji code input mode: consume it, report only what it typed */
                ret = (dev_con_pos < dev_con_max) ? deviceWord : (deviceWord | DeviceInfoFlags::EofOnInput);
                reg_ah=0x0;
                INT16_Handler_Wrap();
            }
            else {
                ret = deviceWord; /* Key Available */
            }
        }

		reg_ax = saved_ax;
		return ret | binary;
	}
	else {
		/* DOSBox mainline behavior: alternate "fast" way through direct manipulation of keyboard scan buffer */
		uint16_t head=mem_readw(BIOS_KEYBOARD_BUFFER_HEAD);
		uint16_t tail=mem_readw(BIOS_KEYBOARD_BUFFER_TAIL);

		if ((head==tail) && !readcache) return deviceWord | DeviceInfoFlags::EofOnInput;	/* No Key Available */
		if (readcache || real_readw(0x40,head)) return deviceWord;  /* Key Available */

		/* remove the zero from keyboard buffer */
		uint16_t start=mem_readw(BIOS_KEYBOARD_BUFFER_START);
		uint16_t end	=mem_readw(BIOS_KEYBOARD_BUFFER_END);
		head+=2;
		if (head>=end) head=start;
		mem_writew(BIOS_KEYBOARD_BUFFER_HEAD,head);
	}

	return deviceWord | DeviceInfoFlags::EofOnInput | binary; /* No Key Available */
}

device_CON::device_CON() {
	Section_prop *section=static_cast<Section_prop *>(control->GetSection("dos"));

	SetName("CON");
	readcache=0;

    if (IS_PC98_ARCH) {
        /* On real MS-DOS for PC-98, ANSI.SYS is effectively part of the DOS kernel, and cannot be turned off. */
        ansi.installed=true;
    }
    else {
#if !defined(OSFREE)
        /* Otherwise (including IBM systems), ANSI.SYS is not installed by default but can be added to CONFIG.SYS.
         * For compatibility with DOSBox SVN and other forks ANSI.SYS is installed by default. */
        ansi.installed=section->Get_bool("ansi.sys");
#else
        /* the alternate prompt to indicate lack of MS-DOS relies on ANSI codes, therefore, ignore the setting */
        ansi.installed=true;
#endif
    }

	ansi.enabled=false;
	ansi.attr=DefaultANSIAttr();
    if (IS_PC98_ARCH) {
        // NTS: On real hardware, the BIOS does NOT manage the console at all.
        //      TTY handling is entirely handled by MS-DOS.
        ansi.ncols=80;
        ansi.nrows=25 - 1;
        // the DOS kernel will call on this function to disable, and SDLmain
        // will call on to enable
    }
	ansi.saverow=0;
	ansi.savecol=0;
	ansi.warned=false;
	ClearAnsi();

	binary = 0;
}

void device_CON::ClearAnsi(void){
	for(uint8_t i=0; i<NUMBER_ANSI_DATA;i++) ansi.data[i]=0;
    ansi.pc98rparen = false;
    ansi.pc98rab=false;
    ansi.pc98lparen = false;
    ansi.pc98prefix = 0;
    ansi.pc98bytes = 0;
    ansi.equcurp=false;
    ansi.pc98quote=false;
    ansi.pc98under=0;
	ansi.esc=false;
	ansi.sci=false;
	ansi.numberofarg=0;
}

void device_CON::Output(uint8_t chr) {
	if (!ANSI_SYS_installed() && !IS_PC98_ARCH) {
		uint16_t oldax=reg_ax;
		reg_ax=chr;
		CALLBACK_RunRealInt(0x29);
		reg_ax=oldax;
	} else if (dos.internal_output || ansi.enabled) {
		if (CurMode->type==M_TEXT) {
			uint8_t page=real_readb(BIOSMEM_SEG,BIOSMEM_CURRENT_PAGE);
			uint8_t col=CURSOR_POS_COL(page);
			uint8_t row=CURSOR_POS_ROW(page);
 			BIOS_NCOLS;BIOS_NROWS;
			if (nrows==row+1 && (chr=='\n' || (ncols==col+1 && chr!='\r' && chr!=8 && chr!=7))) {
				INT10_ScrollWindow(0,0,(uint8_t)(nrows-1),(uint8_t)(ncols-1),-1,ansi.attr,page);
				PC98_ScrollDelay(true);
				INT10_SetCursorPos(row-1,col,page);
			}
		}
		Real_INT10_TeletypeOutputAttr(chr,ansi.attr,true);
	} else Real_INT10_TeletypeOutput(chr,DefaultANSIAttr());
}

bool device_CON::ANSI_SYS_installed() {
    return ansi.installed;
}

