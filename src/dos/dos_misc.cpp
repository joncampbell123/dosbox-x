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
#include "callback.h"
#include "logging.h"
#include "mem.h"
#include "regs.h"
#include "dos_inc.h"
#include "control.h"
#include "support.h"
#include "cpu.h"
#include "bios.h"

#include <array>
#include <cstring>
#include <list>
#include <set>
#include <string>
#include <SDL.h>

uint32_t DOS_HMA_LIMIT();
uint32_t DOS_HMA_FREE_START();
uint32_t DOS_HMA_GET_FREE_SPACE();
void DOS_HMA_CLAIMED(uint16_t bytes);
bool ANSI_SYS_installed();
#if defined(MACOSX)
bool SetClipboard(std::string value);
#endif
#if (!defined(WIN32) && defined(C_SDL2)) || defined(MACOSX)
typedef char host_cnv_char_t;
host_cnv_char_t *CodePageGuestToHost(const char *s);
#endif

extern bool enable_share_exe, enable_network_redirector;

extern Bitu XMS_EnableA20(bool enable);

#if !defined(OSFREE)
bool enable_a20_on_windows_init = false;
#endif

static Bitu call_int2f,call_int2a;
static Bitu call_int0 = 0;
static RealPt dos7_primary_shell_name = 0;
static RealPt dos7_primary_shell_command_tail = 0;

static std::list<MultiplexHandler*> Multiplex;
typedef std::list<MultiplexHandler*>::iterator Multiplex_it;

const char *Win_NameThatVXD(uint16_t devid) {
	switch (devid) {
		case 0x0006:	return "V86MMGR";
		case 0x000C:	return "VMD";
		case 0x000D:	return "VKD";
		case 0x0010:	return "BLOCKDEV";
		case 0x0014:	return "VNETBIOS";
		case 0x0015:	return "DOSMGR";
		case 0x0018:	return "VMPOLL";
		case 0x0021:	return "PAGEFILE";
		case 0x002D:	return "W32S";
		case 0x0040:	return "IFSMGR";
		case 0x0446:	return "VADLIBD";
		case 0x0484:	return "IFSMGR";
		case 0x0487:	return "NWSUP";
		case 0x28A1:	return "PHARLAP";
		case 0x7A5F:	return "SIWVID";
	}

	return NULL;
}

void ASPI_WindowsStart(bool enhanced);	/* aspi.cpp */

void DOS_AddMultiplexHandler(MultiplexHandler * handler) {
	Multiplex.push_front(handler);
}

void DOS_DelMultiplexHandler(MultiplexHandler * handler) {
	for(Multiplex_it it =Multiplex.begin();it != Multiplex.end();++it) {
		if(*it == handler) {
			Multiplex.erase(it);
			return;
		}
	}
}

static Bitu INT2F_Handler(void) {
	for(Multiplex_it it = Multiplex.begin();it != Multiplex.end();++it)
		if( (*it)() ) return CBRET_NONE;
   
	LOG(LOG_DOSMISC,LOG_DEBUG)("DOS:INT 2F Unhandled call AX=%4X",reg_ax);

	return CBRET_NONE;
}


/* ---- AMIS (INT 2Dh) and the DOS-UTF8 providers --------------------------------------------------------------------
 *
 * Alternate Multiplex Interrupt Specification 3.6 (Ralf Brown's Interrupt List, INT 2D): a program finds an optional
 * service by calling INT 2Dh with AL=00h for each AH=00h..FFh and comparing the 16 byte signature (8 bytes of
 * manufacturer, 8 bytes of product, space padded) that the answer points to with DX:DI. The services here are opt-in
 * per process and follow the go2dos specification (docs/UTF8CLIPBOARD.md of github.com/unxed/go2dos):
 *
 *   "DOS-UTF8" "CLIPBRD "  AL=10h BX=65001|0: the text of the clipboard API (INT 2Fh AX=17xxh, formats 01h and 07h)
 *                          is UTF-8 (65001) or OEM (0, the default) for the calling process; AL=11h: get the mode.
 *   "DOS-UTF8" "NAMES   "  the same for the long file names of INT 21h AH=71h (dos_utf8names.cpp)
 *
 * The calling process is the one whose PSP is current; the mode ends with the process and is not inherited. */
struct AmisProvider {
	const char *manufacturer, *product, *description;
	uint16_t version;                  /* CH major, CL minor */
	bool (*available)(void);
	bool (*call)(uint8_t fn);          /* AL=10h..FFh; false: not implemented */
	uint8_t mux;
	uint16_t sigseg, sigoff;           /* the signature in the ROM BIOS area */
};

extern bool clipboard_dosapi;
bool DOS_ClipboardGetUTF8(std::string &out);
bool DOS_ClipboardSetUTF8(const std::string &text);

static Bitu call_int2d = 0;
static uint16_t amis_hooks_seg = 0, amis_hooks_off = 0;
static std::set<uint16_t> utf8_clip_psp;

bool DOS_UTF8Clipboard(void) {
	return utf8_clip_psp.count(dos.psp()) != 0;
}

void DOS_UTF8_ProcessEnded(uint16_t psp) {
	utf8_clip_psp.erase(psp);
}

static bool amis_clipbrd_available(void) {
	return !control->SecureMode() && clipboard_dosapi;
}

static bool amis_clipbrd_call(uint8_t fn) {
	const uint16_t cur = DOS_UTF8Clipboard() ? 65001 : 0;
	switch (fn) {
		case 0x10:
			if (reg_bx == 65001) utf8_clip_psp.insert(dos.psp());
			else if (reg_bx == 0) utf8_clip_psp.erase(dos.psp());
			else { reg_al = 0x00; return true; }   /* not supported, nothing changed */
			reg_al = 0xFF;
			reg_bx = cur;                          /* the previous setting */
			return true;
		case 0x11:
			reg_al = 0xFF;
			reg_bx = cur;
			return true;
	}
	return false;
}

static std::string DOS_Utf8Valid(const std::string &s);

/* The text of the host clipboard for a process in the UTF-8 mode: UTF-8 with CR LF line ends (the same filtering as the OEM
 * path: control characters other than tab, CR and LF are dropped), at most 1 MB. */
static bool DOS_Clipboard_UTF8Text(std::string &out) {
	std::string raw;
	out.clear();
	if (!DOS_ClipboardGetUTF8(raw)) return false;
	raw = DOS_Utf8Valid(raw);
	unsigned char last = 13;
	for (size_t i=0; i<raw.size(); i++) {
		const unsigned char head = (unsigned char)raw[i];
		if (head == 10 && last != 13) out += (char)13;
		if (head > 31 || head == 9 || head == 10 || head == 13) out += (char)head;
		if (head == 13 && (i+1 >= raw.size() || raw[i+1] != 10)) out += (char)10;
		last = head;
	}
	if (out.size() > (1u<<20) - 2) {
		out.resize((1u<<20) - 2);
		/* not in the middle of a character */
		while (!out.empty() && ((unsigned char)out[out.size()-1] & 0xC0) == 0x80) out.resize(out.size()-1);
		if (!out.empty() && (unsigned char)out[out.size()-1] >= 0xC0) out.resize(out.size()-1);
	}
	return !out.empty();
}

static AmisProvider amis_providers[] = {
	{ "DOS-UTF8", "CLIPBRD", "UTF-8 text of the clipboard for DOS programs", 0x0100, amis_clipbrd_available, amis_clipbrd_call, 0, 0, 0 },
	{ "DOS-UTF8", "NAMES", "UTF-8 long file names for DOS programs", 0x0100, DOS_UTF8Names_Available, DOS_UTF8Names_Call, 0, 0, 0 },
};
static const size_t amis_provider_count = sizeof(amis_providers)/sizeof(amis_providers[0]);
static const uint8_t amis_first_mux = 0xC0;   /* a choice of the emulator: the specification reserves no number */

static Bitu INT2D_Handler(void) {
	const uint8_t mux = reg_ah, fn = reg_al;
	AmisProvider *p = NULL;
	for (size_t i = 0; i < amis_provider_count; i++)
		if (amis_providers[i].mux == mux && amis_providers[i].available()) p = &amis_providers[i];
	if (p == NULL) {
		reg_al = 0x00;                          /* the number is free */
		return CBRET_NONE;
	}
	switch (fn) {
		case 0x00:                              /* installation check */
			reg_al = 0xFF;
			reg_cx = p->version;
			reg_dx = p->sigseg;
			reg_di = p->sigoff;
			break;
		case 0x01: reg_al = 0x00; break;        /* no private entry point: everything goes through INT 2Dh */
		case 0x02: reg_al = 0x01; break;        /* uninstall: not possible */
		case 0x03: case 0x05: case 0x06:        /* not a popup, no hotkeys, no device drivers */
			reg_al = 0x00;
			break;
		case 0x04:                              /* the interrupts that are hooked */
			reg_al = 0x04;
			reg_dx = amis_hooks_seg;
			reg_bx = amis_hooks_off;
			break;
		default:
			if (fn >= 0x10 && p->call(fn)) break;
			reg_al = 0x00;                      /* not implemented (07h-0Fh are reserved) */
			break;
	}
	return CBRET_NONE;
}

static void DOS_SetupAMIS(void) {
	for (size_t i = 0; i < amis_provider_count; i++) {
		AmisProvider &p = amis_providers[i];
		p.mux = (uint8_t)(amis_first_mux + i);
		std::string sig;
		sig.append(p.manufacturer).resize(8, ' ');
		std::string prod(p.product);
		prod.resize(8, ' ');
		sig += prod;
		std::string desc(p.description);
		if (desc.size() > 63) desc.resize(63);
		sig += desc;
		const PhysPt where = ROMBIOS_GetMemory((Bitu)sig.size() + 1, "AMIS signature");
		for (size_t k = 0; k < sig.size(); k++) phys_writeb(where + (PhysPt)k, (uint8_t)sig[k]);
		phys_writeb(where + (PhysPt)sig.size(), 0);
		p.sigseg = (uint16_t)(where >> 4);
		p.sigoff = (uint16_t)(where & 15);
	}
	call_int2d = CALLBACK_Allocate();
	CALLBACK_Setup(call_int2d, &INT2D_Handler, CB_IRET, "DOS Int 2d (AMIS)");
	RealSetVec(0x2D, CALLBACK_RealPointer(call_int2d));
	/* the list of hooked interrupts of AL=04h: the number and the offset of the handler, the last one is 2Dh itself */
	const RealPt h = CALLBACK_RealPointer(call_int2d);
	const PhysPt where = ROMBIOS_GetMemory(3, "AMIS hooks");
	phys_writeb(where + 0, 0x2D);
	phys_writew(where + 1, RealOff(h));
	amis_hooks_seg = (uint16_t)(where >> 4);
	amis_hooks_off = (uint16_t)(where & 15);
}

static std::string DOS_Utf8Valid(const std::string &s) {
	/* the text as valid UTF-8: every byte that is not part of a valid sequence becomes U+FFFD */
	std::string out;
	size_t i = 0;
	while (i < s.size()) {
		const unsigned char c = (unsigned char)s[i];
		size_t n = 0;
		uint32_t cp = 0;
		if (c < 0x80) { out += (char)c; i++; continue; }
		else if (c >= 0xC2 && c <= 0xDF) { n = 1; cp = c & 0x1F; }
		else if (c >= 0xE0 && c <= 0xEF) { n = 2; cp = c & 0x0F; }
		else if (c >= 0xF0 && c <= 0xF4) { n = 3; cp = c & 0x07; }
		bool ok = n != 0;
		if (ok) {
			for (size_t k = 1; k <= n; k++) {
				if (i + k >= s.size() || ((unsigned char)s[i + k] & 0xC0) != 0x80) { ok = false; break; }
				cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
			}
		}
		if (ok && ((n == 2 && cp < 0x800) || (n == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF))) ok = false;
		if (ok) { out.append(s, i, n + 1); i += n + 1; }
		else { out += "\xEF\xBF\xBD"; i++; }
	}
	return out;
}


static Bitu INT2A_Handler(void) {
	return CBRET_NONE;
}

extern std::string strPasteBuffer;
extern bool clipboard_dosapi, swapad;
extern RealPt DOS_DriveDataListHead;       // INT 2Fh AX=0803h DRIVER.SYS drive data table list
extern uint16_t seg_win_startup_info;
void PasteClipboard(bool bPressed);
#if !defined(OSFREE)
RealPt Get_EMS_vm86control();
#endif

// INT 2F
char regpath[CROSS_LEN+1]="C:\\WINDOWS\\SYSTEM.DAT";
static bool DOS_MultiplexFunctions(void) {
    char name[256];
	switch (reg_ax) {
    case 0x0800:    /* DRIVER.SYS function */
    case 0x0801:    /* DRIVER.SYS function */
    case 0x0802:    /* DRIVER.SYS function */
        LOG(LOG_DOSMISC,LOG_DEBUG)("Unhandled DRIVER.SYS call AX=%04x BX=%04x CX=%04x DX=%04x BP=%04x",reg_ax,reg_bx,reg_cx,reg_dx,reg_bp);
        break;
    case 0x0803:    /* DRIVER.SYS function */
        LOG(LOG_DOSMISC,LOG_DEBUG)("Unhandled DRIVER.SYS call AX=%04x BX=%04x CX=%04x DX=%04x BP=%04x",reg_ax,reg_bx,reg_cx,reg_dx,reg_bp);
        // FIXME: Windows 95 SCANDISK.EXE relies on the drive data table list pointer provided by this call.
        //        Returning DS:DI unmodified or set to 0:0 will only send it off into the weeds chasing random data
        //        as a linked list. However looking at the code DI=0xFFFF is sufficient to prevent that until
        //        DOSBox-X emulates DRIVER.SYS functions and provides the information it expects according to RBIL.
        //        BUT, Windows 95 setup checks if the pointer is NULL, and considers 0:FFFF valid >_<.
        //        It's just easier to return a pointer to a dummy table.
        //        [http://www.ctyme.com/intr/rb-4283.htm]
        SegSet16(ds,DOS_DriveDataListHead >> 16);
        reg_di = DOS_DriveDataListHead;
        break;
	/* ert, 20100711: Locking extensions */
    case 0x1000:    /* SHARE.EXE installation check */
        if (enable_share_exe) {
            reg_al = 0xff; /* Report that share.exe is installed. Of course not all SHARE functions are emulated. */
        }
        return true;
	case 0x1216:	/* GET ADDRESS OF SYSTEM FILE TABLE ENTRY */
		/* Apparently used by Dunkle Schatten 2 for whatever reason */
		// reg_bx is a system file table entry, should coincide with
		// the file handle so just use that
		LOG(LOG_DOSMISC,LOG_ERROR)("Some BAD filetable call used bx=%X",reg_bx);
		if(reg_bx <= DOS_FILES) CALLBACK_SCF(false);
		else CALLBACK_SCF(true);
		if (reg_bx<16) {
			/* Assume the first table is valid */
			RealPt sftrealpt=mem_readd(Real2Phys(dos_infoblock.GetPointer())+4);
			PhysPt sftptr=Real2Phys(sftrealpt);

			/* The SFT table is not one monolithic table, but is split across
			 * smaller table "pieces" connected by a linked list */
			unsigned int rel_entry = reg_bx;

//DEBUG
//			LOG_MSG("handle=%u rel=%u initsft=%08x",reg_bx,rel_entry,(unsigned int)sftrealpt);

			while (1) {
				/* DWORD +0 <next link or 0xFFFFFFFF>
				 * WORD  +4 <number of entries in table> */
				uint16_t tblsize = mem_readw(sftptr+4);

				if (rel_entry < tblsize) break;

				rel_entry -= tblsize;
				sftrealpt = mem_readd(sftptr);
				if (sftrealpt == 0 || (sftrealpt & 0xFFFF) == 0xFFFF/*According to RBIL, confirmed in MS-DOS: only the offset is checked for 0xFFFF to end the list*/) {
					CALLBACK_SCF(true);
					return true;
				}
				sftptr=Real2Phys(sftrealpt);

//DEBUG
//				LOG_MSG("handle=%u rel=%u nextsft=%08x",reg_bx,rel_entry,(unsigned int)sftrealpt);
			}

			uint32_t sftofs = SftHeaderSize + rel_entry*DOS_SftEntrySize();

//DEBUG
//			LOG_MSG("handle=%u rel=%u finalsft=%08x",reg_bx,rel_entry,(unsigned int)sftrealpt);

			if (Files[reg_bx]) mem_writeb(sftptr+sftofs, (uint8_t)(Files[reg_bx]->refCtr));
			else mem_writeb(sftptr+sftofs,0);

			if (!Files[reg_bx]) return true;

			uint32_t handle=RealHandle(reg_bx);
			if (handle>=DOS_FILES) {
				mem_writew(sftptr+sftofs+0x02,0x02);	// file open mode
				mem_writeb(sftptr+sftofs+0x04,0x00);	// file attribute
				mem_writew(sftptr+sftofs+0x05,Files[reg_bx]->GetInformation());	// device info word
				mem_writed(sftptr+sftofs+0x07,0);		// device driver header
				mem_writew(sftptr+sftofs+0x0d,0);		// packed time
				mem_writew(sftptr+sftofs+0x0f,0);		// packed date
				mem_writew(sftptr+sftofs+0x11,0);		// size
				mem_writew(sftptr+sftofs+0x15,0);		// current position
			} else {
				uint8_t drive=Files[reg_bx]->GetDrive();

				mem_writew(sftptr+sftofs+0x02,(uint16_t)(Files[reg_bx]->flags&3));	// file open mode
				mem_writeb(sftptr+sftofs+0x04,(uint8_t)(Files[reg_bx]->attr));		// file attribute
				mem_writew(sftptr+sftofs+0x05,0x40|drive);							// device info word
				mem_writed(sftptr+sftofs+0x07,RealMake(dos.tables.dpb,drive*dos.tables.dpb_size));	// dpb of the drive
				mem_writew(sftptr+sftofs+0x0d,Files[reg_bx]->time);					// packed file time
				mem_writew(sftptr+sftofs+0x0f,Files[reg_bx]->date);					// packed file date
				uint32_t curpos=0;
				Files[reg_bx]->Seek(&curpos,DOS_SEEK_CUR);
				uint32_t endpos=0;
				Files[reg_bx]->Seek(&endpos,DOS_SEEK_END);
				mem_writed(sftptr+sftofs+0x11,endpos);		// size
				mem_writed(sftptr+sftofs+0x15,curpos);		// current position
				Files[reg_bx]->Seek(&curpos,DOS_SEEK_SET);
			}

			// fill in filename in fcb style
			// (space-padded name (8 chars)+space-padded extension (3 chars))
			const char* filename=(const char*)Files[reg_bx]->GetName();
			if (strrchr_dbcs((char *)filename,'\\')) filename=strrchr_dbcs((char *)filename,'\\')+1;
			if (strrchr(filename,'/')) filename=strrchr(filename,'/')+1;
			if (!filename) return true;
			const char* dotpos=strrchr(filename,'.');
			if (dotpos) {
				dotpos++;
				size_t nlen=strlen(filename);
				size_t extlen=strlen(dotpos);
				Bits nmelen=(Bits)nlen-(Bits)extlen;
				if (nmelen<1) return true;
				nlen-=(extlen+1);

				if (nlen>8) nlen=8;
				size_t i;

				for (i=0; i<nlen; i++)
					mem_writeb((PhysPt)(sftptr+sftofs+0x20u+i),(unsigned char)filename[i]);
				for (i=nlen; i<8; i++)
					mem_writeb((PhysPt)(sftptr+sftofs+0x20u+i),(unsigned char)' ');
				
				if (extlen>3) extlen=3;
				for (i=0; i<extlen; i++)
					mem_writeb((PhysPt)(sftptr+sftofs+0x28u+i),(unsigned char)dotpos[i]);
				for (i=extlen; i<3; i++)
					mem_writeb((PhysPt)(sftptr+sftofs+0x28u+i),(unsigned char)' ');
			} else {
				size_t i;
				size_t nlen=strlen(filename);
				if (nlen>8) nlen=8;
				for (i=0; i<nlen; i++)
					mem_writeb((PhysPt)(sftptr+sftofs+0x20u+i),(unsigned char)filename[i]);
				for (i=nlen; i<11; i++)
					mem_writeb((PhysPt)(sftptr+sftofs+0x20u+i),(unsigned char)' ');
			}

			SegSet16(es,RealSeg(sftrealpt));
			reg_di=RealOff(sftrealpt+sftofs);
			reg_ax=0xc000;

		}
		return true;
    case 0x1300:
    case 0x1302:
        reg_ax=0;
        return true;
    case 0x1611:    /* Get shell parameters */
        if (dos.version.major < 7) return false;
        SegSet16(ds, RealSeg(dos7_primary_shell_name));
        reg_ax = 0;
        reg_bx = 0;
        reg_dx = RealOff(dos7_primary_shell_name);
        reg_si = RealOff(dos7_primary_shell_command_tail);
        return true;
    case 0x1612:
		if (dos.version.major < 7) return false;
        reg_ax=0;
        name[0]=1;
        name[1]=0;
        MEM_BlockWrite(SegPhys(es)+reg_bx,name,0x20);
        return true;
    case 0x1613:    /* Get SYSTEM.DAT path */
		if (dos.version.major < 7) return false;
        strcpy(name,regpath);
        MEM_BlockWrite(SegPhys(es)+reg_di,name,(Bitu)(strlen(name)+1));
        reg_ax=0;
        reg_cx=(uint16_t)strlen(name);
        return true;
    case 0x1614:    /* Set SYSTEM.DAT path */
		if (dos.version.major < 7) return false;
        MEM_StrCopy(SegPhys(es)+reg_di,regpath,CROSS_LEN+1);
        reg_ax=0;
        return true;
    case 0x1600:    /* Windows enhanced mode installation check */
        // Leave AX as 0x1600, indicating that neither Windows 3.x enhanced mode, Windows/386 2.x
        // nor Windows 95 are running, nor is XMS version 1 driver installed
		if (!control->SecureMode() && ((reg_sp == 0xFFF6 && mem_readw(SegPhys(ss)+reg_sp) == 0x142A) || (reg_sp == 0xFF88 && mem_readw(SegPhys(ss)+reg_sp) == 0xFF9D) || RunningProgram == "DOSCLIP" || RunningProgram == "TOCLIP")) // Hack for DOSCLIP/TOCLIP
			reg_ax = 0x301;
        return true;
	case 0x1605:	/* Windows init broadcast */
#if !defined(OSFREE)
		if (enable_a20_on_windows_init) {
			/* This hack exists because Windows 3.1 doesn't seem to enable A20 first during an
			 * initial critical period where it assumes it's on, prior to checking and enabling/disabling it.
			 *
			 * Note that Windows 3.1 also makes this mistake in Standard/286 mode, but it doesn't even
			 * make this callout, so this hack is useless unless you are using Enhanced/386 mode.
			 * If you want to run Windows 3.1 Standard mode with a20=mask you will have to run builtin
			 * command "a20gate on" to turn on the A20 gate prior to starting Windows. */
			LOG_MSG("Enabling A20 gate for Windows in response to INIT broadcast");
			XMS_EnableA20(true);
		}
#endif

		/* TODO: Maybe future parts of DOSBox-X will do something with this */
		/* TODO: Don't show this by default. Show if the user wants it by a) setting something to "true" in dosbox-x.conf or b) running a builtin command in Z:\ */
		LOG_MSG("DEBUG: INT 2Fh Windows 286/386 DOSX init broadcast issued (ES:BX=%04x:%04x DS:SI=%04x:%04x CX=%04x DX=%04x DI=%04x(aka version %u.%u))",
			SegValue(es),reg_bx,
			SegValue(ds),reg_si,
			reg_cx,reg_dx,reg_di,
			reg_di>>8,reg_di&0xFF);
		if (reg_dx & 0x0001)
			LOG_MSG(" [286 DOS extender]");
		else
			LOG_MSG(" [Enhanced mode]");
		LOG_MSG("\n");

		/* NTS: The way this protocol works, is that when you (the program hooking this call) receive it,
		 *      you first pass the call down to the previous INT 2Fh handler with registers unmodified,
		 *      and then when the call unwinds back up the chain, THEN you modify the results to notify
		 *      yourself to Windows. So logically, since we're the DOS kernel at the end of the chain,
		 *      we should still see ES:BX=0000:0000 and DS:SI=0000:0000 and CX=0000 unmodified from the
		 *      way the Windows kernel issued the call. If that's not the case, then we need to issue
		 *      a warning because some bastard on the call chain is ruining it for all of us. */
		if (SegValue(es) != 0 || reg_bx != 0 || SegValue(ds) != 0 || reg_si != 0 || reg_cx != 0) {
			LOG_MSG("WARNING: Some registers at this point (the top of the call chain) are nonzero.\n");
			LOG_MSG("         That means a TSR or other entity has modified registers on the way down\n");
			LOG_MSG("         the call chain. The Windows init broadcast is supposed to be handled\n");
			LOG_MSG("         going down the chain by calling the previous INT 2Fh handler with registers\n");
			LOG_MSG("         unmodified, and only modify registers on the way back up the chain!\n");
		}

		// Dummy data is required for the Microsoft version of Japanese Windows 3.1 in enhanced mode.
		if(IS_DOSV && (reg_dx & 0x0001) == 0) {
			real_writew(seg_win_startup_info, 0x02, reg_bx);
			real_writew(seg_win_startup_info, 0x04, SegValue(es));
			SegSet16(es, seg_win_startup_info);
			reg_bx = 0;
		}

#if !defined(OSFREE)
		/* If EMS emulation is providing VCPI and it is enabled (the system is in vm86 mode),
		 * provide Windows a callback function to control it */
		{
			RealPt p = Get_EMS_vm86control();
			if (p != 0) {
				SegSet16(ds,p >> 16u);
				reg_si = p & 0xFFFFu;
				LOG_MSG("DEBUG: Providing Windows our VCPI vm86 control entry point 0x%lx",(unsigned long)p);
			}
		}
		/* the ASPI manager has a virtual device driver for Windows in enhanced mode */
		ASPI_WindowsStart((reg_dx & 0x0001) == 0);
#endif

		return false; /* pass it on to other INT 2F handlers */
	case 0x1606:	/* Windows exit broadcast */
		/* TODO: Maybe future parts of DOSBox-X will do something with this */
		/* TODO: Don't show this by default. Show if the user wants it by a) setting something to "true" in dosbox-x.conf or b) running a builtin command in Z:\ */
		LOG_MSG("DEBUG: INT 2Fh Windows 286/386 DOSX exit broadcast issued (DX=0x%04x)",reg_dx);
		if (reg_dx & 0x0001)
			LOG_MSG(" [286 DOS extender]");
		else
			LOG_MSG(" [Enhanced mode]");
		LOG_MSG("\n");
		return false; /* pass it on to other INT 2F handlers */
	case 0x1607:
		/* TODO: Don't show this by default. Show if the user wants it by a) setting something to "true" in dosbox-x.conf or b) running a builtin command in Z:\
		 *       Additionally, if the user WANTS to see every invocation of the IDLE call, then allow them to enable that too */
		if (reg_bx != 0x18) { /* don't show the idle call. it's used too often */
			const char *str = Win_NameThatVXD(reg_bx);

			if (str == NULL) str = "??";
			LOG_MSG("DEBUG: INT 2Fh Windows virtual device '%s' callout (BX(deviceID)=0x%04x CX(function)=0x%04x)\n",
				str,reg_bx,reg_cx);
		}

		if (reg_bx == 0x15) { /* DOSMGR */
			switch (reg_cx) {
				case 0x0000:		// query instance
					reg_cx = 0x0001;
					reg_dx = 0x50;		// dos driver segment
					SegSet16(es,0x50);	// patch table seg
					reg_bx = 0x60;		// patch table ofs
					return true;
				case 0x0001:		// set patches
					reg_ax = 0xb97c;
					reg_bx = (reg_dx & 0x16);
					reg_dx = 0xa2ab;
					return true;
				case 0x0003:		// get size of data struct
					if (reg_dx==0x0001) {
						// CDS size requested
						reg_ax = 0xb97c;
						reg_dx = 0xa2ab;
						reg_cx = 0x000e;	// size
					}
					return true;
				case 0x0004:		// instanced data
					reg_dx = 0;		// none
					return true;
				case 0x0005:		// get device driver size
					reg_ax = 0;
					reg_dx = 0;
					return true;
				default:
					return false;
			}
		}
		else if (reg_bx == 0x18) { /* VMPoll (idle) */
			return true;
		}
		else return false;
	case 0x160A:
	{
		std::string psp_name;
		DOS_MCB psp_mcb(dos.psp()-1);
		psp_name = psp_mcb.GetFileName();
		// Report Windows version 4.0 (95) to PEDIT and NESTICLE x.xx so that they use LFN when available
		if (uselfn && (psp_name == "PEDIT" || psp_name == "PEDITLGT" || ((psp_name == "EDIT" || reg_sp/0x100 == 0xF) && mem_readw(SegPhys(ss)+reg_sp) == 0x4A) || psp_name == "NESTICLE" || (reg_sp == 0x220A && mem_readw(SegPhys(ss)+reg_sp)/0x100 == 0x1F))) {
			reg_ax = 0;
			reg_bx = 0x400;
			reg_cx = 2;
			return true;
		}
		return false;
	}
	case 0x1680:	/*  RELEASE CURRENT VIRTUAL MACHINE TIME-SLICE */
    {
        static const bool idle_enabled = ((Section_prop*)control->GetSection("dos"))->Get_bool("dos idle api");
        if (idle_enabled) {
            CPU_STI();
            CPU_HLT(reg_eip);
            reg_al = 0;
        }
		return true;
    }
	case 0x1689:	/*  Kernel IDLE CALL */
	case 0x168f:	/*  Close awareness crap */
	   /* Removing warning */
		return true;
	case 0x1700:
		if(control->SecureMode()||!clipboard_dosapi) return false;
        {
			static constexpr std::array<const char*, 7> blacklisted {
				"DEFRAG", "DISKEDIT", "NDD", "NDIAGS", "UNERASE", "UNFORMAT", "WINCHECK"
			};
            std::string psp_name;
            DOS_MCB psp_mcb(dos.psp()-1);
            psp_name = psp_mcb.GetFileName();
	    	// NTS: DEFRAG.EXE for MS-DOS 6.22 assumes Windows is running if this call responds affirmatively, because it would mean WINOLDAP is resident.
            for (auto prog : blacklisted) if (psp_name == prog) return false;
            // Special case for INSTALL/INSTALLD
            if (((psp_name == "INSTALL" || psp_name == "INSTALLD") && reg_sp >= 0xD000 && mem_readw(SegPhys(ss)+reg_sp)/0x100 == 0x1E)) return false;
        }
		reg_al = 1;
		reg_ah = 1;
		return true;
	case 0x1701:
		if(control->SecureMode()||!clipboard_dosapi) return false;
#if defined(WIN32)
		reg_ax=0;
		if (OpenClipboard(NULL)) {
			reg_ax=1;
			CloseClipboard();
		}
#else
		reg_ax=1;
#endif
		return true;
	case 0x1702:
		if(control->SecureMode()||!clipboard_dosapi) return false;
		reg_ax=0;
#if defined(WIN32)
		if (OpenClipboard(NULL)) {
			reg_ax=EmptyClipboard()?1:0;
			CloseClipboard();
		}
#elif defined(C_SDL2)
        SDL_SetClipboardText("");
        if (!SDL_HasClipboardText()) reg_ax=1;
#elif defined(MACOSX)
        if (SetClipboard("")) reg_ax=1;
#endif
		return true;
	case 0x1703:
		if(control->SecureMode()||!clipboard_dosapi) return false;
		reg_ax=0;
		if ((reg_dx==1||reg_dx==7) && DOS_UTF8Clipboard()) {
			/* the process asked for UTF-8 (AMIS "DOS-UTF8" "CLIPBRD"): the text is UTF-8, CR LF becomes LF, no code page */
			std::string text(reg_cx, '\0');
			MEM_BlockRead(SegPhys(es)+reg_bx,&text[0],reg_cx);
			const size_t z = text.find('\0');
			if (z != std::string::npos) text.resize(z);
			text = DOS_Utf8Valid(text);
			std::string result;
			for (size_t i=0; i<text.size(); i++) {
				if (text[i]==13 && i+1<text.size() && text[i+1]==10) continue;
				result += text[i];
			}
			if (DOS_ClipboardSetUTF8(result)) reg_ax=1;
			return true;
		}
		if ((reg_dx==1||reg_dx==7)
#if defined(WIN32)
        &&OpenClipboard(NULL)) {
			char *text, *buffer;
			text = new char[reg_cx];
			MEM_StrCopy(SegPhys(es)+reg_bx,text,reg_cx);
			*(text+reg_cx-1)=0;
			HGLOBAL clipbuffer;
			EmptyClipboard();
			clipbuffer = GlobalAlloc(GMEM_DDESHARE, strlen(text)+1);
			buffer = (char*)GlobalLock(clipbuffer);
			strcpy(buffer, text);
			delete[] text;
			GlobalUnlock(clipbuffer);
			SetClipboardData(reg_dx==1?CF_TEXT:CF_OEMTEXT,clipbuffer);
			reg_ax++;
			CloseClipboard();
#elif defined(C_SDL2) || defined(MACOSX)
        ) {
			char *text = new char[reg_cx];
			MEM_StrCopy(SegPhys(es)+reg_bx,text,reg_cx);
            std::istringstream iss(text);
            std::string result="";
            for (std::string token; std::getline(iss, token); ) {
                if (token.size() && token.back() == 13) token.pop_back();
                char* uname = CodePageGuestToHost(token.c_str());
                result+=(uname!=NULL?std::string(uname):token)+std::string(1, 10);
            }
            if (result.size()&&result.back()==10) result.pop_back();
#if defined(C_SDL2)
            if (SDL_SetClipboardText(result.c_str()) == 0) reg_ax++;
#else
            if (SetClipboard(result)) reg_ax++;
#endif
#else
        ) {
#endif
		}
		return true;
	case 0x1704:
		if(control->SecureMode()||!clipboard_dosapi) return false;
		reg_ax=0;
		if ((reg_dx==1||reg_dx==7) && DOS_UTF8Clipboard()) {
			std::string text;
			if (DOS_Clipboard_UTF8Text(text)) {
				const uint32_t size = (uint32_t)text.size() + 1;
				reg_ax=(uint16_t)size;
				reg_dx=(uint16_t)(size/65536);
			} else
				reg_dx=0;
			return true;
		}
		if ((reg_dx==1||reg_dx==7)
#if defined(WIN32)
        &&OpenClipboard(NULL)) {
			if (HANDLE text = GetClipboardData(reg_dx==1?CF_TEXT:CF_OEMTEXT)) {
				reg_ax=(uint16_t)strlen((char *)text)+1;
				reg_dx=(uint16_t)((strlen((char *)text)+1)/65536);
			} else
				reg_dx=0;
			CloseClipboard();
#else
        ) {
            swapad=false;
            PasteClipboard(true);
            swapad=true;
            uint32_t size = 0, extra = 0;
            unsigned char head, last=13;
            uint8_t *text;
            for (size_t i=0; i<strPasteBuffer.length(); i++) if (strPasteBuffer[i]==10||strPasteBuffer[i]==13) extra++;
            if (strPasteBuffer.length() && (text = (uint8_t *)malloc(strPasteBuffer.length()+extra))) {
                while (strPasteBuffer.length()) {
                    head = strPasteBuffer[0];
                    if (head == 10 && last != 13) text[size++] = 13;
                    if (head > 31 || head == 9 || head == 10 || head == 13) text[size++] = head;
                    if (head == 13 && (strPasteBuffer.length() < 2 || strPasteBuffer[1] != 10)) text[size++] = 10;
                    strPasteBuffer = strPasteBuffer.substr(1, strPasteBuffer.length());
                    last = head;
                }
				text[size]=0;
				reg_ax=(uint16_t)size;
				reg_dx=(uint16_t)(size/65536);
				free(text);
			} else
				reg_dx=0;
#endif
		}
		return true;
	case 0x1705:
		if(control->SecureMode()||!clipboard_dosapi) return false;
		reg_ax=0;
		if ((reg_dx==1||reg_dx==7) && DOS_UTF8Clipboard()) {
			std::string text;
			if (DOS_Clipboard_UTF8Text(text)) {
				MEM_BlockWrite(SegPhys(es)+reg_bx,text.c_str(),(Bitu)text.size()+1);
				reg_ax=1;
			}
			return true;
		}
		if ((reg_dx==1||reg_dx==7)
#if defined(WIN32)
        &&OpenClipboard(NULL)) {
			if (HANDLE text = GetClipboardData(reg_dx==1?CF_TEXT:CF_OEMTEXT)) {
				MEM_BlockWrite(SegPhys(es)+reg_bx,text,(Bitu)(strlen((char *)text)+1));
				reg_ax++;
			}
			CloseClipboard();
#else
        ) {
            swapad=false;
            PasteClipboard(true);
            swapad=true;
            uint32_t size = 0, extra = 0;
            unsigned char head, last=13;
            uint8_t *text;
            for (size_t i=0; i<strPasteBuffer.length(); i++) if (strPasteBuffer[i]==10||strPasteBuffer[i]==13) extra++;
            if (strPasteBuffer.length() && (text = (uint8_t *)malloc(strPasteBuffer.length()+extra))) {
                while (strPasteBuffer.length()) {
                    head = strPasteBuffer[0];
                    if (head == 10 && last != 13) text[size++] = 13;
                    if (head > 31 || head == 9 || head == 10 || head == 13) text[size++] = head;
                    if (head == 13 && (strPasteBuffer.length() < 2 || strPasteBuffer[1] != 10)) text[size++] = 10;
                    strPasteBuffer = strPasteBuffer.substr(1, strPasteBuffer.length());
                    last = head;
                }
				text[size]=0;
				MEM_BlockWrite(SegPhys(es)+reg_bx,text,(Bitu)(size+1));
				reg_ax++;
				free(text);
            }
#endif
		}
		return true;
	case 0x1708:
		if(control->SecureMode()||!clipboard_dosapi) return false;
		reg_ax=1;
#if defined(WIN32)
		CloseClipboard();
#endif
		return true;
    case 0x1a00:    /* ANSI.SYS installation check (MS-DOS 4.0 or higher) */
        if (IS_PC98_ARCH) {
            /* NTS: PC-98 MS-DOS has ANSI handling directly within the kernel HOWEVER it does NOT
             *      respond to this INT 2Fh call. */
            return true;
        }
        else if (ANSI_SYS_installed()) {
            /* See also: [http://www.delorie.com/djgpp/doc/rbinter/id/71/46.html] */
            /* Reported behavior was confirmed with ANSI.SYS loaded on a Windows 95 MS-DOS boot disk, result AX=1AFF */
            reg_al = 0xFF; /* DOSBox/DOSBox-X console device emulates ANSI.SYS, so respond like it's installed */
            return true;
        }
        else {
            /* MS-DOS without ANSI.SYS loaded doesn't modify any registers in response to this call. */
            return true;
        }
	case 0xb800:																	// Network - installation check
        if (!enable_network_redirector) return false;
		reg_al = 1;																	// Installed
		reg_bx = 8;																	// Bit 3 - redirector
		break;
	case 0xb809:																	// Network - get version
        if (!enable_network_redirector) return false;
		reg_ax = 0x0201;															// Major-minor version as returned by NTVDM-Windows XP
		break;
    case 0x4680:    /* Windows v3.0 check */
        // Leave AX as 0x4680, indicating that Windows 3.0 is not running in real (/R) or standard (/S) mode,
        // nor is DOS 5 DOSSHELL active
        return true;
	case 0x4a01: {	/* Query free hma space */
		uint32_t limit = DOS_HMA_LIMIT();

		if (limit == 0) {
			/* TODO: What does MS-DOS prior to v5.0? */
			reg_bx = 0;
			reg_di = 0xFFFF;
			SegSet16(es,0xFFFF);
			LOG(LOG_DOSMISC,LOG_DEBUG)("HMA query: rejected");
			return true;
		}

		uint32_t start = DOS_HMA_FREE_START();
		reg_bx = limit - start; /* free space in bytes */
		SegSet16(es,0xffff);
		reg_di = (start + 0x10) & 0xFFFF;
		LOG(LOG_DOSMISC,LOG_DEBUG)("HMA query: start=0x%06x limit=0x%06x free=0x%06x -> bx=%u %04x:%04x",
			start,limit,DOS_HMA_GET_FREE_SPACE(),(int)reg_bx,(int)SegValue(es),(int)reg_di);
		} return true;
	case 0x4a02: {	/* ALLOCATE HMA SPACE */
		uint32_t limit = DOS_HMA_LIMIT();

		if (limit == 0) {
			/* TODO: What does MS-DOS prior to v5.0? */
			reg_bx = 0;
			reg_di = 0xFFFF;
			SegSet16(es,0xFFFF);
			LOG(LOG_DOSMISC,LOG_DEBUG)("HMA allocation: rejected");
			return true;
		}

		/* NTS: According to RBIL, Windows 95 adds a deallocate function and changes HMA allocation up to follow a
		 *      MCB chain structure. Which is something we're probably not going to add for awhile. */
		/* FIXME: So, according to Ralph Brown Interrupt List, MS-DOS 5 and 6 liked to round up to the next paragraph? */
		if (dos.version.major < 7 && (reg_bx & 0xF) != 0)
			reg_bx = (reg_bx + 0xF) & (~0xF);

		uint32_t start = DOS_HMA_FREE_START();
		if ((start+reg_bx) > limit) {
			LOG(LOG_DOSMISC,LOG_DEBUG)("HMA allocation: rejected (not enough room) for %u bytes (0x%x + 0x%x > 0x%x)",reg_bx,
                (unsigned int)start,(unsigned int)reg_bx,(unsigned int)limit);
			reg_bx = 0;
			reg_di = 0xFFFF;
			SegSet16(es,0xFFFF);
			return true;
		}

		/* convert the start to segment:offset, normalized to FFFF:offset */
		reg_di = (start + 0x10) & 0xFFFF;
		SegSet16(es,0xFFFF);

		/* let HMA emulation know what was claimed */
		LOG(LOG_DOSMISC,LOG_DEBUG)("HMA allocation: %u bytes at FFFF:%04x",reg_bx,reg_di);
		DOS_HMA_CLAIMED(reg_bx);
		} return true;
    case 0x4a10: { /* Microsoft SmartDrive (SMARTDRV) API */
        LOG(LOG_DOSMISC,LOG_DEBUG)("Unhandled SMARTDRV call AX=%04x BX=%04x CX=%04x DX=%04x BP=%04x",reg_ax,reg_bx,reg_cx,reg_dx,reg_bp);
	    } return true;
    case 0x4a11: { /* Microsoft DoubleSpace (DBLSPACE.BIN) API */
        LOG(LOG_DOSMISC,LOG_DEBUG)("Unhandled DBLSPACE call AX=%04x BX=%04x CX=%04x DX=%04x BP=%04x",reg_ax,reg_bx,reg_cx,reg_dx,reg_bp);
	    } return true;
    case 0x4a16:    /* Open bootlog */
        return true;
    case 0x4a17:    /* Write bootlog */
        MEM_StrCopy(SegPhys(ds)+reg_dx,name,255);
        LOG_MSG("BOOTLOG: %s\n",name);
        return true;
    case 0x4a18:    /* Close bootlog */
        return true;
	case 0x4a33:	/* Check MS-DOS Version 7 */
		if (dos.version.major > 6) {
			reg_ax=0;
			return true;
		}
    }

	return false;
}

/* MS-DOS's handler for a divide error writes its message on the console and ends the program.
 * CON is written directly, the way the shell writes its own messages, so that neither a
 * program's redirection nor its open-file table can keep the line out; MS-DOS 6.22 keeps it out
 * of a "> file" redirection too. */
static Bitu INT0_Handler(void) {
	int WriteOut_NoParsing_Internal(const char * format, bool dbcs, bool direct_con);
	extern char appname[], appargs[];
	extern bool dos_program_running;

	const uint16_t pspseg = dos.psp();
	WriteOut_NoParsing_Internal("Divide overflow\r\n", false, true);
	DOS_Terminate(pspseg, false, 0);
	/* DOS_Terminate leaves a process that is its own parent, as the shell's PSP is: there is no
	 * parent to go back to, and the IRET that follows runs the dividing instruction again. */
	if (dos.psp() == pspseg) return CBRET_NONE;
	dos_program_running = false;
	*appname = 0;
	*appargs = 0;
	return CBRET_NONE;
}

void DOS_SetupMisc(void) {
	/* A divide error reaches a real-mode guest as INT 00h. Left at the BIOS callback stub it
	 * only logs and IRETs, and an IRET after a fault runs the instruction that faulted again,
	 * so the program never ends. A DOS started again after a teardown that was skipped keeps the
	 * slot it already owns. */
	if (!call_int0) {
		call_int0=CALLBACK_Allocate();
		CALLBACK_Setup(call_int0,&INT0_Handler,CB_IRET,"DOS Int 0 divide error");
	}
	RealSetVec(0x00,CALLBACK_RealPointer(call_int0));
	const auto shell_segment = DOS_GetMemory(3, "MS-DOS 7 shell parameters");
	dos7_primary_shell_name = RealMake(shell_segment, 0);
	dos7_primary_shell_command_tail = RealMake(shell_segment, 0x10);
	static constexpr char primary_shell_name[] = "COMMAND.COM";
	static constexpr char primary_shell_command_tail[] = "/P /D /K AUTOEXEC";
	MEM_BlockWrite(Real2Phys(dos7_primary_shell_name), primary_shell_name, sizeof(primary_shell_name));
	mem_writeb(Real2Phys(dos7_primary_shell_command_tail), sizeof(primary_shell_command_tail) - 1);
	MEM_BlockWrite(
        Real2Phys(dos7_primary_shell_command_tail) + 1,
        primary_shell_command_tail,
        sizeof(primary_shell_command_tail)
    );

	/* Setup the dos multiplex interrupt */
	call_int2f=CALLBACK_Allocate();
	CALLBACK_Setup(call_int2f,&INT2F_Handler,CB_IRET,"DOS Int 2f");
	RealSetVec(0x2f,CALLBACK_RealPointer(call_int2f));
	DOS_AddMultiplexHandler(DOS_MultiplexFunctions);
	/* Setup the dos network interrupt */
	call_int2a=CALLBACK_Allocate();
	CALLBACK_Setup(call_int2a,&INT2A_Handler,CB_IRET,"DOS Int 2a");
	RealSetVec(0x2A,CALLBACK_RealPointer(call_int2a));
	/* the alternate multiplex interrupt: the DOS-UTF8 providers */
	DOS_SetupAMIS();
}

void CALLBACK_DeAllocate(Bitu in);

void DOS_UninstallMisc(void) {
	/* vector 00h goes back to the BIOS stub even for LOADLIN, whose kernel must not be reached
	 * through a divide error while it is disabled */
	if (call_int0) {
		extern Bitu call_default;
		RealSetVec(0x00,CALLBACK_RealPointer(call_default));
		CALLBACK_DeAllocate(call_int0);
		call_int0=0;
	}
    if (RunningProgram == "LOADLIN") return;
	/* these vectors shouldn't exist when booting a guest OS */
	if (call_int2d) {
		RealSetVec(0x2d,0);
		CALLBACK_DeAllocate(call_int2d);
		call_int2d=0;
	}
	if (call_int2a) {
		RealSetVec(0x2a,0);
		CALLBACK_DeAllocate(call_int2a);
		call_int2a=0;
	}
	if (call_int2f) {
		RealSetVec(0x2f,0);
		CALLBACK_DeAllocate(call_int2f);
		call_int2f=0;
	}
}
