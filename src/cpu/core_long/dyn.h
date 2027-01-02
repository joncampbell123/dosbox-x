/* Dynamic translation of 64-bit code, for x86-64 hosts (core_long.cpp). It runs in place of the interpreter if the settings
 * select one of the dynamic cores: translated blocks of the code that is easy, which call the interpreter for single
 * instructions that are not (see DynInterpret()), or for accesses to memory that is not in the TLB or not memory at all.
 * 32-bit code of compatibility mode is translated if its segments are flat, FS and GS can be others. 16-bit code, other
 * segments, single steps, breakpoints and so on are left to the interpreter.
 *
 * A block is one piece of code in one page, from its first instruction to the first one that always goes somewhere else. It can
 * be left before that by conditional jumps. It belongs to a physical address, to the RIP it was made for, and to the mode of the
 * CPU (DynMode()). Blocks jump to each other directly within a page, everything else goes through dyn_jump[], which knows where
 * the code of a RIP is with the present TLB.
 *
 * A page with translated code has DynPage as its handler, so that writes do not go directly to memory: the blocks that
 * they change are discarded.
 *
 * The flags: an instruction does not store those that a later one in the block sets before anything reads them. If an instruction
 * in between faults, the exception handler gets old arithmetic flags in its frame. The program does not notice that, it starts
 * again at the instruction with the fault.
 *
 * The x87 instructions run on the host's x87 while the guest masks all exceptions, see Translator::X87State. TOP is a part of the
 * block then, so there can be several of them for the same code. */

#include <algorithm>
#include <exception>
#include <vector>

static uint8_t *cache_code_start_ptr = NULL;
static uint8_t *cache_code = NULL;
#include "cpu/dynamic_alloc_common.h"

namespace {

#include "dyn_emit.h"

const unsigned int DYN_CACHE_SIZE = 32u * 1024u * 1024u;	/* host code. When it is full, everything starts again */
const unsigned int DYN_BLOCK_ROOM = 128u * 1024u;		/* more than one block can need */
const unsigned int DYN_MAX_BLOCKS = 128u * 1024u;
const unsigned int DYN_MAX_INSNS = 48;				/* in a block */
const unsigned int DYN_HASH = 64u * 1024u;
const unsigned int DYN_JUMPS = 4096;
const unsigned int DYN_VISITS = 3;				/* code that runs less often is not worth it */
const unsigned int DYN_PAGE_CHANGES = 64;			/* a page whose code changes more often than that in a second: neither */

struct DynLink {			/* a jump to a block in the same page */
	uint8_t		*at;		/* the distance in the jump */
	const uint8_t	*unlinked;	/* where it goes without a block */
	DynLink		*next;		/* the next jump to that block */
	const struct DynBlock *variant;	/* the jump is from this block, which is for another TOP */
};
struct DynBlock {
	uint64_t	rip,phys;
	uint32_t	mode;
	uint16_t	start,end;	/* in the page */
	int8_t		top;		/* TOP of the x87 at its start, -1: any. All jumps go to the first block for a RIP,
					 * and from there to newer ones for other values */
	bool		valid;
	uint8_t		*code;
	DynBlock	*hash_next,*page_next;
	DynLink		*from;
};

/* read by the translated code */
struct {
	uint64_t	rip;
	uint32_t	gen;		/* as dyn.gen when it was made */
	uint32_t	code;		/* from the start of the cache */
} dyn_jump[DYN_JUMPS];

/* what of the CPU's mode is in the translated code. DYN_32: 32-bit code with flat segments, in compatibility mode. DYN_X87: x87
 * instructions run, with all exceptions masked */
enum : uint32_t { DYN_USER = 1,DYN_SSE = 2,DYN_FP = 4,DYN_32 = 8,DYN_X87 = 16,DYN_MODES = 32 };
#if C_FPU_X86 && defined(HAS_LONG_DOUBLE)
const bool DYN_HOST_X87 = true;
#else
const bool DYN_HOST_X87 = false;				/* the x87 emulation calculates in another way there */
#endif

void DynForgetJumps() {
	dyn.gen += DYN_MODES;
	if (dyn.gen < DYN_MODES) { memset(dyn_jump,0,sizeof(dyn_jump)); dyn.gen += DYN_MODES; }
}

class DynPage;

struct {
	std::vector<DynBlock>	blocks;
	std::vector<DynLink>	links;
	size_t			links_used;
	std::vector<DynBlock*>	hash;
	std::vector<DynPage*>	pages;		/* by physical page */
	std::vector<DynPage*>	used,unused;
	uint8_t			visits[DYN_HASH];
	uint8_t			*pos,*first;	/* in the cache: the next block, the first one */
	intptr_t		exec;		/* add for the address where the code runs */
	void			(*enter)(const uint8_t *code);
	const uint8_t		*slow,*exit,*exit_saved,*dispatch,*x87_begin,*x87_conditions;	/* these run there */
	bool			setting;	/* a page handler, from here */
	bool			failed;
	bool			sse4;		/* the host has SSE3, SSSE3, SSE4.1, SSE4.2 and POPCNT */
} dc;

/* before and after a change of the code, for hosts where memory is never writable and executable at the same time */
struct DynWrite {
	DynWrite(uint8_t *p,const size_t size) {
#if defined(C_HAVE_MMAP) && defined(C_HAVE_MPROTECT)
		if (dyncore_method != DYNCOREM_MPROTECT_RW_RX) return;
		const uintptr_t mask = (uintptr_t)PAGESIZE_TEMP - 1u;
		start = (uint8_t*)((uintptr_t)p & ~mask);
		length = (size_t)((((uintptr_t)p + size + mask) & ~mask) - (uintptr_t)start);
		if (mprotect(start,length,PROT_READ|PROT_WRITE) < 0) E_Exit("64-bit dynamic core: mprotect failed");
#else
		(void)p; (void)size;
#endif
	}
	~DynWrite() {
#if defined(C_HAVE_MMAP) && defined(C_HAVE_MPROTECT)
		if (length != 0) mprotect(start,length,PROT_READ|PROT_EXEC);
#endif
	}
private:
	DynWrite(const DynWrite&);
	uint8_t		*start = NULL;
	size_t		length = 0;
};
void DynPatch(uint8_t *at,const uint8_t *to) {
	const DynWrite w(at,4);
	Emitter::Patch(at,to);
}

inline const uint8_t *DynExec(const uint8_t *p) { return p + dc.exec; }

inline uint32_t DynMode() {
	uint32_t r = m.user ? (uint32_t)DYN_USER : 0u;
	if (!m.l64) r |= DYN_32;
	if (CPU_SSE() && !(cpu.cr0 & (CR0_FPUEMULATION | CR0_TASKSWITCH))) {
		r |= DYN_SSE;
		if ((fpu.mxcsr & 0x1F80u) == 0x1F80u) r |= DYN_FP; /* no SSE exceptions */
	}
	if (DYN_HOST_X87 && !(cpu.cr0 & (CR0_FPUEMULATION | CR0_TASKSWITCH)) && (fpu.cw.reg & 0x3Fu) == 0x3Fu) r |= DYN_X87;
	return r;
}
inline void DynSetMode() { dyn.gen = (dyn.gen & ~(DYN_MODES - 1u)) | DynMode(); }

/************************************************************************ pages and blocks */

void DynDiscard(DynBlock *b) {
	b->valid = false;
	dyn.changed = true;
	for (DynLink *l=b->from;l != NULL;l = l->next) DynPatch(l->at,l->unlinked);
	b->from = NULL;
	DynBlock **p = &dc.hash[(b->phys ^ (b->phys >> 14u)) & (DYN_HASH - 1u)];
	while (*p != b) p = &(*p)->hash_next;
	*p = b->hash_next;
}

class DynPage : public PageHandler {
public:
	void Setup(const uint64_t p,PageHandler *h,uint8_t *hostmem) {
		page = p; old = h; host = hostmem; blocks = NULL;
		flags = (old->flags & ~(Bitu)PFLAG_WRITEABLE) | PFLAG_HASCODE32;
		memset(code,0,sizeof(code));
	}
	void Add(DynBlock *b) {
		b->page_next = blocks;
		blocks = b;
		Mark(b);
	}
	bool Covers(const Bitu start,const Bitu end) const {
		for (Bitu i=start;i <= end;i++) if ((code[i >> 6u] >> (i & 63u)) & 1u) return true;
		return false;
	}
	void Change(const Bitu start,const Bitu end) {
		if (!Covers(start,end)) return;
		memset(code,0,sizeof(code));
		for (DynBlock **p=&blocks;*p != NULL;) {
			DynBlock *b = *p;
			if (b->start <= end && b->end > start) { DynDiscard(b); *p = b->page_next; }
			else { Mark(b); p = &b->page_next; }
		}
		DynForgetJumps();
		const uint32_t now = (uint32_t)PIC_Ticks;
		if (now - since > 1000u) { since = now; changes = 0; }
		changes++;
	}
	bool Busy() const { return changes > DYN_PAGE_CHANGES && (uint32_t)PIC_Ticks - since <= 1000u; }

	void CodeWritten(Bitu start,Bitu end) override { Change(start,end); }
	HostPt GetHostReadPt(PageNum p) override { return old->GetHostReadPt(p); }
	HostPt GetHostWritePt(PageNum p) override { return old->GetHostWritePt(p); }
	uint8_t readb(PhysPt addr) override { return host[addr & 0xFFFu]; }
	uint16_t readw(PhysPt addr) override { return host_readw(host + (addr & 0xFFFu)); }
	uint32_t readd(PhysPt addr) override { return host_readd(host + (addr & 0xFFFu)); }
	void writeb(PhysPt addr,uint8_t val) override {
		addr &= 0xFFFu;
		if (host[addr] == val) return;
		host[addr] = val;
		Change(addr,addr);
	}
	void writew(PhysPt addr,uint16_t val) override {
		addr &= 0xFFFu;
		if (host_readw(host + addr) == val) return;
		host_writew(host + addr,val);
		Change(addr,addr + 1u);
	}
	void writed(PhysPt addr,uint32_t val) override {
		addr &= 0xFFFu;
		if (host_readd(host + addr) == val) return;
		host_writed(host + addr,val);
		Change(addr,addr + 3u);
	}
	bool readb_checked(PhysPt addr,uint8_t *val) override { *val = readb(addr); return false; }
	bool readw_checked(PhysPt addr,uint16_t *val) override { *val = readw(addr); return false; }
	bool readd_checked(PhysPt addr,uint32_t *val) override { *val = readd(addr); return false; }
	bool writeb_checked(PhysPt addr,uint8_t val) override { writeb(addr,val); return false; }
	bool writew_checked(PhysPt addr,uint16_t val) override { writew(addr,val); return false; }
	bool writed_checked(PhysPt addr,uint32_t val) override { writed(addr,val); return false; }

	uint64_t	page = 0;
	PageHandler	*old = NULL;
	uint8_t		*host = NULL;
	DynBlock	*blocks = NULL;
private:
	void Mark(const DynBlock *b) { for (unsigned int i=b->start;i < b->end;i++) code[i >> 6u] |= (uint64_t)1u << (i & 63u); }

	uint64_t	code[64];	/* the bytes with translated code */
	uint32_t	since = 0;
	unsigned int	changes = 0;
};

void DynSetHandler(const uint64_t page,PageHandler *h) {
	dc.setting = true;
	MEM_SetPageHandler((Bitu)page,1,h);
	dc.setting = false;
}
bool DynSelected() {
#if (C_DYNAMIC_X86)
	if (m.outer == &CPU_Core_Dyn_X86_Run) return true;
#endif
#if (C_DYNREC)
	if (m.outer == &CPU_Core_Dynrec_Run) return true;
#endif
	return false;
}

/* a page without blocks. The object stays with the page: it counts the changes */
void DynRelease(DynPage *p) {
	if (p->old == NULL) return;
	if (MEM_GetPageHandler((Bitu)p->page) == p) DynSetHandler(p->page,p->old);
	p->old = NULL;
	dc.used.erase(std::find(dc.used.begin(),dc.used.end(),p));
}
void DynReleaseEmpty() {
	for (size_t i=dc.used.size();i-- != 0;) if (dc.used[i]->blocks == NULL) DynRelease(dc.used[i]);
}
/* discard everything */
void DynReset() {
	if (dc.first == NULL || (dc.pos == dc.first && dc.used.empty())) return;
	while (!dc.used.empty()) {
		dc.used.back()->blocks = NULL;
		DynRelease(dc.used.back());
	}
	dc.blocks.clear();
	dc.links_used = 0;
	dc.pos = dc.first;
	std::fill(dc.hash.begin(),dc.hash.end(),(DynBlock*)NULL);
	DynForgetJumps();
	dyn.changed = true;
}

/* the memory map changes: another handler comes to these pages */
void DynMapChanged(const MEM_MapChangeKind kind,const Bitu page,const Bitu pages) {
	if (dc.setting) return;
	if (kind == MEM_MAPCHANGE_FIRSTMB) { DynReset(); return; }
	bool found = false;
	for (size_t i=dc.used.size();i-- != 0;) {
		DynPage *p = dc.used[i];
		if (p->page < page || p->page - page >= pages) continue;
		p->Change(0,0xFFFu);
		DynRelease(p);
		found = true;
	}
	if (found) dyn.changed = true;
}

DynPage *DynGetPage(const uint64_t page,uint8_t *host) {
	if (page >= dc.pages.size()) dc.pages.resize((size_t)page + 1024u,NULL);
	DynPage *p = dc.pages[(size_t)page];
	if (p != NULL && p->old != NULL) return p;
	if (p != NULL && p->Busy()) return NULL;
	PageHandler *old = MEM_GetPageHandler((Bitu)page);
	if ((old->flags & (PFLAG_READABLE | PFLAG_WRITEABLE | PFLAG_HASROM | PFLAG_HASCODE)) != (PFLAG_READABLE | PFLAG_WRITEABLE)) return NULL;
	if (p == NULL) p = dc.pages[(size_t)page] = new DynPage;
	p->Setup(page,old,host);
	DynSetHandler(page,p);
	dc.used.push_back(p);
	if (MEM_GetPageHandler((Bitu)page) != p) { DynRelease(p); return NULL; } /* the A20 gate */
	return p;
}

/************************************************************************ called by translated code */

/* after the call there, about the instruction */
#pragma pack(push,1)
struct DynCall {
	uint64_t	rip;
	int32_t		resume,after;	/* where to go on, from here: with the host address in RAX, or after the instruction */
	int32_t		left;		/* instructions of the block that did not run, if it ends here */
	uint8_t		kind,size;
};
#pragma pack(pop)
enum { DYN_READ = TLB_READ,DYN_WRITE = TLB_WRITE,DYN_INTERPRET,DYN_END };

inline void DynFlagsIn() { dyn.of = (uint8_t)((Flags() >> 11u) & 1u); }
inline void DynFlagsOut() {
	m.lazy = false;
	cpu_long.rflags = (cpu_long.rflags & ~(uint64_t)FLAG_OF) | (dyn.of ? (uint64_t)FLAG_OF : 0u) | 2u;
}
/* the block has counted all of its instructions */
inline void DynGiveBack(const int32_t left) {
	if (CPU_Cycles == 0) CPU_CycleLeft += left; /* something wants to get control, see CheckIRQ() */
	else CPU_Cycles += left;
}
/* nothing that the interpreter or the main loop has to look at */
inline bool DynCanContinue() {
	if (cpu_long.active != 1 || !(m.l64 || m.flat32) || m.slow || m.shadow) return false;
#if C_DEBUG
	if (m.debug_stop) return false;
#endif
	return true;
}

/* The instruction runs in the interpreter. Exceptions cannot go through translated code */
const uint8_t *DynInterpret(const DynCall &c,const uint8_t *here) {
	cpu_long.rip = c.rip;
	DynFlagsOut();
	try {
		FetchStart();
		m.shadow = false;
		if (!Execute()) cpu_long.rip = NextIP();
	}
	catch (const LongFault &f) {
		dyn.fault = true;
		dyn.fault_vector = f.vector;
		dyn.fault_error = f.error;
	}
	catch (...) {
		dyn.other = std::current_exception();
		return dc.exit_saved;
	}
	DynFlagsIn();
	if (dyn.fault) { DynGiveBack(c.left); return dc.exit_saved; }
	if (c.kind == DYN_END || c.after == 0) {
		DynGiveBack(c.left);
		if (!DynCanContinue()) return dc.exit_saved;
		DynSetMode();
		return dc.dispatch;
	}
	if (dyn.changed) { DynGiveBack(c.left); return dc.exit_saved; } /* maybe this block */
	return here + c.after;
}

/* returns where to go on */
const uint8_t *DynSlow(const uint64_t la,const uint8_t *here) {
	DynCall c;
	memcpy(&c,here,sizeof(c));
	if (c.kind <= DYN_WRITE && ((unsigned int)la & 0xFFFu) + c.size <= 0x1000u) {
		try {
			const TLBEntry &e = Lookup(la,c.kind,m.user,ds);
			if (e.host) {
				dyn.pointer = e.host + (la & 0xFFFu);
				return here + c.resume;
			}
		}
		catch (const LongFault &) { } /* again, with the right vector */
	}
	return DynInterpret(c,here);
}

/************************************************************************ */

#include "dyn_translate.h"

/* the parts that all blocks use */
bool DynInit() {
	if (dc.first != NULL) return true;
	if (dc.failed) return false;
	uint32_t r[4] = { 0,0,0,0 };
#if defined(_MSC_VER)
	__cpuid((int*)r,(int)0x80000001);
#else
	__get_cpuid(0x80000001u,&r[0],&r[1],&r[2],&r[3]);
#endif
	uint32_t f[4] = { 0,0,0,0 };
#if defined(_MSC_VER)
	__cpuid((int*)f,1);
#else
	__get_cpuid(1u,&f[0],&f[1],&f[2],&f[3]);
#endif
	dc.sse4 = (f[2] & 0x00980201u) == 0x00980201u;
	bool ok = (r[2] & 1u) != 0; /* LAHF, which the first x86-64 CPUs do not have in 64-bit code */
	const void * const vars[] = { &tlb,&tlb + 1,&m,&m + 1,&dyn,&dyn + 1,dyn_jump,dyn_jump + DYN_JUMPS,&fpu,&fpu + 1,&fpu_last,&CPU_Cycles,&cpu_regs };
	for (const void *v : vars) if (std::abs(Emitter::Distance(v)) > 0x7FFF0000) ok = false;
	if (!ok) {
		LOG_MSG("CPU: no dynamic translation of 64-bit code on this host");
		dc.failed = true;
		return false;
	}
	cache_dynamic_common_alloc(DYN_CACHE_SIZE);
	dc.exec = cache_exec_ptr - cache_code;
	dc.blocks.reserve(DYN_MAX_BLOCKS);
	dc.links.resize(DYN_MAX_BLOCKS * 2u);
	dc.hash.resize(DYN_HASH,NULL);
	dyn.code = (uint64_t)(uintptr_t)DynExec(cache_code);

	cache_remap_rw();
	Translator t;
	t.pos = cache_code;
	t.CommonCode();
	dc.first = dc.pos = t.pos;
	cache_remap_rx();
	return true;
}

/* The block at RIP, which is translated if it is worth it. NULL: there is none. variant: it has to be for this TOP */
const uint8_t *DynFind(const bool variant) {
	const uint64_t rip = cpu_long.rip;
	const TLBEntry e = Lookup(rip,TLB_EXEC,m.user,cs);
	if (e.host == NULL) return NULL;
	const uint64_t phys = e.phys | (rip & 0xFFFu);
	const uint32_t mode = dyn.gen & (DYN_MODES - 1u),h = (uint32_t)(phys ^ (phys >> 14u)) & (DYN_HASH - 1u);
	DynBlock *b = NULL;
	for (DynBlock *n = dc.hash[h];n != NULL;n = n->hash_next) {
		if (n->phys != phys || n->rip != rip || n->mode != mode) continue;
		if (!variant) b = n; /* the last one in the list is the first one that was made */
		else if (n->top < 0 || n->top == (int8_t)(unsigned int)fpu.sw.top) { b = n; break; }
	}
	if (b == NULL) {
		if (dc.visits[h] < DYN_VISITS) { dc.visits[h]++; return NULL; }
		if (dc.pos + DYN_BLOCK_ROOM > cache_code + DYN_CACHE_SIZE || dc.blocks.size() == DYN_MAX_BLOCKS || dc.links_used + DYN_MAX_INSNS * 2u > dc.links.size()) {
			LOG(LOG_CPU,LOG_DEBUG)("64-bit dynamic core: the cache is full, %u blocks",(unsigned int)dc.blocks.size());
			DynReset();
		}
		Translator t;
		t.mode = mode;
		t.c32 = (mode & DYN_32) != 0;
		if (!t.Decode(rip,e.host,(unsigned int)rip & 0xFFFu)) { dc.visits[h] = 0; return NULL; }
		DynPage *page = DynGetPage(e.phys >> 12u,e.host);
		if (page == NULL) return NULL;
		{
			const DynWrite w(dc.pos,DYN_BLOCK_ROOM);
			b = t.Translate(phys);
		}
		b->hash_next = dc.hash[h];
		dc.hash[h] = b;
		page->Add(b);
	}
	if (!variant) {
		auto &j = dyn_jump[DynJumpIndex(rip)];
		j.rip = rip;
		j.gen = dyn.gen;
		j.code = (uint32_t)(b->code - cache_code);
	}
	dyn.block = b;
	return DynExec(b->code);
}

/* The loop in place of the one of the interpreter. Faults come out as LongFault */
void DynRun() {
	DynFlagsIn();
	dyn.link = 0;
	while (CPU_Cycles > 0 || m.shadow) {
		if (GCC_UNLIKELY(dyn.changed)) {
			dyn.changed = false;
			dyn.link = 0;
			DynReleaseEmpty();
		}
		const uint8_t *code = NULL;
		if (GCC_LIKELY(DynCanContinue())) {
			DynSetMode();
			code = DynFind(dyn.link != 0 && ((const DynLink*)(uintptr_t)dyn.link)->variant != NULL);
		}
		else {
			/* the interpreter alone */
			do {
				CPU_Cycles--;
				Step();
				if (cpu_long.active != 1) return;
#if C_DEBUG && !C_HEAVY_DEBUG
				if (GCC_UNLIKELY(m.debug_stop)) return;
#endif
			} while ((CPU_Cycles > 0 || m.shadow) && !DynCanContinue());
			DynFlagsIn();
			continue;
		}
		if (code != NULL) {
			if (dyn.link != 0 && !dyn.changed) { /* the last block jumps here */
				DynLink *l = (DynLink*)(uintptr_t)dyn.link;
				if (l->variant < dyn.block) { /* only to newer ones, else they could go round in a circle */
					DynPatch(l->at,dyn.block->code);
					l->next = dyn.block->from;
					dyn.block->from = l;
				}
			}
			dyn.link = 0;
			dyn.changed = false;
			dyn.host_mxcsr = (uint32_t)_mm_getcsr();
			dc.enter(code);
			DynFlagsOut();
			if (GCC_UNLIKELY(dyn.other != nullptr)) {
				const std::exception_ptr p = dyn.other;
				dyn.other = nullptr;
				std::rethrow_exception(p);
			}
			if (GCC_UNLIKELY(dyn.fault)) {
				dyn.fault = false;
				Fault(dyn.fault_vector,dyn.fault_error);
			}
		}
		else {
			/* interpret, up to the next jump */
			dyn.link = 0;
			unsigned int n = 0;
			uint64_t before;
			do {
				before = cpu_long.rip;
				CPU_Cycles--;
				Step();
			} while (CPU_Cycles > 0 && cpu_long.rip - before - 1u < 15u && DynCanContinue() && ++n < DYN_MAX_INSNS);
#if C_DEBUG && !C_HEAVY_DEBUG
			if (GCC_UNLIKELY(m.debug_stop)) { DynFlagsIn(); return; }
#endif
			DynFlagsIn();
		}
	}
}

}
