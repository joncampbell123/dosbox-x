/*
 *  PC-98 N88-BASIC(86) emulation (internal header)
 *
 *  An emulation of the NEC N-88 BASIC(86) ROM BASIC and of DISK BASIC, written from
 *  the notes in N88-BASIC.md. Guest visible state (program text, variables, the work
 *  area variables programs PEEK and POKE) is kept in guest memory in the ROM's formats,
 *  addressed through the data segment n88.ds (0060h when started from a booter, a DOS
 *  memory block when started by DBXBASIC.COM).
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#ifndef DOSBOX_PC98_N88BASIC_H
#define DOSBOX_PC98_N88BASIC_H

#include <stdint.h>
#include <functional>
#include <string>
#include <vector>

#include "dosbox.h"
#include "mem.h"

namespace n88 {

/* ---- work area offsets (data segment) ---- */
enum : uint16_t {
	W_LINEBUF	= 0x0202,	/* line input buffer */
	W_ROWTAB	= 0x0314,	/* 25 x {word VRAM offset, byte attr mask, byte flags} */
	W_FKEYS		= 0x0378,	/* 10 x 18 bytes: mode, length, 16 chars */
	W_LINES		= 0x042C,	/* screen lines (25/20) */
	W_COLS		= 0x042E,	/* screen columns (80/40) */
	W_WTOP		= 0x0430,	/* scroll window top row */
	W_WBOT		= 0x0432,	/* scroll window bottom row */
	W_BLANK		= 0x0434,	/* blank character */
	W_CSRY		= 0x0436,	/* cursor row */
	W_CSRX		= 0x0438,	/* cursor column */
	W_ATTR		= 0x043A,	/* text attribute */
	W_CONFLAGS	= 0x0448,	/* console flags */
	W_EVENTS	= 0x044A,	/* pending event bits */
	W_FKEYROW	= 0x0484,	/* row of the function key line */
	W_KBRD		= 0x046E,	/* BASIC key buffer read/write/count, ring at 04E0h */
	W_KBWR		= 0x0470,
	W_KBCNT		= 0x0472,
	W_KBRING	= 0x04E0,
	W_EDMODE	= 0x0474,
	W_CLRATTR	= 0x047F,
	W_LIOWORK	= 0x0620,
	W_VSEGBND	= 0x06A2,	/* segment boundary VSEG / array area */
	W_TXTTAB	= 0x06A4,	/* program text start */
	W_TXTEND	= 0x06A6,	/* end of program text (the 0000h word) */
	W_TXTLIM	= 0x06A8,	/* limit for the program text */
	W_STKTOP	= 0x06AA,	/* CPU stack top / control stack bottom limit */
	W_CSTKTOP	= 0x06AC,	/* top of the control stack */
	W_VARBASE	= 0x06AE,	/* VSEG start of the variable regions (0100h) */
	W_VAREND	= 0x06B0,	/* VSEG end of the variable regions */
	W_STRTOP	= 0x06B2,	/* VSEG top of the string heap */
	W_STRBOT	= 0x06B4,	/* VSEG bottom of the string heap */
	W_DEFTYPE	= 0x06B6,	/* 26 bytes default type per letter */
	W_ARRNEXT	= 0x06D0,	/* next free array segment */
	W_TRON		= 0x06D2,
	W_AUTO		= 0x06D3,
	W_INERR		= 0x06D4,
	W_OPTBASE	= 0x06D8,
	W_AUTONEXT	= 0x06DA,
	W_AUTOINC	= 0x06DC,
	W_DOTLINE	= 0x06DE,
	W_EDITLINE	= 0x157A,	/* EDIT mode: the line number last shown */
	W_ERL		= 0x06E0,
	W_ERR		= 0x06E2,
	W_CURLINE	= 0x06E4,	/* current line number, FFFFh = direct mode */
	W_CSTKPTR	= 0x06E6,	/* control stack pointer */
	W_LINEPTR	= 0x06EC,	/* pointer to the current line */
	W_CONTLINE	= 0x06F2,
	W_ONERROR	= 0x0700,
	W_ERRLINE	= 0x0762,	/* HELP key: line of the last error or break (W_KBUF: the input line) */
	W_ERRPOS	= 0x0764,	/* HELP key: text position of the error in that line */
	W_TRAPS		= 0x0702,
	W_RNDSEED	= 0x0746,
	W_RNDLAST	= 0x074C,
	W_DEFSEG	= 0x0750,
	W_DATALINE	= 0x0756,
	W_DATAPTR	= 0x0758,
	W_DISKSEG	= 0x1400,	/* DISK BASIC module segment (0 = none) */
	W_MEMTOP	= 0x1402,	/* physical memory top (paragraphs) */
	W_BASTOP	= 0x1404,	/* BASIC memory top (paragraphs) */
	W_LBUFPTR	= 0x1406,
	W_KBUFPTR	= 0x1408,
	W_VSEG		= 0x1410,	/* variable/string segment */
	W_TVRAM		= 0x1412,	/* A000h */
	W_USRTAB	= 0x14AE,	/* DEF USR0-9 {offset, segment} */
	W_TMPSTR	= 0x1580,	/* temporary string area start (VSEG) */
	W_VSEGEND	= 0x1582,	/* end of VSEG usable */
	W_PRINTDEV	= 0x1840,
	W_CONSTART	= 0x15A8,	/* CONSOLE start as given */
	W_CONEND	= 0x15AA,
	W_KBUF		= 0x1B00,	/* crunched direct mode line */
	W_TEXT		= 0x1D00	/* program text start */
};

/* value types as the ROM numbers them */
enum : uint8_t { T_INT = 2, T_STR = 3, T_SNG = 4, T_DBL = 8 };

/* error codes */
enum : uint8_t {
	E_NEXT_WO_FOR = 1, E_SYNTAX = 2, E_RETURN_WO_GOSUB = 3, E_OUT_OF_DATA = 4, E_ILLFUNC = 5,
	E_OVERFLOW = 6, E_OUT_OF_MEMORY = 7, E_UNDEF_LINE = 8, E_SUBSCRIPT = 9, E_DUPDEF = 10,
	E_DIV0 = 11, E_ILLDIRECT = 12, E_TYPE = 13, E_OUT_OF_STRSPACE = 14, E_STRLONG = 15,
	E_STRCOMPLEX = 16, E_CANTCONT = 17, E_UNDEF_FN = 18, E_NO_RESUME = 19, E_RESUME_WO_ERR = 20,
	E_MISSING_OP = 22, E_LINEBUF = 23, E_FOR_WO_NEXT = 26, E_WHILE_WO_WEND = 29,
	E_WEND_WO_WHILE = 30, E_DUPLABEL = 31, E_UNDEF_LABEL = 32, E_FEATURE = 33,
	E_BAD_FILENUM = 52, E_FILE_NOT_FOUND = 53, E_FILE_OPEN = 54, E_INPUT_PAST_END = 55,
	E_BAD_FILENAME = 56, E_DIRECT_IN_FILE = 57, E_FILE_NOT_OPEN = 60, E_WRITE_PROTECT = 61,
	E_DISK_OFFLINE = 62, E_DISK_IO = 64, E_FILE_EXISTS = 65, E_DISK_FULL = 68,
	E_BAD_FAT = 69, E_BAD_DRIVE = 70, E_BAD_TRACK = 71, E_RENAME_ACROSS = 73
};

/* An error raised by BASIC code: unwinds to the interpreter's error handling */
struct BasicError {
	uint8_t code;
	explicit BasicError(uint8_t c) : code(c) {}
};

/* Ends the emulation (DBXBASIC: back to DOS) */
struct BasicExit {};

/* ---- numbers (pc98_n88basic_num.cpp) ---- */

/* A numeric or string value. Singles and doubles are kept as host long doubles that
 * hold exactly the value of the MBF number; ints as int16. */
struct Value {
	uint8_t		type = T_INT;
	int16_t		i = 0;
	long double	f = 0;
	std::string	s;

	static Value Int(int16_t v) { Value r; r.type = T_INT; r.i = v; return r; }
	static Value Sng(long double v);	/* rounds to single precision */
	static Value Dbl(long double v);	/* rounds to double precision */
	static Value Str(const std::string &v) { Value r; r.type = T_STR; r.s = v; return r; }
	bool is_str() const { return type == T_STR; }
	long double num() const { return type == T_INT ? (long double)i : f; }
};

/* Round to MBF precision. Sets the overflow flag (and returns +-max) when out of range. */
long double round_sng(long double v,bool &ovf);
long double round_dbl(long double v,bool &ovf);
extern const long double MBF_SNG_MAX,MBF_DBL_MAX;

void mbf_put_sng(uint8_t *p,long double v);
void mbf_put_dbl(uint8_t *p,long double v);
long double mbf_get_sng(const uint8_t *p);
long double mbf_get_dbl(const uint8_t *p);

/* number -> text as PRINT shows it (first char ' ' or '-'), no trailing space */
std::string num_to_text(const Value &v);
/* number -> text for LIST (adds the type suffix the cruncher needs) */
std::string num_to_list(const Value &v);
/* Parse a number at s (as the ROM number parser: spaces skipped inside, & forms not
 * handled here). Returns the number of characters used, 0 if none. ovf set on
 * integer suffix overflow. */
size_t parse_number(const char *s,Value &out,bool &ovf);
/* Convert between numeric types; ints out of range raise Overflow */
Value to_type(const Value &v,uint8_t type);
int16_t cint(long double v);	/* round half away from zero, Overflow if out of range */

/* ---- console (pc98_n88basic_con.cpp) ---- */

void con_init(bool cold);
void con_reset_window(void);
void con_out(const std::string &s);	/* bytes through the INT 89h-like output */
void con_putc(uint8_t c);
void con_newline_if_needed(void);
void con_cls(void);
void con_draw_fkeys(void);
void con_set_cursor_hw(void);
/* read a line with the screen editor. field = INPUT style (read from the start column).
 * Returns false when cancelled by STOP/Ctrl+C. */
bool con_input_line(std::string &line,bool field);
/* EDIT mode (DISK BASIC): with con_edit_keys set, CLR and the ROLL keys end the input with
 * false and their code (0Ch, F8h, F9h) in con_edit_key */
extern bool con_edit_keys;
extern uint8_t con_edit_key;
/* direct-mode input: the HELP key always gives the HELP event, which ends the input like
 * RETURN with con_edit_key = 01h */
extern bool con_help_keys;
/* KINPUT (INT 97h): hex JIS-code entry is on for the whole input and the FA key cannot switch it off */
extern bool con_kinput;
void con_roll(bool up);
void con_scroll_rows(bool up,unsigned int n);
uint16_t con_cell(unsigned int row,unsigned int col);
uint8_t con_rowflags(unsigned int row);
/* keyboard */
void kb_pump(void);
bool kb_get(uint8_t &c);	/* next byte of the BASIC key buffer, false if empty */
uint8_t kb_wait(void);		/* wait for a key (runs the emulation meanwhile) */
void kb_flush(void);
bool break_pending(void);	/* STOP/Ctrl+C seen (clears it) */
void idle(void);		/* let the emulated machine run for a moment */
void beep(void);
extern unsigned int con_scrolls;	/* counts scrolls (for the time charged to output) */

/* ---- interpreter state shared by the modules ---- */

struct State {
	uint16_t	ds = 0x60;		/* BASIC data segment */
	bool		booter = false;		/* entered from a booter at E800 */
	bool		dos = false;		/* DBXBASIC.COM under DOS */
	bool		disk = false;		/* DISK BASIC present */
	uint8_t		bootdrive = 0;		/* DISK BASIC boot drive (0-3) */
	uint16_t	dosblock = 0;		/* DOS memory block (DBXBASIC) */
};
extern State st;

static inline PhysPt dsa(uint16_t off) { return ((PhysPt)st.ds << 4) + off; }
static inline uint8_t rb(uint16_t off) { return mem_readb(dsa(off)); }
static inline uint16_t rw(uint16_t off) { return mem_readw(dsa(off)); }
static inline void wb(uint16_t off,uint8_t v) { mem_writeb(dsa(off),v); }
static inline void ww(uint16_t off,uint16_t v) { mem_writew(dsa(off),v); }
static inline PhysPt vsa(uint16_t off) { return ((PhysPt)rw(W_VSEG) << 4) + off; }

/* ---- file systems (pc98_n88basic_disk.cpp) ---- */

/* a whole file: N88 attribute (80h tokenised program, 20h protected, 01h BSAVE, 10h write
 * protected, 00h ASCII) and contents (whole sectors on N88 disks) */
struct FileData {
	uint8_t			attr = 0;
	std::vector<uint8_t>	data;
};

struct DirItem {
	std::string	name;		/* "name.ext" without padding */
	uint8_t		raw[9];
	uint8_t		attr = 0;
	unsigned int	sectors = 0;	/* sectors used, from the FAT chain */
	unsigned int	spc = 1;	/* sectors per cluster of the drive */
};

bool fs_available(void);
bool fs_load(const std::string &spec,FileData &out);	/* false: not found */
void fs_save(const std::string &spec,const FileData &f);
void fs_kill(const std::string &spec);
void fs_rename(const std::string &from,const std::string &to);
void fs_list(int drive,std::vector<DirItem> &out,unsigned int &free_clusters);
int fs_drives(void);
bool fs_sectors_available(void);	/* DSKI$/DSKO$: DISK BASIC only */
unsigned int fs_module_setup(unsigned int files);	/* DISK BASIC tables in front of the text */
void fs_sector_drive(int drive);
void fs_sector_io(int drive,unsigned int surface,unsigned int track,unsigned int sector,uint8_t data[256],bool write);
bool disk_id_sector(uint8_t data[256]);	/* the boot drive's ID sector (DISK BASIC) */

/* ---- the sound board ROM's BASIC extension (pc98_n88basic_snd.cpp) ---- */

/* "=name;" in MML: the value of the simple variable (type 0 = by its first letter) */
typedef std::function<bool(const std::string &name,uint8_t type,Value &out)> MmlVarLookup;

extern bool snd_error_raised;		/* the last BasicError came from the extension */
bool snd_installed(void);
bool snd_allocated(void);
void snd_install(void);			/* the option ROM scan found the sound BIOS */
void snd_shutdown(void);
void snd_check_allocated(void);
void snd_play_alloc(const std::vector<int> &args);
void snd_play_switch(int what);		/* PLAY ON (0) / OFF (1) / STOP (2) */
void snd_play_mode(int k);		/* PLAY #k */
void snd_play_begin(const MmlVarLookup &lookup);
void snd_play_arg(unsigned int ch,const std::string &mml);
void snd_play_finish(void (*poll)(void));
unsigned int snd_queued(int n);		/* STATUS PLAY(n): 1-6 channel, 0 largest, < 0 smallest */
void snd_on_play(int n,int m,uint16_t line,bool off);
uint16_t snd_statement_start(bool direct);	/* ON PLAY handler line to call, or 0 */
void snd_engaged(void);
void snd_error_hook(void);
void snd_own_error(void);
const char *snd_error_message(uint8_t code);
void snd_clear(void);
void snd_end(void);
void snd_run(void);
void snd_stop_stmt(void);
void snd_cont(void);
void snd_after_kb_pump(void);
void snd_break(void);			/* the STOP key ended a waiting PLAY */
void snd_voice_array(unsigned int n,uint16_t seg);
void snd_voice_copy(unsigned int n,uint16_t seg);
void snd_voice_lfo(unsigned int ch,unsigned int k,int v);
void snd_voice_reg(uint8_t r,uint8_t v);
void snd_voice_init(void);

/* interpreter entry (pc98_n88basic.cpp) */
void run(const std::string &program);	/* program: ASCII program to load and RUN, or empty */

}

#endif
