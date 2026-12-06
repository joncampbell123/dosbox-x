/*
 *  PC-98 N88-BASIC(86) emulation: interpreter
 *
 *  Program text, variables, arrays, strings and the control stack are kept in guest memory
 *  in the formats of the ROM BASIC (N88-BASIC.md, Appendix A):
 *
 *  - program text in the data segment from [06A4h], lines {word length, word number,
 *    tokens, 00h}, 0000h at the end;
 *  - variables in the segment [1410h] ("VSEG"): header, label/variable/array regions from
 *    0100h up, string heap growing down from [06B2h];
 *  - array data in their own paragraph-aligned segments from [06A2h] up;
 *  - FOR/GOSUB/WHILE frames on the control stack growing down from [06ACh].
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pc98_n88basic.h"
#include "callback.h"
#include "regs.h"
#include "inout.h"
#include "pic.h"
#include "cpu.h"
#include "logging.h"

namespace n88 {

State st;

/* ------------------------------------------------------------------------------------- */
/* keywords                                                                              */

struct Keyword {
	uint8_t token;		/* < 80h: function (stored as FFh, token|80h) */
	uint8_t flags;		/* 80h must be delimited, 90h line number follows, A0h DATA, D0h ELSE */
	const char *text;
};

/* grouped by first letter, longest first, so the longest keyword matches */
static const Keyword keywords[] = {
	{ 0x4C,0x00,"AKCNV$" }, { 0x4D,0x00,"KACNV$" }, { 0x13,0x00,"ATTR$" }, { 0x80,0x90,"AUTO" }, { 0xF8,0x80,"AND" },
	{ 0x10,0x80,"ABS" }, { 0x12,0x80,"ASC" }, { 0x11,0x80,"ATN" },
	{ 0x82,0x80,"BLOAD" }, { 0x81,0x80,"BSAVE" }, { 0x83,0x80,"BEEP" },
	{ 0x84,0x80,"CONSOLE" }, { 0x8A,0x80,"COMMON" }, { 0x8D,0x80,"CIRCLE" }, { 0x14,0x80,"CSRLIN" },
	{ 0x86,0x80,"CLOSE" }, { 0x88,0x80,"CLEAR" }, { 0x8B,0x80,"CHAIN" }, { 0x8E,0x80,"COLOR" },
	{ 0x1C,0x00,"CHR$" }, { 0x17,0x80,"CDBL" }, { 0x15,0x80,"CINT" }, { 0x16,0x80,"CSNG" },
	{ 0x89,0x80,"CALL" }, { 0x87,0x80,"CONT" }, { 0x85,0x80,"COPY" }, { 0x8F,0x80,"CLS" },
	{ 0x8C,0x80,"COM" }, { 0xE8,0x80,"CMD" }, { 0x1B,0x80,"COS" }, { 0x1A,0x80,"CVD" },
	{ 0x18,0x80,"CVI" }, { 0x19,0x80,"CVS" },
	{ 0x96,0x80,"DEFDBL" }, { 0x94,0x80,"DEFINT" }, { 0x95,0x80,"DEFSNG" }, { 0x93,0x80,"DEFSTR" },
	{ 0x90,0x90,"DELETE" }, { 0x00,0x00,"DATE$" }, { 0x97,0x00,"DSKO$" }, { 0x41,0x00,"DSKI$" },
	{ 0x1D,0x80,"DSKF" }, { 0x91,0xA0,"DATA" }, { 0xA2,0x80,"DRAW" }, { 0x98,0x80,"DEF" },
	{ 0x92,0x80,"DIM" },
	{ 0x9B,0x80,"ERASE" }, { 0x9D,0x80,"ERROR" }, { 0x99,0xD0,"ELSE" }, { 0x9C,0x90,"EDIT" },
	{ 0xFB,0x80,"EQV" }, { 0x9A,0x80,"END" }, { 0x21,0x80,"EOF" }, { 0x1E,0x90,"ERL" },
	{ 0x1F,0x80,"ERR" }, { 0x20,0x80,"EXP" },
	{ 0x9F,0x80,"FIELD" }, { 0xA0,0x80,"FILES" }, { 0x23,0x80,"FPOS" }, { 0x42,0x80,"FRE" },
	{ 0x22,0x80,"FIX" }, { 0x9E,0x80,"FOR" }, { 0xA1,0x00,"FN" },
	{ 0xA3,0x90,"GO TO" }, { 0xA4,0x90,"GOSUB" }, { 0xA3,0x90,"GOTO" }, { 0xA5,0x80,"GET" },
	{ 0x24,0x00,"HEX$" }, { 0xA6,0x80,"HELP" },
	{ 0x44,0x00,"INPUT$" }, { 0x28,0x00,"INKEY$" }, { 0xE9,0x80,"IRESET" }, { 0x25,0x80,"INSTR" },
	{ 0xA7,0x80,"INPUT" }, { 0x4E,0x80,"IEEE" }, { 0xEA,0x80,"ISET" }, { 0xFC,0x80,"IMP" },
	{ 0x27,0x80,"INP" }, { 0x26,0x80,"INT" }, { 0xA8,0x80,"IF" },
	{ 0x45,0x00,"JIS$" },
	{ 0x4B,0x80,"KINSTR" }, { 0xE6,0x80,"KINPUT" }, { 0xEE,0x80,"KPLOAD" }, { 0x4A,0x00,"KEXT$" },
	{ 0xAB,0x80,"KANJI" }, { 0x49,0x00,"KMID$" }, { 0x47,0x80,"KTYPE" }, { 0x46,0x00,"KNJ$" },
	{ 0x48,0x80,"KLEN" }, { 0xAA,0x80,"KILL" }, { 0xA9,0x80,"KEY" },
	{ 0xB3,0x80,"LFILES" }, { 0xAC,0x80,"LOCATE" }, { 0xAD,0x80,"LPRINT" }, { 0xAE,0x90,"LLIST" },
	{ 0x2D,0x00,"LEFT$" }, { 0xB0,0x80,"LINE" }, { 0xB3,0x80,"LFILES" }, { 0xE3,0x90,"LIST" },
	{ 0xB1,0x80,"LOAD" }, { 0x29,0x80,"LPOS" }, { 0xB2,0x80,"LSET" }, { 0x2C,0x80,"LEN" },
	{ 0xAF,0x80,"LET" }, { 0x2B,0x80,"LOC" }, { 0x2E,0x80,"LOF" }, { 0x2A,0x80,"LOG" },
	{ 0xAD,0x00,"L?" },
	{ 0xB5,0x80,"MERGE" }, { 0xB4,0x80,"MOTOR" }, { 0x01,0x00,"MID$" }, { 0x2F,0x00,"MKI$" },
	{ 0x30,0x00,"MKS$" }, { 0x31,0x00,"MKD$" }, { 0x32,0x80,"MAP" }, { 0xFD,0x80,"MOD" },
	{ 0xB6,0x80,"MON" },
	{ 0xB7,0x80,"NEXT" }, { 0xB8,0x80,"NAME" }, { 0xB9,0x80,"NEW" }, { 0xBA,0x80,"NOT" },
	{ 0xBE,0x80,"OPTION" }, { 0x33,0x00,"OCT$" }, { 0xBB,0x80,"OPEN" }, { 0xBF,0x80,"OFF" },
	{ 0xBC,0x80,"OUT" }, { 0xBD,0x80,"ON" }, { 0xF9,0x80,"OR" },
	{ 0xC4,0x80,"PRESET" }, { 0xC0,0x80,"PRINT" }, { 0x02,0x80,"POINT" }, { 0xC5,0x80,"PAINT" },
	{ 0xEB,0x80,"POLL" }, { 0xC2,0x80,"POKE" }, { 0x35,0x80,"PEEK" }, { 0xC3,0x80,"PSET" },
	{ 0x03,0x80,"PEN" }, { 0x34,0x80,"POS" }, { 0xC1,0x80,"PUT" },
	{ 0xCE,0x80,"RANDOMIZE" }, { 0xC9,0x90,"RESTORE" }, { 0x36,0x00,"RIGHT$" }, { 0xC6,0x90,"RETURN" },
	{ 0xCB,0x90,"RESUME" }, { 0xCD,0x90,"RENUM" }, { 0xEC,0x80,"RBYTE" }, { 0xCC,0x80,"RSET" },
	{ 0xC7,0x80,"READ" }, { 0xCF,0x80,"ROLL" }, { 0x37,0x80,"RND" }, { 0xC8,0x90,"RUN" },
	{ 0xFF,0x80,"REM" },
	{ 0x3D,0x00,"STRING$" }, { 0x3E,0x00,"SPACE$" }, { 0x38,0x80,"SEARCH" }, { 0xD0,0x80,"SCREEN" },
	{ 0x4F,0x80,"STATUS" }, { 0x3C,0x00,"STR$" }, { 0xD3,0x80,"SAVE" }, { 0xD5,0x80,"STEP" },
	{ 0xD1,0x80,"STOP" }, { 0xD2,0x80,"SWAP" }, { 0xE4,0x80,"SEG" }, { 0xE5,0x80,"SET" },
	{ 0x39,0x80,"SGN" }, { 0x3B,0x80,"SIN" }, { 0xD4,0x80,"SPC" }, { 0x3A,0x80,"SQR" },
	{ 0xE7,0x80,"SRQ" },
	{ 0xD8,0x80,"TROFF" }, { 0x04,0x00,"TIME$" }, { 0xD6,0x90,"THEN" }, { 0xDB,0x80,"TERM" },
	{ 0xD7,0x80,"TRON" }, { 0xD9,0x80,"TAB" }, { 0x3F,0x80,"TAN" }, { 0xDA,0x80,"TO" },
	{ 0xDC,0x80,"USING" }, { 0xDD,0x00,"USR" },
	{ 0x43,0x80,"VARPTR" }, { 0x05,0x80,"VIEW" }, { 0x40,0x80,"VAL" },
	{ 0x06,0x80,"WINDOW" }, { 0xE2,0x80,"WRITE" }, { 0xED,0x80,"WBYTE" }, { 0xE0,0x80,"WHILE" },
	{ 0xDE,0x80,"WIDTH" }, { 0xE1,0x80,"WEND" }, { 0xDF,0x80,"WAIT" },
	{ 0xFA,0x80,"XOR" }
};

static const struct { uint8_t token; char c; } operators[] = {
	{ 0xF3,'+' }, { 0xF4,'-' }, { 0xF5,'*' }, { 0xF6,'/' }, { 0xF7,'^' }, { 0xFE,'\\' },
	{ 0xF0,'>' }, { 0xF1,'=' }, { 0xF2,'<' }
};

/* printer and cassette work area */
enum : uint16_t {
	W_LWIDTH = 0x153A,	/* WIDTH LPRINT, FFh = no CR LF */
	W_LWIDTH2 = 0x153C,
	W_LPOS = 0x1542,	/* LPOS */
	W_MOTOR = 0x1546,	/* cassette motor on */
	W_LPTBUF = 0x1602	/* the byte being sent */
};

/* tokens */
enum : uint8_t {
	TK_AUTO = 0x80, TK_BEEP = 0x83, TK_CONSOLE = 0x84, TK_CLOSE = 0x86, TK_CONT = 0x87,
	TK_CLEAR = 0x88, TK_CALL = 0x89, TK_COLOR = 0x8E, TK_CLS = 0x8F, TK_DELETE = 0x90,
	TK_DATA = 0x91, TK_DIM = 0x92, TK_DEFSTR = 0x93, TK_DEFINT = 0x94, TK_DEFSNG = 0x95,
	TK_DEFDBL = 0x96, TK_DEF = 0x98, TK_ELSE = 0x99, TK_END = 0x9A, TK_ERASE = 0x9B,
	TK_EDIT = 0x9C, TK_ERROR = 0x9D, TK_FOR = 0x9E, TK_FN = 0xA1, TK_GOTO = 0xA3, TK_GOSUB = 0xA4,
	TK_INPUT = 0xA7, TK_IF = 0xA8, TK_KEY = 0xA9, TK_LOCATE = 0xAC, TK_LPRINT = 0xAD,
	TK_LLIST = 0xAE, TK_LET = 0xAF, TK_LINE = 0xB0, TK_NEXT = 0xB7, TK_NEW = 0xB9, TK_NOT = 0xBA,
	TK_OUT = 0xBC, TK_ON = 0xBD, TK_OPTION = 0xBE, TK_OFF = 0xBF, TK_PRINT = 0xC0, TK_POKE = 0xC2,
	TK_RETURN = 0xC6, TK_READ = 0xC7, TK_RUN = 0xC8, TK_RESTORE = 0xC9, TK_RESUME = 0xCB,
	TK_RENUM = 0xCD, TK_RANDOMIZE = 0xCE, TK_STOP = 0xD1, TK_SWAP = 0xD2, TK_SPC = 0xD4,
	TK_STEP = 0xD5, TK_THEN = 0xD6, TK_TRON = 0xD7, TK_TROFF = 0xD8, TK_TAB = 0xD9, TK_TO = 0xDA,
	TK_USING = 0xDC, TK_USR = 0xDD, TK_WIDTH = 0xDE, TK_WAIT = 0xDF, TK_WHILE = 0xE0,
	TK_WEND = 0xE1, TK_LIST = 0xE3, TK_SEG = 0xE4, TK_REM = 0xFF,
	TK_SCREEN = 0xD0, TK_PSET_T = 0xC3, TK_PRESET_T = 0xC4, TK_CIRCLE = 0x8D, TK_PAINT = 0xC5,
	TK_ROLL = 0xCF, TK_GET = 0xA5, TK_PUT = 0xC1,
	TK_LOAD = 0xB1, TK_SAVE = 0xD3, TK_MERGE = 0xB5, TK_CHAIN = 0x8B, TK_COMMON = 0x8A,
	TK_BLOAD = 0x82, TK_BSAVE = 0x81, TK_KILL = 0xAA, TK_NAME = 0xB8, TK_FILES = 0xA0,
	TK_OPEN = 0xBB, TK_FIELD = 0x9F, TK_LSET = 0xB2, TK_RSET = 0xCC, TK_WRITE = 0xE2,
	TK_HELP = 0xA6, TK_COM = 0x8C, TK_DSKO = 0x97, TK_LFILES = 0xB3, TK_COPY = 0x85, TK_MON = 0xB6,
	TK_MOTOR = 0xB4, TK_TERM = 0xDB, TK_KINPUT = 0xE6,
	OP_GT = 0xF0, OP_EQ = 0xF1, OP_LT = 0xF2, OP_ADD = 0xF3, OP_SUB = 0xF4, OP_MUL = 0xF5,
	OP_DIV = 0xF6, OP_POW = 0xF7, OP_AND = 0xF8, OP_OR = 0xF9, OP_XOR = 0xFA, OP_EQV = 0xFB,
	OP_IMP = 0xFC, OP_MOD = 0xFD, OP_IDIV = 0xFE
};

/* function numbers (FFh, 80h + n) */
enum : uint8_t {
	FN_DATE = 0x00, FN_MID = 0x01, FN_POINT = 0x02, FN_TIME = 0x04, FN_VIEW = 0x05, FN_WINDOW = 0x06, FN_ABS = 0x10, FN_ATN = 0x11,
	FN_ASC = 0x12, FN_CSRLIN = 0x14, FN_CINT = 0x15, FN_CSNG = 0x16, FN_CDBL = 0x17, FN_CVI = 0x18,
	FN_CVS = 0x19, FN_CVD = 0x1A, FN_COS = 0x1B, FN_CHR = 0x1C, FN_ERL = 0x1E, FN_ERR = 0x1F,
	FN_EXP = 0x20, FN_FIX = 0x22, FN_HEX = 0x24, FN_INSTR = 0x25, FN_INT = 0x26, FN_INP = 0x27,
	FN_INKEY = 0x28, FN_LOG = 0x2A, FN_LEN = 0x2C, FN_LEFT = 0x2D, FN_MKI = 0x2F, FN_MKS = 0x30,
	FN_MKD = 0x31, FN_OCT = 0x33, FN_POS = 0x34, FN_LPOS = 0x29, FN_PEEK = 0x35, FN_RIGHT = 0x36, FN_RND = 0x37,
	FN_SGN = 0x39, FN_SQR = 0x3A, FN_SIN = 0x3B, FN_STR = 0x3C, FN_STRING = 0x3D, FN_SPACE = 0x3E,
	FN_TAN = 0x3F, FN_VAL = 0x40, FN_FRE = 0x42, FN_VARPTR = 0x43, FN_INPUTS = 0x44,
	FN_EOF = 0x21, FN_LOF = 0x2E, FN_LOC = 0x2B, FN_DSKF = 0x1D, FN_PEN = 0x03, FN_DSKI = 0x41,
	FN_FPOS = 0x23, FN_MAP = 0x32
};

static const Keyword *find_token(uint8_t token,bool function) {
	for (const Keyword &k : keywords) {
		if (function ? (k.token < 0x80 && k.token == token) : (k.token >= 0x80 && k.token == token))
			return &k;
	}
	return NULL;
}

static const char *error_message(uint8_t code) {
	switch (code) {
		case 1: return "NEXT without FOR";
		case 2: return "Syntax error";
		case 3: return "RETURN without GOSUB";
		case 4: return "Out of DATA";
		case 5: return "Illegal function call";
		case 6: return "Overflow";
		case 7: return "Out of memory";
		case 8: return "Undefined line number";
		case 9: return "Subscript out of range";
		case 10: return "Duplicate Definition";
		case 11: return "Division by Zero";
		case 12: return "Illegal direct";
		case 13: return "Type mismatch";
		case 14: return "Out of string space";
		case 15: return "String too long";
		case 16: return "String formula too complex";
		case 17: return "Can't Continue";
		case 18: return "Undefined user function";
		case 19: return "No RESUME";
		case 20: return "RESUME without error";
		case 22: return "Missing operand";
		case 23: return "Line buffer overflow";
		case 26: return "FOR without NEXT";
		case 27: return "Tape read error";
		case 29: return "WHILE without WEND";
		case 30: return "WEND without WHILE";
		case 31: return "Duplicate label";
		case 32: return "Undefined label";
		case 33: return "Feature not available";
		case 50: return "FIELD overflow";
		case 51: return "Internal error";
		case 52: return "Bad file number";
		case 53: return "File not found";
		case 54: return "File already open";
		case 55: return "Input past end";
		case 56: return "Bad file name";
		case 57: return "Direct statement in file";
		case 58: return "Sequential after PUT";
		case 59: return "Sequential I/O only";
		case 60: return "File not open";
		case 61: return "File write protected";
		case 62: return "Disk offline";
		case 64: return "Disk I/O error";
		case 65: return "File already exists";
		case 68: return "Disk full";
		case 69: return "Bad allocation table";
		case 70: return "Bad drive number";
		case 71: return "Bad track/sector";
		case 72: return "Deleted record";
		case 73: return "Rename across disks";
		case 74: return "Illegal operation";
		default: return "Unprintable error";
	}
}

/* ------------------------------------------------------------------------------------- */
/* interpreter state                                                                     */

static uint16_t tp = 0;			/* text pointer (data segment offset) */
static uint16_t stmt_start = 0;		/* start of the current statement */
static uint16_t stmt_cstk = 0;		/* control stack pointer at statement start */
static bool running = false;		/* executing program lines (not direct mode) */
static bool cont_ok = false;
static uint16_t cont_line = 0,cont_tp = 0,cont_cstk = 0;
static uint16_t err_line = 0,err_stmt = 0,err_cstk = 0;	/* for RESUME */
static double cost_pending = 0;		/* emulated time owed by executed statements, in instructions */
static uint16_t delay_seg = 0,delay_off = 0;
static uint16_t int06_cb_seg = 0,int06_cb_off = 0;
static RealPt old_int06 = 0;

/* go to another place in the program: unwinds the C++ statement handler */
struct Jump {};

static inline bool is_space(uint8_t b) { return b >= 0x01 && b <= 0x0A; }
static inline bool is_letter(uint8_t b) { return b >= 'A' && b <= 'Z'; }

static void skip_spaces(void) { while (is_space(rb(tp))) tp++; }
static uint16_t last_tok = 0;	/* the last token looked at (the HELP key's error position) */
static uint8_t peek(void) { skip_spaces(); last_tok = tp; return rb(tp); }
static uint8_t getb(void) { skip_spaces(); last_tok = tp; return rb(tp++); }
static bool at_end(void) { const uint8_t b = peek(); return b == 0x00 || b == ':'; }
static void expect(uint8_t b) { if (getb() != b) throw BasicError(E_SYNTAX); }
static bool accept(uint8_t b) { if (peek() == b) { tp++; return true; } return false; }
static void end_of_statement(void) { if (!at_end()) throw BasicError(E_SYNTAX); }

/* ------------------------------------------------------------------------------------- */
/* program text                                                                          */

static uint16_t line_len(uint16_t p) { return rw(p); }
static uint16_t line_num(uint16_t p) { return rw((uint16_t)(p + 2)); }
static uint16_t first_line(void) { return rw(W_TXTTAB); }

/* the line with number n, or the first line after it (exact = false) */
static uint16_t find_line(uint16_t n,bool &exact) {
	uint16_t p = first_line();
	while (line_len(p) != 0) {
		if (line_num(p) >= n) { exact = (line_num(p) == n); return p; }
		p = (uint16_t)(p + line_len(p));
	}
	exact = false;
	return p;
}

static uint16_t line_ptr_for(uint16_t n) {
	bool exact;
	const uint16_t p = find_line(n,exact);
	if (!exact) throw BasicError(E_UNDEF_LINE);
	return p;
}

static void text_move(uint16_t dst,uint16_t src,uint16_t n) {
	if (dst < src) for (uint16_t i=0;i < n;i++) wb((uint16_t)(dst + i),rb((uint16_t)(src + i)));
	else for (uint16_t i=n;i > 0;i--) wb((uint16_t)(dst + i - 1),rb((uint16_t)(src + i - 1)));
}

static void clear_vars(void);
static void field0_forget(void);

/* insert, replace or delete (empty tokens) line n */
static void store_line(uint16_t n,const std::vector<uint8_t> &tokens) {
	bool exact;
	const uint16_t p = find_line(n,exact);
	const uint16_t end = rw(W_TXTEND);
	if (exact) {
		const uint16_t len = line_len(p);
		text_move(p,(uint16_t)(p + len),(uint16_t)(end + 2 - (p + len)));
		ww(W_TXTEND,(uint16_t)(end - len));
	}
	else if (tokens.empty()) throw BasicError(E_UNDEF_LINE);
	if (!tokens.empty()) {
		const uint16_t len = (uint16_t)(tokens.size() + 5);
		const uint16_t e = rw(W_TXTEND);
		if ((uint32_t)e + len + 2 >= rw(W_TXTLIM)) throw BasicError(E_OUT_OF_MEMORY);
		text_move((uint16_t)(p + len),p,(uint16_t)(e + 2 - p));
		ww(p,len);
		ww((uint16_t)(p + 2),n);
		for (size_t i=0;i < tokens.size();i++) wb((uint16_t)(p + 4 + i),tokens[i]);
		wb((uint16_t)(p + 4 + tokens.size()),0x00);
		ww(W_TXTEND,(uint16_t)(e + len));
	}
}

/* ------------------------------------------------------------------------------------- */
/* cruncher                                                                              */

static bool ident_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.'; }

static void put_word(std::vector<uint8_t> &o,uint16_t w) { o.push_back((uint8_t)w); o.push_back((uint8_t)(w >> 8)); }

static void put_number(std::vector<uint8_t> &o,const Value &v) {
	uint8_t m[8];
	if (v.type == T_INT) {
		if (v.i >= 0 && v.i <= 9) o.push_back((uint8_t)(0x10 + v.i));
		else if (v.i >= 10 && v.i <= 255) { o.push_back(0x0F); o.push_back((uint8_t)v.i); }
		else { o.push_back(0x1C); put_word(o,(uint16_t)v.i); }
	}
	else if (v.type == T_SNG) {
		mbf_put_sng(m,v.f);
		o.push_back(0x1D);
		for (int i=0;i < 4;i++) o.push_back(m[i]);
	}
	else {
		mbf_put_dbl(m,v.f);
		o.push_back(0x1F);
		for (int i=0;i < 8;i++) o.push_back(m[i]);
	}
}

static void put_spaces(std::vector<uint8_t> &o,unsigned int n) {
	while (n > 0) { const unsigned int k = n > 9 ? 9 : n; o.push_back((uint8_t)k); n -= k; }
}

/* The body of a string constant ends at 00h or 22h. After ESC K the bytes go in pairs up to and
 * including the pair ESC H, and no pair ends the string: kanji bytes may be 22h (anotgen "an4"
 * line 2500) and kanji-mode pairs 00h xx are one-byte characters (gamepack1 menu line 1430).
 * As the ROM's string scanner (E800:2210), which gives up after 256 bytes. */
static size_t raw_str_body_end(const std::string &t,size_t i) {
	while (i < t.size()) {
		const uint8_t c = (uint8_t)t[i];
		if (c == 0x00 || c == '"') break;
		i++;
		if (c != 0x1B || i >= t.size() || t[i] != 'K') continue;
		for (i++;i + 1 < t.size();) {
			const bool esc_h = t[i] == 0x1B && t[i + 1] == 'H';
			i += 2;
			if (esc_h) break;
		}
		if (i + 1 == t.size()) i++;
	}
	return i;
}

static uint16_t str_body_end(uint16_t p,uint16_t end = 0xFFFF) {
	if ((uint32_t)p + 0x100 < end) end = (uint16_t)(p + 0x100);	/* the ROM stops at 256 bytes */
	while (p < end) {
		const uint8_t c = rb(p);
		if (c == 0x00 || c == '"') break;
		p++;
		if (c != 0x1B || p >= end || rb(p) != 'K') continue;
		for (p++;(uint32_t)p + 1 < end;) {
			const bool esc_h = rb(p) == 0x1B && rb((uint16_t)(p + 1)) == 'H';
			p += 2;
			if (esc_h) break;
		}
		if ((uint32_t)p + 1 == end) p++;
	}
	return p;
}

/* raw: the line as typed; returns the tokens (without link and line number) */
static std::vector<uint8_t> crunch(const std::string &raw) {
	std::string up = raw;
	for (char &c : up) if (c >= 'a' && c <= 'z') c = (char)(c - 32);
	std::vector<uint8_t> o;
	int state = 0;	/* 0 normal, 2 line number expected, 4 DATA */
	size_t i = 0;
	const size_t n = raw.size();

	/* leading spaces and LFs, a label */
	{ unsigned int sp = 0; while (i < n && raw[i] == ' ') { sp++; i++; } put_spaces(o,sp); }
	while (i < n && raw[i] == 0x0A) o.push_back(raw[i++]);
	const size_t start = i;	/* a label may follow */

	while (i < n) {
		const uint8_t c = (uint8_t)up[i];

		if (state == 4) {	/* DATA: raw up to ':' (strings kept whole) */
			if (c == ':') { o.push_back(':'); state = 0; i++; continue; }
			if (c == '"') {
				o.push_back('"'); i++;
				for (const size_t e = raw_str_body_end(raw,i);i < e;) o.push_back((uint8_t)raw[i++]);
				if (i < n) { o.push_back('"'); i++; }
				continue;
			}
			o.push_back((uint8_t)raw[i++]);
			continue;
		}

		if (c == ' ') {
			unsigned int sp = 0;
			while (i < n && raw[i] == ' ') { sp++; i++; }
			put_spaces(o,sp);
			continue;
		}
		if (c == '"') {
			o.push_back('"'); i++;
			for (const size_t e = raw_str_body_end(raw,i);i < e;) o.push_back((uint8_t)raw[i++]);
			if (i < n) { o.push_back('"'); i++; }
			continue;
		}
		if (c == '\'') {
			o.push_back(0x00);
			while (i < n) o.push_back((uint8_t)raw[i++]);
			break;
		}
		if (c == 0x1B) {	/* ESC sequences outside strings are dropped */
			i++;
			if (i < n) i++;
			continue;
		}
		if (c < 0x20 || c >= 0x80) {
			if (c == 0x0A) o.push_back(c);
			i++;
			continue;
		}
		if (c == '&') {
			size_t j = i + 1;
			int base = 8;
			if (j < n && (up[j] == 'H' || up[j] == 'O')) { base = (up[j] == 'H') ? 16 : 8; j++; }
			uint32_t v = 0;
			size_t k = j;
			for (;k < n;k++) {
				const char d = up[k];
				int dv;
				if (d >= '0' && d <= '9') dv = d - '0';
				else if (base == 16 && d >= 'A' && d <= 'F') dv = d - 'A' + 10;
				else break;
				if (dv >= base) break;
				v = v * (uint32_t)base + (uint32_t)dv;
			}
			o.push_back(base == 16 ? 0x0C : 0x0B);
			put_word(o,(uint16_t)v);
			i = k;
			continue;
		}
		if (state == 2 && c >= '0' && c <= '9') {
			uint32_t v = 0;
			size_t k = i;
			while (k < n && ((up[k] >= '0' && up[k] <= '9') || up[k] == ' ')) {
				if (up[k] != ' ') {
					const uint32_t nv = v * 10 + (uint32_t)(up[k] - '0');
					if (nv > 65529) break;
					v = nv;
				}
				k++;
			}
			while (k > i && up[k - 1] == ' ') k--;
			o.push_back(0x0E);
			put_word(o,(uint16_t)v);
			i = k;
			continue;
		}
		if (state == 2 && c == '*') {
			o.push_back('*'); i++;
			if (i < n && is_letter((uint8_t)up[i])) {
				size_t k = i + 1;
				while (k < n && ident_char(up[k])) k++;
				o.push_back((uint8_t)up[i]);
				o.push_back((uint8_t)(k - i - 1));
				for (size_t m=i + 1;m < k;m++) o.push_back((uint8_t)up[m]);
				i = k;
			}
			continue;
		}
		if ((c >= '0' && c <= '9') || (c == '.' && state == 0)) {
			if (c == '.' && !(i + 1 < n && up[i + 1] >= '0' && up[i + 1] <= '9')) {
				o.push_back('.'); i++;
				continue;
			}
			Value v; bool ovf = false;
			size_t used = parse_number(up.c_str() + i,v,ovf);
			while (used > 0 && up[i + used - 1] == ' ') used--;
			if (used == 0) { o.push_back(c); i++; continue; }
			put_number(o,v);
			i += used;
			continue;
		}
		if (c == ':') { o.push_back(':'); state = 0; i++; continue; }
		if (c == '?') { o.push_back(TK_PRINT); state = 0; i++; continue; }
		if (c == '*' && i == start) { o.push_back('*'); i++; continue; }

		if (is_letter(c)) {
			/* keywords */
			const Keyword *kw = NULL;
			for (const Keyword &k : keywords) {
				if (k.text[0] != (char)c) continue;
				const size_t len = strlen(k.text);
				if (up.compare(i,len,k.text) != 0) continue;
				if ((k.flags & 0x80) && k.token != TK_REM && i + len < n && ident_char(up[i + len])) break;
				kw = &k;
				break;
			}
			if (kw != NULL) {
				const size_t len = strlen(kw->text);
				if (kw->token == TK_REM) {	/* 00h, "REM", the rest as typed */
					o.push_back(0x00);
					for (size_t k=0;k < len;k++) o.push_back((uint8_t)kw->text[k]);
					i += len;
					while (i < n) o.push_back((uint8_t)raw[i++]);
					break;
				}
				if ((kw->flags & 0x40) && !(o.size() > 0 && o.back() == ':')) o.push_back(':');
				if (kw->token < 0x80) { o.push_back(0xFF); o.push_back((uint8_t)(kw->token | 0x80)); }
				else o.push_back(kw->token);
				state = (kw->flags & 0x30) >> 3;
				i += len;
				continue;
			}
			/* identifier: letter, count, rest */
			size_t k = i + 1;
			while (k < n && ident_char(up[k])) k++;
			o.push_back(c);
			o.push_back((uint8_t)(k - i - 1));
			for (size_t m=i + 1;m < k;m++) o.push_back((uint8_t)up[m]);
			i = k;
			state = 0;
			continue;
		}

		bool op = false;
		for (const auto &x : operators) if (x.c == (char)c) { o.push_back(x.token); op = true; break; }
		if (!op) o.push_back(c);
		i++;
	}

	if (o.size() > 250) throw BasicError(E_LINEBUF);
	return o;
}

/* ------------------------------------------------------------------------------------- */
/* lister                                                                                */

static bool list_needs_space(uint16_t p) {
	/* a keyword with the must-be-delimited flag gets a space before a number, line number,
	 * identifier or keyword */
	const uint8_t b = rb(p);
	return (b >= 0x0B && b <= 0x1F) || is_letter(b) || (b >= 0x80 && b < 0xF0) || b == 0xFF;
}

/* mcol (if given): the column of the listing where the text at 'mark' starts. A line
 * numbered 65535 (the direct-mode line) is listed without its number. */
static std::string list_line(uint16_t p,uint16_t mark = 0,size_t *mcol = NULL) {
	std::string out;
	char buf[16];
	const uint16_t end = (uint16_t)(p + line_len(p) - 1);
	uint16_t q = (uint16_t)(p + 4);
	if (line_num(p) != 0xFFFF) {
		snprintf(buf,sizeof(buf),"%u",line_num(p));
		out = buf;
		if (q < end && !(rb(q) >= 1 && rb(q) <= 9)) out += ' ';
	}
	if (mcol) *mcol = std::string::npos;

	while (q < end) {
		if (mcol && *mcol == std::string::npos && q >= mark) *mcol = out.size();
		const uint8_t b = rb(q);
		if (b == 0x00) {	/* REM / ' */
			for (q++;q < end;q++) out += (char)rb(q);
			break;
		}
		if (b >= 0x01 && b <= 0x09) { out.append(b,' '); q++; continue; }
		if (b == 0x0A) { out += '\n'; q++; continue; }
		if (b == '"') {
			out += '"'; q++;
			for (const uint16_t e = str_body_end(q,end);q < e;) out += (char)rb(q++);
			if (q < end) { out += '"'; q++; }
			continue;
		}
		if (b == 0x0B || b == 0x0C) {
			const uint16_t v = rw((uint16_t)(q + 1));
			snprintf(buf,sizeof(buf),b == 0x0C ? "&H%X" : "&O%o",v);
			out += buf;
			q += 3;
			continue;
		}
		if (b == 0x0D || b == 0x0E) {
			uint16_t v = rw((uint16_t)(q + 1));
			if (b == 0x0D) v = line_num(v);
			snprintf(buf,sizeof(buf),"%u",v);
			out += buf;
			q += 3;
			continue;
		}
		if (b == 0x0F) { snprintf(buf,sizeof(buf),"%u",rb((uint16_t)(q + 1))); out += buf; q += 2; continue; }
		if (b >= 0x10 && b <= 0x19) { out += (char)('0' + b - 0x10); q++; continue; }
		if (b == 0x1C) { snprintf(buf,sizeof(buf),"%d",(int16_t)rw((uint16_t)(q + 1))); out += buf; q += 3; continue; }
		if (b == 0x1D || b == 0x1F) {
			uint8_t m[8];
			const int nb = (b == 0x1D) ? 4 : 8;
			for (int i=0;i < nb;i++) m[i] = rb((uint16_t)(q + 1 + i));
			Value v;
			v.type = (b == 0x1D) ? T_SNG : T_DBL;
			v.f = (b == 0x1D) ? mbf_get_sng(m) : mbf_get_dbl(m);
			out += num_to_list(v);
			q = (uint16_t)(q + 1 + nb);
			continue;
		}
		if (is_letter(b)) {
			out += (char)b;
			const uint8_t len = rb((uint16_t)(q + 1));
			for (uint8_t i=0;i < len;i++) out += (char)rb((uint16_t)(q + 2 + i));
			q = (uint16_t)(q + 2 + len);
			continue;
		}
		if (b == 0xFF) {
			const Keyword *k = find_token((uint8_t)(rb((uint16_t)(q + 1)) & 0x7F),true);
			out += k ? k->text : "?";
			q += 2;
			if (k && (k->flags & 0x80) && list_needs_space(q)) out += ' ';
			continue;
		}
		if (b >= 0x80) {
			if (b >= 0xF0 && b != OP_AND && b != OP_OR && b != OP_XOR && b != OP_EQV && b != OP_IMP && b != OP_MOD) {
				for (const auto &x : operators) if (x.token == b) { out += x.c; break; }
				q++;
				continue;
			}
			const Keyword *k = find_token(b,false);
			if (b == TK_ELSE && !out.empty() && out.back() == ':') out.pop_back();
			out += k ? (b == TK_GOTO ? "GOTO" : k->text) : "?";
			q++;
			if (b == TK_DATA) {
				while (q < end && rb(q) != ':') {
					if (rb(q) == '"') {
						out += '"'; q++;
						for (const uint16_t e = str_body_end(q,end);q < e;) out += (char)rb(q++);
						if (q < end) { out += '"'; q++; }
						continue;
					}
					out += (char)rb(q++);
				}
				continue;
			}
			if (k && (k->flags & 0x80) && list_needs_space(q)) out += ' ';
			continue;
		}
		out += (char)b;
		q++;
	}
	if (mcol && *mcol == std::string::npos && mark >= q) *mcol = out.size();
	return out;
}

/* ------------------------------------------------------------------------------------- */
/* emulated time and breaks                                                              */

/* The interpreter charges each operation with the CPU time (in instructions) the ROM
 * takes for it, measured against the ROM on DOSBox-X (N88-BASIC.md, "Execution speed").
 * The time is paid at statement boundaries by running a LOOP $ delay in the guest, so
 * timers, interrupts and the rest of the machine advance as they would. */
enum : unsigned int {
	C_STMT = 80,		/* statement dispatch */
	C_LET = 170,		/* assignment: target lookup, '=', store */
	C_CONVERT = 120,	/* numeric type conversion on store */
	C_STRSTORE = 140,	/* string assignment */
	C_CONST = 70, C_CONST_SNG = 90, C_CONST_DBL = 110, C_CONST_STR = 120,
	C_VAR = 100, C_ARRAY = 115, C_PAREN = 30, C_UNARY = 60,
	C_ADD_INT = 190, C_ADD_SNG = 230, C_ADD_DBL = 320,
	C_MUL_INT = 190, C_MUL_SNG = 230, C_MUL_DBL = 450,
	C_DIV_SNG = 240, C_DIV_DBL = 600, C_IDIV = 250, C_POW = 3000,
	C_LOGIC = 150, C_CONCAT = 210,
	C_CMP_INT = 150, C_CMP_NUM = 250, C_CMP_STR = 150,
	C_FUNC = 60, C_TRANS = 1675,
	C_IF = 120, C_GOTO = 100, C_GOSUB = 90, C_RETURN = 80,
	C_FOR = 610, C_NEXT_INT = 215, C_NEXT_SNG = 320, C_WHILE = 150, C_WEND = 80,
	C_PRINT = 100, C_PRINT_STR = 265, C_PRINT_INT = 130, C_PRINT_SNG = 630, C_PRINT_DBL = 1200,
	C_CHAR_OUT = 114, C_SCROLL = 4000, C_LOCATE = 195, C_LIST_LINE = 3000
};

static inline void cost(unsigned int n) { cost_pending += n; }

static void pay_cost(void) {
	if (cost_pending < 2000.0 || delay_seg == 0) return;
	while (cost_pending >= 1.0) {
		const uint32_t n = (uint32_t)std::min(cost_pending,60000.0);
		cost_pending -= n;
		const uint16_t cx = reg_cx;
		const bool iflag = GETFLAG(IF) != 0;
		reg_cx = (uint16_t)n;
		CALLBACK_RunRealFar(delay_seg,delay_off);	/* STI, LOOP $, RETF */
		reg_cx = cx;
		SETFLAGBIT(IF,iflag);
	}
}

/* ------------------------------------------------------------------------------------- */
/* variables                                                                             */

/* VSEG header */
enum : uint16_t { VH_ABASE = 0x00, VH_BBASE = 0x02, VH_CBASE = 0x04, VH_ATAB = 0x06,
	VH_BHEAD = 0x3C, VH_BSIZE = 0x70, VH_CTAB = 0x72 };

static uint16_t vr(uint16_t off) { return mem_readw(vsa(off)); }
static void vw(uint16_t off,uint16_t v) { mem_writew(vsa(off),v); }
static uint8_t vrb(uint16_t off) { return mem_readb(vsa(off)); }
static void vwb(uint16_t off,uint8_t v) { mem_writeb(vsa(off),v); }

static unsigned int type_size(uint8_t t) { return t == T_INT ? 2 : (t == T_DBL ? 8 : 4); }

struct Name {
	uint8_t letter = 'A';
	std::string rest;	/* characters after the first */
	uint8_t type = T_SNG;
	bool explicit_type = false;
};

/* a variable's value location */
struct VarRef {
	uint16_t seg = 0,off = 0;
	uint8_t type = T_SNG;
	PhysPt addr() const { return ((PhysPt)seg << 4) + off; }
};

static Name parse_name(void) {
	Name nm;
	const uint8_t c = peek();
	if (!is_letter(c)) throw BasicError(E_SYNTAX);
	nm.letter = c;
	const uint8_t len = rb((uint16_t)(tp + 1));
	if (len >= 0x28) throw BasicError(E_SYNTAX);
	for (uint8_t i=0;i < len;i++) nm.rest += (char)rb((uint16_t)(tp + 2 + i));
	tp = (uint16_t)(tp + 2 + len);
	const uint8_t s = rb(tp);
	if (s == '%' || s == '$' || s == '!' || s == '#') {
		nm.type = s == '%' ? T_INT : (s == '$' ? T_STR : (s == '!' ? T_SNG : T_DBL));
		nm.explicit_type = true;
		tp++;
	}
	else nm.type = rb((uint16_t)(W_DEFTYPE + (c - 'A')));
	return nm;
}

static void string_gc(void);

/* make room in the variable regions: move [at, VAREND) up by n bytes */
static void open_var_gap(uint16_t at,uint16_t n) {
	uint16_t end = rw(W_VAREND);
	if ((uint32_t)end + n >= rw(W_STRBOT)) {
		string_gc();
		if ((uint32_t)end + n >= rw(W_STRBOT)) throw BasicError(E_OUT_OF_MEMORY);
	}
	for (uint16_t i=end;i > at;i--) vwb((uint16_t)(i - 1 + n),vrb((uint16_t)(i - 1)));
	for (uint16_t i=0;i < n;i++) vwb((uint16_t)(at + i),0);
	ww(W_VAREND,(uint16_t)(end + n));
}

static bool name_matches(uint16_t key,uint8_t type,const Name &nm) {
	if (vrb(key) != type || vrb((uint16_t)(key + 1)) != nm.rest.size()) return false;
	for (size_t i=0;i < nm.rest.size();i++) if (vrb((uint16_t)(key + 2 + i)) != (uint8_t)nm.rest[i]) return false;
	return true;
}

static uint16_t padded(size_t n) { return (uint16_t)((n + 1) & ~(size_t)1); }

/* array descriptor at d: type, name length, name (padded), word number of dimensions, the
 * dimensions last one first, word data segment, word data size in bytes (E800:A5EF) */
static uint16_t arr_dimp(uint16_t d) { return (uint16_t)(d + 2 + padded(vrb((uint16_t)(d + 1)))); }
static uint16_t arr_ndims(uint16_t d) { return vr(arr_dimp(d)); }
static uint16_t arr_dim(uint16_t d,unsigned int k) {	/* subscript k (0 = first) */
	return vr((uint16_t)(arr_dimp(d) + 2 + 2 * (arr_ndims(d) - 1 - k)));
}
static uint16_t arr_seg(uint16_t d) { return vr((uint16_t)(arr_dimp(d) + 2 + 2 * arr_ndims(d))); }
static uint16_t arr_bytes(uint16_t d) { return vr((uint16_t)(arr_dimp(d) + 4 + 2 * arr_ndims(d))); }
static uint16_t arr_desc_size(uint16_t d) { return (uint16_t)(arr_dimp(d) - d + 2 + 2 * arr_ndims(d) + 4); }

/* simple variable or FN entry (type | 40h); returns the VSEG offset of its key */
static uint16_t find_simple(const Name &nm,uint8_t type,bool create) {
	const unsigned int L = (unsigned int)(nm.letter - 'A');
	const uint16_t bbase = vr(VH_BBASE);
	uint16_t head = vr((uint16_t)(VH_BHEAD + 2 * L));
	uint16_t last = 0;
	if (head != 0) {
		uint16_t key = (uint16_t)(bbase + head);
		for (;;) {
			if (name_matches(key,type,nm)) return key;
			last = key;
			const uint16_t link = vr((uint16_t)(key - 2));
			if (link == 0) break;
			key = (uint16_t)(key + link);
		}
	}
	if (!create) return 0;

	const uint16_t size = (uint16_t)(2 + 2 + padded(nm.rest.size()) + ((type & 0x40) ? 4 : type_size(type)));
	const uint16_t pos = (uint16_t)(bbase + vr(VH_BSIZE));
	open_var_gap(pos,size);
	vw(VH_BSIZE,(uint16_t)(vr(VH_BSIZE) + size));
	vw(VH_CBASE,(uint16_t)(vr(VH_CBASE) + size));
	const uint16_t key = (uint16_t)(pos + 2);
	vw(pos,0);
	vwb(key,type);
	vwb((uint16_t)(key + 1),(uint8_t)nm.rest.size());
	for (size_t i=0;i < nm.rest.size();i++) vwb((uint16_t)(key + 2 + i),(uint8_t)nm.rest[i]);
	if (last != 0) vw((uint16_t)(last - 2),(uint16_t)(key - last));
	else vw((uint16_t)(VH_BHEAD + 2 * L),(uint16_t)(key - bbase));
	return key;
}

static VarRef simple_ref(const Name &nm) {
	const uint16_t key = find_simple(nm,nm.type,true);
	VarRef r;
	r.seg = rw(W_VSEG);
	r.off = (uint16_t)(key + 2 + padded(nm.rest.size()));
	r.type = nm.type;
	return r;
}

/* arrays: returns the VSEG offset of the descriptor or 0 */
static uint16_t find_array(const Name &nm) {
	const unsigned int L = (unsigned int)(nm.letter - 'A');
	const uint16_t cbase = vr(VH_CBASE);
	uint16_t p = (uint16_t)(cbase + vr((uint16_t)(VH_CTAB + 2 * L)));
	const uint16_t e = (uint16_t)(cbase + vr((uint16_t)(VH_CTAB + 2 * (L + 1))));
	while (p < e) {
		if (name_matches(p,nm.type,nm)) return p;
		p = (uint16_t)(p + arr_desc_size(p));
	}
	return 0;
}

static uint16_t create_array(const Name &nm,const std::vector<uint16_t> &dims) {
	uint32_t count = 1;
	for (uint16_t d : dims) count *= d;
	const uint32_t bytes = count * type_size(nm.type);
	if (bytes > 0xFFFF) throw BasicError(E_OUT_OF_MEMORY);
	const uint16_t paras = (uint16_t)((bytes + 15) >> 4);
	const uint16_t seg = rw(W_ARRNEXT);
	if ((uint32_t)seg + paras > rw(W_BASTOP)) throw BasicError(E_OUT_OF_MEMORY);

	const unsigned int L = (unsigned int)(nm.letter - 'A');
	const uint16_t size = (uint16_t)(2 + padded(nm.rest.size()) + 2 + 2 * dims.size() + 4);
	const uint16_t pos = (uint16_t)(vr(VH_CBASE) + vr((uint16_t)(VH_CTAB + 2 * (L + 1))));
	open_var_gap(pos,size);
	for (unsigned int k=L + 1;k <= 26;k++) vw((uint16_t)(VH_CTAB + 2 * k),(uint16_t)(vr((uint16_t)(VH_CTAB + 2 * k)) + size));

	vwb(pos,nm.type);
	vwb((uint16_t)(pos + 1),(uint8_t)nm.rest.size());
	for (size_t i=0;i < nm.rest.size();i++) vwb((uint16_t)(pos + 2 + i),(uint8_t)nm.rest[i]);
	uint16_t q = (uint16_t)(pos + 2 + padded(nm.rest.size()));
	vw(q,(uint16_t)dims.size()); q += 2;
	for (size_t k=dims.size();k > 0;k--) { vw(q,dims[k - 1]); q += 2; }
	vw(q,seg);
	vw((uint16_t)(q + 2),(uint16_t)bytes);
	for (uint32_t i=0;i < (uint32_t)paras * 16u;i++) mem_writeb(((PhysPt)seg << 4) + i,0);
	ww(W_ARRNEXT,(uint16_t)(seg + paras));
	return pos;
}

static Value eval(void);
static int16_t eval_int(void);

static VarRef array_ref(const Name &nm) {
	/* subscripts */
	const uint8_t close = (rb(tp) == '[') ? ']' : ')';
	tp++;
	std::vector<int> subs;
	uint16_t sub_start;	/* the last subscript: where the ROM points for its errors */
	do {
		skip_spaces();
		sub_start = tp;
		subs.push_back(eval_int());
	} while (accept(','));
	if (getb() != close) throw BasicError(E_SYNTAX);

	cost(C_ARRAY);
	uint16_t d = find_array(nm);
	const int base = rw(W_OPTBASE);
	if (d == 0) {
		std::vector<uint16_t> dims(subs.size(),(uint16_t)(11 - base));
		d = create_array(nm,dims);
	}
	const uint16_t nd = arr_ndims(d);
	if (nd != subs.size()) { last_tok = sub_start; throw BasicError(E_SUBSCRIPT); }
	uint32_t idx = 0,mul = 1;
	for (unsigned int k=0;k < nd;k++) {
		const uint16_t dim = arr_dim(d,k);
		const int s = subs[k] - base;
		if (s < 0 || s >= dim) { last_tok = sub_start; throw BasicError(E_SUBSCRIPT); }
		idx += (uint32_t)s * mul;
		mul *= dim;
	}
	VarRef r;
	r.seg = arr_seg(d);
	r.off = (uint16_t)(idx * type_size(nm.type));
	r.type = nm.type;
	return r;
}

/* parse a variable reference (simple or array element) at tp */
static VarRef var_ref(void) {
	Name nm = parse_name();
	const uint8_t c = rb(tp);
	if (c == '(' || c == '[') return array_ref(nm);
	return simple_ref(nm);
}

static std::string read_string_desc(PhysPt d) {
	const uint8_t len = mem_readb(d);
	const uint8_t flag = mem_readb(d + 1);
	const uint16_t off = mem_readw(d + 2);
	const PhysPt base = flag ? ((PhysPt)st.ds << 4) : ((PhysPt)rw(W_VSEG) << 4);
	std::string s;
	for (uint8_t i=0;i < len;i++) s += (char)mem_readb(base + (uint16_t)(off + i));
	return s;
}

static Value get_var(const VarRef &r) {
	const PhysPt a = r.addr();
	uint8_t m[8];
	switch (r.type) {
		case T_INT: return Value::Int((int16_t)mem_readw(a));
		case T_STR: return Value::Str(read_string_desc(a));
		case T_SNG: {
			for (int i=0;i < 4;i++) m[i] = mem_readb(a + i);
			Value v; v.type = T_SNG; v.f = mbf_get_sng(m); return v;
		}
		default: {
			for (int i=0;i < 8;i++) m[i] = mem_readb(a + i);
			Value v; v.type = T_DBL; v.f = mbf_get_dbl(m); return v;
		}
	}
}

/* string heap: blocks are data followed by a length byte, growing down from [06B2h] */
static uint16_t alloc_string(uint8_t n) {
	if (n == 0) return 0;
	for (int pass=0;pass < 2;pass++) {
		const uint16_t bot = rw(W_STRBOT);
		if ((uint32_t)bot >= (uint32_t)rw(W_VAREND) + n + 1u) {
			const uint16_t at = (uint16_t)(bot - n - 1);
			vwb((uint16_t)(at + n),n);
			ww(W_STRBOT,at);
			return at;
		}
		if (pass == 0) string_gc();
	}
	throw BasicError(E_OUT_OF_STRSPACE);
}

static void set_string_desc(PhysPt d,const std::string &s) {
	if (s.size() > 255) throw BasicError(E_STRLONG);
	const uint8_t n = (uint8_t)s.size();
	const uint8_t oldlen = mem_readb(d);
	const uint16_t oldoff = mem_readw(d + 2);
	uint16_t off;
	if (mem_readb(d + 1) == 0 && oldlen >= n && n > 0 && oldoff >= rw(W_STRBOT) && oldoff < rw(W_STRTOP)) {
		off = oldoff;	/* reuse the block in place */
		vwb((uint16_t)(off + n),n);
	}
	else {
		mem_writeb(d,0);	/* the old block is garbage now */
		off = alloc_string(n);
	}
	for (uint8_t i=0;i < n;i++) vwb((uint16_t)(off + i),(uint8_t)s[i]);
	mem_writeb(d,n);
	mem_writeb(d + 1,0);
	mem_writew(d + 2,off);
}

static void warn_overflow(uint8_t code);

static void set_var(const VarRef &r,const Value &v0) {
	const PhysPt a = r.addr();
	if (r.type == T_STR) {
		if (!v0.is_str()) throw BasicError(E_TYPE);
		cost(C_STRSTORE);
		set_string_desc(a,v0.s);
		return;
	}
	if (v0.is_str()) throw BasicError(E_TYPE);
	if (v0.type != r.type) cost(C_CONVERT);
	const Value v = to_type(v0,r.type);
	uint8_t m[8];
	switch (r.type) {
		case T_INT: mem_writew(a,(uint16_t)v.i); break;
		case T_SNG: mbf_put_sng(m,v.f); for (int i=0;i < 4;i++) mem_writeb(a + i,m[i]); break;
		default: mbf_put_dbl(m,v.f); for (int i=0;i < 8;i++) mem_writeb(a + i,m[i]); break;
	}
}

/* all string descriptors in variables and arrays */
static void for_each_string_desc(void (*fn)(PhysPt,void *),void *ctx) {
	const PhysPt vs = (PhysPt)rw(W_VSEG) << 4;
	const uint16_t bbase = vr(VH_BBASE);
	for (unsigned int L=0;L < 26;L++) {
		uint16_t head = vr((uint16_t)(VH_BHEAD + 2 * L));
		if (head == 0) continue;
		uint16_t key = (uint16_t)(bbase + head);
		for (;;) {
			if (vrb(key) == T_STR) fn(vs + (uint16_t)(key + 2 + padded(vrb((uint16_t)(key + 1)))),ctx);
			const uint16_t link = vr((uint16_t)(key - 2));
			if (link == 0) break;
			key = (uint16_t)(key + link);
		}
	}
	const uint16_t cbase = vr(VH_CBASE);
	uint16_t p = (uint16_t)(cbase + vr(VH_CTAB));
	const uint16_t e = (uint16_t)(cbase + vr((uint16_t)(VH_CTAB + 52)));
	while (p < e) {
		const uint8_t t = vrb(p);
		const uint16_t bytes = arr_bytes(p);
		const uint16_t seg = arr_seg(p);
		if (t == T_STR) for (uint16_t i=0;i < bytes;i += 4) fn(((PhysPt)seg << 4) + i,ctx);
		p = (uint16_t)(p + arr_desc_size(p));
	}
}

struct GcEntry { PhysPt desc; uint16_t off; std::string data; };

static void gc_collect(PhysPt d,void *ctx) {
	if (mem_readb(d) == 0 || mem_readb(d + 1) != 0) return;
	const uint16_t off = mem_readw(d + 2);
	if (off < rw(W_STRBOT) || off >= rw(W_STRTOP)) return;
	GcEntry e;
	e.desc = d; e.off = off; e.data = read_string_desc(d);
	((std::vector<GcEntry> *)ctx)->push_back(e);
}

static void string_gc(void) {
	std::vector<GcEntry> list;
	for_each_string_desc(gc_collect,&list);
	std::stable_sort(list.begin(),list.end(),[](const GcEntry &a,const GcEntry &b) { return a.off > b.off; });
	uint16_t top = rw(W_STRTOP);
	for (const GcEntry &e : list) {
		const uint8_t n = (uint8_t)e.data.size();
		top = (uint16_t)(top - n - 1);
		for (uint8_t i=0;i < n;i++) vwb((uint16_t)(top + i),(uint8_t)e.data[i]);
		vwb((uint16_t)(top + n),n);
		mem_writew(e.desc + 2,top);
	}
	ww(W_STRBOT,top);
}

/* ------------------------------------------------------------------------------------- */
/* memory set-up                                                                          */

static void reset_vseg(void) {
	vw(VH_ABASE,rw(W_VARBASE));
	vw(VH_BBASE,rw(W_VARBASE));
	vw(VH_CBASE,rw(W_VARBASE));
	for (uint16_t o=0x06;o < 0xA8;o++) vwb(o,0);
	ww(W_VAREND,rw(W_VARBASE));
	ww(W_ARRNEXT,rw(W_VSEGBND));
	ww(W_STRBOT,rw(W_STRTOP));
}

static void reset_control_stack(void) {
	const uint16_t top = rw(W_CSTKTOP);
	ww((uint16_t)(top - 2),0);
	ww(W_CSTKPTR,(uint16_t)(top - 2));
}

/* what RUN, CLEAR, NEW and line edits reset (055Bh) */
static void clear_vars(void) {
	ww(W_OPTBASE,0);
	wb(0x0766,0);
	reset_control_stack();
	reset_vseg();
	for (unsigned int i=0;i < 26;i++) wb((uint16_t)(W_DEFTYPE + i),T_SNG);
	ww(W_DATALINE,first_line());
	ww(W_DATAPTR,0);
	wb(W_INERR,0);
	ww(W_ONERROR,0);
	cont_ok = false;
	field0_forget();
	for (uint16_t o=W_TRAPS;o < W_TRAPS + 0x44;o += 4) { wb(o,0x80); wb((uint16_t)(o + 1),0); ww((uint16_t)(o + 2),0); }
	/* RANDOMIZE with the start-up value */
	ww(W_RNDSEED,0x2471);
	{
		const uint32_t nn = 0x2471u * 0x2471u;
		const uint16_t t = (uint16_t)(((nn >> 8) & 0xFFFF) + (((nn >> 16) & 0xFF00) | (nn & 0x00FF)));
		const uint32_t x = ((uint32_t)t << 8) | 0x71u;
		uint8_t m[4];
		mbf_put_sng(m,ldexpl((long double)(x & 0xFFFFFF),-24));
		for (int i=0;i < 4;i++) wb((uint16_t)(W_RNDLAST + i),m[i]);
	}
}

static void new_program(void) {
	wb(W_TRON,0);
	wb(W_AUTO,0);
	ww(W_AUTOINC,10);
	ww(rw(W_TXTTAB),0);
	ww(W_TXTEND,rw(W_TXTTAB));
	wb(0x06D7,0);
	ww(W_DEFSEG,rw(W_BASTOP));
	clear_vars();
}

/* the string heap and temporary strings at the top of VSEG, from the VSEG / array boundary
 * (CLEAR uses one byte less than the start-up: size * 16 - 1, 2499h) */
static void set_vseg_size(bool clear_stmt = false) {
	uint32_t vsize = (uint32_t)(rw(W_VSEGBND) - rw(W_VSEG)) << 4;
	if (vsize > 0xFFF0) vsize = 0xFFF0;
	if (clear_stmt) vsize--;
	ww(W_VSEGEND,(uint16_t)vsize);
	ww(W_TMPSTR,(uint16_t)(vsize - 0x800));
	ww(W_STRTOP,(uint16_t)(vsize - 0x800));
}

static void setup_memory(uint16_t vseg,uint16_t memtop) {
	for (uint16_t o=0x06A0;o < 0x0768;o++) wb(o,0);
	for (uint16_t o=0x1400;o < 0x15B2;o++) wb(o,0);
	ww(W_VSEG,vseg);
	ww(W_MEMTOP,memtop);
	ww(W_BASTOP,memtop);
	ww(W_TVRAM,0xA000);
	uint16_t half = (uint16_t)((memtop - vseg) / 2);
	if (half > 0x0FFF) half = 0x0FFF;
	ww(W_VSEGBND,(uint16_t)(vseg + half));
	ww(W_CSTKTOP,0xF9FE);
	ww(W_STKTOP,(uint16_t)(0xF9FE - 0x200));
	ww(W_TXTLIM,(uint16_t)(0xF9FE - 0x600));
	ww(W_LBUFPTR,W_LINEBUF);
	ww(W_KBUFPTR,W_KBUF);
	ww(W_TXTTAB,W_TEXT);
	set_vseg_size();
	ww(W_VARBASE,0x0100);
}

/* ------------------------------------------------------------------------------------- */
/* control stack                                                                          */

static uint16_t cs_push(uint8_t type,uint8_t len) {
	const uint16_t p = (uint16_t)(rw(W_CSTKPTR) - len);
	if (p < rw(W_STKTOP)) throw BasicError(E_OUT_OF_MEMORY);
	wb(p,type);
	wb((uint16_t)(p + 1),len);
	ww(W_CSTKPTR,p);
	return p;
}

static void cs_pop(uint16_t frame) {
	ww(W_CSTKPTR,(uint16_t)(frame + rb((uint16_t)(frame + 1))));
}

/* ------------------------------------------------------------------------------------- */
/* expressions                                                                           */

static void warn_overflow(uint8_t code) {
	if (rw(W_ONERROR) != 0 && !rb(W_INERR)) throw BasicError(code);
	snd_error_hook();
	ww(W_ERR,code);
	ww(W_ERL,rw(W_CURLINE));
	con_newline_if_needed();
	con_out(code == E_DIV0 ? "/0" : "OV");
	con_out("\r\n");
	beep();
}

static Value make_float(long double v,uint8_t type) {
	bool ovf = false;
	Value r;
	r.type = type;
	r.f = (type == T_SNG) ? round_sng(v,ovf) : round_dbl(v,ovf);
	if (ovf) warn_overflow(E_OVERFLOW);
	return r;
}

static uint8_t num_type(const Value &a,const Value &b) {
	if (a.is_str() || b.is_str()) throw BasicError(E_TYPE);
	return std::max(a.type,b.type);
}

static int16_t to_int16(const Value &v) {
	if (v.is_str()) throw BasicError(E_TYPE);
	return v.type == T_INT ? v.i : cint(v.f);
}

static Value op_arith(uint8_t op,const Value &a,const Value &b) {
	if (op == OP_ADD && a.is_str() && b.is_str()) {
		cost(C_CONCAT);
		if (a.s.size() + b.s.size() > 255) throw BasicError(E_STRLONG);
		return Value::Str(a.s + b.s);
	}
	uint8_t t = num_type(a,b);
	{
		const unsigned int k = (t == T_INT) ? 0 : (t == T_SNG ? 1 : 2);
		static const unsigned int add[3] = { C_ADD_INT,C_ADD_SNG,C_ADD_DBL };
		static const unsigned int mul[3] = { C_MUL_INT,C_MUL_SNG,C_MUL_DBL };
		static const unsigned int dvd[3] = { C_DIV_SNG,C_DIV_SNG,C_DIV_DBL };
		switch (op) {
			case OP_ADD: case OP_SUB: cost(add[k]); break;
			case OP_MUL: cost(mul[k]); break;
			case OP_DIV: cost(dvd[k]); break;
			case OP_POW: cost(C_POW); break;
			case OP_IDIV: case OP_MOD: cost(C_IDIV); break;
			default: cost(C_LOGIC); break;
		}
	}
	switch (op) {
		case OP_ADD: case OP_SUB: case OP_MUL:
			if (t == T_INT) {
				int32_t r = op == OP_ADD ? a.i + b.i : (op == OP_SUB ? a.i - b.i : (int32_t)a.i * b.i);
				if (r >= -32768 && r <= 32767) return Value::Int((int16_t)r);
				t = T_SNG;
			}
			{
				const long double x = a.num(),y = b.num();
				return make_float(op == OP_ADD ? x + y : (op == OP_SUB ? x - y : x * y),t);
			}
		case OP_DIV:
			if (t == T_INT) t = T_SNG;
			if (b.num() == 0) {
				warn_overflow(E_DIV0);
				Value r; r.type = t;
				r.f = (a.num() < 0 ? -1 : 1) * (t == T_SNG ? MBF_SNG_MAX : MBF_DBL_MAX);
				return r;
			}
			return make_float(a.num() / b.num(),t);
		case OP_POW: {
			if (t == T_INT) t = T_SNG;
			const long double x = a.num(),y = b.num();
			if (x == 0 && y < 0) {
				warn_overflow(E_DIV0);
				Value r; r.type = t; r.f = (t == T_SNG ? MBF_SNG_MAX : MBF_DBL_MAX);
				return r;
			}
			if (x < 0 && y != floorl(y)) throw BasicError(E_ILLFUNC);
			return make_float(powl(x,y),t);
		}
		case OP_IDIV: case OP_MOD: {
			const int16_t x = to_int16(a),y = to_int16(b);
			if (y == 0) throw BasicError(E_DIV0);
			if (op == OP_IDIV) {
				if (x == -32768 && y == -1) return Value::Sng(32768.0L);
				return Value::Int((int16_t)(x / y));
			}
			if (y == -1 || y == 1) return Value::Int(0);
			return Value::Int((int16_t)(x % y));
		}
		default: {
			const uint16_t x = (uint16_t)to_int16(a),y = (uint16_t)to_int16(b);
			uint16_t r = 0;
			switch (op) {
				case OP_AND: r = x & y; break;
				case OP_OR: r = x | y; break;
				case OP_XOR: r = x ^ y; break;
				case OP_EQV: r = (uint16_t)~(x ^ y); break;
				case OP_IMP: r = (uint16_t)(~x | y); break;
			}
			return Value::Int((int16_t)r);
		}
	}
}

/* relational: rel bits 1 = less, 2 = equal, 4 = greater */
static Value op_compare(unsigned int rel,const Value &a,const Value &b) {
	int c;
	if (a.is_str() || b.is_str()) {
		if (!(a.is_str() && b.is_str())) throw BasicError(E_TYPE);
		cost(C_CMP_STR + 4u * (unsigned int)std::min(a.s.size(),b.s.size()));
		const size_t n = std::min(a.s.size(),b.s.size());
		c = memcmp(a.s.data(),b.s.data(),n);
		if (c == 0) c = (a.s.size() < b.s.size()) ? -1 : (a.s.size() > b.s.size() ? 1 : 0);
	}
	else {
		cost((a.type == T_INT && b.type == T_INT) ? C_CMP_INT : C_CMP_NUM);
		const long double x = a.num(),y = b.num();
		c = x < y ? -1 : (x > y ? 1 : 0);
	}
	const unsigned int bit = c < 0 ? 1 : (c == 0 ? 2 : 4);
	return Value::Int((rel & bit) ? -1 : 0);
}

static int binary_prec(uint8_t op) {
	switch (op) {
		case OP_POW: return 13;
		case OP_MUL: case OP_DIV: return 11;
		case OP_IDIV: return 10;
		case OP_MOD: return 9;
		case OP_ADD: case OP_SUB: return 8;
		case OP_GT: case OP_EQ: case OP_LT: return 7;
		case OP_AND: return 5;
		case OP_OR: return 4;
		case OP_XOR: return 3;
		case OP_IMP: return 2;
		case OP_EQV: return 1;
		default: return -1;
	}
}

static Value factor(void);

static Value expr(int minprec) {
	Value lhs;
	const uint8_t c = peek();
	if (c == OP_SUB) {
		tp++;
		cost(C_UNARY);
		Value v = expr(12);
		if (v.is_str()) throw BasicError(E_TYPE);
		if (v.type == T_INT) lhs = (v.i == -32768) ? Value::Sng(32768.0L) : Value::Int((int16_t)-v.i);
		else { lhs = v; lhs.f = -v.f; }
	}
	else if (c == OP_ADD) {
		tp++;
		lhs = expr(12);
	}
	else if (c == TK_NOT) {
		tp++;
		cost(C_UNARY);
		Value v = expr(6);
		lhs = Value::Int((int16_t)~to_int16(v));
	}
	else lhs = factor();

	for (;;) {
		const uint8_t op = peek();
		const int p = binary_prec(op);
		if (p < 0 || p <= minprec) break;
		tp++;
		if (p == 7) {
			unsigned int rel = op == OP_LT ? 1 : (op == OP_EQ ? 2 : 4);
			const uint8_t op2 = peek();
			if ((op2 == OP_LT || op2 == OP_EQ || op2 == OP_GT) && op2 != op) {
				rel |= op2 == OP_LT ? 1 : (op2 == OP_EQ ? 2 : 4);
				tp++;
			}
			const Value rhs = expr(7);
			lhs = op_compare(rel,lhs,rhs);
			continue;
		}
		const Value rhs = expr(p);
		lhs = op_arith(op,lhs,rhs);
	}
	return lhs;
}

static Value eval(void) {
	return expr(0);
}

static Value eval_num(void) {
	Value v = eval();
	if (v.is_str()) throw BasicError(E_TYPE);
	return v;
}

static std::string eval_str(void) {
	Value v = eval();
	if (!v.is_str()) throw BasicError(E_TYPE);
	return v.s;
}

static int16_t eval_int(void) {
	return to_int16(eval_num());
}

static uint8_t eval_byte(void) {
	const int16_t v = eval_int();
	if (v < 0 || v > 255) throw BasicError(E_ILLFUNC);
	return (uint8_t)v;
}

/* unsigned 0-65535 (addresses) */
static uint16_t eval_addr(void) {
	const Value v = eval_num();
	const long double x = v.num();
	const long double r = x < 0 ? -floorl(-x + 0.5L) : floorl(x + 0.5L);
	if (r < -32768.0L || r > 65535.0L) throw BasicError(E_OVERFLOW);
	return (uint16_t)(int32_t)r;
}

static uint16_t current_line_number(void) {
	return rw(W_DOTLINE);
}

static std::string hex_oct(uint16_t v,bool hex) {
	char b[16];
	snprintf(b,sizeof(b),hex ? "%X" : "%o",v);
	return b;
}

static void bcd_time(uint8_t *t) {
	const uint16_t oes = SegValue(es),obx = reg_bx,oax = reg_ax;
	/* INT 1Ch AH=00h: 6 BCD bytes at ES:BX (year, month<<4|weekday, day, hour, minute, second) */
	const uint16_t buf = 0x1A00;
	SegSet16(es,st.ds);
	reg_bx = buf;
	reg_ah = 0x00;
	CALLBACK_RunRealInt(0x1C);
	for (int i=0;i < 6;i++) t[i] = rb((uint16_t)(buf + i));
	SegSet16(es,oes); reg_bx = obx; reg_ax = oax;
}

/* TIME$="hh:mm:ss" / DATE$="yy/mm/dd": three numbers, written to the calendar with INT 1Ch AH=01h */
static void set_clock(bool time_part,const std::string &v) {
	unsigned int n[3] = {0,0,0};
	size_t p = 0;
	const char sep = time_part ? ':' : '/';
	for (int i=0;i < 3;i++) {
		if (i != 0) {
			if (p >= v.size() || v[p] != sep) throw BasicError(E_ILLFUNC);
			p++;
		}
		unsigned int digits = 0;
		while (p < v.size() && v[p] >= '0' && v[p] <= '9' && digits < 2) { n[i] = n[i] * 10u + (unsigned int)(v[p] - '0'); p++; digits++; }
		if (digits == 0) throw BasicError(E_ILLFUNC);
	}
	if (p != v.size()) throw BasicError(E_ILLFUNC);
	if (time_part ? (n[0] > 23 || n[1] > 59 || n[2] > 59) : (n[1] < 1 || n[1] > 12 || n[2] < 1 || n[2] > 31))
		throw BasicError(E_ILLFUNC);

	uint8_t t[6];
	bcd_time(t);
	auto bcd = [](unsigned int x) { return (uint8_t)(((x / 10u) << 4u) | (x % 10u)); };
	if (time_part) { t[3] = bcd(n[0]); t[4] = bcd(n[1]); t[5] = bcd(n[2]); }
	else { t[0] = bcd(n[0]); t[1] = (uint8_t)((n[1] << 4u) | (t[1] & 0x0Fu)); t[2] = bcd(n[2]); }

	const uint16_t oes = SegValue(es),obx = reg_bx,oax = reg_ax;
	const uint16_t buf = 0x1A00;
	for (int i=0;i < 6;i++) wb((uint16_t)(buf + i),t[i]);
	SegSet16(es,st.ds);
	reg_bx = buf;
	reg_ah = 0x01;
	CALLBACK_RunRealInt(0x1C);
	SegSet16(es,oes); reg_bx = obx; reg_ax = oax;
}

static Value rnd_next(void) {
	uint8_t m[4];
	for (int i=0;i < 4;i++) m[i] = rb((uint16_t)(W_RNDLAST + i));
	const long double last = mbf_get_sng(m);
	uint32_t x = (uint32_t)ldexpl(last,24) & 0xFFFFFF;
	x = (x * 0x5BBC81u + 0x4E2C37u) & 0xFFFFFF;
	const long double r = ldexpl((long double)x,-24);
	mbf_put_sng(m,r);
	for (int i=0;i < 4;i++) wb((uint16_t)(W_RNDLAST + i),m[i]);
	return Value::Sng(r);
}

static void randomize(int16_t n) {
	ww(W_RNDSEED,(uint16_t)n);
	const uint32_t nn = (uint32_t)(uint16_t)n * (uint32_t)(uint16_t)n;
	const uint16_t t = (uint16_t)(((nn >> 8) & 0xFFFF) + (((nn >> 16) & 0xFF00) | (nn & 0x00FF)));
	const uint32_t x = ((uint32_t)t << 8) | ((uint16_t)n & 0xFFu);
	uint8_t m[4];
	mbf_put_sng(m,ldexpl((long double)(x & 0xFFFFFF),-24));
	for (int i=0;i < 4;i++) wb((uint16_t)(W_RNDLAST + i),m[i]);
}

static Value call_fn(void);
static Value fn_point(void);
static Value kanji_function(uint8_t fn);
struct OpenFile;
static Value file_function(uint8_t fn);
static Value fn_map(void);
static Value fn_dskf(void);
static Value fn_dski(void);
static OpenFile &open_file_number(int n);
static std::string input_file_chars(OpenFile &f,unsigned int n);

static unsigned int function_cost(uint8_t fn) {
	switch (fn) {
		case FN_SIN: case FN_COS: case FN_TAN: case FN_ATN: case FN_EXP: case FN_LOG: return C_TRANS;
		case FN_SQR: return 1200;
		case FN_RND: return 300;
		case FN_STR: case FN_HEX: case FN_OCT: return 600;
		case FN_VAL: return 290;
		case FN_MID: case FN_LEFT: case FN_RIGHT: case FN_INSTR: return 250;
		case FN_STRING: case FN_SPACE: case FN_INKEY: return 150;
		case FN_TIME: case FN_DATE: return 50;
		case FN_ASC: case FN_LEN: return 150;
		case FN_CHR: return 0;
		default: return 80;
	}
}

static int16_t snd_status_play(void);

static Value function(uint8_t fn) {
	cost(function_cost(fn));
	auto arg_num = [](void) { expect('('); Value v = eval_num(); expect(')'); return v; };
	auto arg_str = [](void) { expect('('); std::string s = eval_str(); expect(')'); return s; };

	switch (fn) {
		case 0x4F:	/* STATUS: only the sound extension's STATUS PLAY(n) (CC00:17AD) */
			if (!snd_installed()) throw BasicError(E_FEATURE);
			return Value::Int(snd_status_play());
		case FN_ABS: { Value v = arg_num(); if (v.type == T_INT) return v.i == -32768 ? Value::Sng(32768.0L) : Value::Int((int16_t)std::abs(v.i)); v.f = fabsl(v.f); return v; }
		case FN_SGN: { Value v = arg_num(); const long double x = v.num(); return Value::Int(x < 0 ? -1 : (x > 0 ? 1 : 0)); }
		case FN_INT: { Value v = arg_num(); if (v.type == T_INT) return v; return make_float(floorl(v.f),v.type); }
		case FN_FIX: { Value v = arg_num(); if (v.type == T_INT) return v; return make_float(truncl(v.f),v.type); }
		case FN_CINT: return Value::Int(to_int16(arg_num()));
		case FN_CSNG: return to_type(arg_num(),T_SNG);
		case FN_CDBL: return to_type(arg_num(),T_DBL);
		case FN_SQR: { Value v = arg_num(); if (v.num() < 0) throw BasicError(E_ILLFUNC); return make_float(sqrtl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_SIN: { Value v = arg_num(); return make_float(sinl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_COS: { Value v = arg_num(); return make_float(cosl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_TAN: { Value v = arg_num(); return make_float(tanl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_ATN: { Value v = arg_num(); return make_float(atanl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_EXP: { Value v = arg_num(); return make_float(expl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_LOG: { Value v = arg_num(); if (v.num() <= 0) throw BasicError(E_ILLFUNC); return make_float(logl(v.num()),v.type == T_DBL ? T_DBL : T_SNG); }
		case FN_RND: {
			if (peek() == '(') {
				Value v = arg_num();
				if (v.num() == 0) {
					uint8_t m[4];
					for (int i=0;i < 4;i++) m[i] = rb((uint16_t)(W_RNDLAST + i));
					return Value::Sng(mbf_get_sng(m));
				}
				if (v.num() < 0) randomize((int16_t)rw(W_RNDSEED));
			}
			return rnd_next();
		}
		case FN_LEN: return Value::Int((int16_t)arg_str().size());
		case FN_ASC: { std::string s = arg_str(); if (s.empty()) throw BasicError(E_ILLFUNC); return Value::Int((uint8_t)s[0]); }
		case FN_CHR: { expect('('); const uint8_t c = eval_byte(); expect(')'); return Value::Str(std::string(1,(char)c)); }
		case FN_SPACE: { expect('('); const uint8_t c = eval_byte(); expect(')'); return Value::Str(std::string(c,' ')); }
		case FN_STR: { Value v = arg_num(); return Value::Str(num_to_text(v)); }
		case FN_VAL: {
			std::string s = arg_str();
			Value v; bool ovf = false;
			size_t i = 0;
			while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
			if (i + 1 < s.size() && s[i] == '&') {
				int base = 8; size_t k = i + 1;
				if (s[k] == 'H' || s[k] == 'h') { base = 16; k++; } else if (s[k] == 'O' || s[k] == 'o') k++;
				const long r = strtol(s.c_str() + k,NULL,base);
				return Value::Int((int16_t)r);
			}
			if (parse_number(s.c_str() + i,v,ovf) == 0) return Value::Int(0);
			return v;
		}
		case FN_HEX: case FN_OCT: { Value v = arg_num(); const long double x = v.num(); if (x < -32768 || x > 65535) throw BasicError(E_OVERFLOW); return Value::Str(hex_oct((uint16_t)(int32_t)(x < 0 ? -floorl(-x + 0.5L) : floorl(x + 0.5L)),fn == FN_HEX)); }
		case FN_LEFT: case FN_RIGHT: {
			expect('('); std::string s = eval_str(); expect(','); const uint8_t n = eval_byte(); expect(')');
			if (n >= s.size()) return Value::Str(s);
			return Value::Str(fn == FN_LEFT ? s.substr(0,n) : s.substr(s.size() - n));
		}
		case FN_MID: {
			expect('('); std::string s = eval_str(); expect(','); const uint8_t p = eval_byte();
			unsigned int n = 255;
			if (accept(',')) n = eval_byte();
			expect(')');
			if (p == 0) throw BasicError(E_ILLFUNC);
			if (p > s.size()) return Value::Str("");
			return Value::Str(s.substr(p - 1,n));
		}
		case FN_STRING: {
			expect('('); const uint8_t n = eval_byte(); expect(',');
			Value v = eval();
			expect(')');
			char c;
			if (v.is_str()) { if (v.s.empty()) throw BasicError(E_ILLFUNC); c = v.s[0]; }
			else { const int16_t x = to_int16(v); if (x < 0 || x > 255) throw BasicError(E_ILLFUNC); c = (char)x; }
			return Value::Str(std::string(n,c));
		}
		case FN_INSTR: {
			expect('(');
			Value a = eval();
			unsigned int start = 1;
			if (!a.is_str()) {
				const int16_t s = to_int16(a);
				if (s < 1 || s > 255) throw BasicError(E_ILLFUNC);
				start = (unsigned int)s;
				expect(',');
				a = Value::Str(eval_str());
			}
			expect(',');
			std::string b = eval_str();
			expect(')');
			if (start > a.s.size()) return Value::Int(0);
			if (b.empty()) return Value::Int((int16_t)start);
			const size_t r = a.s.find(b,start - 1);
			return Value::Int(r == std::string::npos ? 0 : (int16_t)(r + 1));
		}
		case FN_MKI: { Value v = arg_num(); const int16_t x = to_int16(v); std::string s; s += (char)(uint8_t)x; s += (char)(uint8_t)(x >> 8); return Value::Str(s); }
		case FN_MKS: { Value v = to_type(arg_num(),T_SNG); uint8_t m[4]; mbf_put_sng(m,v.f); return Value::Str(std::string((char *)m,4)); }
		case FN_MKD: { Value v = to_type(arg_num(),T_DBL); uint8_t m[8]; mbf_put_dbl(m,v.f); return Value::Str(std::string((char *)m,8)); }
		case FN_CVI: { std::string s = arg_str(); if (s.size() < 2) throw BasicError(E_ILLFUNC); return Value::Int((int16_t)((uint8_t)s[0] | ((uint8_t)s[1] << 8))); }
		case FN_CVS: { std::string s = arg_str(); if (s.size() < 4) throw BasicError(E_ILLFUNC); Value v; v.type = T_SNG; v.f = mbf_get_sng((const uint8_t *)s.data()); return v; }
		case FN_CVD: { std::string s = arg_str(); if (s.size() < 8) throw BasicError(E_ILLFUNC); Value v; v.type = T_DBL; v.f = mbf_get_dbl((const uint8_t *)s.data()); return v; }
		case FN_PEEK: {
			expect('('); const uint16_t a = eval_addr(); expect(')');
			return Value::Int(mem_readb(((PhysPt)rw(W_DEFSEG) << 4) + a));
		}
		case FN_INP: {
			expect('('); const uint16_t a = eval_addr(); expect(')');
			return Value::Int(IO_ReadB(a));
		}
		case FN_INKEY: {
			uint8_t c;
			if (kb_get(c)) return Value::Str(std::string(1,(char)c));
			return Value::Str("");
		}
		case FN_INPUTS: {
			expect('(');
			const uint8_t n = eval_byte();
			if (accept(',')) {
				accept('#');
				const int fno = eval_int();
				expect(')');
				return Value::Str(input_file_chars(open_file_number(fno),n));
			}
			expect(')');
			std::string s;
			while (s.size() < n) {
				uint8_t c;
				while (!kb_get(c)) {
					if (break_pending()) throw BasicError(0xFF);
					idle();
				}
				s += (char)c;
			}
			return Value::Str(s);
		}
		case FN_CSRLIN: return Value::Int((int16_t)rw(W_CSRY));
		case FN_POINT: return fn_point();
		case 0x45: case 0x46: case 0x47: case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D:
			return kanji_function(fn);
		case FN_EOF: case FN_LOF: case FN_LOC: case FN_FPOS: return file_function(fn);
		case FN_MAP: return fn_map();
		case FN_DSKF: return fn_dskf();
		case FN_DSKI: return fn_dski();
		case FN_VIEW: {
			const int16_t n = to_int16(arg_num());
			if (n < 0 || n > 3) throw BasicError(E_ILLFUNC);
			return Value::Int((int16_t)rw((uint16_t)(0x062E + 2 * n)));
		}
		case FN_POS: arg_num(); return Value::Int((int16_t)rw(W_CSRX));
		case FN_LPOS: arg_num(); return Value::Int((int16_t)rw(W_LPOS));
		case FN_ERR: return Value::Int((int16_t)rw(W_ERR));
		case FN_ERL: return Value::Sng((long double)rw(W_ERL));
		case FN_FRE: {
			const int16_t x = to_int16(arg_num());
			string_gc();
			const long double f0 = (long double)(rw(W_STRBOT) - rw(W_VAREND));
			const long double f1 = (long double)(rw(W_TXTLIM) - rw(W_TXTEND) - 2);
			const long double f3 = (long double)(rw(W_BASTOP) - rw(W_ARRNEXT)) * 16.0L;
			switch (x) {
				case 0: return Value::Sng(f0);
				case 1: return Value::Sng(f1);
				case 2: return Value::Sng(f0 + f1);
				case 3: return Value::Sng(f3);
				default: throw BasicError(E_ILLFUNC);
			}
		}
		case FN_VARPTR: {
			expect('(');
			VarRef r = var_ref();
			int16_t which = 0;	/* 0 offset, 1 segment */
			if (accept(',')) which = eval_int();
			expect(')');
			if (which < 0 || which > 1) throw BasicError(E_ILLFUNC);
			return Value::Int((int16_t)(which ? r.seg : r.off));
		}
		case FN_TIME: case FN_DATE: {
			uint8_t t[6];
			bcd_time(t);
			char b[16];
			if (fn == FN_TIME) snprintf(b,sizeof(b),"%02X:%02X:%02X",t[3],t[4],t[5]);
			else snprintf(b,sizeof(b),"%02X/%02X/%02X",t[0],t[1] >> 4,t[2]);
			return Value::Str(b);
		}
		default:
			throw BasicError(E_FEATURE);
	}
}

static Value factor(void) {
	const uint8_t c = getb();
	uint8_t m[8];
	cost((c == 0x1D) ? C_CONST_SNG : (c == 0x1F) ? C_CONST_DBL : (c == '"') ? C_CONST_STR :
		(c == '(') ? C_PAREN : (is_letter(c) ? C_VAR : (c == 0xFF || c == TK_FN) ? C_FUNC : C_CONST));
	switch (c) {
		case 0x0B: case 0x0C: { const uint16_t v = rw(tp); tp += 2; return Value::Int((int16_t)v); }
		case 0x0F: return Value::Int(rb(tp++));
		case 0x1C: { const uint16_t v = rw(tp); tp += 2; return Value::Int((int16_t)v); }
		case 0x1D: {
			for (int i=0;i < 4;i++) m[i] = rb((uint16_t)(tp + i));
			tp += 4;
			Value v; v.type = T_SNG; v.f = mbf_get_sng(m); return v;
		}
		case 0x1F: {
			for (int i=0;i < 8;i++) m[i] = rb((uint16_t)(tp + i));
			tp += 8;
			Value v; v.type = T_DBL; v.f = mbf_get_dbl(m); return v;
		}
		case '"': {
			std::string s;
			for (const uint16_t e = str_body_end(tp);tp < e;) s += (char)rb(tp++);
			if (rb(tp) == '"') tp++;
			return Value::Str(s);
		}
		case '(': {
			Value v = eval();
			expect(')');
			return v;
		}
		case '.':
			return Value::Sng((long double)current_line_number());
		case 0xFF:
			return function((uint8_t)(rb(tp++) & 0x7F));
		case TK_FN:
			return call_fn();
		default:
			break;
	}
	if (c >= 0x10 && c <= 0x19) return Value::Int((int16_t)(c - 0x10));
	if (is_letter(c)) {
		tp--;
		return get_var(var_ref());
	}
	if (c == 0x00 || c == ':' || c == ')' || c == ',') throw BasicError(E_MISSING_OP);
	throw BasicError(E_SYNTAX);
}

/* DEF FN: value of the entry = {line pointer, text pointer after the name} */
static Value call_fn(void) {
	Name nm = parse_name();
	const uint16_t key = find_simple(nm,(uint8_t)(nm.type | 0x40),false);
	if (key == 0) throw BasicError(E_UNDEF_FN);
	const uint16_t val = (uint16_t)(key + 2 + padded(nm.rest.size()));
	const uint16_t def_tp = vr((uint16_t)(val + 2));

	/* arguments */
	std::vector<Value> args;
	if (accept('(')) {
		do { args.push_back(eval()); } while (accept(','));
		expect(')');
	}

	const uint16_t save_tp = tp;
	tp = def_tp;
	std::vector<std::pair<VarRef,Value> > saved;
	if (accept('(')) {
		size_t k = 0;
		do {
			VarRef r = simple_ref(parse_name());
			if (k >= args.size()) throw BasicError(E_SYNTAX);
			saved.push_back(std::make_pair(r,get_var(r)));
			set_var(r,args[k++]);
		} while (accept(','));
		expect(')');
		if (k != args.size()) throw BasicError(E_SYNTAX);
	}
	else if (!args.empty()) throw BasicError(E_SYNTAX);
	expect(OP_EQ);
	Value v;
	try {
		v = eval();
	}
	catch (...) {
		for (auto it = saved.rbegin();it != saved.rend();++it) set_var(it->first,it->second);
		throw;
	}
	for (auto it = saved.rbegin();it != saved.rend();++it) set_var(it->first,it->second);
	tp = save_tp;
	if (nm.type == T_STR) { if (!v.is_str()) throw BasicError(E_TYPE); return v; }
	return to_type(v,nm.type);
}

/* ------------------------------------------------------------------------------------- */
/* execution                                                                             */

static uint16_t cur_line = 0;	/* pointer to the current line (W_KBUF - 4 area for direct) */

static void trace_line(void) {
	if ((rb(W_TRON) & 1) && running) {
		char t[16];
		snprintf(t,sizeof(t),"[%u]",line_num(cur_line));
		con_out(t);
	}
}

static void goto_line_ptr(uint16_t p) {
	cur_line = p;
	tp = (uint16_t)(p + 4);
	running = (p != W_KBUF);
	ww(W_LINEPTR,p);
	ww(W_CURLINE,running ? line_num(p) : 0xFFFF);
	trace_line();
	throw Jump();
}

/* parse a line reference (0Eh/0Dh number or *label) at tp and return the line pointer */
static uint16_t parse_line_target(void) {
	const uint8_t c = peek();
	if (c == 0x0E || c == 0x0D) {
		tp++;
		const uint16_t v = rw(tp);
		tp += 2;
		return c == 0x0D ? v : line_ptr_for(v);
	}
	if (c == '*') {
		tp++;
		Name nm;
		nm.letter = peek();
		if (!is_letter(nm.letter)) throw BasicError(E_SYNTAX);
		const uint8_t len = rb((uint16_t)(tp + 1));
		for (uint8_t i=0;i < len;i++) nm.rest += (char)rb((uint16_t)(tp + 2 + i));
		tp = (uint16_t)(tp + 2 + len);
		/* labels: lines whose first non-space byte is '*' */
		for (uint16_t p=first_line();line_len(p) != 0;p = (uint16_t)(p + line_len(p))) {
			uint16_t q = (uint16_t)(p + 4);
			while (is_space(rb(q))) q++;
			if (rb(q) != '*') continue;
			q++;
			if (rb(q) != nm.letter || rb((uint16_t)(q + 1)) != nm.rest.size()) continue;
			bool same = true;
			for (uint8_t i=0;i < len && same;i++) same = rb((uint16_t)(q + 2 + i)) == (uint8_t)nm.rest[i];
			if (same) return p;
		}
		throw BasicError(E_UNDEF_LABEL);
	}
	throw BasicError(E_SYNTAX);
}

static uint16_t parse_line_number(void) {
	const uint8_t c = peek();
	if (c == 0x0E || c == 0x0D) {
		tp++;
		uint16_t v = rw(tp);
		tp += 2;
		return c == 0x0D ? line_num(v) : v;
	}
	if (c == '.') { tp++; return current_line_number(); }
	throw BasicError(E_SYNTAX);
}

/* the position after one element of crunched text at p (not 00h/':') */
static uint16_t step_element(uint16_t p) {
	const uint8_t b = rb(p);
	if (b == '"') { p++; p = str_body_end(p); if (rb(p) == '"') p++; return p; }
	if (b == 0x0B || b == 0x0C || b == 0x0D || b == 0x0E || b == 0x1C) return (uint16_t)(p + 3);
	if (b == 0x0F || b == 0xFF) return (uint16_t)(p + 2);
	if (b == 0x1D) return (uint16_t)(p + 5);
	if (b == 0x1F) return (uint16_t)(p + 9);
	if (is_letter(b)) return (uint16_t)(p + 2 + rb((uint16_t)(p + 1)));
	return (uint16_t)(p + 1);
}

/* skip to the end of the current statement (strings and REM aware) */
static void skip_statement(void) {
	for (;;) {
		const uint8_t b = rb(tp);
		if (b == 0x00 || b == ':') return;
		if (b == '"') { tp++; tp = str_body_end(tp); if (rb(tp) == '"') tp++; continue; }
		if (b == 0x0B || b == 0x0C || b == 0x0D || b == 0x0E || b == 0x1C) { tp += 3; continue; }
		if (b == 0x0F || b == 0xFF) { tp += 2; continue; }
		if (b == 0x1D) { tp += 5; continue; }
		if (b == 0x1F) { tp += 9; continue; }
		if (is_letter(b)) { tp = (uint16_t)(tp + 2 + rb((uint16_t)(tp + 1))); continue; }
		if (b == TK_DATA) {
			tp++;
			while (rb(tp) != 0x00 && rb(tp) != ':') {
				if (rb(tp) == '"') { tp++; tp = str_body_end(tp); if (rb(tp) == '"') tp++; }
				else tp++;
			}
			return;
		}
		tp++;
	}
}

/* walk statements from (line, tp) calling fn on each statement start; fn returns true to stop */
template <class F> static bool scan_statements(uint16_t &line,uint16_t &pos,F fn) {
	for (;;) {
		for (;;) {
			while (is_space(rb(pos))) pos++;
			if (rb(pos) == 0x00) break;
			if (rb(pos) == ':') { pos++; continue; }
			if (fn(line,pos)) return true;
			/* to the next statement: after ':', THEN or ELSE (as the ROM's scanner does) */
			const uint8_t first = rb(pos);
			if (first == TK_DATA) {
				const uint16_t save = tp;
				tp = pos;
				skip_statement();
				pos = tp;
				tp = save;
				continue;
			}
			if (first == TK_ELSE || first == TK_THEN) { pos++; continue; }
			if (first >= 0x80 && first != 0xFF) pos++;
			for (;;) {
				const uint8_t b = rb(pos);
				if (b == 0x00 || b == ':') break;
				if (b == TK_THEN || b == TK_ELSE) { pos++; break; }
				pos = step_element(pos);
			}
		}
		if (line == W_KBUF) return false;
		line = (uint16_t)(line + line_len(line));
		if (line_len(line) == 0) return false;
		pos = (uint16_t)(line + 4);
		while (is_space(rb(pos))) pos++;
		if (rb(pos) == '*') {	/* label: letter, count, rest */
			pos++;
			pos = (uint16_t)(pos + 2 + rb((uint16_t)(pos + 1)));
		}
	}
}

/* ------------------------------------------------------------------------------------- */
/* statements                                                                            */

static void stmt_print(bool printer);
static void stmt_input(bool line_input);
static void error_report(uint8_t code);
static bool stmt_on_play(void);
static bool snd_statement(void);
static void snd_token(uint8_t c);
static void stmt_list(bool printer);

static void exec_statement(void);

static void do_let(void) {
	cost(C_LET);
	VarRef r = var_ref();
	expect(OP_EQ);
	Value v = eval();
	set_var(r,v);
}

static void stmt_if(void) {
	cost(C_IF);
	Value v = eval();
	if (v.is_str()) throw BasicError(E_TYPE);
	const uint8_t t = getb();
	if (t != TK_THEN && t != TK_GOTO) throw BasicError(E_SYNTAX);
	if (v.num() != 0) {
		const uint8_t c = peek();
		if (c == 0x0E || c == 0x0D || c == '*') goto_line_ptr(parse_line_target());
		if (t == TK_GOTO) throw BasicError(E_SYNTAX);
		if (!at_end()) exec_statement();	/* the statement after THEN */
		return;
	}
	/* false: find the matching ELSE on this line */
	int depth = 0;
	for (;;) {
		const uint8_t b = rb(tp);
		if (b == 0x00) { tp = (uint16_t)(cur_line + line_len(cur_line) - 1); return; }
		if (b == TK_IF) depth++;
		else if (b == TK_ELSE) {
			if (depth == 0) {
				tp++;
				const uint8_t c = peek();
				if (c == 0x00) throw BasicError(E_SYNTAX);
				if (c == 0x0E || c == 0x0D || c == '*') goto_line_ptr(parse_line_target());
				exec_statement();
				return;
			}
			depth--;
		}
		/* step over one element */
		if (b == '"') { tp++; tp = str_body_end(tp); if (rb(tp) == '"') tp++; continue; }
		if (b == 0x0B || b == 0x0C || b == 0x0D || b == 0x0E || b == 0x1C) { tp += 3; continue; }
		if (b == 0x0F || b == 0xFF) { tp += 2; continue; }
		if (b == 0x1D) { tp += 5; continue; }
		if (b == 0x1F) { tp += 9; continue; }
		if (is_letter(b)) { tp = (uint16_t)(tp + 2 + rb((uint16_t)(tp + 1))); continue; }
		if (b == TK_DATA) { tp++; skip_statement(); continue; }
		tp++;
	}
}

static void stmt_gosub_to(uint16_t target,uint16_t trap) {
	const uint16_t f = cs_push(TK_GOSUB,8);
	ww((uint16_t)(f + 2),trap);
	ww((uint16_t)(f + 4),tp);
	ww((uint16_t)(f + 6),cur_line);
	goto_line_ptr(target);
}

static void stmt_return(void) {
	cost(C_RETURN);
	uint16_t f = rw(W_CSTKPTR);
	for (;;) {
		const uint8_t t = rb(f);
		if (t == 0) throw BasicError(E_RETURN_WO_GOSUB);
		if (t == TK_GOSUB) break;
		f = (uint16_t)(f + rb((uint16_t)(f + 1)));
	}
	const uint16_t trap = rw((uint16_t)(f + 2));
	const uint16_t rtp = rw((uint16_t)(f + 4));
	const uint16_t rline = rw((uint16_t)(f + 6));
	cs_pop(f);
	if (trap != 0) wb(trap,(uint8_t)(rb(trap) & ~1));
	if (!at_end()) goto_line_ptr(parse_line_target());
	cur_line = rline;
	running = (rline != W_KBUF);
	ww(W_LINEPTR,rline);
	ww(W_CURLINE,running ? line_num(rline) : 0xFFFF);
	tp = rtp;
	throw Jump();
}

/* the NEXT that closes the FOR at (line,pos): returns the key position (just after the
 * NEXT token, or after the comma for the outer loops of NEXT I,J) */
static bool find_matching(uint8_t open,uint8_t close,uint16_t &line,uint16_t &pos) {
	int depth = 1;
	uint16_t found_line = 0,found_pos = 0;
	const bool ok = scan_statements(line,pos,[&](uint16_t l,uint16_t p) {
		const uint8_t t = rb(p);
		if (t == open) { depth++; return false; }
		if (t != close) return false;
		uint16_t q = (uint16_t)(p + 1);
		if (close == TK_NEXT) {
			uint16_t save = tp;
			tp = q;
			if (at_end()) {
				if (--depth == 0) { found_line = l; found_pos = tp; tp = save; return true; }
				tp = save;
				return false;
			}
			for (;;) {
				skip_spaces();
				if (--depth == 0) { found_line = l; found_pos = tp; tp = save; return true; }
				Name nm = parse_name();
				(void)nm;
				if (!accept(',')) break;
			}
			tp = save;
			return false;
		}
		if (--depth == 0) { found_line = l; found_pos = q; return true; }
		return false;
	});
	if (ok) { line = found_line; pos = found_pos; }
	return ok;
}

/* the NEXT test: returns true when the loop continues */
static bool for_test(uint16_t f,bool step_first) {
	const uint8_t len = rb((uint16_t)(f + 1));
	const bool isint = (len == 0x12);
	if (step_first) cost(isint ? C_NEXT_INT : C_NEXT_SNG);
	const PhysPt var = ((PhysPt)rw((uint16_t)(f + 0x0C)) << 4) + rw((uint16_t)(f + 0x0A));
	if (isint) {
		int32_t v = (int16_t)mem_readw(var);
		const int16_t step = (int16_t)rw((uint16_t)(f + 0x0E));
		const int16_t lim = (int16_t)rw((uint16_t)(f + 0x10));
		if (step_first) {
			v += step;
			if (v < -32768 || v > 32767) throw BasicError(E_OVERFLOW);
			mem_writew(var,(uint16_t)v);
		}
		if (step < 0) return v >= lim;
		if (step == 0 && !step_first) return v != lim;
		return v <= lim;
	}
	uint8_t m[4];
	for (int i=0;i < 4;i++) m[i] = mem_readb(var + i);
	long double v = mbf_get_sng(m);
	for (int i=0;i < 4;i++) m[i] = rb((uint16_t)(f + 0x0E + i));
	const long double step = mbf_get_sng(m);
	for (int i=0;i < 4;i++) m[i] = rb((uint16_t)(f + 0x12 + i));
	const long double lim = mbf_get_sng(m);
	if (step_first) {
		bool ovf = false;
		v = round_sng(v + step,ovf);
		if (ovf) warn_overflow(E_OVERFLOW);
		mbf_put_sng(m,v);
		for (int i=0;i < 4;i++) mem_writeb(var + i,m[i]);
	}
	if (step < 0) return v >= lim;
	if (step == 0 && !step_first) return v != lim;	/* STEP 0 at FOR: runs unless at the limit */
	return v <= lim;
}


static void stmt_next(void);

static void stmt_for(void) {
	cost(C_FOR);
	const uint16_t vtp = tp;
	Name nm = parse_name();
	if (nm.type == T_STR || nm.type == T_DBL) throw BasicError(E_TYPE);
	VarRef r = simple_ref(nm);
	expect(OP_EQ);
	Value start = eval_num();
	if (getb() != TK_TO) throw BasicError(E_SYNTAX);
	Value lim = eval_num();
	Value step = Value::Int(1);
	if (accept(TK_STEP)) step = eval_num();
	end_of_statement();
	(void)vtp;

	/* find the NEXT */
	uint16_t nline = cur_line,npos = tp;
	if (!find_matching(TK_FOR,TK_NEXT,nline,npos)) throw BasicError(E_FOR_WO_NEXT);

	/* remove an older frame for the same variable (and everything above it) */
	for (uint16_t f=rw(W_CSTKPTR);rb(f) != 0;f = (uint16_t)(f + rb((uint16_t)(f + 1)))) {
		if (rb(f) == TK_GOSUB) break;
		if (rb(f) == TK_FOR && rw((uint16_t)(f + 0x0A)) == r.off && rw((uint16_t)(f + 0x0C)) == r.seg) {
			cs_pop(f);
			break;
		}
	}

	set_var(r,start);
	const bool isint = (r.type == T_INT);
	const uint16_t f = cs_push(TK_FOR,isint ? 0x12 : 0x16);
	ww((uint16_t)(f + 2),npos);
	ww((uint16_t)(f + 4),nline);
	ww((uint16_t)(f + 6),tp);
	ww((uint16_t)(f + 8),cur_line);
	ww((uint16_t)(f + 0x0A),r.off);
	ww((uint16_t)(f + 0x0C),r.seg);
	if (isint) {
		ww((uint16_t)(f + 0x0E),(uint16_t)to_int16(step));
		ww((uint16_t)(f + 0x10),(uint16_t)to_int16(lim));
	}
	else {
		uint8_t m[4];
		mbf_put_sng(m,to_type(step,T_SNG).f);
		for (int i=0;i < 4;i++) wb((uint16_t)(f + 0x0E + i),m[i]);
		mbf_put_sng(m,to_type(lim,T_SNG).f);
		for (int i=0;i < 4;i++) wb((uint16_t)(f + 0x12 + i),m[i]);
	}
	if (!for_test(f,false)) {
		/* not even once: continue after the NEXT */
		cs_pop(f);
		cur_line = nline;
		running = (nline != W_KBUF);
		ww(W_LINEPTR,nline);
		ww(W_CURLINE,running ? line_num(nline) : 0xFFFF);
		tp = npos;
		if (!at_end()) {
			Name skip = parse_name();
			(void)skip;
			if (accept(',')) stmt_next();
		}
		throw Jump();
	}
}

/* NEXT with the text pointer just after the NEXT token (or after a comma) */
static void stmt_next(void) {
	for (;;) {
		skip_spaces();
		const uint16_t key = tp;
		uint16_t f = rw(W_CSTKPTR);
		for (;;) {
			const uint8_t t = rb(f);
			if (t == 0 || t == TK_GOSUB) throw BasicError(E_NEXT_WO_FOR);
			if (t == TK_FOR && rw((uint16_t)(f + 2)) == key) break;
			f = (uint16_t)(f + rb((uint16_t)(f + 1)));
		}
		ww(W_CSTKPTR,f);	/* inner frames are dropped */
		if (!at_end()) { Name nm = parse_name(); (void)nm; }
		if (for_test(f,true)) {
			const uint16_t bline = rw((uint16_t)(f + 8));
			cur_line = bline;
			running = (bline != W_KBUF);
			ww(W_LINEPTR,bline);
			ww(W_CURLINE,running ? line_num(bline) : 0xFFFF);
			tp = rw((uint16_t)(f + 6));
			throw Jump();
		}
		cs_pop(f);
		if (!accept(',')) return;
	}
}

static void stmt_while(void) {
	cost(C_WHILE);
	const uint16_t cond = tp;
	uint16_t wline = cur_line,wpos = tp;
	skip_statement();
	if (!find_matching(TK_WHILE,TK_WEND,wline,wpos)) throw BasicError(E_WHILE_WO_WEND);
	tp = cond;
	Value v = eval_num();
	end_of_statement();
	/* an older frame of the same WHILE goes */
	for (uint16_t f=rw(W_CSTKPTR);rb(f) != 0;f = (uint16_t)(f + rb((uint16_t)(f + 1)))) {
		if (rb(f) == TK_GOSUB) break;
		if (rb(f) == TK_WHILE && rw((uint16_t)(f + 6)) == cond) { cs_pop(f); break; }
	}
	if (v.num() == 0) {
		cur_line = wline;
		running = (wline != W_KBUF);
		ww(W_LINEPTR,wline);
		ww(W_CURLINE,running ? line_num(wline) : 0xFFFF);
		tp = wpos;
		throw Jump();
	}
	const uint16_t f = cs_push(TK_WHILE,0x0A);
	ww((uint16_t)(f + 2),wpos);
	ww((uint16_t)(f + 4),wline);
	ww((uint16_t)(f + 6),cond);
	ww((uint16_t)(f + 8),cur_line);
}

static void stmt_wend(void) {
	cost(C_WEND);
	const uint16_t key = tp;
	uint16_t f = rw(W_CSTKPTR);
	for (;;) {
		const uint8_t t = rb(f);
		if (t == 0 || t == TK_GOSUB) throw BasicError(E_WEND_WO_WHILE);
		if (t == TK_WHILE && rw((uint16_t)(f + 2)) == key) break;
		f = (uint16_t)(f + rb((uint16_t)(f + 1)));
	}
	ww(W_CSTKPTR,f);
	const uint16_t cond = rw((uint16_t)(f + 6));
	const uint16_t wline = rw((uint16_t)(f + 8));
	const uint16_t save_line = cur_line;
	tp = cond;
	cur_line = wline;
	Value v = eval_num();
	if (v.num() != 0) {
		running = (wline != W_KBUF);
		ww(W_LINEPTR,wline);
		ww(W_CURLINE,running ? line_num(wline) : 0xFFFF);
		throw Jump();
	}
	cs_pop(f);
	cur_line = save_line;
	tp = key;
}

static void data_next_item(std::string &item,bool &quoted) {
	/* find the next DATA item from the DATA pointer */
	uint16_t line = rw(W_DATALINE),pos = rw(W_DATAPTR);
	if (pos == 0 || rb(pos) == 0x00 || rb(pos) == ':') {
		if (pos == 0) pos = (uint16_t)(line + 4);
		bool found = false;
		if (line_len(line) == 0) throw BasicError(E_OUT_OF_DATA);
		found = scan_statements(line,pos,[&](uint16_t,uint16_t p) { return rb(p) == TK_DATA; });
		if (!found) throw BasicError(E_OUT_OF_DATA);
		pos++;
	}
	else if (rb(pos) == ',') pos++;
	/* read one item */
	while (rb(pos) == ' ') pos++;
	item.clear();
	quoted = false;
	if (rb(pos) == '"') {
		quoted = true;
		pos++;
		for (const uint16_t e = str_body_end(pos);pos < e;) item += (char)rb(pos++);
		if (rb(pos) == '"') pos++;
		while (rb(pos) == ' ') pos++;
	}
	else {
		while (rb(pos) != ',' && rb(pos) != ':' && rb(pos) != 0x00) item += (char)rb(pos++);
		while (!item.empty() && item.back() == ' ') item.pop_back();
	}
	ww(W_DATALINE,line);
	ww(W_DATAPTR,pos);
}

static void stmt_read(void) {
	do {
		VarRef r = var_ref();
		std::string item;
		bool quoted;
		data_next_item(item,quoted);
		if (r.type == T_STR) set_var(r,Value::Str(item));
		else {
			Value v; bool ovf = false;
			if (item.empty()) v = Value::Int(0);
			else {
				const size_t used = parse_number(item.c_str(),v,ovf);
				size_t k = used;
				while (k < item.size() && item[k] == ' ') k++;
				if (used == 0 || k != item.size()) throw BasicError(E_SYNTAX);
			}
			set_var(r,v);
		}
	} while (accept(','));
}

static void stmt_restore(void) {
	if (at_end()) { ww(W_DATALINE,first_line()); ww(W_DATAPTR,0); return; }
	const uint16_t p = parse_line_target();
	ww(W_DATALINE,p);
	ww(W_DATAPTR,0);
}

static void stmt_dim(void) {
	do {
		Name nm = parse_name();
		const uint8_t close = (rb(tp) == '[') ? ']' : ')';
		if (rb(tp) != '(' && rb(tp) != '[') throw BasicError(E_SYNTAX);
		tp++;
		std::vector<uint16_t> dims;
		do {
			const int16_t n = eval_int();
			const int d = n + 1 - rw(W_OPTBASE);
			if (n < 0 || d <= 0) throw BasicError(E_ILLFUNC);
			dims.push_back((uint16_t)d);
		} while (accept(','));
		if (getb() != close) throw BasicError(E_SYNTAX);
		if (find_array(nm) != 0) throw BasicError(E_DUPDEF);
		create_array(nm,dims);
	} while (accept(','));
}

static void stmt_erase(void) {
	do {
		Name nm = parse_name();
		const uint16_t d = find_array(nm);
		if (d == 0) throw BasicError(E_ILLFUNC);
		const unsigned int L = (unsigned int)(nm.letter - 'A');
		const uint16_t bytes = arr_bytes(d);
		const uint16_t seg = arr_seg(d);
		const uint16_t size = arr_desc_size(d);
		const uint16_t paras = (uint16_t)((bytes + 15) >> 4);
		/* compact the array segments above it */
		const uint16_t next = rw(W_ARRNEXT);
		for (uint32_t i=0;i < ((uint32_t)(next - seg - paras) << 4);i++)
			mem_writeb(((PhysPt)seg << 4) + i,mem_readb(((PhysPt)(seg + paras) << 4) + i));
		ww(W_ARRNEXT,(uint16_t)(next - paras));
		/* remove the descriptor */
		const uint16_t end = rw(W_VAREND);
		for (uint16_t i=(uint16_t)(d + size);i < end;i++) vwb((uint16_t)(i - size),vrb(i));
		ww(W_VAREND,(uint16_t)(end - size));
		for (unsigned int k=L + 1;k <= 26;k++) vw((uint16_t)(VH_CTAB + 2 * k),(uint16_t)(vr((uint16_t)(VH_CTAB + 2 * k)) - size));
		/* fix the data segments of the arrays that moved down */
		const uint16_t cbase = vr(VH_CBASE);
		uint16_t p = (uint16_t)(cbase + vr(VH_CTAB));
		const uint16_t e = (uint16_t)(cbase + vr((uint16_t)(VH_CTAB + 52)));
		while (p < e) {
			const uint16_t sp = (uint16_t)(arr_dimp(p) + 2 + 2 * arr_ndims(p));
			if (vr(sp) > seg) vw(sp,(uint16_t)(vr(sp) - paras));
			p = (uint16_t)(p + arr_desc_size(p));
		}
	} while (accept(','));
}

static void stmt_deftype(uint8_t type) {
	do {
		const uint8_t a = peek();
		if (!is_letter(a) || rb((uint16_t)(tp + 1)) != 0) throw BasicError(E_SYNTAX);
		tp += 2;
		uint8_t b = a;
		if (accept(OP_SUB)) {
			b = peek();
			if (!is_letter(b) || rb((uint16_t)(tp + 1)) != 0 || b < a) throw BasicError(E_SYNTAX);
			tp += 2;
		}
		for (uint8_t c=a;c <= b;c++) wb((uint16_t)(W_DEFTYPE + (c - 'A')),type);
	} while (accept(','));
}

static void stmt_def(void) {
	if (accept(TK_SEG)) {
		if (accept(OP_EQ)) ww(W_DEFSEG,eval_addr());
		else ww(W_DEFSEG,rw(W_BASTOP));
		return;
	}
	if (accept(TK_USR)) {
		unsigned int n = 0;
		const uint8_t c = peek();
		if (c >= 0x10 && c <= 0x19) { n = (unsigned int)(c - 0x10); tp++; }
		expect(OP_EQ);
		const uint16_t a = eval_addr();
		ww((uint16_t)(W_USRTAB + 4 * n),a);
		ww((uint16_t)(W_USRTAB + 4 * n + 2),rw(W_DEFSEG));
		return;
	}
	if (!accept(TK_FN)) throw BasicError(E_SYNTAX);
	if (!running) throw BasicError(E_ILLDIRECT);
	Name nm = parse_name();
	const uint16_t key = find_simple(nm,(uint8_t)(nm.type | 0x40),true);
	const uint16_t val = (uint16_t)(key + 2 + padded(nm.rest.size()));
	vw(val,cur_line);
	vw((uint16_t)(val + 2),tp);
	skip_statement();
}

static bool stmt_on_trap(void);

static void stmt_on(void) {
	if (snd_installed() && stmt_on_play()) return;
	if (stmt_on_trap()) return;
	if (accept(TK_ERROR)) {
		if (getb() != TK_GOTO) throw BasicError(E_SYNTAX);
		const uint8_t c = peek();
		if ((c == 0x0E && rw((uint16_t)(tp + 1)) == 0) || c == 0x10) {
			tp += (c == 0x0E) ? 3 : 1;
			ww(W_ONERROR,0);
			if (rb(W_INERR)) throw BasicError((uint8_t)rw(W_ERR));
			return;
		}
		ww(W_ONERROR,parse_line_target());
		return;
	}
	const uint8_t n = eval_byte();
	const uint8_t t = getb();
	if (t != TK_GOTO && t != TK_GOSUB) throw BasicError(E_SYNTAX);
	unsigned int k = 1;
	for (;;) {
		if (k == n) {
			const uint16_t target = parse_line_target();
			/* the GOSUB returns after the whole statement */
			while (!at_end()) { if (accept(',')) { parse_line_target(); continue; } throw BasicError(E_SYNTAX); }
			if (t == TK_GOSUB) stmt_gosub_to(target,0);
			goto_line_ptr(target);
		}
		parse_line_target();
		if (!accept(',')) break;
		k++;
	}
}

/* ---- event traps (trap table at 0702h: {state, pending, word line pointer}) ---- */

enum : uint16_t {
	TRAP_STOP = 0x0702, TRAP_KEY = 0x0706, TRAP_HELP = 0x072E, TRAP_TIME = 0x0732,
	TRAP_PEN = 0x0736, TRAP_COM = 0x073A
};
enum : uint8_t { TS_OFF = 0x80, TS_ON = 0x40, TS_STOP = 0x20, TS_ACTIVE = 0x01 };

static int time_target = -1;		/* ON TIME$: seconds of the day */
static int time_last = -1;

static int now_seconds(void) {
	uint8_t t[6];
	bcd_time(t);
	auto b = [](uint8_t v) { return (int)((v >> 4) * 10 + (v & 15)); };
	return b(t[3]) * 3600 + b(t[4]) * 60 + b(t[5]);
}

/* KEY(n)/STOP/HELP/TIME$ ON|OFF|STOP */
static void trap_switch(uint16_t entry) {
	uint8_t s = rb(entry);
	if (accept(TK_ON)) s = (uint8_t)(TS_ON | (s & TS_ACTIVE));
	else if (accept(TK_OFF)) { s = TS_OFF; wb((uint16_t)(entry + 1),0); }
	else if (accept(TK_STOP)) { if (s & TS_ON) s = (uint8_t)(TS_STOP | (s & TS_ACTIVE)); }
	else throw BasicError(E_SYNTAX);
	wb(entry,s);
	if (entry >= TRAP_KEY && entry < TRAP_HELP) {
		/* function keys in the ON or STOP state raise events instead of their strings */
		const uint16_t rec = (uint16_t)(W_FKEYS + 18 * ((entry - TRAP_KEY) / 4));
		wb(rec,(uint8_t)((s & (TS_ON | TS_STOP)) ? (rb(rec) & 0x7F) : (rb(rec) | 0x80)));
	}
}

static uint16_t trap_target(void) {
	const uint8_t c = peek();
	if ((c == 0x0E && rw((uint16_t)(tp + 1)) == 0) || c == 0x10) { tp += (c == 0x0E) ? 3 : 1; return 0; }
	return parse_line_target();
}

/* ON STOP/KEY/HELP/TIME$/PEN/COM GOSUB */
static bool stmt_on_trap(void) {
	const uint8_t c = peek();
	uint16_t entry = 0;
	unsigned int count = 1;
	if (c == TK_STOP) { tp++; entry = TRAP_STOP; }
	else if (c == TK_KEY) { tp++; entry = TRAP_KEY; count = 10; }
	else if (c == TK_HELP) { tp++; entry = TRAP_HELP; }
	else if (c == TK_COM) { tp++; entry = TRAP_COM; count = 3; }
	else if (c == 0xFF && rb((uint16_t)(tp + 1)) == (0x80 | FN_PEN)) { tp += 2; entry = TRAP_PEN; }
	else if (c == 0xFF && rb((uint16_t)(tp + 1)) == (0x80 | FN_TIME)) {
		tp += 2;
		expect(OP_EQ);
		const std::string t = eval_str();
		int h,m,sec;
		if (t.size() != 8 || sscanf(t.c_str(),"%d:%d:%d",&h,&m,&sec) != 3 || h > 23 || m > 59 || sec > 59)
			throw BasicError(E_ILLFUNC);
		time_target = h * 3600 + m * 60 + sec;
		time_last = now_seconds();
		entry = TRAP_TIME;
	}
	else return false;
	if (getb() != TK_GOSUB) throw BasicError(E_SYNTAX);
	for (unsigned int i=0;i < count;i++) {
		if (i > 0 && !accept(',')) break;
		if (at_end() || peek() == ',') continue;
		ww((uint16_t)(entry + 4 * i + 2),trap_target());
	}
	return true;
}

/* at a statement boundary of a running program: take a pending event */
static void poll_traps(void) {
	if (!running) return;
	kb_pump();
	if (time_target >= 0) {
		const int now = now_seconds();
		const bool passed = (time_last <= now) ? (time_last < time_target && time_target <= now)
			: (time_target > time_last || time_target <= now);
		if (passed) { ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) | 0x1000)); time_target = -1; }
		time_last = now;
	}
	const uint16_t ev = rw(W_EVENTS);
	if ((ev & 0xD3FF) == 0) return;
	struct { uint16_t bit,entry; } map[13] = {
		{ 0x8000,TRAP_STOP },{ 0x4000,TRAP_HELP },{ 0x1000,TRAP_TIME }
	};
	for (unsigned int k=0;k < 10;k++) { map[3 + k].bit = (uint16_t)(0x0200 >> k); map[3 + k].entry = (uint16_t)(TRAP_KEY + 4 * k); }
	for (auto &m : map) {
		if (!(ev & m.bit)) continue;
		const uint8_t s = rb(m.entry);
		const uint16_t target = rw((uint16_t)(m.entry + 2));
		if (s & TS_OFF) {
			if (m.bit != 0x8000) ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) & ~m.bit));	/* STOP: Break */
			continue;
		}
		if (!(s & TS_ON) || (s & TS_ACTIVE) || target == 0) {
			if (m.bit == 0x8000 && !(s & (TS_ON | TS_STOP))) continue;
			continue;	/* stays pending */
		}
		ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) & ~m.bit));
		wb(m.entry,(uint8_t)(s | TS_ACTIVE));
		stmt_gosub_to(target,m.entry);
	}
}

/* the STOP key breaks only when ON STOP is not armed */
static bool stop_key_trapped(void) {
	return (rb(TRAP_STOP) & (TS_ON | TS_STOP)) != 0 && running;
}

static void stmt_error(void) {
	const int16_t n = eval_int();
	if (n < 1 || n > 255) throw BasicError(E_ILLFUNC);
	if (n >= 132 && n <= 134 && snd_allocated()) snd_error_raised = true;
	throw BasicError((uint8_t)n);
}

static void stmt_resume(void) {
	if (!rb(W_INERR)) throw BasicError(E_RESUME_WO_ERR);
	wb(W_INERR,0);
	ww(W_ERR,0);
	const uint8_t c = peek();
	if (c == 0x00 || c == ':' || (c == 0x0E && rw((uint16_t)(tp + 1)) == 0) || c == 0x10) {
		cur_line = err_line;
		running = (cur_line != W_KBUF);
		ww(W_LINEPTR,cur_line);
		ww(W_CURLINE,running ? line_num(cur_line) : 0xFFFF);
		tp = err_stmt;
		ww(W_CSTKPTR,err_cstk);
		throw Jump();
	}
	if (c == TK_NEXT) {
		cur_line = err_line;
		running = (cur_line != W_KBUF);
		ww(W_LINEPTR,cur_line);
		ww(W_CURLINE,running ? line_num(cur_line) : 0xFFFF);
		tp = err_stmt;
		ww(W_CSTKPTR,err_cstk);
		if (rb(tp) >= 0x80 && rb(tp) != 0xFF) tp++;
		skip_statement();
		throw Jump();
	}
	goto_line_ptr(parse_line_target());
}

static void stmt_swap(void) {
	VarRef a = var_ref();
	expect(',');
	VarRef b = var_ref();
	if (a.type != b.type) throw BasicError(E_TYPE);
	const unsigned int n = type_size(a.type);
	for (unsigned int i=0;i < n;i++) {
		const uint8_t x = mem_readb(a.addr() + i);
		mem_writeb(a.addr() + i,mem_readb(b.addr() + i));
		mem_writeb(b.addr() + i,x);
	}
}

static void stmt_locate(void) {
	cost(C_LOCATE);
	int x = -1,y = -1,cur = -1;
	if (!at_end() && peek() != ',') x = eval_byte();
	if (accept(',')) {
		if (!at_end() && peek() != ',') y = eval_byte();
		if (accept(',')) cur = eval_byte();
	}
	if (x < 0 && y < 0 && cur < 0) throw BasicError(E_MISSING_OP);
	if (x < 0) x = 0;
	if (y < 0) y = rw(W_CSRY);
	if (x > (int)rw(W_COLS) - 1) x = rw(W_COLS) - 1;
	if (y > (int)rw(W_LINES) - 1) y = rw(W_LINES) - 1;
	ww(W_CSRX,(uint16_t)x);
	ww(W_CSRY,(uint16_t)y);
	if (cur == 0) ww(W_CONFLAGS,(uint16_t)(rw(W_CONFLAGS) & ~0x8000));
	else if (cur == 1) ww(W_CONFLAGS,(uint16_t)(rw(W_CONFLAGS) | 0x8000));
}

static uint8_t text_attr(uint8_t code) {
	if (rw(W_CONFLAGS) & 0x2000) return (uint8_t)((code << 5) | 1);
	uint8_t a = (uint8_t)(code | 0x80);
	if (rw(W_ATTR) & 0x20) a |= 0x60;
	if (a & 1) a &= (uint8_t)~2;
	return (uint8_t)(a ^ 1);
}

static void lio_call(uint8_t intno,uint8_t ah);

static void stmt_color(void) {
	if (accept(OP_EQ)) {	/* COLOR=(palette,colour) */
		expect('(');
		const uint8_t p = eval_byte();
		expect(',');
		const uint16_t c = eval_addr();
		expect(')');
		/* digital mode: palettes and colours 0-7; analog: 0-15 and 0-0FFFh */
		const bool analog = rb(0x0A08) != 0;
		if (p > (analog ? 15 : 7) || c > (analog ? 0x0FFF : 7)) throw BasicError(E_ILLFUNC);
		wb(0x150A,p);
		ww(0x150B,c);
		lio_call(0xA4,0);
		return;
	}
	uint8_t v[5] = { 0xFF,0xFF,0xFF,0xFF,0xFF };
	for (unsigned int i=0;i < 5;i++) {
		if (i > 0 && !accept(',')) break;
		if (!at_end() && peek() != ',') v[i] = eval_byte();
	}
	if (v[0] != 0xFF) {
		if (v[0] > 7) throw BasicError(E_ILLFUNC);
		ww(W_ATTR,text_attr(v[0]));
	}
	for (unsigned int i=0;i < 5;i++) wb((uint16_t)(0x150A + i),v[i]);
	lio_call(0xA3,0);
}

static void stmt_console(void) {
	int start = rw(W_CONSTART),nlines = rw(W_CONEND) + 1 - rw(W_CONSTART);
	int fkey = (rw(W_CONFLAGS) & 0x4000) ? 1 : 0,colour = (rw(W_CONFLAGS) & 0x2000) ? 1 : 0;
	if (!at_end() && peek() != ',') start = eval_byte();
	if (accept(',')) {
		if (!at_end() && peek() != ',') nlines = eval_byte();
		if (accept(',')) {
			if (!at_end() && peek() != ',') fkey = eval_byte();
			if (accept(',')) colour = eval_byte();
		}
	}
	const int L = rw(W_LINES);
	if (nlines < 1 || nlines > 25 || start + 1 > L) throw BasicError(E_ILLFUNC);
	int end = start + nlines;
	if (end > L) end = L;
	if (end < start + 1) start = 0;
	ww(W_CONSTART,(uint16_t)start);
	ww(W_CONEND,(uint16_t)(end - 1));
	const bool oldf = (rw(W_CONFLAGS) & 0x4000) != 0;
	const bool oldc = (rw(W_CONFLAGS) & 0x2000) != 0;
	uint16_t fl = rw(W_CONFLAGS);
	if (fkey) {
		fl |= 0x4000;
		if (end >= L) { end--; if (start > end - 1) start = end - 1; if (start < 0) start = 0; }
	}
	else fl &= (uint16_t)~0x4000;
	if (colour) fl |= 0x2000; else fl &= (uint16_t)~0x2000;
	ww(W_CONFLAGS,fl);
	if ((colour != 0) != oldc) {
		if (colour) ww(W_ATTR,(uint16_t)((rw(W_ATTR) & 0xE0) | 1));
		else ww(W_ATTR,(mem_readb(0xA3FEA) & 0x40) ? 0x81 : 0xE1);
		ww(W_WTOP,(uint16_t)start);
		ww(W_WBOT,(uint16_t)(end - 1));
		con_cls();
	}
	if ((fkey != 0) != oldf) {
		if (fkey) con_draw_fkeys();
		else {
			const unsigned int row = rb(W_FKEYROW);
			for (unsigned int c=0;c < 80;c++) { mem_writew(0xA0000 + row * 0xA0 + c * 2,0x20); mem_writeb(0xA2000 + row * 0xA0 + c * 2,rb(W_CLRATTR)); }
		}
	}
	ww(W_WTOP,(uint16_t)start);
	ww(W_WBOT,(uint16_t)(end - 1));
	if (rw(W_CSRY) < start) ww(W_CSRY,(uint16_t)start);
	if (rw(W_CSRY) > end - 1) ww(W_CSRY,(uint16_t)(end - 1));
}

static void stmt_width(void) {
	if (accept(TK_LPRINT)) { const uint8_t w = eval_byte(); ww(W_LWIDTH,w ? w : 0x100); return; }	/* 0 = 256 */
	int c = rw(W_COLS),l = rw(W_LINES);
	if (!at_end() && peek() != ',') c = eval_byte();
	if (accept(',')) l = eval_byte();
	if ((c != 80 && c != 40) || (l != 25 && l != 20)) throw BasicError(E_ILLFUNC);
	ww(W_COLS,(uint16_t)c);
	ww(W_LINES,(uint16_t)l);
	con_reset_window();
	const uint16_t ax = reg_ax;
	reg_ah = 0x0D; CALLBACK_RunRealInt(0x18);
	reg_ah = 0x0A; reg_al = (uint8_t)((l == 20 ? 1 : 0) | (c == 40 ? 2 : 0) | 4);
	CALLBACK_RunRealInt(0x18);
	con_cls();
	reg_ah = 0x0C; CALLBACK_RunRealInt(0x18);
	reg_ax = ax;
}

static void stmt_key(void) {
	if (accept(TK_LIST)) {
		for (unsigned int k=0;k < 5;k++) {
			for (unsigned int j=0;j < 2;j++) {
				const uint16_t rec = (uint16_t)(W_FKEYS + 18 * (k + 5 * j));
				const unsigned int n = rb((uint16_t)(rec + 1));
				std::string s;
				for (unsigned int i=0;i < n;i++) s += (char)rb((uint16_t)(rec + 2 + i));
				if (j == 0) s.resize(16,' ');
				for (char ch : s) {
					const uint16_t save = rw(W_CONFLAGS);
					ww(W_CONFLAGS,(uint16_t)(save & ~0x80));
					con_putc((uint8_t)ch);
					ww(W_CONFLAGS,save);
				}
			}
			con_out("\r\n");
		}
		return;
	}
	if (accept('(')) {	/* KEY(n) ON|OFF|STOP */
		const uint8_t k = eval_byte();
		expect(')');
		if (k < 1 || k > 10) throw BasicError(E_ILLFUNC);
		trap_switch((uint16_t)(TRAP_KEY + 4 * (k - 1)));
		return;
	}
	if (accept(TK_ON) || accept(TK_OFF) || accept(TK_STOP)) return;
	const uint8_t n = eval_byte();
	if (n < 1 || n > 10) throw BasicError(E_ILLFUNC);
	expect(',');
	std::string s = eval_str();
	if (s.size() > 15) s.resize(15);
	const uint16_t rec = (uint16_t)(W_FKEYS + 18 * (n - 1));
	wb((uint16_t)(rec + 1),(uint8_t)s.size());
	for (unsigned int i=0;i < 16;i++) wb((uint16_t)(rec + 2 + i),i < s.size() ? (uint8_t)s[i] : (uint8_t)' ');
	con_draw_fkeys();
}


/* ---- the sound board ROM's BASIC extension: PLAY, VOICE, ON PLAY ---- */

/* the program text at p holds the variable-name form of word ("PLAY" = 'P' 03h "LAY");
 * a following type suffix is not looked at (as the ROM) */
static bool name_is(uint16_t p,const char *word) {
	const size_t n = strlen(word);
	while (is_space(rb(p))) p++;
	if (rb(p) != (uint8_t)word[0] || rb((uint16_t)(p + 1)) != n - 1) return false;
	for (size_t i=1;i < n;i++) if (rb((uint16_t)(p + 1 + i)) != (uint8_t)word[i]) return false;
	return true;
}

static uint16_t skip_name(uint16_t p) {
	while (is_space(rb(p))) p++;
	return (uint16_t)(p + 2 + rb((uint16_t)(p + 1)));
}

/* "=name;" in MML: an existing simple variable */
static bool mml_lookup(const std::string &name,uint8_t type,Value &out) {
	Name nm;
	nm.letter = (uint8_t)name[0];
	nm.rest = name.substr(1);
	nm.type = type != 0 ? type : rb((uint16_t)(W_DEFTYPE + (nm.letter - 'A')));
	const uint16_t key = find_simple(nm,nm.type,false);
	if (key == 0) return false;
	VarRef r;
	r.seg = rw(W_VSEG);
	r.off = (uint16_t)(key + 2 + padded(nm.rest.size()));
	r.type = nm.type;
	out = get_var(r);
	return true;
}

/* events while PLAY waits for the music (INT C5h): the STOP key ends the program without a
 * message and CONT is not possible (E800:155E with [1428] = 0); the music stops, the buffers
 * and voices stay */
static void play_poll(void) {
	kb_pump();
	if (stop_key_trapped()) return;
	if (break_pending()) {
		snd_break();
		cont_ok = false;
		throw BasicError(0xFE);
	}
}

/* an argument of PLAY ALLOC is left out before these bytes (CC00:19BE) */
static bool alloc_arg_empty(void) {
	const uint8_t c = peek();
	if (c == ',' || c == 0x00 || c == ':' || c == '#' || c == ';') return true;
	if (c >= 0x80 && c != TK_FN && c != TK_NOT && c != TK_USR && c < 0xF0) return true;
	return false;
}

static void stmt_play(void) {
	snd_engaged();
	tp = skip_name(tp);
	if (at_end()) throw BasicError(E_SYNTAX);
	if (accept(TK_ON)) { snd_play_switch(0); return; }
	if (accept(TK_OFF)) { snd_play_switch(1); return; }
	if (accept(TK_STOP)) { snd_play_switch(2); return; }
	if (name_is(tp,"ALLOC")) {
		tp = skip_name(tp);
		std::vector<int> args;
		for (;;) {
			args.push_back(alloc_arg_empty() ? 0 : eval_int());
			if (!accept(',')) break;
			if (args.size() == 6) throw BasicError(E_SYNTAX);
		}
		snd_play_alloc(args);
		return;
	}
	if (peek() == '#') {
		/* PLAY #k: a one-digit constant 0-2 */
		tp++;
		const uint8_t d = getb();
		if (d < 0x10 || d > 0x19) throw BasicError(E_SYNTAX);
		if (d > 0x12) throw BasicError(E_ILLFUNC);
		if (!accept(',')) throw BasicError(E_SYNTAX);
		snd_play_mode(d - 0x10);
	}
	snd_play_begin(mml_lookup);
	for (unsigned int ch=0;;ch++) {
		if (ch == 6) throw BasicError(E_SYNTAX);
		if (peek() != ',') {
			const Value v = eval();
			if (!v.is_str()) throw BasicError(E_TYPE);
			snd_play_arg(ch,v.s);
		}
		if (!accept(',')) break;
	}
	snd_play_finish(play_poll);
}

/* VOICE n,A% / VOICE COPY n,A%: the array A% (named without parentheses) */
static uint16_t voice_array_arg(void) {
	expect(',');
	if (!is_letter(peek())) throw BasicError(E_SYNTAX);
	Name nm = parse_name();
	if (peek() == '(' || peek() == '[') throw BasicError(E_SYNTAX);
	const uint16_t d = find_array(nm);
	if (d == 0) throw BasicError(E_SYNTAX);
	if (arr_bytes(d) < 100) throw BasicError(E_ILLFUNC);
	return arr_seg(d);
}

static void stmt_voice(void) {
	snd_engaged();
	tp = skip_name(tp);
	snd_check_allocated();
	if (at_end()) throw BasicError(E_SYNTAX);
	if (accept(0x85)) {	/* COPY */
		const int16_t n = eval_int();
		if (n < 0 || n > 81) throw BasicError(E_ILLFUNC);
		snd_voice_copy((unsigned int)n,voice_array_arg());
		return;
	}
	if (name_is(tp,"LFO")) {
		tp = skip_name(tp);
		const int16_t ch = eval_int();
		if (ch < 0 || ch > 6) throw BasicError(E_ILLFUNC);
		static const int lo[6] = { 0,0,0,-128,-128,0 },hi[6] = { 5,255,0x3FFF,127,127,15 };
		if (at_end()) throw BasicError(E_MISSING_OP);
		for (unsigned int k=0;k < 6;k++) {
			if (at_end()) break;
			if (!accept(',')) throw BasicError(E_SYNTAX);
			if (peek() == ',' || at_end()) continue;
			const int16_t v = eval_int();
			if (v < lo[k] || v > hi[k]) throw BasicError(E_ILLFUNC);
			snd_voice_lfo((unsigned int)ch,k,v);
		}
		return;
	}
	if (name_is(tp,"REG")) {
		tp = skip_name(tp);
		const uint16_t r = (uint16_t)eval_int();
		if (r > 255) throw BasicError(E_ILLFUNC);
		expect(',');
		const uint16_t v = (uint16_t)eval_int();
		if (v > 255) throw BasicError(E_ILLFUNC);
		snd_voice_reg((uint8_t)r,(uint8_t)v);
		return;
	}
	if (name_is(tp,"INIT")) {
		tp = skip_name(tp);
		snd_voice_init();
		return;
	}
	const int16_t n = eval_int();
	if (n < 0 || n > 81) throw BasicError(E_ILLFUNC);
	snd_voice_array((unsigned int)n,voice_array_arg());
}

/* STATUS PLAY(n) (CC00:17E5): bytes queued */
static int16_t snd_status_play(void) {
	if (!name_is(tp,"PLAY")) throw BasicError(E_SYNTAX);
	tp = skip_name(tp);
	expect('(');
	const int16_t n = eval_int();
	expect(')');
	if (n == 7 || n == 8) throw BasicError(E_SYNTAX);
	if (n > 8) throw BasicError(E_ILLFUNC);
	return (int16_t)snd_queued(n);
}

/* a statement starting with a name: PLAY and VOICE belong to the extension */
static bool snd_statement(void) {
	if (name_is(tp,"PLAY")) { stmt_play(); return true; }
	if (name_is(tp,"VOICE")) { stmt_voice(); return true; }
	return false;
}

/* ON PLAY(n,m) GOSUB line (CC00:15A7) */
static bool stmt_on_play(void) {
	if (!name_is(tp,"PLAY")) return false;
	uint16_t q = skip_name(tp);
	while (is_space(rb(q))) q++;
	if (rb(q) != '(') return false;
	tp = (uint16_t)(q + 1);
	const int16_t n = eval_int();
	if (n > 8) throw BasicError(E_ILLFUNC);
	expect(',');
	const int16_t m = eval_int();
	if (m < 0) throw BasicError(E_ILLFUNC);
	expect(')');
	if (getb() != TK_GOSUB) throw BasicError(E_SYNTAX);
	const uint8_t c = peek();
	if ((c == 0x0E && rw((uint16_t)(tp + 1)) == 0) || c == 0x10) {
		tp += (c == 0x0E) ? 3 : 1;
		snd_on_play(n,m,0,true);
		return true;
	}
	snd_on_play(n,m,parse_line_target(),false);
	return true;
}

/* ROM statements the extension acts on first (CC00:028B) */
static void snd_token(uint8_t c) {
	switch (c) {
		case TK_ON: case TK_CLEAR: snd_engaged(); if (c == TK_CLEAR) snd_clear(); break;
		case TK_END: snd_end(); break;
		case TK_STOP: {
			const uint8_t n = rb((uint16_t)(tp + 1));
			if (n == 0 || n == ':') snd_stop_stmt();
			break;
		}
		case TK_CONT: if (cont_ok) snd_cont(); break;
		case TK_RUN: case TK_CHAIN: case TK_LOAD: case TK_NEW: snd_run(); break;
		default: break;
	}
}

static void stmt_beep(void) {
	if (at_end()) { con_putc(0x07); return; }
	const int16_t n = eval_int();
	IO_WriteB(0x37,n ? 0x06 : 0x07);
}

static void stmt_poke(void) {
	const uint16_t a = eval_addr();
	expect(',');
	const uint8_t v = eval_byte();
	mem_writeb(((PhysPt)rw(W_DEFSEG) << 4) + a,v);
}

static void stmt_out(void) {
	const uint16_t a = eval_addr();
	expect(',');
	const uint8_t v = eval_byte();
	IO_WriteB(a,v);
}

static void stmt_wait(void) {
	const uint16_t a = eval_addr();
	expect(',');
	const uint8_t m = eval_byte();
	uint8_t x = 0;
	if (accept(',')) x = eval_byte();
	while (((IO_ReadB(a) ^ x) & m) == 0) idle();
}

static void stmt_call(void) {
	/* CALL var[(arguments)]: var is a simple variable holding the offset (anotgen: CALL SYS(WK(MP))) */
	VarRef r = simple_ref(parse_name());
	const uint16_t addr = (uint16_t)to_int16(get_var(r));
	const uint16_t cstk = rw(W_CSTKPTR);
	unsigned int argc = 0;
	if (accept('(')) {
		do {
			VarRef a = var_ref();
			const uint16_t p = (uint16_t)(rw(W_CSTKPTR) - 4);
			if (p < rw(W_STKTOP)) throw BasicError(E_OUT_OF_MEMORY);
			ww(p,a.off);
			ww((uint16_t)(p + 2),a.seg);
			ww(W_CSTKPTR,p);
			argc++;
		} while (accept(','));
		expect(')');
	}
	end_of_statement();
	mem_writew(0x30C,addr);
	mem_writew(0x30E,rw(W_DEFSEG));
	const uint16_t save_ds = SegValue(ds),save_es = SegValue(es);
	reg_ax = (uint16_t)argc;
	reg_bx = rw(W_CSTKPTR);
	reg_dx = rw(W_VSEG);
	SegSet16(ds,st.ds);
	SegSet16(es,st.ds);
	CALLBACK_RunRealInt(0xC3);
	SegSet16(ds,save_ds);
	SegSet16(es,save_es);
	ww(W_CSTKPTR,cstk);
}

/* CLEAR [dummy][,[memory top][,[control stack size][,array area size]]] (238Fh)
 *   memory top: segment, <= physical top and >= VSEG + C0h; VSEG then gets
 *               80h + min((top - VSEG - 80h) / 2, F7Fh) paragraphs and the rest is array space
 *   control stack size: bytes below the top of BASIC's data segment; the CPU stack moves down
 *               with it and the program text must still fit
 *   array area size: paragraphs, >= 20h; VSEG keeps at least A0h paragraphs and at most FFFh
 * Games keep machine code or data above the memory top (anotgen CLEAR ,&H7FFF and
 * mapchr at 8000:0000, gaiflame CLEAR ,&H1E00, uruma CLEAR ,&H7F00,512,32). */
static void stmt_clear(void) {
	uint16_t top = rw(W_BASTOP),cstk = rw(W_STKTOP),txtlim = rw(W_TXTLIM),bnd = rw(W_VSEGBND);
	const uint16_t vseg = rw(W_VSEG);

	if (!at_end() && peek() != ',') eval_addr();	/* ignored */
	if (accept(',')) {
		if (!at_end() && peek() != ',') {
			const uint16_t a = eval_addr();
			if (a == 0 || a > rw(W_MEMTOP) || a < vseg + 0xC0u) throw BasicError(E_ILLFUNC);
			top = a;
			uint16_t half = (uint16_t)((top - vseg - 0x80u) >> 1);
			if (half >= 0xF80) half = 0xF7F;
			bnd = (uint16_t)(vseg + 0x80u + half);
		}
		if (accept(',')) {
			if (!at_end() && peek() != ',') {
				const uint16_t b = eval_addr();
				if (b <= 1 || b > rw(W_CSTKTOP)) throw BasicError(E_ILLFUNC);
				const uint16_t ncstk = (uint16_t)(rw(W_CSTKTOP) - b);
				const uint16_t cpu = (uint16_t)(rw(W_STKTOP) - rw(W_TXTLIM));
				if (ncstk < cpu || (uint16_t)(ncstk - cpu) < (uint32_t)rw(W_TXTEND) + 2u) throw BasicError(E_ILLFUNC);
				cstk = ncstk;
				txtlim = (uint16_t)(ncstk - cpu);
			}
			if (accept(',')) {
				const uint16_t c = eval_addr();
				if (c == 0 || c < 0x20 || c >= (uint16_t)(top - vseg)) throw BasicError(E_ILLFUNC);
				const uint16_t rest = (uint16_t)(top - vseg - c);
				if (rest > 0xFFF) bnd = (uint16_t)(vseg + 0xFFF);
				else {
					bnd = (uint16_t)(top - c);
					if ((uint16_t)(bnd - vseg) < 0xA0) throw BasicError(E_ILLFUNC);
				}
			}
		}
	}
	end_of_statement();

	ww(W_BASTOP,top);
	ww(W_STKTOP,cstk);
	ww(W_TXTLIM,txtlim);
	ww(W_VSEGBND,bnd);
	set_vseg_size(true);
	clear_vars();
}

static void set_var_in_place(const VarRef &r,const std::string &old,const std::string &v);

static void stmt_mid_assign(void) {
	expect('(');
	VarRef r = var_ref();
	if (r.type != T_STR) throw BasicError(E_TYPE);
	expect(',');
	const uint8_t p = eval_byte();
	unsigned int n = 255;
	if (accept(',')) n = eval_byte();
	expect(')');
	expect(OP_EQ);
	std::string rep = eval_str();
	if (p == 0) throw BasicError(E_ILLFUNC);
	std::string s = get_var(r).s;
	if (p > s.size()) throw BasicError(E_ILLFUNC);
	n = std::min<unsigned int>(n,(unsigned int)rep.size());
	n = std::min<unsigned int>(n,(unsigned int)(s.size() - (p - 1)));
	const std::string old = s;
	s.replace(p - 1,n,rep.substr(0,n));
	set_var_in_place(r,old,s);	/* changes the string where it is, also in a FIELD buffer */
}

/* the range of DELETE and CHAIN ... DELETE (E800:24D4): a, a-b or -b, and then only the end of the
 * line (a ":" may come before it, another statement may not); nothing or "a-" is an illegal function
 * call */
static void parse_line_range(uint16_t &a,uint16_t &b) {
	auto line_end = [](void) -> bool {
		if (peek() != ':') return rb(tp) == 0x00;
		const uint16_t s = tp++;
		const bool e = peek() == 0x00;
		tp = s;
		return e;
	};
	a = 0;
	if (line_end()) throw BasicError(E_ILLFUNC);
	if (!accept(OP_SUB)) {
		a = parse_line_number();
		if (!accept(OP_SUB)) b = a;
		else if (line_end()) throw BasicError(E_ILLFUNC);
		else if (peek() == OP_SUB) throw BasicError(E_SYNTAX);
		else b = parse_line_number();
	}
	else {
		if (line_end()) throw BasicError(E_ILLFUNC);
		if (peek() == OP_SUB) throw BasicError(E_SYNTAX);
		b = parse_line_number();
	}
	if (!line_end()) throw BasicError(E_SYNTAX);
}

/* the last line must exist ("Undefined line number"), the first one need not */
static void delete_lines(uint16_t a,uint16_t b) {
	bool exact;
	find_line(b,exact);
	if (!exact) throw BasicError(E_UNDEF_LINE);
	if (a > b) throw BasicError(E_ILLFUNC);
	uint16_t p = find_line(a,exact);
	while (line_len(p) != 0 && line_num(p) <= b) {
		const uint16_t len = line_len(p);
		const uint16_t end = rw(W_TXTEND);
		text_move(p,(uint16_t)(p + len),(uint16_t)(end + 2 - (p + len)));
		ww(W_TXTEND,(uint16_t)(end - len));
	}
}

static void stmt_delete(void) {
	uint16_t a,b;
	parse_line_range(a,b);
	end_of_statement();
	delete_lines(a,b);
	clear_vars();
	throw BasicError(0xFE);	/* back to the command level (E800:2533) */
}

/* RENUM [new][,[old][,inc]] */
static void stmt_renum(void) {
	uint16_t nw = 10,old = 0,inc = 10;
	if (!at_end() && peek() != ',') nw = parse_line_number();
	if (accept(',')) {
		if (!at_end() && peek() != ',') old = parse_line_number();
		if (accept(',')) {
			const int16_t i = eval_int();
			if (i <= 0) throw BasicError(E_ILLFUNC);
			inc = (uint16_t)i;
		}
	}
	end_of_statement();
	/* the new numbers must stay in order and in range */
	std::vector<std::pair<uint16_t,uint16_t> > map;
	uint16_t prev = 0;
	bool first = true;
	uint32_t n = nw;
	for (uint16_t p=first_line();line_len(p) != 0;p = (uint16_t)(p + line_len(p))) {
		if (line_num(p) < old) { prev = line_num(p); first = false; continue; }
		if (n > 65529 || (!first && n <= prev)) throw BasicError(E_ILLFUNC);
		map.push_back(std::make_pair(line_num(p),(uint16_t)n));
		prev = (uint16_t)n;
		first = false;
		n += inc;
	}
	/* line references */
	for (uint16_t p=first_line();line_len(p) != 0;p = (uint16_t)(p + line_len(p))) {
		const uint16_t end = (uint16_t)(p + line_len(p) - 1);
		uint16_t q = (uint16_t)(p + 4);
		while (q < end) {
			const uint8_t b = rb(q);
			if (b == 0x00) break;	/* REM */
			if (b == TK_DATA) { while (q < end && rb(q) != ':') { if (rb(q) == '"') { q++; q = str_body_end(q,end); } q++; } continue; }
			if (b == 0x0E) {
				const uint16_t v = rw((uint16_t)(q + 1));
				bool found = false;
				for (const auto &m : map) if (m.first == v) { ww((uint16_t)(q + 1),m.second); found = true; break; }
				if (!found) {
					bool exact;
					find_line(v,exact);
					if (!exact) {
						char t[48];
						snprintf(t,sizeof(t),"Undefined line %u in %u\r\n",v,line_num(p));
						con_out(t);
					}
				}
			}
			q = step_element(q);
		}
	}
	size_t k = 0;
	for (uint16_t p=first_line();line_len(p) != 0;p = (uint16_t)(p + line_len(p)))
		if (k < map.size() && line_num(p) == map[k].first) ww((uint16_t)(p + 2),map[k++].second);
	clear_vars();
}

static void stmt_auto(void) {
	uint16_t a = 10,inc = 10;
	if (!at_end() && peek() != ',') a = parse_line_number();
	if (accept(',')) inc = (uint16_t)eval_int();
	ww(W_AUTONEXT,a);
	ww(W_AUTOINC,inc);
	wb(W_AUTO,1);
}

/* ---- PRINT ---- */

struct OpenFile;
static OpenFile *out_file_ptr(void);
static void file_out(OpenFile *f,const std::string &s);
static bool edit_line(const std::string &raw);

/* ---- printer (E800:657E) ---- */

/* INT 1Ah AH=30h with ES:BX = DS:off, CX = n bytes; while the BIOS reports a busy printer (AH not 0 or
 * 3Eh) it is called again for the rest, with the STOP key checked in between */
static void lpt_send(uint16_t off,uint16_t n) {
	const uint16_t oes = SegValue(es),obx = reg_bx,ocx = reg_cx,oax = reg_ax;
	uint16_t bx = off,cx = n;
	for (;;) {
		SegSet16(es,st.ds);
		reg_bx = bx; reg_cx = cx;
		reg_ah = 0x30;
		CALLBACK_RunRealInt(0x1A);
		const uint8_t r = reg_ah;
		bx = reg_bx; cx = reg_cx;
		SegSet16(es,oes); reg_bx = obx; reg_cx = ocx; reg_ax = oax;
		if (r == 0x00 || r == 0x3E) return;
		kb_pump();
		if (!stop_key_trapped() && break_pending()) { cont_ok = false; throw BasicError(0xFC); }
		idle();
	}
}

/* one character: CR sets LPOS to 0, control characters leave it, others count; past WIDTH LPRINT a
 * CR LF goes first (not with 255) and LPOS starts again at 1 */
static void lpt_char(uint8_t c) {
	wb(W_LPTBUF,c);
	unsigned int col = (c == 0x0D) ? 0u : (unsigned int)rw(W_LPOS) + (c > 0x0D ? 1u : 0u);
	if (col > rw(W_LWIDTH)) {
		if (rw(W_LWIDTH) != 0xFF) {
			wb(W_LPTBUF,0x0D); lpt_send(W_LPTBUF,1);
			wb(W_LPTBUF,0x0A); lpt_send(W_LPTBUF,1);
			wb(W_LPTBUF,c);
		}
		col = 1;
	}
	ww(W_LPOS,(uint16_t)col);
	lpt_send(W_LPTBUF,1);
}

/* E800:3DB8: a CR LF to the printer if LPOS is not 0 (before "Ok", COPY, MON) */
static void lpt_endline(void) {
	if (rw(W_LPOS) == 0) return;
	lpt_char(0x0D);
	lpt_char(0x0A);
}

static void print_out(const std::string &s,bool printer) {
	cost(C_CHAR_OUT * (unsigned int)s.size());
	if (OpenFile *f = out_file_ptr()) { file_out(f,s); return; }
	if (printer) {
		for (const char ch : s) lpt_char((uint8_t)ch);
		return;
	}
	const unsigned int sc = con_scrolls;
	con_out(s);
	cost(C_SCROLL * (con_scrolls - sc));
}

/* ------------------------------------------------------------------------------------- */
/* graphics: parameter block at DS:150Ah, LIO interrupts A0h-AFh (N88-BASIC.md, App. B 3) */

enum : uint16_t {
	G_PARAM = 0x150A,	/* LIO parameter block */
	G_LASTX = 0x14FE,	/* last point, physical */
	G_LASTY = 0x1500,
	G_TILE = 0x1A40,	/* tile strings are copied here for the LIO */
	L_MODE = 0x0620,	/* LIO work area: screen mode */
	L_VX1 = 0x062E, L_VY1 = 0x0630, L_VX2 = 0x0632, L_VY2 = 0x0634
};

static bool window_on = false;
static long double win[4] = { 0,0,0,0 };		/* WINDOW (x1,y1)-(x2,y2) */
static long double last_wx = 0,last_wy = 0;	/* last point in window units */

static void lio_call(uint8_t intno,uint8_t ah = 0) {
	const uint16_t ods = SegValue(ds),oes = SegValue(es);
	const uint16_t obx = reg_bx,oax = reg_ax;
	SegSet16(ds,st.ds);
	SegSet16(es,st.ds);
	reg_bx = G_PARAM;
	reg_ah = ah;
	CALLBACK_RunRealInt(intno);
	const uint8_t r = reg_ah;
	SegSet16(ds,ods); SegSet16(es,oes);
	reg_bx = obx; reg_ax = oax;
	if (r != 0) throw BasicError(r);
}

static void gp_b(unsigned int o,uint8_t v) { wb((uint16_t)(G_PARAM + o),v); }
static void gp_w(unsigned int o,uint16_t v) { ww((uint16_t)(G_PARAM + o),v); }

static int16_t to_coord(long double v) {
	const long double r = v < 0 ? -floorl(-v + 0.5L) : floorl(v + 0.5L);
	if (r < -32768.0L || r > 32767.0L) throw BasicError(E_OVERFLOW);
	return (int16_t)r;
}

static long double scale_x(void) {
	return (long double)((int16_t)rw(L_VX2) - (int16_t)rw(L_VX1)) / (win[2] - win[0]);
}
static long double scale_y(void) {
	return (long double)((int16_t)rw(L_VY2) - (int16_t)rw(L_VY1)) / (win[3] - win[1]);
}

/* window units -> physical */
static void to_physical(long double wx,long double wy,int &px,int &py) {
	if (window_on) { wx = (wx - win[0]) * scale_x(); wy = (wy - win[1]) * scale_y(); }
	px = to_coord(wx + (int16_t)rw(L_VX1));
	py = to_coord(wy + (int16_t)rw(L_VY1));
}

/* [STEP](x,y): physical coordinates, the last point updated */
static void gfx_point(int &px,int &py) {
	const bool step = accept(TK_STEP);
	expect('(');
	long double x = eval_num().num();
	expect(',');
	long double y = eval_num().num();
	expect(')');
	if (step) { x += last_wx; y += last_wy; }
	last_wx = x; last_wy = y;
	to_physical(x,y,px,py);
	ww(G_LASTX,(uint16_t)px);
	ww(G_LASTY,(uint16_t)py);
}

static bool param_given(void) { return !at_end() && peek() != ','; }

/* the palette argument: FFh = default */
static uint8_t opt_palette(void) {
	if (!param_given()) return 0xFF;
	return eval_byte();
}

/* a tile string for LINE/PAINT: copied to DS:G_TILE */
static uint8_t put_tile(const std::string &t,unsigned int at = 0) {
	if (t.empty()) throw BasicError(E_ILLFUNC);
	for (size_t i=0;i < t.size();i++) wb((uint16_t)(G_TILE + at + i),(uint8_t)t[i]);
	return (uint8_t)t.size();
}

static void reset_window(void) {
	window_on = false;
	last_wx = last_wy = 0;
	ww(G_LASTX,(uint16_t)rw(L_VX1));
	ww(G_LASTY,(uint16_t)rw(L_VY1));
}

static void gfx_init(void) {
	/* the LIO entry points from its module header at F990:0000 */
	const PhysPt h = 0xF9900;
	const uint16_t n = mem_readw(h);
	if (n > 0 && n <= 0x20) {
		for (uint16_t i=0;i < n;i++) {
			const uint16_t v = mem_readw(h + 4 + 4u * i),o = mem_readw(h + 6 + 4u * i);
			RealSetVec((uint8_t)v,RealMake(0xF990,o));
		}
	}
	for (PhysPt a=0xA8000;a < 0xB8000;a++) mem_writeb(a,0);
	lio_call(0xA0);
	reset_window();
}

static void stmt_screen(void) {
	uint8_t v[4] = { 0xFF,0xFF,0xFF,0xFF };
	for (unsigned int i=0;i < 4;i++) {
		if (i > 0 && !accept(',')) break;
		if (param_given()) v[i] = eval_byte();
	}
	for (unsigned int i=0;i < 4;i++) gp_b(i,v[i]);
	lio_call(0xA1);
	reset_window();
}

static void stmt_pset(bool preset) {
	int x,y;
	gfx_point(x,y);
	uint8_t pal = 0xFF;
	if (accept(',')) pal = opt_palette();
	gp_w(0,(uint16_t)x); gp_w(2,(uint16_t)y); gp_b(4,pal);
	lio_call(0xA6,preset ? 2 : 1);
}

static void stmt_line(void) {
	int x1,y1,x2,y2;
	if (peek() == OP_SUB) { x1 = (int16_t)rw(G_LASTX); y1 = (int16_t)rw(G_LASTY); }
	else gfx_point(x1,y1);
	expect(OP_SUB);
	gfx_point(x2,y2);
	uint8_t pal = 0xFF,type = 0,sw = 0;
	uint16_t style = 0;
	uint8_t tlen = 0;
	if (accept(',')) {
		pal = opt_palette();
		if (accept(',')) {
			if (peek() == 'B') {
				const uint8_t len = rb((uint16_t)(tp + 1));
				if (len == 0) { type = 1; tp += 2; }
				else if (len == 1 && rb((uint16_t)(tp + 2)) == 'F') { type = 2; tp += 3; }
				else throw BasicError(E_SYNTAX);
			}
			if (accept(',')) {
				Value v = eval();
				if (v.is_str()) {
					if (type != 2) throw BasicError(E_TYPE);
					tlen = put_tile(v.s);
					sw = 2;
				}
				else { style = (uint16_t)to_int16(v); sw = 1; }
			}
		}
	}
	gp_w(0,(uint16_t)x1); gp_w(2,(uint16_t)y1); gp_w(4,(uint16_t)x2); gp_w(6,(uint16_t)y2);
	gp_b(8,pal); gp_b(9,type); gp_b(0x0A,sw); gp_w(0x0B,style);
	gp_b(0x0D,tlen); gp_w(0x0E,G_TILE); gp_w(0x10,st.ds);
	lio_call(0xA7);
}

static void stmt_circle(void) {
	int cx,cy;
	gfx_point(cx,cy);
	expect(',');
	long double r = eval_num().num();
	uint8_t pal = 0xFF,flags = 0,fpal = 0xFF;
	bool have_start = false,have_end = false;
	long double a0 = 0,a1 = 0;
	long double ratio = (rb(L_MODE) < 2) ? 0.5L : 1.0L;
	if (accept(',')) {
		pal = opt_palette();
		if (accept(',')) {
			if (param_given()) { a0 = eval_num().num(); have_start = true; }
			if (accept(',')) {
				if (param_given()) { a1 = eval_num().num(); have_end = true; }
				if (accept(',')) {
					if (param_given()) ratio = eval_num().num();
					if (accept(',')) {
						if (!(peek() == 'F' && rb((uint16_t)(tp + 1)) == 0)) throw BasicError(E_SYNTAX);
						tp += 2;
						flags |= 0x20;
						if (accept(',')) {
							Value v = eval();
							if (v.is_str()) { fpal = put_tile(v.s); flags |= 0x40; }
							else fpal = (uint8_t)to_int16(v);
						}
					}
				}
			}
		}
	}
	if (ratio < 0) throw BasicError(E_ILLFUNC);
	long double rx,ry;
	if (window_on) r *= scale_x();
	if (ratio < 1) { rx = r; ry = r * ratio; } else { ry = r; rx = (ratio == 0) ? r : r / ratio; }
	const long double twopi = 6.283185307179586L;
	if (have_start && (fabsl(a0) > twopi)) throw BasicError(E_ILLFUNC);
	if (have_end && (fabsl(a1) > twopi)) throw BasicError(E_ILLFUNC);
	int sx = 0,sy = 0,ex = 0,ey = 0;
	if (have_start) {
		flags |= 1;
		if (a0 < 0) { flags |= 2; a0 = -a0; }
		sx = to_coord(cx + rx * cosl(a0)); sy = to_coord(cy - ry * sinl(a0));
	}
	if (have_end) {
		flags |= 4;
		if (a1 < 0) { flags |= 8; a1 = -a1; }
		ex = to_coord(cx + rx * cosl(a1)); ey = to_coord(cy - ry * sinl(a1));
	}
	if (have_start && have_end && fmodl(fabsl(a0 - a1),twopi) == 0) flags |= 0x10;
	gp_w(0,(uint16_t)cx); gp_w(2,(uint16_t)cy); gp_w(4,(uint16_t)to_coord(rx)); gp_w(6,(uint16_t)to_coord(ry));
	gp_b(8,pal); gp_b(9,flags);
	gp_w(0x0A,(uint16_t)sx); gp_w(0x0C,(uint16_t)sy); gp_w(0x0E,(uint16_t)ex); gp_w(0x10,(uint16_t)ey);
	gp_b(0x12,fpal); gp_w(0x13,G_TILE); gp_w(0x15,st.ds);
	lio_call(0xA8);
}

static void check_in_view(int x,int y) {
	if (x < (int16_t)rw(L_VX1) || x > (int16_t)rw(L_VX2) || y < (int16_t)rw(L_VY1) || y > (int16_t)rw(L_VY2))
		throw BasicError(E_ILLFUNC);
}

static void stmt_paint(void) {
	int x,y;
	gfx_point(x,y);
	check_in_view(x,y);
	uint8_t pal = 0xFF,border = 0xFF;
	bool tile = false;
	uint8_t tlen = 0,blen = 0;
	if (accept(',')) {
		if (param_given()) {
			Value v = eval();
			if (v.is_str()) { tile = true; tlen = put_tile(v.s); }
			else pal = (uint8_t)to_int16(v);
		}
		if (accept(',')) {
			border = opt_palette();
			if (accept(',')) {
				const std::string bg = eval_str();
				if (!tile) throw BasicError(E_ILLFUNC);
				blen = put_tile(bg,0x100 - 0x40);
			}
		}
	}
	const uint16_t wend = (uint16_t)(rw(W_STKTOP) - 100),wstart = (uint16_t)(rw(W_TXTEND) + 2);
	gp_w(0,(uint16_t)x); gp_w(2,(uint16_t)y);
	if (!tile) {
		gp_b(4,pal); gp_b(5,border); gp_w(6,wend); gp_w(8,wstart);
		lio_call(0xA9);
	}
	else {
		gp_b(4,0); gp_b(5,tlen); gp_w(6,G_TILE); gp_w(8,st.ds); gp_b(0x0A,border);
		gp_b(0x0B,blen); gp_w(0x0C,(uint16_t)(G_TILE + 0xC0)); gp_w(0x0E,st.ds);
		gp_w(0x10,wend); gp_w(0x12,wstart);
		lio_call(0xAA);
	}
}

static void stmt_view(void) {
	int x1 = 0,y1 = 0,x2 = 639,y2 = (rb(L_MODE) < 2) ? 199 : 399;
	uint8_t fill = 0xFF,border = 0xFF;
	{
		expect('('); x1 = eval_int(); expect(','); y1 = eval_int(); expect(')');
		expect(OP_SUB);
		expect('('); x2 = eval_int(); expect(','); y2 = eval_int(); expect(')');
		if (accept(',')) {
			fill = opt_palette();
			if (accept(',')) border = opt_palette();
		}
	}
	gp_w(0,(uint16_t)x1); gp_w(2,(uint16_t)y1); gp_w(4,(uint16_t)x2); gp_w(6,(uint16_t)y2);
	gp_b(8,fill); gp_b(9,border);
	lio_call(0xA2);
}

static void stmt_window(void) {
	long double w[4];
	expect('('); w[0] = eval_num().num(); expect(','); w[1] = eval_num().num(); expect(')');
	expect(OP_SUB);
	expect('('); w[2] = eval_num().num(); expect(','); w[3] = eval_num().num(); expect(')');
	if (!(w[0] < w[2] && w[1] < w[3])) throw BasicError(E_ILLFUNC);
	for (unsigned int i=0;i < 4;i++) win[i] = w[i];
	window_on = true;
}

/* MAP(v,n) (E800:47C3): n 0/1 the WINDOW x/y in view coordinates, CINT((v - w1) * scale); n 2/3 back,
 * v / scale + w1 as a single. The view origin is not added. Without WINDOW, CINT(v) or CSNG(v). */
static Value fn_map(void) {
	expect('(');
	const Value v = Value::Sng(eval_num().num());
	expect(',');
	const int16_t n = eval_int();
	if (n < 0 || n > 3) throw BasicError(E_ILLFUNC);
	expect(')');
	/* every step in single precision, as the ROM keeps the window and the scale factors as singles */
	auto sng = [](long double f) -> long double { return Value::Sng(f).num(); };
	const long double x = v.num();
	if (n < 2) {
		if (!window_on) return Value::Int(to_int16(v));
		const long double s = sng((n == 0) ? scale_x() : scale_y());
		return Value::Int(to_int16(Value::Sng(sng(x - sng(win[n])) * s)));
	}
	if (!window_on) return v;
	const long double s = sng((n == 2) ? scale_x() : scale_y());
	return Value::Sng(sng(x / s) + sng(win[n - 2]));
}

static void stmt_roll(void) {
	int dy = 0,dx = 0;
	uint8_t clr = 0;
	if (param_given()) dy = eval_int();
	if (accept(',')) {
		if (param_given()) dx = eval_int();
		if (accept(',')) {
			const uint8_t c = peek();
			if ((c == 'Y' || c == 'N') && rb((uint16_t)(tp + 1)) == 0) { clr = (c == 'Y'); tp += 2; }
			else throw BasicError(E_SYNTAX);
		}
	}
	if (dy < -399 || dy > 399 || dx < -639 || dx > 639) throw BasicError(E_ILLFUNC);
	gp_w(0,(uint16_t)dy); gp_w(2,(uint16_t)dx); gp_b(4,clr);
	lio_call(0xAE);
}

/* an array (or an element of it) for GET@/PUT@: segment, offset, bytes to its end */
static void array_area(uint16_t &seg,uint16_t &off,uint16_t &len) {
	const uint16_t save = tp;
	Name nm = parse_name();
	uint16_t d = find_array(nm);
	if (rb(tp) == '(' || rb(tp) == '[') {
		tp = save;
		VarRef r = var_ref();
		d = find_array(nm);
		seg = r.seg; off = r.off;
	}
	else {
		if (d == 0) throw BasicError(E_ILLFUNC);
		seg = arr_seg(d);
		off = 0;
	}
	if (d == 0) throw BasicError(E_ILLFUNC);
	if (nm.type == T_STR) throw BasicError(E_TYPE);
	const uint16_t bytes = arr_bytes(d);
	len = (uint16_t)(bytes - off);
}

static void gfx_point_int(int &x,int &y) {
	const bool step = accept(TK_STEP);
	expect('('); x = eval_int(); expect(','); y = eval_int(); expect(')');
	if (step) { x += (int16_t)rw(G_LASTX); y += (int16_t)rw(G_LASTY); }
	else { x += (int16_t)rw(L_VX1); y += (int16_t)rw(L_VY1); }
	check_in_view(x,y);
	ww(G_LASTX,(uint16_t)x); ww(G_LASTY,(uint16_t)y);
}

static void stmt_get_at(void) {
	int x1,y1,x2,y2;
	gfx_point_int(x1,y1);
	expect(OP_SUB);
	gfx_point_int(x2,y2);
	expect(',');
	uint16_t seg,off,len;
	array_area(seg,off,len);
	gp_w(0,(uint16_t)x1); gp_w(2,(uint16_t)y1); gp_w(4,(uint16_t)x2); gp_w(6,(uint16_t)y2);
	gp_w(8,off); gp_w(0x0A,seg); gp_w(0x0C,len);
	lio_call(0xAB);
}

static void stmt_put_at(void) {
	int x,y;
	gfx_point_int(x,y);
	expect(',');
	bool kanji = false;
	uint16_t seg = 0,off = 0,len = 0,code = 0;
	if (peek() == 0xAB) {	/* KANJI(code) */
		tp++;
		expect('('); code = eval_addr(); expect(')');
		kanji = true;
	}
	else array_area(seg,off,len);
	uint8_t mode = 4,sw = 0,fg = 0xFF,bg = 0xFF;
	if (accept(',')) {
		const uint8_t m = peek();
		if (m == TK_PSET_T) { mode = 0; tp++; }
		else if (m == TK_PRESET_T) { mode = 1; tp++; }
		else if (m == OP_OR) { mode = 2; tp++; }
		else if (m == OP_AND) { mode = 3; tp++; }
		else if (m == OP_XOR) { mode = 4; tp++; }
		if (accept(',')) {
			fg = eval_byte(); expect(','); bg = eval_byte(); sw = 1;
		}
	}
	gp_w(0,(uint16_t)x); gp_w(2,(uint16_t)y);
	if (kanji) {
		gp_w(4,code);
		gp_b(6,mode); gp_b(7,sw); gp_b(8,fg); gp_b(9,bg);
		lio_call(0xAD);
		return;
	}
	gp_w(4,off); gp_w(6,seg); gp_w(8,len);
	gp_b(0x0A,mode); gp_b(0x0B,sw); gp_b(0x0C,fg); gp_b(0x0D,bg);
	lio_call(0xAC);
}

static Value fn_point(void) {
	expect('(');
	Value a = eval_num();
	if (accept(',')) {
		long double x = a.num(),y = eval_num().num();
		expect(')');
		last_wx = x; last_wy = y;
		int px,py;
		to_physical(x,y,px,py);
		ww(G_LASTX,(uint16_t)px); ww(G_LASTY,(uint16_t)py);
		gp_w(0,(uint16_t)px); gp_w(2,(uint16_t)py);
		const uint16_t ods = SegValue(ds),oes = SegValue(es),obx = reg_bx,oax = reg_ax;
		SegSet16(ds,st.ds); SegSet16(es,st.ds); reg_bx = G_PARAM;
		CALLBACK_RunRealInt(0xAF);
		const int8_t r = (int8_t)reg_al;
		SegSet16(ds,ods); SegSet16(es,oes); reg_bx = obx; reg_ax = oax;
		return Value::Int(r);
	}
	expect(')');
	switch (to_int16(a)) {
		case 0: return Value::Sng(last_wx);
		case 1: return Value::Sng(last_wy);
		case 2: return Value::Int((int16_t)rw(G_LASTX));
		case 3: return Value::Int((int16_t)rw(G_LASTY));
		default: throw BasicError(E_ILLFUNC);
	}
}

/* ------------------------------------------------------------------------------------- */
/* files: LOAD/SAVE/RUN "file", BLOAD/BSAVE, CHAIN, KILL, NAME, FILES and the file numbers */

/* An open file is kept whole in host memory and written back on CLOSE */
struct OpenFile {
	bool			open = false;
	char			mode = 0;	/* 'I' input, 'O' output, 'A' append, 'R' random */
	std::string		spec;
	std::vector<uint8_t>	data;
	size_t			pos = 0;	/* sequential position */
	unsigned int		col = 0;	/* output column (PRINT #) */
	bool			dirty = false;
	unsigned int		reclen = 256;
	uint32_t		record = 0;	/* last record GET or PUT (1-based) */
	std::vector<uint8_t>	recbuf;		/* random record buffer */
	struct Field { VarRef ref; unsigned int at,width; };
	std::vector<Field>	fields;
};

static OpenFile files_tab[16];

/* file number 0: the sector buffer of DSKI$ and DSKO$. It is always there for FIELD #0, also
 * in ROM BASIC; DSKI$ reads into it and DSKO$ writes it (the module's FCB at [050A]). */
static OpenFile fcb0;

static OpenFile &field0(void) {
	if (!fcb0.open) {
		fcb0.open = true;
		fcb0.mode = 'R';
		fcb0.reclen = 256;
		fcb0.recbuf.assign(256,0x00);
	}
	return fcb0;
}

/* the variables go away with CLEAR, RUN and NEW; the buffer stays */
static void field0_forget(void) { fcb0.fields.clear(); }

/* In the ROM a FIELD variable's descriptor points into the buffer until the variable is
 * assigned some other way (LET, INPUT ...). A variable that no longer holds the buffer's
 * bytes is taken to be detached: GET and DSKI$ leave it alone, LSET/RSET only change it. */
static bool field_attached(const OpenFile &f,const OpenFile::Field &fl,const std::string &value) {
	return value.size() == fl.width && memcmp(value.data(),f.recbuf.data() + fl.at,fl.width) == 0;
}

/* LSET, RSET and the MID$ statement change a string where it is: a field variable still in its
 * buffer changes the buffer (v has the length of old) */
static void set_var_in_place(const VarRef &r,const std::string &old,const std::string &v) {
	for (unsigned int i=0;i < 16;i++) {
		OpenFile &f = (i == 0) ? fcb0 : files_tab[i];
		if (!f.open) continue;
		for (auto &fl : f.fields)
			if (fl.ref.seg == r.seg && fl.ref.off == r.off && field_attached(f,fl,old))
				memcpy(f.recbuf.data() + fl.at,v.data(),v.size());
	}
	set_var(r,Value::Str(v));
}

/* new buffer contents: the attached variables follow */
static void field_reload(OpenFile &f,const uint8_t *data) {
	std::vector<bool> attached;
	for (auto &fl : f.fields) attached.push_back(field_attached(f,fl,get_var(fl.ref).s));
	memcpy(f.recbuf.data(),data,f.reclen);
	for (size_t i=0;i < f.fields.size();i++) {
		const OpenFile::Field &fl = f.fields[i];
		if (attached[i]) set_var(fl.ref,Value::Str(std::string((const char*)f.recbuf.data() + fl.at,fl.width)));
	}
}
static OpenFile *out_file = nullptr;	/* PRINT # / WRITE # target */
static bool common_seen = false;

static unsigned int max_files(void) { return rb(0x0504) == 0xFF ? 2u : rb(0x0504); }

static OpenFile &file_number(int n) {
	if (n < 1 || n > (int)max_files() || n > 15) throw BasicError(E_BAD_FILENUM);
	return files_tab[n];
}

static OpenFile &open_file_number(int n) {
	OpenFile &f = file_number(n);
	if (!f.open) throw BasicError(E_FILE_NOT_OPEN);
	return f;
}

static void flush_file(OpenFile &f) {
	if (!f.open || !f.dirty) return;
	FileData d;
	d.attr = 0x00;
	d.data = f.data;
	if (f.mode != 'R') d.data.push_back(0x1A);
	fs_save(f.spec,d);
	f.dirty = false;
}

static void close_file(OpenFile &f) {
	if (!f.open) return;
	try { flush_file(f); } catch (...) { f = OpenFile(); throw; }
	f = OpenFile();
}

static void close_all_files(void) {
	for (unsigned int i=1;i < 16;i++) close_file(files_tab[i]);
}

/* the valid length of a sequential file: up to the first 1Ah, trailing NULs of the last sector
 * removed */
static size_t text_length(const std::vector<uint8_t> &d) {
	size_t n = d.size();
	while (n > 0 && d[n - 1] == 0x00) n--;
	for (size_t i=0;i < n;i++) if (d[i] == 0x1A) return i;
	return n;
}

/* a word of the program text written as a name (AS, OUTPUT, APPEND, ALL) */
static bool accept_word(const char *w) {
	const uint8_t c = peek();
	if (c != (uint8_t)w[0]) return false;
	const size_t len = strlen(w) - 1;
	if (rb((uint16_t)(tp + 1)) != len) return false;
	for (size_t i=0;i < len;i++) if (rb((uint16_t)(tp + 2 + i)) != (uint8_t)w[1 + i]) return false;
	tp = (uint16_t)(tp + 2 + len);
	return true;
}

static int parse_file_number(void) {
	accept('#');
	return eval_int();
}

/* ---- programs ---- */

static std::vector<uint8_t> program_image(void) {
	std::vector<uint8_t> d;
	for (uint16_t p=first_line();p <= rw(W_TXTEND) + 1u;p++) d.push_back(rb(p));
	return d;
}

static std::string program_ascii(void) {
	std::string s;
	for (uint16_t p=first_line();line_len(p) != 0;p = (uint16_t)(p + line_len(p))) s += list_line(p) + "\r\n";
	return s;
}

/* puts a loaded program in memory (variables are not touched) */
static void install_ascii(const FileData &f);

static void install_program(const FileData &f) {
	ww(rw(W_TXTTAB),0);
	ww(W_TXTEND,rw(W_TXTTAB));
	wb(0x06D7,0);
	if (f.attr & 0x80) {
		std::vector<uint8_t> d = f.data;
		if (f.attr & 0x20) {	/* protected: each byte was rotated right by one bit */
			for (uint8_t &b : d) b = (uint8_t)((b << 1) | (b >> 7));
			wb(0x06D7,1);
		}
		const uint16_t base = first_line();
		size_t p = 0;
		/* the ROM copies the sectors and puts its own end word after the data; files can end
		 * with a stray word instead of 0000h (anotgen "tit1"), so the program ends at the first
		 * record that is not a whole line */
		for (;;) {
			if (p + 2 > d.size()) break;
			const uint16_t len = (uint16_t)(d[p] | (d[p + 1] << 8));
			if (len < 5 || p + len > d.size() || d[p + len - 1] != 0x00) break;
			p += len;
		}
		if ((uint32_t)base + p + 2 >= rw(W_TXTLIM)) throw BasicError(E_OUT_OF_MEMORY);
		for (size_t i=0;i < p;i++) wb((uint16_t)(base + i),d[i]);
		ww((uint16_t)(base + p),0);
		ww(W_TXTEND,(uint16_t)(base + p));
		return;
	}
	install_ascii(f);
}

/* ASCII program lines into the program in memory, replacing lines with the same number */
static void install_ascii(const FileData &f) {
	const size_t n = text_length(f.data);
	size_t pos = 0;
	while (pos < n) {
		size_t e = pos;
		while (e < n && f.data[e] != 0x0D && f.data[e] != 0x0A) e++;
		std::string l((const char*)f.data.data() + pos,e - pos);
		pos = e;
		if (pos < n && f.data[pos] == 0x0D) pos++;
		if (pos < n && f.data[pos] == 0x0A) pos++;
		for (char &ch : l) if (ch == '\t') ch = ' ';
		size_t k = 0;
		while (k < l.size() && l[k] == ' ') k++;
		if (k >= l.size()) continue;
		if (!(l[k] >= '0' && l[k] <= '9')) throw BasicError(E_DIRECT_IN_FILE);
		l = l.substr(k);
		size_t i = 0;
		uint32_t num = 0;
		while (i < l.size() && ((l[i] >= '0' && l[i] <= '9') || l[i] == ' ')) {
			if (l[i] != ' ') num = num * 10 + (uint32_t)(l[i] - '0');
			if (num > 65529) throw BasicError(E_SYNTAX);
			i++;
		}
		while (i > 0 && l[i - 1] == ' ') i--;
		const std::string rest = l.substr(i);
		std::vector<uint8_t> t;
		if (rest.find_first_not_of(' ') != std::string::npos) t = crunch(rest);
		if (!t.empty()) store_line((uint16_t)num,t);
	}
}

/* LOAD, RUN "f", CHAIN and BLOAD go through one ROM routine (E800:8CEC-8D2F) that sets the
 * current line to FFFFh once the arguments are read: errors from the file access on, and to
 * the end of the line, have no line number (ERL 65535; ON ERROR still works) */
static void load_begin(void) {
	ww(W_CURLINE,0xFFFF);
}

static void load_program_file(const std::string &spec,bool keep_vars) {
	FileData f;
	if (!fs_load(spec,f)) throw BasicError(E_FILE_NOT_FOUND);
	if (f.attr & 0x01) throw BasicError(E_BAD_FILENAME);	/* a BSAVE file */
	if (!keep_vars) {
		wb(W_TRON,0);
		ww(W_DEFSEG,rw(W_BASTOP));
	}
	install_program(f);
	ww(W_DOTLINE,0);
}

/* LOAD "f"[,R] / RUN "f"[,R] */
static void stmt_load(bool run) {
	const std::string spec = eval_str();
	bool r = run;
	bool keep_open = false;
	if (accept(',')) {
		if (!(peek() == 'R' && rb((uint16_t)(tp + 1)) == 0)) throw BasicError(E_SYNTAX);
		tp += 2;
		r = true;
		keep_open = true;
	}
	end_of_statement();
	load_begin();
	if (!keep_open) close_all_files();
	load_program_file(spec,false);
	clear_vars();
	if (!r) throw BasicError(0xFE);
	if (line_len(first_line()) == 0) throw BasicError(0xFE);
	goto_line_ptr(first_line());
}

/* SAVE "f"[,A|,P] */
static void stmt_save(void) {
	const std::string spec = eval_str();
	FileData f;
	f.attr = 0x80;
	if (accept(',')) {
		const uint8_t c = peek();
		if (rb((uint16_t)(tp + 1)) != 0 || (c != 'A' && c != 'P')) throw BasicError(E_SYNTAX);
		tp += 2;
		f.attr = (c == 'A') ? 0x00 : 0xA0;
	}
	end_of_statement();
	if (rb(0x06D7) && f.attr != 0xA0) throw BasicError(E_ILLFUNC);	/* protected program */
	if (f.attr == 0x00) {
		const std::string s = program_ascii();
		f.data.assign(s.begin(),s.end());
		f.data.push_back(0x1A);
	}
	else {
		f.data = program_image();
		if (f.attr & 0x20) for (uint8_t &b : f.data) b = (uint8_t)((b >> 1) | (b << 7));
	}
	fs_save(spec,f);
}

/* MERGE "f" (an ASCII program) */
static void stmt_merge(void) {
	const std::string spec = eval_str();
	end_of_statement();
	FileData f;
	if (!fs_load(spec,f)) throw BasicError(E_FILE_NOT_FOUND);
	if (f.attr & 0x81) throw BasicError(E_BAD_FILENAME);
	const uint16_t save_tab = 0;
	(void)save_tab;
	/* add the lines to the program in memory */
	FileData g = f;
	const size_t n = text_length(g.data);
	g.data.resize(n);
	/* install_program() starts with an empty program: merge line by line instead */
	size_t pos = 0;
	while (pos < n) {
		size_t e = pos;
		while (e < n && g.data[e] != 0x0D && g.data[e] != 0x0A) e++;
		std::string l((const char*)g.data.data() + pos,e - pos);
		pos = e;
		if (pos < n && g.data[pos] == 0x0D) pos++;
		if (pos < n && g.data[pos] == 0x0A) pos++;
		size_t k = 0;
		while (k < l.size() && l[k] == ' ') k++;
		if (k >= l.size()) continue;
		if (!(l[k] >= '0' && l[k] <= '9')) throw BasicError(E_DIRECT_IN_FILE);
		edit_line(l.substr(k));
	}
	clear_vars();
	throw BasicError(0xFE);
}

/* CHAIN [MERGE] "f"[,line][,ALL][,DELETE range] */
static void stmt_chain(void) {
	const bool merge = accept(0xB5);
	const std::string spec = eval_str();
	bool have_line = false,all = false,del = false;
	uint16_t start = 0,da = 0,db = 0;
	/* E800:985E: the parts are left out, not left empty: "f",,ALL is not accepted */
	auto all_delete = [&](void) -> bool {
		if (accept(TK_DELETE)) { del = true; return true; }
		if (!accept_word("ALL")) return false;
		all = true;
		if (accept(',')) {
			if (!accept(TK_DELETE)) throw BasicError(E_SYNTAX);
			del = true;
		}
		return true;
	};
	if (accept(',') && !all_delete()) {
		start = eval_addr();
		have_line = true;
		if (accept(',') && !all_delete()) throw BasicError(E_SYNTAX);
	}
	if (del) parse_line_range(da,db);
	end_of_statement();
	load_begin();
	const bool keep = all || common_seen;
	if (del) delete_lines(da,db);	/* before the file is read, also without MERGE */
	if (merge) {
		/* CHAIN MERGE: an ASCII file is merged into the program */
		FileData f;
		if (!fs_load(spec,f)) throw BasicError(E_FILE_NOT_FOUND);
		if (f.attr & 0x81) throw BasicError(E_BAD_FILENAME);
		install_ascii(f);
		ww(W_DOTLINE,0);
	}
	else load_program_file(spec,true);
	/* variables stay (ALL or COMMON: COMMON is treated as ALL); the rest is reset */
	reset_control_stack();
	ww(W_DATALINE,first_line());
	ww(W_DATAPTR,0);
	wb(W_INERR,0);
	ww(W_ONERROR,0);
	cont_ok = false;
	if (!keep) clear_vars();
	if (line_len(first_line()) == 0) throw BasicError(0xFE);
	uint16_t p = first_line();
	if (have_line) {
		bool exact;
		p = find_line(start,exact);
		if (!exact) throw BasicError(E_UNDEF_LINE);
	}
	goto_line_ptr(p);
}

/* BLOAD "f"[,offset][,R] */
static void stmt_bload(void) {
	const std::string spec = eval_str();
	bool have_off = false,run = false;
	uint16_t off = 0;
	if (accept(',')) {
		if (!at_end() && peek() != ',') { off = eval_addr(); have_off = true; }
		if (accept(',')) {
			if (!(peek() == 'R' && rb((uint16_t)(tp + 1)) == 0)) throw BasicError(E_SYNTAX);
			tp += 2;
			run = true;
		}
	}
	end_of_statement();
	load_begin();
	FileData f;
	if (!fs_load(spec,f)) throw BasicError(E_FILE_NOT_FOUND);
	if (f.data.size() < 4) throw BasicError(E_BAD_FILENAME);
	const uint16_t start = (uint16_t)(f.data[0] | (f.data[1] << 8));
	const uint16_t end = (uint16_t)(f.data[2] | (f.data[3] << 8));
	/* the length is end - start in 16 bits, 0 being 64KB (gaiflame "AK.BIN" has start = end = 0),
	 * and no more than the file holds */
	uint32_t len = (uint16_t)(end - start);
	if (len == 0) len = 0x10000;
	if (!have_off) off = start;
	const uint16_t seg = rw(W_DEFSEG);
	/* linear from DEF SEG:offset, the data may run past the end of the segment (anotgen loads
	 * 20294-byte maps into an array near the top of the variable segment) */
	for (uint32_t i=0;i < len && 4 + i < f.data.size();i++)
		mem_writeb(((PhysPt)seg << 4) + off + i,f.data[4 + i]);
	if (run) {
		mem_writew(0x30C,off);
		mem_writew(0x30E,seg);
		const uint16_t save_ds = SegValue(ds),save_es = SegValue(es);
		SegSet16(ds,st.ds);
		SegSet16(es,st.ds);
		CALLBACK_RunRealInt(0xC3);
		SegSet16(ds,save_ds);
		SegSet16(es,save_es);
	}
}

/* BSAVE "f",offset,length */
static void stmt_bsave(void) {
	const std::string spec = eval_str();
	expect(',');
	const uint16_t off = eval_addr();
	expect(',');
	const uint16_t len = eval_addr();
	end_of_statement();
	FileData f;
	f.attr = 0x01;
	const uint16_t end = (uint16_t)(off + len);
	f.data.push_back((uint8_t)off); f.data.push_back((uint8_t)(off >> 8));
	f.data.push_back((uint8_t)end); f.data.push_back((uint8_t)(end >> 8));
	const uint16_t seg = rw(W_DEFSEG);
	for (uint32_t i=0;i < len;i++) f.data.push_back(mem_readb(((PhysPt)seg << 4) + (uint16_t)(off + i)));
	fs_save(spec,f);
}

static void stmt_kill(void) {
	const std::string spec = eval_str();
	end_of_statement();
	fs_kill(spec);
}

/* NAME "old" AS "new" */
static void stmt_name(void) {
	const std::string a = eval_str();
	if (!accept_word("AS")) throw BasicError(E_SYNTAX);
	const std::string b = eval_str();
	end_of_statement();
	fs_rename(a,b);
}

/* FILES [drive], LFILES (the same list to the printer) (E800:6F10): drive 1 if left out. Each entry
 * is 16 characters: the name, a mark (attribute bit 0 "*", else bit 7 ".", else a space) in place of
 * the dot, the extension, a space, the clusters used (at least 1) and blanks; it starts a new line
 * if it does not fit in the width. A CR LF ends the list if the column is not 0; no free space. */
static void stmt_files(bool printer) {
	int drive = 1;
	if (!at_end()) {
		drive = eval_byte();
		if (drive < 1) throw BasicError(E_ILLFUNC);
	}
	end_of_statement();
	std::vector<DirItem> items;
	unsigned int free_cl = 0;
	fs_list(drive,items,free_cl);
	const unsigned int width = printer ? (unsigned int)rw(W_LWIDTH) : (unsigned int)rw(W_COLS);
	auto col = [printer](void) -> unsigned int { return printer ? (unsigned int)rw(W_LPOS) : (unsigned int)rw(W_CSRX); };
	for (const DirItem &it : items) {
		std::string n((const char*)it.raw,6);
		n += (it.attr & 0x01) ? '*' : ((it.attr & 0x80) ? '.' : ' ');
		n += std::string((const char*)it.raw + 6,3);
		const unsigned int spc = it.spc ? it.spc : 1;
		const unsigned int cl = it.sectors ? (it.sectors + spc - 1) / spc : 1;
		n += ' ' + std::to_string(cl) + "    ";
		n.resize(16);
		if (col() + 16 > width) print_out("\r\n",printer);
		print_out(n,printer);
		if (break_pending()) break;
	}
	if (col() != 0) print_out("\r\n",printer);
}

/* COPY [n] (E800:7442): n 1-5, 3 if left out; the hard copy (INT C0h) is not done */
static void stmt_copy(void) {
	lpt_endline();
	if (!at_end()) {
		const uint8_t n = eval_byte();
		if (n < 1 || n > 5) throw BasicError(E_ILLFUNC);
	}
	end_of_statement();
}

/* MON (E800:2ABD): INT CFh prints "Feature not available" and returns, no error */
static void stmt_mon(void) {
	lpt_endline();
	con_out("Feature not available\r\n");
	end_of_statement();
}

/* MOTOR [n] (E800:5063): the cassette motor flag [1546]; no argument toggles it, else on for n <> 0.
 * On: INT 1Ah AX=0280h, off: INT 1Ah AX=0100h (the cassette is not emulated) */
static void stmt_motor(void) {
	bool on = !rb(W_MOTOR);
	if (!at_end()) {
		on = eval_num().num() != 0;
		end_of_statement();
	}
	if (on == (rb(W_MOTOR) != 0)) return;
	wb(W_MOTOR,on ? 1 : 0);
	const uint16_t oax = reg_ax;
	reg_ax = on ? 0x0280 : 0x0100;
	CALLBACK_RunRealInt(0x1A);
	reg_ax = oax;
}

/* TERM "spec" (E800:7074): "File already open" while COM is open, then the spec is checked as the ROM
 * does: an optional "COM:" or "COM1:" (COM2/COM3 "Feature not available", other devices "Bad file
 * name"), then up to 9 option characters (parity N/E/O, data bits 8/7, stop bits 1/2/3, X S B as N or
 * the letter, two of L/C, P/I; a space keeps the default). The terminal mode itself is not emulated. */
static void stmt_term(void) {
	if (rb(0x154C) || rb(0x1590)) throw BasicError(E_FILE_OPEN);
	std::string s = eval_str();
	for (char &ch : s) ch = (char)toupper((unsigned char)ch);
	const size_t colon = s.find(':');
	if (colon != std::string::npos) {
		const std::string dev = s.substr(0,colon);
		if (dev == "COM2" || dev == "COM3") throw BasicError(E_FEATURE);
		if (dev != "COM" && dev != "COM1") throw BasicError(E_BAD_FILENAME);
		s.erase(0,colon + 1);
	}
	static const char *const opts[9] = { "NEO","87","123","NX","NS","NB","CL","CL","IP" };
	for (size_t i=0;i < 9 && i < s.size();i++)
		if (s[i] != ' ' && strchr(opts[i],s[i]) == nullptr) throw BasicError(E_ILLFUNC);
	throw BasicError(E_FEATURE);
}

/* ---- file numbers ---- */

/* OPEN "f" [FOR INPUT|OUTPUT|APPEND] AS [#]n [LEN=r]  or  OPEN "m",[#]n,"f"[,r] */
static void stmt_open(void) {
	std::string first = eval_str();
	char mode = 'R';
	std::string spec;
	int n;
	unsigned int reclen = 256;
	if (accept(',')) {
		/* old form */
		if (first.empty()) throw BasicError(E_ILLFUNC);
		const char m = (char)toupper((unsigned char)first[0]);
		if (m == 'I') mode = 'I'; else if (m == 'O') mode = 'O'; else if (m == 'A') mode = 'A';
		else if (m == 'R') mode = 'R'; else throw BasicError(E_ILLFUNC);
		n = parse_file_number();
		expect(',');
		spec = eval_str();
		if (accept(',')) reclen = eval_addr();
	}
	else {
		spec = first;
		if (accept(TK_FOR)) {
			if (accept(TK_INPUT)) mode = 'I';
			else if (accept_word("OUTPUT")) mode = 'O';
			else if (accept_word("APPEND")) mode = 'A';
			else throw BasicError(E_SYNTAX);
		}
		if (!accept_word("AS")) throw BasicError(E_SYNTAX);
		n = parse_file_number();
		if (peek() == 'L' && accept_word("LEN")) { expect(OP_EQ); reclen = eval_addr(); }
		else if (accept(0xFF)) {	/* LEN as the function token */
			if (rb(tp) != 0x80 + FN_LEN && rb(tp) != FN_LEN) throw BasicError(E_SYNTAX);
			tp++;
			expect(OP_EQ);
			reclen = eval_addr();
		}
	}
	end_of_statement();
	if (reclen < 1 || reclen > 256) throw BasicError(E_ILLFUNC);
	OpenFile &f = file_number(n);
	if (f.open) throw BasicError(E_FILE_OPEN);
	for (unsigned int i=1;i < 16;i++)
		if (files_tab[i].open && files_tab[i].spec == spec && (mode != 'I' || files_tab[i].mode != 'I'))
			throw BasicError(E_FILE_OPEN);
	OpenFile nf;
	nf.mode = mode;
	nf.spec = spec;
	nf.reclen = reclen;
	FileData d;
	const bool exists = fs_load(spec,d);
	if (mode == 'I') {
		if (!exists) throw BasicError(E_FILE_NOT_FOUND);
		nf.data.assign(d.data.begin(),d.data.begin() + (long)text_length(d.data));
	}
	else if (mode == 'A') {
		if (exists) nf.data.assign(d.data.begin(),d.data.begin() + (long)text_length(d.data));
		nf.dirty = true;
	}
	else if (mode == 'O') {
		nf.dirty = true;
	}
	else {
		if (exists) {
			size_t len = d.data.size();
			while (len > 0 && d.data[len - 1] == 0x00) len--;
			nf.data.assign(d.data.begin(),d.data.begin() + (long)len);
		}
		nf.recbuf.assign(reclen,0x00);	/* zero filled, as in the ROM */
	}
	if (mode == 'O' || mode == 'A') {
		FileData empty;
		if (!exists) fs_save(spec,empty);	/* create it now (Disk full, write protected) */
	}
	nf.open = true;
	f = nf;
}

static void stmt_close(void) {
	if (at_end()) { close_all_files(); return; }
	do {
		const int n = parse_file_number();
		close_file(file_number(n));
	} while (accept(','));
}

/* FIELD [#]n, w AS v$, ... */
static void stmt_field(void) {
	const int n = parse_file_number();
	OpenFile &f = (n == 0) ? field0() : open_file_number(n);
	if (f.mode != 'R') throw BasicError(E_BAD_FILENUM);
	unsigned int at = 0;
	while (accept(',')) {
		const unsigned int w = eval_byte();
		if (!accept_word("AS")) throw BasicError(E_SYNTAX);
		VarRef r = var_ref();
		if (r.type != T_STR) throw BasicError(E_TYPE);
		if (at + w > f.reclen) throw BasicError(50);	/* FIELD overflow */
		OpenFile::Field fl; fl.ref = r; fl.at = at; fl.width = w;
		f.fields.push_back(fl);
		set_var(r,Value::Str(std::string((const char*)f.recbuf.data() + at,w)));
		at += w;
	}
}

/* LSET/RSET v$ = x$ */
static void stmt_lrset(bool right) {
	VarRef r = var_ref();
	if (r.type != T_STR) throw BasicError(E_TYPE);
	expect(OP_EQ);
	std::string v = eval_str();
	const std::string old = get_var(r).s;
	const size_t w = old.size();
	if (v.size() > w) v.resize(w);
	else if (right) v = std::string(w - v.size(),' ') + v;
	else v.resize(w,' ');
	set_var_in_place(r,old,v);
}

/* GET/PUT [#]n[,record] */
static void stmt_getput(bool put) {
	OpenFile &f = open_file_number(parse_file_number());
	if (f.mode != 'R') throw BasicError(E_BAD_FILENUM);
	uint32_t rec = f.record + 1;
	if (accept(',')) {
		const long double v = eval_num().num();
		if (v < 1 || v > 32767) throw BasicError(E_ILLFUNC);
		rec = (uint32_t)v;
	}
	end_of_statement();
	const size_t o = (size_t)(rec - 1) * f.reclen;
	if (put) {
		/* the buffer as it is: LSET, RSET and MID$ have put the field variables there */
		if (f.data.size() < o + f.reclen) f.data.resize(o + f.reclen,0x00);
		memcpy(f.data.data() + o,f.recbuf.data(),f.reclen);
		f.dirty = true;
	}
	else {
		std::vector<uint8_t> rec(f.reclen);
		for (unsigned int k=0;k < f.reclen;k++) rec[k] = (o + k < f.data.size()) ? f.data[o + k] : 0x00;
		field_reload(f,rec.data());
	}
	f.record = rec;
}

/* reading items for INPUT # */
static bool file_eof(const OpenFile &f) { return f.pos >= f.data.size(); }

static std::string file_item(OpenFile &f,bool str) {
	if (file_eof(f)) throw BasicError(E_INPUT_PAST_END);
	while (!file_eof(f) && (f.data[f.pos] == ' ' || f.data[f.pos] == 0x0D || f.data[f.pos] == 0x0A)) f.pos++;
	if (file_eof(f)) throw BasicError(E_INPUT_PAST_END);
	std::string s;
	if (str && f.data[f.pos] == '"') {
		f.pos++;
		while (!file_eof(f) && f.data[f.pos] != '"') s += (char)f.data[f.pos++];
		if (!file_eof(f)) f.pos++;
		while (!file_eof(f) && f.data[f.pos] == ' ') f.pos++;
	}
	else {
		while (!file_eof(f) && f.data[f.pos] != ',' && f.data[f.pos] != 0x0D && !(!str && f.data[f.pos] == ' '))
			s += (char)f.data[f.pos++];
		if (str) while (!s.empty() && s.back() == ' ') s.pop_back();
		while (!file_eof(f) && f.data[f.pos] == ' ') f.pos++;
	}
	if (!file_eof(f) && f.data[f.pos] == ',') f.pos++;
	else if (!file_eof(f) && f.data[f.pos] == 0x0D) {
		f.pos++;
		if (!file_eof(f) && f.data[f.pos] == 0x0A) f.pos++;
	}
	return s;
}

/* INPUT #n, vars / LINE INPUT #n, v$ */
static void stmt_input_file(bool line_input) {
	OpenFile &f = open_file_number(eval_int());
	if (f.mode != 'I') throw BasicError(E_BAD_FILENUM);
	expect(',');
	if (line_input) {
		VarRef r = var_ref();
		if (r.type != T_STR) throw BasicError(E_TYPE);
		if (file_eof(f)) throw BasicError(E_INPUT_PAST_END);
		std::string s;
		while (!file_eof(f) && f.data[f.pos] != 0x0D) s += (char)f.data[f.pos++];
		if (!file_eof(f)) f.pos++;
		if (!file_eof(f) && f.data[f.pos] == 0x0A) f.pos++;
		set_var(r,Value::Str(s));
		return;
	}
	do {
		VarRef r = var_ref();
		const std::string s = file_item(f,r.type == T_STR);
		if (r.type == T_STR) set_var(r,Value::Str(s));
		else {
			Value v; bool ovf = false;
			if (s.empty() || parse_number(s.c_str(),v,ovf) == 0) v = Value::Int(0);
			set_var(r,v);
		}
	} while (accept(','));
}

/* the output column and width for PRINT */
static unsigned int out_col(void) { return out_file ? out_file->col : rw(W_CSRX); }
static unsigned int out_width(void) { return out_file ? 255u : rw(W_COLS); }

struct OutFileScope {
	explicit OutFileScope(OpenFile *f) { out_file = f; }
	~OutFileScope() { out_file = nullptr; }
};

static OpenFile &output_file_number(void) {
	OpenFile &f = open_file_number(eval_int());
	if (f.mode != 'O' && f.mode != 'A') throw BasicError(E_BAD_FILENUM);
	return f;
}

/* WRITE [#n,] items */
static void stmt_write(void) {
	OpenFile *f = nullptr;
	if (accept('#')) { f = &output_file_number(); expect(','); }
	OutFileScope scope(f);
	std::string s;
	bool first = true;
	while (!at_end()) {
		if (!first) { if (!accept(',') && !accept(';')) throw BasicError(E_SYNTAX); s += ','; }
		first = false;
		Value v = eval();
		if (v.is_str()) s += "\"" + v.s + "\"";
		else {
			std::string t = num_to_text(v);
			if (!t.empty() && t[0] == ' ') t.erase(0,1);
			s += t;
		}
	}
	print_out(s + "\r\n",false);
}

static void stmt_print_file(void) {
	OutFileScope scope(&output_file_number());
	if (!accept(',')) { if (!at_end() && peek() != ';') throw BasicError(E_SYNTAX); }
	stmt_print(false);
}

static Value file_function(uint8_t fn) {
	expect('(');
	const int n = eval_int();
	expect(')');
	OpenFile &f = open_file_number(n);
	switch (fn) {
		case 0x23:	/* FPOS: the physical sector of the position, not emulated */
			throw BasicError(E_FEATURE);
		case 0x21:	/* EOF */
			if (f.mode == 'R') return Value::Int((f.record * f.reclen >= f.data.size()) ? -1 : 0);
			if (f.mode != 'I') throw BasicError(E_BAD_FILENUM);
			return Value::Int(file_eof(f) ? -1 : 0);
		case 0x2E:	/* LOF: in sectors' worth of records */
			return Value::Sng((long double)((f.data.size() + 255) / 256));
		default:	/* LOC */
			if (f.mode == 'R') return Value::Sng((long double)f.record);
			return Value::Sng((long double)((f.pos + 255) / 256));
	}
}

static std::string input_file_chars(OpenFile &f,unsigned int n) {
	if (f.mode == 'R') throw BasicError(E_BAD_FILENUM);
	std::string s;
	while (s.size() < n) {
		if (file_eof(f)) throw BasicError(E_INPUT_PAST_END);
		s += (char)f.data[f.pos++];
	}
	return s;
}

/* DSKF(drive): free clusters */
static Value fn_dskf(void) {
	expect('(');
	const int d = eval_int();
	expect(')');
	std::vector<DirItem> items;
	unsigned int free_cl = 0;
	fs_list(d,items,free_cl);
	return Value::Int((int16_t)free_cl);
}

/* drive, surface, track, sector of DSKI$ and DSKO$ (module 1200:0E90): the drive is selected
 * and mounted before the rest is read; surface and sector must fit in a byte */
static void sector_args(int &drive,unsigned int &surface,unsigned int &track,unsigned int &sector) {
	drive = eval_int();
	fs_sector_drive(drive);
	expect(',');
	int v = eval_int();
	if (v < 0 || v > 255) throw BasicError(E_ILLFUNC);
	surface = (unsigned int)v;
	expect(',');
	track = (uint16_t)eval_int();
	expect(',');
	v = eval_int();
	if (v < 0 || v > 255) throw BasicError(E_ILLFUNC);
	sector = (unsigned int)v;
}

/* DSKI$(drive,surface,track,sector): the sector into the #0 buffer, its first 255 bytes */
static Value fn_dski(void) {
	if (!fs_sectors_available()) throw BasicError(E_FEATURE);
	expect('(');
	int drive; unsigned int surface,track,sector;
	sector_args(drive,surface,track,sector);
	OpenFile &f = field0();
	uint8_t buf[256];
	fs_sector_io(drive,surface,track,sector,buf,false);
	field_reload(f,buf);
	expect(')');
	return Value::Str(std::string((const char*)buf,255));
}

/* DSKO$ drive,surface,track,sector: writes the #0 buffer (filled with FIELD #0 and LSET/RSET) */
static void stmt_dsko(void) {
	if (!fs_sectors_available()) throw BasicError(E_FEATURE);
	int drive; unsigned int surface,track,sector;
	sector_args(drive,surface,track,sector);
	fs_sector_io(drive,surface,track,sector,field0().recbuf.data(),true);
}

static OpenFile *out_file_ptr(void) { return out_file; }

static void file_out(OpenFile *f,const std::string &s) {
	for (char c : s) {
		f->data.push_back((uint8_t)c);
		if (c == 0x0D) f->col = 0;
		else if (c != 0x0A) f->col++;
	}
	f->dirty = true;
}

/* ---- kanji strings (DISK BASIC module functions 1Fh-27h) ----
 *
 * A string is split into characters as the module does it (1200:015A): outside kanji mode
 * every byte is an ANK character (class 0), and ESC K (not as the last byte) is a character of
 * class 3 that starts kanji mode. In kanji mode the bytes go in pairs: ESC H is a character of
 * class 4 that ends kanji mode, a pair with first byte 00h is class 2, any other pair class 1.
 * A single byte left at the end in kanji mode is not a character. KNJ$ returns the bare pair
 * and only AKCNV$ adds ESC K / ESC H. Verified against two module versions. */

struct KMap {
	std::vector<uint8_t> cls;	/* per byte: class of a character's first byte, 80h for the rest */
	unsigned int cnt[6] = {};	/* KLEN: 0 all, 1 class 0, 2 classes 1+2, 3 class 1, 4 class 2, 5 classes 3+4 */
	bool odd = false;		/* a single byte left over in kanji mode */

	/* byte offset of character n (1-based), the end of the map if there is none */
	size_t offset(unsigned int n) const {
		for (size_t i=0;i < cls.size();i++)
			if (cls[i] != 0x80 && --n == 0) return i;
		return cls.size();
	}
};

static KMap kmap(const std::string &s) {
	KMap m;
	size_t i = 0,n = s.size();
	bool kanji = false;
	while (n != 0) {
		const uint8_t c = (uint8_t)s[i];
		if (!kanji) {
			if (c == 0x1B && n != 1 && s[i + 1] == 'K') {
				m.cls.push_back(3); m.cls.push_back(0x80); m.cnt[5]++;
				i += 2; n -= 2; kanji = true;
			}
			else {
				m.cls.push_back(0); m.cnt[1]++;
				i++; n--;
			}
			continue;
		}
		if (n == 1) { m.odd = true; break; }
		if (c == 0x1B && s[i + 1] == 'H') {
			m.cls.push_back(4); m.cnt[5]++;
			kanji = false;
		}
		else {
			m.cls.push_back(c == 0 ? 2 : 1); m.cnt[c == 0 ? 4 : 3]++;
		}
		m.cls.push_back(0x80);
		i += 2; n -= 2;
	}
	m.cnt[2] = m.cnt[3] + m.cnt[4];
	m.cnt[0] = m.cnt[1] + m.cnt[2] + m.cnt[5];
	return m;
}

/* the full-width JIS code AKCNV$ gives a half-width character */
static uint16_t ank_to_jis(uint8_t c) {
	static const char *const punct = " !\"#$%&'()*+,-./:;<=>?@[\\]_{|}~";
	static const uint16_t pj[] = { 0x2121,0x212A,0x2149,0x2174,0x2170,0x2173,0x2175,0x2147,0x214A,0x214B,0x2176,0x215C,
		0x2124,0x215D,0x2125,0x213F,0x2127,0x2128,0x2163,0x2161,0x2164,0x2129,0x2177,0x214E,0x216F,0x214F,0x2132,
		0x2150,0x2143,0x2151,0x2141 };
	static const uint16_t kana[63] = {
		0x2123,0x2156,0x2157,0x2122,0x2126,0x2572,0x2521,0x2523,0x2525,0x2527,0x2529,0x2563,0x2565,0x2567,0x2543,0x213C,
		0x2522,0x2524,0x2526,0x2528,0x252A,0x252B,0x252D,0x252F,0x2531,0x2533,0x2535,0x2537,0x2539,0x253B,0x253D,0x253F,
		0x2541,0x2544,0x2546,0x2548,0x254A,0x254B,0x254C,0x254D,0x254E,0x254F,0x2552,0x2555,0x2558,0x255B,0x255E,0x255F,
		0x2560,0x2561,0x2562,0x2564,0x2566,0x2568,0x2569,0x256A,0x256B,0x256C,0x256D,0x256F,0x2573,0x212B,0x212C };
	/* PC-98 character set extras: arrows, diamond and circle signs, 円年月日時分秒 */
	static const uint16_t f1[7] = { 0x315F,0x472F,0x376E,0x467C,0x3B7E,0x4A2C,0x4943 };
	if (c >= '0' && c <= '9') return (uint16_t)(0x2330 + (c - '0'));
	if (c >= 'A' && c <= 'Z') return (uint16_t)(0x2341 + (c - 'A'));
	if (c >= 'a' && c <= 'z') return (uint16_t)(0x2361 + (c - 'a'));
	if (c >= 0xA1 && c <= 0xDF) return kana[c - 0xA1];
	if (c >= 0x1C && c <= 0x1F) return (uint16_t)(0x222A + (c - 0x1C));
	if (c == 0xEC) return 0x217C;
	if (c == 0xED) return 0x217B;
	if (c >= 0xF1 && c <= 0xF7) return f1[c - 0xF1];
	if (c >= 0x20 && c < 0x7F) {
		const char *p = strchr(punct,(char)c);
		if (p != NULL && c != 0) return pj[p - punct];
	}
	return 0x2223;
}

/* an integer argument 1-255 (1200:0203) */
static unsigned int kanji_count_arg(void) {
	const int n = eval_int();
	if (n < 1 || n > 255) throw BasicError(E_ILLFUNC);
	return (unsigned int)n;
}

static std::string akcnv(const std::string &s) {
	const KMap m = kmap(s);
	if (m.odd) throw BasicError(E_ILLFUNC);
	std::string r;
	bool kanji = false;
	auto room = [&](size_t n) { if (r.size() + n > 0xFF) throw BasicError(E_STRLONG); };
	auto open = [&]() { if (!kanji) { room(2); r += "\x1B" "K"; kanji = true; } };
	auto close = [&]() { if (kanji) { room(2); r += "\x1B" "H"; kanji = false; } };
	for (size_t i=0;i < m.cls.size();i++) {
		const uint8_t c = m.cls[i],b = (uint8_t)s[i];
		if (c == 0) {
			if (b == 0x0A || b == 0x0D || b == 0x1B) { close(); room(1); r += (char)b; }
			else { open(); room(2); const uint16_t j = ank_to_jis(b); r += (char)(j >> 8); r += (char)j; }
		}
		else if (c == 1 || c == 2) { open(); room(2); r += s[i]; r += s[i + 1]; }
	}
	close();
	return r;
}

static std::string kacnv(const std::string &s) {
	const KMap m = kmap(s);
	if (m.odd) throw BasicError(E_ILLFUNC);
	std::string r;
	for (size_t i=0;i < m.cls.size();i++) {
		const uint8_t c = m.cls[i];
		if (c == 0) r += s[i];
		else if (c == 1 || c == 2) {
			const uint16_t j = (uint16_t)(((uint8_t)s[i] << 8) | (uint8_t)s[i + 1]);
			unsigned int k = 0;
			while (k < 0x100 && ank_to_jis((uint8_t)k) != j) k++;
			if (k == 0x100) throw BasicError(E_ILLFUNC);
			r += (char)k;
		}
	}
	return r;
}

static Value kanji_function(uint8_t fn) {
	switch (fn) {
		case 0x45: {	/* JIS$(s$): the first two bytes in hex */
			expect('('); const std::string a = eval_str(); expect(')');
			if (a.size() < 2) throw BasicError(E_ILLFUNC);
			char b[8]; snprintf(b,sizeof(b),"%02X%02X",(uint8_t)a[0],(uint8_t)a[1]);
			return Value::Str(b);
		}
		case 0x46: {	/* KNJ$(hex$): the two bytes of a 4-digit hex code (more characters are ignored) */
			expect('('); const std::string a = eval_str(); expect(')');
			if (a.size() < 4) throw BasicError(E_ILLFUNC);
			unsigned int j = 0;
			for (int i=0;i < 4;i++) {
				uint8_t c = (uint8_t)a[(size_t)i];
				if (c < 0x30) throw BasicError(E_ILLFUNC);
				if (c <= 0x39) c &= 0x0F;
				else {
					c &= 0xDF;
					if (c < 'A' || c > 'F') throw BasicError(E_ILLFUNC);
					c = (uint8_t)(c - 0x37);
				}
				j = (j << 4) | c;
			}
			if (j < 0x20 || (j > 0xFF && j != 0x1B4B && j != 0x1B48 && (j < 0x2121 || j > 0x73FF))) throw BasicError(E_ILLFUNC);
			return Value::Str(std::string(1,(char)(j >> 8)) + (char)j);
		}
		case 0x47: {	/* KTYPE(s$,n): class of character n */
			expect('('); const std::string a = eval_str();
			if (a.empty()) throw BasicError(E_ILLFUNC);
			expect(','); const unsigned int n = kanji_count_arg(); expect(')');
			const KMap m = kmap(a);
			if (n > m.cnt[0]) throw BasicError(E_ILLFUNC);
			return Value::Int(m.cls[m.offset(n)]);
		}
		case 0x48: {	/* KLEN(s$[,f]) */
			expect('('); const std::string a = eval_str(); int f = 0;
			if (accept(',')) { f = eval_int(); if (f < 0 || f > 5) throw BasicError(E_ILLFUNC); }
			expect(')');
			return Value::Int((int16_t)kmap(a).cnt[f]);
		}
		case 0x49: {	/* KMID$(s$,m[,n]): the bytes of characters m .. m+n-1 */
			expect('('); const std::string a = eval_str(); expect(','); const unsigned int st = kanji_count_arg();
			unsigned int n = 0x100;
			if (accept(',')) n = kanji_count_arg();
			expect(')');
			const KMap m = kmap(a);
			const size_t b = m.offset(st),e = m.offset(st + n);
			return Value::Str(a.substr(b,e - b));
		}
		case 0x4A: {	/* KEXT$(s$,f): f=0 the class 0 bytes, f=1 the class 1 and 2 pairs */
			expect('('); const std::string a = eval_str(); expect(','); const int f = eval_int(); expect(')');
			if (f < 0 || f > 1) throw BasicError(E_ILLFUNC);
			const KMap m = kmap(a);
			std::string r;
			for (size_t i=0;i < m.cls.size();i++) {
				if (f == 0 && m.cls[i] == 0) r += a[i];
				else if (f == 1 && (m.cls[i] == 1 || m.cls[i] == 2)) { r += a[i]; r += a[i + 1]; }
			}
			return Value::Str(r);
		}
		case 0x4B: {	/* KINSTR([n,]s$,t$) */
			expect('(');
			unsigned int n = 1;
			Value first = eval();
			if (!first.is_str()) {
				const int v = to_int16(first);
				if (v < 1 || v > 255) throw BasicError(E_ILLFUNC);
				n = (unsigned int)v;
				expect(','); first = Value::Str(eval_str());
			}
			expect(','); const std::string t = eval_str(); expect(')');

			/* the pattern loses a leading ESC K and a trailing ESC H */
			KMap pm = kmap(t);
			unsigned int pchars = pm.cnt[0];
			size_t pstart = 0,plen = t.size();
			if (pm.cnt[0] == pm.cnt[5]) plen = 0;
			else {
				if (!pm.cls.empty() && pm.cls[0] == 3) {
					plen -= 2; pchars--; pstart = 2;
					pm.cls.erase(pm.cls.begin(),pm.cls.begin() + 2);
				}
				const size_t L = pm.cls.size();
				if (L >= 2 && pm.cls[L - 1] == 0x80 && pm.cls[L - 2] == 4) { plen -= 2; pchars--; }
			}
			const std::string pat = t.substr(pstart,plen);
			const uint8_t pclass = pm.cls.empty() ? 0xFF : pm.cls[0];

			const std::string &s1 = first.s;
			const KMap m = kmap(s1);
			size_t off = m.offset(n);
			if (off >= m.cls.size()) return Value::Int(0);
			if (pchars == 0) return Value::Int((int16_t)n);
			for (unsigned int pos=n;;pos++) {
				if (pos - 1 + pchars > m.cnt[0]) return Value::Int(0);
				if (m.cls[off] == pclass && (plen == 0 || s1.compare(off,plen,pat) == 0)) return Value::Int((int16_t)pos);
				do off++; while (off < m.cls.size() && m.cls[off] == 0x80);
			}
		}
		case 0x4C: { expect('('); const std::string a = eval_str(); expect(')'); return Value::Str(akcnv(a)); }
		default: { expect('('); const std::string a = eval_str(); expect(')'); return Value::Str(kacnv(a)); }
	}
}

/* ---- PRINT USING ---- */

/* one numeric field of a PRINT USING format */
struct UsingField {
	bool plus = false;		/* leading '+' */
	bool trail_plus = false,trail_minus = false;
	bool star = false,currency = false,comma = false,expo = false;
	int left = 0;			/* positions before the point (incl. ** and currency) */
	int right = 0;			/* digits after the point */
	bool point = false;
};

/* the digits of |v| rounded to `dec` decimals, honouring the value's precision */
static std::string using_fixed(long double v,uint8_t type,int dec) {
	char b[400];
	snprintf(b,sizeof(b),"%.*Le",type == T_DBL ? 15 : 5,fabsl(v));	/* 16 / 6 digits, as PRINT */
	const long double r = strtold(b,NULL);
	snprintf(b,sizeof(b),"%.*Lf",dec,r);
	return b;
}

static std::string using_number(const UsingField &f,const Value &v) {
	const bool neg = v.num() < 0;
	std::string out;
	if (f.expo) {
		/* mantissa digits: positions before the point less one for the sign */
		int ld = f.left - ((f.plus || f.trail_plus || f.trail_minus) ? 0 : 1);
		if (ld < 0) ld = 0;
		const int sig = std::max(ld + f.right,1);
		long double a = fabsl(v.num());
		int e = 0;
		std::string digits;
		if (a != 0) {
			char b[64];
			snprintf(b,sizeof(b),"%.*Le",sig - 1,a);
			for (const char *q=b;*q && *q != 'e';q++) if (*q >= '0' && *q <= '9') digits += *q;
			e = atoi(strchr(b,'e') + 1) + 1 - ld;
		}
		else digits = std::string((size_t)sig,'0');
		std::string m = digits.substr(0,(size_t)ld);
		if (f.point) m += "." + digits.substr((size_t)ld);
		char eb[16];
		snprintf(eb,sizeof(eb),"%c%c%02d",v.type == T_DBL ? 'D' : 'E',e < 0 ? '-' : '+',e < 0 ? -e : e);
		out = m + eb;
		if (f.plus) out = std::string(1,neg ? '-' : '+') + out;
		else if (!f.trail_plus && !f.trail_minus) out = std::string(1,neg ? '-' : ' ') + out;
	}
	else {
		std::string num = using_fixed(v.num(),v.type,f.right);
		std::string ip = num.substr(0,num.find('.'));
		std::string fp = (num.find('.') != std::string::npos) ? num.substr(num.find('.') + 1) : "";
		if (f.comma) {
			std::string c;
			for (size_t i=0;i < ip.size();i++) {
				if (i > 0 && (ip.size() - i) % 3 == 0) c += ',';
				c += ip[i];
			}
			ip = c;
		}
		if (ip == "0") {
			/* a leading zero only if there is a free position for it */
			int room = f.left - (f.currency ? 1 : 0) - ((neg && !f.plus && !f.trail_plus && !f.trail_minus) || f.plus ? 1 : 0);
			if (room < 1) ip = "";
		}
		std::string l = ip;
		if (f.currency) l = "\\" + l;	/* the yen sign */
		if (f.plus) l = std::string(1,neg ? '-' : '+') + l;
		else if (neg && !f.trail_plus && !f.trail_minus) l = "-" + l;
		bool overflow = false;
		if ((int)l.size() > f.left) overflow = true;
		else l = std::string((size_t)(f.left - (int)l.size()),f.star ? '*' : ' ') + l;
		out = l;
		if (f.point) out += "." + fp;
		if (overflow) out = "%" + out;
	}
	if (f.trail_plus) out += neg ? '-' : '+';
	else if (f.trail_minus) out += neg ? '-' : ' ';
	return out;
}

static void print_using(bool printer) {
	tp++;	/* USING */
	const std::string fmt = eval_str();
	if (getb() != ';') throw BasicError(E_SYNTAX);
	size_t pos = 0;
	bool any_field = false,newline = true;

	for (;;) {
		if (at_end()) break;
		/* literal text up to the next field */
		std::string lit;
		Value item;
		bool have_item = false;
		for (;;) {
			if (pos >= fmt.size()) {
				if (!any_field) throw BasicError(E_ILLFUNC);
				print_out(lit,printer);
				lit.clear();
				pos = 0;
			}
			const char c = fmt[pos];
			const char c1 = pos + 1 < fmt.size() ? fmt[pos + 1] : 0;
			const char c2 = pos + 2 < fmt.size() ? fmt[pos + 2] : 0;
			if (c == '_' && c1) { lit += c1; pos += 2; continue; }
			/* string fields */
			if (c == '!' || c == '@' || c == '&') {
				size_t w = 0;
				if (c == '&') {
					size_t k = pos + 1;
					while (k < fmt.size() && fmt[k] == ' ') k++;
					if (k >= fmt.size() || fmt[k] != '&') { lit += c; pos++; continue; }
					w = k - pos + 1;
				}
				any_field = true;
				print_out(lit,printer);
				lit.clear();
				item = eval();
				if (!item.is_str()) throw BasicError(E_TYPE);
				have_item = true;
				std::string o = item.s;
				if (c == '!') o = o.substr(0,1), o.resize(1,' ');
				else if (c == '&') { o.resize(w,' '); }
				print_out(o,printer);
				pos += (c == '&') ? w : 1;
				break;
			}
			/* numeric fields */
			const bool starts = (c == '#') || (c == '.' && c1 == '#') || (c == '*' && c1 == '*') ||
				(c == '\\' && c1 == '\\') || (c == '+' && (c1 == '#' || c1 == '.' || (c1 == '*' && c2 == '*') || (c1 == '\\' && c2 == '\\')));
			if (!starts) { lit += c; pos++; continue; }
			UsingField f;
			if (fmt[pos] == '+') { f.plus = true; f.left++; pos++; }	/* the sign has its own position */
			if (pos + 1 < fmt.size() && fmt[pos] == '*' && fmt[pos + 1] == '*') {
				f.star = true; f.left += 2; pos += 2;
				if (pos < fmt.size() && fmt[pos] == '\\') { f.currency = true; f.left++; pos++; }
			}
			else if (pos + 1 < fmt.size() && fmt[pos] == '\\' && fmt[pos + 1] == '\\') { f.currency = true; f.left += 2; pos += 2; }
			while (pos < fmt.size() && (fmt[pos] == '#' || fmt[pos] == ',')) {
				if (fmt[pos] == ',') f.comma = true;
				f.left++; pos++;
			}
			if (pos < fmt.size() && fmt[pos] == '.') {
				f.point = true; pos++;
				while (pos < fmt.size() && fmt[pos] == '#') { f.right++; pos++; }
			}
			if (fmt.compare(pos,4,"^^^^") == 0) { f.expo = true; pos += 4; }
			if (pos < fmt.size() && fmt[pos] == '+' && !f.plus) { f.trail_plus = true; pos++; }
			else if (pos < fmt.size() && fmt[pos] == '-' && !f.plus) { f.trail_minus = true; pos++; }
			any_field = true;
			print_out(lit,printer);
			lit.clear();
			item = eval();
			if (item.is_str()) throw BasicError(E_TYPE);
			have_item = true;
			print_out(using_number(f,item),printer);
			break;
		}
		(void)have_item;
		newline = true;
		if (accept(';') || accept(',')) {
			newline = false;
			continue;
		}
		break;
	}
	/* the literal text after the last field */
	if (any_field) {
		std::string lit;
		while (pos < fmt.size()) {
			const char c = fmt[pos];
			if (c == '_' && pos + 1 < fmt.size()) { lit += fmt[pos + 1]; pos += 2; continue; }
			if (c == '#' || c == '!' || c == '@' || c == '&' || c == '+' || (c == '.' && pos + 1 < fmt.size() && fmt[pos + 1] == '#') ||
				(c == '*' && pos + 1 < fmt.size() && fmt[pos + 1] == '*') || (c == '\\' && pos + 1 < fmt.size() && fmt[pos + 1] == '\\')) break;
			lit += c;
			pos++;
		}
		print_out(lit,printer);
	}
	if (newline) print_out("\r\n",printer);
}

static void stmt_print(bool printer) {
	cost(C_PRINT);
	const unsigned int width = printer ? (unsigned int)rw(W_LWIDTH) : out_width();
	auto out_col = [printer](void) -> unsigned int { return printer ? (unsigned int)rw(W_LPOS) : n88::out_col(); };
	const unsigned int zone_last = (width / 14) * 14 - (width % 14 == 0 ? 14 : 0);
	bool newline = true;
	for (;;) {
		if (at_end()) break;
		const uint8_t c = peek();
		if (c == TK_USING) { print_using(printer); return; }
		if (c == ';') { tp++; newline = false; continue; }
		if (c == ',') {
			tp++;
			newline = false;
			const unsigned int x = out_col();
			if (x >= zone_last) print_out("\r\n",printer);
			else print_out(std::string(14 - (x % 14),' '),printer);
			continue;
		}
		if (c == TK_TAB || c == TK_SPC) {
			tp++;
			expect('(');
			int n = eval_int();
			expect(')');
			if (n < 0) n = 0;
			n %= (int)width;
			const int x = (int)out_col();
			if (c == TK_TAB) {
				if (n < x) { print_out("\r\n",printer); print_out(std::string((size_t)n,' '),printer); }
				else print_out(std::string((size_t)(n - x),' '),printer);
			}
			else print_out(std::string((size_t)n,' '),printer);
			newline = false;
			continue;
		}
		Value v = eval();
		std::string s;
		if (v.is_str()) {
			cost(C_PRINT_STR);
			s = v.s;
		}
		else {
			cost(v.type == T_INT ? C_PRINT_INT : (v.type == T_SNG ? C_PRINT_SNG : C_PRINT_DBL));
			s = num_to_text(v) + " ";
			if (out_col() + s.size() > width && out_col() != 0) print_out("\r\n",printer);
		}
		print_out(s,printer);
		newline = true;
	}
	if (newline) print_out("\r\n",printer);
}

/* ---- INPUT ---- */

static void stmt_input(bool line_input) {
	std::string prompt;
	bool question = true;
	if (peek() == '"') {
		tp++;
		for (const uint16_t e = str_body_end(tp);tp < e;) prompt += (char)rb(tp++);
		if (rb(tp) == '"') tp++;
		const uint8_t c = getb();
		if (c == ',') question = false;
		else if (c != ';') throw BasicError(E_SYNTAX);
	}
	const uint16_t vars = tp;
	if (line_input) question = false;

	for (;;) {
		tp = vars;
		con_out(prompt);
		if (question) con_out("? ");
		std::string line;
		if (!con_input_line(line,true)) throw BasicError(0xFF);	/* break */
		if (line_input) {
			VarRef r = var_ref();
			if (r.type != T_STR) throw BasicError(E_TYPE);
			set_var(r,Value::Str(line));
			return;
		}
		/* split and assign */
		size_t pos = 0;
		bool redo = false;
		std::vector<std::pair<VarRef,Value> > assigns;
		for (;;) {
			VarRef r = var_ref();
			while (pos < line.size() && line[pos] == ' ') pos++;
			std::string item;
			if (r.type == T_STR) {
				if (pos < line.size() && line[pos] == '"') {
					pos++;
					while (pos < line.size() && line[pos] != '"') item += line[pos++];
					if (pos < line.size()) pos++;
					while (pos < line.size() && line[pos] == ' ') pos++;
				}
				else {
					while (pos < line.size() && line[pos] != ',') item += line[pos++];
					while (!item.empty() && item.back() == ' ') item.pop_back();
				}
				assigns.push_back(std::make_pair(r,Value::Str(item)));
			}
			else {
				while (pos < line.size() && line[pos] != ',') item += line[pos++];
				Value v; bool ovf = false;
				size_t used = item.empty() ? 0 : parse_number(item.c_str(),v,ovf);
				size_t k = used;
				while (k < item.size() && item[k] == ' ') k++;
				if (item.find_first_not_of(' ') == std::string::npos) v = Value::Int(0);
				else if (used == 0 || k != item.size()) { redo = true; break; }
				assigns.push_back(std::make_pair(r,v));
			}
			const bool more = accept(',');
			const bool have = (pos < line.size() && line[pos] == ',');
			if (have) pos++;
			if (more != have) { redo = true; break; }
			if (!more) break;
		}
		if (redo) { con_out("?Redo from start\r\n"); continue; }
		for (auto &a : assigns) set_var(a.first,a.second);
		return;
	}
}

/* KINPUT var$ (E800:96FF): a space first on an odd column, the prompt full-width "？" and space, then
 * the string variable (no prompt string) and the INT 97h editor, where only hex JIS-code entry types */
static void stmt_kinput(void) {
	if (rw(W_CSRX) & 1) con_out(" ");
	con_out("\x1BK!)!!\x1BH");
	VarRef r = var_ref();
	if (r.type != T_STR) throw BasicError(E_TYPE);
	end_of_statement();
	std::string line;
	con_kinput = true;
	const bool got = con_input_line(line,true);
	con_kinput = false;
	if (!got) throw BasicError(0xFF);	/* break */
	set_var(r,Value::Str(line));
}

/* ---- LIST ---- */

static void stmt_list(bool printer) {
	uint16_t a = 0,b = 0xFFFF;
	if (!at_end()) {
		if (peek() != OP_SUB) a = parse_line_number();
		if (accept(OP_SUB)) { if (!at_end()) b = parse_line_number(); }
		else b = a;
	}
	bool exact;
	for (uint16_t p=find_line(a,exact);line_len(p) != 0 && line_num(p) <= b;p = (uint16_t)(p + line_len(p))) {
		if (break_pending()) break;
		ww(W_DOTLINE,line_num(p));
		print_out(list_line(p) + "\r\n",printer);
		cost(C_LIST_LINE);
		pay_cost();
	}
}

/* ---- EDIT ---- */

/* bit 0800h of W_CONFLAGS: EDIT mode (DISK BASIC). CLR leaves it; the ROLL keys show the
 * next or previous program line instead of scrolling. */
enum : uint16_t { CF_EDITMODE = 0x0800 };
static bool edit_shown = false;	/* EDIT showed a line: back to the input without "Ok" */

static void stmt_edit(void) {
	if (rb(0x06D7)) throw BasicError(E_ILLFUNC);	/* protected program */
	uint16_t n = 0;	/* no argument: line 0 */
	if (!at_end()) {
		const uint8_t c = peek();
		if (c == 0x0E || c == 0x0D || c == '.') n = parse_line_number();
		else if (c == '*') n = line_num(parse_line_target());
		/* other numbers (not &H/&O ones) and a minus sign: Illegal function call */
		else if ((c >= 0x0F && c <= 0x1F) || c == OP_SUB) throw BasicError(E_ILLFUNC);
		else throw BasicError(E_SYNTAX);
		if (!at_end()) throw BasicError(E_ILLFUNC);
	}
	/* the screen is cleared before the line is looked up */
	con_cls();
	bool exact;
	const uint16_t p = find_line(n,exact);
	if (!exact) throw BasicError(E_UNDEF_LINE);
	ww(W_EDITLINE,n);
	ww((uint16_t)(W_EDITLINE + 2),n);
	/* the line goes one row below the top, the cursor to its start */
	uint16_t row = (uint16_t)rw(W_WTOP);
	if (row != rw(W_WBOT)) row++;
	ww(W_CSRY,row); ww(W_CSRX,0);
	con_out(list_line(p));
	ww(W_CSRY,row); ww(W_CSRX,0);
	if (st.disk) ww(W_CONFLAGS,(uint16_t)(rw(W_CONFLAGS) | CF_EDITMODE));
	/* the rest of the line (or the program) is abandoned */
	edit_shown = true;
	throw BasicError(0xFE);
}

/* the line number at the start of a screen row, as the DISK BASIC module reads it: digits,
 * spaces skipped, up to the first other character or a 16-bit overflow */
static uint16_t edit_row_number(unsigned int row) {
	uint32_t v = 0,next = 0;
	for (unsigned int col=0;col < rw(W_COLS);col++) {
		const uint16_t c = con_cell(row,col);
		if (c > 0xFF) break;
		if (c == ' ') continue;
		if (c < '0' || c > '9') break;
		v = (uint32_t)(c - '0' + next) & 0xFFFF;
		if (v * 10 > 0xFFFF) break;
		next = v * 10;
	}
	return (uint16_t)v;
}

/* where line number n stands in the program: exact (then next = the line after it, 0 at the
 * end) or not (next = the first line above n, 0 if none); prev = the line before */
struct EditStep { bool exact = false; uint16_t prev = 0,next = 0; };

static EditStep edit_step(uint16_t n) {
	EditStep s;
	for (uint16_t p=first_line();line_len(p) != 0;p = (uint16_t)(p + line_len(p))) {
		if (n < line_num(p)) { s.next = p; return s; }
		if (n == line_num(p)) {
			const uint16_t q = (uint16_t)(p + line_len(p));
			s.exact = true;
			s.next = line_len(q) != 0 ? q : 0;
			return s;
		}
		s.prev = p;
	}
	return s;
}

/* shows a program line at the cursor; the cursor stays at its start */
static void edit_show(uint16_t p) {
	const uint16_t y = rw(W_CSRY),x = rw(W_CSRX);
	con_out(list_line(p) + "\r");
	ww(W_CSRY,y); ww(W_CSRX,x);
}

/* the rows a listed line takes */
static unsigned int edit_rows(uint16_t p) {
	const std::string t = list_line(p);
	unsigned int lf = 0;
	for (char ch : t) if (ch == 0x0A) lf++;
	return (unsigned int)(t.size() - lf) / rw(W_COLS) + 1 + lf;
}

/* ROLL UP / ROLL DOWN in EDIT mode (the DISK BASIC module's INT C7h). The line numbers at
 * the starts of the logical lines on the screen say where the screen is in the program:
 * ROLL UP adds the line after the last one below the text, ROLL DOWN scrolls down and adds
 * the line before the first one at the top. Without such a line the screen just scrolls. */
static void edit_roll(bool up) {
	const unsigned int top = rw(W_WTOP),bot = rw(W_WBOT);
	std::vector<uint16_t> nums;
	for (unsigned int row=top;row <= bot;) {
		const uint16_t c = con_cell(row,0);
		if (c >= '1' && c <= '9') nums.push_back(edit_row_number(row));
		row++;
		while (row <= bot && (con_rowflags(row - 1) & 0x80)) row++;
	}
	EditStep s;
	bool found = false;
	if (up) {
		for (size_t i=nums.size();i-- > 0 && !found;) { s = edit_step(nums[i]); found = s.exact; }
		if (!found) s = edit_step(rw(W_EDITLINE));
		if (s.next == 0) {
			ww(W_EDITLINE,0xFFFF);
			con_scroll_rows(true,1);
			return;
		}
		ww(W_EDITLINE,line_num(s.next));
		/* below the last row with text (or its continuation row) */
		int r = (int)bot;
		for (;r >= (int)top;r--) {
			bool blank = true;
			for (unsigned int col=0;col < rw(W_COLS) && blank;col++) blank = con_cell((unsigned int)r,col) == 0x20;
			if (!blank) break;
		}
		const unsigned int row = r < (int)top ? top : ((con_rowflags((unsigned int)r) & 0x80) ? (unsigned int)r + 1 : (unsigned int)r);
		const int need = (int)edit_rows(s.next),room = (int)bot - (int)row;
		if (need > room) con_scroll_rows(true,(unsigned int)(need - room));	/* the cursor goes below the text */
		else { ww(W_CSRY,(uint16_t)(row + 1)); ww(W_CSRX,0); }
		edit_show(s.next);
	}
	else {
		for (size_t i=0;i < nums.size() && !found;i++) { s = edit_step(nums[i]); found = s.exact; }
		if (!found) s = edit_step(rw(W_EDITLINE));
		if (s.prev == 0) {
			ww(W_EDITLINE,0);
			con_scroll_rows(false,1);
			return;
		}
		ww(W_EDITLINE,line_num(s.prev));
		con_scroll_rows(false,edit_rows(s.prev));
		edit_show(s.prev);
	}
}

/* ---- error reporting ---- */

static void error_report(uint8_t code) {
	/* the sound extension: its own errors stop the sound here, any other error through
	 * its error hook */
	const bool own = snd_error_raised;
	snd_error_raised = false;
	const char *sm = NULL;
	if (own) { snd_own_error(); sm = snd_error_message(code); }
	else snd_error_hook();
	con_newline_if_needed();
	std::string m = sm != NULL ? sm : error_message(code);
	if (running && rw(W_CURLINE) != 0xFFFF) {
		char b[16];
		snprintf(b,sizeof(b)," in %u",rw(W_CURLINE));
		m += b;
	}
	con_out(m + "\r\n");
	beep();
}

/* ------------------------------------------------------------------------------------- */
/* statement loop                                                                         */

static void exec_statement(void) {
	cost(C_STMT);
	const uint8_t c = peek();
	if (is_letter(c)) {
		/* SYSTEM: back to DOS (DBXBASIC only) */
		if (st.dos && c == 'S' && rb((uint16_t)(tp + 1)) == 5) {
			bool sys = true;
			for (uint16_t i=0;i < 5 && sys;i++) sys = rb((uint16_t)(tp + 2 + i)) == (uint8_t)"YSTEM"[i];
			if (sys) {
				const uint16_t save = tp;
				tp = (uint16_t)(tp + 7);
				if (at_end()) throw BasicExit();
				tp = save;
			}
		}
		if (snd_installed() && snd_statement()) return;
		do_let();
		return;
	}
	if (snd_installed()) snd_token(c);
	tp++;
	switch (c) {
		case '*':	/* a label at the start of a line */
			tp = (uint16_t)(tp + 2 + rb((uint16_t)(tp + 1)));
			break;
		case TK_PRINT:
			if (accept('#')) { stmt_print_file(); break; }
			stmt_print(false);
			break;
		case TK_LPRINT: stmt_print(true); break;
		case TK_LET: do_let(); break;
		case TK_IF: stmt_if(); break;
		case TK_GOTO: cost(C_GOTO); goto_line_ptr(parse_line_target()); break;
		case TK_GOSUB: {
			cost(C_GOSUB); const uint16_t t = parse_line_target(); end_of_statement(); stmt_gosub_to(t,0); break; }
		case TK_RETURN: stmt_return(); break;
		case TK_FOR: stmt_for(); break;
		case TK_NEXT: stmt_next(); break;
		case TK_WHILE: stmt_while(); break;
		case TK_WEND: stmt_wend(); break;
		case TK_ELSE: tp = (uint16_t)(cur_line + line_len(cur_line) - 1); break;
		case TK_DATA: skip_statement(); break;
		case TK_READ: stmt_read(); break;
		case TK_RESTORE: stmt_restore(); break;
		case TK_DIM: stmt_dim(); break;
		case TK_ERASE: stmt_erase(); break;
		case TK_DEFINT: stmt_deftype(T_INT); break;
		case TK_DEFSNG: stmt_deftype(T_SNG); break;
		case TK_DEFDBL: stmt_deftype(T_DBL); break;
		case TK_DEFSTR: stmt_deftype(T_STR); break;
		case TK_DEF: stmt_def(); break;
		case TK_ON: stmt_on(); break;
		case TK_ERROR: stmt_error(); break;
		case TK_RESUME: stmt_resume(); break;
		case TK_SWAP: stmt_swap(); break;
		case TK_CLS: {
			int n = 1;
			if (!at_end()) n = eval_byte();
			if (n < 1 || n > 3) throw BasicError(E_ILLFUNC);
			if (n & 1) con_putc(0x0C);
			if (n & 2) lio_call(0xA5);
			break;
		}
		case TK_LOCATE: stmt_locate(); break;
		case TK_COLOR: stmt_color(); break;
		case TK_CONSOLE: stmt_console(); break;
		case TK_WIDTH: stmt_width(); break;
		case TK_KEY: stmt_key(); break;
		case TK_BEEP: stmt_beep(); break;
		case TK_POKE: stmt_poke(); break;
		case TK_OUT: stmt_out(); break;
		case TK_WAIT: stmt_wait(); break;
		case TK_CALL: stmt_call(); break;
		case TK_CLEAR: stmt_clear(); break;
		case TK_INPUT:
			if (accept('#')) { stmt_input_file(false); break; }
			stmt_input(false);
			break;
		case TK_LINE:
			if (accept(TK_INPUT)) {
				if (accept('#')) { stmt_input_file(true); break; }
				stmt_input(true);
				break;
			}
			stmt_line();
			break;
		case TK_SCREEN: stmt_screen(); break;
		case TK_PSET_T: stmt_pset(false); break;
		case TK_PRESET_T: stmt_pset(true); break;
		case TK_CIRCLE: stmt_circle(); break;
		case TK_PAINT: stmt_paint(); break;
		case TK_ROLL: stmt_roll(); break;
		case TK_GET:
			/* GET@/PUT@ (the @ may be left out before the coordinates) or a file record */
			if (accept('@') || peek() == '(' || peek() == TK_STEP) { stmt_get_at(); break; }
			stmt_getput(false);
			break;
		case TK_PUT:
			/* GET@/PUT@ (the @ may be left out before the coordinates) or a file record */
			if (accept('@') || peek() == '(' || peek() == TK_STEP) { stmt_put_at(); break; }
			stmt_getput(true);
			break;
		case TK_LOAD: stmt_load(false); break;
		case TK_HELP: trap_switch(TRAP_HELP); break;
		case TK_SAVE: stmt_save(); break;
		case TK_MERGE: stmt_merge(); break;
		case TK_CHAIN: stmt_chain(); break;
		case TK_COMMON: common_seen = true; while (!at_end()) tp++; break;
		case TK_BLOAD: stmt_bload(); break;
		case TK_BSAVE: stmt_bsave(); break;
		case TK_KILL: stmt_kill(); break;
		case TK_NAME: stmt_name(); break;
		case TK_FILES: stmt_files(false); break;
		case TK_LFILES: stmt_files(true); break;
		case TK_COPY: stmt_copy(); break;
		case TK_MON: stmt_mon(); break;
		case TK_MOTOR: stmt_motor(); break;
		case TK_TERM: stmt_term(); break;
		case TK_KINPUT: stmt_kinput(); break;
		case TK_COM: {	/* COM ON|OFF|STOP: all three COM traps (E800:257A) */
			const uint16_t at = tp;
			for (unsigned int i=0;i < 3;i++) { tp = at; trap_switch((uint16_t)(TRAP_COM + 4 * i)); }
			break;
		}
		case TK_OPEN: stmt_open(); break;
		case TK_CLOSE: stmt_close(); break;
		case TK_FIELD: stmt_field(); break;
		case TK_DSKO: stmt_dsko(); break;
		case TK_LSET: stmt_lrset(false); break;
		case TK_RSET: stmt_lrset(true); break;
		case TK_WRITE: stmt_write(); break;
		case TK_RANDOMIZE: {
			int16_t n;
			if (at_end()) {
				for (;;) {
					con_out("Random number seed (-32768 to 32767)? ");
					std::string l;
					if (!con_input_line(l,true)) throw BasicError(0xFF);
					Value v; bool ovf = false;
					if (parse_number(l.c_str(),v,ovf) == 0 || v.num() < -32768 || v.num() > 32767) continue;
					n = to_int16(v);
					break;
				}
			}
			else n = eval_int();
			randomize(n);
			break;
		}
		case TK_TRON: wb(W_TRON,1); break;
		case TK_TROFF: wb(W_TRON,0); break;
		case TK_END:
			end_of_statement();
			cont_ok = running; cont_line = cur_line; cont_tp = tp; cont_cstk = rw(W_CSTKPTR);
			throw BasicError(0xFE);	/* back to direct mode without a message */
		case TK_STOP:
			if (peek() == TK_ON || peek() == TK_OFF || peek() == TK_STOP) { trap_switch(TRAP_STOP); break; }
			end_of_statement();
			cont_ok = running; cont_line = cur_line; cont_tp = tp; cont_cstk = rw(W_CSTKPTR);
			throw BasicError(0xFD);
		case TK_CONT:
			if (!cont_ok) throw BasicError(E_CANTCONT);
			cur_line = cont_line;
			running = (cur_line != W_KBUF);
			ww(W_LINEPTR,cur_line);
			ww(W_CURLINE,running ? line_num(cur_line) : 0xFFFF);
			tp = cont_tp;
			ww(W_CSTKPTR,cont_cstk);
			throw Jump();
		case TK_NEW:
			new_program();
			throw BasicError(0xFE);
		case TK_RUN:
			ww(W_CONFLAGS,(uint16_t)(rw(W_CONFLAGS) & ~CF_EDITMODE));
			if (!at_end()) {
				const uint8_t a = peek();
				if (a == 0x0E || a == 0x0D || a == '*') {
					const uint16_t p = parse_line_target();
					end_of_statement();
					clear_vars();
					goto_line_ptr(p);
				}
				stmt_load(true);
				break;
			}
			clear_vars();
			if (line_len(first_line()) == 0) throw BasicError(0xFE);
			goto_line_ptr(first_line());
			break;
		case TK_LIST: stmt_list(false); break;
		case TK_EDIT: stmt_edit(); break;
		case TK_LLIST: stmt_list(true); break;
		case TK_DELETE: stmt_delete(); break;
		case TK_AUTO: stmt_auto(); break;
		case TK_RENUM: stmt_renum(); break;
		case TK_OPTION: {
			if (!(peek() == 'B' && rb((uint16_t)(tp + 1)) == 3)) throw BasicError(E_SYNTAX);
			tp += 5;
			const uint8_t n = eval_byte();
			if (n > 1) throw BasicError(E_SYNTAX);
			if (rb(0x0766) || vr(VH_CTAB + 52) != 0) throw BasicError(E_DUPDEF);
			ww(W_OPTBASE,n);
			wb(0x0766,1);
			break;
		}
		case 0xFF: {
			const uint8_t f = rb(tp++);
			if (f == (0x80 | FN_MID)) { stmt_mid_assign(); break; }
			if (f == (0x80 | FN_VIEW)) { stmt_view(); break; }
			if (f == (0x80 | FN_WINDOW)) { stmt_window(); break; }
			if (f == (0x80 | FN_POINT)) { int x,y; gfx_point(x,y); break; }
			if (f == (0x80 | FN_TIME) && (peek() == TK_ON || peek() == TK_OFF || peek() == TK_STOP)) { trap_switch(TRAP_TIME); break; }
			if (f == (0x80 | FN_TIME) || f == (0x80 | FN_DATE)) {
				expect(OP_EQ);
				set_clock(f == (0x80 | FN_TIME),eval_str());
				break;
			}
			throw BasicError(E_SYNTAX);
		}
		default:
			throw BasicError(E_SYNTAX);
	}
}

/* run from (cur_line, tp) until the program ends, stops, or an error is reported */
static void execute(void) {
	uint32_t counter = 0;
	for (;;) {
		try {
			for (;;) {
				/* statement boundary */
				pay_cost();
				skip_spaces();
				uint8_t b = rb(tp);
				if (b == ':') { tp++; continue; }
				if (b == 0x00) {
					if (!running) return;
					const uint16_t next = (uint16_t)(cur_line + line_len(cur_line));
					if (line_len(next) == 0) {
						if (rb(W_INERR)) throw BasicError(E_NO_RESUME);
						cont_ok = false;
						running = false;
						return;
					}
					cur_line = next;
					ww(W_LINEPTR,cur_line);
					ww(W_CURLINE,line_num(cur_line));
					tp = (uint16_t)(cur_line + 4);
					trace_line();
					skip_spaces();
					if (rb(tp) == '*' ) { tp++; tp = (uint16_t)(tp + 2 + rb((uint16_t)(tp + 1))); }
					continue;
				}
				poll_traps();
				if (((++counter & 15) == 0 || running) && !stop_key_trapped()) {
					if (break_pending()) {
						if (!running) throw BasicError(0xFC);
						cont_ok = true; cont_line = cur_line; cont_tp = tp; cont_cstk = rw(W_CSTKPTR);
						throw BasicError(0xFC);
					}
				}
				if (snd_allocated()) {
					const uint16_t h = snd_statement_start(!running);
					if (h != 0) stmt_gosub_to(h,0x0080);	/* the ROM's frame has 0080h as the trap entry */
				}
				stmt_start = tp;
				stmt_cstk = rw(W_CSTKPTR);
				exec_statement();
				skip_spaces();
				b = rb(tp);
				if (b != 0x00 && b != ':') throw BasicError(E_SYNTAX);
			}
		}
		catch (Jump &) {
			continue;
		}
		catch (BasicError &e) {
			if (e.code != 0xFE) {
				/* for the HELP key: the line and the token where it happened (a break: the
				 * statement about to run) */
				uint16_t pos = tp;
				while (is_space(rb(pos))) pos++;
				if (e.code != 0xFC && last_tok >= cur_line + 4 && last_tok < cur_line + line_len(cur_line)) pos = last_tok;
				ww(W_ERRLINE,cur_line);
				ww(W_ERRPOS,pos);
			}
			if (e.code >= 0xFC) {	/* END/NEW (FE), STOP (FD), break (FC), cancelled input (FF) */
				const bool was_running = running;
				running = false;
				if (e.code == 0xFE) return;
				if (e.code == 0xFF) {
					cont_ok = was_running;
					cont_line = cur_line; cont_tp = stmt_start; cont_cstk = stmt_cstk;
				}
				if (e.code == 0xFC && was_running) con_out("^C\r\n");	/* at the cursor */
				con_newline_if_needed();
				std::string m = "Break";
				if (was_running && rw(W_CURLINE) != 0xFFFF) {
					char t[16];
					snprintf(t,sizeof(t)," in %u",rw(W_CURLINE));
					m += t;
				}
				con_out(m + "\r\n");
				return;
			}
			ww(W_ERR,e.code);
			ww(W_ERL,running ? rw(W_CURLINE) : 0xFFFF);
			if (running) ww(W_DOTLINE,rw(W_CURLINE));
			err_line = cur_line; err_stmt = stmt_start; err_cstk = stmt_cstk;
			if (!snd_error_raised) snd_error_hook();
			/* the sound extension's own errors go to ON ERROR in direct mode too */
			if (rw(W_ONERROR) != 0 && !rb(W_INERR) && (running || snd_error_raised)) {
				snd_error_raised = false;
				running = true;
				wb(W_INERR,1);
				ww(W_CSTKPTR,stmt_cstk);
				const uint16_t p = rw(W_ONERROR);
				cur_line = p;
				ww(W_LINEPTR,p);
				ww(W_CURLINE,line_num(p));
				tp = (uint16_t)(p + 4);
				continue;
			}
			ww(W_CSTKPTR,stmt_cstk);
			error_report(e.code);
			running = false;
			return;
		}
	}
}

/* ------------------------------------------------------------------------------------- */
/* direct mode                                                                            */

/* every input line is crunched into W_KBUF (program lines too, with their number as a
 * constant); the HELP key shows it when there was no error since */
static void kbuf_store(const std::string &raw) {
	std::vector<uint8_t> t = crunch(raw);
	ww(W_KBUF,(uint16_t)(t.size() + 5));
	ww((uint16_t)(W_KBUF + 2),0xFFFF);
	for (size_t i=0;i < t.size();i++) wb((uint16_t)(W_KBUF + 4 + i),t[i]);
	wb((uint16_t)(W_KBUF + 4 + t.size()),0);
	ww((uint16_t)(W_KBUF + 5 + t.size()),0);
	ww(W_ERRLINE,W_KBUF);
	ww(W_ERRPOS,W_KBUF);
}

/* the HELP key in the direct-mode input: lists the line of the last error (or break) on
 * the next row with the cursor on the error position, as EDIT does (EDIT mode in DISK
 * BASIC); then the input line is shown instead */
static bool help_display(void) {
	if (rb(0x06D7)) { error_report(E_ILLFUNC); return false; }	/* protected program */
	con_newline_if_needed();
	const uint16_t p = rw(W_ERRLINE),pos = rw(W_ERRPOS);
	bool valid = p == W_KBUF;
	for (uint16_t q=first_line();!valid && line_len(q) != 0;q = (uint16_t)(q + line_len(q))) valid = q == p;
	if (valid && line_len(p) != 0) {
		size_t col;
		con_out(list_line(p,pos,&col) + "\r\n");
		/* back to the first row of the line just listed */
		const unsigned int top = rw(W_WTOP);
		unsigned int y = rw(W_CSRY);
		if (y != top && --y != top) {
			for (;;) {
				y--;
				if (!(con_rowflags(y) & 0x80)) { y++; break; }
				if (y == top) break;
			}
		}
		if (pos == p || col == std::string::npos) col = 0;
		while (col >= rw(W_COLS)) { y++; col -= rw(W_COLS); }
		ww(W_CSRY,(uint16_t)y); ww(W_CSRX,(uint16_t)col);
		if (st.disk) {
			ww(W_EDITLINE,line_num(p));
			ww((uint16_t)(W_EDITLINE + 2),line_num(p));
			ww(W_CONFLAGS,(uint16_t)(rw(W_CONFLAGS) | CF_EDITMODE));
		}
	}
	ww(W_ERRLINE,W_KBUF);
	ww(W_ERRPOS,W_KBUF);
	return true;
}

static void run_direct(const std::string &raw) {
	kbuf_store(raw);
	/* direct-mode FOR/WHILE frames from an earlier line go */
	for (uint16_t f=rw(W_CSTKPTR);rb(f) != 0;) {
		if ((rb(f) == TK_FOR || rb(f) == TK_WHILE) && rw((uint16_t)(f + 4)) == W_KBUF) {
			const uint16_t nf = (uint16_t)(f + rb((uint16_t)(f + 1)));
			ww(W_CSTKPTR,nf);
			f = nf;
			continue;
		}
		break;
	}
	cur_line = W_KBUF;
	running = false;
	ww(W_LINEPTR,W_KBUF);
	ww(W_CURLINE,0xFFFF);
	tp = (uint16_t)(W_KBUF + 4);
	execute();
}

static bool edit_line(const std::string &raw) {
	/* a line number at the start: store, replace or delete the line */
	size_t i = 0;
	uint32_t n = 0;
	while (i < raw.size() && ((raw[i] >= '0' && raw[i] <= '9') || raw[i] == ' ')) {
		if (raw[i] != ' ') {
			const uint32_t nn = n * 10 + (uint32_t)(raw[i] - '0');
			if (nn > 65529) break;
			n = nn;
		}
		i++;
	}
	/* the spaces after the number are stored with the line */
	while (i > 0 && raw[i - 1] == ' ') i--;
	const std::string rest = raw.substr(i);
	try {
		std::vector<uint8_t> t;
		if (rest.find_first_not_of(' ') != std::string::npos) t = crunch(rest);
		store_line((uint16_t)n,t);
		ww(W_DOTLINE,(uint16_t)n);
		ww(W_DEFSEG,rw(W_BASTOP));
		clear_vars();
	}
	catch (BasicError &e) {
		error_report(e.code);
		return false;
	}
	return true;
}

static void main_loop(void) {
	bool ok = true;
	for (;;) {
		if (ok) {
			try { lpt_endline(); } catch (BasicError &) { }	/* E800:02B7 */
			con_newline_if_needed();
			con_out("Ok \r\n");
		}
		ok = true;
		ww(W_CURLINE,0xFFFF);
		if (rb(W_AUTO) & 1) {
			bool exact;
			find_line(rw(W_AUTONEXT),exact);
			char t[16];
			snprintf(t,sizeof(t),"%u%c",rw(W_AUTONEXT),exact ? '*' : ' ');
			con_out(t);
		}
		std::string line;
		con_edit_keys = (rw(W_CONFLAGS) & CF_EDITMODE) != 0;
		con_help_keys = true;
		const bool got = con_input_line(line,false);
		con_edit_keys = con_help_keys = false;
		if (!got && con_edit_key == 0x01) {
			con_edit_key = 0;
			ok = !help_display();	/* "Ok" only after an error */
			continue;
		}
		if (!got && con_edit_key != 0) {
			/* EDIT mode: CLR (the screen is already clear) leaves it, ROLL pages */
			if (con_edit_key == 0x0C) ww(W_CONFLAGS,(uint16_t)(rw(W_CONFLAGS) & ~CF_EDITMODE));
			else edit_roll(con_edit_key == 0xF8);
			con_edit_key = 0;
			ok = false;
			continue;
		}
		if (!got) {
			wb(W_AUTO,0);
			con_out("\r\n");	/* also at column 0: the ROM always goes to a new line */
			ok = false;
			continue;
		}
		if (rb(W_AUTO) & 1) {
			/* the shown number is part of the logical line */
			const uint16_t n = rw(W_AUTONEXT);
			ww(W_AUTONEXT,(uint16_t)(n + rw(W_AUTOINC)));
			if ((uint32_t)n + rw(W_AUTOINC) > 65529) wb(W_AUTO,0);
		}
		size_t s = 0;
		while (s < line.size() && line[s] == ' ') s++;
		if (s >= line.size()) { ok = false; continue; }
		if (line[s] >= '0' && line[s] <= '9') {
			/* AUTO: a '*' after the number keeps the existing line */
			size_t k = s;
			while (k < line.size() && line[k] >= '0' && line[k] <= '9') k++;
			if (k < line.size() && line[k] == '*' && line.find_first_not_of(' ',k + 1) == std::string::npos) { ok = false; continue; }
			if (k < line.size() && line[k] == '*') line[k] = ' ';
			try { kbuf_store(line); } catch (BasicError &) { }
			ok = !edit_line(line.substr(s));
			continue;
		}
		{
			std::string up = line.substr(s);
			while (!up.empty() && up.back() == ' ') up.pop_back();
			for (char &ch : up) if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
			if (st.dos && up == "SYSTEM") throw BasicExit();
		}
		edit_shown = false;
		try {
			run_direct(line);
		}
		catch (BasicError &e) {
			error_report(e.code);
		}
		if (edit_shown) { edit_shown = false; ok = false; }
	}
}

/* ------------------------------------------------------------------------------------- */
/* entry                                                                                  */

static Bitu int06_handler(void) {
	/* STOP key */
	ww(W_EVENTS,(uint16_t)(rw(W_EVENTS) | 0x8000));
	kb_flush();
	return CBRET_NONE;
}

void install_rom_stubs(uint16_t dseg,uint16_t doff,uint16_t i6seg,uint16_t i6off) {
	delay_seg = dseg; delay_off = doff;
	int06_cb_seg = i6seg; int06_cb_off = i6off;
}

Bitu int06_callback_func(void) { return int06_handler(); }

static void sign_on(void) {
	uint32_t f0 = (uint32_t)(rw(W_STRBOT) - rw(W_VAREND));
	uint32_t f1 = (uint32_t)(rw(W_TXTLIM) - rw(W_TXTEND) - 2);
	uint32_t f3 = (uint32_t)(rw(W_BASTOP) - rw(W_ARRNEXT)) * 16u;
	char t[64];
	con_out("NEC N-88 BASIC(86) version 2.0\r\n");
	con_out("Copyright (C) 1983 by NEC Corporation / Microsoft Corp.\r\n");
	snprintf(t,sizeof(t),"%lu Bytes free\r\n",(unsigned long)(f0 + f1 + f3));
	con_out(t);
}

/* "How many files(0-15)?": [0504h] = the number, FFh = not given (2 files). The file
 * control blocks (128h bytes each, one more than the number of files) go in front of the
 * program text. */
enum : uint16_t { W_FILES = 0x0504, FCB_SIZE = 0x128 };

static void ask_files(bool ask,int preset = -1) {
	wb(W_FILES,preset >= 0 ? (uint8_t)preset : 0xFF);
	if (preset >= 0) ask = false;
	while (ask) {
		con_out("How many files(0-15)? ");
		std::string l;
		if (!con_input_line(l,true)) break;
		/* a number at the start counts, anything else means the default */
		size_t a = l.find_first_not_of(' ');
		if (a == std::string::npos || !(l[a] >= '0' && l[a] <= '9')) break;
		unsigned int v = 0;
		while (a < l.size() && l[a] >= '0' && l[a] <= '9' && v <= 15) v = v * 10u + (unsigned int)(l[a++] - '0');
		if (v <= 15) { wb(W_FILES,(uint8_t)v); break; }
	}
	if (rb(W_FILES) == 0xFF) wb(W_FILES,2);
	const unsigned int files = rb(W_FILES);
	uint16_t text = (uint16_t)(W_TEXT + (files + 1u) * FCB_SIZE);
	if (st.disk) {
		/* where the DISK BASIC module's tables end */
		text = (uint16_t)(W_TEXT + fs_module_setup(files));
	}
	for (uint16_t o=W_TEXT;o < text;o++) wb(o,0);
	ww(W_TXTTAB,text);
	ww(W_DATALINE,text);
	ww(W_TXTEND,text);
	ww(text,0);
}

void run(const std::string &program) {
	snd_shutdown();
	con_init(true);
	new_program();

	old_int06 = RealGetVec(0x06);
	if (int06_cb_seg != 0) RealSetVec(0x06,RealMake(int06_cb_seg,int06_cb_off));

	/* DISK BASIC: the files count and the auto-run line come from the boot disk's ID sector */
	uint8_t id[256];
	bool have_id = false;
	if (st.disk) {
		con_out("Disk version\r\n");
		have_id = disk_id_sector(id) && id[1] <= 15;
	}
	ask_files(program.empty(),have_id ? id[1] : -1);
	gfx_init();
	ww(W_LWIDTH,0xFF); ww(W_LWIDTH2,0xFF); ww(W_LPOS,0); wb(W_MOTOR,0);
	sign_on();
	mem_writeb(0x5C0,IO_ReadB(0x31));
	std::string autorun;
	if (have_id && (mem_readb(0x5C0) & 2)) {
		autorun.assign((const char*)id + 2,254);
		while (!autorun.empty() && (autorun.back() == ' ' || autorun.back() == 0)) autorun.pop_back();
		const size_t z = autorun.find('\0');
		if (z != std::string::npos) autorun.resize(z);
	}
	/* the option ROM scan (memory switch 4 bit 3 = the sound board's ROM with its BASIC
	 * extension). The ROM does it only without an auto-run line (E800:0242); with one, the
	 * newer DISK BASIC modules (FFFFh at 1200:0002, as tested at E800:01D7) do their own scan
	 * before the line runs (e.g. gamepack1's module at 1000:1F00), the older ones do not */
	const bool module_scan = st.disk && mem_readw(0x12002) == 0xFFFF;
	if ((autorun.empty() || module_scan) && (mem_readb(0xA3FEE) & 0x08)) snd_install();
	{
		const std::string &line = autorun;
		if (!line.empty()) {
			try {
				run_direct(line);
			}
			catch (BasicError &e) {
				if (e.code < 0xFC) error_report(e.code);
			}
		}
	}
	try {
		if (!program.empty()) {
			/* an ASCII program given to DBXBASIC: load it and RUN it */
			bool loaded = false;
			size_t pos = 0;
			while (pos < program.size()) {
				size_t e = program.find_first_of("\r\n\x1A",pos);
				if (e == std::string::npos) e = program.size();
				std::string l = program.substr(pos,e - pos);
				if (e < program.size() && program[e] == 0x1A) e = program.size();
				pos = e;
				if (pos < program.size() && program[pos] == '\r') pos++;
				if (pos < program.size() && program[pos] == '\n') pos++;
				for (char &ch : l) if (ch == '\t') ch = ' ';
				size_t k = 0;
				while (k < l.size() && l[k] == ' ') k++;
				if (k >= l.size()) continue;
				if (!(l[k] >= '0' && l[k] <= '9')) {
					error_report(E_DIRECT_IN_FILE);
					loaded = false;
					break;
				}
				if (edit_line(l.substr(k))) loaded = true;
			}
			if (loaded) {
				try {
					run_direct("RUN");
				}
				catch (BasicError &e) {
					error_report(e.code);
				}
			}
		}
		main_loop();
	}
	catch (BasicExit &) {
		RealSetVec(0x06,old_int06);
		throw;
	}
}

}

/* ------------------------------------------------------------------------------------- */
/* glue                                                                                   */

void PC98_N88BASIC_InstallStubs(uint16_t dseg,uint16_t doff,uint16_t i6seg,uint16_t i6off) {
	n88::install_rom_stubs(dseg,doff,i6seg,i6off);
}

Bitu PC98_N88BASIC_INT06(void) {
	return n88::int06_callback_func();
}

/* from a booter jumping to E800:0002 (or E800:0000) */
void PC98_N88BASIC_StartFromBooter(void) {
	using namespace n88;
	st.ds = 0x60;
	st.booter = true;
	st.dos = false;
	st.disk = (mem_readb(0x500) & 0x40) != 0;	/* the booter loaded NEC's DISK BASIC module */
	mem_writeb(0x500,(uint8_t)(mem_readb(0x500) | 0x20));
	const uint16_t memtop = (uint16_t)(((mem_readb(0x501) & 7) + 1) * 0x2000);
	const uint16_t vseg = st.disk ? 0x1600 : 0x1000;
	/* the ROM runs on its own stack in the data segment */
	SegSet16(ss,0x60);
	reg_sp = 0xF9FE - 0x200;
	setup_memory(vseg,memtop);
	ww(W_DISKSEG,st.disk ? 0x1000 : 0);
	run(std::string());
}

/* DBXBASIC.COM */
bool PC98_N88BASIC_RunUnderDOS(uint16_t block,uint16_t paras,const std::string &program) {
	using namespace n88;
	st.ds = block;
	st.booter = false;
	st.dos = true;
	st.disk = false;
	st.dosblock = block;
	setup_memory((uint16_t)(block + 0x1000),(uint16_t)(block + paras));
	try {
		run(program);
	}
	catch (BasicExit &) {
		return true;
	}
	return true;
}
