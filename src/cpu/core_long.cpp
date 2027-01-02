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

/* The CPU in long mode (cputype=opteron): 64-bit code, and the 16-bit and 32-bit code of compatibility mode. This is an
 * interpreter. With a dynamic core on an x86-64 host core_long/dyn.h translates 64-bit code and uses it for the rest.
 *
 * While the guest is in long mode, cpu_long (cpu_state.h) has the registers, segments and tables, and cpudecoder is
 * CPU_Core_Long_Run() instead of the core that the settings select. That core is back when the guest leaves long mode, so
 * the 32-bit cores know nothing of all this. Compatibility mode is run here as well, because the descriptor tables, the
 * interrupt table and the stacks are at 64-bit addresses, which the 32-bit cores cannot hold. The KVM core uses
 * CPU_LongStep() for the instructions that KVM cannot run, and CPU_LongRun() while the debugger has to see each instruction.
 *
 * Linear addresses go through a small direct mapped TLB, separate for reads, writes and instruction fetches and for user and
 * supervisor accesses. A page of memory has the host address in its entry, a device is accessed at its physical address.
 *
 * A fault is a C++ exception (LongFault) from wherever it is found: until an instruction is certain not to fault it must not
 * change a register. The arithmetic flags are lazy: the result, the carries out of each bit, and the auxiliary carry. */

#include <algorithm>
#include <assert.h>
#include <errno.h>
#include <string.h>

#include "config.h"

/* translation instead of interpreting, see core_long/dyn.h */
#if ((C_DYNAMIC_X86) || (C_DYNREC)) && (defined(__x86_64__) || defined(_M_X64))
# define LONG_DYNAMIC 1
#else
# define LONG_DYNAMIC 0
#endif
#if LONG_DYNAMIC
# include <exception>
# if defined(_MSC_VER)
#  include <intrin.h>
# else
#  include <cpuid.h>
# endif
# include <xmmintrin.h>
# if defined(WIN32)
#  include <windows.h>
# endif
# if (C_HAVE_MPROTECT)
#  include <sys/mman.h>
#  include <limits.h>
#  ifndef PAGESIZE
#   define PAGESIZE 4096
#  endif
# endif
#endif

#include "dosbox.h"
#include "callback.h"
#include "cpu.h"
#include "cpu_state.h"
#if C_DEBUG
#include "debug.h"
#endif
#include "fpu.h"
#include "inout.h"
#include "lazyflags.h"
#include "logging.h"
#include "mem.h"
#include "mmx.h"
#include "paging.h"
#include "pic.h"
#include "apic.h"
#include "regs.h"

#if C_FPU

#define CPU_CORE CPU_ARCHTYPE_386
#define SUPPORT_SSE_ONLY
#include "core_normal/support.h"

#ifndef CORE_NOINLINE	/* also in core_normal/seglimit.h, which this core does not use */
# if defined(__GNUC__)
#  define CORE_NOINLINE __attribute__((noinline))
# elif defined(_MSC_VER)
#  define CORE_NOINLINE __declspec(noinline)
# else
#  define CORE_NOINLINE
# endif
#endif

#if C_DEBUG
extern bool mustCompleteInstruction;	/* the debugger steps: a string instruction runs to its end */
#else
# define mustCompleteInstruction (0)
#endif
extern bool cpu_triple_fault_reset;
extern bool ignore_opcode_63;
extern bool enable_syscall;
extern uint16_t cpu_sep_cs;
extern uint8_t lastint;
void On_Software_CPU_Reset();
int64_t CPU_RDTSC();
void CPU_FXSAVE(PhysPt eaa);
void CPU_FXRSTOR(PhysPt eaa);
void CPU_Core_Dyn_X86_Cache_Reset(void);
void CPU_Core_Dynrec_Cache_Reset(void);
Bits HLT_Decode(void);
bool CPU_IsHLTed(void);
#if C_KVM
Bits CPU_Core_KVM_Run(void);
#endif

namespace {

enum { RAX = 0,RCX,RDX,RBX,RSP,RBP,RSI,RDI };

const uint32_t FLAGS_ARITH = FLAG_CF|FLAG_PF|FLAG_AF|FLAG_ZF|FLAG_SF|FLAG_OF;
const uint64_t EFER_SCE = 1;
const uint8_t NO_SEG = 0xFF;

struct LongFault {
	uint8_t		vector;
	uint32_t	error;
};
[[noreturn]] CORE_NOINLINE void Fault(const uint8_t vector,const uint32_t error=0) {
	throw LongFault{vector,error};
}

struct TLBEntry {
	uint64_t	tag;		/* linear page (52 bits), generation (12 bits) */
	uint8_t*	host;		/* of the page, NULL: a device, or a page with a data breakpoint */
	uint64_t	phys;		/* of the page */
};
struct TLBFast {			/* only for pages of memory: the host address is add plus the linear address */
	uint64_t	tag;
	uintptr_t	add;
};
enum { TLB_READ = 0,TLB_WRITE,TLB_EXEC };
const unsigned int TLB_ENTRIES = 1024;

struct {
	TLBFast		fast[2][3][TLB_ENTRIES];	/* [user][TLB_*] */
	TLBEntry	tlb[2][3][TLB_ENTRIES];
	uint64_t	gen = 0;		/* in bits 52 to 63, never 0: an empty entry has 0 */
	uint64_t	large[64];		/* a hash of the 2 MB pages that are in it */
	bool		handler_added = false;
} tlb;

struct {
	/* the instruction bytes: directly in the page, or in buf at the end of a page and for devices */
	const uint8_t	*start,*p,*end;
	uint64_t	fetch;			/* linear address of the instruction */
	uint8_t		buf[32];
	bool		buffered;

	/* mode of the CPU, from the segments */
	unsigned int	cpl;
	bool		user;			/* CPL 3 */
	bool		l64;			/* 64-bit code */
	uint8_t		sp_size;
	uint64_t	base[6];		/* 64-bit code: segment bases */
	bool		flat[6][2];		/* compatibility mode: no limit or type to check for [write] */
	bool		flat32;			/* 32-bit code, and CS, DS, ES and SS are all of the 4 GB: it can be translated */
	int64_t		last[6];		/* there: the last byte that needs no check, or -1 */

	/* the instruction */
	uint64_t	ip;			/* its RIP */
	struct Prefixes {
		uint8_t		rex,os,as;	/* REX prefix (0: none), operand and address size in bytes */
		uint8_t		seg;		/* segment prefix, or NO_SEG */
		uint8_t		rep;		/* F2h, F3h or 0 */
		bool		p66,lock;
		uint8_t		padding;
	} pre,no_prefix;			/* 8 bytes: set together. no_prefix goes with the code segment */
	uint8_t		modrm,mod,reg,rm;	/* reg and rm with the bits of REX */
	uint8_t		ea_seg;
	uint64_t	ea;			/* offset */

	/* lazy flags: bit 63 of carry is CF, bit 62 the carry into the sign bit */
	bool		lazy;
	uint64_t	res,carry,aux;

	bool		shadow;			/* no interrupt before the next instruction is done (STI, MOV SS) */
	bool		slow;			/* TF, RF or breakpoints: see SlowStep() */
	bool		watch;			/* data breakpoints */
	bool		no_trap;		/* INT and the like: no single step trap after it */
	uint32_t	dr_hit;
#if C_DEBUG
	bool		debugger;		/* the debugger has breakpoints or writes a log */
	bool		debug_stop;		/* one of its breakpoints is here */
#endif
	bool		new_state;		/* cpu_long is not from this core */
	bool		new_core;		/* another one ran before */
	uint64_t	cr3_low;		/* what paging.cr3 has been set from */
	XMM_Reg		xmm8[8];		/* XMM8-XMM15 while the core runs */
	CPU_Decoder	*outer;			/* the core that the settings select */
} m;

#if LONG_DYNAMIC
/* the translated code and what calls it, see core_long/dyn.h */
struct {
	uint32_t	gen;			/* bits 0 to 4: DynMode(), the others count up when dyn_jump[] is not valid any more */
	uint8_t		of;			/* OF while translated code runs */
	bool		changed;		/* blocks were discarded */
	bool		fault;			/* LongFault */
	uint8_t		fault_vector;
	uint32_t	fault_error;
	uint32_t	host_mxcsr;
	uint8_t		x87;			/* the host's x87 has the control word of the guest, see Translator::X87State */
	uint16_t	host_cw;
	uint8_t		environment[28];	/* for FNSTENV and FLDENV */
	uint8_t		*pointer;		/* where the operand is, from DynSlow() */
	uint64_t	temp;
	uint64_t	link;			/* the DynLink that the block was left by */
	uint64_t	code;			/* the start of the cache */
	struct DynBlock *block;			/* that DynFind() found */
	std::exception_ptr other;		/* any other exception */
} dyn;
void DynForgetJumps();
void DynMapChanged(MEM_MapChangeKind kind,Bitu page,Bitu pages);
void DynReset();
#else
inline void DynForgetJumps() { }
inline void DynMapChanged(MEM_MapChangeKind,Bitu,Bitu) { }
inline void DynReset() { }
#endif

inline uint64_t *R() { return cpu_long.reg; }

template <typename T> struct SignedOf;
template <> struct SignedOf<uint8_t>  { typedef int8_t t; };
template <> struct SignedOf<uint16_t> { typedef int16_t t; };
template <> struct SignedOf<uint32_t> { typedef int32_t t; };
template <> struct SignedOf<uint64_t> { typedef int64_t t; };
template <typename T> inline unsigned int Bits_() { return (unsigned int)sizeof(T) * 8u; }
#if defined(_MSC_VER) && defined(_M_IX86)
/* Visual Studio 2019 (v142) for 32-bit x86 uses the upper half of a conversion like the one below for the same value
 * without the sign as well: SetReg(uint32_t) then writes FFFFFFFFh to the upper half of the register */
template <typename T> inline uint64_t Sext(const T v) {
	const uint64_t sign = (uint64_t)1u << (Bits_<T>() - 1u);
	return ((uint64_t)v ^ sign) - sign;
}
#else
template <typename T> inline uint64_t Sext(const T v) { return (uint64_t)(int64_t)(typename SignedOf<T>::t)v; }
#endif

template <typename T> inline T HostRead(const uint8_t *p);
template <> inline uint8_t  HostRead<uint8_t>(const uint8_t *p)  { return *p; }
template <> inline uint16_t HostRead<uint16_t>(const uint8_t *p) { return host_readw(p); }
template <> inline uint32_t HostRead<uint32_t>(const uint8_t *p) { return host_readd(p); }
template <> inline uint64_t HostRead<uint64_t>(const uint8_t *p) { return host_readq(p); }
inline void HostWrite(uint8_t *p,const uint8_t v)  { *p = v; }
inline void HostWrite(uint8_t *p,const uint16_t v) { host_writew(p,v); }
inline void HostWrite(uint8_t *p,const uint32_t v) { host_writed(p,v); }
inline void HostWrite(uint8_t *p,const uint64_t v) { host_writeq(p,v); }

/************************************************************************ flags */

template <typename T> inline void SetLazy(const T r,const T carry,const uint64_t aux) {
	m.res = Sext<T>(r);
	m.carry = (uint64_t)carry << (64u - Bits_<T>());
	m.aux = aux;
	m.lazy = true;
}
/* CF and OF as given, ZF, SF and PF of the result, no AF */
template <typename T> inline void SetResult(const T r,const bool cf,const bool of) {
	m.res = Sext<T>(r);
	m.carry = ((uint64_t)cf << 63u) | ((uint64_t)(cf != of) << 62u);
	m.aux = 0;
	m.lazy = true;
}
inline bool LazyPF() { return (parity_lookup[(uint8_t)m.res] & FLAG_PF) != 0; }
inline bool GetCF() { return m.lazy ? (m.carry >> 63u) != 0 : (cpu_long.rflags & FLAG_CF) != 0; }
inline bool GetZF() { return m.lazy ? m.res == 0 : (cpu_long.rflags & FLAG_ZF) != 0; }
inline bool GetSF() { return m.lazy ? (m.res >> 63u) != 0 : (cpu_long.rflags & FLAG_SF) != 0; }
inline bool GetOF() { return m.lazy ? (((m.carry >> 63u) ^ (m.carry >> 62u)) & 1u) != 0 : (cpu_long.rflags & FLAG_OF) != 0; }
inline bool GetPF() { return m.lazy ? LazyPF() : (cpu_long.rflags & FLAG_PF) != 0; }

uint64_t Flags() {
	if (m.lazy) {
		uint32_t f = 0;
		if (GetCF()) f |= FLAG_CF;
		if (GetPF()) f |= FLAG_PF;
		if (m.aux & 0x10u) f |= FLAG_AF;
		if (GetZF()) f |= FLAG_ZF;
		if (GetSF()) f |= FLAG_SF;
		if (GetOF()) f |= FLAG_OF;
		cpu_long.rflags = (cpu_long.rflags & ~(uint64_t)FLAGS_ARITH) | f;
		m.lazy = false;
	}
	return cpu_long.rflags;
}
/* change only these */
inline void SetFlagBits(const uint32_t mask,const uint32_t value) {
	Flags();
	cpu_long.rflags = (cpu_long.rflags & ~(uint64_t)mask) | value;
}
inline void SetCFOF(const bool cf,const bool of) {
	SetFlagBits(FLAG_CF|FLAG_OF,(cf ? (uint32_t)FLAG_CF : 0u) | (of ? (uint32_t)FLAG_OF : 0u));
}

inline void UpdateSlow() {
	m.slow = (cpu_long.rflags & (FLAG_TF|FLAG_RF)) != 0 || (cpu.drx[7] & 0xFFu) != 0;
}
/* all flags, also the ones of the system. The PIC looks at reg_flags */
void SetFlags(const uint64_t f) {
	m.lazy = false;
	cpu_long.rflags = (f & 0x3F7FD5u) | 2u;
	reg_flags = (Bitu)(uint32_t)cpu_long.rflags;
	UpdateSlow();
}

bool Condition(const unsigned int n) {
	bool r;
	switch (n >> 1u) {
		case 0: r = GetOF(); break;
		case 1: r = GetCF(); break;
		case 2: r = GetZF(); break;
		case 3: r = GetCF() || GetZF(); break;
		case 4: r = GetSF(); break;
		case 5: r = GetPF(); break;
		case 6: r = GetSF() != GetOF(); break;
		default: r = GetZF() || GetSF() != GetOF(); break;
	}
	return r != ((n & 1u) != 0);
}

/************************************************************************ memory */

inline bool Canonical(const uint64_t a) { return (uint64_t)((int64_t)(a << 16u) >> 16u) == a; }

void FlushTLB() {
	tlb.gen += (uint64_t)1u << 52u;
	if (tlb.gen == 0) { /* all generations used: the old entries have to go */
		memset(tlb.tlb,0,sizeof(tlb.tlb));
		memset(tlb.fast,0,sizeof(tlb.fast));
		tlb.gen = (uint64_t)1u << 52u;
	}
	memset(tlb.large,0,sizeof(tlb.large));
	DynForgetJumps();
}
void MapChanged(MEM_MapChangeKind kind,Bitu page,Bitu pages) {
	FlushTLB();
	DynMapChanged(kind,page,pages);
}

inline unsigned int LargeHash(const uint64_t la) { return (unsigned int)((la >> 21u) ^ (la >> 33u)) & 0xFFFu; }

void InvalidatePage(const uint64_t la) {
	DynForgetJumps();
	const unsigned int h = LargeHash(la);
	const bool large = (tlb.large[h >> 6u] >> (h & 63u)) & 1u;
	const uint64_t tag = (la >> 12u) | tlb.gen;
	const unsigned int first = large ? 0u : (unsigned int)(la >> 12u) & (TLB_ENTRIES - 1u);
	for (unsigned int user=0;user < 2;user++) for (unsigned int kind=0;kind < 3;kind++) {
		unsigned int i = first;
		do {
			TLBEntry &e = tlb.tlb[user][kind][i];
			if (large ? (e.tag >> 9u) == (tag >> 9u) : e.tag == tag) e.tag = tlb.fast[user][kind][i].tag = 0;
		} while (large && ++i < TLB_ENTRIES);
	}
}

[[noreturn]] void PageFault(const uint64_t la,const uint32_t error) {
	cpu_long.cr2 = la;
	paging.cr2 = (uint32_t)la;
	Fault(EXCEPTION_PF,error);
}

/* The page of an address, by walking the page tables, into the TLB. seg only selects between #SS and #GP */
CORE_NOINLINE TLBEntry &Walk(const uint64_t la,const int kind,const bool user,const uint8_t seg) {
	if (!Canonical(la)) Fault(seg == ss ? EXCEPTION_SS : EXCEPTION_GP);

	const uint32_t error = (kind == TLB_WRITE ? 2u : 0u) | (user ? 4u : 0u) | (kind == TLB_EXEC && do_nxe ? 0x10u : 0u);
	const uint64_t addr_mask = 0xFFFFFFF000ull;	/* 40 bits */
	uint64_t entry = cpu_long.cr3,right = 6,nx = 0,offset;
	unsigned int shift = 39;
	bool large = false;

	for (;;shift -= 9u) {
		const uint64_t at = (entry & addr_mask) + ((la >> shift) & 0x1FFu) * 8u;
		entry = PAGING_ReadEntry64(at);
		if (!(entry & 1u)) PageFault(la,error);
		uint64_t reserved = 0x000FFF0000000000ull;
		if (!do_nxe) reserved |= (uint64_t)1u << 63u;
		if (shift >= 30u) reserved |= 0x80u;		/* no 1 GB pages */
		large = shift == 21u && (entry & 0x80u);
		if (large) reserved |= 0x1FE000u;
		if (entry & reserved) PageFault(la,error | 9u);
		right &= entry;
		nx |= entry >> 63u;
		if (shift == 12u || large) {
			if ((user && !(right & 4u)) || (kind == TLB_WRITE && !(right & 2u) && (user || (cpu_long.cr0 & CR0_WRITEPROTECT))) ||
				(kind == TLB_EXEC && nx)) PageFault(la,error | 1u);
			const uint32_t set = kind == TLB_WRITE ? 0x60u : 0x20u;
			if ((entry & set) != set) PAGING_WriteEntry(at,(uint32_t)entry | set);
			offset = ((uint64_t)1u << shift) - 1u;
			break;
		}
		if (!(entry & 0x20u)) PAGING_WriteEntry(at,(uint32_t)entry | 0x20u);
	}

	TLBEntry &e = tlb.tlb[user][kind][(la >> 12u) & (TLB_ENTRIES - 1u)];
	e.phys = ((entry & addr_mask & ~offset) | (la & offset)) & ~(uint64_t)0xFFFu;
	const MEM_PageInfo info = MEM_ClassifyPage((Bitu)(e.phys >> 12u));
	e.host = (info.kind == MEM_PAGE_RAM || (info.kind == MEM_PAGE_READONLY && kind != TLB_WRITE)) ? info.host : NULL;
	if (m.watch && kind != TLB_EXEC) {
		for (unsigned int i=0;i < 4;i++)
			if (((cpu.drx[7] >> (i * 2u)) & 3u) && ((cpu.drx[7] >> (16u + i * 4u)) & 1u) && (cpu_long.dr[i] >> 12u) == (la >> 12u)) e.host = NULL;
	}
	if (large) {
		const unsigned int h = LargeHash(la);
		tlb.large[h >> 6u] |= (uint64_t)1u << (h & 63u);
	}
	e.tag = (la >> 12u) | tlb.gen;
	TLBFast &f = tlb.fast[user][kind][(la >> 12u) & (TLB_ENTRIES - 1u)];
	f.tag = e.host ? e.tag : 0;
	f.add = (uintptr_t)e.host - (uintptr_t)(la & ~(uint64_t)0xFFFu);
	return e;
}

/* the host address if all of the bytes are in one page of memory that is in the TLB, or NULL */
inline uint8_t *FastPointer(const uint64_t la,const unsigned int size,const int kind,const bool user) {
	const TLBFast &f = tlb.fast[user][kind][(la >> 12u) & (TLB_ENTRIES - 1u)];
	if (GCC_LIKELY(f.tag == (((la + size - 1u) >> 12u) | tlb.gen))) return (uint8_t*)(f.add + (uintptr_t)la);
	return NULL;
}
inline TLBEntry &Lookup(const uint64_t la,const int kind,const bool user,const uint8_t seg) {
	TLBEntry &e = tlb.tlb[user][kind][(la >> 12u) & (TLB_ENTRIES - 1u)];
	if (GCC_LIKELY(e.tag == ((la >> 12u) | tlb.gen))) return e;
	return Walk(la,kind,user,seg);
}

void WatchHit(const uint64_t la,const unsigned int size,const bool write,const unsigned int io=0) {
	static const uint8_t lens[4] = { 1,2,8,4 };
	for (unsigned int i=0;i < 4;i++) {
		const unsigned int rw = (cpu.drx[7] >> (16u + i * 4u)) & 3u,len = lens[(cpu.drx[7] >> (18u + i * 4u)) & 3u];
		const uint64_t a = cpu_long.dr[i] & ~(uint64_t)(len - 1u);
		if (((cpu.drx[7] >> (i * 2u)) & 3u) && (io ? rw == io : (rw == 3 || (rw == 1 && write))) && la < a + len && la + size > a) m.dr_hit |= 1u << i;
	}
}

inline uint8_t  PhysRead(const uint64_t pa,uint8_t)  { return physdev_readb(pa); }
inline uint16_t PhysRead(const uint64_t pa,uint16_t) { return physdev_readw(pa); }
inline uint32_t PhysRead(const uint64_t pa,uint32_t) { return physdev_readd(pa); }
inline uint64_t PhysRead(const uint64_t pa,uint64_t) {
	const uint32_t low = physdev_readd(pa);
	return low | ((uint64_t)physdev_readd(pa + 4u) << 32u);
}
inline void PhysWrite(const uint64_t pa,const uint8_t v)  { physdev_writeb(pa,v); }
inline void PhysWrite(const uint64_t pa,const uint16_t v) { physdev_writew(pa,v); }
inline void PhysWrite(const uint64_t pa,const uint32_t v) { physdev_writed(pa,v); }
inline void PhysWrite(const uint64_t pa,const uint64_t v) { physdev_writed(pa,(uint32_t)v); physdev_writed(pa + 4u,(uint32_t)(v >> 32u)); }

/* linear address */
template <typename T> T ReadLinear(const uint64_t la,const bool user,const uint8_t seg);
template <typename T> CORE_NOINLINE T ReadSlow(const uint64_t la,const bool user,const uint8_t seg) {
	const unsigned int offset = (unsigned int)la & 0xFFFu;
	if (offset > 0x1000u - sizeof(T)) {
		uint64_t v = 0;
		Lookup(la,TLB_READ,user,seg);			/* the first page faults first */
		Lookup(la + sizeof(T) - 1u,TLB_READ,user,seg);
		for (unsigned int i=0;i < sizeof(T);i++) v |= (uint64_t)ReadLinear<uint8_t>(la + i,user,seg) << (i * 8u);
		return (T)v;
	}
	const TLBEntry e = Lookup(la,TLB_READ,user,seg);
	if (e.host) return HostRead<T>(e.host + offset);
	if (m.watch) WatchHit(la,sizeof(T),false);
	return PhysRead(e.phys + offset,T());
}
template <typename T> inline T ReadLinear(const uint64_t la,const bool user,const uint8_t seg) {
	const uint8_t * const p = FastPointer(la,sizeof(T),TLB_READ,user);
	if (GCC_LIKELY(p != NULL)) return HostRead<T>(p);
	return ReadSlow<T>(la,user,seg);
}

/* the fault that a write would cause */
void CheckWrite(const uint64_t la,const unsigned int size,const bool user,const uint8_t seg) {
	Lookup(la,TLB_WRITE,user,seg);
	if ((((unsigned int)la & 0xFFFu) + size) > 0x1000u) Lookup(la + size - 1u,TLB_WRITE,user,seg);
}

template <typename T> void WriteLinear(const uint64_t la,const T v,const bool user,const uint8_t seg);
template <typename T> CORE_NOINLINE void WriteSlow(const uint64_t la,const T v,const bool user,const uint8_t seg) {
	const unsigned int offset = (unsigned int)la & 0xFFFu;
	if (offset > 0x1000u - sizeof(T)) {
		CheckWrite(la,sizeof(T),user,seg);
		for (unsigned int i=0;i < sizeof(T);i++) WriteLinear<uint8_t>(la + i,(uint8_t)((uint64_t)v >> (i * 8u)),user,seg);
		return;
	}
	const TLBEntry e = Lookup(la,TLB_WRITE,user,seg);
	if (e.host) { HostWrite(e.host + offset,v); return; }
	if (m.watch) WatchHit(la,sizeof(T),true);
	PhysWrite(e.phys + offset,v);
}
template <typename T> inline void WriteLinear(const uint64_t la,const T v,const bool user,const uint8_t seg) {
	uint8_t * const p = FastPointer(la,sizeof(T),TLB_WRITE,user);
	if (GCC_LIKELY(p != NULL)) HostWrite(p,v);
	else WriteSlow<T>(la,v,user,seg);
}

/* descriptor tables, TSS: with the rights of ring 0 */
template <typename T> inline T ReadSystem(const uint64_t la) { return ReadLinear<T>(la,false,ds); }

/* segment and offset to linear address: in 64-bit code only FS and GS have a base, and nothing has a limit */
CORE_NOINLINE uint64_t LinearCheck(const uint8_t seg,const uint64_t off,const unsigned int size,const bool write) {
	const CPU_LongSegment &s = cpu_long.seg[seg];
	const uint8_t vector = seg == ss ? EXCEPTION_SS : EXCEPTION_GP;
	const uint32_t o = (uint32_t)off;
	const uint64_t last = (uint64_t)o + size - 1u;
	if (s.unusable || !s.present) Fault(vector);
	if (s.type & 8u) { if (write || !(s.type & 2u)) Fault(EXCEPTION_GP); }
	else if (write && !(s.type & 2u)) Fault(EXCEPTION_GP);
	if ((s.type & 0xCu) == 4u) { if (o <= s.limit || last > (s.db ? 0xFFFFFFFFu : 0xFFFFu)) Fault(vector); }
	else if (last > s.limit) Fault(vector);
	return (uint32_t)(s.base + o);
}
inline uint64_t Linear(const uint8_t seg,const uint64_t off,const unsigned int size,const bool write) {
	if (GCC_LIKELY(m.l64)) return m.base[seg] + off;
	if (GCC_LIKELY(m.flat[seg][write] && (uint32_t)off <= 0xFFFFFFF0u)) return (uint32_t)(cpu_long.seg[seg].base + off);
	return LinearCheck(seg,off,size,write);
}
template <typename T> inline T Read(const uint8_t seg,const uint64_t off) {
	return ReadLinear<T>(Linear(seg,off,sizeof(T),false),m.user,seg);
}
template <typename T> inline void Write(const uint8_t seg,const uint64_t off,const T v) {
	WriteLinear<T>(Linear(seg,off,sizeof(T),true),v,m.user,seg);
}

/************************************************************************ instruction bytes */

/* the next bytes of an instruction that goes into the next page */
CORE_NOINLINE void FetchMore() {
	const unsigned int have = (unsigned int)(m.end - m.start);
	if (have >= 15u) Fault(EXCEPTION_GP); /* longer than an instruction can be */
	uint64_t la = m.fetch + have;
	if (!m.l64) la = (uint32_t)la;
	const TLBEntry e = Lookup(la,TLB_EXEC,m.user,cs);
	const unsigned int offset = (unsigned int)la & 0xFFFu,more = (std::min)(15u - have,0x1000u - offset);
	for (unsigned int i=0;i < more;i++) m.buf[have + i] = e.host ? e.host[offset + i] : physdev_readb(e.phys + offset + i);
	m.end = m.start + have + more;
}

inline void FetchStart() {
	m.ip = cpu_long.rip;
	if (GCC_LIKELY(m.l64)) m.fetch = m.ip;
	else {
		if ((uint32_t)m.ip > cpu_long.seg[cs].limit) Fault(EXCEPTION_GP);
		m.fetch = (uint32_t)(cpu_long.seg[cs].base + m.ip);
	}
	const uint8_t * const p = FastPointer(m.fetch,15,TLB_EXEC,m.user);
	if (GCC_LIKELY(p != NULL)) {
		m.start = m.p = p;
		m.end = p + 15;
	}
	else {
		m.start = m.p = m.end = m.buf;
		FetchMore();
	}
}

inline uint8_t Fetchb() {
	if (GCC_UNLIKELY(m.p == m.end)) FetchMore();
	return *m.p++;
}
template <typename T> inline T Fetch() {
	if (GCC_LIKELY((size_t)(m.end - m.p) >= sizeof(T))) {
		const T v = HostRead<T>(m.p);
		m.p += sizeof(T);
		return v;
	}
	uint64_t v = 0;
	for (unsigned int i=0;i < sizeof(T);i++) v |= (uint64_t)Fetchb() << (i * 8u);
	return (T)v;
}
/* an immediate operand, at most 32 bits in the instruction */
template <typename T> inline T FetchImm() { return Fetch<T>(); }
template <> inline uint64_t FetchImm<uint64_t>() { return Sext<uint32_t>(Fetch<uint32_t>()); }
inline uint64_t FetchSigned8() { return Sext<uint8_t>(Fetchb()); }

inline uint64_t NextIP() {
	const uint64_t ip = m.ip + (uint64_t)(m.p - m.start);
	return m.l64 ? ip : (uint32_t)ip;
}

/************************************************************************ operands */

template <typename T> inline T Reg(const unsigned int i) { return (T)R()[i]; }
template <> inline uint8_t Reg<uint8_t>(const unsigned int i) {
	if (i >= 4u && i < 8u && !m.pre.rex) return (uint8_t)(R()[i - 4u] >> 8u); /* AH, CH, DH, BH */
	return (uint8_t)R()[i];
}
inline void SetReg(const unsigned int i,const uint64_t v) { R()[i] = v; }
inline void SetReg(const unsigned int i,const uint32_t v) { R()[i] = v; }
inline void SetReg(const unsigned int i,const uint16_t v) { R()[i] = (R()[i] & ~(uint64_t)0xFFFFu) | v; }
inline void SetReg(const unsigned int i,const uint8_t v) {
	if (i >= 4u && i < 8u && !m.pre.rex) R()[i - 4u] = (R()[i - 4u] & ~(uint64_t)0xFF00u) | ((uint64_t)v << 8u);
	else R()[i] = (R()[i] & ~(uint64_t)0xFFu) | v;
}
/* RAX, RCX, RDX and the others in instructions that have no ModR/M byte: with the size as a type */
template <typename T> inline T Acc() { return (T)R()[RAX]; }

/* imm: how many bytes of the instruction follow the address, for RIP-relative ones */
CORE_NOINLINE void DecodeEA16();
inline uint8_t TakeByte(const uint8_t *&p) { return *p++; }
inline uint64_t TakeSigned32(const uint8_t *&p) { p += 4; return Sext<uint32_t>(host_readd(p - 4)); }
void DecodeModRM(const unsigned int imm) {
	while (GCC_UNLIKELY(m.end - m.p < 6)) { /* the longest: ModR/M, SIB, 32 bits */
		if (m.end - m.start >= 15) { /* the end of what an instruction can have: only as much as there is */
			const unsigned int left = (unsigned int)(m.end - m.p);
			const uint8_t rm = left ? m.p[0] : 0,sib = left > 1 ? m.p[1] : 0;
			unsigned int need = 1;
			if ((rm >> 6u) != 3 && m.pre.as != 2) {
				if ((rm & 7u) == 4) need++;
				if ((rm >> 6u) == 1) need++;
				else if ((rm >> 6u) == 2 || (rm & 7u) == 5 || ((rm & 7u) == 4 && (sib & 7u) == 5)) need += 4;
			}
			if (need > left) Fault(EXCEPTION_GP);
			break;
		}
		const unsigned int have = (unsigned int)(m.end - m.p);
		if (have != 0) { /* do not read the next page if it is not needed */
			const uint8_t rm = m.p[0];
			unsigned int need = 1;
			if ((rm >> 6u) != 3) {
				if (m.pre.as == 2) need = (rm >> 6u) == 1 ? 2 : ((rm >> 6u) == 2 || (rm & 7u) == 6) ? 3 : 1;
				else {
					if ((rm & 7u) == 4) need++;
					if (have < need) { FetchMore(); continue; }
					if ((rm >> 6u) == 1) need++;
					else if ((rm >> 6u) == 2 || (rm & 7u) == 5 || ((rm & 7u) == 4 && (m.p[1] & 7u) == 5)) need += 4;
				}
			}
			if (have >= need) break;
		}
		FetchMore();
	}
	const uint8_t *p = m.p;
	const uint8_t rex = m.pre.rex;
	m.modrm = TakeByte(p);
	m.mod = m.modrm >> 6u;
	m.reg = (uint8_t)(((m.modrm >> 3u) & 7u) | ((rex & 4u) << 1u));
	m.rm = (uint8_t)((m.modrm & 7u) | ((rex & 1u) << 3u));
	if (m.mod == 3) { m.p = p; return; }
	if (GCC_UNLIKELY(m.pre.as == 2)) { m.p = p; DecodeEA16(); return; }

	uint8_t seg = ds;
	uint64_t a;
	const unsigned int low = m.modrm & 7u;
	if (low == 4) {
		const uint8_t sib = TakeByte(p);
		const unsigned int index = ((sib >> 3u) & 7u) | ((rex & 2u) << 2u);
		if ((sib & 7u) == 5u && m.mod == 0) a = TakeSigned32(p);
		else {
			const unsigned int base = (sib & 7u) | ((rex & 1u) << 3u);
			a = R()[base];
			if (base == RSP || base == RBP) seg = ss;
		}
		if (index != 4) a += R()[index] << (sib >> 6u);
	}
	else if (low == 5 && m.mod == 0) {
		a = TakeSigned32(p);
		if (m.l64) a += m.ip + (uint64_t)(p - m.start) + imm;
	}
	else {
		a = R()[m.rm];
		if (m.rm == RBP) seg = ss;
	}
	if (m.mod == 1) a += Sext<uint8_t>(TakeByte(p));
	else if (m.mod == 2) a += TakeSigned32(p);
	m.p = p;
	m.ea = m.pre.as == 8 ? a : (uint32_t)a;
	m.ea_seg = m.pre.seg != NO_SEG ? m.pre.seg : seg;
}
void DecodeEA16() {
	static const uint8_t regs[8][2] = { {RBX,RSI},{RBX,RDI},{RBP,RSI},{RBP,RDI},{RSI,0xFF},{RDI,0xFF},{RBP,0xFF},{RBX,0xFF} };
	const unsigned int low = m.modrm & 7u;
	uint8_t seg = ds;
	uint64_t a = 0;
	if (low == 6 && m.mod == 0) a = Fetch<uint16_t>();
	else {
		a = R()[regs[low][0]];
		if (regs[low][1] != 0xFF) a += R()[regs[low][1]];
		if (regs[low][0] == RBP) seg = ss;
	}
	if (m.mod == 1) a += FetchSigned8();
	else if (m.mod == 2) a += Fetch<uint16_t>();
	m.ea = (uint16_t)a;
	m.ea_seg = m.pre.seg != NO_SEG ? m.pre.seg : seg;
}
/* no memory operand, or none but that */
inline void NeedMemory() { if (m.mod == 3) Fault(EXCEPTION_UD); }

template <typename T> inline T ReadRM() { return m.mod == 3 ? Reg<T>(m.rm) : Read<T>(m.ea_seg,m.ea); }
template <typename T> inline void WriteRM(const T v) {
	if (m.mod == 3) SetReg(m.rm,v);
	else Write<T>(m.ea_seg,m.ea,v);
}
/* read, change and write. The write is checked first, so that f can set the flags */
template <typename T,typename F> inline void ModifyRM(F f) {
	if (m.mod == 3) { SetReg(m.rm,(T)f(Reg<T>(m.rm))); return; }
	const uint64_t la = Linear(m.ea_seg,m.ea,sizeof(T),true);
	uint8_t * const p = FastPointer(la,sizeof(T),TLB_WRITE,m.user);
	if (GCC_LIKELY(p != NULL)) {
		HostWrite(p,(T)f(HostRead<T>(p)));
		return;
	}
	CheckWrite(la,sizeof(T),m.user,m.ea_seg);
	const T v = ReadLinear<T>(la,m.user,m.ea_seg);
	WriteLinear<T>(la,(T)f(v),m.user,m.ea_seg);
}

/* run the code with T as the type of the operand size */
#define WITH_SIZE(size,...) do { switch (size) { \
	case 1: { typedef uint8_t T; __VA_ARGS__; } break; \
	case 2: { typedef uint16_t T; __VA_ARGS__; } break; \
	case 4: { typedef uint32_t T; __VA_ARGS__; } break; \
	default: { typedef uint64_t T; __VA_ARGS__; } break; } } while (0)
/* the same without bytes */
#define WITH_OS(...) do { \
	if (m.pre.os == 4) { typedef uint32_t T; __VA_ARGS__; } \
	else if (GCC_LIKELY(m.pre.os == 8)) { typedef uint64_t T; __VA_ARGS__; } \
	else { typedef uint16_t T; __VA_ARGS__; } } while (0)

/************************************************************************ stack */

inline uint64_t SizeMask(const unsigned int size) { return size == 8u ? ~(uint64_t)0u : size == 4u ? 0xFFFFFFFFu : 0xFFFFu; }
inline uint64_t StackOffset(const uint64_t a) { return a & SizeMask(m.sp_size); }
inline void SetSP(const uint64_t v) {
	if (GCC_LIKELY(m.sp_size == 8)) R()[RSP] = v;
	else if (m.sp_size == 4) R()[RSP] = (uint32_t)v;
	else SetReg(RSP,(uint16_t)v);
}
template <typename T> inline void Push(const T v) {
	const uint64_t sp = StackOffset(R()[RSP] - sizeof(T));
	Write<T>(ss,sp,v);
	SetSP(sp);
}
template <typename T> inline T Top(const unsigned int offset=0) { return Read<T>(ss,StackOffset(R()[RSP] + offset)); }
template <typename T> inline T Pop() {
	const T v = Top<T>();
	SetSP(R()[RSP] + sizeof(T));
	return v;
}
/* the size of PUSH, POP, CALL and RET: 64-bit code has 64-bit ones without REX.W, and no 32-bit ones */
inline void StackSize() { if (m.l64 && m.pre.os == 4) m.pre.os = 8; }

void JumpTo(const uint64_t ip) {
	if (m.l64) { if (GCC_UNLIKELY(!Canonical(ip))) Fault(EXCEPTION_GP); }
	else if (GCC_UNLIKELY((uint32_t)ip > cpu_long.seg[cs].limit)) Fault(EXCEPTION_GP);
}
/* the near branches. With a 66h prefix AMD's CPUs cut RIP to 16 bits in 64-bit code too */
inline uint64_t BranchTarget(const uint64_t offset) {
	const uint64_t ip = (NextIP() + offset) & SizeMask(m.pre.os);
	JumpTo(ip);
	return ip;
}
inline uint64_t FetchBranch() { return m.pre.os == 2 ? Sext<uint16_t>(Fetch<uint16_t>()) : Sext<uint32_t>(Fetch<uint32_t>()); }

/************************************************************************ segments */

/* after a change of a segment register or the CPL */
void UpdateMode() {
	const CPU_LongSegment &c = cpu_long.seg[cs];
	m.l64 = c.l != 0;
	memset(&m.no_prefix,0,sizeof(m.no_prefix));
	m.no_prefix.os = (m.l64 || c.db) ? 4 : 2;
	m.no_prefix.as = m.l64 ? 8 : c.db ? 4 : 2;
	m.no_prefix.seg = NO_SEG;
	m.sp_size = m.l64 ? 8 : cpu_long.seg[ss].db ? 4 : 2;
	m.user = m.cpl == 3;
	for (unsigned int i=0;i < 6;i++) {
		const CPU_LongSegment &s = cpu_long.seg[i];
		m.base[i] = (i == fs || i == gs) ? s.base : 0;
		const bool ok = !s.unusable && s.present && s.limit == 0xFFFFFFFFu && (s.type & 0xCu) != 4u;
		m.flat[i][0] = ok && (!(s.type & 8u) || (s.type & 2u));
		m.flat[i][1] = ok && !(s.type & 8u) && (s.type & 2u);
		m.last[i] = (!s.unusable && s.present && (s.type & 0xEu) == 2u) ? (int64_t)s.limit : -1; /* data, writable */
	}
	const auto all = [](const unsigned int i,const bool write) { return m.flat[i][write] && cpu_long.seg[i].base == 0; };
	m.flat32 = !m.l64 && c.db && cpu_long.seg[ss].db && all(cs,false) && all(ds,true) && all(es,true) && all(ss,true);
}
void SetCPL(const unsigned int cpl) {
	m.cpl = cpl;
	cpu_long.seg[ss].dpl = (uint8_t)cpl; /* where KVM has it on AMD's CPUs */
	cpu.cpl = cpl;
}

/* the 8 bytes of a descriptor, and where they are. #GP(selector) (or another vector) beyond the limit of the table */
uint64_t ReadDescriptor(const uint16_t sel,uint64_t &at,const uint8_t vector=EXCEPTION_GP,const uint32_t ext=0,const unsigned int size=8) {
	const uint32_t offset = sel & 0xFFF8u,error = (sel & 0xFFFCu) | ext;
	uint64_t base;
	uint32_t limit;
	if (sel & 4u) {
		if (cpu_long.ldt.unusable) Fault(vector,error);
		base = cpu_long.ldt.base; limit = cpu_long.ldt.limit;
	}
	else { base = cpu_long.gdt_base; limit = cpu_long.gdt_limit; }
	if (offset + size - 1u > limit) Fault(vector,error);
	at = base + offset;
	return ReadSystem<uint64_t>(at);
}

void SegmentFromDescriptor(CPU_LongSegment &s,const uint16_t sel,const uint64_t d) {
	memset(&s,0,sizeof(s));
	s.selector = sel;
	s.base = ((d >> 16u) & 0xFFFFFFu) | ((d >> 32u) & 0xFF000000u);
	s.limit = (uint32_t)(d & 0xFFFFu) | (uint32_t)((d >> 32u) & 0xF0000u);
	s.type = (uint8_t)((d >> 40u) & 0xFu);
	s.s = (d >> 44u) & 1u;
	s.dpl = (uint8_t)((d >> 45u) & 3u);
	s.present = (d >> 47u) & 1u;
	s.avl = (d >> 52u) & 1u;
	s.l = (d >> 53u) & 1u;
	s.db = (d >> 54u) & 1u;
	s.g = (d >> 55u) & 1u;
	if (s.g) s.limit = (s.limit << 12u) | 0xFFFu;
}
/* accessed */
void MarkAccessed(const uint64_t at,const uint64_t d) {
	if (!((d >> 40u) & 1u)) WriteLinear<uint8_t>(at + 5u,(uint8_t)((d >> 40u) | 1u),false,ds);
}

void NullSegment(const uint8_t seg,const uint16_t sel) {
	CPU_LongSegment &s = cpu_long.seg[seg];
	const uint64_t base = s.base;
	const uint8_t dpl = s.dpl;
	memset(&s,0,sizeof(s));
	s.selector = sel;
	s.unusable = 1;
	if ((seg == fs || seg == gs) && !CPU_IsCoreI7()) s.base = base; /* AMD's CPUs keep it */
	if (seg == ss) { s.dpl = dpl; s.db = 1; }
}

/* the checks of SS for a CPL, also of the one for a return to an outer ring */
void LoadSS(const uint16_t sel,const unsigned int cpl,const bool to64,CPU_LongSegment &s,const uint8_t vector=EXCEPTION_GP) {
	if ((sel & 0xFFFCu) == 0) {
		if (!to64 || cpl == 3) Fault(vector); /* AMD's CPUs do not look at the RPL */
		memset(&s,0,sizeof(s));
		s.selector = sel; s.unusable = 1; s.db = 1; s.dpl = (uint8_t)cpl;
		return;
	}
	uint64_t at;
	const uint64_t d = ReadDescriptor(sel,at,vector);
	SegmentFromDescriptor(s,sel,d);
	if ((sel & 3u) != cpl || !s.s || (s.type & 0xAu) != 2u || s.dpl != cpl) Fault(vector,sel & 0xFFFCu);
	if (!s.present) Fault(EXCEPTION_SS,sel & 0xFFFCu);
	MarkAccessed(at,d);
	s.type |= 1;
}

void LoadSegment(const uint8_t seg,const uint16_t sel) {
	CPU_LongSegment s;
	if (seg == ss) {
		LoadSS(sel,m.cpl,m.l64,s);
		cpu_long.seg[ss] = s;
		m.shadow = true;
	}
	else if ((sel & 0xFFFCu) == 0) NullSegment(seg,sel);
	else {
		uint64_t at;
		const uint64_t d = ReadDescriptor(sel,at);
		SegmentFromDescriptor(s,sel,d);
		if (!s.s || (s.type & 0xAu) == 8u) Fault(EXCEPTION_GP,sel & 0xFFFCu);
		if ((s.type & 0xCu) != 0xCu && (std::max)(m.cpl,(unsigned int)sel & 3u) > s.dpl) Fault(EXCEPTION_GP,sel & 0xFFFCu);
		if (!s.present) Fault(EXCEPTION_NP,sel & 0xFFFCu);
		MarkAccessed(at,d);
		s.type |= 1;
		cpu_long.seg[seg] = s;
	}
	UpdateMode();
}

/* the code segment of a far transfer or gate, which is known to be good */
void SetCS(CPU_LongSegment s,const uint16_t sel,const unsigned int cpl,const uint64_t at,const uint64_t d) {
	MarkAccessed(at,d);
	s.type |= 1;
	s.selector = (uint16_t)((sel & 0xFFFCu) | cpl);
	cpu_long.seg[cs] = s;
}

/* the stack pointer in the TSS: n 0 to 2 for a ring, 3 + IST number */
uint64_t StackFromTSS(const unsigned int n) {
	const uint32_t offset = n < 3 ? 4u + n * 8u : 0x24u + (n - 4u) * 8u;
	if (offset + 7u > cpu_long.tr.limit) Fault(EXCEPTION_TS,cpu_long.tr.selector & 0xFFFCu);
	return ReadSystem<uint64_t>(cpu_long.tr.base + offset);
}

/************************************************************************ exceptions and interrupts */

enum EventKind { EVENT_EXTERNAL,EVENT_SOFTWARE,EVENT_FAULT,EVENT_TRAP };

void Deliver(const uint8_t vector,const EventKind kind,const uint32_t error,const uint64_t ip) {
	const uint32_t ext = (kind == EVENT_EXTERNAL || kind == EVENT_FAULT) ? 1u : 0u;
	const uint32_t gate_error = ((uint32_t)vector << 3u) | 2u | ext;
	if (vector * 16u + 15u > cpu_long.idt_limit) Fault(EXCEPTION_GP,gate_error);
	const uint64_t g0 = ReadSystem<uint64_t>(cpu_long.idt_base + vector * 16u),g1 = ReadSystem<uint64_t>(cpu_long.idt_base + vector * 16u + 8u);
	const unsigned int type = (unsigned int)(g0 >> 40u) & 0x1Fu;
	if (type != 0xE && type != 0xF) Fault(EXCEPTION_GP,gate_error);
	if (kind == EVENT_SOFTWARE && ((g0 >> 45u) & 3u) < m.cpl) Fault(EXCEPTION_GP,gate_error);
	if (!((g0 >> 47u) & 1u)) Fault(EXCEPTION_NP,gate_error);

	const uint16_t sel = (uint16_t)(g0 >> 16u);
	const uint64_t target = (g0 & 0xFFFFu) | ((g0 >> 32u) & 0xFFFF0000u) | (g1 << 32u);
	if ((sel & 0xFFFCu) == 0) Fault(EXCEPTION_GP,ext);
	uint64_t at;
	const uint64_t d = ReadDescriptor(sel,at,EXCEPTION_GP,ext);
	CPU_LongSegment code;
	SegmentFromDescriptor(code,sel,d);
	if (!code.s || !(code.type & 8u) || code.dpl > m.cpl) Fault(EXCEPTION_GP,(sel & 0xFFFCu) | ext);
	if (!code.present) Fault(EXCEPTION_NP,(sel & 0xFFFCu) | ext);
	if (!code.l || code.db) Fault(EXCEPTION_GP,(sel & 0xFFFCu) | ext);

	const unsigned int cpl = (code.type & 4u) ? m.cpl : code.dpl,ist = (unsigned int)(g0 >> 32u) & 7u;
	uint64_t sp = R()[RSP];
	if (ist) sp = StackFromTSS(3u + ist);
	else if (cpl < m.cpl) sp = StackFromTSS(cpl);
	if (!Canonical(sp)) Fault(EXCEPTION_SS,ext);
	if (!Canonical(target)) Fault(EXCEPTION_GP,ext);
	sp &= ~(uint64_t)15u;

	const bool has_error = kind == EVENT_FAULT && (vector == 8 || (vector >= 10 && vector <= 14) || vector == 17);
	/* RF: the instruction starts again after a fault. An interrupt can come between the IRET that sets RF and the instruction */
	const uint64_t rf = kind == EVENT_FAULT ? (uint64_t)FLAG_RF : kind == EVENT_EXTERNAL ? (cpu_long.rflags & FLAG_RF) : 0u;
	const uint64_t frame[6] = { error,ip,cpu_long.seg[cs].selector,(Flags() & ~(uint64_t)FLAG_RF) | rf,
		R()[RSP],cpu_long.seg[ss].selector };
	const bool user = cpl == 3;
	sp -= has_error ? 48u : 40u;
	CheckWrite(sp,has_error ? 48u : 40u,user,ss);
	for (unsigned int i=has_error ? 0u : 1u,n=0;i < 6;i++,n++) WriteLinear<uint64_t>(sp + n * 8u,frame[i],user,ss);

	SetCS(code,sel,cpl,at,d);
	if (cpl < m.cpl) NullSegment(ss,(uint16_t)cpl);
	SetCPL(cpl);
	UpdateMode();
	R()[RSP] = sp;
	cpu_long.rip = target;
	cpu_long.active &= ~(uint64_t)CPU_LONG_HALTED;
	m.no_trap = true;
	SetFlags(cpu_long.rflags & ~(uint64_t)(FLAG_TF | FLAG_NT | FLAG_RF | FLAG_VM | (type == 0xE ? FLAG_IF : 0)));
	m.shadow = false;
}

inline bool Contributory(const uint8_t v) { return v == 0 || (v >= EXCEPTION_TS && v <= EXCEPTION_GP); }

/* an exception, with those that its delivery causes */
void Raise(uint8_t vector,uint32_t error,EventKind kind=EVENT_FAULT) {
	for (;;) {
		try {
			lastint = vector;
			Deliver(vector,kind,error,cpu_long.rip);
			return;
		}
		catch (const LongFault &f) {
			if (vector == EXCEPTION_DF) {
				LOG_MSG("CPU: triple fault in 64-bit mode at %04x:%016llx",(unsigned int)cpu_long.seg[cs].selector,(unsigned long long)cpu_long.rip);
				if (!cpu_triple_fault_reset) E_Exit("Triple fault in 64-bit mode, and the setting \"reset on triple fault\" is off");
				On_Software_CPU_Reset();
				E_Exit("Triple fault reset call unexpectedly returned");
			}
			if ((Contributory(vector) && Contributory(f.vector)) ||
				(vector == EXCEPTION_PF && (f.vector == EXCEPTION_PF || Contributory(f.vector)))) { vector = EXCEPTION_DF; error = 0; }
			else { vector = f.vector; error = f.error; }
			kind = EVENT_FAULT;
		}
	}
}

void RaiseDebug(const uint32_t dr6) {
	cpu.drx[6] = (cpu.drx[6] & 0xFFFF1FF0u) | dr6;
	Raise(EXCEPTION_DB,0,EVENT_TRAP);
}

/* the I/O permission bitmap */
void CheckIO(const uint16_t port,const unsigned int size) {
	if (GCC_UNLIKELY(m.slow) && (cpu_long.cr4 & 8u)) WatchHit(port,size,true,2); /* breakpoints on ports */
	if (m.cpl <= ((cpu_long.rflags >> 12u) & 3u)) return;
	if (cpu_long.tr.limit < 0x67u) Fault(EXCEPTION_GP);
	const uint32_t offset = ReadSystem<uint16_t>(cpu_long.tr.base + 0x66u) + port / 8u;
	if (offset + 1u > cpu_long.tr.limit) Fault(EXCEPTION_GP);
	const uint32_t map = ReadSystem<uint16_t>(cpu_long.tr.base + offset);
	if ((map >> (port & 7u)) & ((1u << size) - 1u)) Fault(EXCEPTION_GP);
}
inline uint8_t  PortRead(const uint16_t p,uint8_t)  { return IO_ReadB_Checked(p); }
inline uint16_t PortRead(const uint16_t p,uint16_t) { return IO_ReadW_Checked(p); }
inline uint32_t PortRead(const uint16_t p,uint32_t) { return IO_ReadD_Checked(p); }
inline void PortWrite(const uint16_t p,const uint8_t v)  { IO_WriteB_Checked(p,v); }
inline void PortWrite(const uint16_t p,const uint16_t v) { IO_WriteW_Checked(p,v); }
inline void PortWrite(const uint16_t p,const uint32_t v) { IO_WriteD_Checked(p,v); }

/* interrupts can be taken now: back to the main loop if one is waiting */
void CheckIRQ() {
	if ((cpu_long.rflags & FLAG_IF) && (PIC_IRQCheck || CPU_QueuedIRQ >= 0)) {
		CPU_CycleLeft += CPU_Cycles;
		CPU_Cycles = 0;
	}
}

#include "core_long/arith.h"
#include "core_long/system.h"
#include "core_long/fpu_sse.h"
#include "core_long/opcodes.h"
#include "core_long/run.h"

#else

Bits CPU_Core_Long_Run(void) { return CBRET_NONE; }
Bits CPU_LongRun(void) { return CBRET_NONE; }
void CPU_LongStep(void) { }
void CPU_LongInterrupt(uint8_t) { }
void CPU_LongCheckCore(void) { }
CPU_Decoder *CPU_LongOuterCore(void) { return cpudecoder; }

#endif /* C_FPU */
