
/*
	Ripped out some stuff from the mame release to only make it for 386's 
	Changed some variables to use the standard DOSBox data types 
	Added my callback opcode 
	
*/

/*
 * 2asm: Convert binary files to 80*86 assembler. Version 1.00
 * Adapted by Andrea Mazzoleni for use with MAME
 * HJB 990321:
 * Changed output of hex values from 0xxxxh to $xxxx format
 * Removed "ptr" from "byte ptr", "word ptr" and "dword ptr"
*/

/* 2asm comments

License:

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

Comments:

   The code was originally snaffled from the GNU C++ debugger, as ported
   to DOS by DJ Delorie and Kent Williams (williams@herky.cs.uiowa.edu).
   Extensively modified by Robin Hilliard in Jan and May 1992.

   This source compiles under Turbo C v2.01.  The disassembler is entirely
   table driven so it's fairly easy to change to suit your own tastes.

   The instruction table has been modified to correspond with that in
   `Programmer's Technical Reference: The Processor and Coprocessor',
   Robert L. Hummel, Ziff-Davis Press, 1992.  Missing (read "undocumented")
   instructions were added and many mistakes and omissions corrected.


Health warning:

   When writing and debugging this code, I didn't have (and still don't have)
   a 32-bit disassembler to compare this guy's output with.  It's therefore
   quite likely that bugs will appear when disassembling instructions which use
   the 386 and 486's native 32 bit mode.  It seems to work fine in 16 bit mode.

Any comments/updates/bug reports to:

   Robin Hilliard, Lough Guitane, Killarney, Co. Kerry, Ireland.
   Tel:         [+353] 64-54014
   Internet:    softloft@iruccvax.ucc.ie
   Compu$erve:  100042, 1237

   If you feel like registering, and possibly get notices of updates and
   other items of software, then send me a post card of your home town.

   Thanks and enjoy!

*/
#include "dosbox.h"
#if C_DEBUG
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include <string>

#include "cpu.h"
#include "logging.h"
#include "paging.h"
#include "callback.h"

typedef uint8_t  UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;

typedef int8_t  INT8;
typedef int16_t INT16;
typedef int32_t INT32;


/* Little endian uint read */
#define	le_uint8(ptr) (*(UINT8*)ptr)

INLINE UINT16 le_uint16(const void* ptr) {
	const UINT8* ptr8 = (const UINT8*)ptr;
	return (UINT16)ptr8[0] | (UINT16)ptr8[1] << 8;
}
INLINE UINT32 le_uint32(const void* ptr) {
	const UINT8* ptr8 = (const UINT8*)ptr;
	return (UINT32)ptr8[0] | (UINT32)ptr8[1] << 8 |	(UINT32)ptr8[2] << 16 | (UINT32)ptr8[3] << 24;
}

/* Little endian int read */
#define le_int8(ptr) ((INT8)le_uint8(ptr))
#define le_int16(ptr) ((INT16)le_uint16(ptr))
#define le_int32(ptr) ((INT32)le_uint32(ptr))

#define fp_segment(dw) ((dw >> 16) & 0xFFFFU)
#define fp_offset(dw) (dw & 0xFFFFU)
#define fp_addr(seg, off) ( (seg<<4)+off )

static UINT8 must_do_size;   /* used with size of operand */
static int wordop;           /* dealing with word or byte operand */

static uint8_t last_c = 0;

static uint64_t instruction_offset;
//static UINT16 instruction_segment;

static char* ubufs;           /* start of buffer */
static char* ubufp;           /* last position of buffer */
static int invalid_opcode = 0;
static int first_space = 1;
static uint8_t last_prefix = MP_NONE;
static bool is_simd = false;     /* MMX, SSE or 3DNow! instruction */

static int prefix;            /* segment override prefix byte */
static int modrmv;            /* flag for getting modrm byte */
static int sibv;              /* flag for getting sib byte   */
static int opsize;            /* just like it says ...       */
static int addrsize;
static bool code32=false;     /* 32-bit code segment */
static bool code64=false;     /* 64-bit code (long mode): opsize and addrsize can be 64 then */
static int rex;               /* REX prefix, 0 = none */
static bool rip_relative;     /* there is a RIP_MARK in the text, to be replaced by an address */
static INT32 rip_disp;

#define RIP_MARK '\x01'

/* bits of the REX prefix */
#define REX_W 8
#define REX_R 4
#define REX_X 2
#define REX_B 1

/* debug.cpp: a byte at a linear address, 64 bits in long mode. true = nothing there */
bool DEBUG_ReadByte(uint64_t address,uint8_t *val);

/* some defines for extracting instruction bit fields from bytes */

#define MOD(a)	  (((a)>>6)&7)
#define REG(a)	  (((a)>>3)&7)
#define RM(a)	  ((a)&7)
#define SCALE(a)  (((a)>>6)&7)
#define INDEX(a)  (((a)>>3)&7)
#define BASE(a)   ((a)&7)

/* Percent tokens in strings:
   First char after '%':
	A - direct address
	C - reg of r/m picks control register
	D - reg of r/m picks debug register
	E - r/m picks operand
	F - flags register
	G - reg of r/m picks general register
	I - immediate data
	J - relative IP offset
+       K - call/jmp distance
	M - r/m picks memory
	O - no r/m, offset only
	R - mod of r/m picks register only
	S - reg of r/m picks segment register
	T - reg of r/m picks test register
	X - DS:ESI
	Y - ES:EDI
+       r - the lower three bits of the opcode pick a register (64-bit code)
	2 - prefix of two-byte opcode
+       e - put in 'e' if use32 (second char is part of reg name)
+           put in 'w' for use16 or 'd' for use32 (second char is 'w')
+       j - put in 'e' in jcxz if prefix==0x66
	f - floating point (second char is esc value)
	g - do r/m group 'n', n==0..7
	p - prefix
	s - size override (second char is a,o)
+       d - put d if double arg, nothing otherwise (pushfd, popfd &c)
+       w - put w if word, d if double arg, nothing otherwise (lodsw/lodsd)
+       P - simple prefix

   Second char after '%':
	a - two words in memory (BOUND)
	b - byte
	c - byte or word
	d - dword, qword with REX.W
+       f - far call/jmp
+       l - dword, also with REX.W
+       n - near call/jmp
        p - 32 or 48 bit pointer
+       q - byte/word thingy
	s - six byte pseudo-descriptor
	v - word or dword
        w - word
+       x - sign extended byte
	F - use floating regs in mod/rm
	M - use MMX regs in mod/rm
	Q - qword
	1-8 - group number, esc value, etc
*/

/* watch out for aad && aam with odd operands */

static char const * op386map1[256] = {
/* 0 */
  "add %Eb,%Gb",      "add %Ev,%Gv",     "add %Gb,%Eb",    "add %Gv,%Ev",
  "add al,%Ib",       "add %eax,%Iv",    "push es",        "pop es",
  "or %Eb,%Gb",       "or %Ev,%Gv",      "or %Gb,%Eb",     "or %Gv,%Ev",
  "or al,%Ib",        "or %eax,%Iv",     "push cs",        "%2 ",
/* 1 */
  "adc %Eb,%Gb",      "adc %Ev,%Gv",     "adc %Gb,%Eb",    "adc %Gv,%Ev",
  "adc al,%Ib",       "adc %eax,%Iv",    "push ss",        "pop ss",
  "sbb %Eb,%Gb",      "sbb %Ev,%Gv",     "sbb %Gb,%Eb",    "sbb %Gv,%Ev",
  "sbb al,%Ib",       "sbb %eax,%Iv",    "push ds",        "pop ds",
/* 2 */
  "and %Eb,%Gb",      "and %Ev,%Gv",     "and %Gb,%Eb",    "and %Gv,%Ev",
  "and al,%Ib",       "and %eax,%Iv",    "%pe",            "daa",
  "sub %Eb,%Gb",      "sub %Ev,%Gv",     "sub %Gb,%Eb",    "sub %Gv,%Ev",
  "sub al,%Ib",       "sub %eax,%Iv",    "%pc",            "das",
/* 3 */
  "xor %Eb,%Gb",      "xor %Ev,%Gv",     "xor %Gb,%Eb",    "xor %Gv,%Ev",
  "xor al,%Ib",       "xor %eax,%Iv",    "%ps",            "aaa",
  "cmp %Eb,%Gb",      "cmp %Ev,%Gv",     "cmp %Gb,%Eb",    "cmp %Gv,%Ev",
  "cmp al,%Ib",       "cmp %eax,%Iv",    "%pd",            "aas",
/* 4 */
  "inc %eax",         "inc %ecx",        "inc %edx",       "inc %ebx",
  "inc %esp",         "inc %ebp",        "inc %esi",       "inc %edi",
  "dec %eax",         "dec %ecx",        "dec %edx",       "dec %ebx",
  "dec %esp",         "dec %ebp",        "dec %esi",       "dec %edi",
/* 5 */
  "push %eax",        "push %ecx",       "push %edx",      "push %ebx",
  "push %esp",        "push %ebp",       "push %esi",      "push %edi",
  "pop %eax",         "pop %ecx",        "pop %edx",       "pop %ebx",
  "pop %esp",         "pop %ebp",        "pop %esi",       "pop %edi",
/* 6 */
  "pusha%d ",         "popa%d ",         "bound %Gv,%Ma",  "arpl %Ew,%Gw",
  "%pf",              "%pg",             "%so",            "%sa",
  "push %Iv",         "imul %Gv,%Ev,%Iv","push %Ix",       "imul %Gv,%Ev,%Ix",
  "insb",             "ins%ew",          "outsb",          "outs%ew",
/* 7 */
  "jo %Jb",           "jno %Jb",         "jc %Jb",         "jnc %Jb",
  "je %Jb",           "jne %Jb",         "jbe %Jb",        "ja %Jb",
  "js %Jb",           "jns %Jb",         "jpe %Jb",        "jpo %Jb",
  "jl %Jb",           "jge %Jb",         "jle %Jb",        "jg %Jb",
/* 8 */
  "%g0 %Eb,%Ib",      "%g0 %Ev,%Iv",     "%g0 %Eb,%Ib",    "%g0 %Ev,%Ix",
  "test %Eb,%Gb",     "test %Ev,%Gv",    "xchg %Eb,%Gb",   "xchg %Ev,%Gv",
  "mov %Eb,%Gb",      "mov %Ev,%Gv",     "mov %Gb,%Eb",    "mov %Gv,%Ev",
  "mov %Ew,%Sw",      "lea %Gv,%M ",     "mov %Sw,%Ew",    "pop %Ev",
/* 9 */
  "nop",              "xchg %ecx,%eax",  "xchg %edx,%eax", "xchg %ebx,%eax",
  "xchg %esp,%eax",   "xchg %ebp,%eax",  "xchg %esi,%eax", "xchg %edi,%eax",
  "cbw",              "cwd",             "call %Ap",       "fwait",
  "pushf%d ",         "popf%d ",         "sahf",           "lahf",
/* a */
  "mov al,%Oc",       "mov %eax,%Ov",    "mov %Oc,al",     "mov %Ov,%eax",
  "%P movsb",         "%P movs%w ",      "%P cmpsb",       "%P cmps%w ",
  "test al,%Ib",      "test %eax,%Iv",   "%P stosb",       "%P stos%w ",
  "%P lodsb",         "%P lods%w ",      "%P scasb",       "%P scas%w ",
/* b */
  "mov al,%Ib",       "mov cl,%Ib",      "mov dl,%Ib",     "mov bl,%Ib",
  "mov ah,%Ib",       "mov ch,%Ib",      "mov dh,%Ib",     "mov bh,%Ib",
  "mov %eax,%Iv",     "mov %ecx,%Iv",    "mov %edx,%Iv",   "mov %ebx,%Iv",
  "mov %esp,%Iv",     "mov %ebp,%Iv",    "mov %esi,%Iv",   "mov %edi,%Iv",
/* c */
  "%g1 %Eb,%Ib",      "%g1 %Ev,%Ib",     "ret %Iw",        "ret",
  "les %Gv,%Mp",      "lds %Gv,%Mp",     "mov %Eb,%Ib",    "mov %Ev,%Iv",
  "enter %Iw,%Ib",    "leave",           "retf %Iw",       "retf",
  "int 03",           "int %Ib",         "into",           "iret",
/* d */
  "%g1 %Eb,1",        "%g1 %Ev,1",       "%g1 %Eb,cl",     "%g1 %Ev,cl",
  "aam ; %Ib",        "aad ; %Ib",       "setalc",         "%P xlat",
#if 0
  "esc 0,%Ib",        "esc 1,%Ib",       "esc 2,%Ib",      "esc 3,%Ib",
  "esc 4,%Ib",        "esc 5,%Ib",       "esc 6,%Ib",      "esc 7,%Ib",
#else
  "%f0",              "%f1",             "%f2",            "%f3",
  "%f4",              "%f5",             "%f6",            "%f7",
#endif
/* e */
  "loopne %Jb",       "loope %Jb",       "loop %Jb",       "j%j cxz %Jb",
  "in al,%Ib",        "in %eax,%Ib",     "out %Ib,al",     "out %Ib,%eax",
  "call %Jv",         "jmp %Jv",         "jmp %Ap",        "jmp %Ks%Jb",
  "in al,dx",         "in %eax,dx",      "out dx,al",      "out dx,%eax",
/* f */
  "lock %p ",         "icebp",           "repne %p ",      "repe %p ",
  "hlt",              "cmc",             "%g2",            "%g2",
  "clc",              "stc",             "cli",            "sti",
  "cld",              "std",             "%g3",            "%g4"
};

/* 0Fh without the MMX, SSE and 3DNow! instructions, which are in sse_ops below. %x0 = look there */
static char const *second[] = {
/* 0 */
  "%g5",              "%xt",             "lar %Gv,%Ew",    "lsl %Gv,%Ew",
  nullptr,            "%xs",             "clts",           "%xr",
  "invd",             "wbinvd",          nullptr,          "ud2",
  nullptr,            "%xp",             "femms",          "%x3",
/* 1 */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%xh",              "nop %Ev",         "nop %Ev",        "nop %Ev",
  "nop %Ev",          "nop %Ev",         "nop %Ev",        "nop %Ev",
/* 2 */
  "mov %Rd,%Cd",      "mov %Rd,%Dd",     "mov %Cd,%Rd",    "mov %Dd,%Rd",
  "mov %Rd,%Td",      nullptr,           "mov %Td,%Rd",    nullptr,
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
/* 3 */
  "wrmsr",            "rdtsc",           "rdmsr",          "rdpmc",
  "sysenter",         "sysexit",         nullptr,          nullptr,
  "%x4",              nullptr,           "%x5",            nullptr,
  nullptr,            nullptr,           nullptr,          nullptr,
/* 4 */
  "cmovo %Gv,%Ev",    "cmovno %Gv,%Ev",  "cmovc %Gv,%Ev",  "cmovnc %Gv,%Ev",
  "cmovz %Gv,%Ev",    "cmovnz %Gv,%Ev",  "cmovbe %Gv,%Ev", "cmovnbe %Gv,%Ev",
  "cmovs %Gv,%Ev",    "cmovns %Gv,%Ev",  "cmovp %Gv,%Ev",  "cmovnp %Gv,%Ev",
  "cmovl %Gv,%Ev",    "cmovge %Gv,%Ev",  "cmovle %Gv,%Ev", "cmovg %Gv,%Ev",
/* 5 */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
/* 6 */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
/* 7 */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  nullptr,            nullptr,           nullptr,          nullptr,
  "%x0",              "%x0",             "%x0",            "%x0",
/* 8 */
  "jo %Jv",           "jno %Jv",         "jb %Jv",         "jnb %Jv",
  "jz %Jv",           "jnz %Jv",         "jbe %Jv",        "ja %Jv",
  "js %Jv",           "jns %Jv",         "jp %Jv",         "jnp %Jv",
  "jl %Jv",           "jge %Jv",         "jle %Jv",        "jg %Jv",
/* 9 */
  "seto %Eb",         "setno %Eb",       "setc %Eb",       "setnc %Eb",
  "setz %Eb",         "setnz %Eb",       "setbe %Eb",      "setnbe %Eb",
  "sets %Eb",         "setns %Eb",       "setp %Eb",       "setnp %Eb",
  "setl %Eb",         "setge %Eb",       "setle %Eb",      "setg %Eb",
/* a */
  "push fs",          "pop fs",          "cpuid",          "bt %Ev,%Gv",
  "shld %Ev,%Gv,%Ib", "shld %Ev,%Gv,cl", nullptr,          nullptr,
  "push gs",          "pop gs",          nullptr,          "bts %Ev,%Gv",
  "shrd %Ev,%Gv,%Ib", "shrd %Ev,%Gv,cl", "%xf",            "imul %Gv,%Ev",
/* b */
  "cmpxchg %Eb,%Gb",  "cmpxchg %Ev,%Gv", "lss %Gv,%Mp",        "btr %Ev,%Gv",
  "lfs %Gv,%Mp",      "lgs %Gv,%Mp",         "movzx %Gv,%Eb",  "movzx %Gv,%Ew",
  "%x6",              nullptr,           "%g7 %Ev,%Ib",    "btc %Ev,%Gv",
  "bsf %Gv,%Ev",      "bsr %Gv,%Ev",     "movsx %Gv,%Eb",  "movsx %Gv,%Ew",
/* c */
  "xadd %Eb,%Gb",     "xadd %Ev,%Gv",    "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%g8",
  "bswap eax",        "bswap ecx",       "bswap edx",      "bswap ebx",
  "bswap esp",        "bswap ebp",       "bswap esi",      "bswap edi",
/* d */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
/* e */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
/* f */
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
  "%x0",              "%x0",             "%x0",            "%x0",
};

/* MMX, SSE, SSE2 and SSE3: the instruction without a prefix, and with the mandatory prefixes 66h, F2h and F3h (MP_NONE,
 * MP_66, MP_F2, MP_F3). '!' in front = registers only, '@' = memory only. */
struct SSEOp {
	uint8_t		op;
	char const*	name[4];
};
static const SSEOp sse_ops[] = {
  { 0x10, { "movups %GX,%EX", "movupd %GX,%EX", "movsd %GX,%EX", "movss %GX,%EX" } },
  { 0x11, { "movups %EX,%GX", "movupd %EX,%GX", "movsd %EX,%GX", "movss %EX,%GX" } },
  { 0x12, { "movlps %GX,%EX", "@movlpd %GX,%EX", "movddup %GX,%EX", "movsldup %GX,%EX" } },
  { 0x13, { "@movlps %EX,%GX", "@movlpd %EX,%GX", nullptr, nullptr } },
  { 0x14, { "unpcklps %GX,%EX", "unpcklpd %GX,%EX", nullptr, nullptr } },
  { 0x15, { "unpckhps %GX,%EX", "unpckhpd %GX,%EX", nullptr, nullptr } },
  { 0x16, { "movhps %GX,%EX", "@movhpd %GX,%EX", nullptr, "movshdup %GX,%EX" } },
  { 0x17, { "@movhps %EX,%GX", "@movhpd %EX,%GX", nullptr, nullptr } },
  { 0x28, { "movaps %GX,%EX", "movapd %GX,%EX", nullptr, nullptr } },
  { 0x29, { "movaps %EX,%GX", "movapd %EX,%GX", nullptr, nullptr } },
  { 0x2a, { "cvtpi2ps %GX,%EM", "cvtpi2pd %GX,%EM", "cvtsi2sd %GX,%Ed", "cvtsi2ss %GX,%Ed" } },
  { 0x2b, { "@movntps %EX,%GX", "@movntpd %EX,%GX", nullptr, nullptr } },
  { 0x2c, { "cvttps2pi %GM,%EX", "cvttpd2pi %GM,%EX", "cvttsd2si %Gd,%EX", "cvttss2si %Gd,%EX" } },
  { 0x2d, { "cvtps2pi %GM,%EX", "cvtpd2pi %GM,%EX", "cvtsd2si %Gd,%EX", "cvtss2si %Gd,%EX" } },
  { 0x2e, { "ucomiss %GX,%EX", "ucomisd %GX,%EX", nullptr, nullptr } },
  { 0x2f, { "comiss %GX,%EX", "comisd %GX,%EX", nullptr, nullptr } },
  { 0x50, { "!movmskps %Gl,%EX", "!movmskpd %Gl,%EX", nullptr, nullptr } },
  { 0x51, { "sqrtps %GX,%EX", "sqrtpd %GX,%EX", "sqrtsd %GX,%EX", "sqrtss %GX,%EX" } },
  { 0x52, { "rsqrtps %GX,%EX", nullptr, nullptr, "rsqrtss %GX,%EX" } },
  { 0x53, { "rcpps %GX,%EX", nullptr, nullptr, "rcpss %GX,%EX" } },
  { 0x54, { "andps %GX,%EX", "andpd %GX,%EX", nullptr, nullptr } },
  { 0x55, { "andnps %GX,%EX", "andnpd %GX,%EX", nullptr, nullptr } },
  { 0x56, { "orps %GX,%EX", "orpd %GX,%EX", nullptr, nullptr } },
  { 0x57, { "xorps %GX,%EX", "xorpd %GX,%EX", nullptr, nullptr } },
  { 0x58, { "addps %GX,%EX", "addpd %GX,%EX", "addsd %GX,%EX", "addss %GX,%EX" } },
  { 0x59, { "mulps %GX,%EX", "mulpd %GX,%EX", "mulsd %GX,%EX", "mulss %GX,%EX" } },
  { 0x5a, { "cvtps2pd %GX,%EX", "cvtpd2ps %GX,%EX", "cvtsd2ss %GX,%EX", "cvtss2sd %GX,%EX" } },
  { 0x5b, { "cvtdq2ps %GX,%EX", "cvtps2dq %GX,%EX", nullptr, "cvttps2dq %GX,%EX" } },
  { 0x5c, { "subps %GX,%EX", "subpd %GX,%EX", "subsd %GX,%EX", "subss %GX,%EX" } },
  { 0x5d, { "minps %GX,%EX", "minpd %GX,%EX", "minsd %GX,%EX", "minss %GX,%EX" } },
  { 0x5e, { "divps %GX,%EX", "divpd %GX,%EX", "divsd %GX,%EX", "divss %GX,%EX" } },
  { 0x5f, { "maxps %GX,%EX", "maxpd %GX,%EX", "maxsd %GX,%EX", "maxss %GX,%EX" } },
  { 0x60, { "punpcklbw %GM,%EM", "punpcklbw %GX,%EX", nullptr, nullptr } },
  { 0x61, { "punpcklwd %GM,%EM", "punpcklwd %GX,%EX", nullptr, nullptr } },
  { 0x62, { "punpckldq %GM,%EM", "punpckldq %GX,%EX", nullptr, nullptr } },
  { 0x63, { "packsswb %GM,%EM", "packsswb %GX,%EX", nullptr, nullptr } },
  { 0x64, { "pcmpgtb %GM,%EM", "pcmpgtb %GX,%EX", nullptr, nullptr } },
  { 0x65, { "pcmpgtw %GM,%EM", "pcmpgtw %GX,%EX", nullptr, nullptr } },
  { 0x66, { "pcmpgtd %GM,%EM", "pcmpgtd %GX,%EX", nullptr, nullptr } },
  { 0x67, { "packuswb %GM,%EM", "packuswb %GX,%EX", nullptr, nullptr } },
  { 0x68, { "punpckhbw %GM,%EM", "punpckhbw %GX,%EX", nullptr, nullptr } },
  { 0x69, { "punpckhwd %GM,%EM", "punpckhwd %GX,%EX", nullptr, nullptr } },
  { 0x6a, { "punpckhdq %GM,%EM", "punpckhdq %GX,%EX", nullptr, nullptr } },
  { 0x6b, { "packssdw %GM,%EM", "packssdw %GX,%EX", nullptr, nullptr } },
  { 0x6c, { nullptr, "punpcklqdq %GX,%EX", nullptr, nullptr } },
  { 0x6d, { nullptr, "punpckhqdq %GX,%EX", nullptr, nullptr } },
  { 0x6e, { "movd %GM,%Ed", "movd %GX,%Ed", nullptr, nullptr } },
  { 0x6f, { "movq %GM,%EM", "movdqa %GX,%EX", nullptr, "movdqu %GX,%EX" } },
  { 0x70, { "pshufw %GM,%EM,%Ib", "pshufd %GX,%EX,%Ib", "pshuflw %GX,%EX,%Ib", "pshufhw %GX,%EX,%Ib" } },
  { 0x71, { "!%xa%RM,%Ib", "!%xa%RX,%Ib", nullptr, nullptr } },
  { 0x72, { "!%xb%RM,%Ib", "!%xb%RX,%Ib", nullptr, nullptr } },
  { 0x73, { "!%xc%RM,%Ib", "!%xc%RX,%Ib", nullptr, nullptr } },
  { 0x74, { "pcmpeqb %GM,%EM", "pcmpeqb %GX,%EX", nullptr, nullptr } },
  { 0x75, { "pcmpeqw %GM,%EM", "pcmpeqw %GX,%EX", nullptr, nullptr } },
  { 0x76, { "pcmpeqd %GM,%EM", "pcmpeqd %GX,%EX", nullptr, nullptr } },
  { 0x77, { "emms", nullptr, nullptr, nullptr } },
  { 0x7c, { nullptr, "haddpd %GX,%EX", "haddps %GX,%EX", nullptr } },
  { 0x7d, { nullptr, "hsubpd %GX,%EX", "hsubps %GX,%EX", nullptr } },
  { 0x7e, { "movd %Ed,%GM", "movd %Ed,%GX", nullptr, "movq %GX,%EX" } },
  { 0x7f, { "movq %EM,%GM", "movdqa %EX,%GX", nullptr, "movdqu %EX,%GX" } },
  { 0xc2, { "ps", "pd", "sd", "ss" } },
  { 0xc3, { "@movnti %Ed,%Gd", nullptr, nullptr, nullptr } },
  { 0xc4, { "pinsrw %GM,%El,%Ib", "pinsrw %GX,%El,%Ib", nullptr, nullptr } },
  { 0xc5, { "!pextrw %Gl,%RM,%Ib", "!pextrw %Gl,%RX,%Ib", nullptr, nullptr } },
  { 0xc6, { "shufps %GX,%EX,%Ib", "shufpd %GX,%EX,%Ib", nullptr, nullptr } },
  { 0xd0, { nullptr, "addsubpd %GX,%EX", "addsubps %GX,%EX", nullptr } },
  { 0xd1, { "psrlw %GM,%EM", "psrlw %GX,%EX", nullptr, nullptr } },
  { 0xd2, { "psrld %GM,%EM", "psrld %GX,%EX", nullptr, nullptr } },
  { 0xd3, { "psrlq %GM,%EM", "psrlq %GX,%EX", nullptr, nullptr } },
  { 0xd4, { "paddq %GM,%EM", "paddq %GX,%EX", nullptr, nullptr } },
  { 0xd5, { "pmullw %GM,%EM", "pmullw %GX,%EX", nullptr, nullptr } },
  { 0xd6, { nullptr, "movq %EX,%GX", "!movdq2q %GM,%EX", "!movq2dq %GX,%EM" } },
  { 0xd7, { "!pmovmskb %Gl,%EM", "!pmovmskb %Gl,%EX", nullptr, nullptr } },
  { 0xd8, { "psubusb %GM,%EM", "psubusb %GX,%EX", nullptr, nullptr } },
  { 0xd9, { "psubusw %GM,%EM", "psubusw %GX,%EX", nullptr, nullptr } },
  { 0xda, { "pminub %GM,%EM", "pminub %GX,%EX", nullptr, nullptr } },
  { 0xdb, { "pand %GM,%EM", "pand %GX,%EX", nullptr, nullptr } },
  { 0xdc, { "paddusb %GM,%EM", "paddusb %GX,%EX", nullptr, nullptr } },
  { 0xdd, { "paddusw %GM,%EM", "paddusw %GX,%EX", nullptr, nullptr } },
  { 0xde, { "pmaxub %GM,%EM", "pmaxub %GX,%EX", nullptr, nullptr } },
  { 0xdf, { "pandn %GM,%EM", "pandn %GX,%EX", nullptr, nullptr } },
  { 0xe0, { "pavgb %GM,%EM", "pavgb %GX,%EX", nullptr, nullptr } },
  { 0xe1, { "psraw %GM,%EM", "psraw %GX,%EX", nullptr, nullptr } },
  { 0xe2, { "psrad %GM,%EM", "psrad %GX,%EX", nullptr, nullptr } },
  { 0xe3, { "pavgw %GM,%EM", "pavgw %GX,%EX", nullptr, nullptr } },
  { 0xe4, { "pmulhuw %GM,%EM", "pmulhuw %GX,%EX", nullptr, nullptr } },
  { 0xe5, { "pmulhw %GM,%EM", "pmulhw %GX,%EX", nullptr, nullptr } },
  { 0xe6, { nullptr, "cvttpd2dq %GX,%EX", "cvtpd2dq %GX,%EX", "cvtdq2pd %GX,%EX" } },
  { 0xe7, { "@movntq %EM,%GM", "@movntdq %EX,%GX", nullptr, nullptr } },
  { 0xe8, { "psubsb %GM,%EM", "psubsb %GX,%EX", nullptr, nullptr } },
  { 0xe9, { "psubsw %GM,%EM", "psubsw %GX,%EX", nullptr, nullptr } },
  { 0xea, { "pminsw %GM,%EM", "pminsw %GX,%EX", nullptr, nullptr } },
  { 0xeb, { "por %GM,%EM", "por %GX,%EX", nullptr, nullptr } },
  { 0xec, { "paddsb %GM,%EM", "paddsb %GX,%EX", nullptr, nullptr } },
  { 0xed, { "paddsw %GM,%EM", "paddsw %GX,%EX", nullptr, nullptr } },
  { 0xee, { "pmaxsw %GM,%EM", "pmaxsw %GX,%EX", nullptr, nullptr } },
  { 0xef, { "pxor %GM,%EM", "pxor %GX,%EX", nullptr, nullptr } },
  { 0xf0, { nullptr, nullptr, "@lddqu %GX,%EX", nullptr } },
  { 0xf1, { "psllw %GM,%EM", "psllw %GX,%EX", nullptr, nullptr } },
  { 0xf2, { "pslld %GM,%EM", "pslld %GX,%EX", nullptr, nullptr } },
  { 0xf3, { "psllq %GM,%EM", "psllq %GX,%EX", nullptr, nullptr } },
  { 0xf4, { "pmuludq %GM,%EM", "pmuludq %GX,%EX", nullptr, nullptr } },
  { 0xf5, { "pmaddwd %GM,%EM", "pmaddwd %GX,%EX", nullptr, nullptr } },
  { 0xf6, { "psadbw %GM,%EM", "psadbw %GX,%EX", nullptr, nullptr } },
  { 0xf7, { "!maskmovq %GM,%EM", "!maskmovdqu %GX,%EX", nullptr, nullptr } },
  { 0xf8, { "psubb %GM,%EM", "psubb %GX,%EX", nullptr, nullptr } },
  { 0xf9, { "psubw %GM,%EM", "psubw %GX,%EX", nullptr, nullptr } },
  { 0xfa, { "psubd %GM,%EM", "psubd %GX,%EX", nullptr, nullptr } },
  { 0xfb, { "psubq %GM,%EM", "psubq %GX,%EX", nullptr, nullptr } },
  { 0xfc, { "paddb %GM,%EM", "paddb %GX,%EX", nullptr, nullptr } },
  { 0xfd, { "paddw %GM,%EM", "paddw %GX,%EX", nullptr, nullptr } },
  { 0xfe, { "paddd %GM,%EM", "paddd %GX,%EX", nullptr, nullptr } },
};

/* 0F 38 and 0F 3A: SSSE3, SSE4.1 and SSE4.2. All of them have a form with 66h and XMM registers, true = also one for MMX */
struct SSE4Op {
	uint8_t		op;
	bool		mmx;
	char const*	name;
};
static const SSE4Op sse38_ops[] = {
  { 0x00, true, "pshufb" }, { 0x01, true, "phaddw" }, { 0x02, true, "phaddd" }, { 0x03, true, "phaddsw" },
  { 0x04, true, "pmaddubsw" }, { 0x05, true, "phsubw" }, { 0x06, true, "phsubd" }, { 0x07, true, "phsubsw" },
  { 0x08, true, "psignb" }, { 0x09, true, "psignw" }, { 0x0a, true, "psignd" }, { 0x0b, true, "pmulhrsw" },
  { 0x10, false, "pblendvb" }, { 0x14, false, "blendvps" }, { 0x15, false, "blendvpd" }, { 0x17, false, "ptest" },
  { 0x1c, true, "pabsb" }, { 0x1d, true, "pabsw" }, { 0x1e, true, "pabsd" }, { 0x20, false, "pmovsxbw" },
  { 0x21, false, "pmovsxbd" }, { 0x22, false, "pmovsxbq" }, { 0x23, false, "pmovsxwd" }, { 0x24, false, "pmovsxwq" },
  { 0x25, false, "pmovsxdq" }, { 0x28, false, "pmuldq" }, { 0x29, false, "pcmpeqq" }, { 0x2a, false, "movntdqa" },
  { 0x2b, false, "packusdw" }, { 0x30, false, "pmovzxbw" }, { 0x31, false, "pmovzxbd" }, { 0x32, false, "pmovzxbq" },
  { 0x33, false, "pmovzxwd" }, { 0x34, false, "pmovzxwq" }, { 0x35, false, "pmovzxdq" }, { 0x37, false, "pcmpgtq" },
  { 0x38, false, "pminsb" }, { 0x39, false, "pminsd" }, { 0x3a, false, "pminuw" }, { 0x3b, false, "pminud" },
  { 0x3c, false, "pmaxsb" }, { 0x3d, false, "pmaxsd" }, { 0x3e, false, "pmaxuw" }, { 0x3f, false, "pmaxud" },
  { 0x40, false, "pmulld" }, { 0x41, false, "phminposuw" },
};
static const SSE4Op sse3a_ops[] = {
  { 0x08, false, "roundps" }, { 0x09, false, "roundpd" }, { 0x0a, false, "roundss" }, { 0x0b, false, "roundsd" },
  { 0x0c, false, "blendps" }, { 0x0d, false, "blendpd" }, { 0x0e, false, "pblendw" }, { 0x0f, true, "palignr" },
  { 0x14, false, "pextrb" }, { 0x15, false, "pextrw" }, { 0x16, false, "pextrd" }, { 0x17, false, "extractps" },
  { 0x20, false, "pinsrb" }, { 0x21, false, "insertps" }, { 0x22, false, "pinsrd" }, { 0x40, false, "dpps" },
  { 0x41, false, "dppd" }, { 0x42, false, "mpsadbw" }, { 0x60, false, "pcmpestrm" }, { 0x61, false, "pcmpestri" },
  { 0x62, false, "pcmpistrm" }, { 0x63, false, "pcmpistri" },
};

/* 0F 71, 0F 72 and 0F 73: the shifts by an immediate, by the reg field. Those of whole bytes are only for XMM registers */
static char const *sse_shifts[3][8] = {
  { nullptr, nullptr, "psrlw ", nullptr, "psraw ", nullptr, "psllw ", nullptr },
  { nullptr, nullptr, "psrld ", nullptr, "psrad ", nullptr, "pslld ", nullptr },
  { nullptr, nullptr, "psrlq ", "psrldq ", nullptr, nullptr, "psllq ", "pslldq " }
};

static char const *sse_compares[8] = { "eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord" };

/* 3DNow!: 0F 0F, the ModR/M byte with its displacement, then the byte that says which instruction */
static const struct {
	uint8_t		suffix;
	char const*	name;
} amd3dnow_ops[] = {
  { 0x0d, "pi2fd" },    { 0x1d, "pf2id" },    { 0x90, "pfcmpge" },  { 0x94, "pfmin" },
  { 0x96, "pfrcp" },    { 0x97, "pfrsqrt" },  { 0x9a, "pfsub" },    { 0x9e, "pfadd" },
  { 0xa0, "pfcmpgt" },  { 0xa4, "pfmax" },    { 0xa6, "pfrcpit1" }, { 0xa7, "pfrsqit1" },
  { 0xaa, "pfsubr" },   { 0xae, "pfacc" },    { 0xb0, "pfcmpeq" },  { 0xb4, "pfmul" },
  { 0xb6, "pfrcpit2" }, { 0xb7, "pmulhrw" },  { 0xbf, "pavgusb" },
  /* came with the Athlon */
  { 0x0c, "pi2fw" },    { 0x1c, "pf2iw" },    { 0x8a, "pfnacc" },   { 0x8e, "pfpnacc" },
  { 0xbb, "pswapd" }
};

static char const *groups[][8] = {   /* group 0 is group 3 for %Ev set */
/* 0 */
  { "add",            "or",              "adc",            "sbb",
    "and",            "sub",             "xor",            "cmp"           },
/* 1 */
  { "rol",            "ror",             "rcl",            "rcr",
    "shl",            "shr",             "shl",            "sar"           },
/* 2 */  /* v   v*/
  { "test %Eq,%Iq",   "test %Eq,%Iq",    "not %Ec",        "neg %Ec",
    "mul %Ec",        "imul %Ec",        "div %Ec",        "idiv %Ec"      },
/* 3 */
  { "inc %Eb",        "dec %Eb",         nullptr,          nullptr,
    nullptr,          nullptr,           nullptr,          "callback %Iw"  },
/* 4 */
  { "inc %Ev",        "dec %Ev",         "call %Kn%Ev",    "call %Kf%Ep",
    "jmp %Kn%Ev",     "jmp %Kf%Ep",      "push %Ev",       nullptr         },
/* 5 */
  { "sldt %Ew",       "str %Ew",         "lldt %Ew",       "ltr %Ew",
    "verr %Ew",       "verw %Ew",        nullptr,          nullptr         },
/* 6 */
  { "sgdt %Ms",       "sidt %Ms",        "lgdt %Ms",       "lidt %Ms",
    "smsw %Ew",       nullptr,           "lmsw %Ew",       "invlpg %M "        },
/* 7 */
  { nullptr,          nullptr,           nullptr,          nullptr,
    "bt",             "bts",             "btr",            "btc"           },
/* 8 */
  { nullptr,          "cmpxchg8b %EQ",   nullptr,          nullptr,
    nullptr,          nullptr,           nullptr,          nullptr         }
};

/* zero here means invalid.  If first entry starts with '*', use st(i) */
/* no assumed %EFs here.  Indexed by RM(modrm())                       */
static char const *f0[]     = { nullptr, nullptr, nullptr, nullptr,
                                nullptr, nullptr, nullptr, nullptr,};
static char const *fop_8[]  = { "*fld st,%GF" };
static char const *fop_9[]  = { "*fxch st,%GF" };
static char const *fop_10[] = { "fnop", nullptr, nullptr, nullptr,
                                nullptr, nullptr, nullptr, nullptr };
static char const *fop_11[] = { "*fstp st,%GF" };
static char const *fop_12[] = { "fchs", "fabs", nullptr, nullptr,
                                "ftst", "fxam", nullptr, nullptr };
static char const *fop_13[] = { "fld1", "fldl2t", "fldl2e", "fldpi",
                                "fldlg2", "fldln2", "fldz", nullptr };
static char const *fop_14[] = { "f2xm1", "fyl2x", "fptan", "fpatan",
                                "fxtract", "fprem1", "fdecstp", "fincstp" };
static char const *fop_15[] = { "fprem", "fyl2xp1", "fsqrt", "fsincos",
                                "frndint", "fscale", "fsin", "fcos" };
static char const *fop_16[] = { "*fcmovb st,%GF" };
static char const *fop_17[] = { "*fcmove st,%GF" };
static char const *fop_18[] = { "*fcmovbe st,%GF" };
static char const *fop_19[] = { "*fcmovu st,%GF" };
static char const *fop_24[] = { "*fcmovnb st,%GF" };
static char const *fop_25[] = { "*fcmovne st,%GF" };
static char const *fop_26[] = { "*fcmovnbe st,%GF" };
static char const *fop_27[] = { "*fcmovnu st,%GF" };
static char const *fop_21[] = { nullptr, "fucompp", nullptr, nullptr,
                                nullptr, nullptr, nullptr, nullptr };
static char const *fop_28[] = { "[fneni]", "[fndisi]", "fclex", "finit",
                                "[fnsetpm]", "[frstpm]", nullptr, nullptr };
static char const* fop_29[] = { "*fucomi %GF" };
static char const* fop_30[] = { "*fcomi %GF" };
static char const *fop_32[] = { "*fadd %GF,st" };
static char const *fop_33[] = { "*fmul %GF,st" };
static char const *fop_34[] = { "*fcom %GF,st" };
static char const *fop_35[] = { "*fcomp %GF,st" };
static char const *fop_36[] = { "*fsubr %GF,st" };
static char const *fop_37[] = { "*fsub %GF,st" };
static char const *fop_38[] = { "*fdivr %GF,st" };
static char const *fop_39[] = { "*fdiv %GF,st" };
static char const *fop_40[] = { "*ffree %GF" };
static char const *fop_41[] = { "*fxch %GF" };
static char const *fop_42[] = { "*fst %GF" };
static char const *fop_43[] = { "*fstp %GF" };
static char const *fop_44[] = { "*fucom %GF" };
static char const *fop_45[] = { "*fucomp %GF" };
static char const *fop_48[] = { "*faddp %GF,st" };
static char const *fop_49[] = { "*fmulp %GF,st" };
static char const *fop_50[] = { "*fcomp %GF,st" };
static char const *fop_51[] = { nullptr, "fcompp", nullptr, nullptr,
                                nullptr, nullptr, nullptr, nullptr };
static char const *fop_52[] = { "*fsubrp %GF,st" };
static char const *fop_53[] = { "*fsubp %GF,st" };
static char const *fop_54[] = { "*fdivrp %GF,st" };
static char const *fop_55[] = { "*fdivp %GF,st" };
static char const *fop_56[] = { "*ffreep %GF" };
static char const *fop_57[] = { "*fxch %GF" };
static char const *fop_58[] = { "*fstp %GF" };
static char const *fop_59[] = { "*fstp %GF" };
static char const *fop_60[] = { "fstsw ax", nullptr, nullptr, nullptr,
                                nullptr, nullptr, nullptr, nullptr };
static char const* fop_61[] = { "*fucomip %GF" };
static char const* fop_62[] = { "*fcomip %GF" };

static char const **fspecial[] = { /* 0=use st(i), 1=undefined 0 in fop_* means undefined */
  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
  fop_8, fop_9, fop_10, fop_11, fop_12, fop_13, fop_14, fop_15,
  fop_16, fop_17, fop_18, fop_19, f0, fop_21, f0, f0,
  fop_24, fop_25, fop_26, fop_27, fop_28, fop_29, fop_30, f0,
  fop_32, fop_33, fop_34, fop_35, fop_36, fop_37, fop_38, fop_39,
  fop_40, fop_41, fop_42, fop_43, fop_44, fop_45, f0, f0,
  fop_48, fop_49, fop_50, fop_51, fop_52, fop_53, fop_54, fop_55,
  fop_56, fop_57, fop_58, fop_59, fop_60, fop_61, fop_62, f0,
};

static const char *floatops[] = { /* assumed " %EF" at end of each.  mod != 3 only */
/*00*/ "fadd", "fmul", "fcom", "fcomp",
       "fsub", "fsubr", "fdiv", "fdivr",
/*08*/ "fld", nullptr, "fst", "fstp",
       "fldenv", "fldcw", "fstenv", "fstcw",
/*16*/ "fiadd", "fimul", "ficom", "ficomp",
       "fisub", "fisubr", "fidiv", "fidivr",
/*24*/ "fild", "fisttp", "fist", "fistp",
       nullptr, "fldt", nullptr, "fstpt",
/*32*/ "faddq", "fmulq", "fcomq", "fcompq",
       "fsubq", "fsubrq", "fdivq", "fdivrq",
/*40*/ "fldq", "fisttpq", "fstq", "fstpq",
       "frstor", nullptr, "fsave", "fstsw",
/*48*/ "fiaddw", "fimulw", "ficomw", "ficompw",
       "fisubw", "fisubrw", "fidivw", "fidivrw",
/*56*/ "fildw", "fisttpw", "fistw", "fistpw",
       "fbldt", "fildq", "fbstpt", "fistpq"
};

static char *addr_to_hex(UINT32 addr, int splitup) {
  static char buffer[11];

  if (splitup) {
    if (fp_segment(addr)==0 || fp_offset(addr)==0xffff) /* 'coz of wraparound */
      sprintf(buffer, "%04X", fp_offset(addr) );
    else
      sprintf(buffer, "%04X:%04X", fp_segment(addr), fp_offset(addr) );
  } else {
#if 0
	  /* Pet outcommented, reducing address size to 4
		 when segment is 0 or 0xffff */
    if (fp_segment(addr)==0 || fp_segment(addr)==0xffff) /* 'coz of wraparound */
      sprintf(buffer, "%04X", (unsigned)fp_offset(addr) );
    else
#endif

	sprintf(buffer, "%08X", addr );
	
  }

  return buffer;
}

static uint64_t getbyte_mac;
static uint64_t startPtr;

static UINT8 getbyte(void) {
    uint8_t c = 0xFF;

	const uint64_t address = getbyte_mac++;
	if (!DEBUG_ReadByte(code64 ? address : (uint64_t)(uint32_t)address,&c))
        return c;

    return 0xFF;
}

/*
   only one modrm or sib byte per instruction, tho' they need to be
   returned a few times...
*/

static int modrm(void)
{
  if (modrmv == -1)
    modrmv = getbyte();
  return modrmv;
}

static int sib(void)
{
  if (sibv == -1)
    sibv = getbyte();
  return sibv;
}

/*------------------------------------------------------------------------*/

static void uprintf(char const *s, ...)
{
	va_list	arg_ptr;
	va_start (arg_ptr, s);
	vsprintf(ubufp, s, arg_ptr);
	va_end(arg_ptr);
	while (*ubufp)
		ubufp++;
}

static void uputchar(char c)
{
  *ubufp++ = c;
  *ubufp = 0;
}

static void ua_backspace_repe(void) {
  char *s = ubufp - 1;

  while (s >= ubufs && (*s == ' ')) s--;
  while (s >= ubufs && (*s != ' ')) s--;
  s++;

  if (!strncmp(s,"repe ",5) || !strncmp(s,"repne ",6)) {
    /* set write pointer here, to overwrite it */
    *s = 0; ubufp = s;
    if (s == ubufs) first_space = 1;
  }
}

/*------------------------------------------------------------------------*/

static int bytes(char c)
{
  switch (c) {
  case 'b':
       return 1;
  case 'w':
       return 2;
  case 'd':
       return 4;
  case 'v':
       if (opsize >= 32)
         return 4;
       else
         return 2;
  }
  return 0;
}

/* 64-bit code: numbers have 8 digits, or 16 if they need more */
static void outhex64(uint64_t v)
{
  uprintf("%08llX", (unsigned long long)v);
}

/* a sign extended immediate */
static void out_signed(INT32 v)
{
  if (opsize == 64) outhex64((uint64_t)(int64_t)v);
  else if (opsize == 32) uprintf("%08lX", (unsigned long)(UINT32)v);
  else uprintf("%04X", (unsigned int)(UINT16)v);
}

static uint64_t getqword(void)
{
  uint64_t v = 0;
  for (unsigned int i=0;i < 64;i += 8) v |= (uint64_t)getbyte() << i;
  return v;
}

/*------------------------------------------------------------------------*/
static void outhex(char subtype, int extend, int optional, int defsize, int sign)
{
  int n=0, s=0, i;
  INT32 delta = 0;
  unsigned char buff[6];
  char  signchar;

  switch (subtype) {
  case 'q':
       if (wordop) {
         if (opsize==16) {
           n = 2;
         } else {
           n = 4;
         }
       } else {
         n = 1;
       }
       break;

  case 'a':
       break;
  case 'x':
       extend = 2;
       n = 1;
       break;
  case 'b':
       n = 1;
       break;
  case 'w':
       n = 2;
       break;
  case 'd':
       n = 4;
       break;
  case 's':
       n = 6;
       break;
  case 'c':
  case 'v':
       if (defsize >= 32)
         n = 4;
       else
         n = 2;
       break;
  case 'p':
       if (defsize >= 32)
         n = 6;
       else
         n = 4;
       s = 1;
       break;
  }
  for (i=0; i<n; i++)
    buff[i] = getbyte();
  for (; i<extend; i++)
    buff[i] = (buff[i-1] & 0x80) ? 0xff : 0;
  if (s) {
    uprintf("%02X%02X:", (unsigned)buff[n-1], (unsigned)buff[n-2]);
    n -= 2;
  }
  switch (n) {
  case 1:
       delta = le_int8(buff);
       break;
  case 2:
       delta = le_int16(buff);
       break;
  case 4:
       delta = le_int32(buff);
       break;
  }
  if (extend > n) {
    if (subtype!='x') {
      if (delta<0) {
        delta = -delta;
        signchar = '-';
      } else
        signchar = '+';
      if (delta || !optional)
		uprintf("%c%0*lX", signchar, extend, (long)delta);
    } else if (code64 && delta<0) {
      out_signed(delta);
    } else {
      if (extend==2)
        delta = (UINT16)delta;
	  uprintf("%0.*lX", (2*extend), (long)delta );
    }
    return;
  }
  if (n == 4 && !sign && opsize == 64) {
    out_signed(delta);
    return;
  }
  if ((n == 4) && !sign) {
    char *name = addr_to_hex((UINT32)delta, 0);
    uprintf("%s", name);
    return;
  }
  switch (n) {
  case 1:
       if (sign && (char)delta<0) {
         delta = -delta;
         signchar = '-';
       } else
         signchar = '+';
       if (sign)
		 uprintf("%c%02lX", signchar, delta & 0xFFL);
       else
		 uprintf("%02lX", delta & 0xFFL);
       break;

  case 2:
       if (sign && delta<0) {
         signchar = '-';
         delta = -delta;
       } else
         signchar = '+';
       if (sign)
		 uprintf("%c%04lX", signchar, delta & 0xFFFFL);
       else
		 uprintf("%04lX", delta & 0xFFFFL);
       break;

  case 4:
       if (sign && delta<0) {
         delta = -delta;
         signchar = '-';
       } else
         signchar = '+';
       if (sign)
		 uprintf("%c%08lX", signchar, (unsigned long)delta & 0xFFFFFFFFL);
       else
		 uprintf("%08lX", (unsigned long)delta & 0xFFFFFFFFL);
       break;
  }
}


/*------------------------------------------------------------------------*/

static void reg_name(int regnum, char size)
{
  if (size == 'F') { /* floating point register? */
    uprintf("st(%d)", regnum);
    return;
  }
  if (size == 'M') { /* MMX register */
    uprintf("mm%d", regnum & 7);
    return;
  }
  if (size == 'X') { /* SSE register */
    uprintf("xmm%d", regnum);
    return;
  }
  if (code64) {
    const bool byte = size == 'b' || ((size == 'q' || size == 'c') && !wordop);
    const int bits = byte ? 8 : size == 'w' ? 16 : size == 'l' ? 32 : size == 'd' ? ((rex & REX_W) ? 64 : 32) : opsize;
    if (byte && !rex && regnum < 8) uprintf("%c%c", "acdbacdb"[regnum], "llllhhhh"[regnum]);
    else if (regnum >= 8) uprintf("r%d%s", regnum, bits == 8 ? "b" : bits == 16 ? "w" : bits == 32 ? "d" : "");
    else if (byte) uprintf(regnum < 4 ? "%cl" : "%c%cl", "acdbsbsd"[regnum], "xxxxppii"[regnum]);
    else uprintf("%s%c%c", bits == 64 ? "r" : bits == 32 ? "e" : "", "acdbsbsd"[regnum], "xxxxppii"[regnum]);
    return;
  }
  if ((((size == 'c' && wordop) || (size == 'q' && wordop) || (size == 'v')) && (opsize == 32)) || (size == 'd') || (size == 'l'))
    uputchar('e');
  if (size == 'b' || ((size=='q' || size=='c') && !wordop)) {
    uputchar("acdbacdb"[regnum]);
    uputchar("llllhhhh"[regnum]);
  } else {
    uputchar("acdbsbsd"[regnum]);
    uputchar("xxxxppii"[regnum]);
  }
}


/*------------------------------------------------------------------------*/

static void ua_str(char const *str);

/* [base+index*scale+displacement] of 64-bit code, and [address] */
static void address_reg(int regnum)
{
  if (regnum >= 8) uprintf("r%d%s", regnum, addrsize == 64 ? "" : "d");
  else uprintf("%c%c%c", addrsize == 64 ? 'r' : 'e', "acdbsbsd"[regnum], "xxxxppii"[regnum]);
}

static INT32 getdisp32(void)
{
  UINT32 v = 0;
  for (unsigned int i=0;i < 32;i += 8) v |= (UINT32)getbyte() << i;
  return (INT32)v;
}

static void address64(void)
{
  const int mod = MOD(modrm()), rm = RM(modrm());
  bool any = false;

  ua_str("%p:[");
  if (rm == 4) {
    const int index = INDEX(sib()) | ((rex & REX_X) ? 8 : 0);
    if (mod != 0 || BASE(sib()) != 5) {
      address_reg(BASE(sib()) | ((rex & REX_B) ? 8 : 0));
      any = true;
    }
    if (index != 4) {
      if (any) uputchar('+');
      address_reg(index);
      if (SCALE(sib())) uprintf("*%d", 1 << SCALE(sib()));
      any = true;
    }
    if (mod == 0 && BASE(sib()) == 5) {
      const INT32 disp = getdisp32();
      if (!any) outhex64(addrsize == 64 ? (uint64_t)(int64_t)disp : (uint64_t)(UINT32)disp);
      else uprintf("%c%08lX", disp < 0 ? '-' : '+', (unsigned long)(disp < 0 ? 0u-(UINT32)disp : (UINT32)disp));
    }
  }
  else if (mod == 0 && rm == 5) {      /* relative to the next instruction. Where that is is only known at the end */
    rip_disp = getdisp32();
    rip_relative = true;
    uputchar(RIP_MARK);
  }
  else address_reg(rm | ((rex & REX_B) ? 8 : 0));
  if (mod == 1) outhex('b', 4, 1, 32, 0);
  else if (mod == 2) outhex('v', 4, 1, 32, 1);
  uputchar(']');
}

static void do_sib(int m)
{
  int s, i, b;

  s = SCALE(sib());
  i = INDEX(sib());
  b = BASE(sib());
  switch (b) {     /* pick base */
  case 0: ua_str("%p:[eax"); break;
  case 1: ua_str("%p:[ecx"); break;
  case 2: ua_str("%p:[edx"); break;
  case 3: ua_str("%p:[ebx"); break;
  case 4: ua_str("%p:[esp"); break;
  case 5:
       if (m == 0) {
         ua_str("%p:[");
         outhex('d', 4, 0, addrsize, 0);
       } else {
         ua_str("%p:[ebp");
       }
       break;
  case 6: ua_str("%p:[esi"); break;
  case 7: ua_str("%p:[edi"); break;
  }
  switch (i) {     /* and index */
  case 0: uprintf("+eax"); break;
  case 1: uprintf("+ecx"); break;
  case 2: uprintf("+edx"); break;
  case 3: uprintf("+ebx"); break;
  case 4: break;
  case 5: uprintf("+ebp"); break;
  case 6: uprintf("+esi"); break;
  case 7: uprintf("+edi"); break;
  }
  if (i != 4) {
    switch (s) {    /* and scale */
      case 0: /*uprintf("");*/ break;
      case 1: uprintf("*2"); break;
      case 2: uprintf("*4"); break;
      case 3: uprintf("*8"); break;
    }
  }
}



/*------------------------------------------------------------------------*/
static void do_modrm(char subtype)
{
  int mod = MOD(modrm());
  int rm = RM(modrm());
  int extend = (addrsize == 32) ? 4 : 2;

  if (mod == 3 && strchr("apsQ ", subtype) != nullptr) { /* only in memory */
    invalid_opcode = 1;
    return;
  }
  if (mod == 3) { /* specifies two registers */
    if ((rex & REX_B) && subtype != 'F') rm |= 8;
    reg_name(rm, subtype);
    return;
  }
  if (must_do_size) {
    if (subtype == 'Q') {
	  ua_str("qword ");
    }
    else if (subtype == 'b') {
	  ua_str("byte ");
    }
    else if (subtype == 'w') {
	  ua_str("word ");
    }
    else if (wordop) {
      if (opsize==64) {
		ua_str("qword ");
      } else if (opsize==32) {                /* then must specify size */
		ua_str("dword ");
      } else {
		ua_str("word ");
      }
    } else {
	  ua_str("byte ");
    }
  }
  if (code64) {
    address64();
    return;
  }
  if ((mod == 0) && (rm == 5) && (addrsize == 32)) {/* mem operand with 32 bit ofs */
    ua_str("%p:[");
    outhex('d', extend, 0, addrsize, 0);
    uputchar(']');
    return;
  }
  if ((mod == 0) && (rm == 6) && (addrsize == 16)) { /* 16 bit dsplcmnt */
    ua_str("%p:[");
    outhex('w', extend, 0, addrsize, 0);
    uputchar(']');
    return;
  }
  if ((addrsize != 32) || (rm != 4))
    ua_str("%p:[");
  if (addrsize == 16) {
    switch (rm) {
    case 0: uprintf("bx+si"); break;
    case 1: uprintf("bx+di"); break;
    case 2: uprintf("bp+si"); break;
    case 3: uprintf("bp+di"); break;
    case 4: uprintf("si"); break;
    case 5: uprintf("di"); break;
    case 6: uprintf("bp"); break;
    case 7: uprintf("bx"); break;
    }
  } else {
    switch (rm) {
    case 0: uprintf("eax"); break;
    case 1: uprintf("ecx"); break;
    case 2: uprintf("edx"); break;
    case 3: uprintf("ebx"); break;
    case 4: do_sib(mod); break;
    case 5: uprintf("ebp"); break;
    case 6: uprintf("esi"); break;
    case 7: uprintf("edi"); break;
    }
  }
  switch (mod) {
  case 1:
       outhex('b', extend, 1, addrsize, 0);
       break;
  case 2:
       outhex('v', extend, 1, addrsize, 1);
       break;
  }
  uputchar(']');
}



/*------------------------------------------------------------------------*/
static void floating_point(int e1)
{
  int esc = e1*8 + REG(modrm());

  if ((MOD(modrm()) == 3) && fspecial[esc]) {
    if (fspecial[esc][0] && fspecial[esc][0][0] == '*') {
      ua_str(fspecial[esc][0]+1);
    } else {
      ua_str(fspecial[esc][RM(modrm())]);
    }
  } else {
    ua_str(floatops[esc]);
    ua_str(" %EF");
  }
}


/*------------------------------------------------------------------------*/
/* Main table driver                                                      */

#define INSTRUCTION_SIZE ( (int)(getbyte_mac - startPtr) )

static uint64_t jump_target(INT32 vofs)
{
  if (code64) {
    const uint64_t to = instruction_offset+(uint64_t)INSTRUCTION_SIZE+(uint64_t)(int64_t)vofs;
    return (opsize == 16) ? (to & 0xFFFFu) : to;
  }
  const UINT32 to = (UINT32)vofs+(UINT32)instruction_offset+(UINT32)INSTRUCTION_SIZE;
  return (opsize == 32) ? to : (to & 0xFFFFu);
}

static bool nec_cpu(void);
static void second64(UINT8 c);
static void nec_0f(UINT8 c);
static void sse_percent(char subtype);
static void one_byte(void);
static void opcode(UINT8 c);

static void percent(char type, char subtype)
{
  INT32 vofs = 0;
  int extend = (addrsize == 32) ? 4 : 2;
  UINT8 c;

  switch (type) {
  case 'A':                          /* direct address */
       outhex(subtype, extend, 0, opsize, 0);
       break;

  case 'C':                          /* reg(r/m) picks control reg */
       uprintf("CR%d", REG(modrm()) | ((rex & REX_R) ? 8 : 0));
       must_do_size = 0;
       break;

  case 'D':                          /* reg(r/m) picks debug reg */
       uprintf("DR%d", REG(modrm()) | ((rex & REX_R) ? 8 : 0));
       must_do_size = 0;
       break;

  case 'E':                          /* r/m picks operand */
       do_modrm(subtype);
       break;

  case 'G':                          /* reg(r/m) picks register */
       if (subtype == 'F')                 /* 80*87 operand?   */
         reg_name(RM(modrm()), subtype);
       else
         reg_name(REG(modrm()) | ((rex & REX_R) ? 8 : 0), subtype);
       must_do_size = 0;
       break;

  case 'r':                            /* the opcode picks the register */
       reg_name((last_c & 7) | ((rex & REX_B) ? 8 : 0), subtype);
       break;

  case 'I':                            /* immed data */
       outhex(subtype, 0, 0, opsize, 0);
       break;

  case 'J':                            /* relative IP offset */
       switch (bytes(subtype)) {              /* sizeof offset value */
       case 1:
            vofs = (INT8)getbyte();
            break;
       case 2:
            vofs  = (INT32)((UINT32)getbyte());
            vofs |= (INT32)((UINT32)getbyte() << 8);
            vofs  = (INT16)vofs;
            break;
			/* i386 */
       case 4:
            vofs  = (INT32)((UINT32)getbyte());           /* yuk! */
            vofs |= (INT32)((UINT32)getbyte() << 8);
            vofs |= (INT32)((UINT32)getbyte() << 16);
            vofs |= (INT32)((UINT32)getbyte() << 24);
            break;
       }
	   uprintf("%08llX ($%c%x)", (unsigned long long)jump_target(vofs), vofs<0 ? '-' : '+', vofs<0 ? 0u-(UINT32)vofs : (UINT32)vofs);
       break;

  case 'K':
       switch (subtype) {
       case 'f':
            ua_str("far ");
            break;
       case 'n':
            ua_str("near ");
            break;
       case 's':
            ua_str("short ");
            break;
       }
       break;

  case 'M':                            /* r/m picks memory */
       if (subtype == ' ') must_do_size = 0;
       do_modrm(subtype);
       break;

  case 'O':                            /* offset only */
       ua_str("%p:[");
       if (addrsize == 64) outhex64(getqword());
       else outhex(subtype, extend, 0, addrsize, 0);
       uputchar(']');
       break;

  case 'P':                            /* prefix byte (rh) */
       ua_str("%p:");
       break;

  case 'R':                            /* mod(r/m) picks register */
       reg_name(RM(modrm()) | ((rex & REX_B) ? 8 : 0), subtype);      /* rh */
       must_do_size = 0;
       break;

  case 'S':                            /* reg(r/m) picks segment reg */
       uputchar("ecsdfg??"[REG(modrm())]);
       uputchar('s');
       must_do_size = 0;
       break;

  case 'T':                            /* reg(r/m) picks T reg */
       uprintf("tr%d", REG(modrm()));
       must_do_size = 0;
       break;

  case 'X':                            /* ds:si type operator */
       uprintf("ds:[");
       if (addrsize == 32)
         uputchar('e');
       uprintf("si]");
       break;

  case 'Y':                            /* es:di type operator */
       uprintf("es:[");
       if (addrsize == 32)
         uputchar('e');
       uprintf("di]");
       break;

  case '2':                            /* old [pop cs]! now indexes */
       c = getbyte();
       last_c = c;
       wordop = c & 1;
       if (nec_cpu()) nec_0f(c);
       else if (CPU_ArchitectureType < CPU_ARCHTYPE_80186) { getbyte_mac--; ua_str("pop cs"); }
       else if (code64) second64(c);
       else ua_str(second[c]);         /* instructions in 386/486   */
       break;

  case 'x':
       sse_percent(subtype);
       break;

  case 'g':                            /* modrm group `subtype' (0--7) */
       ua_str(groups[subtype-'0'][REG(modrm())]);
       break;

  case 'd':                             /* sizeof operand==dword? */
       if (opsize >= 32)
         uputchar(opsize == 64 ? 'q' : 'd');
       uputchar(subtype);
       break;

  case 'w':                             /* insert explicit size specifier */
       if (opsize == 64)
         uputchar('q');
       else if (opsize == 32)
         uputchar('d');
       else
         uputchar('w');
       uputchar(subtype);
       break;

  case 'e':                         /* extended reg name */
       if (opsize >= 32) {
         if (subtype == 'w')
           uputchar('d');
         else {
           uputchar(opsize == 64 ? 'r' : 'e');
           uputchar(subtype);
         }
       } else
         uputchar(subtype);
       break;

  case 'f':                    /* '87 opcode */
       floating_point(subtype-'0');
       break;

  case 'j':
       if (addrsize>=32)
         uputchar(addrsize == 64 ? 'r' : 'e');
       break;

  case 'p':                    /* prefix byte */
       if (last_c == 0xF2) last_prefix = MP_F2;       /* they stay, whatever other prefixes follow */
       else if (last_c == 0xF3) last_prefix = MP_F3;
       switch (subtype)  {
       case 'c':
       case 'd':
       case 'e':
       case 'f':
       case 'g':
       case 's':
            if (!code64 || subtype == 'f' || subtype == 'g') prefix = subtype; /* the others do nothing in 64-bit code */
            one_byte();
            break;
       case ':':
            if (prefix)
              uprintf("%cs:", prefix);
            break;
       case ' ':
            one_byte();
            break;
       }
       break;

  case 's':                           /* size override */
       if (last_c == 0x66 && last_prefix == MP_NONE) last_prefix = MP_66;   /* F2h and F3h go first */
       if (code64) { if (subtype == 'a') addrsize = 32; else opsize = 16; }
       else if (subtype == 'a') addrsize = (code32 ? 16 : 32);       /* not a toggle: more than one is the same as one */
       else opsize = (code32 ? 16 : 32);
       one_byte();
       break;
   }
}


static void ua_str(char const *str)
{
  char c;

  if (!str) {
    invalid_opcode = 1;
    uprintf("?");
    return;
  }

  if (strpbrk(str, "CDFGRST")) /* specifiers for registers=>no size 2b specified */
    must_do_size = 0;

  while ((c = *str++) != 0) {
	if (c == ' ' && first_space)
	{
		first_space = 0;
		do
		{
			uputchar(' ');
		} while ( (int)(ubufp - ubufs) < 5 );
	}
	else
    if (c == '%') {
      c = *str++;
      percent(c, *str ? *str++ : ' ');
    } else {
      uputchar(c);
    }
  }
}


/*------------------------------------------------------------------------*/

static bool nec_cpu(void)
{
	return CPU_IsNEC();
}

/* Disassemble operands into a buffer, for instructions whose name depends on a byte after them */
static void operands_to(char *out, char const *format)
{
	char *const old_ubufs = ubufs, *const old_ubufp = ubufp;

	ubufs = ubufp = out;
	*out = 0;
	ua_str(format);
	ubufs = old_ubufs;
	ubufp = old_ubufp;
}

/* 0F 38 and 0F 3A */
static void sse4_op(const bool third)
{
	if (!CPU_HasSSE4()) { ua_str(nullptr); return; }
	const UINT8 op = getbyte(),mp = last_prefix;
	char text[48];

	wordop = op & 1;
	if (!third && (op == 0xf0 || op == 0xf1) && mp == MP_F2) {
		ua_backspace_repe();
		sprintf(text,"crc32 %%Gd,%s%%E%c",MOD(modrm()) == 3 ? "" : op == 0xf0 ? "byte " : opsize == 16 ? "word " : opsize == 64 ? "qword " : "dword ",op == 0xf0 ? 'b' : 'v');
		ua_str(text);
		return;
	}
	char const *name = nullptr;
	if (third) { for (const auto &e : sse3a_ops) if (e.op == op && (mp == MP_66 || (mp == MP_NONE && e.mmx))) name = e.name; }
	else { for (const auto &e : sse38_ops) if (e.op == op && (mp == MP_66 || (mp == MP_NONE && e.mmx))) name = e.name; }
	const bool memory = name != nullptr && MOD(modrm()) != 3;
	if (name == nullptr || (!third && op == 0x2a && !memory)) { ua_str(nullptr); return; }
	is_simd = true;
	if (third && (op == 0x16 || op == 0x22) && (rex & REX_W)) name = op == 0x16 ? "pextrq" : "pinsrq";
	if (third && op >= 0x14 && op <= 0x17)
		sprintf(text,"%s %s,%%GX,%%Ib",name,op == 0x16 ? "%Ed" : !memory || op == 0x17 ? "%El" : op == 0x14 ? "%Eb" : "%Ew");
	else if (third && (op == 0x20 || op == 0x22))
		sprintf(text,"%s %%GX,%s,%%Ib",name,op == 0x22 ? "%Ed" : memory ? "%Eb" : "%El");
	else
		sprintf(text,mp == MP_66 ? "%s %%GX,%%EX%s" : "%s %%GM,%%EM%s",name,third ? ",%Ib" : "");
	ua_str(text);
}

/* MMX, SSE, SSE2 and SSE3 */
static void sse_op(void)
{
	const UINT8 op = last_c;
	char const *format = nullptr;
	uint8_t mp = last_prefix;

	for (const auto &e : sse_ops) {
		if (e.op != op) continue;
		/* CPUs without SSE2 ignore the prefixes, except F3h where it makes an SSE instruction */
		if (!CPU_HasSSE2() && e.name[MP_NONE] != nullptr && (mp != MP_F3 || e.name[MP_F3] == nullptr || op == 0x5a || op == 0x5b || op >= 0xd0 ||
			(op >= 0x60 && op < 0x80))) mp = MP_NONE;
		format = e.name[mp];
		break;
	}
	if (!CPU_HasSSE4() && ((op == 0x12 && mp >= MP_F2) || (op == 0x16 && mp == MP_F3) || op == 0x7c || op == 0x7d || op == 0xd0 || op == 0xf0)) format = nullptr; /* SSE3 */
	if (format != nullptr && ((*format == '!' && MOD(modrm()) != 3) || (*format == '@' && MOD(modrm()) == 3))) format = nullptr;
	if (format == nullptr) { ua_str(nullptr); return; }
	if (*format == '!' || *format == '@') format++;
	if (mp == MP_F2 || mp == MP_F3) ua_backspace_repe(); /* the prefix is part of the instruction */
	is_simd = true;

	if (op == 0xc2) { /* CMPPS...: the immediate is the comparison */
		char args[80],text[100];
		operands_to(args,"%GX,%EX");
		const UINT8 imm = getbyte();
		if (imm < 8) sprintf(text,"cmp%s%s %s",sse_compares[imm],format,args);
		else sprintf(text,"cmp%s %s,%02X",format,args,imm);
		ua_str(text);
	}
	else if ((op == 0x6e || (op == 0x7e && mp != MP_F3)) && (rex & REX_W)) {
		char text[32] = "movq ";
		strcat(text,format+5);
		ua_str(text);
	}
	else if (op == 0x12 && mp == MP_NONE && MOD(modrm()) == 3) ua_str("movhlps %GX,%EX");
	else if (op == 0x16 && mp == MP_NONE && MOD(modrm()) == 3) ua_str("movlhps %GX,%EX");
	else ua_str(format);
}

static void sse_percent(char subtype)
{
	switch (subtype) {
	case '0':
		sse_op();
		break;
	case 'a': case 'b': case 'c': {	/* the shifts of 0F 71, 0F 72 and 0F 73 */
		const int reg = REG(modrm());
		if ((reg & 3) == 3 && !(last_prefix == MP_66 && CPU_HasSSE2())) ua_str(nullptr);
		else ua_str(sse_shifts[subtype-'a'][reg]);
		break;
	}
	case '4':			/* 0F 38 */
	case '5':			/* 0F 3A */
		sse4_op(subtype == '5');
		break;
	case '6':			/* 0F B8 */
		if (!CPU_HasSSE4() || last_prefix != MP_F3) { ua_str(nullptr); break; }
		ua_backspace_repe();
		wordop = 1;
		ua_str("popcnt %Gv,%Ev");
		break;
	case 't':			/* 0F 01 */
		ua_str(modrm() == 0xf9 && CPU_HasSSE4() ? "rdtscp" : groups[6][REG(modrm())]);
		break;
	case '3': {			/* 3DNow! */
		char args[80],text[100];
		char const *name = nullptr;
		operands_to(args,"%GM,%EM");
		const UINT8 suffix = getbyte();
		for (const auto &e : amd3dnow_ops)
			if (e.suffix == suffix) name = e.name;
		if (name == nullptr) { ua_str(nullptr); break; }
		is_simd = true;
		sprintf(text,"%s %s",name,args);
		ua_str(text);
		break;
	}
	case 'p':			/* 0F 0D */
		must_do_size = 0;
		if (MOD(modrm()) == 3) ua_str(nullptr);
		else ua_str(REG(modrm()) == 1 ? "prefetchw %M " : "prefetch %M ");
		break;
	case 'h': {			/* 0F 18 */
		static char const *names[4] = { "prefetchnta %M ", "prefetcht0 %M ", "prefetcht1 %M ", "prefetcht2 %M " };
		if (MOD(modrm()) == 3 || REG(modrm()) > 3) ua_str("nop %Ev");
		else { must_do_size = 0; ua_str(names[REG(modrm())]); }
		break;
	}
	case 'f': {			/* 0F AE */
		static char const *mem[8] = { "fxsave %M ", "fxrstor %M ", "ldmxcsr %Ed", "stmxcsr %Ed", nullptr, nullptr, nullptr, "clflush %M " };
		static char const *reg[8] = { nullptr, nullptr, nullptr, nullptr, nullptr, "lfence", "mfence", "sfence" };
		must_do_size = 0;
		if (MOD(modrm()) == 3) ua_str(reg[REG(modrm())]);
		else ua_str(mem[REG(modrm())]);
		break;
	}
	case 's':			/* 0F 05 */
		ua_str(CPU_ArchitectureType < CPU_ARCHTYPE_386 ? "[loadall]" : "syscall");
		break;
	case 'r':			/* 0F 07 */
		ua_str(CPU_ArchitectureType < CPU_ARCHTYPE_486OLD ? "[loadall]" : (rex & REX_W) ? "sysretq" : "sysret");
		break;
	default:
		ua_str(nullptr);
		break;
	}
}

/* 0F xx on the NEC V20 and V30, by NEC's names */
static void nec_0f(UINT8 c)
{
	if (c >= 0x10 && c <= 0x1f) {
		static char const *names[4] = { "test1", "clr1", "set1", "not1" };
		char text[32];
		sprintf(text,"%s %%E%c,%s",names[(c >> 1) & 3],(c & 1) ? 'v' : 'b',(c & 8) ? "%Ib" : "cl");
		ua_str(text);
		return;
	}
	switch (c) {
	case 0x20: ua_str("add4s"); break;
	case 0x22: ua_str("sub4s"); break;
	case 0x26: ua_str("cmp4s"); break;
	case 0x28: ua_str("rol4 %Eb"); break;
	case 0x2a: ua_str("ror4 %Eb"); break;
	case 0x31: ua_str(MOD(modrm()) == 3 ? "ins %Rb,%Gb" : nullptr); break;
	case 0x33: ua_str(MOD(modrm()) == 3 ? "ext %Rb,%Gb" : nullptr); break;
	case 0x39: ua_str(MOD(modrm()) == 3 ? "ins %Rb,%Ib" : nullptr); break;
	case 0x3b: ua_str(MOD(modrm()) == 3 ? "ext %Rb,%Ib" : nullptr); break;
	case 0xff: ua_str("brkem %Ib"); break;
	default:   ua_str(nullptr); break;
	}
}

/* 0F xx in 64-bit code: what is not as in 32-bit code */
static void second64(UINT8 c)
{
	switch (c) {
	case 0x01:
		if (modrm() == 0xf8) { ua_str("swapgs"); return; }
		break;
	case 0x20: case 0x21: case 0x22: case 0x23:	/* MOV from and to CRn, DRn. The mod field is ignored */
		opsize = 64;
		ua_str(c == 0x20 ? "mov %Rv,%Cd" : c == 0x21 ? "mov %Rv,%Dd" : c == 0x22 ? "mov %Cd,%Rv" : "mov %Dd,%Rv");
		return;
	case 0x24: case 0x26:
		ua_str(nullptr);
		return;
	case 0x34: case 0x35:				/* AMD: no SYSENTER and SYSEXIT in long mode */
		if (!CPU_IsCoreI7()) { ua_str(nullptr); return; }
		if (c == 0x35 && (rex & REX_W)) { ua_str("sysexitq"); return; }
		break;
	case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
	case 0x88: case 0x89: case 0x8a: case 0x8b: case 0x8c: case 0x8d: case 0x8e: case 0x8f:
	case 0xa0: case 0xa1: case 0xa8: case 0xa9:
		if (opsize == 32) opsize = 64;
		break;
	case 0xc7:
		if (rex & REX_W) {				/* CMPXCHG16B came later than the Opteron */
			const bool valid = CPU_HasSSE4() && REG(modrm()) == 1 && MOD(modrm()) != 3;
			must_do_size = 0;
			ua_str(valid ? "cmpxchg16b %M " : nullptr);
			return;
		}
		break;
	case 0xc8: case 0xc9: case 0xca: case 0xcb: case 0xcc: case 0xcd: case 0xce: case 0xcf:
		ua_str("bswap %rv");
		return;
	}
	ua_str(second[c]);
}

/* 64-bit code: prefixes, and the opcodes that are not as in 32-bit code. true = done */
static bool opcode64(UINT8 c)
{
	if ((c & 0xf0) == 0x40) {			/* REX: only directly in front of the opcode */
		const UINT8 next = getbyte();
		switch (next) {
		case 0x26: case 0x2e: case 0x36: case 0x3e: case 0x64: case 0x65: case 0x66: case 0x67: case 0xf0: case 0xf2: case 0xf3:
		case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
		case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
			break;
		default:
			rex = c;
			if (c & REX_W) opsize = 64;
			break;
		}
		opcode(next);
		return true;
	}

	switch (c) {	/* not in 64-bit code */
	case 0x06: case 0x07: case 0x0e: case 0x16: case 0x17: case 0x1e: case 0x1f: case 0x27: case 0x2f: case 0x37: case 0x3f:
	case 0x60: case 0x61: case 0x62: case 0x82: case 0x9a: case 0xc4: case 0xc5: case 0xce: case 0xd4: case 0xd5: case 0xd6: case 0xea:
		ua_str(nullptr);
		return true;
	}

	if (opsize == 64 && (c == 0xe5 || c == 0xe7 || c == 0xed || c == 0xef)) opsize = 32; /* IN and OUT have no 64-bit form */

	/* 64-bit operands without REX.W: the stack and near jumps */
	if (opsize == 32 && ((c & 0xf0) == 0x50 || (c & 0xf0) == 0x70 || c == 0x68 || c == 0x6a || c == 0x8f || c == 0x9c || c == 0x9d ||
		c == 0xc2 || c == 0xc3 || c == 0xc8 || c == 0xc9 || (c >= 0xe0 && c <= 0xe3) || c == 0xe8 || c == 0xe9 || c == 0xeb ||
		(c == 0xff && (REG(modrm()) == 2 || REG(modrm()) == 4 || REG(modrm()) == 6)))) opsize = 64;

	switch (c & 0xf8) {
	case 0x50: ua_str("push %rv"); return true;
	case 0x58: ua_str("pop %rv"); return true;
	case 0x90:
		if (c == 0x90 && !(rex & REX_B)) break;
		ua_str("xchg %rv,%eax");
		return true;
	case 0xb0: ua_str("mov %rb,%Ib"); return true;
	case 0xb8:
		if (opsize == 64) { ua_str("mov %rv,"); outhex64(getqword()); }
		else ua_str("mov %rv,%Iv");
		return true;
	}
	switch (c) {
	case 0x63: ua_str("movsxd %Gv,%El"); return true;
	case 0x98: if (opsize == 64) { ua_str("cdqe"); return true; } break;
	case 0x99: if (opsize == 64) { ua_str("cqo"); return true; } break;
	case 0xcf: if (opsize == 64) { ua_str("iretq"); return true; } break;
	}
	return false;
}

/* The opcode byte after the prefixes, where it depends on the CPU or on the prefixes */
static void opcode(UINT8 c)
{
	last_c = c;
	wordop = c & 1;

	if (code64 && opcode64(c)) return;

	if (nec_cpu()) {
		switch (c) {
		case 0x63: ua_str(nullptr); return;
		case 0x64: ua_str("repnc %p "); return;
		case 0x65: ua_str("repc %p "); return;
		case 0x66: case 0x67: {		/* a coprocessor instruction */
			char text[32];
			sprintf(text,"fpo2 %02X,%%Ew",(unsigned int)(((c & 1) << 3) | REG(modrm())));
			wordop = 1;
			ua_str(text);
			return;
		}
		case 0xd6: ua_str("%P xlat"); return;
		case 0xf1: ua_str("lock %p "); return;
		}
	}
	else if (CPU_ArchitectureType < CPU_ARCHTYPE_80186) {	/* the 8086 does not decode all bits of the opcode */
		if ((c & 0xf0) == 0x60) c += 0x10;
		else if ((c & 0xf6) == 0xc0) c += 2;
		else if (c == 0xf1) c = 0xf0;
		wordop = c & 1;
	}
	else if (CPU_ArchitectureType < CPU_ARCHTYPE_386) {
		if (c >= 0x64 && c <= 0x67) { ua_str(nullptr); return; }
	}

	if (opsize == 32) {
		if (c == 0x98) { ua_str("cwde"); return; }
		if (c == 0x99) { ua_str("cdq"); return; }
		if (c == 0xcf) { ua_str("iretd"); return; }
	}
	if (c == 0x90 && last_prefix == MP_F3) {
		ua_backspace_repe();
		ua_str("pause");
		return;
	}
	ua_str(op386map1[c]);
}

static void one_byte(void)
{
	opcode(getbyte());
}

/* The V20 and V30 run 8080 code while the mode flag, bit 15 of the flags, is 0 */
bool DasmIs8080(void)
{
	return nec_cpu() && !(reg_flags & 0x8000u);
}

/* One 8080 instruction, by Intel's names. A * marks undocumented opcodes that do the same as another one. */
static Bitu dasm_8080(void)
{
	static char const *const regs[8] = { "b", "c", "d", "e", "h", "l", "m", "a" };
	static char const *const pairs[4] = { "b", "d", "h", "sp" };
	static char const *const conds[8] = { "nz", "z", "nc", "c", "po", "pe", "p", "m" };
	static char const *const alu[8] = { "add", "adc", "sub", "sbb", "ana", "xra", "ora", "cmp" };
	static char const *const alu_imm[8] = { "adi", "aci", "sui", "sbi", "ani", "xri", "ori", "cpi" };
	static char const *const shifts[8] = { "rlc", "rrc", "ral", "rar", "daa", "cma", "stc", "cmc" };
	const UINT8 op = getbyte();
	const int r = (op >> 3) & 7, rp = (op >> 4) & 3;
	char name[8] = "", args[12] = "";
	enum { NONE=0, IMM8, IMM16 } imm = NONE;

	opsize = 8;	/* of the operand in memory */
	if (op >= 0x40 && op < 0x80) {
		if (op == 0x76) strcpy(name,"hlt");
		else { strcpy(name,"mov"); sprintf(args,"%s,%s",regs[r],regs[op & 7]); }
	}
	else if (op >= 0x80 && op < 0xc0) { strcpy(name,alu[r]); strcpy(args,regs[op & 7]); }
	else if (op < 0x40) {
		switch (op & 7) {
		case 0: strcpy(name,op ? "*nop" : "nop"); break;
		case 1:
			strcpy(name,(op & 8) ? "dad" : "lxi"); strcpy(args,pairs[rp]);
			if (!(op & 8)) { strcat(args,","); imm = IMM16; }
			break;
		case 2: {
			static char const *const names[8] = { "stax", "ldax", "stax", "ldax", "shld", "lhld", "sta", "lda" };
			strcpy(name,names[r]);
			if (r < 4) strcpy(args,pairs[rp]);
			else imm = IMM16;
			if (r == 4 || r == 5) opsize = 16;
			break;
		}
		case 3: strcpy(name,(op & 8) ? "dcx" : "inx"); strcpy(args,pairs[rp]); break;
		case 4: strcpy(name,"inr"); strcpy(args,regs[r]); break;
		case 5: strcpy(name,"dcr"); strcpy(args,regs[r]); break;
		case 6: strcpy(name,"mvi"); sprintf(args,"%s,",regs[r]); imm = IMM8; break;
		case 7: strcpy(name,shifts[r]); break;
		}
	}
	else {
		switch (op & 7) {
		case 0: sprintf(name,"r%s",conds[r]); break;
		case 1:
			if (!(op & 8)) { strcpy(name,"pop"); strcpy(args,rp == 3 ? "psw" : pairs[rp]); }
			else { static char const *const names[4] = { "ret", "*ret", "pchl", "sphl" }; strcpy(name,names[rp]); }
			break;
		case 2: sprintf(name,"j%s",conds[r]); imm = IMM16; break;
		case 3: {
			static char const *const names[8] = { "jmp", "*jmp", "out", "in", "xthl", "xchg", "di", "ei" };
			strcpy(name,names[r]);
			if (r < 2) imm = IMM16;
			else if (r < 4) imm = IMM8;
			else if (r == 4) opsize = 16;
			break;
		}
		case 4: sprintf(name,"c%s",conds[r]); imm = IMM16; break;
		case 5:
			if (!(op & 8)) { strcpy(name,"push"); strcpy(args,rp == 3 ? "psw" : pairs[rp]); break; }
			if (op == 0xed) {	/* NEC's two ways back to native code */
				const UINT8 op2 = getbyte();
				if (op2 == 0xed) { strcpy(name,"calln"); imm = IMM8; break; }
				if (op2 == 0xfd) { strcpy(name,"retem"); break; }
				getbyte_mac--;
			}
			strcpy(name,op == 0xcd ? "call" : "*call");
			imm = IMM16;
			break;
		case 6: strcpy(name,alu_imm[r]); imm = IMM8; break;
		case 7: strcpy(name,"rst"); sprintf(args,"%d",r); break;
		}
	}
	if (args[0] || imm != NONE) uprintf("%-4s %s",name,args);
	else uprintf("%s",name);
	if (imm == IMM8) uprintf("%02X",(unsigned int)getbyte());
	else if (imm == IMM16) {
		const unsigned int lo = getbyte();
		uprintf("%04X",lo | ((unsigned int)getbyte() << 8u));
	}
	return getbyte_mac - startPtr;
}

static Bitu dasm(char* buffer, uint64_t pc, uint64_t cur_ip, int bits)
{
  	Bitu c;


	instruction_offset = cur_ip;
	/* input buffer */
	startPtr	= pc;
	getbyte_mac = pc;

	/* output buffer */
	ubufs = buffer;
	ubufp = buffer;
	first_space = 1;

	prefix = 0;
	modrmv = sibv = -1;     /* set modrm and sib flags */
	opsize = bits == 16 ? 16 : 32;
	addrsize = bits;
	code32 = bits == 32;
	code64 = bits == 64;
	rex = 0;
	rip_relative = false;
	is_simd = false;
	if (!code64 && DasmIs8080()) return dasm_8080();

	c = getbyte();
	if (c == 0xCC && CALLBACK_Int3Prefix && !code64) {
		/* INT3 prefix of a callback instruction (see callback.h): show it as the callback
		 * instruction, the INT3 still among its bytes, when the CPU core would run it as
		 * one (see CALLBACK_Int3PrefixFollows) */
		uint8_t b0,b1;
		if (!(paging.enabled && (((getbyte_mac - 1u) ^ (getbyte_mac + 1u)) & ~(uint64_t)0xFFFu) != 0) &&
			!DEBUG_ReadByte((PhysPt)getbyte_mac,&b0) && !DEBUG_ReadByte((PhysPt)(getbyte_mac+1u),&b1) &&
			b0 == 0xFE && b1 == 0x38)
			c = getbyte();
	}
	must_do_size = 1;
	invalid_opcode = 0;
	last_prefix = MP_NONE;
	opcode((UINT8)c);

  	if (invalid_opcode) {
		/* restart output buffer */
		ubufp = buffer;
		/* invalid instruction, use db xx */
    		uprintf("db %02X", (unsigned)c);
		return 1;
	}

	if (rip_relative) {
		char *const mark = strchr(buffer,RIP_MARK);
		uint64_t to = cur_ip + (getbyte_mac - pc) + (uint64_t)(int64_t)rip_disp;
		if (addrsize == 32) to = (uint32_t)to;
		if (mark != nullptr) {
			const std::string rest(mark+1);
			sprintf(mark,"%08llX%s",(unsigned long long)to,rest.c_str());
		}
	}

	return (Bitu)(getbyte_mac-pc);
}

/* One instruction of 16-bit or 32-bit code */
Bitu DasmI386(char* buffer, PhysPt pc, uint32_t cur_ip, bool bit32)
{
	return dasm(buffer,pc,cur_ip,bit32 ? 32 : 16);
}

/* One instruction of 64-bit code. pc is its linear address */
Bitu DasmLong(char* buffer, uint64_t pc, uint64_t cur_ip)
{
	return dasm(buffer,pc,cur_ip,64);
}

int DasmLastOperandSize()
{
	return is_simd ? 32 : opsize;
}


#endif
