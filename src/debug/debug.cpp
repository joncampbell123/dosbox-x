/*
 *  Copyright (C) 2002-2020  The DOSBox Team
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
#if C_DEBUG
#include <cctype>
#include <cstdint>
#include <cstring>
#include <ios>
#include <list>
#include <vector>
#include <fstream>
#include <iomanip>
#include <string>
#include <sstream>
#include <typeinfo>
using namespace std;

#if defined(__GNUC__) && !defined(__clang__)
// GCC incorrectly reports an uninitialized matcher in the bundled GoogleMock
// test sources when they are compiled into this translation unit.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include "../../tests/tests.h"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "debug.h"
#if defined(C_DOSBOX_AGENT)
#include "agent/agent_bridge.h"
#endif
#include "cross.h" //snprintf
#include "fpu.h"
#include "fpu_state.h"
#include "logging.h"
#include "bios.h"
#include "timer.h"
#include "video.h"
#include "vga.h"
#include "mapper.h"
#include "pc98_gdc.h"
#include "callback.h"
#include "inout.h"
#include "paging.h"
#include "cpu_state.h"
#include "debug_inc.h"
#include "../cpu/lazyflags.h"
#include "control.h"

#include "debug_mcp.h"

bool Clear_SYSENTER_Debug();
bool Toggle_BreakSYSEnter();
bool Toggle_BreakSYSExit();

#if !defined(OSFREE)
extern bool debugger_break_on_exec;
# if defined(C_DOSBOX_AGENT)
extern unsigned int debugger_box_depth;
# endif
#endif

/* [https://github.com/joncampbell123/dosbox-x/issues/1264] ncurses non-ASCII keys are outside ASCII range (start at octal 0400 == hex 0x100) */
static inline int ncurses_aware_toupper(int x) {
	if (x >= 0x00 && x <= 0xFF) return toupper(x);
	return x;
}

#ifdef WIN32
void WIN32_Console();
#else
#include <termios.h>
#include <unistd.h>
static struct termios consolesettings;
#endif
int old_cursor_state;

const char *egc_fgc_modes[4] = {
    "pattern",
    "background",
    "foreground",
    "(invalid)",
};
char *FormatDate(uint16_t year, uint8_t month, uint8_t day);
void GFX_SetTitle(int32_t cycles, int frameskip, Bits timing, bool paused);
bool pc98_pegc_linear_framebuffer_enabled(void);

bool DEBUG_HaltOnRetrace = false;

extern bool                 dos_kernel_disabled;
extern bool                 is_paused;
extern bool                 pc98_crt_mode;
extern uint8_t              GDC_display_plane;
extern uint8_t              GDC_display_plane_pending;
extern bool                 pc98_256kb_boundary;
extern bool                         gdc_5mhz_mode;
extern bool                         enable_pc98_egc;
extern bool                         enable_pc98_grcg;
extern bool                         enable_pc98_16color;
extern bool                         enable_pc98_256color;
extern bool                         enable_pc98_256color_planar;
extern bool                         enable_pc98_188usermod;
extern bool                         GDC_vsync_interrupt;
extern bool                         pc98_graphics_hide_odd_raster_200line;
extern bool                         pc98_attr4_graphic;
extern bool                         egc_enable_enable;
extern uint8_t                      pc98_gdc_tile_counter;
extern uint8_t                      pc98_gdc_modereg;
extern egc_quad                     pc98_gdc_tiles;
extern bool                         pc98_monochrome_mode;

extern uint16_t                     pc98_egc_raw_values[8];

extern uint16_t                     a1_font_load_addr;
extern uint8_t                      a1_font_char_offset;

extern egc_quad             pc98_egc_bgcm;
extern egc_quad             pc98_egc_fgcm;

extern uint8_t                     pc98_egc_access;
extern uint8_t                     pc98_egc_srcmask[2]; /* host given (Neko: egc.srcmask) */
extern uint8_t                     pc98_egc_maskef[2]; /* effective (Neko: egc.mask2) */
extern uint8_t                     pc98_egc_mask[2]; /* host given (Neko: egc.mask) */

extern uint8_t                     pc98_egc_fgc;
extern uint8_t                     pc98_egc_lead_plane;
extern uint8_t                     pc98_egc_compare_lead;
extern uint8_t                     pc98_egc_lightsource;
extern uint8_t                     pc98_egc_shiftinput;
extern uint8_t                     pc98_egc_regload;
extern uint8_t                     pc98_egc_rop;
extern uint8_t                     pc98_egc_foreground_color;
extern uint8_t                     pc98_egc_background_color;

extern bool                        pc98_egc_shift_descend;
extern uint8_t                     pc98_egc_shift_destbit;
extern uint8_t                     pc98_egc_shift_srcbit;
extern uint16_t                    pc98_egc_shift_length;

extern unsigned char        pc98_text_first_row_scanline_start;  /* port 70h */
extern unsigned char        pc98_text_first_row_scanline_end;    /* port 72h */
extern unsigned char        pc98_text_row_scanline_blank_at;     /* port 74h */
extern unsigned char        pc98_text_row_scroll_lines;          /* port 76h */
extern unsigned char        pc98_text_row_scroll_count_start;    /* port 78h */
extern unsigned char        pc98_text_row_scroll_num_lines;      /* port 7Ah */

extern uint8_t                     pc98_16col_analog_rgb_palette_index;

extern uint8_t                     pc98_pal_vga[256*3];    /* G R B    0x0..0xFF */
extern uint8_t                     pc98_pal_analog[256*3]; /* G R B    0x0..0xF */
extern uint8_t                     pc98_pal_digital[8];    /* G R B    0x0..0x7 */

extern bool logBuffSuppressConsole;
extern bool logBuffSuppressConsoleNeedUpdate;

void DEBUG_PrintGUS();
void DEBUG_PrintRTC();

// Forwards
static void DrawCode(void);
static void DrawInput(void);
static void DEBUG_RaiseTimerIrq(void);
static void SaveMemory(const char *filename, uint16_t seg, uint64_t ofs1, uint32_t num);
static void SaveMemoryBin(const char *filename, uint16_t seg, uint64_t ofs1, uint32_t num);
static void LogDEVS(void);
static void LogMCBS(void);
static void LogGDT(void);
static void LogLDT(void);
static void LogIDT(void);
static void LogXMS(void);
#if !defined(OSFREE)
static void LogEMS(void);
#endif
static void LogFNKEY(void);
static void LogPages(char* selname);
static void LogCPUInfo(void);
static void OutputVecTable(char* filename);
static void DrawVariables(void);
static void LogDOSKernMem(void);
static void LogBIOSMem(void);

extern int debuggerrun;
int debugrunmode=0;
bool runnormal=false;
bool inhibit_int_breakpoint=false;
static bool debug_cleanup=false; /* see DEBUG_CleanupBegin */

void DEBUG_DrawInput(void) {
    DrawInput();
}

uint8_t GetMonthDays(uint8_t month);
void DOS_AddDays(uint8_t days);
void DEBUG_BeginPagedContent(void);
void DEBUG_EndPagedContent(void);
Bitu MEM_PageMaskActive(void);
Bitu MEM_TotalPages(void);
Bitu MEM_PageMask(void);
void DEBUG_WarnDynamic(void);
int CPU_IsDynamicCore(void); // cpu.cpp 0=normal, 1=dynamic, 2=dynamic core with assembler

static void LogEMUMachine(void) {
    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("Emulator machine:");

    {
        const char *m = "?";
        const char *cardName = "";

        switch (machine) {
            case MCH_HERC:      m="Hercules";   break;
            case MCH_CGA:       m="CGA";        break;
            case MCH_OLIVETTI:  m="Olivetti M24"; break;
            case MCH_3270PC:    m="IBM 3270 PC"; break;
            case MCH_TANDY:     m="Tandy";      break;
            case MCH_PCJR:      m="PCjr";       break;
            case MCH_EGA:       m="EGA";        break;
            case MCH_VGA:       m="VGA";        break;
            case MCH_AMSTRAD:   m="Amstrad";    break;
            case MCH_PC98:      m="PC-98";      break;
            case MCH_FM_TOWNS:  m="FM Towns";   break;
            case MCH_MCGA:      m="MCGA";       break;
            case MCH_MDA:       m="MDA";        break;
            default:            break;
        }

        switch (svgaCard) {
            case SVGA_None:             cardName ="";                break;
            case SVGA_S3Trio:           cardName ="S3 Trio";         break;
            case SVGA_TsengET4K:        cardName ="Tseng ET4000";    break;
            case SVGA_TsengET3K:        cardName ="Tseng ET3000";    break;
            case SVGA_ParadisePVGA1A:   cardName ="Paradise PVGA1A"; break;
            case SVGA_ATI:              cardName ="ATI";             break;
            case SVGA_DOSBoxIG:         cardName ="DOSBox Integrated Graphics"; break;
        }

        DEBUG_ShowMsg("Machine: %s %s",m, cardName);
    }

    DEBUG_EndPagedContent();
}

static void LogEMUMem(void) {
    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("Emulator memory:");
    DEBUG_ShowMsg("A20 gate:                    %s",MEM_A20_Enabled() ? "ON" : "OFF");
    DEBUG_ShowMsg("CPU address bits:            %u",MEM_get_address_bits());
    DEBUG_ShowMsg("CPU address mask:            0x%lx",((unsigned long)MEM_PageMask() << 12UL) | 0xFFFUL);
    DEBUG_ShowMsg("CPU address mask current:    0x%lx",((unsigned long)MEM_PageMaskActive() << 12UL) | 0xFFFUL);
    DEBUG_ShowMsg("Memory reported size:        %lu bytes",(unsigned long)MEM_TotalPages() << 12UL);

    DEBUG_EndPagedContent();
}

bool XMS_Active(void);

Bitu XMS_GetTotalHandles(void);
bool XMS_GetHandleInfo(Bitu &phys_location,Bitu &size,Bitu &lockcount,bool &free,Bitu handle);

LoopHandler *old_loop = NULL;

/* see also "C operator precedence" */
enum {
	EXPR_BASE=0,
	EXPR_OR,
	EXPR_XOR,
	EXPR_AND,
	EXPR_BITSHIFT,
	EXPR_ADDSUB,
	EXPR_MULDIV
};

char* AnalyzeInstruction(char* inst, bool saveSelector);
uint64_t GetHexValue(char* const str, char* &hex,bool *parsed=NULL,int exprge=EXPR_BASE);
void DEBUG_BeginPagedContent(void);
void DEBUG_EndPagedContent(void);
void DEBUG_DrawRegisterLayout(void);
void SkipSpace(char*& hex);

#if 0
class DebugPageHandler : public PageHandler {
public:
	uint8_t readb(PhysPt /*addr*/) {
	}
	uint16_t readw(PhysPt /*addr*/) {
	}
	uint32_t readd(PhysPt /*addr*/) {
	}
	void writeb(PhysPt /*addr*/,uint8_t /*val*/) {
	}
	void writew(PhysPt /*addr*/,uint16_t /*val*/) {
	}
	void writed(PhysPt /*addr*/,uint32_t /*val*/) {
	}
};
#endif

typedef struct MEMFinder {
	bool usePreviousValue = false;
	uint8_t opType = 0;
	uint8_t size = 1;
	uint16_t iterations = 0;
	uint16_t seg = 0;
	uint64_t ofs = 0;
	uint64_t baseLinear = 0;
	uint32_t range = 0;
	uint32_t value = 0;
	uint32_t matches = 0;
	vector<uint8_t> tableValue;
	vector<bool> tableTruth;
}MEMFinder;

MEMFinder* MEMFINDInstance = NULL;

class DEBUG;

//DEBUG*	pDebugcom	= 0;
bool	exitLoop	= false;


// Heavy Debugging Vars for logging
#if C_HEAVY_DEBUG
static ofstream 	cpuLogFile;
static bool		cpuLog			= false;
static int		cpuLogCounter	= 0;
static int		cpuLogType		= 1;	// log detail
static bool zeroProtect = false;
bool	logHeavy	= false;
#endif



static struct  {
	uint32_t eax,ebx,ecx,edx,esi,edi,ebp,esp,eip;
} oldregs;

static char curSelectorName[3] = { 0,0,0 };

static Segment oldsegs[6];
static Bitu oldflags,oldcpucpl;
DBGBlock dbg;
extern Bitu cycle_count;
static bool debugging = false;
static bool debug_running = false;
static bool check_rescroll = false;
#if defined(C_DOSBOX_AGENT)
static std::atomic<uint64_t> agent_entry_breakpoint_sequence(0);
#endif

static FPU oldfpu;
static bool warn_dynamic = false;


void VGA_DebugRedraw(void);

void VGA_DebugOverrideStart(uint32_t ofs,bool sum);
void VGA_ResetDebugOverrides(void);

bool IsDebuggerActive(void) {
    return debugging;
}

bool IsDebuggerRunwatch(void) {
    return debug_running;
}

bool IsDebuggerRunNormal(void) {
    return runnormal;
}

static void SetColor(Bitu test) {
	if (test) {
		if (has_colors()) { wattrset(dbg.win_reg,COLOR_PAIR(PAIR_BYELLOW_BLACK));}
	} else {
		if (has_colors()) { wattrset(dbg.win_reg,0);}
	}
}

#define MAXCMDLEN 254
struct SCodeViewData {
	int     cursorPos;
	uint16_t  firstInstSize;
	uint16_t  useCS;
	uint64_t  useEIPlast, useEIPmid;
	uint64_t  useEIP;
	uint16_t  cursorSeg;
	uint64_t  cursorOfs;
	bool    ovrMode;
	char    inputStr[MAXCMDLEN+1];
	char    suspInputStr[MAXCMDLEN+1];
	int     inputPos;
} codeViewData;

static uint16_t  dataSeg;
static uint64_t  dataOfs;
static bool    showExtend = true;
static bool    showPrintable = true;

static void ClearInputLine(void) {
	codeViewData.inputStr[0] = 0;
	codeViewData.inputPos = 0;
}

// History stuff
#define MAX_HIST_BUFFER 50
static list<string> histBuff;
static list<string>::iterator histBuffPos = histBuff.end();

/***********/
/* Helpers */
/***********/

#if !C_FPU_X86 && !defined(HAS_LONG_DOUBLE)
/* near enough to show it: the lowest bits of the significand are lost, and what a double cannot hold becomes 0 or infinity */
static double F80AsDouble(const FPU_Reg_80 &reg) {
	if (reg.f.exponent == 0x7FFFu) return (reg.f.mantissa << 1u) ? NAN : (reg.f.sign ? -HUGE_VAL : HUGE_VAL);
	const double v = ldexp((double)reg.f.mantissa, (int)reg.f.exponent - FPU_Reg_80_exponent_bias - 63);
	return reg.f.sign ? -v : v;
}
#endif

/* dest here must be a string with a minimum length of 11. */
static char* F80ToString(int regIndex, char* dest) {
#if C_FPU_X86
	snprintf(dest, 11, "%08.2Lf", reinterpret_cast<long double&>(fpu.p_regs[regIndex]));
#elif defined(HAS_LONG_DOUBLE)
	snprintf(dest, 11, "%08.2Lf", fpu.regs_80[regIndex].v);
#else
	snprintf(dest, 11, "%08.2f", fpu.use80[regIndex] ? F80AsDouble(fpu.regs_80[regIndex]) : fpu.regs[regIndex].v);
#endif
	
	return dest;
}

static bool F80TestUpdate(int regIndex) {
	if(fpu.sw.top != oldfpu.sw.top) { /* If the top changed then all registers rotated places, thus updated. */
		return true;
	}
	
#if C_FPU_X86
	return !(fpu.p_regs[regIndex].m1 == oldfpu.p_regs[regIndex].m1 && fpu.p_regs[regIndex].m2 == oldfpu.p_regs[regIndex].m2 && fpu.p_regs[regIndex].m3 == oldfpu.p_regs[regIndex].m3);
#elif defined(HAS_LONG_DOUBLE)
	return fpu.regs_80[regIndex].v != oldfpu.regs_80[regIndex].v; /* I'm certain that strict float equality can be used here. */
#else
	if (fpu.use80[regIndex] != oldfpu.use80[regIndex]) return true;
	if (fpu.use80[regIndex]) return fpu.regs_80[regIndex].raw.l != oldfpu.regs_80[regIndex].raw.l || fpu.regs_80[regIndex].raw.h != oldfpu.regs_80[regIndex].raw.h;
	return fpu.regs[regIndex].raw != oldfpu.regs[regIndex].raw;
#endif
}

static const uint64_t mem_no_address = (~0ULL);

#include "debug_long.h"

uint64_t LinMakeProt(uint16_t selector, uint32_t offset)
{
	Descriptor desc;

    if (cpu.gdt.GetDescriptor(selector,desc)) {
        if (selector >= 8 && desc.Type() != 0) {
            if ( (!desc.GetExpandDown() && offset <= desc.GetLimit()) ||
                 ( desc.GetExpandDown() && offset >  desc.GetLimit()) )
                return desc.GetBase()+(uint64_t)offset;
        }
    }

	return mem_no_address;
}

static bool Is16BitSegment(const uint16_t seg)
{
	if (LongMode()) {
		bool l,big;
		uint32_t base;
		LongSegment(seg,l,big,base);
		return !big;
	}
	if (cpu.pmode && !(reg_flags & FLAG_VM)) {
		if (seg == SegValue(cs))
			return !cpu.code.big;

		Descriptor desc;
		return cpu.gdt.GetDescriptor(seg, desc) ? !desc.saved.seg.big : false;
	}

	return true;
}

uint64_t GetAddress(uint16_t seg, uint64_t offset64)
{
	if (LongMode()) return LongAddress(seg,offset64);

	uint32_t offset = (uint32_t)offset64;
	/* In 16-bit modes, segment offsets wrap to 16 bits. This also normalizes
	 * values that came from signed arithmetic (for example, -1 -> 0xFFFF). */
	if (Is16BitSegment(seg))
		offset &= 0xffffu;

	/* For the current CS, always use the cached hidden base (SegPhys(cs)).
	 * Real x86 segment registers have a hidden descriptor cache that is only
	 * updated when a new selector is loaded. After LMSW sets CR0.PE=1 but
	 * before a far jump reloads CS, cpu.pmode is true yet SegValue(cs) still
	 * holds the previous (real-mode) value, so resolving via the GDT would
	 * read garbage. */
	if (seg == SegValue(cs)) return SegPhys(cs)+(uint64_t)offset;

	if (cpu.pmode && !(reg_flags & FLAG_VM))
		return LinMakeProt(seg,offset);

	return ((uint64_t)seg<<4u)+offset;
}

static char empty_sel[] = { ' ',' ',0 };

bool GetDescriptorInfo(char* selname, char* out1, char* out2)
{
	Bitu sel;
	Descriptor desc;

	if (strstr(selname,"cs") || strstr(selname,"CS")) sel = SegValue(cs);
	else if (strstr(selname,"ds") || strstr(selname,"DS")) sel = SegValue(ds);
	else if (strstr(selname,"es") || strstr(selname,"ES")) sel = SegValue(es);
	else if (strstr(selname,"fs") || strstr(selname,"FS")) sel = SegValue(fs);
	else if (strstr(selname,"gs") || strstr(selname,"GS")) sel = SegValue(gs);
	else if (strstr(selname,"ss") || strstr(selname,"SS")) sel = SegValue(ss);
	else {
		sel = GetHexValue(selname,selname);
		if (*selname==0) selname=empty_sel;
	}
	if (LongMode()) return LongSelectorInfo(selname,(uint16_t)sel,out1,out2);
	if (cpu.gdt.GetDescriptor(sel,desc)) {
		switch (desc.Type()) {
			case DESC_TASK_GATE:
				sprintf(out1,"%s: s:%08lX type:%02X p",selname,(unsigned long)desc.GetSelector(),(int)desc.saved.gate.type);
				sprintf(out2,"    TaskGate   dpl : %01X %1X",desc.saved.gate.dpl,desc.saved.gate.p);
				return true;
			case DESC_LDT:
			case DESC_286_TSS_A:
			case DESC_286_TSS_B:
			case DESC_386_TSS_A:
			case DESC_386_TSS_B:
				sprintf(out1,"%s: b:%08lX type:%02X pag",selname,(unsigned long)desc.GetBase(),(int)desc.saved.seg.type);
				sprintf(out2,"    l:%08lX dpl : %01X %1X%1X%1X",(unsigned long)desc.GetLimit(),desc.saved.seg.dpl,desc.saved.seg.p,desc.saved.seg.avl,desc.saved.seg.g);
				return true;
			case DESC_286_CALL_GATE:
			case DESC_386_CALL_GATE:
				sprintf(out1,"%s: s:%08lX type:%02X p params: %02X",selname,(unsigned long)desc.GetSelector(),desc.saved.gate.type,desc.saved.gate.paramcount);
				sprintf(out2,"    o:%08lX dpl : %01X %1X",(unsigned long)desc.GetOffset(),desc.saved.gate.dpl,desc.saved.gate.p);
				return true;
			case DESC_286_INT_GATE:
			case DESC_286_TRAP_GATE:
			case DESC_386_INT_GATE:
			case DESC_386_TRAP_GATE:
				sprintf(out1,"%s: s:%08lX type:%02X p",selname,(unsigned long)desc.GetSelector(),desc.saved.gate.type);
				sprintf(out2,"    o:%08lX dpl : %01X %1X",(unsigned long)desc.GetOffset(),desc.saved.gate.dpl,desc.saved.gate.p);
				return true;
		}
		sprintf(out1,"%s: b:%08lX type:%02X parbg",selname,(unsigned long)desc.GetBase(),desc.saved.seg.type);
		sprintf(out2,"    l:%08lX dpl : %01X %1X%1X%1X%1X%1X",(unsigned long)desc.GetLimit(),desc.saved.seg.dpl,desc.saved.seg.p,desc.saved.seg.avl,desc.saved.seg.r,desc.saved.seg.big,desc.saved.seg.g);
		return true;
	} else {
		strcpy(out1,"                                  ");
		strcpy(out2,"                                  ");
	}
	return false;
}

/********************/
/* DebugVar   stuff */
/********************/

class CDebugVar
{
public:
	CDebugVar(char* _name, PhysPt _adr) { adr=_adr; safe_strncpy(name,_name,16); hasvalue = false; value = 0; };

	char*  GetName (void)                 { return name; };
	PhysPt GetAdr  (void)                 { return adr; };
	void   SetValue(bool has, uint16_t val) { hasvalue = has; value=val; };
	uint16_t GetValue(void)                 { return value; };
	bool   HasValue(void)                 { return hasvalue; };

private:
	PhysPt  adr;
	char    name[16];
	bool    hasvalue;
	uint16_t  value;

public:
	static void       InsertVariable(char* name, PhysPt adr);
	static CDebugVar* FindVar       (PhysPt pt);
	static CDebugVar* FindVar       (const std::string& name);
	static void       DeleteAll     ();
	static bool       SaveVars      (char* name);
	static bool       LoadVars      (char* name);

	static std::vector<CDebugVar*> varList;
};

std::vector<CDebugVar*> CDebugVar::varList;

static void AnnotateDirectBranch(char* line, const size_t line_size)
{
	char* mnemonic = line;
	while (*mnemonic == ' ' || *mnemonic == '\t') ++mnemonic;

	char* operand = mnemonic;
	while (isalpha(static_cast<unsigned char>(*operand))) ++operand;
	const std::string instruction(mnemonic, operand - mnemonic);
	if (instruction != "call" && instruction != "jmp" &&
	    (instruction.empty() || instruction[0] != 'j') &&
	    instruction.compare(0, 4, "loop") != 0)
		return;

	while (*operand == ' ' || *operand == '\t') ++operand;
	for (const char* qualifier : {"far ", "near ", "short "}) {
		const size_t length = strlen(qualifier);
		if (strncmp(operand, qualifier, length) == 0) {
			operand += length;
			break;
		}
	}

	char* end = operand;
	while (isxdigit(static_cast<unsigned char>(*end))) ++end;
	if (end == operand || (*end != '\0' && *end != ' ' && *end != '\t')) return;

	char* parse_end = nullptr;
	const unsigned long target = strtoul(operand, &parse_end, 16);
	if (parse_end != end || target > UINT32_MAX) return;

	CDebugVar* variable = CDebugVar::FindVar(static_cast<PhysPt>(target));
	if (!variable) return;

	const size_t used = strlen(line);
	const size_t available = used < line_size ? line_size - used : 0;
	if (available > 1)
		snprintf(line + used, available, " <%s>", variable->GetName());
}


/********************/
/* Breakpoint stuff */
/********************/

bool mustCompleteInstruction = false;
bool skipFirstInstruction = false;

enum EBreakpoint { BKPNT_UNKNOWN, BKPNT_PHYSICAL, BKPNT_INTERRUPT, BKPNT_MEMORY, BKPNT_MEMORY_PROT, BKPNT_MEMORY_LINEAR, BKPNT_MEMORY_FREEZE };

#define BPINT_ALL 0x100

class CBreakpoint
{
public:

	CBreakpoint(void);
	void					SetAddress		(uint16_t seg, uint64_t off)	{ location = GetAddress(seg,off); if (!LongMode()) location = (PhysPt)location; type = BKPNT_PHYSICAL; segment = seg; offset = off; };
	void					SetAddress		(uint64_t adr)				{ location = adr; type = BKPNT_PHYSICAL; };
	void					SetInt			(uint8_t _intNr, uint16_t ah, uint16_t al)	{ intNr = _intNr; ahValue = ah; alValue = al; type = BKPNT_INTERRUPT; };
	void					SetOnce			(bool _once)				{ once = _once; };
	void					SetType			(EBreakpoint _type)			{ type = _type; };
	void					SetValue		(uint8_t value)				{ ahValue = value; hasvalue = true; };
	void					SetOther		(uint8_t other)				{ alValue = other; };	

	bool					IsActive		(void)						{ return active; };
	void					Activate		(bool _active);

	EBreakpoint				GetType			(void)						{ return type; };
	bool					GetOnce			(void)						{ return once; };
	uint64_t				GetLocation		(void)						{ return location; };
	uint16_t					GetSegment		(void)						{ return segment; };
	uint64_t					GetOffset		(void)						{ return offset; };
	uint8_t					GetIntNr		(void)						{ return intNr; };
	uint16_t					GetValue		(void)						{ return ahValue; };
	uint16_t					GetOther		(void)						{ return alValue; };
	bool					HasValue		(void)						{ return hasvalue; };
	void					SetValueFromMemory	(void);
	bool					WatchedAddress		(uint64_t& address) const;

	// statics
	static CBreakpoint*		AddBreakpoint		(uint16_t seg, uint64_t off, bool once);
	static CBreakpoint*		AddIntBreakpoint	(uint8_t intNum, uint16_t ah, uint16_t al, bool once);
	static CBreakpoint*		AddMemBreakpoint	(uint16_t seg, uint64_t off);
	static void				DeactivateBreakpoints();
	static void				ActivateBreakpoints	();
	static void				ActivateBreakpointsExceptAt(uint64_t adr);
	static bool				CheckBreakpoint		(uint16_t seg, uint64_t off);
	static bool				CheckIntBreakpoint	(PhysPt adr, uint8_t intNr, uint16_t ahValue, uint16_t alValue);
	static CBreakpoint*		FindPhysBreakpoint	(uint16_t seg, uint64_t off, bool once);
	static CBreakpoint*		FindOtherActiveBreakpoint(uint64_t adr, CBreakpoint* skip);
	static bool				IsBreakpoint		(uint16_t seg, uint64_t off);
	static bool				DeleteBreakpoint	(uint16_t seg, uint64_t off);
	static bool				DeleteBreakpoint		(CBreakpoint* breakpoint);
	static bool				DeleteByIndex		(uint16_t index);
	static void				DeleteAll			(void);
	static void				ShowList			(void);
	static CBreakpoint*				ConsumeLastTriggered			(void);
	static bool				HasIntBreakpoints	(void);


private:
	EBreakpoint	type;
	// Physical
	uint64_t	location;
#if !C_HEAVY_DEBUG
	uint8_t		oldData;
#endif
	uint16_t		segment;
	uint64_t		offset;
	// Int
	uint8_t		intNr;
	uint16_t		ahValue;
	uint16_t		alValue;
	// Shared
	bool		active;
	bool		once;
	bool		hasvalue;

	static std::list<CBreakpoint*>	BPoints;
	static CBreakpoint*	lastTriggered;
#if C_HEAVY_DEBUG
	friend bool DEBUG_HeavyIsBreakpoint(void);
#endif
	friend bool DEBUG_NeedsEmulatedCore(void);
};

CBreakpoint::CBreakpoint(void):type(BKPNT_UNKNOWN),location(0),
#if !C_HEAVY_DEBUG
oldData(0xCC),
#endif
segment(0),offset(0),intNr(0),ahValue(0),alValue(0),active(false),once(false),hasvalue(false) { }

#if !C_HEAVY_DEBUG
// Is the 0xCC at this address the INT3 prefix of a callback instruction (see callback.h)?
// The CPU cores check for a breakpoint there before they run the callback, so the
// breakpoint needs no 0xCC of its own.
static uint8_t ReadCode(uint64_t location) {
	uint8_t val = 0;
	if (!LongMode()) return mem_readb((PhysPt)location);
	DEBUG_ReadByte(location,&val);
	return val;
}
static void WriteCode(uint64_t location,uint8_t val) {
	if (LongMode()) DebugWrite(location,val,1);
	else mem_writeb((PhysPt)location,val);
}
static bool IsCallbackInt3Prefix(uint64_t location) {
	return !LongMode() && CALLBACK_Int3Prefix && CALLBACK_Int3PrefixFollows((LinearPt)location + 1u);
}
#endif

void CBreakpoint::Activate(bool _active)
{
#if !C_HEAVY_DEBUG
	if (GetType() == BKPNT_PHYSICAL) {
		if (_active) {
			// Set 0xCC and save old value
			uint8_t data = ReadCode(location);
			if (data == 0xCC && IsCallbackInt3Prefix(location)) {
				oldData = 0xCC;
			} else if (data != 0xCC) {
				oldData = data;
				WriteCode(location,0xCC);
			} else if (!active) {
				// Another activate breakpoint is already here.
				// Find it, and copy its oldData value
				CBreakpoint *bp = FindOtherActiveBreakpoint(location, this);

				if (!bp || bp->oldData == 0xCC) {
					// This might also happen if there is a real 0xCC instruction here
					DEBUG_ShowMsg("DEBUG: Internal error while activating breakpoint.\n");
					oldData = 0xCC;
				} else
					oldData = bp->oldData;
			};
		} else {
			if (ReadCode(location) == 0xCC) {
				if (oldData == 0xCC && !IsCallbackInt3Prefix(location))
					DEBUG_ShowMsg("DEBUG: Internal error while deactivating breakpoint.\n");

				// Check if we are the last active breakpoint at this location
				bool otherActive = (FindOtherActiveBreakpoint(location, this) != nullptr);

				// If so, remove 0xCC and set old value
				if (!otherActive)
					WriteCode(location, oldData);
			};
		}
	}
#endif
	active = _active;
}

// Statics
std::list<CBreakpoint*> CBreakpoint::BPoints;
CBreakpoint* CBreakpoint::lastTriggered = nullptr;

CBreakpoint* CBreakpoint::AddBreakpoint(uint16_t seg, uint64_t off, bool once)
{
	CBreakpoint* bp = new CBreakpoint();
	bp->SetAddress		(seg,off);
	bp->SetOnce			(once);
	BPoints.push_front	(bp);
	return bp;
}

CBreakpoint* CBreakpoint::AddIntBreakpoint(uint8_t intNum, uint16_t ah, uint16_t al, bool once)
{
	CBreakpoint* bp = new CBreakpoint();
	bp->SetInt			(intNum,ah,al);
	bp->SetOnce			(once);
	BPoints.push_front	(bp);
	return bp;
}

CBreakpoint* CBreakpoint::AddMemBreakpoint(uint16_t seg, uint64_t off)
{
	CBreakpoint* bp = new CBreakpoint();
	bp->SetAddress		(seg,off);
	bp->SetOnce			(false);
	bp->SetType			(BKPNT_MEMORY);
	BPoints.push_front	(bp);
	return bp;
}

/* The address this row reads, or false when it has none in the current CPU mode and tables. */
bool CBreakpoint::WatchedAddress(uint64_t& address) const
{
	if (type == BKPNT_MEMORY_PROT && !LongMode()) {
		// The selector is resolved through the GDT, which only pmode has.
		if (!cpu.pmode) return false;
		Descriptor desc;
		if (!cpu.gdt.GetDescriptor(segment,desc)) return false;
		if (desc.GetLimit()==0) return false;
	}
	address = (type == BKPNT_MEMORY_LINEAR) ? offset : GetAddress(segment,offset);
	// An unresolved selector reaches the page handlers as 0xFFFFFFFF, which reads 0xFF.
	return address != mem_no_address;
}

/* The byte the row watches, read at the address its type reads, when that address answers. */
void CBreakpoint::SetValueFromMemory(void)
{
	uint64_t address;
	if (!WatchedAddress(address)) return;
	uint8_t value = 0;
	if (!DEBUG_ReadByte(address,&value)) SetValue(value);
}

void CBreakpoint::ActivateBreakpoints()
{
	// activate all breakpoints
	std::list<CBreakpoint*>::iterator i;
	for (i = BPoints.begin(); i != BPoints.end(); ++i)
		(*i)->Activate(true);
}

void CBreakpoint::DeactivateBreakpoints()
{
	// deactivate all breakpoints
	std::list<CBreakpoint*>::iterator i;
	for (i = BPoints.begin(); i != BPoints.end(); ++i)
		(*i)->Activate(false);
}

void CBreakpoint::ActivateBreakpointsExceptAt(uint64_t adr)
{
	// activate all breakpoints, except those at adr
	std::list<CBreakpoint*>::iterator i;
	for (i = BPoints.begin(); i != BPoints.end(); ++i) {
		CBreakpoint* bp = (*i);
		// Do not activate breakpoints at adr
		if (bp->GetType() == BKPNT_PHYSICAL && bp->GetLocation() == adr)
			continue;
		bp->Activate(true);
	}
}

bool CBreakpoint::CheckBreakpoint(uint16_t seg, uint64_t off)
// Checks if breakpoint is valid and should stop execution
{
	// Quick exit if there are no breakpoints
	if (BPoints.empty()) return false;

	// Search matching breakpoint
	for (auto i = BPoints.begin(); i != BPoints.end(); ++i) {
		CBreakpoint *bp = (*i);

		if ((bp->GetType() == BKPNT_PHYSICAL) && bp->IsActive() &&
		    (bp->GetLocation() == GetAddress(seg, off))) {
			// Found
			lastTriggered = bp;
			if (bp->GetOnce()) {
				// delete it, if it should only be used once
				(BPoints.erase)(i);
				bp->Activate(false);
				delete bp;
			} else {
				// Also look for once-only breakpoints at this address
				bp = FindPhysBreakpoint(seg, off, true);
				if (bp) {
					BPoints.remove(bp);
					bp->Activate(false);
					delete bp;
				}
			}
			return true;
		}
#if C_HEAVY_DEBUG
		// Memory breakpoint support
		else if (bp->IsActive()) {
			if ((bp->GetType()==BKPNT_MEMORY) || (bp->GetType()==BKPNT_MEMORY_PROT) || (bp->GetType()==BKPNT_MEMORY_LINEAR) || (bp->GetType()==BKPNT_MEMORY_FREEZE)) {
				uint64_t address;
				if (!bp->WatchedAddress(address)) continue;
				uint8_t value=0;
				if (DEBUG_ReadByte(address,&value)) continue;
				if (!bp->HasValue()) {
					// The address answers now, so this check sets the byte the row compares against.
					bp->SetValue(value);
					continue;
				}
				if (bp->GetValue() != value) {
					// Yup, memory value changed
                    if (bp->GetType()==BKPNT_MEMORY_FREEZE){
                        DebugWrite(address,bp->GetValue(),1);
                        return false;
                    }
					DEBUG_ShowMsg("DEBUG: Memory breakpoint %s: %04X:%04llX - %02X -> %02X\n",(bp->GetType()==BKPNT_MEMORY_PROT)?"(Prot)":"",bp->GetSegment(),(unsigned long long)bp->GetOffset(),bp->GetValue(),value);
					bp->SetValue(value);
					lastTriggered = bp;
					return true;
				}
			}
		}
#endif
	}
	return false;
}

bool CBreakpoint::CheckIntBreakpoint(PhysPt adr, uint8_t intNr, uint16_t ahValue, uint16_t alValue)
// Checks if interrupt breakpoint is valid and should stop execution
{
	if (BPoints.empty()) return false;

    // unused
    (void)adr;

	// Search matching breakpoint
	std::list<CBreakpoint*>::iterator i;
	for(i=BPoints.begin(); i != BPoints.end(); ++i) {
		CBreakpoint* bp = (*i);
		if ((bp->GetType()==BKPNT_INTERRUPT) && bp->IsActive() && (bp->GetIntNr()==intNr)) {
			if (((bp->GetValue()==BPINT_ALL) || (bp->GetValue()==ahValue)) && ((bp->GetOther()==BPINT_ALL) || (bp->GetOther()==alValue))) {
				// Ignore it once ?
				// Found
				lastTriggered = bp;
				if (bp->GetOnce()) {
					// delete it, if it should only be used once
					(BPoints.erase)(i);
					bp->Activate(false);
					delete bp;
				}
				return true;
			}
		}
	}
	return false;
}

void CBreakpoint::DeleteAll()
{
	std::list<CBreakpoint*>::iterator i;
	for(i=BPoints.begin(); i != BPoints.end(); ++i) {
		CBreakpoint* bp = (*i);
		bp->Activate(false);
		delete bp;
	}
	(BPoints.clear)();
	lastTriggered = nullptr;
}


bool CBreakpoint::DeleteByIndex(uint16_t index)
{
	// Search matching breakpoint
	int nr = 0;
	std::list<CBreakpoint*>::iterator i;
	CBreakpoint* bp;
	for(i=BPoints.begin(); i != BPoints.end(); ++i) {
		if (nr==index) {
			bp = (*i);
			(BPoints.erase)(i);
			bp->Activate(false);
			delete bp;
			return true;
		}
		nr++;
	}
	return false;
}

CBreakpoint* CBreakpoint::FindPhysBreakpoint(uint16_t seg, uint64_t off, bool once)
{
	if (BPoints.empty()) return nullptr;
#if !C_HEAVY_DEBUG
	uint64_t adr = GetAddress(seg, off);
#endif
	// Search for matching breakpoint
	std::list<CBreakpoint*>::iterator i;
	CBreakpoint* bp;
	for(i=BPoints.begin(); i != BPoints.end(); ++i) {
		bp = (*i);
#if C_HEAVY_DEBUG
		// Heavy debugging breakpoints are triggered by matching seg:off
		bool atLocation = bp->GetSegment() == seg && bp->GetOffset() == off;
#else
		// Normal debugging breakpoints are triggered at an address
		bool atLocation = bp->GetLocation() == adr;
#endif

		if (bp->GetType() == BKPNT_PHYSICAL && atLocation && bp->GetOnce() == once)
			return bp;
	}

	return nullptr;
}

bool CBreakpoint::HasIntBreakpoints(void)
{
	for (auto i = BPoints.begin(); i != BPoints.end(); ++i)
		if ((*i)->GetType() == BKPNT_INTERRUPT) return true;
	return false;
}

CBreakpoint* CBreakpoint::FindOtherActiveBreakpoint(uint64_t adr, CBreakpoint* skip)
{
	std::list<CBreakpoint*>::iterator i;
	for (i = BPoints.begin(); i != BPoints.end(); ++i) {
		CBreakpoint* bp = (*i);
		if (bp != skip && bp->GetType() == BKPNT_PHYSICAL && bp->GetLocation() == adr && bp->IsActive())
			return bp;
	}
	return nullptr;
}

// is there a permanent breakpoint at address ?
bool CBreakpoint::IsBreakpoint(uint16_t seg, uint64_t off)
{
	return FindPhysBreakpoint(seg, off, false) != nullptr;
}

bool CBreakpoint::DeleteBreakpoint(uint16_t seg, uint64_t off)
{
	CBreakpoint* bp = FindPhysBreakpoint(seg, off, false);
#if defined(C_DOSBOX_AGENT)
    return DeleteBreakpoint(bp);
#else
    if(bp) {
        BPoints.remove(bp);
        delete bp;
        return true;
    }
    return false;
#endif
}

#if defined(C_DOSBOX_AGENT)
bool CBreakpoint::DeleteBreakpoint(CBreakpoint* breakpoint)
{
	if (breakpoint == nullptr)
		return false;
	for (std::list<CBreakpoint*>::iterator it = BPoints.begin(); it != BPoints.end(); ++it) {
		if (*it != breakpoint)
			continue;
		BPoints.erase(it);
		breakpoint->Activate(false);
		if (lastTriggered == breakpoint)
			lastTriggered = nullptr;
		delete breakpoint;
		return true;
	}
	return false;
}

CBreakpoint* CBreakpoint::ConsumeLastTriggered(void)
{
	CBreakpoint* result = lastTriggered;
	lastTriggered = nullptr;
	return result;
}
#endif // C_DOSBOX_AGENT

/* A memory row's byte for the list, or ?? until a check has read the address. */
static const char* MemValueText(CBreakpoint* bp)
{
	static char text[8];
	if (!bp->HasValue()) return "??";
	snprintf(text,sizeof text,"%02X",bp->GetValue());
	return text;
}

void CBreakpoint::ShowList(void)
{
	// iterate list
	int nr = 0;
	std::list<CBreakpoint*>::iterator i;
	for(i=BPoints.begin(); i != BPoints.end(); ++i) {
		CBreakpoint* bp = (*i);
		if (bp->GetType()==BKPNT_PHYSICAL) {
			DEBUG_ShowMsg("%02X. BP %04X:%04llX\n",nr,bp->GetSegment(),(unsigned long long)bp->GetOffset());
		} else if (bp->GetType()==BKPNT_INTERRUPT) {
			if (bp->GetValue()==BPINT_ALL) DEBUG_ShowMsg("%02X. BPINT %02X\n",nr,bp->GetIntNr());
			else if (bp->GetOther()==BPINT_ALL) DEBUG_ShowMsg("%02X. BPINT %02X AH=%02X\n",nr,bp->GetIntNr(),bp->GetValue());
			else DEBUG_ShowMsg("%02X. BPINT %02X AH=%02X AL=%02X\n",nr,bp->GetIntNr(),bp->GetValue(),bp->GetOther());
		} else if (bp->GetType()==BKPNT_MEMORY) {
			DEBUG_ShowMsg("%02X. BPMEM %04X:%04llX (%s)\n",nr,bp->GetSegment(),(unsigned long long)bp->GetOffset(),MemValueText(bp));
		} else if (bp->GetType()==BKPNT_MEMORY_PROT) {
			DEBUG_ShowMsg("%02X. BPPM %04X:%08llX (%s)\n",nr,bp->GetSegment(),(unsigned long long)bp->GetOffset(),MemValueText(bp));
		} else if (bp->GetType()==BKPNT_MEMORY_LINEAR ) {
			DEBUG_ShowMsg("%02X. BPLM %08llX (%s)\n",nr,(unsigned long long)bp->GetOffset(),MemValueText(bp));
        } else if (bp->GetType()==BKPNT_MEMORY_FREEZE ) {
	        DEBUG_ShowMsg("%02X. FM %08llX (%s)\n",nr,(unsigned long long)bp->GetOffset(),MemValueText(bp));
		}
		nr++;
	}
}

bool DEBUG_Breakpoint(void)
{
	if (debug_cleanup) return false;
	if (inhibit_int_breakpoint) return false; /* or else stepping over INT 21h when BPINT 21h does nothing */
	/* First get the physical address and check for a set Breakpoint */
	if (!CBreakpoint::CheckBreakpoint(SegValue(cs),DebugIP())) return false;
	// Found. Breakpoint is valid
//	PhysPt where=(PhysPt)GetAddress(SegValue(cs),reg_eip);
	CBreakpoint::DeactivateBreakpoints();	// Deactivate all breakpoints
	return true;
}

bool DEBUG_IntBreakpoint(uint8_t intNum)
{
	if (debug_cleanup) return false;
	if (inhibit_int_breakpoint) return false; /* or else stepping over INT 21h when BPINT 21h does nothing */
	/* First get the physical address and check for a set Breakpoint */
	PhysPt where=(PhysPt)DebugLinearIP(); // not used
	if (!CBreakpoint::CheckIntBreakpoint(where,intNum,reg_ah,reg_al)) return false;
	// Found. Breakpoint is valid
	CBreakpoint::DeactivateBreakpoints();	// Deactivate all breakpoints
	return true;
}

static bool StepOver()
{
	exitLoop = false;
	const uint64_t start = GetAddress(SegValue(cs),DebugIP());
	char dline[200];Bitu size;
	size=Disassemble(dline, SegValue(cs), start, DebugIP(), cpu.code.big);
	const uint64_t after = DebugLimit(DebugIP()+size);

	bool over = false;
	if (DasmIs8080()) {	/* CALL, Ccc, RST and CALLN */
		uint8_t op = 0;
		if (!mem_readb_checked((PhysPt)start,&op))
			over = (op & 0xC7) == 0xC4 || (op & 0xCF) == 0xCD || (op & 0xC7) == 0xC7;
		if (strncmp(dline,"retem",5) == 0) over = false;
	}
	else over = strstr(dline,"call") || strstr(dline,"int") || strstr(dline,"loop") || strstr(dline,"rep");

	if (over) {
		// Don't add a temporary breakpoint if there's already one here
		if (!CBreakpoint::FindPhysBreakpoint(SegValue(cs), after, true))
			CBreakpoint::AddBreakpoint(SegValue(cs), after, true);
		debugging=false;

        logBuffSuppressConsole = false;
        if (logBuffSuppressConsoleNeedUpdate) {
            logBuffSuppressConsoleNeedUpdate = false;
            DEBUG_RefreshPage(0);
        }

		DrawCode();
		mainMenu.get_item("mapper_debugger").check(false).refresh_item(mainMenu);
		return true;
	} 
	return false;
}

static void DEBUG_RunSteppedCallback(int32_t ret);

#if defined(C_DOSBOX_AGENT)
void DrawRegistersUpdateOld(void);
int32_t DEBUG_Run(int32_t amount,bool quickexit);
bool ParseCommand(char* str);

bool DEBUG_AgentStep(bool over, bool* continued)
{
	if (continued == nullptr || !debugging || debug_running)
		return false;

	DEBUG_AgentClearLastBreakpoint();
	DrawRegistersUpdateOld();
	if (over && StepOver()) {
		mustCompleteInstruction = true;
		inhibit_int_breakpoint = true;
		int32_t ret = DEBUG_Run(1,false);
		inhibit_int_breakpoint = false;
		mustCompleteInstruction = false;
		DEBUG_RunSteppedCallback(ret);
		*continued = true;
		return true;
	}

	exitLoop = false;
	mustCompleteInstruction = true;
	int32_t ret = DEBUG_Run(1,true);
	mustCompleteInstruction = false;
	DEBUG_RunSteppedCallback(ret);
	*continued = false;
	return true;
}

bool DEBUG_AgentResumeAfterTerminate(void)
{
	if (!debugging || debug_running)
		return true;

	// TerminateTarget has already restored CS:IP to the callback stop
	// trampoline of the enclosing CALLBACK_RunRealInt invocation. RUN steps it
	// and runs the stop callback, which ends that invocation and returns to
	// the synchronous DEBUGBOX command frame.
	char command[] = "RUN";
	return ParseCommand(command);
}

bool DEBUG_AgentCanStartTarget(void)
{
#if !defined(OSFREE)
    return !debugging && !debug_running && !debugger_break_on_exec && debugger_box_depth == 0;
#else
	return false;
#endif
}

uint64_t DEBUG_AgentEntryBreakpointSequence(void)
{
	return agent_entry_breakpoint_sequence.load(std::memory_order_relaxed);
}

bool DEBUG_AgentCreateExecutionBreakpoint(uint16_t seg, uint32_t off, bool once, uintptr_t* handle)
{
	if (handle == nullptr || GetAddress(seg,off) == mem_no_address)
		return false;
	CBreakpoint* breakpoint = CBreakpoint::AddBreakpoint(seg,off,once);
	*handle = reinterpret_cast<uintptr_t>(breakpoint);
	return breakpoint != nullptr;
}

bool DEBUG_AgentCreateMemoryBreakpoint(uint16_t seg,
                                       uint32_t off,
                                       bool protected_mode,
                                       bool linear,
                                       uintptr_t* handle)
{
#if C_HEAVY_DEBUG
	if (handle == nullptr || (protected_mode && linear))
		return false;
	CBreakpoint* breakpoint = CBreakpoint::AddMemBreakpoint(seg,off);
	if (breakpoint == nullptr)
		return false;
	if (protected_mode)
		breakpoint->SetType(BKPNT_MEMORY_PROT);
	else if (linear)
		breakpoint->SetType(BKPNT_MEMORY_LINEAR);
	uint64_t address = 0;
	uint8_t value = 0;
	if (!breakpoint->WatchedAddress(address) ||
	    mem_readb_checked(static_cast<PhysPt>(address), &value)) {
		CBreakpoint::DeleteBreakpoint(breakpoint);
		return false;
	}
	breakpoint->SetValue(value);
	*handle = reinterpret_cast<uintptr_t>(breakpoint);
	return true;
#else
	(void)seg;
	(void)off;
	(void)protected_mode;
	(void)linear;
	(void)handle;
	return false;
#endif
}

bool DEBUG_AgentCreateInterruptBreakpoint(uint8_t num, uint16_t ah, uint16_t al, bool once, uintptr_t* handle)
{
	if (handle == nullptr)
		return false;
	CBreakpoint* breakpoint = CBreakpoint::AddIntBreakpoint(num,ah,al,once);
	*handle = reinterpret_cast<uintptr_t>(breakpoint);
	return breakpoint != nullptr;
}

bool DEBUG_AgentDeleteBreakpoint(uintptr_t handle)
{
	return CBreakpoint::DeleteBreakpoint(reinterpret_cast<CBreakpoint*>(handle));
}

uintptr_t DEBUG_AgentConsumeLastBreakpoint(void)
{
	return reinterpret_cast<uintptr_t>(CBreakpoint::ConsumeLastTriggered());
}

void DEBUG_AgentClearLastBreakpoint(void)
{
	(void)CBreakpoint::ConsumeLastTriggered();
}

#if C_HEAVY_DEBUG
bool DEBUG_AgentStartTrace(uint32_t instruction_count);
bool DEBUG_AgentStopTrace(uint32_t* event_count);
bool DEBUG_AgentTraceIsActive(void);
void DEBUG_AgentCopyTraceEvents(std::vector<DEBUG_AgentTraceEvent>* events);
#endif

#endif // C_DEBUG && C_DOSBOX_AGENT

bool DEBUG_ExitLoop(void)
{
#if C_HEAVY_DEBUG
	DrawVariables();
#endif

	if (exitLoop) {
		exitLoop = false;
		return true;
	}
	return false;
}

/********************/
/*   Draw windows   */
/********************/

static void DrawData(void) {
	if (dbg.win_main == NULL || dbg.win_data == NULL)
		return;

	uint8_t ch;
	uint64_t add = dataOfs;
	uint64_t address;
	int w,h,y;

	/* Data win */	
	getmaxyx(dbg.win_data,h,w);

	/* addresses of 64 bits: 16 digits, and no segment */
	const bool wide = LongMode64() || (LongMode() && dbg.data_view != DBGBlock::DATV_SEGMENTED);
	const int hexcol = wide ? 17 : 14,textcol = wide ? (w > 80 ? 65 : 64) : 63;
	static bool was_wide = false;
	if (was_wide != wide) {
		was_wide = wide;
		wattrset (dbg.win_data,0);
		werase (dbg.win_data);
	}

	if ((paging.enabled || cpu.pmode) && dbg.data_view != DBGBlock::DATV_PHYSICAL) h--;

	for (y=0;y<h;y++) {
		// Address
		add = DebugLimit(add);
		if (wide) {
			wattrset (dbg.win_data,0);
			mvwprintw (dbg.win_data,y,0,"%016llX ",(unsigned long long)add);
		}
		else if (dbg.data_view == DBGBlock::DATV_SEGMENTED) {
			wattrset (dbg.win_data,0);
			mvwprintw (dbg.win_data,y,0,"%04X:%08X ",dataSeg,(unsigned int)add);
		}
		else {
			wattrset (dbg.win_data,0);
			mvwprintw (dbg.win_data,y,0,"     %08X ",(unsigned int)add);
		}

		if (dbg.data_view == DBGBlock::DATV_PHYSICAL) {
			for (int x=0; x<16; x++) {
				ch = physdev_readb(add);
				wattrset (dbg.win_data,0);
				mvwprintw (dbg.win_data,y,hexcol+3*x,"%02X",ch);
				if(showPrintable) {
					if (ch<32 || !isprint(ch)) ch='.';
					mvwaddch(dbg.win_data, y, textcol + x, ch);
				} else {
#ifdef __PDCURSES__
					mvwaddrawch(dbg.win_data, y, textcol + x, ch);
#else
					if(ch < 32) ch = '.';
					mvwaddch(dbg.win_data, y, textcol + x, ch);
#endif
				}

				add++;
			}
		}
		else {
			for (int x=0; x<16; x++) {
				if (dbg.data_view == DBGBlock::DATV_SEGMENTED)
					address = GetAddress(dataSeg,add);
				else
					address = DebugLimit(add);

				if (address != mem_no_address) {
					if (!DEBUG_ReadByte(address,&ch)) {
						wattrset (dbg.win_data,0);
						mvwprintw (dbg.win_data,y,hexcol+3*x,"%02X",ch);
						if(showPrintable) {
							if (ch<32 || !isprint(ch)) ch='.';
							mvwprintw (dbg.win_data,y,textcol+x,"%c",ch);
						} else mvwaddch(dbg.win_data,y,textcol+x,ch);
					}
					else {
						wattrset (dbg.win_data, COLOR_PAIR(PAIR_BYELLOW_BLACK));
						mvwprintw (dbg.win_data,y,hexcol+3*x,"pf");
						mvwprintw (dbg.win_data,y,textcol+x,".");
					}
				}
				else {
					wattrset (dbg.win_data, COLOR_PAIR(PAIR_BYELLOW_BLACK));
					mvwprintw (dbg.win_data,y,hexcol+3*x,"na");
					mvwprintw (dbg.win_data,y,textcol+x,".");
				}

				add++;
			}
		}
	}

	if ((paging.enabled || cpu.pmode) && dbg.data_view != DBGBlock::DATV_PHYSICAL) {
		/* one line was set aside for this information */
		wattrset (dbg.win_data,0);
		if (LongMode()) {
			uint64_t phys;
			address = dbg.data_view == DBGBlock::DATV_SEGMENTED ? GetAddress(dataSeg,dataOfs) : dataOfs;
			if (address == mem_no_address) mvwprintw (dbg.win_data,y,0," LIN=XXXXXXXXXXXXXXXX PHY=XXXXXXXXXX ");
			else if (!LongToPhysical(address,phys)) mvwprintw (dbg.win_data,y,0," LIN=%016llX PHY=XXXXXXXXXX ",(unsigned long long)address);
			else mvwprintw (dbg.win_data,y,0," LIN=%016llX PHY=%010llX ",(unsigned long long)address,(unsigned long long)phys);
			wclrtoeol(dbg.win_data);
			wrefresh(dbg.win_data);
			return;
		}
		if (dbg.data_view == DBGBlock::DATV_SEGMENTED) {
			address = GetAddress(dataSeg,dataOfs);
			if (address != mem_no_address)
				mvwprintw (dbg.win_data,y,0," LIN=%08X ",(unsigned int)address);
			else
				mvwprintw (dbg.win_data,y,0," LIN=XXXXXXXX ");
		}
		else {
			address = dataOfs;
			mvwprintw (dbg.win_data,y,0,"              ");
		}

		if (!mem_readb_checked((PhysPt)address,&ch)) {
			Bitu naddr = PAGING_GetPhysicalAddress((PhysPt)address);
			mvwprintw (dbg.win_data,y,14,"PHY=%08X ",(unsigned int)naddr);
		}
		else {
			mvwprintw (dbg.win_data,y,14,"PHY=XXXXXXXX ");
		}

		wclrtoeol(dbg.win_data);

		y++;
	}

	wrefresh(dbg.win_data);
}

void DrawRegistersUpdateOld(void) {
	/* Main Registers */
	oldregs.eax=reg_eax;
	oldregs.ebx=reg_ebx;
	oldregs.ecx=reg_ecx;
	oldregs.edx=reg_edx;

	oldregs.esi=reg_esi;
	oldregs.edi=reg_edi;
	oldregs.ebp=reg_ebp;
	oldregs.esp=reg_esp;
	oldregs.eip=reg_eip;

	oldsegs[ds].val=SegValue(ds);
	oldsegs[es].val=SegValue(es);
	oldsegs[fs].val=SegValue(fs);
	oldsegs[gs].val=SegValue(gs);
	oldsegs[ss].val=SegValue(ss);
	oldsegs[cs].val=SegValue(cs);
	
	oldfpu = fpu; /* Slow? */

	/*Individual flags*/
	oldflags = reg_flags;

	oldcpucpl=cpu.cpl;

	if (LongMode()) oldlong = cpu_long;
}


bool CPU_IsHLTed(void);

static void DrawRegisters(void) {
	if (dbg.win_main == NULL || dbg.win_reg == NULL)
		return;

	static bool was_long = false;
	if (LongMode()) {
		was_long = true;
		DrawRegistersLong();
		return;
	}
	if (was_long) {
		was_long = false;
		wattrset(dbg.win_reg,0);
		werase(dbg.win_reg);
		DEBUG_DrawRegisterLayout();
	}

	/* Main Registers */
	SetColor(reg_eax!=oldregs.eax);mvwprintw (dbg.win_reg,0,4,"%08X",reg_eax);
	SetColor(reg_ebx!=oldregs.ebx);mvwprintw (dbg.win_reg,1,4,"%08X",reg_ebx);
	SetColor(reg_ecx!=oldregs.ecx);mvwprintw (dbg.win_reg,2,4,"%08X",reg_ecx);
	SetColor(reg_edx!=oldregs.edx);mvwprintw (dbg.win_reg,3,4,"%08X",reg_edx);

	SetColor(reg_esi!=oldregs.esi);mvwprintw (dbg.win_reg,0,18,"%08X",reg_esi);
	SetColor(reg_edi!=oldregs.edi);mvwprintw (dbg.win_reg,1,18,"%08X",reg_edi);
	SetColor(reg_ebp!=oldregs.ebp);mvwprintw (dbg.win_reg,2,18,"%08X",reg_ebp);
	SetColor(reg_esp!=oldregs.esp);mvwprintw (dbg.win_reg,3,18,"%08X",reg_esp);
	SetColor(reg_eip!=oldregs.eip);mvwprintw (dbg.win_reg,1,42,"%08X",reg_eip);

	SetColor(SegValue(ds)!=oldsegs[ds].val);mvwprintw (dbg.win_reg,0,31,"%04X",SegValue(ds));
	SetColor(SegValue(es)!=oldsegs[es].val);mvwprintw (dbg.win_reg,0,41,"%04X",SegValue(es));
	SetColor(SegValue(fs)!=oldsegs[fs].val);mvwprintw (dbg.win_reg,0,51,"%04X",SegValue(fs));
	SetColor(SegValue(gs)!=oldsegs[gs].val);mvwprintw (dbg.win_reg,0,61,"%04X",SegValue(gs));
	SetColor(SegValue(ss)!=oldsegs[ss].val);mvwprintw (dbg.win_reg,0,71,"%04X",SegValue(ss));
	SetColor(SegValue(cs)!=oldsegs[cs].val);mvwprintw (dbg.win_reg,1,31,"%04X",SegValue(cs));
	
	char x87buf[12] = {};
	SetColor(F80TestUpdate(FPU_StackIndex(0)));mvwprintw (dbg.win_reg,4,4,"%s", F80ToString(FPU_StackIndex(0), x87buf));
	SetColor(F80TestUpdate(FPU_StackIndex(4)));mvwprintw (dbg.win_reg,5,4,"%s", F80ToString(FPU_StackIndex(4), x87buf));
	
	SetColor(F80TestUpdate(FPU_StackIndex(1)));mvwprintw (dbg.win_reg,4,18,"%s", F80ToString(FPU_StackIndex(1), x87buf));
	SetColor(F80TestUpdate(FPU_StackIndex(5)));mvwprintw (dbg.win_reg,5,18,"%s", F80ToString(FPU_StackIndex(5), x87buf));
	
	SetColor(F80TestUpdate(FPU_StackIndex(2)));mvwprintw (dbg.win_reg,4,32,"%s", F80ToString(FPU_StackIndex(2), x87buf));
	SetColor(F80TestUpdate(FPU_StackIndex(6)));mvwprintw (dbg.win_reg,5,32,"%s", F80ToString(FPU_StackIndex(6), x87buf));
	
	SetColor(F80TestUpdate(FPU_StackIndex(3)));mvwprintw (dbg.win_reg,4,46,"%s", F80ToString(FPU_StackIndex(3), x87buf));
	SetColor(F80TestUpdate(FPU_StackIndex(7)));mvwprintw (dbg.win_reg,5,46,"%s", F80ToString(FPU_StackIndex(7), x87buf));

	/*Individual flags*/
	Bitu changed_flags = reg_flags ^ oldflags;

	SetColor(changed_flags&FLAG_CF);
	mvwprintw (dbg.win_reg,1,53,"%01X",GETFLAG(CF) ? 1:0);
	SetColor(changed_flags&FLAG_ZF);
	mvwprintw (dbg.win_reg,1,56,"%01X",GETFLAG(ZF) ? 1:0);
	SetColor(changed_flags&FLAG_SF);
	mvwprintw (dbg.win_reg,1,59,"%01X",GETFLAG(SF) ? 1:0);
	SetColor(changed_flags&FLAG_OF);
	mvwprintw (dbg.win_reg,1,62,"%01X",GETFLAG(OF) ? 1:0);
	SetColor(changed_flags&FLAG_AF);
	mvwprintw (dbg.win_reg,1,65,"%01X",GETFLAG(AF) ? 1:0);
	SetColor(changed_flags&FLAG_PF);
	mvwprintw (dbg.win_reg,1,68,"%01X",GETFLAG(PF) ? 1:0);


	SetColor(changed_flags&FLAG_DF);
	mvwprintw (dbg.win_reg,1,71,"%01X",GETFLAG(DF) ? 1:0);
	SetColor(changed_flags&FLAG_IF);
	mvwprintw (dbg.win_reg,1,74,"%01X",GETFLAG(IF) ? 1:0);
	SetColor(changed_flags&FLAG_TF);
	mvwprintw (dbg.win_reg,1,77,"%01X",GETFLAG(TF) ? 1:0);

	SetColor(changed_flags&FLAG_IOPL);
	mvwprintw (dbg.win_reg,2,72,"%01X",(unsigned int)(GETFLAG(IOPL)>>12));


	SetColor(cpu.cpl ^ oldcpucpl);
	mvwprintw (dbg.win_reg,2,78,"%01X",(unsigned int)cpu.cpl);

	if (cpu.pmode) {
		if (reg_flags & FLAG_VM) mvwprintw(dbg.win_reg,0,76,"VM86");
		else if (cpu.code.big) mvwprintw(dbg.win_reg,0,76,"Pr32");
		else mvwprintw(dbg.win_reg,0,76,"Pr16");
		if (paging.enabled) {
			if (do_pae)
				mvwprintw(dbg.win_reg,2,60,"PAGEPAE");
			else if (do_pse)
				mvwprintw(dbg.win_reg,2,60,"PAGEPSE");
			else
				mvwprintw(dbg.win_reg,2,60,"PAGE");
		}
		else {
			mvwprintw(dbg.win_reg,2,60,"NOPG");
		}
	} else {
		mvwprintw(dbg.win_reg,0,76,DasmIs8080() ? "8080" : "Real");
		mvwprintw(dbg.win_reg,2,62,"NOPG");
	}

	// Selector info, if available
	if ((cpu.pmode) && curSelectorName[0]) {
		char out1[200], out2[200];
		GetDescriptorInfo(curSelectorName,out1,out2);
		mvwprintw(dbg.win_reg, 2, 28, "%s", out1);
		mvwprintw(dbg.win_reg, 3, 28, "%s", out2);
	}

	wattrset(dbg.win_reg,0);

	mvwprintw(dbg.win_reg,3,60,"cc=%-8u ",(unsigned int)cycle_count);
	if (CPU_IsHLTed()) mvwprintw(dbg.win_reg,3,73,"HLT ");
	else mvwprintw(dbg.win_reg,3,73,"RUN ");

	mvwprintw(dbg.win_reg,4,60,"pfi=%-6.9f ",(double)PIC_FullIndex());

	wrefresh(dbg.win_reg);
}

bool DEBUG_IsPagingOutput(void);

static void DrawInput(void) {
	if (dbg.win_inp == NULL)
		return;

    if (!debugging) {
        if (has_colors())
        {
        wbkgdset(dbg.win_inp,COLOR_PAIR(PAIR_GREEN_BLACK));
        wattrset(dbg.win_inp,COLOR_PAIR(PAIR_GREEN_BLACK));
        }

        mvwprintw(dbg.win_inp,0,0,"%s","(Running)");
        wclrtoeol(dbg.win_inp);
    } else if (debug_running) {
        if (has_colors())
        {
        wbkgdset(dbg.win_inp,COLOR_PAIR(PAIR_GREEN_BLACK));
        wattrset(dbg.win_inp,COLOR_PAIR(PAIR_GREEN_BLACK));
        }

        mvwprintw(dbg.win_inp,0,0,"%s","(Running/watching)");
        wclrtoeol(dbg.win_inp);
    } else if (DEBUG_IsPagingOutput()) {
        if (has_colors())
        {
        wbkgdset(dbg.win_inp,COLOR_PAIR(PAIR_GREEN_BLACK));
        wattrset(dbg.win_inp,COLOR_PAIR(PAIR_GREEN_BLACK));
        }

        mvwprintw(dbg.win_inp,0,0,"%s","^ Paged content: Hit ENTER to continue, Q to exit paging");
        wclrtoeol(dbg.win_inp);
    } else {
        //TODO long lines
        char* dispPtr = codeViewData.inputStr;
        char* curPtr = &codeViewData.inputStr[codeViewData.inputPos];

        wbkgdset(dbg.win_inp,COLOR_PAIR(PAIR_BLACK_GREY));
        wattrset(dbg.win_inp,COLOR_PAIR(PAIR_BLACK_GREY));
        mvwprintw(dbg.win_inp,0,0,"%c-> %s%c",
                (codeViewData.ovrMode?'O':'I'),dispPtr,(*curPtr?' ':'_'));
        wclrtoeol(dbg.win_inp); // not correct in pdcurses if full line
        if (*curPtr) {
            mvwchgat(dbg.win_inp,0,(int)(curPtr-dispPtr+4),1,A_REVERSE,(PAIR_BLACK_GREY),NULL);
        } 
    }

    wattrset(dbg.win_inp,0);
    wrefresh(dbg.win_inp);
}

static void DrawCode(void) {
	if (dbg.win_main == NULL || dbg.win_code == NULL)
		return;

	uint64_t disEIP = codeViewData.useEIP;
	const bool wide = LongMode64(); /* addresses of 16 digits: no segment, and less bytes */
	const Bitu maxbytes = wide ? 8 : 10;
	char dline[200];Bitu size;
	static char line20[21] = "                    ";
    int w,h;

    getmaxyx(dbg.win_code,h,w);
	for (int i=0;i<h;i++) {
        uint64_t start = GetAddress(codeViewData.useCS,disEIP);

		bool saveSel = false;
		if (has_colors()) {
			if ((codeViewData.useCS==SegValue(cs)) && (disEIP == DebugIP())) {
				if (codeViewData.cursorPos==-1) {
					codeViewData.cursorPos = i; // Set Cursor
				}
				if (i == codeViewData.cursorPos) {
					codeViewData.cursorSeg = SegValue(cs);
					codeViewData.cursorOfs = disEIP;
				}
				saveSel = (i == codeViewData.cursorPos);

                if (i == codeViewData.cursorPos) {
                    wbkgdset(dbg.win_code,COLOR_PAIR(PAIR_BLACK_GREEN));
                    wattrset(dbg.win_code,COLOR_PAIR(PAIR_BLACK_GREEN));
                }
                else {
                    wbkgdset(dbg.win_code,COLOR_PAIR(PAIR_GREEN_BLACK));
                    wattrset(dbg.win_code,COLOR_PAIR(PAIR_GREEN_BLACK));
                }
            } else if (i == codeViewData.cursorPos) {
                wbkgdset(dbg.win_code,COLOR_PAIR(PAIR_BLACK_GREY));
				wattrset(dbg.win_code,COLOR_PAIR(PAIR_BLACK_GREY));
				codeViewData.cursorSeg = codeViewData.useCS;
				codeViewData.cursorOfs = disEIP;
				saveSel = true;
			} else if (CBreakpoint::IsBreakpoint(codeViewData.useCS, disEIP)) {
                wbkgdset(dbg.win_code,COLOR_PAIR(PAIR_GREY_RED));
				wattrset(dbg.win_code,COLOR_PAIR(PAIR_GREY_RED));
			} else {
                wbkgdset(dbg.win_code,0);
                wattrset(dbg.win_code,0);
			}
		}


		bool toolarge = false;
        bool no_bytes = false;
		Bitu drawsize;

        if (start != mem_no_address) {
            Descriptor desc;

            if (LongMode())
                drawsize=size=Disassemble(dline, codeViewData.useCS, start, disEIP, false);
            else if (cpu.gdt.GetDescriptor(codeViewData.useCS, desc))
                drawsize=size=DasmI386(dline, (PhysPt)start, (uint32_t)disEIP, desc.saved.seg.big);
            else
                drawsize=size=DasmI386(dline, (PhysPt)start, (uint32_t)disEIP, cpu.code.big);
        }
        else {
            drawsize=size=1;
            dline[0]=0;
        }
		AnnotateDirectBranch(dline, sizeof(dline));
		if (wide) mvwprintw(dbg.win_code,i,0,"%016llX ",(unsigned long long)disEIP);
		else mvwprintw(dbg.win_code,i,0,"%04X:%08X ",codeViewData.useCS,(unsigned int)disEIP);

		if (drawsize>maxbytes) { toolarge = true; drawsize = maxbytes-1; }
 
        if (start != mem_no_address) {
            for (Bitu c=0;c<drawsize;c++) {
                uint8_t value;
                if (!DEBUG_ReadByte(start+c,&value)) {
                    wattrset (dbg.win_code,0);
                    wprintw(dbg.win_code,"%02X",value);
                }
                else {
                    no_bytes = true;
                    wattrset (dbg.win_code, COLOR_PAIR(PAIR_BYELLOW_BLACK));
                    wprintw(dbg.win_code,"pf");
                }
            }
        }
        else {
            wattrset (dbg.win_code, COLOR_PAIR(PAIR_BYELLOW_BLACK));
            wprintw(dbg.win_code,"na");
        }

        wattrset (dbg.win_code,0);
        if (toolarge) { waddstr(dbg.win_code,".."); drawsize++; }
		// Spacepad up to 20 characters
		if (wide) {
			for (Bitu c=drawsize*2u;c < 17;c++) waddch(dbg.win_code,' ');
		} else if(drawsize && (drawsize < 11)) {
			line20[20 - drawsize*2] = 0;
			waddstr(dbg.win_code,line20);
			line20[20 - drawsize*2] = ' ';
		} else waddstr(dbg.win_code,line20);

		char empty_res[] = { 0 };
		char* res = empty_res;
		bool continue_line = true; /* false: the line is full */
        wattrset (dbg.win_code,0);
        if (showExtend) res = AnalyzeInstruction(dline, saveSel);
		// Spacepad it up to 28 characters
        if (no_bytes) dline[0] = 0;
		size_t dline_len = strlen(dline);
        if (dline_len < 28) {
            memset(dline + dline_len, ' ', 28 - dline_len);
            dline[28] = 0;
        }
		waddstr(dbg.win_code,dline);
		// Spacepad it up to 20 characters
		size_t res_len = strlen(res);
		if (wide) { /* what there is room for */
			const int cy = getcury(dbg.win_code),cx = getcurx(dbg.win_code);
			if (cy == i && cx + 1 < w) {
				waddch(dbg.win_code,' ');
				waddnstr(dbg.win_code,res,w - cx - 1);
				if (getcury(dbg.win_code) != i || cx + 1 + (int)res_len >= w) continue_line = false;
			}
			else continue_line = false;
		} else if(res_len && (res_len < 21)) {
			waddstr(dbg.win_code,res);
			line20[20-res_len] = 0;
			waddstr(dbg.win_code,line20);
			line20[20-res_len] = ' ';
		} else 	waddstr(dbg.win_code,line20);

        if (continue_line) wclrtoeol(dbg.win_code);

        disEIP = DebugLimit(disEIP+size);

		if (i==0) codeViewData.firstInstSize = (uint16_t)size;
		if (i==4) codeViewData.useEIPmid	 = disEIP;
	}

	codeViewData.useEIPlast = disEIP;

	wrefresh(dbg.win_code);
}

void getcodetext(std::string &text) {
	text = "";
	uint64_t disEIP = DebugIP();
	char dline[200],tmp[200];Bitu size;
	static char line15[16] = "               ";

	for (int i=0;i<0x400;i++) {
        uint64_t start = GetAddress(SegValue(cs),disEIP);
        bool no_bytes = false;
		Bitu drawsize;
        if (start != mem_no_address)
            drawsize=size=Disassemble(dline, SegValue(cs), start, disEIP, cpu.code.big);
        else {
            drawsize=size=1;
            dline[0]=0;
        }
		sprintf(tmp,LongMode64() ? "%04X:%016llX " : "%04X:%08llX ",SegValue(cs),(unsigned long long)disEIP);
        text += tmp;
		if (drawsize>10) drawsize = 9;
        if (start != mem_no_address) {
            for (Bitu c=0;c<drawsize;c++) {
                uint8_t value;
                if (!DEBUG_ReadByte(start+c,&value)) {
                    sprintf(tmp,"%02X",value);
                    text += tmp;
                } else {
                    no_bytes = true;
                    text += "pf";
                }
            }
        }
        else
            text += "na";

		// Spacepad up to 15 characters
		if(drawsize && (drawsize < 11)) {
			line15[15 - drawsize*2] = 0;
            text += line15;
			line15[15 - drawsize*2] = ' ';
		} else
            text += line15;

		char empty_res[] = { 0 };
		char* res = empty_res;
        if (showExtend) res = AnalyzeInstruction(dline, false);
		// Spacepad it up to 23 characters
        if (no_bytes) dline[0] = 0;
		size_t dline_len = strlen(dline);
        if (dline_len < 23) {
            memset(dline + dline_len, ' ', 23 - dline_len);
            dline[23] = 0;
        }
        text += dline;
		// Spacepad it up to 15 characters
		size_t res_len = strlen(res);
		if(res_len && (res_len < 16)) {
            text += res;
			line15[15-res_len] = 0;
            text += line15;
			line15[15-res_len] = ' ';
		} else
            text += line15;
        disEIP = DebugLimit(disEIP+size);
	}
}

static void SetCodeWinStart()
{
	const uint64_t ip = DebugIP();
	if ((SegValue(cs)==codeViewData.useCS) && (ip>=codeViewData.useEIP) && (ip<=codeViewData.useEIPlast)) {
		// in valid window - scroll ?
		if (ip>=codeViewData.useEIPmid) codeViewData.useEIP += codeViewData.firstInstSize;

	} else {
		// totally out of range.
		codeViewData.useCS	= SegValue(cs);
		codeViewData.useEIP	= ip;
	}
	codeViewData.cursorPos = -1;	// Recalc Cursor position
}

void DEBUG_CheckCSIP() {
    SetCodeWinStart();
}

/********************/
/*    User input    */
/********************/

void SkipSpace(char*& hex) {
    while (*hex == ' ') hex++;
}

extern uint32_t cpu_sep_eip;

uint64_t GetHexValue(char* const str, char* &hex,bool *parsed,int exprge)
{
    uint64_t regval = 0;
    hex = str;
    while (*hex == ' ') hex++;

    std::string something;
    bool hexnumber = true;
    bool quoted = false;
    char *start;

    if (parsed) *parsed = 1;

    // parenthesis handling (expr)
    if (*hex == '(') {
        bool myparsed = false;

        hex++;
        regval = GetHexValue(hex,hex,&myparsed);
        if (!myparsed) return 0;

        while (*hex == ' ') hex++;
        if (*hex != ')') { // syntax error
                if (parsed) *parsed = 0;
                return 0;
        }
        hex++; /* then skip the ) */
    }
    else {
        // In this code base, scan the string for alphanumeric characters, store the string,
        // THEN process for identifiers. This is to make sure "DFE" is not confused with
        // the DF flag, for example.
        if (*hex == '\"') {
            quoted = true;
            start = ++hex; /* start = first char after quote */
            while (*hex != 0 && *hex != '\"') {
                if (!isxdigit(*hex)) hexnumber = false;
                hex++;
            }
            something = std::string(start,(size_t)(hex-start));
            if (*hex == '\"') hex++;
        }
        else {
            start = hex;
            while (isalpha(*hex) || isdigit(*hex) || *hex == '_') {
                if (!isxdigit(*hex)) hexnumber = false;
                hex++;
            }
            something = std::string(start,(size_t)(hex-start));
        }

        // "" is not valid
        if (something.empty()) { if (parsed) *parsed = 0; return 0; }

        // The user can enclose a value in double quotations to enter hex values that
        // would collide with a flag name (AC, AF, CF, and DF).
        if (!quoted) {
                 if (LongMode() && LongValue(something,regval)) { }
            else if (something == "EFLAGS") { regval = (uint32_t)reg_flags; }
            else if (something == "FLAGS") { regval = (uint32_t)reg_flags; }
            else if (something == "IOPL") { regval = (reg_flags & FLAG_IOPL) >> 12u; }
            else if (something == "CR0") { regval = (uint32_t)cpu.cr0; }
            else if (something == "CR2") { regval = (uint32_t)paging.cr2; }
            else if (something == "CR3") { regval = (uint32_t)paging.cr3; }
            else if (something == "CR4") { regval = (uint32_t)cpu.cr4; }
            else if (something == "SYSENTER") { regval = (uint32_t)cpu_sep_eip; }
            else if (something == "EAX") { regval = reg_eax; }
            else if (something == "EBX") { regval = reg_ebx; }
            else if (something == "ECX") { regval = reg_ecx; }
            else if (something == "EDX") { regval = reg_edx; }
            else if (something == "ESI") { regval = reg_esi; }
            else if (something == "EDI") { regval = reg_edi; }
            else if (something == "EBP") { regval = reg_ebp; }
            else if (something == "ESP") { regval = reg_esp; }
            else if (something == "EIP") { regval = reg_eip; }
            else if (something == "AX") { regval = reg_ax; }
            else if (something == "BX") { regval = reg_bx; }
            else if (something == "CX") { regval = reg_cx; }
            else if (something == "DX") { regval = reg_dx; }
            else if (something == "SI") { regval = reg_si; }
            else if (something == "DI") { regval = reg_di; }
            else if (something == "BP") { regval = reg_bp; }
            else if (something == "SP") { regval = reg_sp; }
            else if (something == "IP") { regval = reg_ip; }
            else if (something == "AL") { regval = reg_al; }
            else if (something == "BL") { regval = reg_bl; }
            else if (something == "CL") { regval = reg_cl; }
            else if (something == "DL") { regval = reg_dl; }
            else if (something == "AH") { regval = reg_ah; }
            else if (something == "BH") { regval = reg_bh; }
            else if (something == "CH") { regval = reg_ch; }
            else if (something == "DH") { regval = reg_dh; }
            else if (something == "CS") { regval = SegValue(cs); }
            else if (something == "DS") { regval = SegValue(ds); }
            else if (something == "ES") { regval = SegValue(es); }
            else if (something == "FS") { regval = SegValue(fs); }
            else if (something == "GS") { regval = SegValue(gs); }
            else if (something == "SS") { regval = SegValue(ss); }
            else if (something == "AC") { regval = GETFLAG(AC); }
            else if (something == "AF") { regval = GETFLAG(AF); }
            else if (something == "CF") { regval = GETFLAG(CF); }
            else if (something == "DF") { regval = GETFLAG(DF); }
            else if (something == "ID") { regval = GETFLAG(ID); }
            else if (something == "IF") { regval = GETFLAG(IF); }
            else if (something == "NT") { regval = GETFLAG(NT); }
            else if (something == "OF") { regval = GETFLAG(OF); }
            else if (something == "PF") { regval = GETFLAG(PF); }
            else if (something == "SF") { regval = GETFLAG(SF); }
            else if (something == "TF") { regval = GETFLAG(TF); }
            else if (something == "VM") { regval = GETFLAG(VM); }
            else if (something == "ZF") { regval = GETFLAG(ZF); }

            else if (something == "DTASEG") { regval = (!dos_kernel_disabled) ? (dos.dta() >> 16u)    : 0; }
            else if (something == "DTAOFF") { regval = (!dos_kernel_disabled) ? (dos.dta() & 0xFFFFu) : 0; }
            else if (something == "PSPSEG") { regval = (!dos_kernel_disabled) ?  dos.psp()            : 0; }
            else if (CDebugVar* variable = CDebugVar::FindVar(something)) { regval = variable->GetAdr(); }
            else if (hexnumber) { regval = DebugLimit(strtoull(something.c_str(),NULL,16/*hexadecimal*/)); }
            else { if (parsed) *parsed = 0; return 0; }
        }
        /* quoted */
        else if (hexnumber) { regval = DebugLimit(strtoull(something.c_str(),NULL,16/*hexadecimal*/)); }
        else { if (parsed) *parsed = 0; return 0; }
    }

    /* support simple add/subtract expressions */
    while (*hex != 0) {
        char* beforespace = hex;
        while (*hex == ' ') hex++;

        if (*hex == '+') {
            if (exprge >= EXPR_ADDSUB) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            regval += GetHexValue(hex, hex, parsed, EXPR_ADDSUB);
        }
        else if (*hex == '-') {
            if (exprge >= EXPR_ADDSUB) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            regval -= GetHexValue(hex, hex, parsed, EXPR_ADDSUB);
        }
	else if (*hex == '*') {
            if (exprge >= EXPR_MULDIV) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            regval *= GetHexValue(hex, hex, parsed, EXPR_MULDIV);
        }
        else if (*hex == '/') {
            if (exprge >= EXPR_MULDIV) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            uint64_t r = GetHexValue(hex, hex, parsed, EXPR_MULDIV); /* whoah now, check for zero! */
            if (r != 0) regval /= r;
            else regval = 0;
        }
        else if (*hex == '%') {
            if (exprge >= EXPR_MULDIV) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            uint64_t r = GetHexValue(hex, hex, parsed, EXPR_MULDIV); /* whoah now, check for zero! */
            if (r != 0) regval %= r;
            else regval = 0;
        }
        else if (*hex == '&') {
            if (exprge >= EXPR_AND) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            regval &= GetHexValue(hex, hex, parsed, EXPR_AND);
        }
        else if (*hex == '^') {
            if (exprge >= EXPR_XOR) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            regval ^= GetHexValue(hex, hex, parsed, EXPR_XOR);
        }
        else if (*hex == '|') {
            if (exprge >= EXPR_OR) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex++;
            regval |= GetHexValue(hex, hex, parsed, EXPR_OR);
        }
        else if (hex[0] == '<' && hex[1] == '<') {
            if (exprge >= EXPR_BITSHIFT) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex += 2;
            uint64_t r = GetHexValue(hex, hex, parsed, EXPR_BITSHIFT);
            if (r < (LongMode() ? 64u : 32u)) regval <<= r;
            else regval = 0;
        }
        else if (hex[0] == '>' && hex[1] == '>') {
            if (exprge >= EXPR_BITSHIFT) break; /* if order of operations says we're handling something higher precedence, stop now */
            hex += 2;
            uint64_t r = GetHexValue(hex, hex, parsed, EXPR_BITSHIFT);
            if (r < (LongMode() ? 64u : 32u)) regval >>= r;
            else regval = 0;
        }
        else {
            hex = beforespace; // Rewind to avoid consuming trailing spaces
            break; // No valid char
        }
        regval = DebugLimit(regval);
    }

    return regval;
}

bool ChangeRegister(char* const str)
{
	char* hex = str;

    while (*hex) {
    	while (*hex==' ') hex++;

    	if (LongMode()) {
    		if (*hex == 0) break;
    		if (!ChangeLongRegister(hex)) return false;
    		continue;
    	}

    	if (strstr(hex,"EFLAGS")==hex) { hex+=6; CPU_SetFlags(GetHexValue(hex,hex),FMASK_ALL); } else
    	if (strstr(hex,"FLAGS")==hex) { hex+=5; CPU_SetFlags(GetHexValue(hex,hex),FMASK_ALL & 0xFFFFu); } else

        //             "IOPL"

    	if (strncmp(hex,"EAX",3) == 0) { hex+=3; reg_eax = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"EBX",3) == 0) { hex+=3; reg_ebx = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"ECX",3) == 0) { hex+=3; reg_ecx = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"EDX",3) == 0) { hex+=3; reg_edx = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"ESI",3) == 0) { hex+=3; reg_esi = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"EDI",3) == 0) { hex+=3; reg_edi = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"EBP",3) == 0) { hex+=3; reg_ebp = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"ESP",3) == 0) { hex+=3; reg_esp = (uint32_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"EIP",3) == 0) { hex+=3; reg_eip = (uint32_t)GetHexValue(hex,hex); } else

    	if (strncmp(hex,"AX",2) == 0) { hex+=2; reg_ax = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"BX",2) == 0) { hex+=2; reg_bx = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"CX",2) == 0) { hex+=2; reg_cx = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"DX",2) == 0) { hex+=2; reg_dx = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"SI",2) == 0) { hex+=2; reg_si = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"DI",2) == 0) { hex+=2; reg_di = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"BP",2) == 0) { hex+=2; reg_bp = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"SP",2) == 0) { hex+=2; reg_sp = (uint16_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"IP",2) == 0) { hex+=2; reg_ip = (uint16_t)GetHexValue(hex,hex); } else

	    if (strncmp(hex,"AL",2) == 0) { hex+=2; reg_al = (uint8_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"BL",2) == 0) { hex+=2; reg_bl = (uint8_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"CL",2) == 0) { hex+=2; reg_cl = (uint8_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"DL",2) == 0) { hex+=2; reg_dl = (uint8_t)GetHexValue(hex,hex); } else

    	if (strncmp(hex,"AH",2) == 0) { hex+=2; reg_ah = (uint8_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"BH",2) == 0) { hex+=2; reg_bh = (uint8_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"CH",2) == 0) { hex+=2; reg_ch = (uint8_t)GetHexValue(hex,hex); } else
    	if (strncmp(hex,"DH",2) == 0) { hex+=2; reg_dh = (uint8_t)GetHexValue(hex,hex); } else

    	if (strncmp(hex,"CS",2) == 0) { hex+=2; SegSet16(cs,(uint16_t)GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"DS",2) == 0) { hex+=2; SegSet16(ds,(uint16_t)GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"ES",2) == 0) { hex+=2; SegSet16(es,(uint16_t)GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"FS",2) == 0) { hex+=2; SegSet16(fs,(uint16_t)GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"GS",2) == 0) { hex+=2; SegSet16(gs,(uint16_t)GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"SS",2) == 0) { hex+=2; SegSet16(ss,(uint16_t)GetHexValue(hex,hex)); } else

        if (strncmp(hex,"AC",2) == 0) { hex+=2; SETFLAGBIT(AC,GetHexValue(hex,hex)); } else
        if (strncmp(hex,"AF",2) == 0) { hex+=2; SETFLAGBIT(AF,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"CF",2) == 0) { hex+=2; SETFLAGBIT(CF,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"DF",2) == 0) { hex+=2; SETFLAGBIT(DF,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"ID",2) == 0) { hex+=2; SETFLAGBIT(ID,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"IF",2) == 0) { hex+=2; SETFLAGBIT(IF,GetHexValue(hex,hex)); } else
        //             "NT"
    	if (strncmp(hex,"OF",2) == 0) { hex+=2; SETFLAGBIT(OF,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"PF",2) == 0) { hex+=2; SETFLAGBIT(PF,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"SF",2) == 0) { hex+=2; SETFLAGBIT(SF,GetHexValue(hex,hex)); } else
    	if (strncmp(hex,"TF",2) == 0) { hex+=2; SETFLAGBIT(TF,GetHexValue(hex,hex)); } else
        //             "VM"
	    if (strncmp(hex,"ZF",2) == 0) { hex+=2; SETFLAGBIT(ZF,GetHexValue(hex,hex)); } else
    	{ return false; }
    }

	return true;
}

void DEBUG_PrintMMX(int which,char format) {
    char tmp[256],*w=tmp;

    if (which < 0 || which > 7) return;

    MMX_reg &mmx = *reg_mmx[which];

    w += sprintf(w,"mm%d(%c): H->L ",which,format); /* let the user know we're printing from little endian order highest to lowest */
    if (format == 'B') {
        w += sprintf(w,"%02x|%02x|%02x|%02x|%02x|%02x|%02x|%02x",
            mmx.ub.b7,mmx.ub.b6,mmx.ub.b5,mmx.ub.b4,
            mmx.ub.b3,mmx.ub.b2,mmx.ub.b1,mmx.ub.b0);
    }
    else if (format == 'W') {
        w += sprintf(w,"%04x|%04x|%04x|%04x",
            mmx.uw.w3,mmx.uw.w2,mmx.uw.w1,mmx.uw.w0);
    }
    else if (format == 'D') {
        w += sprintf(w,"%08lx|%08lx",
            (unsigned long)mmx.ud.d1,(unsigned long)mmx.ud.d0);
    }
    else if (format == 'S') {
        w += sprintf(w,"%.20f|%.20f",
            mmx.f32.f1.v,mmx.f32.f0.v);
    }
    else { /* 'Q' */
        w += sprintf(w,"%08lx%08lx",
            (unsigned long)mmx.ud.d1,(unsigned long)mmx.ud.d0); /* little endian combine to print 64-bit hex */
    }

    assert(w < (tmp+sizeof(tmp)));
    DEBUG_ShowMsg("%s", tmp);
}

void DEBUG_PrintSSE(int which,char format) {
    char tmp[1024],*w=tmp;

    if (which < 0 || which >= (int)DebugXMMCount()) return;

    const XMM_Reg xmm = DebugXMM((unsigned int)which);

    w += sprintf(w,"xmm%d(%c): H->L ",which,format); /* let the user know we're printing from little endian order highest to lowest */
    if (format == 'B') {
        for (int i=15;i >= 0;i--) {
            w += sprintf(w,"%02x",xmm.u8[(unsigned int)i]);
            if (i != 0) *w++ = '|';
        }
    }
    else if (format == 'W') {
        for (int i=7;i >= 0;i--) {
            w += sprintf(w,"%04x",xmm.u16[(unsigned int)i]);
            if (i != 0) *w++ = '|';
        }
    }
    else if (format == 'D') {
        for (int i=3;i >= 0;i--) {
            w += sprintf(w,"%08lx",(unsigned long)xmm.u32[(unsigned int)i]);
            if (i != 0) *w++ = '|';
        }
    }
    else if (format == 'Q') {
        for (int i=3;i >= 0;i--) { /* rather than fight with printf() differences between MSVC++ and glibc just print 32-bit values anyway */
            w += sprintf(w,"%08lx",(unsigned long)xmm.u32[(unsigned int)i]);
            if ((i&1u) == 0 && i != 0) *w++ = '|';
        }
    }
    else if (format == 'S') {
        for (int i=3;i >= 0;i--) {
            w += sprintf(w,"%.20f",xmm.f32[(unsigned int)i].v);
            if (i != 0) *w++ = '|';
        }
    }
    else if (format == 'F') {
        for (int i=1;i >= 0;i--) {
            w += sprintf(w,"%.30f",xmm.f64[(unsigned int)i].v);
            if (i != 0) *w++ = '|';
        }
    }
    else { /* 'X' */
        for (int i=3;i >= 0;i--) { /* rather than fight with printf() differences between MSVC++ and glibc just print 32-bit values anyway */
            w += sprintf(w,"%08lx",(unsigned long)xmm.u32[(unsigned int)i]);
        }
    }

    assert(w < (tmp+sizeof(tmp)));
    DEBUG_ShowMsg("%s", tmp);
}

void DEBUG_GUI_Rebuild(void);
void DBGUI_NextWindowIfActiveHidden(void);

void DEBUG_BeginPagedContent(void);
void DEBUG_EndPagedContent(void);

std::string pc98_egc_shift_debug_status(void);

static void LogFPUInfo(void);

bool lookslikefloat(char* str) {
    if (*str == 0) return false;

    if (*str == '-') str++;
    while (!(*str == 0 || *str == ' ' || *str == ',' || *str == '.')) {
        if (!isdigit(*str)) return false;
        str++;
    }

    if (*str != '.') return false;
    str++;

    while (!(*str == 0 || *str == ' ' || *str == ',')) {
        if (!isdigit(*str)) return false;
        str++;
    }

    return true;
}

void AddBPINT3(void) {
	CBreakpoint::AddIntBreakpoint(3,BPINT_ALL,BPINT_ALL,false);
	CBreakpoint::ActivateBreakpoints();
}

void VGA_DumpFontRamBIN(const char *filename);
void VGA_DumpFontRamBMP(const char *filename);
int32_t DEBUG_Run(int32_t amount,bool quickexit);

static bool ParseMemoryDumpArguments(char *&found, uint16_t &seg, uint64_t &ofs, uint32_t &num) {
	bool parsed = false;
	const uint64_t base = LongSegmentBase(found);
	uint64_t segment = GetHexValue(found,found,&parsed);
	if (!parsed || segment > 0xffffu) return false;
	seg = (uint16_t)segment;

	SkipSpace(found);
	if (*found != ':') return false;
	found++;

	ofs = base + GetHexValue(found,found,&parsed);
	if (!parsed || *found != ' ') return false;
	SkipSpace(found);

	num = (uint32_t)GetHexValue(found,found,&parsed);
	if (!parsed || (*found != '\0' && *found != ' ')) return false;
	SkipSpace(found);
	return true;
}

/* The argument of a debugger command as it was typed. ParseCommand upper-cases its own copy,
 * which a file name does not survive on a case-sensitive file system. */
static std::string RawCommandArgument(const char *str) {
	while (*str == ' ' || *str == '\t') str++;
	while (*str != 0 && *str != ' ' && *str != '\t') str++;
	while (*str == ' ' || *str == '\t') str++;
	std::string arg(str);
	while (!arg.empty() && isspace((unsigned char)arg.back())) arg.pop_back();
	return arg;
}

/* Map change notifications since the last MEMMAP command (see MEM_AddMapChangeHandler) */
static struct {
	Bitu count,lo,hi;
	bool all;
} debugMapChanges[2];

static void DEBUG_MapChangeCounter(MEM_MapChangeKind kind,Bitu page,Bitu pages) {
	auto &c = debugMapChanges[kind == MEM_MAPCHANGE_FIRSTMB ? 1 : 0];

	if (pages == 0) c.all = true;
	else if (c.count == 0 || page < c.lo || (page+pages-1) > c.hi) {
		if (c.count == 0 || page < c.lo) c.lo = page;
		if (c.count == 0 || (page+pages-1) > c.hi) c.hi = page+pages-1;
	}
	c.count++;
}

Bitu MEM_PageMask(void);
Bitu MEM_TotalPages(void);

static void DEBUG_ShowMemoryMap(char* found) {
	Bitu start = 0,end = MEM_PageMask();

	if (end > 0xFFFFFu) end = 0xFFFFFu;
	SkipSpace(found);
	if (*found) {
		start = GetHexValue(found,found) >> 12u;
		SkipSpace(found);
		if (*found) end = GetHexValue(found,found) >> 12u;
	}

	static const char *kinds[3] = {"RAM","READONLY","DEVICE"};
	HostPt membase = GetMemBase();
	Bitu run_start = start;
	MEM_PageInfo run = MEM_ClassifyPage(start);

	DEBUG_ShowMsg("DEBUG: Physical memory map (RAM, READONLY = host memory mapped directly):\n");
	for (Bitu page = start+1u;page <= end+1u;page++) {
		MEM_PageInfo next;
		bool same = false;

		if (page <= end) {
			next = MEM_ClassifyPage(page);
			same = next.kind == run.kind && next.handler == run.handler &&
				(run.host == NULL || next.host == run.host + (page-run_start)*4096u);
		}
		if (same) continue;

		char where[64] = "";
		if (run.host != NULL) {
			if (membase != NULL && run.host >= membase && run.host < membase + MEM_TotalPages()*4096u)
				snprintf(where,sizeof(where),"MemBase+%lx",(unsigned long)(run.host - membase));
			else
				snprintf(where,sizeof(where),"host %p",(void*)run.host);
		}
		DEBUG_ShowMsg("%08lx-%08lx %-8s %-24s %s\n",(unsigned long)(run_start*4096u),(unsigned long)(page*4096u-1u),
			kinds[run.kind],where,typeid(*run.handler).name());

		run_start = page;
		run = next;
	}

	static const char *changes[2] = {"physical","first MB remap"};
	for (unsigned int i=0;i < 2;i++) {
		auto &c = debugMapChanges[i];
		if (c.count == 0)
			DEBUG_ShowMsg("DEBUG: %s map changes since the last MEMMAP: none\n",changes[i]);
		else if (c.all)
			DEBUG_ShowMsg("DEBUG: %s map changes since the last MEMMAP: %lu, including all pages\n",changes[i],(unsigned long)c.count);
		else
			DEBUG_ShowMsg("DEBUG: %s map changes since the last MEMMAP: %lu, pages %lx-%lx\n",changes[i],(unsigned long)c.count,(unsigned long)c.lo,(unsigned long)c.hi);
		c.count = c.lo = c.hi = 0;
		c.all = false;
	}
}

bool ParseCommand(char* str) {
    std::string copy_str = str;
    for (auto &c : copy_str) c = toupper(c);
    copy_str += '\0'; /* paranoid */
	char* found = &(copy_str[0]); /* cannot use std::string c_str(), that is const char* */

	found = trim(found);
	string s_found(found);
	istringstream stream(s_found);
	string command;
	stream >> command;
	string::size_type next = s_found.find_first_not_of(' ',command.size());
	if(next == string::npos) next = command.size();
	(s_found.erase)(0,next);
	found = const_cast<char*>(s_found.c_str());

    if (command == "QUIT") {
        void DoKillSwitch(void);
        DoKillSwitch();
        return true;
    }

    if (command == "MOVEWINDN") { // MOVE WINDOW DOWN (by swapping)
        int order1 = dbg.win_find_order((int)dbg.active_win);
        int order2 = dbg.win_next_by_order(order1);

        if (order1 >= 0 && order2 >= 0 && order1 < order2) {
            dbg.swap_order(order1,order2);
            DEBUG_GUI_Rebuild();
            DBGUI_NextWindowIfActiveHidden();
        }

        return true;
    }

    if (command == "MOVEWINUP") { // MOVE WINDOW UP (by swapping)
        int order1 = dbg.win_find_order((int)dbg.active_win);
        int order2 = dbg.win_prev_by_order(order1);

        if (order1 >= 0 && order2 >= 0 && order1 > order2) {
            dbg.swap_order(order1,order2);
            DEBUG_GUI_Rebuild();
            DBGUI_NextWindowIfActiveHidden();
        }

        return true;
    }

    if (command == "SHOWWIN") { // SHOW WINDOW <name>
        int win = dbg.name_to_win(found);
        if (win >= 0) {
            dbg.win_vis[win] = true;

            DEBUG_GUI_Rebuild();
            DBGUI_NextWindowIfActiveHidden();
            return true;
        }
        else {
            LOG_MSG("No such window '%s'. Windows are: %s",found,dbg.windowlist_by_name().c_str());
            return false;
        }
    }

    if (command == "HIDEWIN") { // HIDE WINDOW <name>
        int win = dbg.name_to_win(found);
        if (win >= 0) {
            dbg.win_vis[win] = false;

            DEBUG_GUI_Rebuild();
            DBGUI_NextWindowIfActiveHidden();
            return true;
        }
        else {
            LOG_MSG("No such window '%s'. Windows are: %s",found,dbg.windowlist_by_name().c_str());
            return false;
        }
    }

	if (command == "MEMDUMP") { // Dump memory to file
		uint16_t seg;
		uint64_t ofs;
		uint32_t num;
		if (!ParseMemoryDumpArguments(found,seg,ofs,num)) {
			DEBUG_ShowMsg("DEBUG: Invalid memory dump arguments. Usage: MEMDUMP seg:off len [filename].\n");
			return true;
		}
		SaveMemory(*found ? found : "MEMDUMP.TXT",seg,ofs,num);
		return true;
	}

	if (command == "MEMDUMPBIN") { // Dump memory to file binary
		uint16_t seg;
		uint64_t ofs;
		uint32_t num;
		if (!ParseMemoryDumpArguments(found,seg,ofs,num)) {
			DEBUG_ShowMsg("DEBUG: Invalid memory dump arguments. Usage: MEMDUMPBIN seg:off len [filename].\n");
			return true;
		}
		SaveMemoryBin(*found ? found : "MEMDUMP.BIN",seg,ofs,num);
		return true;
	}

    if (command == "MEMFIND") { // Start a memory search instance with seg:ofs range
		uint32_t valfind;
		uint8_t valfind8;
		uint16_t valfind16 = 0;
		uint32_t valfind32 = 0;
		uint64_t wide;
		uint32_t listedvalues = 0;
		if (found[0] == '!'){
			if (MEMFINDInstance != NULL){
				DEBUG_ShowMsg("DEBUG: Memory search instance cancelled.");
				MEMFINDInstance->tableTruth.clear();
				MEMFINDInstance->tableValue.clear();
				MEMFINDInstance->tableTruth.shrink_to_fit();
				MEMFINDInstance->tableValue.shrink_to_fit();
				delete MEMFINDInstance;
				MEMFINDInstance = NULL;
			} else {
				DEBUG_ShowMsg("DEBUG: No active search instances to cancel.");
			}
			return true;
		} else if (found[0] == 'L'){
			if (MEMFINDInstance != NULL){
				DEBUG_BeginPagedContent();
				uint32_t j = 0;
				for (uint64_t i = MEMFINDInstance->baseLinear; i < MEMFINDInstance->baseLinear + MEMFINDInstance->range; i+=MEMFINDInstance->size){
							switch (MEMFINDInstance->size){
								case 1:
									DEBUG_ReadByte(i,&valfind8);
									valfind = valfind8;
									break;
								case 2:
									if (!DebugRead(i,wide,2)) valfind16 = (uint16_t)wide;
									valfind = valfind16;
									break;
								case 4:
									if (!DebugRead(i,wide,4)) valfind32 = (uint32_t)wide;
									valfind = valfind32;
									break;
								default:
									DEBUG_ReadByte(i,&valfind8);
									valfind = valfind8;
									break;
							}
							if (MEMFINDInstance->tableTruth[j] == true){
								listedvalues++;
								DEBUG_ShowMsg("DEBUG: [MEMFIND] Address: %04X:%06llX (lin %08llX) Current Value: %0*X\n",MEMFINDInstance->seg,(unsigned long long)(MEMFINDInstance->ofs + (i - MEMFINDInstance->baseLinear)),(unsigned long long)i,MEMFINDInstance->size*2,valfind);
							}
							j+=MEMFINDInstance->size;
						}
				DEBUG_ShowMsg("DEBUG: [MEMFIND] Matched values during current instance: %06X\n",listedvalues);
				DEBUG_EndPagedContent();
			} else {
				DEBUG_ShowMsg("DEBUG: No active search instances to list from.");
			}
			return true;
		}
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t seg = (uint16_t)GetHexValue(found,found); found++;
		uint64_t ofs = segbase + GetHexValue(found,found); found++;
		uint32_t num = (uint32_t)GetHexValue(found,found); found++;
		if ((MEMFINDInstance == NULL) && (num > 0)){
			uint64_t base = GetAddress(seg,ofs);
			if (base == mem_no_address){
				DEBUG_ShowMsg("DEBUG: Invalid selector/segment, cancelling.");
				return true;
			}
			uint64_t memBytes = (uint64_t)MEM_TotalPages() << 12;
			if ((LongMode() ? 0 : base) + (uint64_t)num > memBytes){
				DEBUG_ShowMsg("DEBUG: Range exceeds configured memory (%lX bytes), cancelling.",(unsigned long)memBytes);
				return true;
			}
			DEBUG_ShowMsg("DEBUG: Created memory search instance.");
			MEMFINDInstance = new MEMFinder;
			MEMFINDInstance->baseLinear = base;
		} else if ((MEMFINDInstance == NULL) && (num == 0)){
			DEBUG_ShowMsg("DEBUG: --MEMFIND-- Start memory search instance.");
			DEBUG_ShowMsg("DEBUG: Use MEMS to proceed through search instance.");
			DEBUG_ShowMsg("DEBUG: Usage: MEMFIND (!/L) [seg]:[offset] [range] (B/W/D)");
			DEBUG_ShowMsg("DEBUG: L - List entries matched in the search instance.");
			DEBUG_ShowMsg("DEBUG: ! - Cancel memory search instance.");
			return true;
		} else if (MEMFINDInstance != NULL){
			DEBUG_ShowMsg("DEBUG: Memory search instance is already active.");
			return true;
		}
		switch (*found){
			case 'B':
				DEBUG_ShowMsg("DEBUG: 1 byte specified.");
				MEMFINDInstance->size = 1;
				break;
			case 'W':
				DEBUG_ShowMsg("DEBUG: 2 bytes specified.");
				MEMFINDInstance->size = 2;
				break;
			case 'D':
				DEBUG_ShowMsg("DEBUG: 4 bytes specified.");
				MEMFINDInstance->size = 4;
				break;
			default:
				DEBUG_ShowMsg("DEBUG: No size specified, using 1 byte.");
				MEMFINDInstance->size = 1;
				break;
		}
		DEBUG_ShowMsg("DEBUG: RAM search from %04X:%04llX (lin %08llX) with range: %06X\n",seg,(unsigned long long)ofs,(unsigned long long)MEMFINDInstance->baseLinear,num);
		MEMFINDInstance->range = num;
		MEMFINDInstance->ofs = ofs;
		MEMFINDInstance->seg = seg;
		MEMFINDInstance->tableTruth.resize(num,true);
		for (uint64_t i = MEMFINDInstance->baseLinear; i < MEMFINDInstance->baseLinear + MEMFINDInstance->range; i++){
			DEBUG_ReadByte(i,&valfind8);
			MEMFINDInstance->tableValue.push_back(valfind8);
		}
		return true;
	}

	if (command == "MEMS") { // Search through MEMFIND for matching values in memory search instance
		bool parsed;
		uint32_t valfind;
		uint8_t valfind8;
		uint16_t valfind16 = 0;
		uint32_t valfind32 = 0;
		uint64_t wide;
		uint32_t value;
		uint32_t matches = 0;
		char opTypeStr[26];
		if (MEMFINDInstance == NULL){
			DEBUG_ShowMsg("DEBUG: MEMFIND Memory search is not active.\n");
			return true;
		}
		switch (found[0]){
			case '>':
				if (found[1] == '='){
					found+=2;
					MEMFINDInstance->opType = 4;
					sprintf(opTypeStr, "GREATER THAN OR EQUAL TO");
				} else {
					found+=1;
					MEMFINDInstance->opType = 1;
					sprintf(opTypeStr, "GREATER THAN");
				}
				break;
			case '<':
				if (found[1] == '='){
					found+=2;
					MEMFINDInstance->opType = 5;
					sprintf(opTypeStr, "LESS THAN OR EQUAL TO");
				} else {
					found+=1;
					MEMFINDInstance->opType = 2;
					sprintf(opTypeStr, "LESS THAN");
				}
				break;
			case '!':
				found+=1;
				MEMFINDInstance->opType = 3;
				sprintf(opTypeStr, "NOT EQUAL TO");
				break;
			case '=':
				found+=1;
				MEMFINDInstance->opType = 0;
				sprintf(opTypeStr, "EQUAL TO");
			default:
				MEMFINDInstance->opType = 0;
				sprintf(opTypeStr, "EQUAL TO");
				break;
		}
		SkipSpace(found);
		if (*found == ' '){
			DEBUG_ShowMsg("DEBUG: MEMS - Memory Search from MEMFIND instance.\n");
			DEBUG_ShowMsg("DEBUG: Usage: MEMS (OPERATOR) VALUE.\n");
			DEBUG_ShowMsg("DEBUG: Valid operators: >, >=, <, <=, !, =.\n");
			return true;
		} else if (*found == '\0'){
			DEBUG_ShowMsg("DEBUG: No value was entered. Comparing with previous values.\n");
			MEMFINDInstance->usePreviousValue = true;
			value = 0;
		} else {
			value = GetHexValue(found,found,&parsed);
			if (((value > 255) && (MEMFINDInstance->size == 1)) || ((value > 65535) && (MEMFINDInstance->size == 2))){
				DEBUG_ShowMsg("DEBUG: Memory search failed. Value is larger than specified size range.\n");
				return true;
			}
			MEMFINDInstance->value = value;
			MEMFINDInstance->usePreviousValue = false;
		}
		uint32_t y = 0;	//This index is seperated from the for loop, as the for loop can start from any index while this particular index starts at 0
		for (uint64_t i = MEMFINDInstance->baseLinear; i < MEMFINDInstance->baseLinear + MEMFINDInstance->range; i+=MEMFINDInstance->size){
			switch (MEMFINDInstance->size){
				case 1:
					DEBUG_ReadByte(i,&valfind8);
					valfind = valfind8;
					if (MEMFINDInstance->usePreviousValue == true){
						memcpy(&value, &MEMFINDInstance->tableValue[y], 1);
					}
					break;
				case 2:
					if (!DebugRead(i,wide,2)) valfind16 = (uint16_t)wide;
					valfind = valfind16;
					if (MEMFINDInstance->usePreviousValue == true){
						memcpy(&value, &MEMFINDInstance->tableValue[y], 2);
					}
					break;
				case 4:
					if (!DebugRead(i,wide,4)) valfind32 = (uint32_t)wide;
					valfind = valfind32;
					if (MEMFINDInstance->usePreviousValue == true){
						memcpy(&value, &MEMFINDInstance->tableValue[y], 4);
					}
					break;
				default:
					DEBUG_ReadByte(i,&valfind8);
					valfind = valfind8;
					if (MEMFINDInstance->usePreviousValue == true){
						memcpy(&value, &MEMFINDInstance->tableValue[y], 1);
					}
					break;
			}
			switch (MEMFINDInstance->opType){
				case 1:
					if ((valfind > value) && (MEMFINDInstance->tableTruth[y] == true)){
						matches++;
					} else {
						MEMFINDInstance->tableTruth[y] = false;
					}
					break;
				case 2:
					if ((valfind < value) && (MEMFINDInstance->tableTruth[y] == true)){
						matches++;
					} else {
						MEMFINDInstance->tableTruth[y] = false;
					}
					break;
				case 3:
					if ((valfind != value) && (MEMFINDInstance->tableTruth[y] == true)){
						matches++;
					} else {
						MEMFINDInstance->tableTruth[y] = false;
					}
					break;
				case 4:
					if ((valfind >= value) && (MEMFINDInstance->tableTruth[y] == true)){
						matches++;
					} else {
						MEMFINDInstance->tableTruth[y] = false;
					}
					break;
				case 5:
					if ((valfind <= value) && (MEMFINDInstance->tableTruth[y] == true)){
						matches++;
					} else {
						MEMFINDInstance->tableTruth[y] = false;
					}
					break;
				default:
					if ((valfind == value) && (MEMFINDInstance->tableTruth[y] == true)){
						matches++;
					} else {
						MEMFINDInstance->tableTruth[y] = false;
					}
					break;
			}
			y+=MEMFINDInstance->size;
		}
		MEMFINDInstance->matches = matches;
		MEMFINDInstance->iterations++;
		if (MEMFINDInstance->matches == 0){
			if (MEMFINDInstance->usePreviousValue == true){
				DEBUG_ShowMsg("DEBUG: No more matches found when comparing %s previous value. Memory search instance finished.\n",opTypeStr);
			} else {
				DEBUG_ShowMsg("DEBUG: No more matches found with value %s (%0*X). Memory search instance finished.\n",opTypeStr,MEMFINDInstance->size*2,value);
			}
			MEMFINDInstance->tableTruth.clear();
			MEMFINDInstance->tableValue.clear();
			MEMFINDInstance->tableTruth.shrink_to_fit();
			MEMFINDInstance->tableValue.shrink_to_fit();
			delete MEMFINDInstance;
			MEMFINDInstance = NULL;
		} else {
				if (MEMFINDInstance->usePreviousValue == true){
					DEBUG_ShowMsg("DEBUG: (%06X) addresses matching %s their previous values. Iterations: %06X\n",MEMFINDInstance->matches,opTypeStr,MEMFINDInstance->iterations);
				} else {
					DEBUG_ShowMsg("DEBUG: (%06X) matches found with value %s (%0*X). Iterations: %06X\n",MEMFINDInstance->matches,opTypeStr,MEMFINDInstance->size*2,value,MEMFINDInstance->iterations);
				}
		}
		return true;
	}

	if (command == "IV") { // Insert variable
		uint16_t seg = (uint16_t)GetHexValue(found,found); found++;
		uint64_t ofs = GetHexValue(found,found); found++;
		char name[16];
		for (int i=0; i<16; i++) {
			if (found[i] && (found[i]!=' ')) name[i] = found[i];
			else { name[i] = 0; break; }
		}
		name[15] = 0;

		if(!name[0]) return false;
		if (GetAddress(seg,ofs) > 0xFFFFFFFFull && LongMode()) {
			DEBUG_ShowMsg("DEBUG: Variables can only be in the first 4 GB\n");
			return true;
		}
		DEBUG_ShowMsg("DEBUG: Created debug var %s at %04X:%04X\n",name,seg,(unsigned int)ofs);
		CDebugVar::InsertVariable(name,(PhysPt)GetAddress(seg,ofs));
		return true;
	}

	if (command == "SV") { // Save variables
		char name[13];
		for (int i=0; i<12; i++) {
			if (found[i] && (found[i]!=' ')) name[i] = found[i];
			else { name[i] = 0; break; }
		}
		name[12] = 0;
		if(!name[0]) return false;
		DEBUG_ShowMsg("DEBUG: Variable list save (%s) : %s.\n",name,(CDebugVar::SaveVars(name)?"ok":"failure"));
		return true;
	}

	if (command == "LV") { // load variables
		char name[13];
		for (int i=0; i<12; i++) {
			if (found[i] && (found[i]!=' ')) name[i] = found[i];
			else { name[i] = 0; break; }
		}
		name[12] = 0;
		if(!name[0]) return false;
		DEBUG_ShowMsg("DEBUG: Variable list load (%s) : %s.\n",name,(CDebugVar::LoadVars(name)?"ok":"failure"));
		return true;
	}

    if (command == "EV") { // echo value (for viewing contents through GetHexValue
        std::string cpptmp;
        char tmp[128];
        bool parsed;

        SkipSpace(found);
        DEBUG_ShowMsg("EV of '%s' is:",found);

        while (*found) {
            uint64_t value = GetHexValue(found,found,&parsed); SkipSpace(found);
            if (!parsed) {
                DEBUG_ShowMsg("GetHexValue parse error at %s",found);
                break;
            }
            sprintf(tmp,"%llx",(unsigned long long)value);
            if (!cpptmp.empty()) cpptmp += " ";
            cpptmp += tmp;
        }

        DEBUG_ShowMsg("%s",cpptmp.c_str());
        return true;
    }
	
	if (command == "ADDLOG") {
		if(found && *found)	DEBUG_ShowMsg("NOTICE: %s\n",found);
		return true;
	}

	if (command == "SR") { // Set register value
		DEBUG_ShowMsg("DEBUG: Set Register %s.\n",(ChangeRegister(found)?"success":"failure"));
		return true;
	}

	if (command == "SM") { // Set memory with following values
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t seg = (uint16_t)GetHexValue(found,found);
		if (*found == ':') { // allow seg:off syntax
			found++;
			SkipSpace(found);
		}
		uint64_t ofs = segbase + GetHexValue(found,found); SkipSpace(found);
		uint16_t count = 0;
		bool parsed;

		while (*found) {
			char prefix = 'B';
			uint64_t value;

			/* allow q: d: w: b: prefixes */
			if ((*found == 'B' || *found == 'W' || *found == 'D' || *found == 'Q') && found[1] == ':') {
				prefix = *found; found += 2;
				value = GetHexValue(found,found,&parsed);
			}
			else {
				value = GetHexValue(found,found,&parsed);
			}

			SkipSpace(found);
			if (!parsed) {
				DEBUG_ShowMsg("GetHexValue parse error at %s",found);
				break;
			}

			if (prefix == 'Q') {
				DebugWrite(GetAddress(seg,ofs+count),value,8);
				count += 8;
			}
			else if (prefix == 'D') {
				DebugWrite(GetAddress(seg,ofs+count),value,4);
				count += 4;
			}
			else if (prefix == 'W') {
				DebugWrite(GetAddress(seg,ofs+count),value,2);
				count += 2;
			}
			else if (prefix == 'B') {
				DebugWrite(GetAddress(seg,ofs+count),value,1);
				count++;
			}
		}

		if (count > 0)
			DEBUG_ShowMsg("DEBUG: Memory changed (%u bytes)\n",(unsigned int)count);

		return true;
	}

	if (command == "SMV") { // Set memory with following values (virtual linear address)
		uint64_t ofs = GetHexValue(found,found); SkipSpace(found);
		uint16_t count = 0;
		bool parsed;

		while (*found) {
			char prefix = 'B';
			uint64_t value;

			/* allow q: d: w: b: prefixes */
			if ((*found == 'B' || *found == 'W' || *found == 'D' || *found == 'Q') && found[1] == ':') {
				prefix = *found; found += 2;
				value = GetHexValue(found,found,&parsed);
			}
			else {
				value = GetHexValue(found,found,&parsed);
			}

			SkipSpace(found);
			if (!parsed) {
				DEBUG_ShowMsg("GetHexValue parse error at %s",found);
				break;
			}

			if (prefix == 'Q') {
				DebugWrite(DebugLimit(ofs+count),value,8);
				count += 8;
			}
			else if (prefix == 'D') {
				DebugWrite(DebugLimit(ofs+count),value,4);
				count += 4;
			}
			else if (prefix == 'W') {
				DebugWrite(DebugLimit(ofs+count),value,2);
				count += 2;
			}
			else if (prefix == 'B') {
				DebugWrite(DebugLimit(ofs+count),value,1);
				count++;
			}
		}

		if (count > 0)
			DEBUG_ShowMsg("DEBUG: Memory changed (%u bytes)\n",(unsigned int)count);

		return true;
	}

	if (command == "SMP") { // Set memory with following values (physical address)
		uint64_t ofs = GetHexValue(found,found); SkipSpace(found);
		uint16_t count = 0;
		bool parsed;

		while (*found) {
			char prefix = 'B';
			uint64_t value;

			/* allow q: d: w: b: prefixes */
			if ((*found == 'B' || *found == 'W' || *found == 'D' || *found == 'Q') && found[1] == ':') {
				prefix = *found; found += 2;
				value = GetHexValue(found,found,&parsed);
			}
			else {
				value = GetHexValue(found,found,&parsed);
			}

			SkipSpace(found);
			if (!parsed) {
				DEBUG_ShowMsg("GetHexValue parse error at %s",found);
				break;
			}

			if (prefix == 'Q') {
				physdev_writed(DebugLimit(ofs+count),(uint32_t)value);
				physdev_writed(DebugLimit(ofs+count+4u),(uint32_t)(value >> 32u));
				count += 8;
			}
			else if (prefix == 'D') {
				physdev_writed(DebugLimit(ofs+count),(uint32_t)value);
				count += 4;
			}
			else if (prefix == 'W') {
				physdev_writew(DebugLimit(ofs+count),(uint16_t)value);
				count += 2;
			}
			else if (prefix == 'B') {
				physdev_writeb(DebugLimit(ofs+count),(uint8_t)value);
				count++;
			}
		}

		if (count > 0)
			DEBUG_ShowMsg("DEBUG: Memory changed (%u bytes)\n",(unsigned int)count);

		return true;
	}

	if (command == "BPSYSENTER") {
		if (Toggle_BreakSYSEnter())
			DEBUG_ShowMsg("DEBUG: Breakpoint on SYSENTER set\n");
		else
			DEBUG_ShowMsg("DEBUG: Breakpoint on SYSENTER cleared\n");
		return true;
	}

	if (command == "BPSYSEXIT") {
		if (Toggle_BreakSYSExit())
			DEBUG_ShowMsg("DEBUG: Breakpoint on SYSEXIT set\n");
		else
			DEBUG_ShowMsg("DEBUG: Breakpoint on SYSEXIT cleared\n");
		return true;
	}

	if (command == "BP") { // Add new breakpoint
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t seg = (uint16_t)GetHexValue(found,found);found++; // skip ":"
		uint64_t ofs = segbase + GetHexValue(found,found);
		CBreakpoint::AddBreakpoint(seg,ofs,false);
		DEBUG_ShowMsg("DEBUG: Set breakpoint at %04X:%04llX\n",seg,(unsigned long long)ofs);
		return true;
	}

#if C_HEAVY_DEBUG

	if (command == "BPM") { // Add new breakpoint
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t seg = (uint16_t)GetHexValue(found,found);found++; // skip ":"
		uint64_t ofs = segbase + GetHexValue(found,found);
		CBreakpoint* bp = CBreakpoint::AddMemBreakpoint(seg,ofs);
		if (bp) bp->SetValueFromMemory();
		DEBUG_ShowMsg("DEBUG: Set memory breakpoint at %04X:%04llX\n",seg,(unsigned long long)ofs);
		return true;
	}

	if (command == "BPPM") { // Add new breakpoint
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t seg = (uint16_t)GetHexValue(found,found);found++; // skip ":"
		uint64_t ofs = segbase + GetHexValue(found,found);
		CBreakpoint* bp = CBreakpoint::AddMemBreakpoint(seg,ofs);
		if (bp)	{
			bp->SetType(BKPNT_MEMORY_PROT);
			bp->SetValueFromMemory();
			DEBUG_ShowMsg("DEBUG: Set prot-mode memory breakpoint at %04X:%08llX\n",seg,(unsigned long long)ofs);
		}
		return true;
	}

	if (command == "BPLM") { // Add new breakpoint
		uint64_t ofs = GetHexValue(found,found);
		CBreakpoint* bp = CBreakpoint::AddMemBreakpoint(0,ofs);
		if (bp) {
			bp->SetType(BKPNT_MEMORY_LINEAR);
			bp->SetValueFromMemory();
		}
		DEBUG_ShowMsg("DEBUG: Set linear memory breakpoint at %08llX\n",(unsigned long long)ofs);
		return true;
	}

#endif

	if (command == "BPINT") { // Add Interrupt Breakpoint
		uint8_t intNr	= (uint8_t)GetHexValue(found,found);
		bool all = !(*found);
		uint8_t valAH = (uint8_t)GetHexValue(found,found);
		if ((valAH==0x00) && (*found=='*' || all)) {
			CBreakpoint::AddIntBreakpoint(intNr,BPINT_ALL,BPINT_ALL,false);
			DEBUG_ShowMsg("DEBUG: Set interrupt breakpoint at INT %02X\n",intNr);
		} else {
			all = !(*found);
			uint8_t valAL = (uint8_t)GetHexValue(found,found);
			if ((valAL==0x00) && (*found=='*' || all)) {
				CBreakpoint::AddIntBreakpoint(intNr,valAH,BPINT_ALL,false);
				DEBUG_ShowMsg("DEBUG: Set interrupt breakpoint at INT %02X AH=%02X\n",intNr,valAH);
			} else {
				CBreakpoint::AddIntBreakpoint(intNr,valAH,valAL,false);
				DEBUG_ShowMsg("DEBUG: Set interrupt breakpoint at INT %02X AH=%02X AL=%02X\n",intNr,valAH,valAL);
			}
		}
		return true;
	}

	if (command == "BPLIST") {
        DEBUG_BeginPagedContent();
		DEBUG_ShowMsg("Breakpoint list:\n");
		DEBUG_ShowMsg("-------------------------------------------------------------------------\n");
		CBreakpoint::ShowList();
        DEBUG_EndPagedContent();
		return true;
	}
    
    if (command == "FM") { // Freeze memory value at address
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t seg = (uint16_t)GetHexValue(found,found);found++; // skip ":"
		uint64_t ofs = segbase + GetHexValue(found,found);
		CBreakpoint* bp = CBreakpoint::AddMemBreakpoint(seg,ofs);
		if (bp) {
			bp->SetType(BKPNT_MEMORY_FREEZE);
			bp->SetValueFromMemory();
		}
		DEBUG_ShowMsg("DEBUG: Set memory freeze at %04X:%04llX with value: %s\n",seg,(unsigned long long)ofs,bp ? MemValueText(bp) : "??");
		return true;
	}

	if (command == "BPDEL") { // Delete Breakpoints
		uint8_t bpNr	= (uint8_t)GetHexValue(found,found); 
		if ((bpNr==0x00) && (*found=='*')) { // Delete all
			CBreakpoint::DeleteAll();
			Clear_SYSENTER_Debug();
			DEBUG_ShowMsg("DEBUG: Breakpoints deleted.\n");
		} else {
			// delete single breakpoint
			DEBUG_ShowMsg("DEBUG: Breakpoint deletion %s.\n",(CBreakpoint::DeleteByIndex(bpNr)?"success":"failure"));
		}
		return true;
	}

	if (command == "VRT") {
		DEBUG_HaltOnRetrace = true;
		command = "RUN";
	}

	if (command == "RUN") {
		DrawRegistersUpdateOld();
		debug_running = false;
		debugging=false;
		DrawCode();
		DrawInput();
		logBuffSuppressConsole = false;
		if (logBuffSuppressConsoleNeedUpdate) {
			logBuffSuppressConsoleNeedUpdate = false;
			DEBUG_RefreshPage(0);
		}

		Bits DEBUG_NullCPUCore(void);

		inhibit_int_breakpoint = true;
		int32_t ret = DEBUG_Run(1,false);
		inhibit_int_breakpoint = false;
		mainMenu.get_item("debugger_rundebug").check(false).refresh_item(mainMenu);
		mainMenu.get_item("debugger_runnormal").check(true).refresh_item(mainMenu);
		mainMenu.get_item("debugger_runwatch").check(false).refresh_item(mainMenu);
		mainMenu.get_item("mapper_debugger").check(false).refresh_item(mainMenu);

		DOSBOX_SetNormalLoop();	
		GFX_SetTitle(-1,-1,-1,is_paused);
		DEBUG_RunSteppedCallback(ret);
		return true;
	}

	if (command == "RUNWATCH") {
		auto oldcore = cpudecoder;
		runnormal = false;
		inhibit_int_breakpoint = true;
		int32_t ret = DEBUG_Run(1,true);
		inhibit_int_breakpoint = false;
		cpudecoder = oldcore;
		debug_running = true;
		debugging = true;
		CBreakpoint::ActivateBreakpoints();
		mainMenu.get_item("debugger_rundebug").check(false).refresh_item(mainMenu);
		mainMenu.get_item("debugger_runnormal").check(false).refresh_item(mainMenu);
		mainMenu.get_item("debugger_runwatch").check(true).refresh_item(mainMenu);
		mainMenu.get_item("mapper_debugger").check(false).refresh_item(mainMenu);
		DEBUG_DrawScreen();
		DEBUG_RunSteppedCallback(ret);
		return true;
	}

	if (command == "STEPIN") {
		/* External single-instruction step-into. Mirrors the KEY_F(11) trace-into
		 * path so the CPU decoder executes exactly one guest instruction inside
		 * DEBUG_Run(1,true) and returns before the command response is sent;
		 * execution therefore stays stopped in the debugger loop. */
		if (!debugging || debug_running) {
			DEBUG_ShowMsg("DEBUG: STEPIN requires the debugger to be stopped\n");
			return false;
		}
		exitLoop = false;
		mustCompleteInstruction = true;
		int32_t ret = DEBUG_Run(1,true);
		mustCompleteInstruction = false;
		DEBUG_RunSteppedCallback(ret);
		if (LongMode())
			DEBUG_ShowMsg("DEBUG: STEPIN CS:RIP=%04X:%016llX RAX=%016llX RBX=%016llX RCX=%016llX RDX=%016llX\n",SegValue(cs),
				(unsigned long long)cpu_long.rip,(unsigned long long)cpu_long.reg[0],(unsigned long long)cpu_long.reg[3],
				(unsigned long long)cpu_long.reg[1],(unsigned long long)cpu_long.reg[2]);
		else DEBUG_ShowMsg("DEBUG: STEPIN CS:IP=%04X:%04X AX=%04X BX=%04X CX=%04X DX=%04X\n",
			SegValue(cs),reg_eip,reg_ax,reg_bx,reg_cx,reg_dx);
		/* Keep the interactive display truthful after an external step. The
		 * F10/F11 key handlers refresh it, but an EXEC STEPIN bypasses them and
		 * check_rescroll has already been consumed, so do it explicitly with the
		 * existing update routines. */
		DrawRegistersUpdateOld();
		DEBUG_DrawScreen();
		return true;
	}

	if (command == "SAVESTATE" || command == "LOADSTATE") {
		/* Save or load a state from the debugger, for a front end with nobody at the window
		 * (an external client driving the mcp_server channel): the save state code shows no
		 * dialog, and the outcome is reported here. The argument is a slot, 1 to the last
		 * one, or a .sav file; with none, the current slot. Only with the debugger stopped,
		 * and never from a timer tick: the mcp_server channel is served from a tick handler
		 * while the guest runs, and loading a state there replaces the tick handler list the
		 * timer is walking (a BREAK followed by a load in one batch would otherwise get
		 * there). */
		bool SaveState_Unattended(bool load, size_t slot, const std::string &file);
		size_t GetGameState_Run(void);
		if (!debugging || debug_running) {
			DEBUG_ShowMsg("DEBUG: %s requires the debugger to be stopped\n", command.c_str());
			return false;
		}
		if (TIMER_InTickHandlers) {
			DEBUG_ShowMsg("DEBUG: %s cannot run from a timer tick: send it after the stop\n",
				command.c_str());
			return false;
		}
		const bool load = command == "LOADSTATE";
		const std::string arg = RawCommandArgument(str);
		const size_t slots = SaveState::SLOT_COUNT * SaveState::MAX_PAGE;
		size_t slot = GetGameState_Run();
		std::string file;
		if (!arg.empty()) {
			const bool digits = arg.find_first_not_of("0123456789") == std::string::npos;
			const unsigned long n = digits ? strtoul(arg.c_str(), NULL, 10) : 0;
			if (digits) {
				if (n < 1 || n > slots) {
					DEBUG_ShowMsg("DEBUG: %s slot must be 1 to %u\n", command.c_str(), (unsigned int)slots);
					return false;
				}
				slot = (size_t)(n - 1);
			}
			else {
				file = arg;
			}
		}
		/* A file must end in .sav, and hold it nowhere else: the flagged files are kept
		 * beside it under the same name with .sav made .dat, the first .sav found, and a
		 * name with none would put them over the state itself. The name is copied into a
		 * CROSS_LEN buffer on the way, so it is held to that. */
		if (!file.empty() && (file.size() < 4 || file.find(".sav") != file.size() - 4)) {
			DEBUG_ShowMsg("DEBUG: %s file must end in .sav and contain it nowhere else\n", command.c_str());
			return false;
		}
		if (file.size() >= CROSS_LEN) {
			DEBUG_ShowMsg("DEBUG: %s file name must be shorter than %u characters\n",
				command.c_str(), (unsigned int)CROSS_LEN);
			return false;
		}
		const std::string target = file.empty() ? "slot " + std::to_string(slot + 1) : file;
		if (!SaveState_Unattended(load, slot, file)) {
			DEBUG_ShowMsg("DEBUG: %s failed: %s (the log says why)\n", command.c_str(), target.c_str());
			return false;
		}
		bool SaveState_LoadsAfterReset(void);
		if (load && SaveState_LoadsAfterReset()) {
			DEBUG_ShowMsg("DEBUG: RUN resets the machine, DOSBox-X's own DOS then loads %s\n", target.c_str());
			return true;
		}
		DEBUG_ShowMsg("DEBUG: %s %s\n", load ? "Loaded" : "Saved", target.c_str());
		bool SaveState_SavedNested(void);
		if (!load && SaveState_SavedNested())
			DEBUG_ShowMsg("DEBUG: The stop is in the middle of a DOS or BIOS call that DOSBox-X runs: load this state only in the same call\n");
		if (load) {
			/* the machine was replaced: show the loaded one, as the F10/F11 keys would */
			DrawRegistersUpdateOld();
			SetCodeWinStart();
			DEBUG_DrawScreen();
		}
		return true;
	}

	if (command == "MEMREAD") {
		/* External bounded memory observation: returns the actual conventional
		 * RAM bytes through the debugger response. Read-only - it never executes
		 * a guest instruction, never writes guest memory or files, and refuses a
		 * request it cannot fully satisfy instead of substituting zero bytes. */
		if (!debugging || debug_running) {
			DEBUG_ShowMsg("DEBUG: MEMREAD requires the debugger to be stopped\n");
			return false;
		}
		if (cpu.pmode) {
			DEBUG_ShowMsg("DEBUG: MEMREAD supports real mode only\n");
			return false;
		}
		unsigned long seg = 0, ofs = 0, len = 0;
		int consumed = 0;
		char trailing = 0;
		if (sscanf(found, "%lx:%lx %lx%n", &seg, &ofs, &len, &consumed) != 3
				|| sscanf(found + consumed, " %c", &trailing) == 1
				|| seg > 0xFFFF || ofs > 0xFFFF || len < 1 || len > 256
				|| ofs + len > 0x10000) {
			DEBUG_ShowMsg("DEBUG: MEMREAD usage: MEMREAD <seg>:<off> <length 1-256> (hex)\n");
			return false;
		}
		unsigned long phys = seg * 16 + ofs;
		if (phys + len > 0xA0000) {
			DEBUG_ShowMsg("DEBUG: MEMREAD reads conventional RAM below A0000h only\n");
			return false;
		}
		char hex[2 * 256 + 1];
		for (unsigned long i = 0; i < len; i++) {
			uint8_t value = 0;
			if (mem_readb_checked((PhysPt)(phys + i), &value)) {
				DEBUG_ShowMsg("DEBUG: MEMREAD cannot read %04lX:%04lX\n", seg, ofs + i);
				return false;
			}
			snprintf(&hex[i * 2], 3, "%02X", (unsigned)value);
		}
		DEBUG_ShowMsg("DEBUG: MEMREAD %04lX:%04lX LEN=%04lX HEX=%s\n", seg, ofs, len, hex);
		return true;
	}

	if (command == "MEMMAP") { // Show the physical memory map as a CPU core that maps memory itself sees it
		DEBUG_ShowMemoryMap(found);
		return true;
	}

	if (command == "CPUSTATE") { // Show the full CPU state and check its conversion (see cpu_state.h)
		CPU_FullState state;
		std::string report;

		CPU_GetFullState(state);
		std::istringstream lines(CPU_FullStateToString(state));
		std::string line;
		while (std::getline(lines,line))
			DEBUG_ShowMsg("%s\n",line.c_str());
		if (CPU_FullStateRoundTripCheck(report))
			DEBUG_ShowMsg("DEBUG: CPUSTATE round trip OK\n");
		else
			DEBUG_ShowMsg("DEBUG: CPUSTATE round trip changed: %s\n",report.c_str());
		return true;
	}

    if (command == "A20") {
        void MEM_A20_Enable(bool enabled);
        bool MEM_A20_Enabled(void);

        command.clear();
		stream >> command;

        if (command == "ON" || command == "1")
            MEM_A20_Enable(true);
        else if (command == "OFF" || command == "0")
            MEM_A20_Enable(false);
        else if (command == "")
            DEBUG_ShowMsg("A20 gate is %s",MEM_A20_Enabled() ? "ON" : "OFF");
        else
            return false;

        return true;
    }

    if (command == "PIC") { // interrupt controller state/controls
        void DEBUG_PICSignal(int irq,bool raise);
        void DEBUG_PICMask(int irq,bool mask);
        void DEBUG_PICAck(int irq);
        void DEBUG_LogPIC(void);

        DEBUG_BeginPagedContent();

        command.clear();
		stream >> command;

        if (command == "MASKIRQ") {
            std::string what;
            stream >> what;
            int irq = atoi(what.c_str());
            DEBUG_PICMask(irq,true);
        }
        else if (command == "UNMASKIRQ") {
            std::string what;
            stream >> what;
            int irq = atoi(what.c_str());
            DEBUG_PICMask(irq,false);
        }
        else if (command == "ACKIRQ") { /* debugging: manually acknowledge an IRQ where the DOS program failed to do so */
            std::string what;
            stream >> what;
            int irq = atoi(what.c_str());
            DEBUG_PICAck(irq);
        }
        else if (command == "LOWERIRQ") { /* manually lower an IRQ signal */
            std::string what;
            stream >> what;
            int irq = atoi(what.c_str());
            DEBUG_PICSignal(irq,false);
        }
        else if (command == "RAISEIRQ") { /* manually raise an IRQ signal */
            std::string what;
            stream >> what;
            int irq = atoi(what.c_str());
            DEBUG_PICSignal(irq,true);
        }
        else if (command == "") {
            DEBUG_LogPIC();
        }
        else {
            DEBUG_EndPagedContent();
            return false;
        }

        DEBUG_EndPagedContent();

        return true;
    }

	if (command == "C") { // Set code overview
		const uint64_t segbase = LongSegmentBase(found);
		uint16_t codeSeg = (uint16_t)GetHexValue(found,found); found++;
		uint64_t codeOfs = segbase + GetHexValue(found,found);
		DEBUG_ShowMsg("DEBUG: Set code overview to %04X:%04llX\n",codeSeg,(unsigned long long)codeOfs);
		codeViewData.useCS	= codeSeg;
		codeViewData.useEIP = codeOfs;
		codeViewData.cursorPos = 0;
		return true;
	}

	if (command == "D") { // Set data overview
		const uint64_t segbase = LongSegmentBase(found);
		dataSeg = (uint16_t)GetHexValue(found,found); SkipSpace(found);
		if (*found == ':') { // allow seg:off syntax
			found++;
			SkipSpace(found);
		}
		dataOfs = segbase + GetHexValue(found,found); SkipSpace(found);
		dbg.set_data_view(DBGBlock::DATV_SEGMENTED);
		DEBUG_ShowMsg("DEBUG: Set data overview to %04X:%04llX\n",dataSeg,(unsigned long long)dataOfs);
		return true;
	}

	if (command == "DV") { // Set data overview
		dataSeg = 0;
		dataOfs = GetHexValue(found,found); SkipSpace(found);
		dbg.set_data_view(DBGBlock::DATV_VIRTUAL);
		DEBUG_ShowMsg("DEBUG: Set data overview to %04X:%04llX\n",dataSeg,(unsigned long long)dataOfs);
		return true;
	}

	if (command == "DP") { // Set data overview
		dataSeg = 0;
		dataOfs = GetHexValue(found,found); SkipSpace(found);
		dbg.set_data_view(DBGBlock::DATV_PHYSICAL);
		DEBUG_ShowMsg("DEBUG: Set data overview to %04X:%04llX\n",dataSeg,(unsigned long long)dataOfs);
		return true;
	}

#if C_HEAVY_DEBUG

	if (command == "LOG") { // Create Cpu normal log file
		cpuLogType = 1;
		command = "logcode";
	}

	if (command == "LOGS") { // Create Cpu short log file
		cpuLogType = 0;
		command = "logcode";
	}

	if (command == "LOGL") { // Create Cpu long log file
		cpuLogType = 2;
		command = "logcode";
	}

	if (command == "LOGC") { // Create Cpu coverage log file
		cpuLogType = 3;
		command = "logcode";
	}

	if (command == "logcode") { //Shared code between all logs
		DEBUG_ShowMsg("DEBUG: Starting log\n");
		cpuLogFile.open("LOGCPU.TXT");
		if (!cpuLogFile.is_open()) {
			DEBUG_ShowMsg("DEBUG: Logfile couldn't be created.\n");
			return false;
		}
		//Initialize log object
		cpuLogFile << hex << noshowbase << setfill('0') << uppercase;
		cpuLog = true;
		cpuLogCounter = (int)GetHexValue(found,found);

		debugging = false;
		CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP());
		DOSBOX_SetNormalLoop();	
		return true;
	}

#endif

	if (command == "INTT") { //trace int.
		uint8_t intNr = (uint8_t)GetHexValue(found,found);
		DEBUG_ShowMsg("DEBUG: Tracing INT %02X\n",intNr);
		CPU_HW_Interrupt(intNr);
		SetCodeWinStart();
		return true;
	}

	if (command == "INT") { // start int.
		uint8_t intNr = (uint8_t)GetHexValue(found,found);
		DEBUG_ShowMsg("DEBUG: Starting INT %02X\n",intNr);
		CBreakpoint::AddBreakpoint(SegValue(cs),DebugIP(), true);
		CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP()-1u);
		debugging = false;
		DrawCode();
        mainMenu.get_item("debugger_rundebug").check(false).refresh_item(mainMenu);
        mainMenu.get_item("debugger_runnormal").check(true).refresh_item(mainMenu);
        mainMenu.get_item("debugger_runwatch").check(false).refresh_item(mainMenu);
        mainMenu.get_item("mapper_debugger").check(false).refresh_item(mainMenu);
		DOSBOX_SetNormalLoop();
		CPU_HW_Interrupt(intNr);
		return true;
	}

	if (command == "SELINFO") {
		while (found[0] == ' ') found++;
		char out1[200],out2[200];
		GetDescriptorInfo(found,out1,out2);
        DEBUG_ShowMsg("SelectorInfo %s:\n", found);
        DEBUG_ShowMsg("%s\n", out1);
        DEBUG_ShowMsg("%s\n", out2);
		return true;
	}

	if (command == "DOS") {
		stream >> command;
		if (command == "MCBS") LogMCBS();
		else if (command == "DEVS") LogDEVS();
		else if (command == "KERN") LogDOSKernMem();
		else if (command == "XMS") LogXMS();
#if !defined(OSFREE)
		else if (command == "EMS") LogEMS();
#endif
		else if (command == "FNKEY") LogFNKEY();
		else return false;

		return true;
	}

    if (command == "BIOS") {
        stream >> command;

        if (command == "MEM") LogBIOSMem();
        else return false;

        return true;
    }

    if (command == "MMX") { // MMX [=B|=W|=D|=Q|=S] [regindex] [command ...]
        while (*found == ' ') found++;

        char format = 'a'; /* internal: 'a' for "auto" */
        if (*found == '=') { /* =q as quads =d as dword =w as word =b as byte */
            found++;
            format = *found++;
            while (*found == ' ') found++;
        }

        int which = (*found != 0 && isxdigit(*found)) ? (int)strtol(found,&found,16) : -1; /* accept index as hexadecimal to be consistent with the rest of the debugger */
        while (*found == ' ') found++;

        /* is this an alternate command? */
        std::string subcommand;
        {
            char *start = found;
            while (*found != 0 && *found != ' ') found++;
            subcommand = std::string(start,(size_t)(found-start));
            while (*found == ' ') found++;
        }

	if (subcommand.empty()) {
            if (format == 'a') format = 'Q'; // =Q is default
            if (which >= 0 && which <= 7) {
                DEBUG_PrintMMX(which,format);
            }
            else {
                DEBUG_ShowMsg("MMX register contents:");
                for (which=0;which < 8;which++)
                    DEBUG_PrintMMX(which,format);
            }

            return true;
        }
        else if (subcommand == "SET") { /* remember this function capitalizes the entire string */
            if (which < 0 || which > 7) return false; // regindex is REQUIRED here
            // MMX [=B|=W|=D|=Q|=S] <regindex> SET [val,val,...]
            //
            // if you don't want to change a particular part of the MMX register, set val to nothing or ""
            // i.e. to set only the low 16 bits use =W 0 ,,,val
            static constexpr unsigned int param_max = 8;
            bool paramexist[param_max];
            bool paramfset[param_max];
            double paramf[param_max];
            uint64_t param[param_max];
            bool hasfloat=false;
            unsigned int pi=0;

            while (*found != 0 && pi < param_max) {
                if (*found == ',') {
                    found++;
                    paramexist[pi++] = false; // none specified, ok.
                    while (*found == ' ') found++;
                    continue; // skip space , space scan below
                }
                else if (found[0] == '\"' && found[1] == '\"') {
                    found += 2;
                    paramexist[pi++] = false; // none specified, ok.
                }
                else if (found[0] == 'M' && found[1] == 'M' && isxdigit(found[2])) { // i.e. "MM3", allow using other MMX registers as a value
                    found += 2;
                    int idx = strtol(found,&found,16);
                    if (idx >= 0 && idx <= 7) {
                        param[pi] = reg_mmx[idx]->q;
                        paramexist[pi] = true;
                        paramfset[pi] = false;
                        pi++;
                    }
                    else {
                        paramexist[pi] = false;
                        pi++;
                    }
                }
                else if (lookslikefloat(found)) {
                    paramf[pi] = strtod(found,&found);
                    paramexist[pi] = true;
                    paramfset[pi] = true;
                    hasfloat = true;
                    pi++;
                }
                else {
                    // FIXME: GetHexValue has a 32-bit datatype limit and therefore is unsuitable for 64-bit constants
                    bool parsed = false;
                    uint32_t r = GetHexValue(found,found,&parsed);
                    if (!parsed) return false;
                    param[pi] = (uint64_t)r;
                    paramexist[pi] = true;
                    paramfset[pi] = false;
                    pi++;
                }

                while (*found == ' ') found++;

                if (*found == ',') {
                    found++;
                    while (*found == ' ') found++;
                }
                else {
                    break; // I guess that's the end of the value
                }
            }

            /* if format wasn't specified, auto determine from number of parameters */
            if (format == 'a') {
                if (pi > 4) format = 'B';
                else if (pi > 2) format = 'W';
                else if (pi > 1) format = hasfloat ? 'S' : 'D';
                else format = 'Q';
            }

            if (pi == 0) {
                // um... I guess we're not setting anything, OK then.
                return true;
            }

            while (pi < param_max) paramexist[pi++] = false;

            // FIXME: This could be simple for() loops without copy-pasta if the MMX_reg struct had arrays
            if (format == 'B') {
                if (paramexist[0]) reg_mmx[which]->ub.b7 = param[0];
                if (paramexist[1]) reg_mmx[which]->ub.b6 = param[1];
                if (paramexist[2]) reg_mmx[which]->ub.b5 = param[2];
                if (paramexist[3]) reg_mmx[which]->ub.b4 = param[3];
                if (paramexist[4]) reg_mmx[which]->ub.b3 = param[4];
                if (paramexist[5]) reg_mmx[which]->ub.b2 = param[5];
                if (paramexist[6]) reg_mmx[which]->ub.b1 = param[6];
                if (paramexist[7]) reg_mmx[which]->ub.b0 = param[7];
            }
            else if (format == 'W') {
                if (paramexist[0]) reg_mmx[which]->uw.w3 = param[0];
                if (paramexist[1]) reg_mmx[which]->uw.w2 = param[1];
                if (paramexist[2]) reg_mmx[which]->uw.w1 = param[2];
                if (paramexist[3]) reg_mmx[which]->uw.w0 = param[3];
            }
            else if (format == 'D') {
                if (paramexist[0]) reg_mmx[which]->ud.d1 = param[0];
                if (paramexist[1]) reg_mmx[which]->ud.d0 = param[1];
            }
            else if (format == 'S') {
                if (paramexist[0]) {
                    if (paramfset[0]) *((float*)(&param[0])) = (float)paramf[0]; /* which becomes u32[] */
                    reg_mmx[which]->ud.d1 = param[0];
                }
                if (paramexist[1]) {
                    if (paramfset[1]) *((float*)(&param[1])) = (float)paramf[1]; /* which becomes u32[] */
                    reg_mmx[which]->ud.d0 = param[1];
                }
            }
            else { // 'Q'
                if (paramexist[0]) reg_mmx[which]->q = param[0];
            }

            DEBUG_PrintMMX(which,format);
            return true;
        }
    }

    // NTS: S = single precision float   F = double precision float   X = 128-bit unsigned integer constant
    if (command == "SSE") { // SSE [=B|=W|=D|=Q|=X|=S|=F] [regindex] [command ...]
        while (*found == ' ') found++;

        char format = 'a'; /* internal: 'a' for "auto" */
        if (*found == '=') { /* =q as quads =d as dword =w as word =b as byte */
            found++;
            format = *found++;
            while (*found == ' ') found++;
        }

        int which = (*found != 0 && isxdigit(*found)) ? (int)strtol(found,&found,16) : -1; /* accept index as hexadecimal to be consistent with the rest of the debugger */
        while (*found == ' ') found++;

        /* is this an alternate command? */
        std::string subcommand;
        {
            char *start = found;
            while (*found != 0 && *found != ' ') found++;
            subcommand = std::string(start,(size_t)(found-start));
            while (*found == ' ') found++;
        }

	if (subcommand.empty()) {
            if (format == 'a') format = 'S'; // =S is default (TODO: Wouldn't it be nice if XMM regs remembered the last datatype used with them so we can use that?)
            if (which >= 0 && which < (int)DebugXMMCount()) {
                DEBUG_PrintSSE(which,format);
            }
            else {
                DEBUG_ShowMsg("SSE register contents:");
                for (which=0;which < (int)DebugXMMCount();which++)
                    DEBUG_PrintSSE(which,format);
            }

            return true;
        }
        else if (subcommand == "SET") { /* remember this function capitalizes the entire string */
            if (which < 0 || which >= (int)DebugXMMCount()) return false; // regindex is REQUIRED here
            // MMX [=B|=W|=D|=Q] <regindex> SET [val,val,...]
            //
            // if you don't want to change a particular part of the MMX register, set val to nothing or ""
            // i.e. to set only the low 16 bits use =W 0 ,,,val
            static constexpr unsigned int param_max = 16;
            bool paramexist[param_max];
            bool paramfset[param_max];
            double paramf[param_max];
            XMM_Reg param[param_max];
            bool hasfloat=false;
            unsigned int pi=0;

            while (*found != 0 && pi < param_max) {
                if (*found == ',') {
                    found++;
                    paramexist[pi++] = false; // none specified, ok.
                    while (*found == ' ') found++;
                    continue; // skip space , space scan below
                }
                else if (found[0] == '\"' && found[1] == '\"') {
                    found += 2;
                    paramexist[pi++] = false; // none specified, ok.
                }
                else if (found[0] == 'X' && found[1] == 'M' && found[2] == 'M' && isxdigit(found[3])) { // i.e. "XMM3", allow using other XMM registers as a value
                    found += 3;
                    int idx = strtol(found,&found,16);
                    if (idx >= 0 && idx < (int)DebugXMMCount()) {
                        param[pi] = DebugXMM((unsigned int)idx);
                        paramexist[pi] = true;
                        paramfset[pi] = false;
                        pi++;
                    }
                    else {
                        paramexist[pi] = false;
                        pi++;
                    }
                }
                else if (found[0] == 'M' && found[1] == 'M' && isxdigit(found[2])) { // i.e. "MM3", allow using other MMX registers as a value
                    found += 2;
                    int idx = strtol(found,&found,16);
                    if (idx >= 0 && idx <= 7) {
                        param[pi].u64[0] = reg_mmx[idx]->q;
                        param[pi].u64[1] = 0;
                        paramexist[pi] = true;
                        paramfset[pi] = false;
                        pi++;
                    }
                    else {
                        paramexist[pi] = false;
                        pi++;
                    }
                }
                else if (lookslikefloat(found)) {
                    paramf[pi] = strtod(found,&found);
                    paramexist[pi] = true;
                    paramfset[pi] = true;
                    hasfloat = true;
                    pi++;
                }
                else {
                    // FIXME: GetHexValue has a 32-bit datatype limit outside of long mode and therefore is unsuitable for 64-bit constants
                    bool parsed = false;
                    uint64_t r = GetHexValue(found,found,&parsed);
                    if (!parsed) return false;
                    param[pi].u32[0] = (uint32_t)r;
                    param[pi].u32[1] = (uint32_t)(r >> 32u);
                    param[pi].u32[2] = 0;
                    param[pi].u32[3] = 0;
                    paramexist[pi] = true;
                    paramfset[pi] = false;
                    pi++;
                }

                while (*found == ' ') found++;

                if (*found == ',') {
                    found++;
                    while (*found == ' ') found++;
                }
                else {
                    break; // I guess that's the end of the value
                }
            }

            /* if format wasn't specified, auto determine from number of parameters */
            if (format == 'a') {
                if (pi > 8) format = 'B';
                else if (pi > 4) format = 'W';
                else if (pi > 2) format = hasfloat ? 'S' : 'D';
                else if (pi > 1) format = hasfloat ? 'F' : 'Q';
                else format = 'X';
            }

            if (pi == 0) {
                // um... I guess we're not setting anything, OK then.
                return true;
            }

            while (pi < param_max) paramexist[pi++] = false;

            XMM_Reg target = DebugXMM((unsigned int)which);

            if (format == 'B') {
                for (unsigned int i=0;i < 16;i++) {
                    if (paramexist[i]) target.u8[15-i] = param[i].u8[0];
                }
            }
            else if (format == 'W') {
                for (unsigned int i=0;i < 8;i++) {
                    if (paramexist[i]) target.u16[7-i] = param[i].u16[0];
                }
            }
            else if (format == 'S') {
                for (unsigned int i=0;i < 4;i++) {
                    if (paramexist[i]) {
                        if (paramfset[i]) param[i].f32[0].v = (float)paramf[i]; /* which becomes u32[] */
                        target.u32[3-i] = param[i].u32[0];
                    }
                }
            }
            else if (format == 'D') {
                for (unsigned int i=0;i < 4;i++) {
                    if (paramexist[i]) target.u32[3-i] = param[i].u32[0];
                }
            }
            else if (format == 'F') {
                for (unsigned int i=0;i < 2;i++) {
                    if (paramexist[i]) {
                        if (paramfset[i]) param[i].f64[0].v = paramf[i]; /* which becomes u64[] */
                        target.u64[1-i] = param[i].u64[0];
                    }
                }
            }
            else if (format == 'Q') {
                for (unsigned int i=0;i < 2;i++) {
                    if (paramexist[i]) target.u64[1-i] = param[i].u64[0];
                }
            }
            else if (format == 'X') {
                if (paramexist[0]) target = param[0];
            }

            DebugSetXMM((unsigned int)which,target);
            DEBUG_PrintSSE(which,format);
            return true;
        }
    }

    if (command == "GUS") {
        std::string subcommand;
        {
            char *start = found;
            while (*found != 0 && *found != ' ') found++;
            subcommand = std::string(start,(size_t)(found-start));
            while (*found == ' ') found++;
        }

        if (subcommand.empty()) {
            DEBUG_BeginPagedContent();
            DEBUG_PrintGUS();
            DEBUG_EndPagedContent();
            return true;
        }
    }

    if (command == "VRD") {
        VGA_DebugRedraw();
        return true;
    }

    if (command == "RTC") {
        while (*found == ' ') found++;
        command.clear(); // iostream >> command does not update "command" if there is no string there, so it's basically fancy scanf() then!
        stream >> command;
        while (*found != 0 && *found != ' ') found++;
        while (*found == ' ') found++;

        if (command == "") {
            DEBUG_PrintRTC();
            return true;
        }
    }

    if (command == "VGA") {
        while (*found == ' ') found++;
        command.clear(); // iostream >> command does not update "command" if there is no string there, so it's basically fancy scanf() then!
        stream >> command;
        while (*found != 0 && *found != ' ') found++;
        while (*found == ' ') found++;

        if (IS_PC98_ARCH) {
            DEBUG_ShowMsg("VGA debugger commands not available in PC-98 mode");
            return false;
        }

	if (command == "DS") {
		std::string cmd2;
		while (*found == ' ') found++;
		stream >> cmd2;
		while (*found != 0 && *found != ' ') found++;
		while (*found == ' ') found++;

		if (cmd2 == "START") {
			bool sum = false;
			if (*found == '+') { sum = true; found++; }
			VGA_DebugOverrideStart(strtoul(found,NULL,16/*hexadecimal*/),sum);
			VGA_DebugRedraw();
		}
		else if (cmd2 == "X") {
			VGA_ResetDebugOverrides();
			VGA_DebugRedraw();
		}
		else {
			DEBUG_ShowMsg("Unknown VGA debug command");
			return false;
		}
	}
	else if (command == "FONTDUMP") { // Dump font RAM to file
		/* Rule: If the file extension is .BIN, write the entire contents of bitplane 2 where the font resides (64KB).
		 *       If the file extension is .BMP, write only the visible font characters in a neat 8x8 (256) matrix.
		 *       If you run this when EGA/VGA graphics are active, you will get "jibberish" based on the graphics on
		 *       screen, and that is your fault.
		 * TODO: VGA 512-char mode? */
		if (IS_PC98_ARCH) {
			LOG_MSG("Command not available in PC-98 mode");
			return false;
		}
		else if (!IS_EGAVGA_ARCH) {
			LOG_MSG("Command requires EGA, VGA, or SVGA machine type");
			return false;
		}
		else {
			std::string filename;
			const char *fext;

			while (*found == ' ') found++;
			while (*found != 0 && *found != ' ') filename += *found++;
			while (*found == ' ') found++;

			/* Possible parameters following the filename here */

			fext = (const char*)strrchr(filename.c_str(),'.');
			if (fext == NULL) fext = "";

			if (!strcasecmp(fext,".bin")) {
				VGA_DumpFontRamBIN(filename.c_str());
			}
			else if (!strcasecmp(fext,".bmp")) {
				VGA_DumpFontRamBMP(filename.c_str());
			}
			else {
				LOG_MSG("Unknown file extension '%s' in '%s'. Please use .BIN or .BMP",fext,filename.c_str());
				return false;
			}
		}
	}
	else if (command == "CRTC") {
            DEBUG_ShowMsg("VGA CRTC info: index=%02xh readonly=%u",vga.crtc.index,vga.crtc.read_only?1:0);
            DEBUG_ShowMsg("htotal=%02xh hdend=%02xh strhb=%02xh endhb=%02xh strrt=%02xh endrt=%02xh",
                vga.crtc.horizontal_total,              vga.crtc.horizontal_display_end,
                vga.crtc.start_horizontal_blanking,     vga.crtc.end_horizontal_blanking,
                vga.crtc.start_horizontal_retrace,      vga.crtc.end_horizontal_retrace);
            DEBUG_ShowMsg("vtotal=%02xh overflow=%02xh prerwscn=%02xh maxscnl=%02xh offset=%02xh",
                vga.crtc.vertical_total,                vga.crtc.overflow,
                vga.crtc.preset_row_scan,               vga.crtc.maximum_scan_line,
                vga.crtc.offset);
            DEBUG_ShowMsg("curs-st=%02xh curs-en=%02xh start-addr=%02x%02xh curs-loc=%02x%02xh",
                vga.crtc.cursor_start,                  vga.crtc.cursor_end,
                vga.crtc.start_address_high,            vga.crtc.start_address_low,
                vga.crtc.cursor_location_high,          vga.crtc.cursor_location_low);
            DEBUG_ShowMsg("strvrt=%02xh endvrt=%02xh vdend=%02xh underline=%02xh modectrl=%02xh",
                vga.crtc.vertical_retrace_start,        vga.crtc.vertical_retrace_end,
                vga.crtc.vertical_display_end,          vga.crtc.underline_location,
                vga.crtc.mode_control);
            DEBUG_ShowMsg("strvhb=%02xh endvhb=%02xh linecomp=%02xh",
                vga.crtc.start_vertical_blanking,       vga.crtc.end_vertical_blanking,
                vga.crtc.line_compare);
        }
        else if (command == "GC") {
            DEBUG_ShowMsg("VGA Graphics controller info: index=%02xh setreset=%02xh",vga.gfx.index,vga.gfx.set_reset);
            DEBUG_ShowMsg("enablesetreset=%02xh color-comp=%02xh data-rotate=%02xh rdmapsel=%02xh",
                vga.gfx.enable_set_reset,   vga.gfx.color_compare,  vga.gfx.data_rotate,
                vga.gfx.read_map_select);
            DEBUG_ShowMsg("mode=%02xh misc=%02xh color-dont-care=%02xh bitmask=%02xh",
                vga.gfx.mode,               vga.gfx.miscellaneous,  vga.gfx.color_dont_care,
                vga.gfx.bit_mask);
        }
        else if (command == "DAC") {
            // FIXME: Remove this var, use vga.dac.bits == 8 instead!
            extern bool vga_8bit_dac;

            DEBUG_ShowMsg("VGA DAC info: bits=%u pel_mask=%02xh pel_index[RGB]=%02xh",
                vga_8bit_dac ? 8 : 6,//FIXME
                vga.dac.pel_mask,       vga.dac.pel_index);
            DEBUG_ShowMsg("state=%02xh write_index=%02xh read_index=%02xh first_changed=%u",
                vga.dac.state,          vga.dac.write_index,
                vga.dac.read_index,     (unsigned int)vga.dac.first_changed);
            DEBUG_ShowMsg("hidac_counter=%u reg02=%02xh",
                vga.dac.hidac_counter,  vga.dac.reg02);
        }
        else if (command == "DACPAL") {
            std::string cpptmp;
            char tmp[64];

            DEBUG_BeginPagedContent();

            DEBUG_ShowMsg("VGA DAC palette (RGB):");
            for (unsigned int i=0;i < 256;i += 8) {
                sprintf(tmp,"%02x: ",i);
                cpptmp = tmp;

                for (unsigned int c=0;c < 8;c++) {
                    sprintf(tmp,"%02x%02x%02x%c",
                        vga.dac.rgb[i+c].red,
                        vga.dac.rgb[i+c].green,
                        vga.dac.rgb[i+c].blue,
                        c == 3 ? '-' : ' '
                    );
                    cpptmp += tmp;
                }

                DEBUG_ShowMsg("%s",cpptmp.c_str());
            }

            DEBUG_EndPagedContent();
        }
        else if (command == "SEQ") {
            DEBUG_ShowMsg("VGA Sequencer info: index=%02xh",vga.seq.index);
            DEBUG_ShowMsg("reset=%02xh clockmode=%02xh map_mask=%02xh charmapsel=%02xh memmode=%02xh",
                vga.seq.reset,      vga.seq.clocking_mode,      vga.seq.map_mask,
                vga.seq.character_map_select,                   vga.seq.memory_mode);
        }
        else if (command == "AC") {
            std::string cpptmp;
            char tmp[64];

            DEBUG_ShowMsg("VGA Attribute Controller info: attrindexmode=%u",vga.internal.attrindex?1:0);
            DEBUG_ShowMsg("mode_control=%02xh horz-pel-pan=%02xh overscan-color=%02xh",
                vga.attr.mode_control,  vga.attr.horizontal_pel_panning,
                vga.attr.overscan_color);
            DEBUG_ShowMsg("color-plane-en=%02xh color-select=%02xh index=%02xh",
                vga.attr.color_plane_enable,    vga.attr.color_select,  vga.attr.index);
            DEBUG_ShowMsg("disabled-by-index=%u disabled-by-idx1-bit5=%u index-written=%u",
                (vga.attr.disabled & 1) ? 1 : 0,
                (vga.attr.disabled & 2) ? 1 : 0,
                vga.internal.attrindex);

            cpptmp = " ";
            for (unsigned int i=0;i < 16;i++) {
                sprintf(tmp,"%02x%c",vga.attr.palette[i],((i&3) == 3 && i != 15) ? '-' : ' ');
                cpptmp += tmp;
            }

            DEBUG_ShowMsg("palette={%s}",cpptmp.c_str());
        }
        else if (command == "DRAW") {
            DEBUG_ShowMsg("VGA draw info: resizing=%u width=%lu height=%lu blocks=%lu",
                vga.draw.resizing?1:0,(unsigned long)vga.draw.width,(unsigned long)vga.draw.height,(unsigned long)vga.draw.blocks);
            DEBUG_ShowMsg("address=%lxh panning=%lu bytes-skip=%lu lin-mask=%lx pln-mask=%lx",
                (unsigned long)vga.draw.address,(unsigned long)vga.draw.panning,(unsigned long)vga.draw.bytes_skip,
                (unsigned long)vga.draw.linear_mask,(unsigned long)vga.draw.planar_mask);
            DEBUG_ShowMsg("addr-add=%lxh line-length=%lu addrline-total=%lu addrline=%lu",
                (unsigned long)vga.draw.address_add,(unsigned long)vga.draw.line_length,
                (unsigned long)vga.draw.address_line_total,(unsigned long)vga.draw.address_line);
            DEBUG_ShowMsg("line-total=%lu vblank-skip=%lu lines-done=%lu split-line=%lu",
                (unsigned long)vga.draw.lines_total,(unsigned long)vga.draw.vblank_skip,
                (unsigned long)vga.draw.lines_done,(unsigned long)vga.draw.split_line);
            DEBUG_ShowMsg("byte-pan-shft=%lu render-stop=%lu render-max=%lu scrn-ratio=%.3f",
                (unsigned long)vga.draw.byte_panning_shift,(unsigned long)vga.draw.render_step,
                (unsigned long)vga.draw.render_max,vga.draw.screen_ratio);
            DEBUG_ShowMsg("blinking=%lu blink=%u char9dot=%u has-split=%u vret-trig=%u",
                (unsigned long)vga.draw.blinking,vga.draw.blink?1:0,
                vga.draw.char9dot?1:0,vga.draw.has_split?1:0,
                vga.draw.vret_triggered?1:0);
            DEBUG_ShowMsg("bpp=%lu curs-addr=%lxh curs-s=%u curs-e=%u curs-c=%u curs-d=%u curs-en=%u",
                (unsigned long)vga.draw.bpp,
                (unsigned long)vga.draw.cursor.address,
                vga.draw.cursor.sline,
                vga.draw.cursor.eline,
                vga.draw.cursor.count,
                vga.draw.cursor.delay,
                vga.draw.cursor.enabled);
// TODO: Remove vga.draw.refresh, appears to be unused
        }
        else if (command == "MODE") {
            DEBUG_ShowMsg("VGA mode info:");
            DEBUG_ShowMsg("mode=%s vref=%.3fHz href=%.3fHz chrclk=%.3fHz dotclk=%.3fHz",
                mode_texts[vga.mode],1000.0/vga.draw.delay.vtotal,1000.0/vga.draw.delay.htotal,
                vga.draw.clock,vga.draw.oscclock);
            DEBUG_ShowMsg("disp-start=%lxh real-start=%lxh retrace=%u scanlen=%lu cursor-start=%lxh",
                (unsigned long)vga.config.display_start,
                (unsigned long)vga.config.real_start,
                vga.config.retrace?1:0,
                (unsigned long)vga.config.scan_len,
                (unsigned long)vga.config.cursor_start);
            DEBUG_ShowMsg("line-compare=%lu chained=%u compat-chain4=%u pel-pan=%u hline-skip=%u",
                (unsigned long)vga.config.line_compare,
                vga.config.chained,
                (unsigned int)vga.config.compatible_chain4,
                (unsigned int)vga.config.pel_panning,
                (unsigned int)vga.config.hlines_skip);
            DEBUG_ShowMsg("byte-skip=%u addr-shift=%u rd-mode=%u wr-mode=%u rdmap-sel=%u",
                (unsigned int)vga.config.bytes_skip,
                (unsigned int)vga.config.addr_shift,
                (unsigned int)vga.config.read_mode,
                (unsigned int)vga.config.write_mode,
                (unsigned int)vga.config.read_map_select);
            DEBUG_ShowMsg("col-dont-care=%u color-compare=%u data-rotate=%u raster-op=%02xh",
                (unsigned int)vga.config.color_dont_care,
                (unsigned int)vga.config.color_compare,
                (unsigned int)vga.config.data_rotate,
                (unsigned int)vga.config.raster_op);
            DEBUG_ShowMsg("fbmsk=%x fmmsk=%x fnmmsk=%x fsr=%x fnesr=%x fesr=%x feasr=%x",
                vga.config.full_bit_mask,
                vga.config.full_map_mask,
                vga.config.full_not_map_mask,
                vga.config.full_set_reset,
                vga.config.full_not_enable_set_reset,
                vga.config.full_enable_set_reset,
                vga.config.full_enable_and_set_reset);
	    {
		    std::string s;

		    if (vga.complexity.flags & VGACMPLX_MAP_MASK) s += "mapmask|";
		    if (vga.complexity.flags & VGACMPLX_NON_EXTENDED) s += "nonextend|";
		    if (vga.complexity.flags & VGACMPLX_ODDEVEN) s += "oddeven|";
		    if (vga.complexity.flags & VGACMPLX_BITMASK) s += "bitmask|";
		    if (vga.complexity.flags & VGACMPLX_COLORDONTCARE) s += "clrdontcare|";
		    if (vga.complexity.flags & VGACMPLX_WRITEMODE) s += "wrmode|";
		    if (vga.complexity.flags & VGACMPLX_READMODE) s += "rdmode|";
		    if (vga.complexity.flags & VGACMPLX_ROPROT) s += "roprot|";
		    if (vga.complexity.flags & VGACMPLX_SETRESET) s += "setreset|";
		    DEBUG_ShowMsg("complexity-flags=0x%lx=%s",(unsigned long)vga.complexity.flags,s.c_str());
	    }
        }
        else {
            return false;
        }

        return true;
   }

    if (command == "PC98") {
        stream >> command;

        if (!IS_PC98_ARCH) {
            DEBUG_ShowMsg("PC-98 debugger commands not available except in PC-98 mode");
            return false;
        }

        if (command == "MODE") {
            DEBUG_ShowMsg("Mode info:");
            DEBUG_ShowMsg("mode=%s vref=%.3fHz href=%.3fHz chrclk=%.3fHz dotclk=%.3fHz",
                mode_texts[vga.mode],1000.0/vga.draw.delay.vtotal,1000.0/vga.draw.delay.htotal,
                vga.draw.clock,vga.draw.oscclock);
        }
        else if (command == "DACPAL") {
            std::string cpptmp;
            char tmp[64];

            DEBUG_BeginPagedContent();

            cpptmp = "Current analog palette index: ";
            sprintf(tmp,"%02xh\n",pc98_16col_analog_rgb_palette_index);
            cpptmp += tmp;

            DEBUG_ShowMsg("Digital 8-color DAC palette (RGB):");
            for (unsigned int i=0;i < 8;i += 8) {
                sprintf(tmp,"%02x: ",i);
                cpptmp = tmp;

                for (unsigned int c=0;c < 8;c++) {
                    sprintf(tmp,"%01x",pc98_pal_digital[i+c]);
                    cpptmp += tmp;
                }

                DEBUG_ShowMsg("%s",cpptmp.c_str());
            }

            DEBUG_ShowMsg("Analog 16-color DAC palette (RGB):");
            for (unsigned int i=0;i < 16;i += 8) {
                sprintf(tmp,"%02x: ",i);
                cpptmp = tmp;

                for (unsigned int c=0;c < 8;c++) {
                    sprintf(tmp,"%01x%01x%01x%c",
                        pc98_pal_analog[((i+c)*3)+1], /* R */
                        pc98_pal_analog[((i+c)*3)+0], /* G */
                        pc98_pal_analog[((i+c)*3)+2], /* B */
                        c == 3 ? '-' : ' '
                    );
                    cpptmp += tmp;
                }

                DEBUG_ShowMsg("%s",cpptmp.c_str());
            }

            DEBUG_ShowMsg("VGA DAC palette (RGB):");
            for (unsigned int i=0;i < 256;i += 8) {
                sprintf(tmp,"%02x: ",i);
                cpptmp = tmp;

                for (unsigned int c=0;c < 8;c++) {
                    sprintf(tmp,"%02x%02x%02x%c",
                        pc98_pal_vga[((i+c)*3)+1], /* R */
                        pc98_pal_vga[((i+c)*3)+0], /* G */
                        pc98_pal_vga[((i+c)*3)+2], /* B */
                        c == 3 ? '-' : ' '
                    );
                    cpptmp += tmp;
                }

                DEBUG_ShowMsg("%s",cpptmp.c_str());
            }

            DEBUG_EndPagedContent();
        }
        else if (command == "GRAPHICS") {
            const auto &gdc = pc98_gdc[GDC_SLAVE];
            std::string cpptmp;

            cpptmp.clear();
            if (gdc_analog) {
                if (pc98_gdc_vramop & (1 << VOPBIT_VGA))
                    cpptmp += "'256-color packed' ";
                else
                    cpptmp += "'16-color planar' ";
            }
            else {
                cpptmp += "'8-color planar' ";
            }

            if (egc_enable_enable) /* Port 6Ah, 0x06/0x07 to enable EGC enable commands 0x04/0x05 */
                cpptmp += "EGC-ENABL ";
            if (pc98_gdc_vramop & (1 << VOPBIT_EGC)) /* Port 6Ah, 0x04/0x05 */
                cpptmp += "EGC ";
            if (pc98_gdc_vramop & (2 << VOPBIT_GRCG)) /* Port 7Ch, bits [7:6]. bit 7 (2 << VOPBIT_GRCG) is the enable. */
                cpptmp += "GRCG ";

            if (gdc.display_enable)
                cpptmp += "ENABLED ";
            else
                cpptmp += "DISABLED ";

            if (gdc.doublescan) {
                if (pc98_graphics_hide_odd_raster_200line)
                    cpptmp += "200-LINE-EVEN-SCAN ";
                else
                    cpptmp += "DOUBLESCAN ";
            }

            if (pc98_pegc_linear_framebuffer_enabled())
                cpptmp += "PEGC-LFB ";

            if (pc98_gdc_vramop & (1 << VOPBIT_PEGC_PLANAR))
                cpptmp += "256-PLANAR ";

            DEBUG_ShowMsg("PC-98 graphics mode: %s",cpptmp.c_str());

            /*--------------------*/

            cpptmp.clear();
            DEBUG_ShowMsg("PC-98 page display: cpu=%u display-pending=%u display-active=%u pitch=%u",
                    (pc98_gdc_vramop & (1 << VOPBIT_ACCESS))?1:0,
                    GDC_display_plane_pending,
                    GDC_display_plane,
                    gdc.display_pitch);

            /*--------------------*/

            cpptmp.clear();
            DEBUG_ShowMsg("PC-98 status: gdc5mhz=%u vsync-int-trig=%u rowheight=%u lines-drawn=%u",
                gdc_5mhz_mode,GDC_vsync_interrupt,gdc.row_height,(unsigned int)vga.draw.lines_done);
            DEBUG_ShowMsg("  cur-row-line=%u cur-scan=0x%x cur-partition=%u/%u part-remline=%u adw=%u",
                gdc.row_line,gdc.scan_address,gdc.display_partition,gdc.display_partition_mask+1,gdc.display_partition_rem_lines,gdc.active_display_words_per_line);
            DEBUG_ShowMsg("  vram-bound=%uKB monomode=%u",
                pc98_256kb_boundary?256:128,pc98_monochrome_mode);

            /*--------------------*/

            cpptmp.clear();
            {
                char tmp[16];
                for (unsigned int i=0;i < 16;i++) {
                    sprintf(tmp,"%02x%c",gdc.param_ram[i],((i&3) == 3 && i != 15) ? '-' : ' ');
                    cpptmp += tmp;
                }
            }
            DEBUG_ShowMsg("PC-98 GDC PRAM: wptr=%u %s",gdc.param_ram_wptr,cpptmp.c_str());

            /*---------------------*/
            cpptmp.clear();
            DEBUG_ShowMsg("PC-98 GRCG: active=%u mode=%s tilecount=%u modereg(7Ch)=%02xh",
                (pc98_gdc_vramop & (2 << VOPBIT_GRCG))?1:0,
                (pc98_gdc_vramop & (1 << VOPBIT_GRCG))?"Read/Modify/Write":"TCR/TDW",
                pc98_gdc_tile_counter,
                pc98_gdc_modereg);

            /*---------------------*/
            cpptmp.clear();
            DEBUG_ShowMsg("PC-98 GRCG tiles: [%02x %02x] [%02x %02x] [%02x %02x] [%02x %02x]",
                pc98_gdc_tiles[0].b[0],
                pc98_gdc_tiles[0].b[1],
                pc98_gdc_tiles[1].b[0],
                pc98_gdc_tiles[1].b[1],
                pc98_gdc_tiles[2].b[0],
                pc98_gdc_tiles[2].b[1],
                pc98_gdc_tiles[3].b[0],
                pc98_gdc_tiles[3].b[1]);
        }
        else if (command == "TEXT") {
            const auto &gdc = pc98_gdc[GDC_MASTER];
            std::string cpptmp;

            cpptmp.clear();
            if (gdc.display_enable)
                cpptmp += "ENABLED ";
            else
                cpptmp += "DISABLED ";

            if (gdc.doublescan)
                cpptmp += "DOUBLESCAN ";

            if (pc98_attr4_graphic)
                cpptmp += "SIMPLE-GRPH ";
            else
                cpptmp += "VERT-LINE ";

            DEBUG_ShowMsg("PC-98 text mode: %s",cpptmp.c_str());

            /*--------------------*/

            cpptmp.clear();
            DEBUG_ShowMsg("PC-98 display/cursor: pitch=%u curs-en=%u curs-blink=%u curs-blinkrate=%u",
                gdc.display_pitch,
                gdc.cursor_enable,
                gdc.cursor_blink,
                gdc.cursor_blink_rate);

            DEBUG_ShowMsg("  curs-blink-count=%u curs-blink-state=%u/4 crt-mode=%u",
                gdc.cursor_blink_count,
                gdc.cursor_blink_state,
                pc98_crt_mode?1:0);

            /*--------------------*/

            cpptmp.clear();
            DEBUG_ShowMsg("PC-98 status: gdc5mhz=%u vsync-int-trig=%u rowheight=%u lines-drawn=%u pitch=%u",
                gdc_5mhz_mode,GDC_vsync_interrupt,gdc.row_height,(unsigned int)vga.draw.lines_done,gdc.display_pitch);
            DEBUG_ShowMsg("  cur-row-line=%u cur-scan=0x%x cur-partition=%u/%u part-remline=%u adw=%u",
                gdc.row_line,gdc.scan_address,gdc.display_partition,gdc.display_partition_mask+1,gdc.display_partition_rem_lines,gdc.active_display_words_per_line);

            /*--------------------*/

            cpptmp.clear();
            {
                char tmp[16];
                for (unsigned int i=0;i < 16;i++) {
                    sprintf(tmp,"%02x%c",gdc.param_ram[i],((i&3) == 3 && i != 15) ? '-' : ' ');
                    cpptmp += tmp;
                }
            }
            DEBUG_ShowMsg("PC-98 GDC PRAM: wptr=%u %s",gdc.param_ram_wptr,cpptmp.c_str());

            /*--------------------*/

            DEBUG_ShowMsg("PC-98 CG raster: row-scan=[start=%u/32 end-incl=%u/32] blank-at-in-charcell=%u/32",
                    pc98_text_first_row_scanline_start,
                    pc98_text_first_row_scanline_end,
                    pc98_text_row_scanline_blank_at);

            DEBUG_ShowMsg("PC-98 CG scrollregion: countstart=%u char-rows=%u lines=%u",
                    pc98_text_row_scroll_count_start,
                    pc98_text_row_scroll_num_lines,
                    pc98_text_row_scroll_lines);
        }
        else if (command == "CGIO") {
            DEBUG_ShowMsg("PC-98 CG I/O port state (A1h-A9h odd): char-row=%u char-code=0x%04x",
                    a1_font_char_offset,
                    a1_font_load_addr);
        }
        else if (command == "EGC") {
            DEBUG_ShowMsg("PC-98 EGC Raw registers:");
            DEBUG_ShowMsg("  4A0h even: %04xh %04xh %04xh %04xh",
                pc98_egc_raw_values[0],
                pc98_egc_raw_values[1],
                pc98_egc_raw_values[2],
                pc98_egc_raw_values[3]);
            DEBUG_ShowMsg("  4A8h even: %04xh %04xh %04xh %04xh bitplane-access=%02xh",
                pc98_egc_raw_values[4],
                pc98_egc_raw_values[5],
                pc98_egc_raw_values[6],
                pc98_egc_raw_values[7],
                pc98_egc_access);
            DEBUG_ShowMsg("  bg-color=%02xh bgcm=[%02xh %02xh] [%02xh %02xh] [%02xh %02xh] [%02xh %02xh]",
                pc98_egc_background_color,
                pc98_egc_bgcm[0].b[0],
                pc98_egc_bgcm[0].b[1],
                pc98_egc_bgcm[1].b[0],
                pc98_egc_bgcm[1].b[1],
                pc98_egc_bgcm[2].b[0],
                pc98_egc_bgcm[2].b[1],
                pc98_egc_bgcm[3].b[0],
                pc98_egc_bgcm[3].b[1]);
            DEBUG_ShowMsg("  fg-color=%02xh fgcm=[%02xh %02xh] [%02xh %02xh] [%02xh %02xh] [%02xh %02xh]",
                pc98_egc_foreground_color,
                pc98_egc_fgcm[0].b[0],
                pc98_egc_fgcm[0].b[1],
                pc98_egc_fgcm[1].b[0],
                pc98_egc_fgcm[1].b[1],
                pc98_egc_fgcm[2].b[0],
                pc98_egc_fgcm[2].b[1],
                pc98_egc_fgcm[3].b[0],
                pc98_egc_fgcm[3].b[1]);
            DEBUG_ShowMsg("  fgc-select=%d=%s lead-plane=%u srcmask=[%02xh %02xh]",
                pc98_egc_fgc,
                egc_fgc_modes[pc98_egc_fgc],
                pc98_egc_lead_plane,
                pc98_egc_srcmask[0],pc98_egc_srcmask[1]);
            DEBUG_ShowMsg("  mask=[%02xh %02xh] mask-effective=[%02xh %02xh] ROP=%02xh",
                pc98_egc_mask[0],pc98_egc_mask[1],
                pc98_egc_maskef[0],pc98_egc_maskef[1],
                pc98_egc_rop);
            DEBUG_ShowMsg("  compare-lead-plane=%u lightsource=%u shiftinput=%u regload=%u",
                pc98_egc_compare_lead,
                pc98_egc_lightsource,
                pc98_egc_shiftinput,
                pc98_egc_regload);
            DEBUG_ShowMsg("  shift-desc=%u shf-destbit=%u shf-srcbit=%u shf-length=%u",
                pc98_egc_shift_descend,
                pc98_egc_shift_destbit,
                pc98_egc_shift_srcbit,
                pc98_egc_shift_length);
            DEBUG_ShowMsg("  %s",
                pc98_egc_shift_debug_status().c_str());
        }
        else {
            return false;
        }

        return true;
    }

    if (command == "EMU") {
        stream >> command;

        if (command == "MEM") LogEMUMem();
        else if (command == "MACHINE") LogEMUMachine();
        else return false;

        return true;
    }

    if (command == "CALLBACKS") {
        DEBUG_BeginPagedContent();

        void DBG_CALLBACK_Dump(void);
        DBG_CALLBACK_Dump();

        DEBUG_EndPagedContent();
        return true;
    }

    if (command == "INP" || command == "INB") {
        uint16_t port = (uint16_t)GetHexValue(found,found);
        uint8_t r = IO_ReadB(port);
        DEBUG_ShowMsg("Result: %x",(unsigned int)r);
        return true;
    }

    if (command == "INW") {
        uint16_t port = (uint16_t)GetHexValue(found,found);
        uint16_t r = IO_ReadW(port);
        DEBUG_ShowMsg("Result: %x",(unsigned int)r);
        return true;
    }

    if (command == "IND") {
        uint16_t port = (uint16_t)GetHexValue(found,found);
        uint32_t r = IO_ReadD(port);
        DEBUG_ShowMsg("Result: %x",(unsigned int)r);
        return true;
    }

    if (command == "OUTP" || command == "OUTB") {
        uint16_t port = (uint16_t)GetHexValue(found,found);
        uint8_t r = (uint8_t)GetHexValue(found,found);
        IO_WriteB(port,r);
        return true;
    }

    if (command == "OUTW") {
        uint16_t port = (uint16_t)GetHexValue(found,found);
        uint16_t r = (uint16_t)GetHexValue(found,found);
        IO_WriteW(port,r);
        return true;
    }

    if (command == "OUTD") {
        uint16_t port = (uint16_t)GetHexValue(found,found);
        uint32_t r = GetHexValue(found,found);
        IO_WriteD(port,r);
        return true;
    }

	if (command == "GDT") {LogGDT(); return true;}

	if (command == "LDT") {LogLDT(); return true;}

	if (command == "IDT") {LogIDT(); return true;}

	if (command == "PAGING") {LogPages(found); return true;}

	if (command == "CPU") {LogCPUInfo(); return true;}

	if (command == "FPU") {LogFPUInfo(); return true;}

	if (command == "INTVEC") {
		if (found[0] != 0) {
			OutputVecTable(found);
			return true;
		}
	}

	if (command == "INTHAND") {
		if (found[0] != 0) {
			uint8_t intNr = (uint8_t)GetHexValue(found,found);
			DEBUG_ShowMsg("DEBUG: Set code overview to interrupt handler %X\n",intNr);
            if (LongMode()) {
                uint16_t sel;
                uint64_t offset,low;
                if (LongGate(intNr,sel,offset,low)) {
                    codeViewData.useCS	= sel;
                    codeViewData.useEIP = offset;
                }
                else {
                    DEBUG_ShowMsg("INTHAND unable to retrieve vector");
                }
            }
            else if (cpu.pmode) {
                Descriptor gate;
                if (cpu.idt.GetDescriptor((Bitu)intNr<<3u,gate)) {
                    codeViewData.useCS	= (uint16_t)gate.GetSelector();
                    codeViewData.useEIP = (uint32_t)gate.GetOffset();
                }
                else {
                    DEBUG_ShowMsg("INTHAND unable to retrieve vector");
                }
            }
            else {
                codeViewData.useCS	= mem_readw(intNr*4u+2u);
                codeViewData.useEIP = mem_readw(intNr*4u);
            }
			codeViewData.cursorPos = 0;
			return true;
		}
	}

	if(command == "EXTEND") { //Toggle additional data.
		showExtend = !showExtend;
		return true;
	}

	if(command == "TIMERIRQ") { //Start a timer irq
		DEBUG_RaiseTimerIrq(); 
		DEBUG_ShowMsg("Debug: Timer Int started.\n");
		return true;
	}

	if(command == "TIME") { //Current time
		command.clear();
		stream >> command;
        char c=dos.tables.country[13], c1, c2;
        uint32_t hour, min, sec;
        if (command != "" && sscanf(command.c_str(),"%u%c%u%c%u",&hour,&c1,&min,&c2,&sec) == 5 && c1==c && c2==c && hour < 24 && min < 60 && sec < 60) {
            uint32_t ticks=(uint32_t)(((double)(hour*3600+min*60+sec+0.2))*18.206481481);
            mem_writed(BIOS_TIMER,ticks);
        }
        uint32_t ticks=mem_readd(BIOS_TIMER);
        uint8_t add=mem_readb(BIOS_24_HOURS_FLAG);
        mem_writeb(BIOS_24_HOURS_FLAG,0); // reset the "flag"
        uint16_t cx=(uint16_t)(ticks >> 16u), dx=(uint16_t)(ticks & 0xffff);
        if (add) DOS_AddDays(add);
        ticks=((Bitu)cx<<16)|dx;
        Bitu time=(Bitu)((100.0/((double)PIT_TICK_RATE/65536.0)) * (double)ticks);
        time/=100;
        sec=(uint8_t)((Bitu)time % 60); // seconds
        time/=60;
        min=(uint8_t)((Bitu)time % 60); // minutes
        time/=60;
        hour=(uint8_t)((Bitu)time % 24); // hours
        DEBUG_ShowMsg("Internal time: %u%c%02u%c%02u\n",hour,c,min,c,sec);
		return true;
	}

	if(command == "DATE") { //Current date
		command.clear();
		stream >> command;
        char c=dos.tables.country[11], c1, c2;
        uint32_t year,month,day;
        int n = dos.tables.country[0]==1?sscanf(command.c_str(),"%u%c%u%c%u",&day,&c1,&month,&c2,&year):(dos.tables.country[0]==2?sscanf(command.c_str(),"%u%c%u%c%u",&year,&c1,&month,&c2,&day):sscanf(command.c_str(),"%u%c%u%c%u",&month,&c1,&day,&c2,&year));
        if (command != "" && n == 5 && c1==c && c2==c && year>=1980 && month && month<=12 && day && (day<=GetMonthDays(month)||(month==2&&year%4==0&&day==29))) {
            dos.date.year=year;
            dos.date.month=month;
            dos.date.day=day;
        }
//      uint32_t ticks=mem_readd(BIOS_TIMER); // unused
        uint8_t add=mem_readb(BIOS_24_HOURS_FLAG);
        mem_writeb(BIOS_24_HOURS_FLAG,0); // reset the "flag"
        if (add) DOS_AddDays(add);
        DEBUG_ShowMsg("Internal date: %s\n", FormatDate(dos.date.year, dos.date.month, dos.date.day));
		return true;
	}

#if C_HEAVY_DEBUG
	if (command == "HEAVYLOG") { // Create Cpu log file
		logHeavy = !logHeavy;
		DEBUG_ShowMsg("DEBUG: Heavy cpu logging %s.\n",logHeavy?"on":"off");
		return true;
	}

	if (command == "ZEROPROTECT") { //toggle zero protection
		zeroProtect = !zeroProtect;
		DEBUG_ShowMsg("DEBUG: Zero code execution protection %s.\n",zeroProtect?"on":"off");
		return true;
	}

#endif
	if (command == "HELP" || command == "?") {
		DEBUG_BeginPagedContent();
		DEBUG_ShowMsg("Debugger commands (enter all values in hex or as register):\n");
		DEBUG_ShowMsg("Commands------------------------------------------------\n");
		DEBUG_ShowMsg("BP     [segment]:[offset] - Set breakpoint.\n");
		DEBUG_ShowMsg("BPINT  [intNr] *          - Set interrupt breakpoint.\n");
		DEBUG_ShowMsg("BPINT  [intNr] [ah] *     - Set interrupt breakpoint with ah.\n");
		DEBUG_ShowMsg("BPINT  [intNr] [ah] [al]  - Set interrupt breakpoint with ah and al.\n");
#if C_HEAVY_DEBUG
		DEBUG_ShowMsg("BPM    [segment]:[offset] - Set memory breakpoint (memory change).\n");
		DEBUG_ShowMsg("BPPM   [selector]:[offset]- Set pmode-memory breakpoint (memory change).\n");
		DEBUG_ShowMsg("BPLM   [linear address]   - Set linear memory breakpoint (memory change).\n");
#endif
		DEBUG_ShowMsg("BPLIST                    - List breakpoints.\n");
		DEBUG_ShowMsg("BPDEL  [bpNr] / *         - Delete breakpoint nr / all.\n");
		DEBUG_ShowMsg("C / D  [segment]:[offset] - Set code / data view address.\n");
		DEBUG_ShowMsg("DV [addr]                 - Set data view to linear (virtual) address\n");
		DEBUG_ShowMsg("DP [addr]                 - Set data view to physical address\n");
		DEBUG_ShowMsg("DOS MCBS                  - Show Memory Control Block chain.\n");
		DEBUG_ShowMsg("DOS KERN                  - Show DOS kernel memory blocks.\n");
		DEBUG_ShowMsg("DOS XMS                   - Show XMS memory handles.\n");
		DEBUG_ShowMsg("DOS EMS                   - Show EMS memory handles.\n");
		DEBUG_ShowMsg("DOS FNKEY                 - Show PC-98 FnKey mapping.\n");
		DEBUG_ShowMsg("BIOS MEM                  - Show BIOS memory blocks.\n");
		DEBUG_ShowMsg("CALLBACKS                 - Show callbacks of interrupts.\n");
		DEBUG_ShowMsg("INT [nr] / INTT [nr]      - Execute / Trace into interrupt.\n");
		DEBUG_ShowMsg("MEMREAD <seg>:<off> <len> - Read 1-256 conventional RAM bytes (external).\n");
		DEBUG_ShowMsg("STEPIN                    - Execute exactly one instruction, then stop.\n");
		DEBUG_ShowMsg("SAVESTATE [slot|file]     - Save a state to a slot (1-100) or a .sav file.\n");
		DEBUG_ShowMsg("LOADSTATE [slot|file]     - Load a state from a slot (1-100) or a .sav file.\n");
#if C_HEAVY_DEBUG
		DEBUG_ShowMsg("LOG [num]                 - Write CPU log file.\n");
		DEBUG_ShowMsg("LOGS/LOGL/LOGC [num]      - Write short/long/cs:ip-only CPU log file.\n");
		DEBUG_ShowMsg("HEAVYLOG                  - Enable/Disable automatic CPU log when DOSBox-X exits.\n");
		DEBUG_ShowMsg("ZEROPROTECT               - Enable/Disable zero code execution detection.\n");
#endif
		DEBUG_ShowMsg("ADDLOG [message]          - Add message to the log file.\n");
		DEBUG_ShowMsg("SR [reg] [value]          - Set register value. Multiple pairs allowed.\n");
		DEBUG_ShowMsg("SM [seg]:[off] [val] [.]..- Set memory with following values.\n");
		DEBUG_ShowMsg("SMV [addr] [val] [.]..    - Set memory with following values at linear (virtual) address.\n");
		DEBUG_ShowMsg("FM [seg]:[off]            - Freeze memory value at address.\n");
		DEBUG_ShowMsg("EV [value [value] ...]    - Show register value(s).\n");
		DEBUG_ShowMsg("IV [seg]:[off] [name]     - Create var name for memory address.\n");
		DEBUG_ShowMsg("SV [filename]             - Save var list in file.\n");
		DEBUG_ShowMsg("LV [filename]             - Load var list from file.\n");

		DEBUG_ShowMsg("VRD                       - Redraw video.\n");
		DEBUG_ShowMsg("VGA cmd                   - VGA related debugging commands.\n");
		DEBUG_ShowMsg("PC98 cmd                  - PC98 related debugging commands.\n");
		DEBUG_ShowMsg("EMU MEM/MACHINE           - Show emulator memory or machine info.\n");
		DEBUG_ShowMsg("MEMDUMP seg:off len [filename] - Write memory to a text file (default: MEMDUMP.TXT).\n");
		DEBUG_ShowMsg("MEMDUMPBIN seg:off len [filename] - Write memory to a binary file (default: MEMDUMP.BIN).\n");
        DEBUG_ShowMsg("MEMFIND [seg]:[off] [.].. - Start memory find search instance.\n");
		DEBUG_ShowMsg("MEMS [operator] [value]   - Search value within instance.\n");
		DEBUG_ShowMsg("SELINFO [segName]         - Show selector info.\n");

		DEBUG_ShowMsg("INTVEC [filename]         - Writes interrupt vector table to file.\n");
		DEBUG_ShowMsg("INTHAND [intNum]          - Set code view to interrupt handler.\n");

		DEBUG_ShowMsg("MMX [=t] [reg]            - Display MMX register file (t can be B,W,D,Q)\n");
		DEBUG_ShowMsg("MMX [=t] [reg] SET [val]  - Set MMX register (t can be B,W,D,Q), val is comma-separated\n");
		DEBUG_ShowMsg("SSE [=t] [reg]            - Display SSE register file (t can be B,W,D,Q,X,S,F), reg in hex\n");
		DEBUG_ShowMsg("SSE [=t] [reg] SET [val]  - Set SSE register (t can be B,W,D,Q,X,S,F), val is comma-separated\n");
		DEBUG_ShowMsg("CPU                       - Display CPU status information.\n");
		DEBUG_ShowMsg("CPUSTATE                  - Display the full CPU state and check its conversion.\n");
		DEBUG_ShowMsg("MEMMAP [start [end]]      - Display the physical memory map and map changes.\n");
		DEBUG_ShowMsg("FPU                       - Display FPU status information.\n");
		DEBUG_ShowMsg("GDT                       - Lists descriptors of the GDT.\n");
		DEBUG_ShowMsg("LDT                       - Lists descriptors of the LDT.\n");
		DEBUG_ShowMsg("IDT                       - Lists descriptors of the IDT.\n");
		DEBUG_ShowMsg("PAGING [page]             - Display content of page table.\n");
		DEBUG_ShowMsg("EXTEND                    - Toggle additional info.\n");
		DEBUG_ShowMsg("TIMERIRQ                  - Run the system timer.\n");
		DEBUG_ShowMsg("TIME [time]               - Display or change the internal time.\n");
		DEBUG_ShowMsg("DATE [date]               - Display or change the internal date.\n");
		DEBUG_ShowMsg("VRT                       - Run, then enter debugger at next vertical retrace.\n");

		DEBUG_ShowMsg("IN[P|W|D] [port]          - I/O port read byte/word/dword.\n");
		DEBUG_ShowMsg("OUT[P|W|D] [port] [data]  - I/O port write byte/word/dword.\n");

		DEBUG_ShowMsg("HELP                      - Help\n");
		DEBUG_ShowMsg("In 64-bit mode (cputype=opteron, core_i7)--------------------\n");
		DEBUG_ShowMsg("Registers: RAX to R15 and parts of them (R8D, R8W, R8B), RIP, CR8, FSBASE, GSBASE, KGSBASE.\n");
		DEBUG_ShowMsg("Addresses have 64 bits. FS:[offset] and GS:[offset] add the 64-bit base of the segment.\n");
		DEBUG_ShowMsg("SM/SMV/SMP take q: as well as d: and w: before a value. SSE shows XMM0-XMM15 (reg 0-F).\n");
		DEBUG_ShowMsg("PAGING                    - List what is mapped. With a page: its entries in the page tables.\n");
		DEBUG_ShowMsg("Keys------------------------------------------------\n");
		DEBUG_ShowMsg("F3/F6                     - Previous command in history.\n");
		DEBUG_ShowMsg("F4/F7                     - Next command in history.\n");
		DEBUG_ShowMsg("F5                        - Run.\n");
		DEBUG_ShowMsg("F8                        - Toggle printable characters.\n");
		DEBUG_ShowMsg("F9                        - Set/Remove breakpoint.\n");
		DEBUG_ShowMsg("F10/F11                   - Step over / trace into instruction.\n");
		DEBUG_ShowMsg("ALT + D/E/S/X/B           - Set data view to DS:SI/ES:DI/SS:SP/DS:DX/ES:BX.\n");
		DEBUG_ShowMsg("Escape                    - Clear input line.");
		DEBUG_ShowMsg("Up/Down                   - Scroll up/down in the current window.\n");
		DEBUG_ShowMsg("Page Up/Down              - Page up/down in the current window.\n");
		DEBUG_ShowMsg("Home/End                  - Move to begin/end of the current window.\n");
		DEBUG_ShowMsg("TAB/Shift+TAB             - Select next/prev window\n");
		DEBUG_EndPagedContent();

		return true;
	}

	return false;
}

bool DEBUG_ExecuteCommand(const char* command)
{
	if (command == NULL || *command == 0) {
		DEBUG_ShowMsg("*** Debugger command not recognized");
		return false;
	}

	std::vector<char> buffer(command, command + strlen(command));
	buffer.push_back(0);

	if (ParseCommand(buffer.data()))
		return true;

	DEBUG_ShowMsg("*** Debugger command not recognized");
	return false;
}

/* The 8080 mode of the NEC V20 and V30: the operand in memory, or whether a condition is true. A=AL, BC=CX, DE=DX,
 * HL=BX, SP=BP, all in DS */
static void Analyze8080(const char *inst, char *result) {
	static const char *const conds[8] = { "nz", "z", "nc", "c", "po", "pe", "p", "m" };
	char name[8] = "", args[16] = "";

	result[0] = 0;
	if (sscanf(inst,"%7s %15s",name,args) < 1) return;
	const std::string n(name[0] == '*' ? name + 1 : name), a(args);

	if (strchr("jcr",n[0]) != NULL) {
		for (unsigned int i=0;i < 8;i++) {
			if (n.compare(1,std::string::npos,conds[i]) != 0) continue;
			const bool flags[4] = { get_ZF() != 0, get_CF() != 0, get_PF() != 0, get_SF() != 0 };
			strcpy(result,flags[i >> 1] == ((i & 1) != 0) ? "(jmp)" : "(no jmp)");
			return;
		}
	}

	uint16_t adr;
	if (n == "sta" || n == "lda" || n == "shld" || n == "lhld") adr = (uint16_t)strtoul(args,NULL,16);
	else if (n == "stax" || n == "ldax") adr = a == "b" ? reg_cx : (a == "d" ? reg_dx : reg_bx);
	else if (n == "xthl") adr = reg_bp;
	else if (a == "m" || a.compare(0,2,"m,") == 0 || (a.length() == 3 && a.compare(1,2,",m") == 0)) adr = reg_bx;
	else return;

	const PhysPt address = (PhysPt)GetAddress(SegValue(ds),adr);
	uint8_t lo = 0, hi = 0;
	if (mem_readb_checked(address,&lo) || mem_readb_checked(address+1u,&hi)) strcpy(result,"[illegal]");
	else if (DasmLastOperandSize() == 16) sprintf(result,"ds:[%04X]=%02X%02X",adr,hi,lo);
	else sprintf(result,"ds:[%04X]=%02X",adr,lo);
}

char* AnalyzeInstruction(char* inst, bool saveSelector) {
	static char result[256];

	if (DasmIs8080()) {
		Analyze8080(inst,result);
		return result;
	}

	char instu[256];

	strcpy(instu,inst);
	upcase(instu);

	result[0] = 0;
	char* pos = strchr(instu,'[');
	if (pos && LongMode64()) {
		const char p = (pos >= instu+3 && *(pos-1) == ':') ? *(pos-3) : 0;
		AnalyzeLongOperand(pos+1,p == 'F' ? (int)fs : p == 'G' ? (int)gs : (int)ds,result);
	}
	else if (pos) {
		char prefix[3];
		uint16_t seg;
		// Segment prefix ?
		if (*(pos-1)==':') {
			char* segpos = pos-3;
			prefix[0] = tolower(*segpos);
			prefix[1] = tolower(*(segpos+1));
			prefix[2] = 0;
			seg = (uint16_t)GetHexValue(segpos,segpos);
		} else {
			if (strstr(pos,"SP") || strstr(pos,"BP")) {
				seg = SegValue(ss);
				strcpy(prefix,"ss");
			} else {
				seg = SegValue(ds);
				strcpy(prefix,"ds");
			}
		}

		pos++;
		uint32_t adr = (uint32_t)GetHexValue(pos,pos);
		while (*pos!=']') {
			if (*pos=='+') {
				pos++;
				adr += (uint32_t)GetHexValue(pos,pos);
			} else if (*pos=='-') {
				pos++;
				adr -= (uint32_t)GetHexValue(pos,pos);
			} else
				pos++;
		}
		if (Is16BitSegment(seg))
			adr &= 0xffffu;
		const uint64_t address64 = GetAddress(seg,adr);
		const uint32_t address = (uint32_t)address64;
		if (address64 == mem_no_address) {
			sprintf(result,"[illegal]");
		}
		else {
			static char outmask[] = "%s:[%04X]=%02X";
			bool illegal = false;

			if (cpu.pmode) outmask[6] = '8';
			switch (DasmLastOperandSize()) {
			case 8: {
				uint64_t val = 0;
				illegal = DebugRead(address,val,1);
				if (!illegal) {
					outmask[12] = '2';
					sprintf(result,outmask,prefix,adr,(unsigned int)val);
				}
			} break;
			case 16: {
				uint64_t val = 0;
				illegal = DebugRead(address,val,2);
				if (!illegal) {
					outmask[12] = '4';
					sprintf(result,outmask,prefix,adr,(unsigned int)val);
				}
			} break;
			case 32: {
				uint64_t val = 0;
				illegal = DebugRead(address,val,4);
				if (!illegal) {
					outmask[12] = '8';
					sprintf(result,outmask,prefix,adr,(unsigned int)val);
				}
			} break;
			default:
				illegal = true;
				break;
			}

			if (illegal)
				sprintf(result,"[illegal]");
		}
		// Variable found ?
		CDebugVar* var = (address64 != mem_no_address) ? CDebugVar::FindVar(address) : NULL;
		if (var) {
			// Replace occurrence
			char* pos1 = strchr(inst,'[');
			char* pos2 = strchr(inst,']');
			if (pos1 && pos2) {
				char temp[256];
				strcpy(temp,pos2);				// save end
				pos1++; *pos1 = 0;				// cut after '['
				strcat(inst,var->GetName());	// add var name
				strcat(inst,temp);				// add end
			}
		}
		// show descriptor info, if available
		if ((cpu.pmode) && saveSelector) {
			strcpy(curSelectorName,prefix);
		}
	}
	// If it is a callback add additional info
	pos = strstr(inst,"callback");
	if (pos) {
		pos += 9;
		Bitu nr = GetHexValue(pos,pos);
		const char* descr = CALLBACK_GetDescription(nr);
		if (descr) {
			strcat(inst,"  ("); strcat(inst,descr); strcat(inst,")");
		}
	}
	// Must be a jump
	if (instu[0] == 'J')
	{
		bool jmp = false;
		switch (instu[1]) {
		case 'A' :	{	jmp = (get_CF()?false:true) && (get_ZF()?false:true); // JA
					}	break;
		case 'B' :	{	if (instu[2] == 'E') {
							jmp = (get_CF()?true:false) || (get_ZF()?true:false); // JBE
						} else {
							jmp = get_CF()?true:false; // JB
						}
					}	break;
		case 'C' :	{	if (instu[2] == 'X') {
							jmp = reg_cx == 0; // JCXZ
						} else {
							jmp = get_CF()?true:false; // JC
						}
					}	break;
		case 'E' :	{	if (instu[2] == 'C') {
							jmp = reg_ecx == 0; // JECXZ
						} else {
							jmp = get_ZF()?true:false; // JE
						}
					}	break;
		case 'G' :	{	if (instu[2] == 'E') {
							jmp = (get_SF()?true:false)==(get_OF()?true:false); // JGE
						} else {
							jmp = (get_ZF()?false:true) && ((get_SF()?true:false)==(get_OF()?true:false)); // JG
						}
					}	break;
		case 'L' :	{	if (instu[2] == 'E') {
							jmp = (get_ZF()?true:false) || ((get_SF()?true:false)!=(get_OF()?true:false)); // JLE
						} else {
							jmp = (get_SF()?true:false)!=(get_OF()?true:false); // JL
						}
					}	break;
		case 'M' :	{	jmp = true; // JMP
					}	break;
		case 'N' :	{	switch (instu[2]) {
						case 'B' :	
						case 'C' :	{	jmp = get_CF()?false:true;	// JNB / JNC
									}	break;
						case 'E' :	{	jmp = get_ZF()?false:true;	// JNE
									}	break;
						case 'O' :	{	jmp = get_OF()?false:true;	// JNO
									}	break;
						case 'P' :	{	jmp = get_PF()?false:true;	// JNP
									}	break;
						case 'S' :	{	jmp = get_SF()?false:true;	// JNS
									}	break;
						case 'Z' :	{	jmp = get_ZF()?false:true;	// JNZ
									}	break;
						}
					}	break;
		case 'O' :	{	jmp = get_OF()?true:false; // JO
					}	break;
		case 'P' :	{	if (instu[2] == 'O') {
							jmp = get_PF()?false:true; // JPO
						} else {
							jmp = get_PF()?true:false; // JP / JPE
						}
					}	break;
		case 'R' :	{	jmp = cpu_long.reg[1] == 0; // JRCXZ
					}	break;
		case 'S' :	{	jmp = get_SF()?true:false; // JS
					}	break;
		case 'Z' :	{	jmp = get_ZF()?true:false; // JZ
					}	break;
		}
		if (jmp) {
			pos = strchr(instu,'$');
			if (pos) {
				pos = strchr(instu,'+');
				if (pos) {
					strcpy(result,"(down)");
				} else {
					strcpy(result,"(up)");
				}
			}
		} else {
			sprintf(result,"(no jmp)");
		}
	}
	return result;
}

// data window
void win_data_ui_down(int count) {
    if (count > 0)
        dataOfs = DebugLimit(dataOfs + (unsigned)count * 16);
}

void win_data_ui_up(int count) {
    if (count > 0)
        dataOfs = DebugLimit(dataOfs - (unsigned)count * 16);
}

// code window
void win_code_ui_down(int count) {
    if (dbg.win_code != NULL) {
        int y,x;

        getmaxyx(dbg.win_code,y,x);

        while (count-- > 0) {
            if (codeViewData.cursorPos < (y-1)) codeViewData.cursorPos++;
            else codeViewData.useEIP = DebugLimit(codeViewData.useEIP + codeViewData.firstInstSize);
        }
    }
}

void win_code_ui_up(int count) {
    if (dbg.win_code != NULL) {
        int y,x;

        getmaxyx(dbg.win_code,y,x);

        (void)y; // SET, BUT UNUSED

        while (count-- > 0) {
            if (codeViewData.cursorPos>0)
                codeViewData.cursorPos--;
            else {
                uint64_t newEIP = DebugLimit(codeViewData.useEIP - 1);
                if(codeViewData.useEIP) {
                    Bitu bytes = 0;
                    char dline[200];
                    for (; bytes < 10; bytes++) {
                        const uint64_t start = GetAddress(codeViewData.useCS,newEIP);
                        Bitu size = Disassemble(dline, codeViewData.useCS, start, newEIP, cpu.code.big);
                        if(codeViewData.useEIP == DebugLimit(newEIP+size)) break;
                        newEIP = DebugLimit(newEIP-1);
                    }
                    if (bytes>=10) newEIP = DebugLimit(codeViewData.useEIP - 1);
                }
                codeViewData.useEIP = newEIP;
            }
        }
    }
}

#ifdef WIN32
extern "C" INPUT_RECORD * _pdcurses_hax_inputrecord(void);
#endif

/* NTS: DOSBox SVN and almost (or all?) forks of DOSBox
 *      zero CPU_Cycles and CPU_CyclesLeft, which is a
 *      perfectly fine way to enter the debugger, but
 *      a side effect of this is that emulator time is
 *      effectively jumped forward to the start of the
 *      next 1ms tick. If you're debugging time-dependent
 *      code this has the effect of code that magically
 *      works when you debug it but crashes normally, or
 *      code that magically breaks when you debug it but
 *      runs fine otherwise.
 *
 *      See include/pic.h for how these variables affect
 *      emulator time used everywhere else in this code,
 *      specifically PIC_TickIndex() and PIC_FullIndex(). */
int32_t DEBUG_Run(int32_t amount,bool quickexit) {
	skipFirstInstruction = true;
	CPU_CycleLeft += CPU_Cycles - amount;
	CPU_Cycles = amount;
	int32_t ret = (int32_t)(*cpudecoder)();
	if (LongMode()) skipFirstInstruction = false; /* with core=kvm the CPU ran it, which does not look at this */
	if (quickexit) SetCodeWinStart();
	else {
		// ensure all breakpoints are activated
		CBreakpoint::ActivateBreakpoints();
		DOSBOX_SetNormalLoop();
	}
	return ret;
}

static Bitu debugLoopReturn = 0;

/* For debugger commands that step an instruction with DEBUG_Run() (RUN, RUNWATCH, STEPIN and
   the agent's step): if the instruction was a callback instruction, run the callback as the
   normal loop would. A nonzero return (such as CBRET_STOP, which ends a CALLBACK_RunRealInt()
   loop) is returned by the emulation loop (Normal_Loop or DEBUG_Loop) through
   DEBUG_TakeLoopReturn(). */
static void DEBUG_RunSteppedCallback(int32_t ret) {
	if (ret <= 0 || ret >= (int32_t)CB_MAX) return;

	extern unsigned int last_callback;
	unsigned int p_last_callback = last_callback;
	bool saved_allow = dosbox_allow_nonrecursive_page_fault;
	last_callback = (unsigned int)ret;
	dosbox_allow_nonrecursive_page_fault = false;
	Bitu r = (*CallBack_Handlers[ret])();
	dosbox_allow_nonrecursive_page_fault = saved_allow;
	last_callback = p_last_callback;

	if (r) {
		debugLoopReturn = r;
		exitLoop = true;
		CPU_Cycles = CPU_CycleLeft = 0;
	}
}

Bitu DEBUG_TakeLoopReturn(void) {
	Bitu r = debugLoopReturn;
	debugLoopReturn = 0;
	return r;
}

#ifdef WIN32
/* Translate VT escape sequences into ncurses KEY_* constants. Needed because
   we set ENABLE_VIRTUAL_TERMINAL_INPUT on the debugger console input handle
   (so the terminal host stops swallowing F11 etc. for fullscreen). With that
   flag, function keys arrive as VT sequences (e.g. F11 = ESC [ 23 ~) instead of
   virtual key codes, so ncurses' getch() returns them char by char and the
   KEY_F(N) cases below never fire. */
static int dbg_getch_vt(void) {
	int c = getch();
	if (c != 27) return c;

	int c2 = getch();
	if (c2 < 0) return 27; /* plain ESC */

	if (c2 == 'O') {
		/* SS3: ESC O X */
		int c3 = getch();
		switch (c3) {
			case 'P': return KEY_F(1);
			case 'Q': return KEY_F(2);
			case 'R': return KEY_F(3);
			case 'S': return KEY_F(4);
			case 'A': return KEY_UP;
			case 'B': return KEY_DOWN;
			case 'C': return KEY_RIGHT;
			case 'D': return KEY_LEFT;
			case 'H': return KEY_HOME;
			case 'F': return KEY_END;
		}
		return 27;
	}

	if (c2 == '[') {
		/* CSI: ESC [ [params] final */
		int param = 0;
		int c3 = getch();
		while (c3 >= '0' && c3 <= '9') {
			param = param * 10 + (c3 - '0');
			c3 = getch();
		}
		if (c3 == '~') {
			switch (param) {
				case 1: return KEY_HOME;
				case 2: return KEY_IC;
				case 3: return KEY_DC;
				case 4: return KEY_END;
				case 5: return KEY_PPAGE;
				case 6: return KEY_NPAGE;
				case 11: return KEY_F(1);
				case 12: return KEY_F(2);
				case 13: return KEY_F(3);
				case 14: return KEY_F(4);
				case 15: return KEY_F(5);
				case 17: return KEY_F(6);
				case 18: return KEY_F(7);
				case 19: return KEY_F(8);
				case 20: return KEY_F(9);
				case 21: return KEY_F(10);
				case 23: return KEY_F(11);
				case 24: return KEY_F(12);
			}
		} else if (param == 0) {
			switch (c3) {
				case 'A': return KEY_UP;
				case 'B': return KEY_DOWN;
				case 'C': return KEY_RIGHT;
				case 'D': return KEY_LEFT;
				case 'H': return KEY_HOME;
				case 'F': return KEY_END;
			}
		}
		return 27;
	}

	/* Alt+letter or other ESC-prefixed sequence — push back so the existing
	   case 27 handler below can read it as before. */
	ungetch(c2);
	return 27;
}
#endif

uint32_t DEBUG_CheckKeys(void) {
	Bits ret=0;
	bool numberrun = false;
	bool skipDraw = false;
#ifdef WIN32
	int key=dbg_getch_vt();
#else
	int key=getch();
#endif

    if (key == KEY_RESIZE) {
#ifdef WIN32 /* BUG: pdcurses notifies us immediately upon getting a resize event but does not update it's
                     internal structures to reflect the new console size. For example a Win32 console event
                     reporting a change to 80x41 would still return 80x40 if we asked pdcurses right now.
                     To make resizing the console window less painful, look at pdcurses internal structure
                     directly instead.

                     Note that we need to call resize_term() or pdcurses will never notify us about console
                     resize again. */
            /* FIXME: Windows will notify us if the user enlarges the window vertically, but will NOT notify
                      us if the user vertically shrinks the window (adds scrollbar instead). How do we disable
                      that behavior? */
        {
#ifdef _MSC_VER
            INPUT_RECORD *r = _pdcurses_hax_inputrecord();
            if (r->EventType == WINDOW_BUFFER_SIZE_EVENT) {
                resize_term(r->Event.WindowBufferSizeEvent.dwSize.Y, r->Event.WindowBufferSizeEvent.dwSize.X);
            }
#endif
        }
#endif
        void DEBUG_GUI_OnResize(void);
        DEBUG_GUI_OnResize();
        DEBUG_DrawScreen();
        return 0;
    }
	
	if (key >='0' && key <='5' && strlen(codeViewData.inputStr) == 0) {
		const int32_t v[] ={1,5,500,1000,5000,10000};

		ret = DEBUG_Run(v[key - '0'],true);

		/* Setup variables so we end up at the proper ret processing */
		numberrun = true;

		// Don't redraw the screen if it's going to get redrawn immediately
		// afterwards, to avoid resetting oldregs.
		if (ret == (Bits)debugCallback)
			skipDraw = true;
		key = -1;
	}

	if (key>0 || numberrun) {
#if defined(WIN32) && defined(__PDCURSES__)
		switch (key) {
		case PADENTER:	key=0x0A;	break;
		case PADSLASH:	key='/';	break;
		case PADSTAR:	key='*';	break;
		case PADMINUS:	key='-';	break;
		case PADPLUS:	key='+';	break;
		case PADSTOP:	key=KEY_DC;		break;
		case PAD0:		key=KEY_IC;		break;
		case KEY_A1:	key=KEY_HOME;	break;
		case KEY_A2:	key=KEY_UP;		break;
		case KEY_A3:	key=KEY_PPAGE;	break;
		case KEY_B1:	key=KEY_LEFT;	break;
		case KEY_B3:	key=KEY_RIGHT;	break;
		case KEY_C1:	key=KEY_END;	break;
		case KEY_C2:	key=KEY_DOWN;	break;
		case KEY_C3:	key=KEY_NPAGE;	break;
		case ALT_D:
			if (ungetch('D') != ERR) key=27;
			break;
		case ALT_E:
			if (ungetch('E') != ERR) key=27;
			break;
		case ALT_X:
			if (ungetch('X') != ERR) key=27;
			break;
		case ALT_B:
			if (ungetch('B') != ERR) key=27;
			break;
		case ALT_S:
			if (ungetch('S') != ERR) key=27;
			break;
		}
#endif
		switch (ncurses_aware_toupper(key)) {
		case 27:	// escape (a bit slow): Clears line. and processes alt commands.
			key=getch();
			if(key < 0) { //Purely escape Clear line
				ClearInputLine();
				break;
			}

			switch(ncurses_aware_toupper(key)) {
			case 'D' : // ALT - D: DS:SI
				dataSeg = SegValue(ds);
				if (LongMode()) dataOfs = cpu_long.reg[6];
				else if (cpu.pmode && !(reg_flags & FLAG_VM)) dataOfs = reg_esi;
				else dataOfs = reg_si;
				break;
			case 'E' : //ALT - E: es:di
				dataSeg = SegValue(es);
				if (LongMode()) dataOfs = cpu_long.reg[7];
				else if (cpu.pmode && !(reg_flags & FLAG_VM)) dataOfs = reg_edi;
				else dataOfs = reg_di;
				break;
			case 'X': //ALT - X: ds:dx
				dataSeg = SegValue(ds);
				if (LongMode()) dataOfs = cpu_long.reg[2];
				else if (cpu.pmode && !(reg_flags & FLAG_VM)) dataOfs = reg_edx;
				else dataOfs = reg_dx;
				break;
			case 'B' : //ALT -B: es:bx
				dataSeg = SegValue(es);
				if (LongMode()) dataOfs = cpu_long.reg[3];
				else if (cpu.pmode && !(reg_flags & FLAG_VM)) dataOfs = reg_ebx;
				else dataOfs = reg_bx;
				break;
			case 'S': //ALT - S: ss:sp
				dataSeg = SegValue(ss);
				if (LongMode()) dataOfs = cpu_long.reg[4];
				else if (cpu.pmode && !(reg_flags & FLAG_VM)) dataOfs = reg_esp;
				else dataOfs = reg_sp;
				break;
			default:
				break;
			}
			break;
        case KEY_PPAGE: // page up
            switch (dbg.active_win) {
                case DBGBlock::WINI_CODE:
                    if (dbg.win_code != NULL) {
                        int w,h;

                        getmaxyx(dbg.win_code,h,w);
                        win_code_ui_up(h-1);
                    }
                    break;
                case DBGBlock::WINI_DATA:
                     if (dbg.win_data != NULL) {
                        int w,h;

                        getmaxyx(dbg.win_data,h,w);
                        win_data_ui_up(h);
                    }
                    break;
                case DBGBlock::WINI_OUT:
                    if (dbg.win_out != NULL) {
                        int w,h;

                        getmaxyx(dbg.win_out,h,w);
                        DEBUG_RefreshPage(-h);
                    }
                    break;
            }
            break;

        case KEY_NPAGE:	// page down
            switch (dbg.active_win) {
                case DBGBlock::WINI_CODE:
                    if (dbg.win_code != NULL) {
                        int w,h;

                        getmaxyx(dbg.win_code,h,w);
                        win_code_ui_down(h-1);
                    }
                    break;
                case DBGBlock::WINI_DATA:
                     if (dbg.win_data != NULL) {
                        int w,h;

                        getmaxyx(dbg.win_data,h,w);
                        win_data_ui_down(h);
                    }
                    break;
                case DBGBlock::WINI_OUT:
                    if (dbg.win_out != NULL) {
                        int w,h;

                        getmaxyx(dbg.win_out,h,w);
                        DEBUG_RefreshPage(h);
                    }
                    break;
            }
            break;

		case KEY_DOWN:	// down
                switch (dbg.active_win) {
                    case DBGBlock::WINI_CODE:
                        win_code_ui_down(1);
                        break;
                    case DBGBlock::WINI_DATA:
                        win_data_ui_down(1);
                        break;
                    case DBGBlock::WINI_OUT:
                        DEBUG_RefreshPage(1);
                        break;
                }
                break;
        case KEY_UP:	// up 
                switch (dbg.active_win) {
                    case DBGBlock::WINI_CODE:
                        win_code_ui_up(1);
                        break;
                    case DBGBlock::WINI_DATA:
                        win_data_ui_up(1);
                        break;
                    case DBGBlock::WINI_OUT:
                        DEBUG_RefreshPage(-1);
                        break;
                }
				break;

		case KEY_HOME:	// Home
                switch (dbg.active_win) {
                    case DBGBlock::WINI_CODE:
                        // and do what?
                        break;
                    case DBGBlock::WINI_DATA:
                        // and do what?
                        break;
                    case DBGBlock::WINI_OUT:
                        void DEBUG_ScrollHomeOutput(void);
                        DEBUG_ScrollHomeOutput();
                        break;
                }
				break;

		case KEY_END:	// End
                switch (dbg.active_win) {
                    case DBGBlock::WINI_CODE:
                        // and do what?
                        break;
                    case DBGBlock::WINI_DATA:
                        // and do what?
                        break;
                    case DBGBlock::WINI_OUT:
                        void DEBUG_ScrollToEndOutput(void);
                        DEBUG_ScrollToEndOutput();
                        break;
                }
				break;

        case KEY_IC:	// Insert: toggle insert/overwrite
				codeViewData.ovrMode = !codeViewData.ovrMode;
				break;
		case KEY_LEFT:	// move to the left in command line
				if (codeViewData.inputPos > 0) codeViewData.inputPos--;
 				break;
		case KEY_RIGHT:	// move to the right in command line
				if (codeViewData.inputStr[codeViewData.inputPos]) codeViewData.inputPos++;
				break;
		case KEY_F(6):	// previous command (f1-f4 generate rubbish at my place)
		case KEY_F(3):	// previous command
				if (histBuffPos == histBuff.begin()) break;
				if (histBuffPos == histBuff.end()) {
					// copy inputStr to suspInputStr so we can restore it
					safe_strncpy(codeViewData.suspInputStr, codeViewData.inputStr, sizeof(codeViewData.suspInputStr));
				}
				safe_strncpy(codeViewData.inputStr,(*--histBuffPos).c_str(),sizeof(codeViewData.inputStr));
				codeViewData.inputPos = (int)strlen(codeViewData.inputStr);
				break;
		case KEY_F(7):	// next command (f1-f4 generate rubbish at my place)
		case KEY_F(4):	// next command
				if (histBuffPos == histBuff.end()) break;
				if (++histBuffPos != histBuff.end()) {
					safe_strncpy(codeViewData.inputStr,(*histBuffPos).c_str(),sizeof(codeViewData.inputStr));
				} else {
					// copy suspInputStr back into inputStr
					safe_strncpy(codeViewData.inputStr, codeViewData.suspInputStr, sizeof(codeViewData.inputStr));
				}
				codeViewData.inputPos = (int)strlen(codeViewData.inputStr);
				break;
		case KEY_F(5):	// Run Program
				DrawRegistersUpdateOld();
				debugging=false;
				DrawCode();
				DrawInput();
				logBuffSuppressConsole = false;
				if (logBuffSuppressConsoleNeedUpdate) {
					logBuffSuppressConsoleNeedUpdate = false;
					DEBUG_RefreshPage(0);
				}

				Bits DEBUG_NullCPUCore(void);

				inhibit_int_breakpoint = true;
				ret = DEBUG_Run(1,false);
				if(cpudecoder == DEBUG_NullCPUCore)
					ret = -1; /* DEBUG_Loop() must exit */
				inhibit_int_breakpoint = false;
				mainMenu.get_item("debugger_rundebug").check(false).refresh_item(mainMenu);
				mainMenu.get_item("debugger_runnormal").check(true).refresh_item(mainMenu);
				mainMenu.get_item("debugger_runwatch").check(false).refresh_item(mainMenu);
				mainMenu.get_item("mapper_debugger").check(false).refresh_item(mainMenu);

				skipDraw = true; // don't update screen after this instruction
				break;
		case KEY_F(8):	// Toggle printable characters
				showPrintable = !showPrintable;
				break;
		case KEY_F(9):	// Set/Remove Breakpoint
				if (CBreakpoint::IsBreakpoint(codeViewData.cursorSeg, codeViewData.cursorOfs)) {
					if (CBreakpoint::DeleteBreakpoint(codeViewData.cursorSeg, codeViewData.cursorOfs))
						DEBUG_ShowMsg("DEBUG: Breakpoint deletion success.\n");
					else
						DEBUG_ShowMsg("DEBUG: Failed to delete breakpoint.\n");
				}
				else {
					CBreakpoint::AddBreakpoint(codeViewData.cursorSeg, codeViewData.cursorOfs, false);
					DEBUG_ShowMsg("DEBUG: Set breakpoint at %04X:%04llX\n",codeViewData.cursorSeg,(unsigned long long)codeViewData.cursorOfs);
				}
				break;
		case KEY_F(10):	// Step over inst
				DrawRegistersUpdateOld();
                if(!CPU_IsDynamicCore()) warn_dynamic = false;
                else if(!warn_dynamic) {
                    DEBUG_WarnDynamic();
                    warn_dynamic = true;
                }
                if (StepOver()) {
					mustCompleteInstruction = true;
					inhibit_int_breakpoint = true;
					ret = DEBUG_Run(1,false);
					inhibit_int_breakpoint = false;
					mustCompleteInstruction = false;
					skipDraw = true;
					break;
				}
				// If we aren't stepping over something, do a normal step.
				/* FALLTHROUGH */
		case KEY_F(11):	// trace into
				DrawRegistersUpdateOld();
                if(!CPU_IsDynamicCore()) warn_dynamic = false;
                else if(!warn_dynamic) {
                    DEBUG_WarnDynamic();
                    warn_dynamic = true;
                }
				exitLoop = false;
				mustCompleteInstruction = true;
				ret = DEBUG_Run(1,true);
				mustCompleteInstruction = false;
				break;
        case 0x09: //TAB
                void DBGUI_NextWindow(void);
                DBGUI_NextWindow();
                break;
        case KEY_BTAB:
                void DBGUI_PrevWindow(void);
                DBGUI_PrevWindow();
                break;
		case 0x0A: //Parse typed Command
                if (codeViewData.inputPos > 0) {
                    codeViewData.inputStr[MAXCMDLEN] = '\0';
                    if(ParseCommand(codeViewData.inputStr)) {
                        char* cmd = ltrim(codeViewData.inputStr);
                        if (histBuff.empty() || *--histBuff.end()!=cmd)
                            histBuff.emplace_back(cmd);
                        if (histBuff.size() > MAX_HIST_BUFFER) histBuff.pop_front();
                        histBuffPos = histBuff.end();
                        ClearInputLine();
                    } else {
                        DEBUG_ShowMsg("*** Debugger command not recognized");
                        codeViewData.inputPos = (int)strlen(codeViewData.inputStr);
                    }
                }
				break;
		case KEY_BACKSPACE: //backspace (linux)
		case 0x7f:	// backspace in some terminal emulators (linux)
		case 0x08:	// delete 
				if (codeViewData.inputPos == 0) break;
				codeViewData.inputPos--;
				// fallthrough
		case KEY_DC: // delete character
				if ((codeViewData.inputPos<0) || (codeViewData.inputPos>=MAXCMDLEN)) break;
				if (codeViewData.inputStr[codeViewData.inputPos] != 0) {
						codeViewData.inputStr[MAXCMDLEN] = '\0';
						for(char* p=&codeViewData.inputStr[codeViewData.inputPos];(*p=*(p+1));p++) {}
				}
 				break;
		default:
				if ((key>=32) && (key<127)) {
					if ((codeViewData.inputPos<0) || (codeViewData.inputPos>=MAXCMDLEN)) break;
					codeViewData.inputStr[MAXCMDLEN] = '\0';
					if (codeViewData.inputStr[codeViewData.inputPos] == 0) {
							codeViewData.inputStr[codeViewData.inputPos++] = char(key);
							codeViewData.inputStr[codeViewData.inputPos] = '\0';
					} else if (!codeViewData.ovrMode) {
						int len = (int) strlen(codeViewData.inputStr);
						if (len < MAXCMDLEN) {
							for(len++;len>codeViewData.inputPos;len--)
								codeViewData.inputStr[len]=codeViewData.inputStr[len-1];
							codeViewData.inputStr[codeViewData.inputPos++] = char(key);
						}
					} else {
						codeViewData.inputStr[codeViewData.inputPos++] = char(key);
					}
				} else if (key==killchar()) {
					ClearInputLine();
				}
				break;
		}
		if (ret<0) return (uint32_t)ret;
		if (ret>0) {
			if (GCC_UNLIKELY(ret >= (Bits)CB_MAX)) 
				ret = 0;
			else
				ret = (Bits)(*CallBack_Handlers[ret])();
			if (ret) {
				exitLoop=true;
				CPU_Cycles=CPU_CycleLeft=0;
				return (uint32_t)ret;
			}
		}
		ret=0;
		if (!skipDraw)
			DEBUG_DrawScreen();
	}
	return (uint32_t)ret;
}

Bitu DEBUG_LastRunningUpdate = 0;

LoopHandler *DOSBOX_GetLoop(void);
Bitu DEBUG_Loop(void);

void DEBUG_Wait(void) {
    while (DOSBOX_GetLoop() == DEBUG_Loop)
        DOSBOX_RunMachine();
}

Bits DEBUG_NullCPUCore(void) {
    return CBRET_NONE;
}

void DEBUG_WaitNoExecute(void) {
    /* the caller uses this version to indicate a fatal error
     * in a condition where single-stepping or executing any
     * more x86 instructions is very unwise */
    auto oldcore = cpudecoder;
    cpudecoder = DEBUG_NullCPUCore;
    DEBUG_Wait();
    cpudecoder = oldcore;
}

int GetDynamicType();

#if (C_DYNAMIC_X86)
void dyn_core_dh_debug_flush (void);
#endif

/* Headless: the debugger runs without its curses screen and keyboard, and is
   driven only by the RPC agent or the MCP server. Breakpoints, stepping and
   commands work as usual; messages go to the log instead of the screen. */
static bool debugger_headless = false;

/* Mac OS X and Linux do not have a console for us to just allocate on a whim like
   Windows does, so the curses screen needs DOSBox-X to be started from a terminal. */
static inline bool DEBUG_HasTerminal(void) {
#if defined(MACOSX) || defined(LINUX)
    return isatty(0) && isatty(1) && isatty(2);
#else
    return true;
#endif
}

void DEBUG_Enable_Handler(bool pressed);

/* The debugger hotkey. Without a screen, it would stop emulation with nothing
   to show, so it is ignored in headless mode. Programmatic entry points such as
   DEBUGBOX and the agent call DEBUG_Enable_Handler() directly. */
void DEBUG_Hotkey_Handler(bool pressed) {
    if (debugger_headless) return;
    DEBUG_Enable_Handler(pressed);
}

#if defined(C_DOSBOX_AGENT)
/* Save state or load state for the debugger agent: the same rules as the SAVESTATE and LOADSTATE
 * commands (debugger stopped, not from a timer tick, file ending in .sav). */
bool DEBUG_AgentSaveState(bool load, const std::string &file, std::string *error) {
	bool SaveState_Unattended(bool load, size_t slot, const std::string &file);
	if (!debugging || debug_running) {
		if (error != NULL) *error = "Save and load state require the debugger to be stopped";
		return false;
	}
	if (TIMER_InTickHandlers) {
		if (error != NULL) *error = "Save and load state cannot run from a timer tick";
		return false;
	}
	if (file.size() < 4 || file.find(".sav") != file.size() - 4 || file.size() >= CROSS_LEN) {
		if (error != NULL) *error = "The state file must end in .sav, contain it nowhere else, and be shorter than CROSS_LEN";
		return false;
	}
	if (!SaveState_Unattended(load, 0, file)) {
		if (error != NULL) *error = std::string(load ? "Loading" : "Saving") + " the state failed (the log says why)";
		return false;
	}
	if (load) {
		/* the machine was replaced: show the loaded one, as LOADSTATE does */
		DrawRegistersUpdateOld();
		SetCodeWinStart();
		DEBUG_DrawScreen();
	}
	return true;
}
#endif

Bitu DEBUG_Loop(void) {
#if defined(C_DOSBOX_AGENT)
    dosbox_agent::AGENT_BridgePump();
#endif
    ControlServer_Poll();

    // A callback run by a debugger command that stepped it can end this emulation loop.
    {
        Bitu dret = DEBUG_TakeLoopReturn();
        if (dret != 0)
            return dret;
    }

    // MCP commands such as RUN or VRT can switch back to the normal loop.
    if (DOSBOX_GetLoop() != DEBUG_Loop)
        return 0;

    if (debug_running) {
        Bitu now = SDL_GetTicks();

        if ((DEBUG_LastRunningUpdate + 33) < now) {
            DEBUG_LastRunningUpdate = now;
            SetCodeWinStart();
            DEBUG_DrawScreen();
        }

        return old_loop();
    }
    else {
        //TODO Disable sound
        GFX_Events();
        // Interrupt started ? - then skip it
        uint16_t oldCS	= SegValue(cs);
        uint64_t oldEIP	= DebugIP();
        /* Headless, a stopped machine stays stopped. Taking an interrupt that was pending at the
         * stop would resume it behind the agent's back (debugging=false below, with a one-shot
         * breakpoint at the old CS:EIP), so the handler would run outside any trace or step count,
         * and whether it happens depends on how soon the client's next request arrives in host
         * time. The interrupt is taken anyway at the first instruction boundary after a resume. */
        if (!debugger_headless)
            PIC_runIRQs();
        SDL_Delay(1);

#if (C_DYNAMIC_X86)
	if (GetDynamicType() > 0) {
		/* Force dynamic core to flush whatever internal FPU state to the FPU state we can see */
		dyn_core_dh_debug_flush();
	}
#endif

        if ((oldCS!=SegValue(cs)) || (oldEIP!=DebugIP())) {
            CBreakpoint::AddBreakpoint(oldCS,oldEIP,true);
            CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP());
            debugging=false;

            logBuffSuppressConsole = false;
            if (logBuffSuppressConsoleNeedUpdate) {
                logBuffSuppressConsoleNeedUpdate = false;
                DEBUG_RefreshPage(0);
            }

            mainMenu.get_item("debugger_rundebug").check(false).refresh_item(mainMenu);
            mainMenu.get_item("debugger_runnormal").check(true).refresh_item(mainMenu);
            mainMenu.get_item("debugger_runwatch").check(false).refresh_item(mainMenu);
            DOSBOX_SetNormalLoop();
            DrawRegistersUpdateOld();
            return 0;
        }

        /* between DEBUG_Enable and DEBUG_Loop CS:EIP can change */
        if (check_rescroll) {
            uint16_t ocs;
            uint64_t oip;
            int ocr;

            check_rescroll = false;
            ocs = codeViewData.useCS;
            oip = codeViewData.useEIP;
            ocr = codeViewData.cursorPos;
            SetCodeWinStart();
            if (ocs != codeViewData.useCS ||
                    oip != codeViewData.useEIP) {
                DEBUG_DrawScreen();
            }
            else {
                /* SetCodeWinStart() resets cursor position */
                codeViewData.cursorPos = ocr;
            }
        }

        if (logBuffSuppressConsoleNeedUpdate) {
            logBuffSuppressConsoleNeedUpdate = false;
            DEBUG_RefreshPage(0);
        }

        /* headless: no keyboard, commands only arrive through the agent or MCP */
        if (debugger_headless) return 0;
        Bitu ret = DEBUG_CheckKeys();
        return ret != 0 ? ret : DEBUG_TakeLoopReturn();
    }
}

void DEBUG_FlushInput(void);

void DEBUG_WarnDynamic(void) {
    DEBUG_ShowMsg("Warning: Single-stepping may not work correctly with \"Dynamic core\".");
    DEBUG_ShowMsg("         If you encounter problems, switch the CPU core to \"Normal core\".");
}

bool tohide=true;
static bool hidedebugger=false;
void DEBUG_Enable_Handler(bool pressed) {
	if (!pressed || control->opt_display2 || debug_cleanup)
		return;

	CPU_SyncState();

    /* this command is a toggle: stopped in the debugger, it leaves the debugger and
       resumes normal execution; otherwise, including RUN and RUNWATCH, it stops
       execution in the debugger */
    bool leave = false;

    if (hidedebugger) {
        hidedebugger=false;
#if defined(WIN32) && !defined(_WIN32_WINDOWS)
        ShowWindow(GetConsoleWindow(), SW_SHOW);
#endif
    } else if (tohide && (runnormal||(debugging&&!debug_running))) {
        leave=true;
        hidedebugger=true;
#if defined(WIN32) && !defined(_WIN32_WINDOWS)
        ShowWindow(GetConsoleWindow(), SW_HIDE);
#endif
        debugrunmode=debuggerrun;
        mainMenu.get_item("mapper_debugger").check(false).refresh_item(mainMenu);
        mainMenu.get_item("debugger_rundebug").check(debugrunmode==0).refresh_item(mainMenu);
        mainMenu.get_item("debugger_runnormal").check(debugrunmode==1).refresh_item(mainMenu);
        mainMenu.get_item("debugger_runwatch").check(debugrunmode==2).refresh_item(mainMenu);
        if (runnormal) return;
    }

    /* RUNWATCH: break back into the debugger */
    if (debug_running) {
        debug_running = false;
        DrawRegistersUpdateOld();
        SetCodeWinStart();
        DEBUG_DrawScreen();
        if (tohide&&!debugging) return;
    }

    if (debugging) {
        DrawRegistersUpdateOld();
        debugging=false;
        logBuffSuppressConsole = false;
        if (logBuffSuppressConsoleNeedUpdate) {
            logBuffSuppressConsoleNeedUpdate = false;
            DEBUG_RefreshPage(0);
        }

        void DEBUG_DrawScreen(void);
        DEBUG_DrawScreen();

        CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP());
        DOSBOX_SetNormalLoop();	
        GFX_SetTitle(-1,-1,-1,is_paused);
        if (leave) return;
    }

	static bool showhelp=false;

#if defined(MACOSX) || defined(LINUX)
	/* The debugger interface is useless UNLESS the user has started us from a terminal
	   (whether over SSH or from the Terminal app), or it runs headless for the agent. */
    if (!debugger_headless && !DEBUG_HasTerminal()) {
# if defined(MACOSX)
	    LOG_MSG("Debugger in Mac OS X is not available unless you start DOSBox-X from a terminal or from the Terminal application");
# else
	    LOG_MSG("Debugger is not available unless you start DOSBox-X from a terminal");
# endif
	    return;
    }
#endif

    CPU_CycleLeft+=CPU_Cycles;
    CPU_Cycles=0;

    logBuffSuppressConsole = true;

    LoopHandler *ol = DOSBOX_GetLoop();
    if (ol != DEBUG_Loop) old_loop = ol;

    debugging=true;
    debug_running=false;
    check_rescroll=true;
    DrawRegistersUpdateOld();
    DEBUG_SetupConsole();
    DEBUG_FlushInput();
	SetCodeWinStart();
	DEBUG_DrawScreen();
	DOSBOX_SetLoop(&DEBUG_Loop);
	mainMenu.get_item("mapper_debugger").check(true).refresh_item(mainMenu);
    if(!CPU_IsDynamicCore()) warn_dynamic = false;
    else if(!warn_dynamic) {
        DEBUG_WarnDynamic();
        warn_dynamic = true;
    }
    if (!showhelp) {
        showhelp=true;
		DEBUG_ShowMsg("***| TYPE HELP (+ENTER) TO GET AN OVERVIEW OF ALL COMMANDS |***\n");
	}
	//KEYBOARD_ClrBuffer();
    GFX_SetTitle(-1,-1,-1,false);
    runnormal = false;
#if defined(C_DOSBOX_AGENT)
    dosbox_agent::AGENT_NotifyDebuggerStopped(SegValue(cs), reg_eip);
#endif
    if (debugrunmode==1) {char command[] = "RUN"; ParseCommand(command);}
    else if (debugrunmode==2) {char command[] = "RUNWATCH"; ParseCommand(command);}
}

void DEBUG_DrawScreen(void) {
	if (dbg.win_main == NULL) return; /* no curses screen (not set up yet, or headless) */
	DrawData();
	DrawCode();
    DrawInput();
	DrawRegisters();
	DrawVariables();
}

static void DEBUG_RaiseTimerIrq(void) {
	PIC_ActivateIRQ(0);
}

static void LogDEVChain(uint32_t devhdr) {
	DOS_DEVHDR::hdr hdr;
	char tmp[9];

	while (1) {
		MEM_BlockRead(PhysMake(devhdr >> 16,devhdr & 0xFFFFu),&hdr,sizeof(hdr));
		memcpy(tmp,hdr.name,8); tmp[8] = 0;
		DEBUG_ShowMsg("%04X:%04X %04X  %04X  %04X  %s",
			devhdr >> 16,devhdr & 0xFFFFu,
			hdr.attributes,hdr.strategy_entry,hdr.interrupt_entry,tmp);

		devhdr = hdr.nextdev;
		if (devhdr == NONEXTDEV) break;

		/* Apparently in MS-DOS 5, a driver can set only the offset field to 0xFFFF and that is sufficient to end the linked list */
		if ((devhdr&0xFFFFu) == 0xFFFFu) break;
	}
}

// Display the content of the MCB chain starting with the MCB at the specified segment.
static void LogMCBChain(uint16_t mcb_segment) {
	std::string filename;
	const char *psp_seg_note;
	uint16_t DOS_dataOfs = static_cast<uint16_t>(dataOfs); //Realmode addressing only
	PhysPt dataAddr = PhysMake(dataSeg,DOS_dataOfs);// location being viewed in the "Data Overview"
	uint16_t end_of_chain_segment = mcb_segment;

	for (const auto mcb : DOS_MCB(mcb_segment)) {
		const auto current_segment = mcb.GetSeg();

		// verify that the type field is valid
		if (!mcb.isValid()) {
			DEBUG_ShowMsg("MCB chain broken at %04X:0000!",current_segment);
			return;
		}

		filename = mcb.GetFileName();

		// some PSP segment values have special meanings
		switch (mcb.GetPSPSeg()) {
			case MCB_FREE:
				psp_seg_note = "(free)";
				break;
			case MCB_DOS:
				psp_seg_note = "(DOS)";
				break;
			default:
				psp_seg_note = "";
		}

		DEBUG_ShowMsg("   %04X  %12u     %04X %-7s  %s",current_segment,mcb.GetSize() << 4,mcb.GetPSPSeg(), psp_seg_note, filename.c_str());

		// print a message if dataAddr is within this MCB's memory range
		PhysPt mcbStartAddr = PhysMake(current_segment+1,0);
		PhysPt mcbEndAddr = PhysMake(current_segment+1+mcb.GetSize(),0);
		if (dataAddr >= mcbStartAddr && dataAddr < mcbEndAddr) {
			DEBUG_ShowMsg("   (data addr %04hX:%04X is %u bytes past this MCB)",dataSeg,DOS_dataOfs,dataAddr - mcbStartAddr);
		}
		end_of_chain_segment = static_cast<uint16_t>(current_segment + mcb.GetSize() + 1);
	}

	DEBUG_ShowMsg("   %04X  END OF CHAIN",end_of_chain_segment);
}

#include "regionalloctracking.h"

extern bool dos_kernel_disabled;
extern RegionAllocTracking rombios_alloc;

static void LogBIOSMem(void) {
    char tmp[192];

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("BIOS memory blocks:");
    DEBUG_ShowMsg("Region            Status What");
    for (auto i=rombios_alloc.alist.begin();i!=rombios_alloc.alist.end();i++) {
        sprintf(tmp,"%08lx-%08lx %s %s",
            (unsigned long)(i->start),
            (unsigned long)(i->end),
            i->free ? "FREE  " : "ALLOC ",
	    i->free ? "    " : (i->fixed ? "FIX "  : "DYN "));
        DEBUG_ShowMsg("%s %s",tmp,i->who.c_str());
    }

    DEBUG_EndPagedContent();
}

Bitu XMS_GetTotalHandles(void);
bool XMS_GetHandleInfo(Bitu &phys_location,Bitu &size,Bitu &lockcount,bool &free,Bitu handle);

#if !defined(OSFREE)
bool EMS_GetHandle(Bitu &size,PhysPt &addr,std::string &name,Bitu handle);
const char *EMS_Type_String(void);
Bitu EMS_Max_Handles(void);
bool EMS_Active(void);
#endif

static void LogFNKEY(void) {
    DEBUG_BeginPagedContent();

    void DEBUG_INTDC_FnKeyMapInfo(void);
    DEBUG_INTDC_FnKeyMapInfo();

    DEBUG_EndPagedContent();
}

#if !defined(OSFREE)
static void LogEMS(void) {
    Bitu h_size;
    PhysPt xh_addr;
    std::string h_name;

    if (dos_kernel_disabled) {
        DEBUG_ShowMsg("Cannot enumerate EMS memory while DOS kernel is inactive.");
        return;
    }

    if (!EMS_Active()) {
        DEBUG_ShowMsg("Cannot enumerate EMS memory while EMS is inactive.");
        return;
    }

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("EMS memory (type %s) handles:",EMS_Type_String());
    DEBUG_ShowMsg("Handle Address  Size (bytes)    Name");
    for (Bitu h=0;h < EMS_Max_Handles();h++) {
        if (EMS_GetHandle(/*&*/h_size,/*&*/xh_addr,/*&*/h_name,h)) {
            DEBUG_ShowMsg("%6lu %08lx %08lx %s",
                (unsigned long)h,
                (unsigned long)xh_addr,
                (unsigned long)h_size,
                h_name.c_str());
        }
    }

    bool EMS_GetMapping(Bitu &handle,uint16_t &log_page,Bitu ems_page);
    Bitu GetEMSPageFrameSegment(void);
    Bitu GetEMSPageFrameSize(void);

    DEBUG_ShowMsg("EMS page frame 0x%08lx-0x%08lx",
        (long unsigned int)(GetEMSPageFrameSegment()*16UL),
        (long unsigned int)((GetEMSPageFrameSegment()*16UL)+GetEMSPageFrameSize()-1UL));
    DEBUG_ShowMsg("Handle Page(p/l) Address");

    for (Bitu p=0;p < (GetEMSPageFrameSize() >> 14UL);p++) {
        uint16_t log_page;
        Bitu handle;

        if (EMS_GetMapping(handle,log_page,p)) {
            char tmp[192] = {0};

            xh_addr = 0;
            h_size = 0;
            h_name.clear();
            EMS_GetHandle(/*&*/h_size,/*&*/xh_addr,/*&*/h_name,handle);

            if (xh_addr != 0)
                sprintf(tmp," virt -> %08lx-%08lx phys",
                    (unsigned long)(xh_addr + ((PhysPt)log_page << 14u)),
                    (unsigned long)(xh_addr + ((PhysPt)log_page << 14u) + (1u << 14u) - 1u));

            DEBUG_ShowMsg("%6lu %4lu/%4lu %08lx-%08lx%s",(unsigned long)handle,
                (unsigned long)p,(unsigned long)log_page,
                (long unsigned int)((GetEMSPageFrameSegment()*16UL)+(p << 14UL)),
                (long unsigned int)((GetEMSPageFrameSegment()*16UL)+((p+1UL) << 14UL)-1),
                tmp);
        }
        else {
            DEBUG_ShowMsg("--     %4lu/     %08lx-%08lx",(unsigned long)p,
                (long unsigned int)((GetEMSPageFrameSegment()*16UL)+(p << 14UL)),
                (long unsigned int)((GetEMSPageFrameSegment()*16UL)+((p+1UL) << 14UL)-1));
        }
    }

    DEBUG_EndPagedContent();
}
#endif

static void LogXMS(void) {
    Bitu phys_location;
    Bitu lockcount;
    bool free;
    Bitu size;

    if (dos_kernel_disabled) {
        DEBUG_ShowMsg("Cannot enumerate XMS memory while DOS kernel is inactive.");
        return;
    }

    if (!XMS_Active()) {
        DEBUG_ShowMsg("Cannot enumerate XMS memory while XMS is inactive.");
        return;
    }

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("XMS memory handles:");
    DEBUG_ShowMsg("Handle Status Location Size (bytes)");
    for (Bitu h = 1; h < XMS_GetTotalHandles(); h++) {
        if (XMS_GetHandleInfo(/*&*/phys_location,/*&*/size,/*&*/lockcount,/*&*/free, h)) {
            if (!free || phys_location != 0 || size != 0) {
                DEBUG_ShowMsg("%6lu %s 0x%08lx %lu",
                        (unsigned long)h,
                        free ? "FREE " : "ALLOC ",
                        (unsigned long)phys_location,
                        (unsigned long)size << 10UL); /* KB -> bytes */
            }
        }
    }

    DEBUG_EndPagedContent();
}

static void LogDOSKernMem(void) {
    char tmp[192];

    if (dos_kernel_disabled) {
        DEBUG_ShowMsg("Cannot enumerate DOS kernel memory while DOS kernel is inactive.");
        return;
    }

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("DOS kernel memory blocks:");
    DEBUG_ShowMsg("Seg      Size (bytes)     What");
    for (auto i=DOS_GetMemLog.begin();i!=DOS_GetMemLog.end();i++) {
        sprintf(tmp,"%04x     %8lu     ",
                (unsigned int)(i->segbase),
                (unsigned long)(i->pages << 4UL));

        DEBUG_ShowMsg("%s    %s",tmp,i->who.c_str());
    }

    DEBUG_EndPagedContent();
}

// Display the content of all device drivers.
static void LogDEVS(void) {
	if (dos_kernel_disabled) {
		if (boothax == BOOTHAX_MSDOS) {
			if (guest_msdos_LoL == 0 || guest_msdos_dev_chain == 0) {
				DEBUG_ShowMsg("Cannot enumerate device list while DOS kernel is inactive, and DOSBox-X has not yet determined the DEV list of the guest MS-DOS operating system");
				return;
			}

			DEBUG_BeginPagedContent();

			try {
				DEBUG_ShowMsg("Header    Attr  Strat Intr  Name");
				LogDEVChain(guest_msdos_dev_chain);
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;//unused
				DEBUG_ShowMsg("(Enumeration caused page fault within the guest)");
			}

			DEBUG_EndPagedContent();
			return;
		}
		else {
			DEBUG_ShowMsg("Cannot enumerate device list while DOS kernel is inactive.");
			return;
		}
	}

	DEBUG_BeginPagedContent();

	DEBUG_ShowMsg("Header    Attr  Strat Intr  Name");
	LogDEVChain(dos_infoblock.GetStartOfDeviceChain());

	DEBUG_EndPagedContent();
}

// Display the content of all Memory Control Blocks.
static void LogMCBS(void) {
    if (dos_kernel_disabled) {
        if (boothax == BOOTHAX_MSDOS) {
            if (guest_msdos_LoL == 0 || guest_msdos_mcb_chain == 0) {
                DEBUG_ShowMsg("Cannot enumerate MCB list while DOS kernel is inactive, and DOSBox-X has not yet determined the MCB list of the guest MS-DOS operating system");
                return;
            }

            DEBUG_BeginPagedContent();

            try {
                DEBUG_ShowMsg("MCB Seg  Size (bytes)  PSP Seg (notes)  Filename");
                DEBUG_ShowMsg("Conventional memory:");
                LogMCBChain(guest_msdos_mcb_chain);
            }
            catch (GuestPageFaultException &pf) {
                (void)pf;//unused
                DEBUG_ShowMsg("(Enumeration caused page fault within the guest)");
            }

            DEBUG_EndPagedContent();
            return;
        }
        else {
            DEBUG_ShowMsg("Cannot enumerate MCB list while DOS kernel is inactive.");
            return;
        }
    }

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("MCB Seg  Size (bytes)  PSP Seg (notes)  Filename");
    DEBUG_ShowMsg("Conventional memory:");
    LogMCBChain(dos.firstMCB);

    if (dos_infoblock.GetStartOfUMBChain() != 0xFFFF) {
        DEBUG_ShowMsg("Upper memory:");
        LogMCBChain(dos_infoblock.GetStartOfUMBChain());
    }

    DEBUG_EndPagedContent();
}

static void LogGDT(void) {
	if (LongMode()) { LogLongDescriptors(false); return; }
	char out1[512];
	Descriptor desc;
	Bitu length = cpu.gdt.GetLimit();
	PhysPt address = cpu.gdt.GetBase();
	PhysPt max	   = (PhysPt)(address + length);
	Bitu i = 0;

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("GDT Base:%08lX Limit:%08lX",(unsigned long)address,(unsigned long)length);
	while (address<max) {
		desc.Load(address);
		sprintf(out1,"%04X: b:%08lX type: %02X parbg",(int)(i<<3),(unsigned long)desc.GetBase(),desc.saved.seg.type);
        DEBUG_ShowMsg("%s",out1);
		sprintf(out1,"      l:%08lX dpl : %01X  %1X%1X%1X%1X%1X",(unsigned long)desc.GetLimit(),desc.saved.seg.dpl,desc.saved.seg.p,desc.saved.seg.avl,desc.saved.seg.r,desc.saved.seg.big,desc.saved.seg.g);
        DEBUG_ShowMsg("%s",out1);
		address+=8; i++;
	}

    DEBUG_EndPagedContent();
}

static void LogLDT(void) {
	if (LongMode()) { LogLongDescriptors(true); return; }
	char out1[512];
	Descriptor desc;
	Bitu ldtSelector = cpu.gdt.SLDT();
	if (!cpu.gdt.GetDescriptor(ldtSelector,desc)) return;
	Bitu length = desc.GetLimit();
	PhysPt address = desc.GetBase();
	PhysPt max	   = (PhysPt)(address + length);
	Bitu i = 0;

    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("LDT Base:%08lX Limit:%08lX",(unsigned long)address,(unsigned long)length);
	while (address<max) {
		desc.Load(address);
		sprintf(out1,"%04X: b:%08lX type: %02X parbg",(int)((i<<3)|4),(unsigned long)desc.GetBase(),desc.saved.seg.type);
        DEBUG_ShowMsg("%s",out1);
		sprintf(out1,"      l:%08lX dpl : %01X  %1X%1X%1X%1X%1X",(unsigned long)desc.GetLimit(),desc.saved.seg.dpl,desc.saved.seg.p,desc.saved.seg.avl,desc.saved.seg.r,desc.saved.seg.big,desc.saved.seg.g);
        DEBUG_ShowMsg("%s",out1);
		address+=8; i++;
	}

    DEBUG_EndPagedContent();
}

static void LogIDT(void) {
	if (LongMode()) { LogLongIDT(); return; }
	char out1[512];
	Descriptor desc;
	Bitu address = 0;

    DEBUG_BeginPagedContent();

	while (address<256*8) {
		if (cpu.idt.GetDescriptor(address,desc)) {
			sprintf(out1,"%04X: sel:%04X off:%02X",(unsigned int)(address/8),(int)desc.GetSelector(),(int)desc.GetOffset());
            DEBUG_ShowMsg("%s",out1);
		}
		address+=8;
	}

    DEBUG_EndPagedContent();
}

/* one page; the address of a large page is that of the 4 KB in it */
static void LogPage(const uint32_t page,const bool all) {
    uint64_t dir,table;
    bool large;

    if (!PAGING_GetEntries((LinearPt)page << 12u,dir,table,large)) return;
    if (!(dir & 1u)) {
        if (!all) DEBUG_ShowMsg("page %05Xxxx: page table not present, entry %llX",page,(unsigned long long)dir);
        return;
    }
    const uint64_t e = large ? dir : table;
    if (!(e & 1u) && all) return;

    PageNum phys = page;
    if (!PAGING_MakePhysPage(phys)) phys = (PageNum)((e & 0xFFFFFFFFFull) >> 12u);
    DEBUG_ShowMsg("page %05Xxxx -> %04lXxxx  flags [puw] %x:%x::%x:%x::%x:%x [d=%x|a=%x]%s",page,(unsigned long)phys,
        (unsigned int)(e & 1u),(unsigned int)(dir & 1u),(unsigned int)((e >> 2u) & 1u),(unsigned int)((dir >> 2u) & 1u),
        (unsigned int)((e >> 1u) & 1u),(unsigned int)((dir >> 1u) & 1u),(unsigned int)((e >> 6u) & 1u),
        (unsigned int)((e >> 5u) & 1u),large ? " large page" : "");
}

void LogPages(char* selname) {
    if (LongMode()) { LogLongPages(selname); return; }
    DEBUG_BeginPagedContent();

    if (paging.enabled) {
        const Bitu sel = GetHexValue(selname,selname);
        if ((sel==0x00) && ((*selname==0) || (*selname=='*'))) {
            for (uint32_t i=0; i<=0xfffff; i++) LogPage(i,true);
        }
        else {
            LogPage((uint32_t)(sel & 0xfffffu),false);
        }
    }

    DEBUG_EndPagedContent();
}

const char *FPU_tag(bool regvalid)
{
    return regvalid ? "valid" : "empty";
}

static void LogFPUInfo(void) {
    DEBUG_BeginPagedContent();

    DEBUG_ShowMsg("status: %s", fpu.sw.to_string().c_str());

    for (unsigned int i=0;i < 8;i++) {
        unsigned int adj = FPU_StackIndex(i);

#if C_FPU_X86 && HAS_LONG_DOUBLE
        DEBUG_ShowMsg(" st(%u): %s val=%.20Lg (0x%04x%08x%08x)", i, FPU_tag(fpu.regvalid[adj]),
                      reinterpret_cast<long double&>(fpu.p_regs[adj]), fpu.p_regs[adj].m3,
                      fpu.p_regs[adj].m2, fpu.p_regs[adj].m1);
#elif C_FPU_X86
        DEBUG_ShowMsg(" st(%u): %s val=0x%04x%08x%08x", i, FPU_tag(fpu.regvalid[adj]),
                      fpu.p_regs[adj].m3, fpu.p_regs[adj].m2, fpu.p_regs[adj].m1);
#elif HAS_LONG_DOUBLE
        DEBUG_ShowMsg(" st(%u): %s val=%.20Lg (0x%04x%016llx)", i, FPU_tag(fpu.regvalid[adj]),
                      fpu.regs_80[adj].v, fpu.regs_80[adj].raw.h, (unsigned long long)fpu.regs_80[adj].raw.l);
#else
        FPU_Reg_80 reg80;
        FPU_GetRegister80((int)adj, reg80);
        DEBUG_ShowMsg(" st(%u): %s use80=%u val=%.17g (0x%04x%016llx)", i, FPU_tag(fpu.regvalid[adj]),
                       fpu.use80[adj], F80AsDouble(reg80), reg80.raw.h, (unsigned long long)reg80.raw.l);
#endif
    }

    DEBUG_EndPagedContent();
}

static void LogCPUInfo(void) {
	if (LongMode()) { LogLongCPUInfo(); return; }
	char out1[512];

    DEBUG_BeginPagedContent();

	sprintf(out1,"cr0:%08lX cr2:%08lX cr3:%08lX  cpl=%lx",
		(unsigned long)cpu.cr0,
		(unsigned long)paging.cr2,
		(unsigned long)paging.cr3,
		(unsigned long)cpu.cpl);
    DEBUG_ShowMsg("%s",out1);
	sprintf(out1,"eflags:%08lX [vm=%x iopl=%x nt=%x]",
		(unsigned long)reg_flags,
		(int)(GETFLAG(VM)>>17),
		(int)(GETFLAG(IOPL)>>12),
		(int)(GETFLAG(NT)>>14));
    DEBUG_ShowMsg("%s",out1);
	sprintf(out1,"GDT base=%08lX limit=%08lX",
		(unsigned long)cpu.gdt.GetBase(),
		(unsigned long)cpu.gdt.GetLimit());
    DEBUG_ShowMsg("%s",out1);
	sprintf(out1,"IDT base=%08lX limit=%08lX",
		(unsigned long)cpu.idt.GetBase(),
		(unsigned long)cpu.idt.GetLimit());
    DEBUG_ShowMsg("%s",out1);

	Bitu sel=CPU_STR();
	Descriptor desc;
	if (cpu.gdt.GetDescriptor(sel,desc)) {
		sprintf(out1,"TR selector=%04X, base=%08lX limit=%08lX*%X",(int)sel,(unsigned long)desc.GetBase(),(unsigned long)desc.GetLimit(),desc.saved.seg.g?0x4000:1);
        DEBUG_ShowMsg("%s",out1);
	}
	sel=CPU_SLDT();
	if (cpu.gdt.GetDescriptor(sel,desc)) {
		sprintf(out1,"LDT selector=%04X, base=%08lX limit=%08lX*%X",(int)sel,(unsigned long)desc.GetBase(),(unsigned long)desc.GetLimit(),desc.saved.seg.g?0x4000:1);
        DEBUG_ShowMsg("%s",out1);
	}

    DEBUG_EndPagedContent();
}

#if C_HEAVY_DEBUG
static void LogInstruction(uint16_t segValue, uint64_t eipValue,  ofstream& out) {
	static char empty[23] = { 32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,0 };

	if (cpuLogType == 3) { //Log only cs:ip.
		out << setw(4) << SegValue(cs) << ":" << setw(LongMode64() ? 16 : 8) << eipValue << endl;
		return;
	}

	const uint64_t start = GetAddress(segValue,eipValue);
	char dline[200];Bitu size;
	size = Disassemble(dline, segValue, start, eipValue, cpu.code.big);
	char* res = empty;
	if (showExtend && (cpuLogType > 0)) {
		res = AnalyzeInstruction(dline,false);
		if (!res || !(*res)) res = empty;
		Bitu reslen = strlen(res);
		if (reslen < 22) {
			memset(res + reslen, ' ', 22 - reslen);
			res[22] = 0;
		}
	}
	Bitu len = strlen(dline);
	if (len < 30) {
		memset(dline + len, ' ', 30 - len);
		dline[30] = 0;
	}

	// Get register values

	if(cpuLogType == 0) {
		out << setw(4) << SegValue(cs) << ":" << setw(LongMode64() ? 16 : 4) << eipValue << "  " << dline;
	} else if (cpuLogType == 1) {
		out << setw(4) << SegValue(cs) << ":" << setw(LongMode64() ? 16 : 8) << eipValue << "  " << dline << "  " << res;
	} else if (cpuLogType == 2) {
		char ibytes[200]="";
		char tstamp[128];
		char tmpc[200];
		for (Bitu i=0; i<size; i++) {
			uint8_t value;
			if (DEBUG_ReadByte(start+i,&value)) sprintf(tmpc,"%s","?? ");
			else sprintf(tmpc,"%02X ",value);
			strcat(ibytes,tmpc);
		}
		len = strlen(ibytes);
		if (len < 21) {
			for (Bitu i = 0; i < 21 - len; i++) ibytes[len + i] = ' ';
			ibytes[21] = 0;
		}
		sprintf(tstamp,"%.6f",(double)PIC_FullIndex());
		out << tstamp << " " << setw(4) << SegValue(cs) << ":" << setw(LongMode64() ? 16 : 8) << eipValue << "  " << dline << "  " << res << "  " << ibytes;
	}

	if (LongMode()) {
		LongLogRegisters(out,cpu_long.reg);
		out << " DS:"  << setw(4) << SegValue(ds)<< " ES:"  << setw(4) << SegValue(es);
	}
	else out << " EAX:" << setw(8) << reg_eax << " EBX:" << setw(8) << reg_ebx
		<< " ECX:" << setw(8) << reg_ecx << " EDX:" << setw(8) << reg_edx
		<< " ESI:" << setw(8) << reg_esi << " EDI:" << setw(8) << reg_edi
		<< " EBP:" << setw(8) << reg_ebp << " ESP:" << setw(8) << reg_esp
		<< " DS:"  << setw(4) << SegValue(ds)<< " ES:"  << setw(4) << SegValue(es);

	if(cpuLogType == 0) {
		out << " SS:"  << setw(4) << SegValue(ss) << " C"  << (get_CF()>0)  << " Z"   << (get_ZF()>0)
			<< " S" << (get_SF()>0) << " O"  << (get_OF()>0) << " I"  << GETFLAGBOOL(IF);
	} else {
		out << " FS:"  << setw(4) << SegValue(fs) << " GS:"  << setw(4) << SegValue(gs)
			<< " SS:"  << setw(4) << SegValue(ss)
			<< " CF:"  << (get_CF()>0)  << " ZF:"   << (get_ZF()>0)  << " SF:"  << (get_SF()>0)
			<< " OF:"  << (get_OF()>0)  << " AF:"   << (get_AF()>0)  << " PF:"  << (get_PF()>0)
			<< " IF:"  << GETFLAGBOOL(IF);
	}
	if(cpuLogType == 2) {
		out << " TF:" << GETFLAGBOOL(TF) << " VM:" << GETFLAGBOOL(VM) <<" FLG:" << setw(8) << reg_flags
			<< " CR0:" << setw(8) << cpu.cr0;
	}
	out << endl;
}
#endif

#if 0
// DEBUG.COM stuff

class DEBUG : public Program {
public:
	DEBUG()		{ pDebugcom	= this;	active = false; };
	~DEBUG()	{ pDebugcom	= 0; };

	bool IsActive() { return active; };

	void Run(void)
	{
		if(cmd->FindExist("/NOMOUSE",false)) {
	        	real_writed(0,0x33<<2,0);
			return;
		}

		uint16_t commandNr = 1;
		if (!cmd->FindCommand(commandNr++,temp_line)) return;
		// Get filename
		char filename[128];
		safe_strncpy(filename,temp_line.c_str(),128);
		// Setup commandline
		char args[256+1];
		args[0]	= 0;
		bool found = cmd->FindCommand(commandNr++,temp_line);
		while (found) {
			if (strlen(args)+temp_line.length()+1>256) break;
			strcat(args,temp_line.c_str());
			found = cmd->FindCommand(commandNr++,temp_line);
			if (found) strcat(args," ");
		}
		// Start new shell and execute prog
		active = true;
		// Save cpu state....
		uint16_t oldcs	= SegValue(cs);
		uint32_t oldeip	= reg_eip;
		uint16_t oldss	= SegValue(ss);
		uint32_t oldesp	= reg_esp;

		// Start shell
		DOS_Shell shell;
		shell.Execute(filename,args);

		// set old reg values
		SegSet16(ss,oldss);
		reg_esp = oldesp;
		SegSet16(cs,oldcs);
		reg_eip = oldeip;
	};

private:
	bool	active;
};
#endif

void DEBUG_CheckExecuteBreakpoint(uint16_t seg, uint32_t off)
{
#if !defined(OSFREE)
# if C_DEBUG
    if (debugger_break_on_exec) {
#  if defined(C_DOSBOX_AGENT)
        // The new entry breakpoint is created at the current CS:IP. The
		// existing bulk activation intentionally skips that address, so arm
		// this one explicitly before preserving the other breakpoint state.
		CBreakpoint* const entry_breakpoint = CBreakpoint::AddBreakpoint(seg,off,true);
		entry_breakpoint->Activate(true);
        CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP());
		agent_entry_breakpoint_sequence.fetch_add(1, std::memory_order_relaxed);
#  else
        CBreakpoint::AddBreakpoint(seg, off, true);
        CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP());
#  endif
        debugger_break_on_exec = false;
    }
# endif
#endif
#if 0
	if (pDebugcom && pDebugcom->IsActive()) {
		CBreakpoint::AddBreakpoint(seg,off,true);
		CBreakpoint::ActivateBreakpointsExceptAt(DebugLinearIP());
		pDebugcom = 0;
	};
#endif
}

/* DOSBox-X quits or restarts by an exception, and the code that cleans up can call the guest's BIOS or DOS:
 * closing a file that was written to reads the date and time with INT 21h. With the machine stopped in the
 * debugger that call would never return. Until DEBUG_CleanupEnd() the machine runs, and nothing stops it. */
static bool debug_cleanup_loop = false,debug_cleanup_debugging = false;

void DEBUG_CleanupBegin(void) {
	if (debug_cleanup) return;
	debug_cleanup = true;
	exitLoop = false;
	debug_cleanup_loop = DOSBOX_GetLoop() == DEBUG_Loop;
	if (debug_cleanup_loop) DOSBOX_SetNormalLoop();
	debug_cleanup_debugging = debugging;
	debugging = false; /* or else PIC_RunQueue() does not let the CPU run */
#if !C_HEAVY_DEBUG
	CBreakpoint::DeactivateBreakpoints(); /* they are INT 3 instructions in guest memory */
#endif
}

void DEBUG_CleanupEnd(void) {
	if (!debug_cleanup) return;
	debug_cleanup = false;
	if (debug_cleanup_loop) DOSBOX_SetLoop(&DEBUG_Loop);
	debugging = debug_cleanup_debugging;
#if !C_HEAVY_DEBUG
	if (!debugging || debug_running) CBreakpoint::ActivateBreakpoints();
#endif
}

Bitu DEBUG_EnableDebugger(void)
{
	if (debug_cleanup) return 0;
	exitLoop = true;
	CPU_SyncState();

	if (!debugging || (debugging && debug_running))
		DEBUG_Enable_Handler(true);

	CPU_CycleLeft += CPU_Cycles;
	CPU_Cycles = 0;
	return 0;
}

// INIT

void DBGBlock::set_data_view(unsigned int view) {
    void DrawBars(void);

    if (data_view != view) {
        data_view  = view;

        if (win_data) wclear(win_data);

        switch (view) {
            case DATV_SEGMENTED:
                win_title[DBGBlock::WINI_DATA] = "Data view (segmented)";
                break;
            case DATV_VIRTUAL:
                win_title[DBGBlock::WINI_DATA] = "Data view (virtual)";
                break;
            case DATV_PHYSICAL:
                win_title[DBGBlock::WINI_DATA] = "Data view (physical)";
                break;
        }

        DrawBars();
    }
}

void DEBUG_SetupConsole(void) {
	/* headless: no console and no curses screen, so dbg.win_main stays NULL */
	if (debugger_headless) return;

	if (dbg.win_main == NULL) {
        LOG(LOG_MISC, LOG_DEBUG)("DEBUG_SetupConsole initializing GUI");

        dbg.set_data_view(DBGBlock::DATV_SEGMENTED);

#ifdef WIN32
		WIN32_Console();
#else
		tcgetattr(0,&consolesettings);
#endif	
		//	dbg.active_win=3;
		/* Start the Debug Gui */
		DBGUI_StartUp();
	}
}

void DEBUG_ShutDown(Section * /*sec*/) {
	TIMER_DelTickHandler(ControlServer_Poll);
	ControlServer_Stop();

	CBreakpoint::DeleteAll();
	CDebugVar::DeleteAll();
	if (dbg.win_main != NULL) {
        LOG(LOG_MISC, LOG_DEBUG)("DEBUG_Shutdown freeing ncurses state");
		curs_set(old_cursor_state);

        void DEBUG_GUI_DestroySubWindows(void);
        DEBUG_GUI_DestroySubWindows();

//      if (dbg.win_main) delwin(dbg.win_main);
		dbg.win_main = NULL;

        endwin();

#ifndef WIN32
		tcsetattr(0,TCSANOW,&consolesettings);
#endif
	}
}

Bitu debugCallback;

void DEBUG_ReinitCallback(void) {
    /* this is REQUIRED after loading a custom BIOS */
	debugCallback=CALLBACK_Allocate();
	CALLBACK_Setup(debugCallback,DEBUG_EnableDebugger,CB_RETF,"debugger");
}

void DEBUG_Init() {
    LOG(LOG_MISC, LOG_DEBUG)("Initializing debug system");

	Section_prop *section = static_cast<Section_prop *>(control->GetSection("dosbox"));
	const int mcp_server_port = section != NULL ? section->Get_int("mcp_server") : 0;
	if (mcp_server_port > 0) {
		ControlServer_Start(static_cast<uint16_t>(mcp_server_port));
		TIMER_AddTickHandler(ControlServer_Poll);
	}

	/* "auto" runs headless only when the RPC agent is in control and there is no
	   terminal for the curses screen, so interactive debugging is unchanged. */
	const std::string headless = section != NULL ? section->Get_string("debugger headless") : "auto";
	if (headless == "true" || headless == "1")
		debugger_headless = true;
#if defined(C_DOSBOX_AGENT)
	else if (headless == "auto")
		debugger_headless = !control->opt_agent_config.empty() && !DEBUG_HasTerminal();
#endif
	if (debugger_headless)
		LOG_MSG("Debugger is running headless: no curses screen, controlled by the RPC agent or MCP server");

	/* Reset code overview and input line */
	memset((void*)&codeViewData,0,sizeof(codeViewData));
	MEM_AddMapChangeHandler(DEBUG_MapChangeCounter);
	/* Setup callback */
	debugCallback=CALLBACK_Allocate();
	CALLBACK_Setup(debugCallback,DEBUG_EnableDebugger,CB_RETF,"debugger");

	/* shutdown function */
	AddExitFunction(AddExitFunctionFuncPair(DEBUG_ShutDown));
}

// DEBUGGING VAR STUFF

void CDebugVar::InsertVariable(char* name, PhysPt adr)
{
	varList.push_back(new CDebugVar(name,adr));
}

void CDebugVar::DeleteAll(void)
{
	std::vector<CDebugVar*>::iterator i;
	for(i=varList.begin(); i != varList.end(); ++i) {
		CDebugVar* bp = *i;
		delete bp;
	}
	(varList.clear)();
}

CDebugVar* CDebugVar::FindVar(PhysPt pt)
{
	if (varList.empty()) return nullptr;

	std::vector<CDebugVar*>::size_type s = varList.size();
	for(std::vector<CDebugVar*>::size_type i = 0; i != s; i++) {
		CDebugVar* bp = varList[i];
		if (bp->GetAdr() == pt) return bp;
	}
	return nullptr;
}

CDebugVar* CDebugVar::FindVar(const std::string& name)
{
	for (auto* variable : varList) {
		if (strcasecmp(name.c_str(), variable->GetName()) == 0) return variable;
	}
	return nullptr;
}

bool CDebugVar::SaveVars(char* name) {
	if (varList.size() > 65535) return false;

	FILE* f = fopen(name,"wb+");
	if (!f) return false;

	// write number of vars
	uint16_t num = (uint16_t)varList.size();
	fwrite(&num,1,sizeof(num),f);

	std::vector<CDebugVar*>::iterator i;
	CDebugVar* bp;
	for(i=varList.begin(); i != varList.end(); ++i) {
		bp = *i;
		// name
		fwrite(bp->GetName(),1,16,f);
		// adr
		PhysPt adr = bp->GetAdr();
		fwrite(&adr,1,sizeof(adr),f);
	}
	fclose(f);
	return true;
}

bool CDebugVar::LoadVars(char* name)
{
	FILE* f = fopen(name,"rb");
	if (!f) return false;

	// read number of vars
	uint16_t num;
	if (fread(&num,sizeof(num),1,f) != 1) {
		fclose(f);
		return false;
	}

	for (uint16_t i=0; i<num; i++) {
		char name2[16];
		// name
		if (fread(name2,16,1,f) != 1) break;
		// adr
		PhysPt adr;
		if (fread(&adr,sizeof(adr),1,f) != 1) break;
		// insert
		InsertVariable(name2,adr);
	}
	fclose(f);
	return true;
}

static void SaveMemory(const char *filename, uint16_t seg, uint64_t ofs1, uint32_t num) {
	auto address = GetAddress(seg, ofs1);
	std::ofstream file(filename);
	if (!file.is_open()) {
		DEBUG_ShowMsg("DEBUG: Unable to open %s for writing.\n", filename);
		return;
	}

	while (num > 0) {
		auto row_size = num < 16 ? num : 16;
		std::ostringstream row;
		row << std::uppercase << std::hex << std::setfill('0')
		    << std::setw(4) << seg << ':' << std::setw(4) << ofs1 << "   ";
		for (uint32_t x = 0; x < row_size; ++x) {
			uint8_t value = 0;
			if (DEBUG_ReadByte(address++,&value)) {
				row << "?? ";
			} else {
				row << std::setw(2) << static_cast<unsigned int>(value) << ' ';
			}
		}
		file << row.str() << '\n';
		if (!file) {
			DEBUG_ShowMsg("DEBUG: Memory dump failed.\n");
			return;
		}
		ofs1 += row_size;
		num -= row_size;
	}
	file.close();
	DEBUG_ShowMsg("DEBUG: Memory dump success.\n");
}

static void SaveMemoryBin(const char *filename, uint16_t seg, uint64_t ofs1, uint32_t num) {
	auto address = GetAddress(seg, ofs1);
	std::ofstream file(filename, std::ios::binary);
	if (!file.is_open()) {
		DEBUG_ShowMsg("DEBUG: Unable to open %s for writing.\n", filename);
		return;
	}

	for (uint32_t x = 0; x < num; ++x) {
		uint8_t value = 0;
		DEBUG_ReadByte(address++, &value);
		file.write((const char*)&value, sizeof(value));
		if (!file) {
			DEBUG_ShowMsg("DEBUG: Memory binary dump failed.\n");
			return;
		}
	}

	file.close();
	DEBUG_ShowMsg("DEBUG: Memory dump binary success.\n");
}

static void OutputVecTable(char* filename) {
	FILE* f = fopen(filename, "wt");
	if (!f)
	{
		DEBUG_ShowMsg("DEBUG: Output of interrupt vector table failed.\n");
		return;
	}

    for(unsigned int i = 0; i < 256; i++) {
        if(LongMode()) {
            uint16_t sel;
            uint64_t offset,low;
            if(LongGate((uint8_t)i, sel, offset, low))
                fprintf(f, "INT %02X:  %04X:%016llX\n", i, sel, (unsigned long long)offset);
            else
                DEBUG_ShowMsg("INTVEC unable to retrieve vector");
        }
        else if(cpu.pmode) {
            Descriptor gate;
            if(cpu.idt.GetDescriptor((Bitu)i << 3u, gate)) {
                fprintf(f, "INT %02X:  %04X:%04X\n", i, (int)gate.GetSelector(), (int)gate.GetOffset());
            }
            else {
                DEBUG_ShowMsg("INTVEC unable to retrieve vector");
            }
        }
        else {
            fprintf(f, "INT %02X:  %04X:%04X\n", i, mem_readw(i * 4u + 2u), mem_readw(i * 4u));
        }
    }

	fclose(f);
	DEBUG_ShowMsg("DEBUG: Interrupt vector table written to %s.\n", filename);
}

#define DEBUG_VAR_BUF_LEN 16
static void DrawVariables(void) {
	if (CDebugVar::varList.empty()) return;

	char buffer[DEBUG_VAR_BUF_LEN];
	std::vector<CDebugVar*>::size_type s = CDebugVar::varList.size();
	bool windowchanges = false;

	for(std::vector<CDebugVar*>::size_type i = 0; i != s; i++) {

		if (i == 4*3) {
			/* too many variables */
			break;
		}

		CDebugVar *dv = CDebugVar::varList[i];
		uint16_t value;
		bool varchanges = false;
		bool has_no_value = mem_readw_checked(dv->GetAdr(),&value);
		if (has_no_value) {
			snprintf(buffer,DEBUG_VAR_BUF_LEN, "%s", "??????");
			dv->SetValue(false,0);
			varchanges = true;
		} else {
			if ( dv->HasValue() && dv->GetValue() == value) {
				//It already had a value and it didn't change (most likely case)
			} else {
				dv->SetValue(true,value);
				snprintf(buffer,DEBUG_VAR_BUF_LEN, "0x%04x", value);
				varchanges = true;
			}
		}

		if (varchanges) {
			unsigned int y = (unsigned int)(i / 3u);
			unsigned int x = (i % 3u) * 26u;
			mvwprintw(dbg.win_var, (int)y,  (int)x, "%s", dv->GetName());
			mvwprintw(dbg.win_var, (int)y, ((int)x + DEBUG_VAR_BUF_LEN + 1), "%s", buffer);
			windowchanges = true; //Something has changed in this window
		}
	}

	if (windowchanges) wrefresh(dbg.win_var);
}
#undef DEBUG_VAR_BUF_LEN
// HEAVY DEBUGGING STUFF

#if C_HEAVY_DEBUG

const uint32_t LOGCPUMAX = 20000;

static uint32_t logCount = 0;

struct TLogInst {
	uint16_t s_cs;
	uint32_t eip;
	uint32_t eax;
	uint32_t ebx;
	uint32_t ecx;
	uint32_t edx;
	uint32_t esi;
	uint32_t edi;
	uint32_t ebp;
	uint32_t esp;
	uint16_t s_ds;
	uint16_t s_es;
	uint16_t s_fs;
	uint16_t s_gs;
	uint16_t s_ss;
	bool c;
	bool z;
	bool s;
	bool o;
	bool a;
	bool p;
	bool i;
	uint32_t flags;
	char dline[31];
	char res[23];
	bool l64;		/* in long mode: rip and reg in place of eip, eax... */
	uint64_t rip;
	uint64_t reg[16];
};

TLogInst logInst[LOGCPUMAX];
#if defined(C_DOSBOX_AGENT)
static bool agent_trace_active = false;
static uint32_t agent_trace_remaining = 0;
#endif
static vector<DEBUG_AgentTraceEvent> agent_trace_events;

void DEBUG_HeavyLogInstruction(void) {

	static char empty[23] = { 32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,32,0 };

	const uint64_t start = GetAddress(SegValue(cs),DebugIP());
	char dline[200];
	Disassemble(dline, SegValue(cs), start, DebugIP(), cpu.code.big);
	char* res = empty;
	if (showExtend) {
		res = AnalyzeInstruction(dline,false);
		if (!res || !(*res)) res = empty;
		Bitu reslen = strlen(res);
        if (reslen < 22) {
            memset(res + reslen, ' ', 22 - reslen);
            res[22] = 0;
        }
	}

	Bitu len = strlen(dline);
	if (len < 30) memset(dline + len,' ',30 - len);
	dline[30] = 0;

	TLogInst & inst = logInst[logCount];
	strcpy(inst.dline,dline);
	inst.s_cs = SegValue(cs);
	inst.eip  = reg_eip;
	snprintf(inst.res,sizeof(inst.res),"%s",res);
	inst.l64  = LongMode();
	if (inst.l64) {
		inst.rip = cpu_long.rip;
		memcpy(inst.reg,cpu_long.reg,sizeof(inst.reg));
	}
	inst.eax  = reg_eax;
	inst.ebx  = reg_ebx;
	inst.ecx  = reg_ecx;
	inst.edx  = reg_edx;
	inst.esi  = reg_esi;
	inst.edi  = reg_edi;
	inst.ebp  = reg_ebp;
	inst.esp  = reg_esp;
	inst.s_ds = SegValue(ds);
	inst.s_es = SegValue(es);
	inst.s_fs = SegValue(fs);
	inst.s_gs = SegValue(gs);
	inst.s_ss = SegValue(ss);
	inst.c    = get_CF()>0;
	inst.z    = get_ZF()>0;
	inst.s    = get_SF()>0;
	inst.o    = get_OF()>0;
	inst.a    = get_AF()>0;
	inst.p    = get_PF()>0;
	inst.i    = GETFLAGBOOL(IF);
	inst.flags = static_cast<uint32_t>(reg_flags);

	if (++logCount >= LOGCPUMAX) logCount = 0;
}

#if defined(C_DEBUG) && defined(C_DOSBOX_AGENT)
bool DEBUG_AgentStartTrace(const uint32_t instruction_count)
{
	if (instruction_count == 0 || agent_trace_active)
		return false;
	agent_trace_events.clear();
	agent_trace_events.reserve(instruction_count);
	agent_trace_remaining = instruction_count;
	agent_trace_active = true;
	return true;
}

bool DEBUG_AgentStopTrace(uint32_t* event_count)
{
	if (event_count == nullptr)
		return false;
	agent_trace_active = false;
	agent_trace_remaining = 0;
	*event_count = static_cast<uint32_t>(agent_trace_events.size());
	return true;
}

bool DEBUG_AgentTraceIsActive(void)
{
	return agent_trace_active;
}

void DEBUG_AgentCopyTraceEvents(vector<DEBUG_AgentTraceEvent>* events)
{
	if (events != nullptr)
		*events = agent_trace_events;
}

static void DEBUG_AgentCaptureTraceEvent(void)
{
	DEBUG_HeavyLogInstruction();
	const uint32_t last_index = logCount == 0 ? LOGCPUMAX - 1 : logCount - 1;
	const TLogInst& inst = logInst[last_index];
	DEBUG_AgentTraceEvent event;
	event.cs = inst.s_cs;
	event.instruction_pointer = inst.eip;
	event.eax = inst.eax;
	event.ebx = inst.ebx;
	event.ecx = inst.ecx;
	event.edx = inst.edx;
	event.esi = inst.esi;
	event.edi = inst.edi;
	event.ebp = inst.ebp;
	event.esp = inst.esp;
	event.ds = inst.s_ds;
	event.es = inst.s_es;
	event.fs = inst.s_fs;
	event.gs = inst.s_gs;
	event.ss = inst.s_ss;
	event.flags = inst.flags;
	event.instruction = inst.dline;
	event.analysis = inst.res;
	agent_trace_events.push_back(event);
}
#endif

void DEBUG_HeavyWriteLogInstruction(void) {
	if (!logHeavy) return;
	logHeavy = false;

	DEBUG_ShowMsg("DEBUG: Creating cpu log LOGCPU_INT_CD.TXT\n");

	ofstream out("LOGCPU_INT_CD.TXT");
	if (!out.is_open()) {
		DEBUG_ShowMsg("DEBUG: Failed.\n");
		return;
	}
	out << hex << noshowbase << setfill('0') << uppercase;
	uint32_t startLog = logCount;
	do {
		// Write Instructions
		TLogInst & inst = logInst[startLog];
		if (inst.l64) {
			out << setw(4) << inst.s_cs << ":" << setw(16) << inst.rip << "  " << inst.dline << "  " << inst.res;
			LongLogRegisters(out,inst.reg);
			out << " DS:"  << setw(4) << inst.s_ds;
		}
		else out << setw(4) << inst.s_cs << ":" << setw(8) << inst.eip << "  "
		    << inst.dline << "  " << inst.res << " EAX:" << setw(8)<< inst.eax
		    << " EBX:" << setw(8) << inst.ebx << " ECX:" << setw(8) << inst.ecx
		    << " EDX:" << setw(8) << inst.edx << " ESI:" << setw(8) << inst.esi
		    << " EDI:" << setw(8) << inst.edi << " EBP:" << setw(8) << inst.ebp
		    << " ESP:" << setw(8) << inst.esp << " DS:"  << setw(4) << inst.s_ds
		    << " ES:"  << setw(4) << inst.s_es<< " FS:"  << setw(4) << inst.s_fs
		    << " GS:"  << setw(4) << inst.s_gs<< " SS:"  << setw(4) << inst.s_ss
		    << " CF:"  << inst.c  << " ZF:"   << inst.z  << " SF:"  << inst.s
		    << " OF:"  << inst.o  << " AF:"   << inst.a  << " PF:"  << inst.p
		    << " IF:"  << inst.i  << endl;

/*		fprintf(f,"%04X:%08X   %s  %s  EAX:%08X EBX:%08X ECX:%08X EDX:%08X ESI:%08X EDI:%08X EBP:%08X ESP:%08X DS:%04X ES:%04X FS:%04X GS:%04X SS:%04X CF:%01X ZF:%01X SF:%01X OF:%01X AF:%01X PF:%01X IF:%01X\n",
			logInst[startLog].s_cs,logInst[startLog].eip,logInst[startLog].dline,logInst[startLog].res,logInst[startLog].eax,logInst[startLog].ebx,logInst[startLog].ecx,logInst[startLog].edx,logInst[startLog].esi,logInst[startLog].edi,logInst[startLog].ebp,logInst[startLog].esp,
		        logInst[startLog].s_ds,logInst[startLog].s_es,logInst[startLog].s_fs,logInst[startLog].s_gs,logInst[startLog].s_ss,
		        logInst[startLog].c,logInst[startLog].z,logInst[startLog].s,logInst[startLog].o,logInst[startLog].a,logInst[startLog].p,logInst[startLog].i);*/
		if (++startLog >= LOGCPUMAX) startLog = 0;
	} while (startLog != logCount);

	out.close();
	DEBUG_ShowMsg("DEBUG: Done.\n");
}

#endif

/* Whether something in the debugger needs every instruction to go through an emulated CPU core
 * (heavy debugging breakpoints and logging, interrupt breakpoints). A CPU core that does not
 * see each instruction (KVM) hands over to the normal core while this is true. */
bool DEBUG_NeedsEmulatedCore(void) {
#if C_HEAVY_DEBUG
	if (!CBreakpoint::BPoints.empty() || cpuLog || logHeavy || zeroProtect) return true;
#if defined(C_DOSBOX_AGENT)
	if (agent_trace_active) return true;
#endif
	return false;
#else
	/* breakpoints are INT3 instructions written into memory, which the KVM core sees */
	return CBreakpoint::HasIntBreakpoints();
#endif
}

#if C_HEAVY_DEBUG
bool DEBUG_HeavyIsBreakpoint(void) {
	if (debug_cleanup) return false;
#if defined(C_DOSBOX_AGENT)
	const bool agent_trace_was_active = agent_trace_active;
    if (agent_trace_active) {
		DEBUG_AgentCaptureTraceEvent();
		if (--agent_trace_remaining == 0) {
			agent_trace_active = false;
			DEBUG_EnableDebugger();
			return true;
		}
	}
#endif
	if (cpuLog) {
		if (cpuLogCounter>0) {
			LogInstruction(SegValue(cs),DebugIP(),cpuLogFile);
			cpuLogCounter--;
		}
		if (cpuLogCounter<=0) {
			cpuLogFile.flush();
			cpuLogFile.close();
			DEBUG_ShowMsg("DEBUG: cpu log LOGCPU.TXT created\n");
			cpuLog = false;
			DEBUG_EnableDebugger();
			return true;
		}
	}
	// LogInstruction
	if (logHeavy
#if defined (C_DOSBOX_AGENT)
        && !agent_trace_was_active
#endif
       ) DEBUG_HeavyLogInstruction();
	if (zeroProtect) {
		static Bitu zero_count = 0;
		uint64_t value = 0;
		if (!DebugRead(DebugLinearIP(),value,4)) {
			if (value == 0) zero_count++;
			else zero_count = 0;
		}
		if (GCC_UNLIKELY(zero_count == 10)) E_Exit("running zeroed code");
	}

	if (skipFirstInstruction) {
		skipFirstInstruction = false;
		return false;
	}
	if (!CBreakpoint::BPoints.empty() && CBreakpoint::CheckBreakpoint(SegValue(cs),DebugIP())) {
		return true;
	}
	return false;
}

/* this is for the BIOS, to stop the log upon BIOS POST. */
void DEBUG_StopLog(void) {
	if (cpuLog) {
        cpuLogCounter = 0;
        cpuLogFile.close();
        DEBUG_ShowMsg("DEBUG: cpu log LOGCPU.TXT stopped\n");
        cpuLog = false;
    }
}

#endif // HEAVY DEBUG


#endif // DEBUG
