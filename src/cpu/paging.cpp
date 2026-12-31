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


#include <stdlib.h>
#include <assert.h>
#include <string.h>

#include "paging.h"
#include "lazyflags.h"
#include "cpu.h"
#include "cpu_state.h"
#include "logging.h"

/* debug register data breakpoints: the pages that hold one, see PAGING_DebugSetPages */
static unsigned int dbg_npages = 0;
static void PAGING_DebugReapply(void);

extern bool do_pse;
extern bool enable_pse;
extern uint8_t enable_pse_extbits;
extern uint8_t enable_pse_extmask;

PagingBlock paging;

// Pagehandler implementation
uint8_t PageHandler::readb(PhysPt addr) {
	E_Exit("No byte handler for read from %x",addr);	
	return 0;
}
uint16_t PageHandler::readw(PhysPt addr) {
	uint16_t ret = (readb(addr+0) << 0);
	ret     |= (readb(addr+1) << 8);
	return ret;
}
uint32_t PageHandler::readd(PhysPt addr) {
    uint32_t ret       = ((uint32_t)readb(addr+0) << 0u);
    ret             |= ((uint32_t)readb(addr+1) << 8u);
    ret             |= ((uint32_t)readb(addr+2) << 16u);
    ret             |= ((uint32_t)readb(addr+3) << 24u);
    return ret;
}

void PageHandler::writeb(PhysPt addr,uint8_t /*val*/) {
	E_Exit("No byte handler for write to %x",addr);	
}

void PageHandler::writew(PhysPt addr,uint16_t val) {
	writeb(addr+0,(uint8_t) (val >> 0));
	writeb(addr+1,(uint8_t) (val >> 8));
}
void PageHandler::writed(PhysPt addr,uint32_t val) {
	writeb(addr+0,(uint8_t) (val >> 0));
	writeb(addr+1,(uint8_t) (val >> 8));
	writeb(addr+2,(uint8_t) (val >> 16));
	writeb(addr+3,(uint8_t) (val >> 24));
}

HostPt PageHandler::GetHostReadPt(PageNum /*phys_page*/) {
	return nullptr;
}

HostPt PageHandler::GetHostWritePt(PageNum /*phys_page*/) {
	return nullptr;
}

bool PageHandler::readb_checked(PhysPt addr, uint8_t * val) {
	*val=readb(addr);	return false;
}
bool PageHandler::readw_checked(PhysPt addr, uint16_t * val) {
	*val=readw(addr);	return false;
}
bool PageHandler::readd_checked(PhysPt addr, uint32_t * val) {
	*val=readd(addr);	return false;
}
bool PageHandler::writeb_checked(PhysPt addr,uint8_t val) {
	writeb(addr,val);	return false;
}
bool PageHandler::writew_checked(PhysPt addr,uint16_t val) {
	writew(addr,val);	return false;
}
bool PageHandler::writed_checked(PhysPt addr,uint32_t val) {
	writed(addr,val);	return false;
}



/* page table entries: with PAE they can be above 4 GB */
static INLINE uint32_t PT_Read(const PhysPt64 addr) {
	return (addr >> 32u) ? physdev_readd(addr) : phys_readd((PhysPt)addr);
}
static INLINE uint64_t PT_Read64(const PhysPt64 addr) {
	return PT_Read(addr) | ((uint64_t)PT_Read(addr + 4u) << 32u);
}
/* the address in an entry of long mode: the Opteron has 40 bits of it */
static const uint64_t LONG_PT_ADDR = 0xFFFFFFF000ull;
static INLINE void PT_Write(const PhysPt64 addr,const uint32_t val) {
	if (addr >> 32u) physdev_writed(addr,val);
	else phys_writed((PhysPt)addr,val);
}

struct PF_Entry {
	Bitu cs;
	Bitu eip;
	Bitu page_addr;
	Bitu mpl;
};

#define PF_QUEUESIZE 80
static struct {
	Bitu used;
	PF_Entry entries[PF_QUEUESIZE];
} pf_queue;

/* The stack at each of the faults. Not in save states: one that is saved during a fault only loads in the same
 * call, where this is still right. */
static struct {
	uint16_t ss;
	uint32_t esp;
} pf_stack[PF_QUEUESIZE];

static void PF_SaveStack(void) {
	pf_stack[pf_queue.used - 1].ss = SegValue(ss);
	pf_stack[pf_queue.used - 1].esp = reg_esp;
}

/* the core that ran before the first nested page fault */
static CPU_Decoder *pf_outer_decoder = NULL;

unsigned int PAGING_NestedFaults(void) {
	return (unsigned int)pf_queue.used;
}

void PAGING_AbandonNestedFaults(void) {
	if (pf_queue.used == 0) return;
	pf_queue.used = 0;
	if (pf_outer_decoder != NULL) cpudecoder = pf_outer_decoder;
	cpu.mpl = 3;
}

/* Run the guest's page fault handler until it returns to the instruction that faulted. If generated code
 * called the code that faulted, with no CPU_ExceptionCatchReset() in between, C++ exceptions must not leave. */
static void PAGING_RunFaultHandler(CPU_Decoder *old_decoder) {
	const bool generated = cpu_exception_catchers == 0 && CPU_DecoderIsDynamic(old_decoder);
	if (generated) cpu_generated_nested++;
	DOSBOX_RunMachine();
	if (generated) cpu_generated_nested--;
}

Bits PageFaultCore(void) {
	CPU_CycleLeft+=CPU_Cycles;
	CPU_Cycles=1;
	Bits ret=CPU_Core_Full_Run(); // FIXME: What is the Full core doing right that Normal core is doing wrong here?
	CPU_CycleLeft+=CPU_Cycles;
	if (ret<0) E_Exit("Got a dosbox close machine in pagefault core?");
	if (ret) 
		return ret;
	if (!pf_queue.used) E_Exit("PF Core without PF");
	const PF_Entry* entry = &pf_queue.entries[pf_queue.used - 1];
	X86PageEntry pentry;
	pentry.load=PT_Read(entry->page_addr);
	if (entry->cs == SegValue(cs) && entry->eip==reg_eip) {
		/* The page may still not be present: Windows 98 returns to the instruction like that and expects it
		 * to fault again. The code that caused the fault repeats the access. Without leaving here, the guest
		 * would go on after the callback that was interrupted, with the nested machine loop left behind. */
		const unsigned int i = (unsigned int)pf_queue.used - 1u;
		if (pentry.block.p || (pf_stack[i].ss == SegValue(ss) && ((pf_stack[i].esp ^ reg_esp) & cpu.stack.mask) == 0)) {
			cpu.mpl=entry->mpl;
			return -1;
		}
	}
	return 0;
}
#if C_DEBUG
Bitu DEBUG_EnableDebugger(void);
#endif

#define ACCESS_KR  0
#define ACCESS_KRW 1
#define ACCESS_UR  2
#define ACCESS_URW 3
#define ACCESS_TABLEFAULT 4
//const char* const mtr[] = {"KR ","KRW","UR ","URW","PFL"};

// bit0 entry write
// bit1 entry access
// bit2 table write
// bit3 table access
// These arrays define how the access bits in the page table and entry
// result in access rights.
// The used array is switched depending on the CPU under emulation.

// Intel says the lowest numeric value wins for both 386 and 486+
// There's something strange about KR with WP=1 though
static const uint8_t translate_array[] = {
	ACCESS_KR,		// 00 00
	ACCESS_KR,		// 00 01
	ACCESS_KR,		// 00 10
	ACCESS_KR,		// 00 11
	ACCESS_KR,		// 01 00
	ACCESS_KRW,		// 01 01
	ACCESS_KR, //	ACCESS_KRW,		// 01 10
	ACCESS_KRW,		// 01 11
	ACCESS_KR,		// 10 00
	ACCESS_KR, //	ACCESS_KRW,		// 10 01
	ACCESS_UR,		// 10 10
	ACCESS_UR,		// 10 11
	ACCESS_KR,		// 11 00
	ACCESS_KRW,		// 11 01
	ACCESS_UR,		// 11 10
	ACCESS_URW		// 11 11
};

static inline uint8_t page_access_bits(const X86PageEntry &dir_entry, const X86PageEntry &table_entry) {
	return translate_array[dir_entry.accbits<2>()+table_entry.accbits<0>()];
}

static inline uint8_t page_access_bits(const X86PageEntry &dir_entry) {
	return translate_array[dir_entry.accbits<2>()+dir_entry.accbits<0>()];
}

// This array defines how a page is mapped depending on 
// page access right, cpl==3, and WP.
// R = map handler as read, W = map handler as write, E = map exception handler
#define ACMAP_RW 0
#define ACMAP_RE 1
#define ACMAP_EE 2

//static const char* const lnm[] = {"RW ","RE ","EE "}; // debug stuff

// bit0-1 ACCESS_ type
// bit2   1=user mode
// bit3   WP on

static const uint8_t xlat_mapping[] = {
//  KR        KRW       UR        URW
	// index 0-3   kernel, wp 0
	ACMAP_RW, ACMAP_RW, ACMAP_RW, ACMAP_RW,
	// index 4-7   user,   wp 0
	ACMAP_EE, ACMAP_EE, ACMAP_RE, ACMAP_RW,
	// index 8-11  kernel, wp 1
	ACMAP_RE, ACMAP_RW, ACMAP_RE, ACMAP_RW,
	// index 11-15 user,   wp 1 (same as user, wp 0)
	ACMAP_EE, ACMAP_EE, ACMAP_RE, ACMAP_RW,
};

// This table can figure out if we are going to fault right now in the init handler
// (1=fault) 
// bit0-1 ACCESS_ type
// bit2   1=user mode
// bit3   1=writing
// bit4   wp

static const uint8_t fault_table[] = {
//	KR	KRW	UR	URW
	// WP 0
	// index 0-3   kernel, reading
	0,	0,	0,	0,
	// index 4-7   user,   reading
	1,	1,	0,	0,
	// index 8-11  kernel, writing
	0,	0,	0,	0,
	// index 11-15 user,   writing
	1,	1,	1,	0,
	// WP 1
	// index 0-3   kernel, reading
	0,	0,	0,	0,
	// index 4-7   user,   reading
	1,	1,	0,	0,
	// index 8-11  kernel, writing
	1,	0,	1,	0,
	// index 11-15 user,   writing
	1,	1,	1,	0,
};

// helper functions for calculating table entry addresses
//
// Linear addr: 33222222222211111111110000000000
//              10987654321098765432109876543210
//
// didx         DDDDDDDDDD......................
// dirent_addr  (didx * 4) + (CR3[31:12] << 12)
// dirent       *((uint32_t*)dirent_addr)
//
// tidx         ..........TTTTTTTTTT............
// tblent_addr  (dirent[31:12] << 12) + (tidx * 4)
// tblent       *((uint32_t*)tblent_addr)
//
// pageoff      ....................OOOOOOOOOOOO
// physoff      (tblent[31:12] << 12) + pageoff      <- final step
//
// With physical address extension (CR4.PAE) the entries have 64 bits, and there is one more level:
//
// pidx         PP..............................
// pdpte        *((uint64_t*)((CR3[31:5] << 5) + (pidx * 8)))
//
// didx         ..DDDDDDDDD.....................
// dirent       *((uint64_t*)((pdpte[35:12] << 12) + (didx * 8)))
//
// tidx         ...........TTTTTTTTT............      <- not for a 2 MB page
// tblent       *((uint64_t*)((dirent[35:12] << 12) + (tidx * 8)))
//
// The low 32 bits of an entry are as without PAE, so that X86PageEntry holds these, and the functions below look at the
// high ones. The CPU keeps the four PDPTEs in registers from the load of CR3 on (paging.pdpte): a change in memory does
// nothing before the next load.

/* Done by MOV to CR3, by MOV to CR0 and CR4 if it changes a bit that has to do with paging, and by task switches */
void PAGING_LoadPDPTEs(void) {
	if (GCC_UNLIKELY(cpu_long.active)) {
		/* long mode has them in a table, and one more level above. For the first 4 GB of linear addresses these are the
		 * first four entries, the rest is as with PAE. */
		const uint64_t top = PT_Read64(cpu_long.cr3 & LONG_PT_ADDR);
		for (unsigned int i=0;i < 4;i++) paging.pdpte[i] = (top & 1u) ? PT_Read64((top & LONG_PT_ADDR) + i * 8u) : 0;
		paging.pdpte_valid = true;
		return;
	}
	for (unsigned int i=0;i < 4;i++) {
		const PhysPt addr = (paging.cr3 & ~0x1Fu) + i * 8u;
		paging.pdpte[i] = phys_readd(addr) | ((uint64_t)phys_readd(addr + 4u) << 32u);
	}
	paging.pdpte_valid = true;
}

/* The physical address of a linear one in long mode, by walking the four levels of page tables. Without the access rights:
 * for DOSBox-X itself. false: not present */
bool PAGING_LongTranslate(const uint64_t lin,uint64_t &phys) {
	uint64_t entry = cpu_long.cr3;
	for (int level=3;level >= 0;level--) {
		const unsigned int shift = 12u + (unsigned int)level * 9u;
		entry = PT_Read64((entry & LONG_PT_ADDR) + ((lin >> shift) & 0x1FFu) * 8u);
		if (!(entry & 1u)) return false;
		if (level == 0 || (level < 3 && (entry & 0x80u))) { /* the last one, or a page of 1 GB or 2 MB */
			const uint64_t offset = ((uint64_t)1u << shift) - 1u;
			phys = (entry & LONG_PT_ADDR & ~offset) | (lin & offset);
			return true;
		}
	}
	return false;
}

/* page table entries, for the 64-bit core */
uint64_t PAGING_ReadEntry64(const PhysPt64 addr) { return PT_Read64(addr); }
void PAGING_WriteEntry(const PhysPt64 addr,const uint32_t low) { PT_Write(addr,low); }

/* The physical page in an entry. addr is where the entry comes from. */
/* bits 32 and up of a physical address: the CPU types with PAE have 36 bits, the Opteron 40 */
static INLINE uint32_t PhysHighMask(void) {
	return CPU_IsOpteron() ? 0xFFu : 0xFu;
}

static INLINE PageNum GetEntryBase(const X86PageEntry &entry,const PhysPt64 addr) {
	PageNum base = entry.block.base;
	if (GCC_UNLIKELY(do_pae)) base |= PageNum((PT_Read(addr + 4u) & PhysHighMask()) << 20u) & PHYSPAGE_ADDR;
	return base;
}

static INLINE uint64_t GetPDPTE(const LinearPt lin_addr) {
	if (GCC_UNLIKELY(!paging.pdpte_valid)) PAGING_LoadPDPTEs();
	return paging.pdpte[(uint32_t)lin_addr >> 30u];
}

/* Where the page directory entry is. If the PDPTE is not present the walk ends there: then the address of the PDPTE.
 * Read the entry with ReadDirEntry(), which knows that. */
static INLINE PhysPt64 GetPageDirectoryEntryAddr(LinearPt lin_addr) {
	if (GCC_UNLIKELY(do_pae)) {
		const uint64_t pdpte = GetPDPTE(lin_addr);
		if (!(pdpte & 1u)) return (paging.cr3 & ~0x1Fu) + (((uint32_t)lin_addr >> 30u) * 8u);
		return ((PhysPt64)((pdpte >> 12u) & 0xFFFFFFu & PHYSPAGE_ADDR) << 12u) + (((lin_addr >> 21u) & 0x1FFu) * 8u);
	}
	return PhysPt(paging.base.addr + ((lin_addr >> 20u) & 0xffcu)); /* equiv: ((lin_addr >> 22) & 0x3ff) * 4 */
}
static INLINE uint32_t ReadDirEntry(const LinearPt lin_addr,const PhysPt64 dir_addr) {
	if (GCC_UNLIKELY(do_pae) && !(GetPDPTE(lin_addr) & 1u)) return 0; /* not present, whatever is in memory now */
	return PT_Read(dir_addr);
}
static INLINE PhysPt64 GetPageTableEntryAddr(LinearPt lin_addr, const X86PageEntry& dir_entry, const PhysPt64 dir_addr) {
	if (GCC_UNLIKELY(do_pae))
		return ((PhysPt64)GetEntryBase(dir_entry,dir_addr) << 12u) + (((lin_addr >> 12u) & 0x1FFu) * 8u);
	return PhysPt(dir_entry.dirblock.base << PhysPt(12u)) + PhysPt((lin_addr >> LinearPt(10u)) & 0xffcu); /* equiv: ((lin_addr >> 12) & 0x3ff) * 4 */
}

/* a page of 4 MB, or 2 MB with PAE, where CR4.PSE does not matter */
static INLINE bool IsLargePage(const X86PageEntry &dir_entry) {
	return dir_entry.dirblock.ps && (do_pse || do_pae);
}
static INLINE PageNum GetLargePageBase(const X86PageEntry &dir_entry,const PhysPt64 dir_addr,const PageNum lin_page) {
	if (GCC_UNLIKELY(do_pae)) return (GetEntryBase(dir_entry,dir_addr) & ~PageNum(0x1FFu)) | (lin_page & 0x1FFu);
	return dir_entry.dirblock4mb.getBase(lin_page);
}

/* With PAE a present entry with a reserved bit set gives a page fault with bit 3 of the error code: bits 63-36 (Opteron:
 * 63-40), and bits 20-13 of a 2 MB page. Bit 63 is NX (no execute) if EFER.NXE is set. */
static INLINE bool HasReservedBits(const X86PageEntry &entry,const PhysPt64 addr,const bool large) {
	return do_pae && ((PT_Read(addr + 4u) & (do_nxe ? 0x7FFFFFFFu : 0xFFFFFFFFu) & ~PhysHighMask()) != 0 || (large && (entry.load & 0x1FE000u) != 0));
}

/* No instruction may be fetched from the pages of this entry */
static INLINE bool IsNoExecute(const PhysPt64 addr) {
	return GCC_UNLIKELY(do_nxe) && do_pae && (PT_Read(addr + 4u) & 0x80000000u) != 0;
}

/* Bit 4 of the error code while PAGING_CheckFetch() reads a byte: the page handler that raises a page fault takes it.
 * It is 0 for all other accesses. */
static Bitu paging_fetch_error = 0;

static INLINE Bitu TakeFetchError(void) {
	const Bitu e = paging_fetch_error;
	paging_fetch_error = 0;
	return e;
}

/* The entries for a linear address, for the debugger. Returns false if paging is off. */
bool PAGING_GetEntries(const LinearPt lin_addr,uint64_t &dir,uint64_t &table,bool &large) {
	dir = table = 0;
	large = false;
	if (!paging.enabled) return false;

	const PhysPt64 dir_addr = GetPageDirectoryEntryAddr(lin_addr);
	X86PageEntry d;
	d.load = ReadDirEntry(lin_addr,dir_addr);
	dir = d.load;
	if (do_pae) dir |= (uint64_t)PT_Read(dir_addr + 4u) << 32u;
	if (!d.dirblock.p) return true;
	large = IsLargePage(d);
	if (!large) {
		const PhysPt64 table_addr = GetPageTableEntryAddr(lin_addr,d,dir_addr);
		table = PT_Read(table_addr);
		if (do_pae) table |= (uint64_t)PT_Read(table_addr + 4u) << 32u;
	}
	return true;
}

/* CR3 points to four PDPTEs with PAE: loading CR3, or turning paging or PAE on, is #GP if a present one has reserved
 * bits set (bits 1, 2, 5 to 8 and 63 to 36, Opteron: 63 to 40) */
bool PAGING_CheckPDPTEs(const uint32_t cr3) {
	for (unsigned int i=0;i < 4;i++) {
		const PhysPt addr = (cr3 & ~0x1Fu) + i * 8u;
		const uint32_t lo = phys_readd(addr);
		if ((lo & 1u) && ((lo & 0x1E6u) != 0 || (phys_readd(addr + 4u) & ~PhysHighMask()) != 0)) return false;
	}
	return true;
}

bool use_dynamic_core_with_paging = false; /* allow dynamic core even with paging (AT YOUR OWN RISK!!!!) */
bool auto_determine_dynamic_core_paging = false; /* enable use_dynamic_core_with_paging when paging is enabled */
bool dosbox_allow_nonrecursive_page_fault = false;	/* when set, do nonrecursive mode (when executing instruction) */

void PAGING_PageFault(PhysPt lin_addr,Bitu page_addr,Bitu faultcode) {
	/* Save the state of the cpu cores */
	LazyFlags old_lflags;
	memcpy(&old_lflags,&lflags,sizeof(LazyFlags));
	CPU_Decoder * old_cpudecoder;
	old_cpudecoder=cpudecoder;
	if (pf_queue.used == 0) pf_outer_decoder=old_cpudecoder;
	cpudecoder=&PageFaultCore;
	paging.cr2=lin_addr;
	PF_Entry * entry=&pf_queue.entries[pf_queue.used++];
	LOG(LOG_PAGING,LOG_NORMAL)("PageFault at %lX type [%lx] queue %d",(unsigned long)lin_addr,(unsigned long)faultcode,(int)pf_queue.used);
//	LOG_MSG("EAX:%04X ECX:%04X EDX:%04X EBX:%04X",reg_eax,reg_ecx,reg_edx,reg_ebx);
//	LOG_MSG("CS:%04X EIP:%08X SS:%04x SP:%08X",SegValue(cs),reg_eip,SegValue(ss),reg_esp);
	entry->cs=SegValue(cs);
	entry->eip=reg_eip;
	entry->page_addr=page_addr;/*misnamed: this is the physical memory address of the page table entry to update/check */
	entry->mpl=cpu.mpl;
	PF_SaveStack();
	cpu.mpl=3;

	CPU_Exception(EXCEPTION_PF,faultcode);
#if C_DEBUG
//	DEBUG_EnableDebugger();
#endif
	PAGING_RunFaultHandler(old_cpudecoder);
	if (pf_queue.used) pf_queue.used--;
	LOG(LOG_PAGING,LOG_NORMAL)("Left PageFault for %lx queue %d",(unsigned long)lin_addr,(int)pf_queue.used);
	memcpy(&lflags,&old_lflags,sizeof(LazyFlags));
	cpudecoder=old_cpudecoder;
//	LOG_MSG("SS:%04x SP:%08X",SegValue(ss),reg_esp);
}

// PAGING_NewPageFault
// lin_addr, page_addr: the linear and page address the fault happened at
// prepare_only: true in case the calling core handles the fault, else the PageFaultCore does
// NTS: page_addr is misnamed, it is the physical memory address of the page table entry to update/check.
//      furthermore for 4MB pages it is the page directory entry representing the 4MB page.
static void PAGING_NewPageFault(PhysPt lin_addr, Bitu page_addr, bool prepare_only, Bitu faultcode) {
	paging.cr2=lin_addr;
	//LOG_MSG("FAULT q%d, code %x",  pf_queue.used, faultcode);
	//PrintPageInfo("FA+",lin_addr,faultcode, prepare_only);

	if (prepare_only) {
		cpu.exception.which = EXCEPTION_PF;
		cpu.exception.error = faultcode;
	} else if (dosbox_allow_nonrecursive_page_fault) {
		throw GuestPageFaultException(lin_addr,page_addr,faultcode);
	} else {
		// Save the state of the cpu cores
		LazyFlags old_lflags;
		memcpy(&old_lflags,&lflags,sizeof(LazyFlags));
		CPU_Decoder * old_cpudecoder;
		old_cpudecoder=cpudecoder;
		if (pf_queue.used == 0) pf_outer_decoder=old_cpudecoder;
		cpudecoder=&PageFaultCore;
		LOG(LOG_PAGING,LOG_NORMAL)("Recursive PageFault for %lx used=%d",(unsigned long)lin_addr,(int)pf_queue.used);
		if (pf_queue.used >= PF_QUEUESIZE) E_Exit("PF queue overrun.");
		if (pf_queue.used != 0) LOG_MSG("Warning: PAGING_NewPageFault() more than one level, now using level %d\n",(int)pf_queue.used+1);
		PF_Entry * entry=&pf_queue.entries[pf_queue.used++];
		entry->cs=SegValue(cs);
		entry->eip=reg_eip;
		entry->page_addr=page_addr;
		entry->mpl=cpu.mpl;
		PF_SaveStack();
		cpu.mpl=3;
		CPU_Exception(EXCEPTION_PF,faultcode);
		PAGING_RunFaultHandler(old_cpudecoder);
		if (pf_queue.used) pf_queue.used--;
		memcpy(&lflags,&old_lflags,sizeof(LazyFlags));
		cpudecoder=old_cpudecoder;
	}
}

class PageFoilHandler : public PageHandler {
private:
	void work(PhysPt addr) {
		const PageNum lin_page = PageNum(addr >> 12u);
		const PageNum phys_page = PageNum(paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR);
		X86PageEntry dir_entry, table_entry;
			
		// set the page dirty in the tlb
		paging.tlb.phys_page[lin_page] |= PHYSPAGE_DIRTY;

		// mark the page table entry dirty
		const PhysPt64 dirEntryAddr = GetPageDirectoryEntryAddr(addr);
		dir_entry.load = ReadDirEntry(addr,dirEntryAddr);
		if (!dir_entry.dirblock.p) E_Exit("PageFoilHandler unexpected directory entry not present (line %d)",__LINE__);

		if (IsLargePage(dir_entry)) {
			// for debugging...
			if (GetLargePageBase(dir_entry,dirEntryAddr,lin_page) != phys_page)
				E_Exit("PageFoilHandler unexpected page address changed from TLB copy (line %d)",__LINE__);

			// set the dirty bit
			if (!dir_entry.block.d) {
				dir_entry.block.d = 1;
				PT_Write(dirEntryAddr,dir_entry.load);
			}
		}
		else {
			const PhysPt64 tableEntryAddr = GetPageTableEntryAddr(addr, dir_entry, dirEntryAddr);
			table_entry.load = PT_Read(tableEntryAddr);
			if (!table_entry.block.p) E_Exit("PageFoilHandler unexpecteed table entry not present (line %d)",__LINE__);

			// for debugging...
			if (GetEntryBase(table_entry,tableEntryAddr) != phys_page)
				E_Exit("PageFoilHandler unexpected page address changed from TLB copy (line %d)",__LINE__);

			// this can happen when the same page table is used at two different
			// page directory entries / linear locations (WfW311)
			// if (table_entry.block.d) E_Exit("% 8x Already dirty!!",table_entry.load);

			// set the dirty bit
			if (!table_entry.block.d) {
				table_entry.block.d = 1;
				PT_Write(tableEntryAddr,table_entry.load);
			}
		}

		// replace this handler with the real thing
		PageHandler* const handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_WRITEABLE)
			paging.tlb.write[lin_page] = handler->GetHostWritePt(phys_page) - (lin_page << 12);
		else
			paging.tlb.write[lin_page] = nullptr;

		paging.tlb.writehandler[lin_page] = handler;
		if (GCC_UNLIKELY(dbg_npages != 0)) PAGING_DebugReapply();
	}

	void read() {
		E_Exit("The page foiler shouldn't be read.");
	}
public:
	PageFoilHandler() : PageHandler(PFLAG_INIT|PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override {(void)addr;read();return 0;}
	uint16_t readw(PhysPt addr) override {(void)addr;read();return 0;}
	uint32_t readd(PhysPt addr) override {(void)addr;read();return 0;}

	void writeb(PhysPt addr,uint8_t val) override {
		work(addr);
		// execute the write:
		// no need to care about mpl because we won't be entered
		// if write isn't allowed
		mem_writeb(addr,val);
	}
	void writew(PhysPt addr,uint16_t val) override {
		work(addr);
		mem_writew(addr,val);
	}
	void writed(PhysPt addr,uint32_t val) override {
		work(addr);
		mem_writed(addr,val);
	}

	bool readb_checked(PhysPt addr, uint8_t * val) override {(void)addr;(void)val;read();return true;}
	bool readw_checked(PhysPt addr, uint16_t * val) override {(void)addr;(void)val;read();return true;}
	bool readd_checked(PhysPt addr, uint32_t * val) override {(void)addr;(void)val;read();return true;}

	bool writeb_checked(PhysPt addr,uint8_t val) override {
		work(addr);
		mem_writeb(addr,val);
		return false;
	}
	bool writew_checked(PhysPt addr,uint16_t val) override {
		work(addr);
		mem_writew(addr,val);
		return false;
	}
	bool writed_checked(PhysPt addr,uint32_t val) override {
		work(addr);
		mem_writed(addr,val);
		return false;
	}
};

class ExceptionPageHandler : public PageHandler {
private:
	PageHandler* getHandler(PhysPt addr) {
		const PageNum lin_page = PageNum(addr >> 12u);
		const PageNum phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* const handler = MEM_GetPageHandler(phys_page);
		return handler;
	}

	/* The TLB entry does not allow the access. Do the page tables give other rights by now?
	 *
	 * A guest may give a page more rights without INVLPG: before the CPU reports a page fault, it drops the
	 * TLB entry and reads the page tables again (AMD64 Architecture Programmer's Manual, volume 2, "Page
	 * Faults" and "Invalidation of Table Entry Upgrades"; Intel allows the page fault, but it is rare).
	 * Windows 10 does so: it makes a page of the compressed memory writable and writes to it at once, and
	 * stopped with the blue screen PAGE_FAULT_IN_NONPAGED_AREA. First Encounters on a 486 relies on the
	 * small TLB, 32 entries: it changes the rights and does not clear the TLB either.
	 *
	 * If so, the caller clears the TLB and repeats the access, which reads the page tables and raises the
	 * right page fault if there still is one. */
	bool tables_changed(PhysPt addr) {
		const uint8_t old_attribs = uint8_t(paging.tlb.phys_page[addr>>12] >> PHYSPAGE_ACCESS_BITS_SHIFT);
		X86PageEntry dir_entry, table_entry;

		const PhysPt64 dirEntryAddr = GetPageDirectoryEntryAddr(addr);
		dir_entry.load = ReadDirEntry(addr,dirEntryAddr);
		if (!dir_entry.dirblock.p) return true;
		if (IsLargePage(dir_entry)) return page_access_bits(dir_entry) != old_attribs;

		table_entry.load = PT_Read(GetPageTableEntryAddr(addr, dir_entry, dirEntryAddr));
		if (!table_entry.block.p) return true;
		return page_access_bits(dir_entry, table_entry) != old_attribs;
	}

	void Exception(PhysPt addr, bool writing, bool checked) {
		//PrintPageInfo("XCEPT",addr,writing, checked);
		//LOG_MSG("XCEPT LIN% 8x wr%d, ch%d, cpl%d, mpl%d",addr, writing, checked, cpu.cpl, cpu.mpl);
		const Bitu fetch = TakeFetchError();
		PhysPt64 tableaddr = 0;
		if (!checked) {
			X86PageEntry dir_entry;
			const PhysPt64 dirEntryAddr = GetPageDirectoryEntryAddr(addr);
			dir_entry.load = ReadDirEntry(addr,dirEntryAddr);
			if (!dir_entry.dirblock.p) E_Exit("Undesired situation 1 in exception handler.");

			if (IsLargePage(dir_entry)) {
				// 4MB PSE page: the entry to update/check is the page directory entry itself (see PAGING_NewPageFault)
				tableaddr = dirEntryAddr;
			} else {
				// page table entry
				tableaddr = GetPageTableEntryAddr(addr, dir_entry, dirEntryAddr);
			}
			//Bitu d_index=(addr >> 12) >> 10;
			//tableaddr=(paging.base.page<<12) | (d_index<<2);
		} 
		PAGING_NewPageFault(addr, tableaddr, checked,
			1u | (writing ? 2u : 0u) | (((cpu.cpl&cpu.mpl) == 3u) ? 4u : 0u) | fetch);
		
		PAGING_ClearTLB(); // TODO got a better idea?
	}

	uint8_t readb_through(PhysPt addr) {
		Bitu lin_page = addr >> 12;
		uint32_t phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_READABLE) {
			return host_readb(handler->GetHostReadPt(phys_page) + (addr&0xfff));
		}
		else return handler->readb(addr);
	}
	uint16_t readw_through(PhysPt addr) {
		Bitu lin_page = addr >> 12;
		uint32_t phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_READABLE) {
			return host_readw(handler->GetHostReadPt(phys_page) + (addr&0xfff));
		}
		else return handler->readw(addr);
	}
	uint32_t readd_through(PhysPt addr) {
		Bitu lin_page = addr >> 12;
		uint32_t phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_READABLE) {
			return host_readd(handler->GetHostReadPt(phys_page) + (addr&0xfff));
		}
		else return handler->readd(addr);
	}

	void writeb_through(PhysPt addr, uint8_t val) {
		Bitu lin_page = addr >> 12;
		uint32_t phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_WRITEABLE) {
			return host_writeb(handler->GetHostWritePt(phys_page) + (addr&0xfff), val);
		}
		else return handler->writeb(addr, val);
	}

	void writew_through(PhysPt addr, uint16_t val) {
		Bitu lin_page = addr >> 12;
		uint32_t phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_WRITEABLE) {
			return host_writew(handler->GetHostWritePt(phys_page) + (addr&0xfff), val);
		}
		else return handler->writew(addr, val);
	}

	void writed_through(PhysPt addr, uint32_t val) {
		Bitu lin_page = addr >> 12;
		uint32_t phys_page = paging.tlb.phys_page[lin_page] & PHYSPAGE_ADDR;
		PageHandler* handler = MEM_GetPageHandler(phys_page);
		if (handler->getFlags() & PFLAG_WRITEABLE) {
			return host_writed(handler->GetHostWritePt(phys_page) + (addr&0xfff), val);
		}
		else return handler->writed(addr, val);
	}

public:
	ExceptionPageHandler() : PageHandler(PFLAG_INIT|PFLAG_NOCODE) {}
	/* after Exception the guest has handled the page fault (recursive mode): the access is repeated */
	uint8_t readb(PhysPt addr) override {
		// access type is supervisor mode (temporary)
		// we are always allowed to read in superuser mode
		// so get the handler and address and read it
		if (!cpu.mpl) return readb_through(addr);

		if (tables_changed(addr)) PAGING_ClearTLB();
		else Exception(addr, false, false);
		return mem_readb(addr);
	}
	uint16_t readw(PhysPt addr) override {
		// access type is supervisor mode (temporary)
		// we are always allowed to read in superuser mode
		// so get the handler and address and read it
		if (!cpu.mpl) return readw_through(addr);

		if (tables_changed(addr)) PAGING_ClearTLB();
		else Exception(addr, false, false);
		return mem_readw(addr);
	}
	uint32_t readd(PhysPt addr) override {
		// access type is supervisor mode (temporary)
		// we are always allowed to read in superuser mode
		// so get the handler and address and read it
		if (!cpu.mpl) return readd_through(addr);

		if (tables_changed(addr)) PAGING_ClearTLB();
		else Exception(addr, false, false);
		return mem_readd(addr);
	}
	void writeb(PhysPt addr,uint8_t val) override {
		// TODO Exception on a KR-page?
		if (!cpu.mpl) {
			writeb_through(addr, val);
			return;
		}

		if (tables_changed(addr)) PAGING_ClearTLB();
		else Exception(addr, true, false);
		mem_writeb(addr, val);
	}
	void writew(PhysPt addr,uint16_t val) override {
		// TODO Exception on a KR-page?
		if (!cpu.mpl) {
			writew_through(addr, val);
			return;
		}

		if (tables_changed(addr)) PAGING_ClearTLB();
		else Exception(addr, true, false);
		mem_writew(addr, val);
	}
	void writed(PhysPt addr,uint32_t val) override {
		// TODO Exception on a KR-page?
		if (!cpu.mpl) {
			writed_through(addr, val);
			return;
		}

		if (tables_changed(addr)) PAGING_ClearTLB();
		else Exception(addr, true, false);
		mem_writed(addr, val);
	}
	// returning true means an exception was triggered for these _checked functions
	bool readb_checked(PhysPt addr, uint8_t * val) override {
		if (tables_changed(addr)) {
			PAGING_ClearTLB();
			return mem_readb_checked(addr, val);
		}
		Exception(addr, false, true);
		return true;
	}
	bool readw_checked(PhysPt addr, uint16_t * val) override {
		if (tables_changed(addr)) {
			PAGING_ClearTLB();
			return mem_readw_checked(addr, val);
		}
		Exception(addr, false, true);
		return true;
	}
	bool readd_checked(PhysPt addr, uint32_t * val) override {
		if (tables_changed(addr)) {
			PAGING_ClearTLB();
			return mem_readd_checked(addr, val);
		}
		Exception(addr, false, true);
		return true;
	}
	bool writeb_checked(PhysPt addr, uint8_t val) override {
		if (tables_changed(addr)) {
			PAGING_ClearTLB();
			return mem_writeb_checked(addr, val);
		}
		Exception(addr, true, true);
		return true;
	}
	bool writew_checked(PhysPt addr, uint16_t val) override {
		if (tables_changed(addr)) {
			PAGING_ClearTLB();
			return mem_writew_checked(addr, val);
		}
		Exception(addr, true, true);
		return true;
	}
	bool writed_checked(PhysPt addr, uint32_t val) override {
		if (tables_changed(addr)) {
			PAGING_ClearTLB();
			return mem_writed_checked(addr, val);
		}
		Exception(addr, true, true);
		return true;
	}
};

static void PAGING_LinkPageNew(PageNum lin_page, PageNum phys_page, const uint8_t linkmode, bool dirty, bool nx);

static INLINE void InitPageCheckPresence(PhysPt lin_addr,bool writing,X86PageEntry& table,X86PageEntry& entry) {
retry: /* the page may still not be present when the guest returns from its handler */
	const PhysPt64 table_addr=GetPageDirectoryEntryAddr(lin_addr);
	table.load=ReadDirEntry(lin_addr,table_addr);
	if (!table.block.p) {
		LOG(LOG_PAGING,LOG_NORMAL)("NP Table");
		PAGING_PageFault(lin_addr,table_addr,
			(writing?0x02:0x00) | (((cpu.cpl&cpu.mpl)==0)?0x00:0x04));
		goto retry;
	}

	if (IsLargePage(table)) { // 4MB PSE page
		entry.load=0;
	}
	else {
		const PhysPt64 entry_addr=GetPageTableEntryAddr(lin_addr,table,GetPageDirectoryEntryAddr(lin_addr));
		entry.load=PT_Read(entry_addr);
		if (!entry.block.p) {
//			LOG(LOG_PAGING,LOG_NORMAL)("NP Page");
			PAGING_PageFault(lin_addr,entry_addr,
				(writing?0x02:0x00) | (((cpu.cpl&cpu.mpl)==0)?0x00:0x04));
			goto retry;
		}
	}
}

static INLINE bool InitPageCheckPresence_CheckOnly(PhysPt lin_addr,bool writing,X86PageEntry& table,X86PageEntry& entry) {
	const PhysPt64 table_addr=GetPageDirectoryEntryAddr(lin_addr);
	table.load=ReadDirEntry(lin_addr,table_addr);
	if (!table.block.p) {
		paging.cr2=lin_addr;
		cpu.exception.which=EXCEPTION_PF;
		cpu.exception.error=(writing?0x02:0x00) | (((cpu.cpl&cpu.mpl)==0)?0x00:0x04);
		return false;
	}

	if (IsLargePage(table)) { // 4MB PSE page
		entry.load=0;
	}
	else {
		const PhysPt64 entry_addr=GetPageTableEntryAddr(lin_addr,table,GetPageDirectoryEntryAddr(lin_addr));
		entry.load=PT_Read(entry_addr);
		if (!entry.block.p) {
			paging.cr2=lin_addr;
			cpu.exception.which=EXCEPTION_PF;
			cpu.exception.error=(writing?0x02:0x00) | (((cpu.cpl&cpu.mpl)==0)?0x00:0x04);
			return false;
		}
	}

	return true;
}

// check if a user-level memory access would trigger a privilege page fault
static INLINE bool InitPage_CheckUseraccess(Bitu u1,Bitu u2) {
	switch (CPU_ArchitectureType) {
	case CPU_ARCHTYPE_MIXED:
	case CPU_ARCHTYPE_386:
		return ((u1)==0) && ((u2)==0);
	default: /* 486 and later */
		return ((u1)==0) || ((u2)==0);
	}
}

class NewInitPageHandler : public PageHandler {
public:
	NewInitPageHandler() : PageHandler(PFLAG_INIT|PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override {
		InitPage(addr, false, false);
		return mem_readb(addr);
	}
	uint16_t readw(PhysPt addr) override {
		InitPage(addr, false, false);
		return mem_readw(addr);
	}
	uint32_t readd(PhysPt addr) override {
		InitPage(addr, false, false);
		return mem_readd(addr);
	}
	void writeb(PhysPt addr,uint8_t val) override {
		InitPage(addr, true, false);
		mem_writeb(addr,val);
	}
	void writew(PhysPt addr,uint16_t val) override {
		InitPage(addr, true, false);
		mem_writew(addr,val);
	}
	void writed(PhysPt addr,uint32_t val) override {
		InitPage(addr, true, false);
		mem_writed(addr,val);
	}

	bool readb_checked(PhysPt addr, uint8_t * val) override {
		if (InitPage(addr, false, true)) return true;
		*val=mem_readb(addr);
			return false;
		}
	bool readw_checked(PhysPt addr, uint16_t * val) override {
		if (InitPage(addr, false, true)) return true;
		*val=mem_readw(addr);
		return false;
	}
	bool readd_checked(PhysPt addr, uint32_t * val) override {
		if (InitPage(addr, false, true)) return true;
		*val=mem_readd(addr);
			return false;
		}
	bool writeb_checked(PhysPt addr,uint8_t val) override {
		if (InitPage(addr, true, true)) return true;
		mem_writeb(addr,val);
		return false;
	}
	bool writew_checked(PhysPt addr,uint16_t val) override {
		if (InitPage(addr, true, true)) return true;
		mem_writew(addr,val);
			return false;
		}
	bool writed_checked(PhysPt addr,uint32_t val) override {
		if (InitPage(addr, true, true)) return true;
		mem_writed(addr,val);
		return false;
	}
	bool InitPage(PhysPt lin_addr, bool writing, bool prepare_only) {
		const PageNum lin_page = PageNum(lin_addr >> 12);
		PageNum phys_page;
		const Bitu fetch = TakeFetchError();

		if (paging.enabled) {
initpage_retry:
			X86PageEntry dir_entry, table_entry;
			const bool isUser = (((cpu.cpl & cpu.mpl)==3)? true:false);

			// Read the paging stuff, throw not present exceptions if needed
			// and find out how the page should be mapped
			const PhysPt64 dirEntryAddr = GetPageDirectoryEntryAddr(lin_addr);
			// Range check to avoid emulator segfault: phys_readd() reads from MemBase+addr and does NOT range check.
			// Needed to avoid segfault when running 1999 demo "Void Main" in a bootable Windows 95 image in pure DOS mode.
			// 2024/12/22: phys_readx() does range checking now
			dir_entry.load = ReadDirEntry(lin_addr,dirEntryAddr);

			if (!dir_entry.dirblock.p) {
				// table pointer is not present, do a page fault
				PAGING_NewPageFault(lin_addr, dirEntryAddr, prepare_only,
					(writing ? 2u : 0u) | (isUser ? 4u : 0u) | fetch);

				if (prepare_only) return true;
				else goto initpage_retry; // TODO maybe E_Exit after a few loops
			}

			if (HasReservedBits(dir_entry, dirEntryAddr, dir_entry.dirblock.ps)) {
				PAGING_NewPageFault(lin_addr, dirEntryAddr, prepare_only,
					9u | (writing ? 2u : 0u) | (isUser ? 4u : 0u) | fetch);

				if (prepare_only) return true;
				else goto initpage_retry;
			}

			if (IsLargePage(dir_entry)) { // 4MB PSE page, or 2MB with PAE
				const uint8_t result = page_access_bits(dir_entry);

				// Access rights check, as for 4KB pages below: raise the protection fault here, before
				// the accessed/dirty bits are set (the CPU doesn't set them on a faulting access).
				const uint8_t ft_index = result | (writing ? 8u : 0u) | (isUser ? 4u : 0u) | (paging.wp ? 16u : 0u);

				const bool nx = IsNoExecute(dirEntryAddr);

				if (GCC_UNLIKELY(fault_table[ft_index] || (nx && fetch))) {
					PAGING_NewPageFault(lin_addr, dirEntryAddr, prepare_only,
						1u | (writing ? 2u : 0u) | (isUser ? 4u : 0u) | fetch);

					if (prepare_only) return true;
					else goto initpage_retry; // unlikely to happen?
				}

				// save load to see if it changed later
				const uint32_t dir_load = dir_entry.load;

				// if we are writing we can set it right here to save some CPU
				if (writing) dir_entry.dirblock4mb.d = 1;

				// set page accessed
				dir_entry.dirblock4mb.a = 1;

				// update if needed
				if (dir_load != dir_entry.load)
					PT_Write(dirEntryAddr, dir_entry.load);

				// if the page isn't dirty and we are reading we need to map the foiler
				// (dirty = false)
				const bool dirty = dir_entry.dirblock4mb.d ? true : false;

				/* LOG_MSG("INITPSE lin=0x%x phys=0x%lx base22=0x%x base32=0x%x",
					(unsigned int)lin_addr,
					(unsigned long)(((dir_entry.dirblock4mb.base22<<10ul)|((dir_entry.dirblock4mb.base32&enable_pse_extmask)<<20ul)|(lin_page&0x3FFul))<<12ul),
					(unsigned int)dir_entry.dirblock4mb.base22,
					(unsigned int)dir_entry.dirblock4mb.base32); */
				// finally install the new page
				PAGING_LinkPageNew(lin_page, GetLargePageBase(dir_entry, dirEntryAddr, lin_page), result, dirty, nx);
			}
			else {
				const PhysPt64 tableEntryAddr = GetPageTableEntryAddr(lin_addr, dir_entry, dirEntryAddr);
				// Range check to avoid emulator segfault: phys_readd() reads from MemBase+addr and does NOT range check.
				// 2024/12/22: phys_readx() does range checking now
				table_entry.load = PT_Read(tableEntryAddr);

				// set page table accessed (IA manual: A is set whenever the entry is 
				// used in a page translation)
				if (!dir_entry.dirblock.a) {
					dir_entry.dirblock.a = 1;
					PT_Write(dirEntryAddr, dir_entry.load);
				}

				if (!table_entry.block.p) {
					// physpage pointer is not present, do a page fault
					PAGING_NewPageFault(lin_addr, tableEntryAddr, prepare_only,
						(writing ? 2u : 0u) | (isUser ? 4u : 0u) | fetch);

					if (prepare_only) return true;
					else goto initpage_retry;
				}
				//PrintPageInfo("INI",lin_addr,writing,prepare_only);

				if (HasReservedBits(table_entry, tableEntryAddr, false)) {
					PAGING_NewPageFault(lin_addr, tableEntryAddr, prepare_only,
						9u | (writing ? 2u : 0u) | (isUser ? 4u : 0u) | fetch);

					if (prepare_only) return true;
					else goto initpage_retry;
				}

				const uint8_t result = page_access_bits(dir_entry, table_entry);

				// If a page access right exception occurs we shouldn't change a or d
				// I'd prefer running into the prepared exception handler but we'd need
				// an additional handler that sets the 'a' bit - idea - foiler read?
				const uint8_t ft_index = result | (writing ? 8u : 0u) | (isUser ? 4u : 0u) | (paging.wp ? 16u : 0u);

				const bool nx = IsNoExecute(dirEntryAddr) || IsNoExecute(tableEntryAddr);

				if (GCC_UNLIKELY(fault_table[ft_index] || (nx && fetch))) {
					// exception error code format: 
					// bit0 - protection violation, bit1 - writing, bit2 - user mode, bit4 - instruction fetch
					PAGING_NewPageFault(lin_addr, tableEntryAddr, prepare_only,
						1u | (writing ? 2u : 0u) | (isUser ? 4u : 0u) | fetch);

					if (prepare_only) return true;
					else goto initpage_retry; // unlikely to happen?
				}

				// save load to see if it changed later
				const uint32_t table_load = table_entry.load;

				// if we are writing we can set it right here to save some CPU
				if (writing) table_entry.block.d = 1;

				// set page accessed
				table_entry.block.a = 1;

				// update if needed
				if (table_load != table_entry.load)
					PT_Write(tableEntryAddr, table_entry.load);

				// if the page isn't dirty and we are reading we need to map the foiler
				// (dirty = false)
				const bool dirty = table_entry.block.d? true:false;
				/*
				   LOG_MSG("INIT  %s LIN% 8x PHYS% 5x wr%x ch%x wp%x d%x c%x m%x a%x [%x/%x/%x]",
				   mtr[result], lin_addr, table_entry.block.base,
				   writing, prepare_only, paging.wp,
				   dirty, cpu.cpl, cpu.mpl,
				   ((dir_entry.load<<1)&0xc) | ((table_entry.load>>1)&0x3),
				   dirEntryAddr, tableEntryAddr, table_entry.load);
				   */
				// finally install the new page
				PAGING_LinkPageNew(lin_page, GetEntryBase(table_entry, tableEntryAddr), result, dirty, nx);
			}

		} else { // paging off
			if (lin_page < LINK_START) phys_page = paging.firstmb[lin_page];
			else phys_page = lin_page;
			PAGING_LinkPage(lin_page,phys_page);
		}
		return false;
	}
	void InitPageForced(LinearPt lin_addr) {
		const PageNum lin_page = PageNum(lin_addr >> 12);
		PageNum phys_page;

		if (paging.enabled) {
			X86PageEntry table, entry;

			InitPageCheckPresence((PhysPt)lin_addr,false,table,entry);
			const PhysPt64 dir_addr = GetPageDirectoryEntryAddr(lin_addr);
			const PhysPt64 table_addr = IsLargePage(table) ? dir_addr : GetPageTableEntryAddr(lin_addr,table,dir_addr);

			if (!table.block.a) {
				table.block.a=1;		//Set access
				PT_Write(dir_addr,table.load);
			}

			if (IsLargePage(table)) { // 4MB PSE page
				phys_page = GetLargePageBase(table,dir_addr,lin_page);
			}
			else {
				if (!entry.block.a) {
					entry.block.a=1;					//Set access
					PT_Write(table_addr,entry.load);
				}
				phys_page = GetEntryBase(entry,table_addr);
			}
			// maybe use read-only page here if possible
		} else {
			if (lin_page < LINK_START) phys_page = paging.firstmb[lin_page];
			else phys_page = lin_page;
		}
		PAGING_LinkPage(lin_page,phys_page);
	}
};

bool PAGING_MakePhysPage(PageNum &page) {
	// page is the linear address on entry
	if (paging.enabled) {
		// check the page directory entry for this address
		X86PageEntry dir_entry;
		const PhysPt64 dir_addr = GetPageDirectoryEntryAddr((PhysPt)(page<<12));
		dir_entry.load = ReadDirEntry((PhysPt)(page<<12),dir_addr);
		if (!dir_entry.dirblock.p) return false;

		if (IsLargePage(dir_entry)) {
			// return it
			page = GetLargePageBase(dir_entry,dir_addr,page);
		}
		else {
			// check the page table entry
			X86PageEntry tbl_entry;
			const PhysPt64 tbl_addr = GetPageTableEntryAddr((PhysPt)(page<<12), dir_entry, dir_addr);
			tbl_entry.load = PT_Read(tbl_addr);
			if (!tbl_entry.block.p) return false;

			// return it
			page = GetEntryBase(tbl_entry,tbl_addr);
		}
	} else {
		if (page < LINK_START) page = paging.firstmb[page];
		//Else keep it the same
	}
	return true;
}

static NewInitPageHandler init_page_handler;

/* Raise the page fault a write of len (1-4) bytes to this address causes, if any, without writing. INS has to check
 * its destination before it reads the I/O port: the data read would be lost if the write faults, and the port is
 * read again when the instruction is restarted. */
void PAGING_PrepareWrite(const LinearPt address,const unsigned int len) {
	if (!paging.enabled) return;

	const LinearPt last = address + len - 1u;
	for (LinearPt a = address;;a = last) {
		if (get_tlb_write(a) == 0 && (get_tlb_writehandler(a)->getFlags() & PFLAG_INIT))
			init_page_handler.InitPage((PhysPt)a,true,false);
		if ((a >> 12u) == (last >> 12u)) break;
	}
}

/* Debug register data breakpoints (DR0-DR3, see CPU_Debug_Run in cpu.cpp).
 * The TLB entries of a page that holds an enabled data breakpoint point to
 * this handler instead of directly to memory. It reports the access and then
 * does it through the handler or host pointer the page would have had. Only
 * those pages are slowed down, and only while the breakpoint is enabled. */
static struct DebugBPPage {
	PageNum		page;
	HostPt		rd,wr;
	PageHandler	*rh,*wh;
} dbg_pages[4];

static DebugBPPage *PAGING_DebugFind(const PhysPt addr) {
	const PageNum page = addr >> 12u;

	for (unsigned int i=0;i < dbg_npages;i++) {
		if (dbg_pages[i].page == page) return &dbg_pages[i];
	}
	return nullptr;
}

class DebugBPPageHandler : public PageHandler {
public:
	DebugBPPageHandler() {
		flags=PFLAG_NOCODE;
	}
	uint8_t readb(PhysPt addr) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,1,false);
		return d->rd ? host_readb(d->rd+addr) : d->rh->readb(addr);
	}
	uint16_t readw(PhysPt addr) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,2,false);
		return d->rd ? host_readw(d->rd+addr) : d->rh->readw(addr);
	}
	uint32_t readd(PhysPt addr) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,4,false);
		return d->rd ? host_readd(d->rd+addr) : d->rh->readd(addr);
	}
	void writeb(PhysPt addr,uint8_t val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,1,true);
		if (d->wr) host_writeb(d->wr+addr,val); else d->wh->writeb(addr,val);
	}
	void writew(PhysPt addr,uint16_t val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,2,true);
		if (d->wr) host_writew(d->wr+addr,val); else d->wh->writew(addr,val);
	}
	void writed(PhysPt addr,uint32_t val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,4,true);
		if (d->wr) host_writed(d->wr+addr,val); else d->wh->writed(addr,val);
	}
	bool readb_checked(PhysPt addr,uint8_t * val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,1,false);
		if (d->rd) { *val = host_readb(d->rd+addr); return false; }
		return d->rh->readb_checked(addr,val);
	}
	bool readw_checked(PhysPt addr,uint16_t * val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,2,false);
		if (d->rd) { *val = host_readw(d->rd+addr); return false; }
		return d->rh->readw_checked(addr,val);
	}
	bool readd_checked(PhysPt addr,uint32_t * val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,4,false);
		if (d->rd) { *val = host_readd(d->rd+addr); return false; }
		return d->rh->readd_checked(addr,val);
	}
	bool writeb_checked(PhysPt addr,uint8_t val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,1,true);
		if (d->wr) { host_writeb(d->wr+addr,val); return false; }
		return d->wh->writeb_checked(addr,val);
	}
	bool writew_checked(PhysPt addr,uint16_t val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,2,true);
		if (d->wr) { host_writew(d->wr+addr,val); return false; }
		return d->wh->writew_checked(addr,val);
	}
	bool writed_checked(PhysPt addr,uint32_t val) override {
		const DebugBPPage *d = Find(addr);
		CPU_DebugDataAccess(addr,4,true);
		if (d->wr) { host_writed(d->wr+addr,val); return false; }
		return d->wh->writed_checked(addr,val);
	}
private:
	/* a page that is no longer watched cannot reach here: PAGING_DebugSetPages unlinks it */
	static const DebugBPPage *Find(const PhysPt addr) {
		const DebugBPPage *d = PAGING_DebugFind(addr);
		if (GCC_UNLIKELY(d == nullptr)) E_Exit("Debug breakpoint page handler: page %lx not watched",(unsigned long)(addr >> 12u));
		return d;
	}
};

static DebugBPPageHandler debugbp_handler;

/* wrap the TLB entries of the watched pages that are linked, after the paging code (re)installed them */
static void PAGING_DebugReapply(void) {
	PAGING_FetchCacheInvalidate();
	for (unsigned int i=0;i < dbg_npages;i++) {
		DebugBPPage &d = dbg_pages[i];

		if (paging.tlb.readhandler[d.page] != &debugbp_handler && paging.tlb.readhandler[d.page] != &init_page_handler) {
			d.rd = paging.tlb.read[d.page];
			d.rh = paging.tlb.readhandler[d.page];
			paging.tlb.read[d.page] = nullptr;
			paging.tlb.readhandler[d.page] = &debugbp_handler;
		}
		if (paging.tlb.writehandler[d.page] != &debugbp_handler && paging.tlb.writehandler[d.page] != &init_page_handler) {
			d.wr = paging.tlb.write[d.page];
			d.wh = paging.tlb.writehandler[d.page];
			paging.tlb.write[d.page] = nullptr;
			paging.tlb.writehandler[d.page] = &debugbp_handler;
		}
	}
}

void PAGING_UnlinkPages(PageNum lin_page,PageNum pages);

/* set the linear pages that hold an enabled data breakpoint (CPU_DebugRegsChanged) */
void PAGING_DebugSetPages(const uint32_t *pages,unsigned int count) {
	/* the old pages go back to normal, the new ones get wrapped when they are linked next */
	for (unsigned int i=0;i < dbg_npages;i++) PAGING_UnlinkPages(dbg_pages[i].page,1);
	dbg_npages = 0;
	for (unsigned int i=0;i < count && i < 4;i++) {
		if (pages[i] >= TLB_SIZE || PAGING_DebugFind((PhysPt)(pages[i] << 12u)) != nullptr) continue;
		dbg_pages[dbg_npages].page = pages[i];
		dbg_pages[dbg_npages].rd = dbg_pages[dbg_npages].wr = nullptr;
		dbg_pages[dbg_npages].rh = dbg_pages[dbg_npages].wh = &init_page_handler;
		dbg_npages++;
		PAGING_UnlinkPages(pages[i],1);
	}
}
static ExceptionPageHandler exception_handler;
static PageFoilHandler foiling_handler;

/* The read handler of a page that is mapped with NX set, in place of the page's own. The dynamic cores find translated
 * code by the read handler of its page, also in the generated code: with this one they never run code from the page, and
 * MakeCodePage() raises the page fault. Reads go directly to memory (tlb.read) if the page's handler allows that. */
class NoExecutePageHandler : public PageHandler {
public:
	NoExecutePageHandler() : PageHandler(PFLAG_NOCODE) {}
	uint8_t readb(PhysPt addr) override { return Handler(addr)->readb(addr); }
	uint16_t readw(PhysPt addr) override { return Handler(addr)->readw(addr); }
	uint32_t readd(PhysPt addr) override { return Handler(addr)->readd(addr); }
	bool readb_checked(PhysPt addr,uint8_t * val) override { return Handler(addr)->readb_checked(addr,val); }
	bool readw_checked(PhysPt addr,uint16_t * val) override { return Handler(addr)->readw_checked(addr,val); }
	bool readd_checked(PhysPt addr,uint32_t * val) override { return Handler(addr)->readd_checked(addr,val); }
private:
	static PageHandler *Handler(const PhysPt addr) {
		return MEM_GetPageHandler(PAGING_GetPhysicalPageNumber(addr));
	}
};

static NoExecutePageHandler nx_handler;

/* the read handler for a page whose TLB entry has phys_page set */
static INLINE PageHandler *ReadHandler(const PageNum lin_page,PageHandler * const handler) {
	return GCC_UNLIKELY(paging.tlb.phys_page[lin_page] & PHYSPAGE_NX) ? &nx_handler : handler;
}

bool PAGING_CheckFetch(const LinearPt lin_addr,const bool prepare_only) {
	if (!do_nxe || !do_pae || !paging.enabled) return false;

	for (;;) {
		if (!(get_tlb_readhandler(lin_addr)->getFlags() & PFLAG_INIT)) {
			if (!(paging.tlb.phys_page[lin_addr >> 12u] & PHYSPAGE_NX)) return false;

			/* The page was read before. A fault removes the translation from the TLB: the page tables may be others
			 * by now, with NX cleared and no INVLPG. The read below looks at them. */
			PAGING_ClearTLB();
		}

		/* not in the TLB, or not for this CPL */
		paging_fetch_error = 0x10;
		if (prepare_only) {
			uint8_t val;
			const bool fault = mem_readb_checked(lin_addr,&val);
			paging_fetch_error = 0;
			return fault;
		}
		mem_readb(lin_addr);
		paging_fetch_error = 0;
		/* the guest handled the page fault, if there was one (recursive mode): check again */
	}
}

uint32_t paging_fetch_page = 0xFFFFFFFFu;
HostPt paging_fetch_host = NULL;

Bitu PAGING_GetDirBase(void) {
	return paging.cr3;
}

void PAGING_InitTLB(void) {
	PAGING_FetchCacheInvalidate();
	for (Bitu i=0;i<TLB_SIZE;i++) {
		paging.tlb.read[i]=nullptr;
		paging.tlb.write[i]=nullptr;
		paging.tlb.readhandler[i]=&init_page_handler;
		paging.tlb.writehandler[i]=&init_page_handler;
	}
	paging.ur_links.used=0;
	paging.krw_links.used=0;
	paging.kr_links.used=0;
	paging.links.used=0;
}

uint32_t PAGING_ClearTLBCount = 0;

void PAGING_ClearTLB(void) {
	PAGING_ClearTLBCount++;
	PAGING_FetchCacheInvalidate();
//	LOG_MSG("CLEAR                          m% 4u, kr% 4u, krw% 4u, ur% 4u",
//		paging.links.used, paging.kro_links.used, paging.krw_links.used, paging.ure_links.used);

	uint32_t * entries=&paging.links.entries[0];
	for (;paging.links.used>0;paging.links.used--) {
		Bitu page=*entries++;
		paging.tlb.read[page]=nullptr;
		paging.tlb.write[page]=nullptr;
		paging.tlb.readhandler[page]=&init_page_handler;
		paging.tlb.writehandler[page]=&init_page_handler;
	}
	paging.ur_links.used=0;
	paging.krw_links.used=0;
	paging.kr_links.used=0;
	paging.links.used=0;
}

void PAGING_UnlinkPages(PageNum lin_page,PageNum pages) {
	PAGING_FetchCacheInvalidate();
	for (;pages>0;pages--) {
		paging.tlb.read[lin_page]=nullptr;
		paging.tlb.write[lin_page]=nullptr;
		paging.tlb.readhandler[lin_page]=&init_page_handler;
		paging.tlb.writehandler[lin_page]=&init_page_handler;
		lin_page++;
	}
}

void PAGING_MapPage(PageNum lin_page,PageNum phys_page) {
	PAGING_FetchCacheInvalidate();
	if (lin_page<LINK_START) {
		if (paging.firstmb[lin_page] != (uint32_t)phys_page)
			MEM_NotifyMapChange(MEM_MAPCHANGE_FIRSTMB,lin_page,1);
		paging.firstmb[lin_page]=(uint32_t)phys_page;
		paging.tlb.read[lin_page]=nullptr;
		paging.tlb.write[lin_page]=nullptr;
		paging.tlb.readhandler[lin_page]=&init_page_handler;
		paging.tlb.writehandler[lin_page]=&init_page_handler;
	} else {
		PAGING_LinkPage(lin_page,phys_page);
	}
}

static void PAGING_LinkPageNew(PageNum lin_page, PageNum phys_page, const uint8_t linkmode, bool dirty, bool nx) {
	PAGING_FetchCacheInvalidate();
	const uint8_t xlat_index = linkmode | (paging.wp? 8:0) | ((cpu.cpl==3)? 4:0);
	const uint8_t outcome = xlat_mapping[xlat_index];

	// get the physpage handler we are going to map 
	PageHandler * const handler = MEM_GetPageHandler(phys_page);
	const LinearPt lin_base = LinearPt(lin_page << 12);

	//NTS: phys_page is not used to index anything, however it must not use bits 31-30 used for other info. Stay within PHYSPAGE_ADDR.
	phys_page &= PHYSPAGE_ADDR;

//	LOG_MSG("MAPPG %s",lnm[outcome]);
	
	if (GCC_UNLIKELY(lin_page>=TLB_SIZE))
		E_Exit("Illegal page");
	if (GCC_UNLIKELY(paging.links.used>=PAGING_LINKS)) {
		LOG(LOG_PAGING,LOG_NORMAL)("Not enough paging links, resetting cache");
		PAGING_ClearTLB();
	}
	// re-use some of the unused bits in the phys_page variable
	// needed in the exception handler and foiler so they can replace themselves appropriately
	// bit31-30 ACMAP_
	// bit29	dirty
	// bit28	no execute
	// these bits are shifted off at the places paging.tlb.phys_page is read
	paging.tlb.phys_page[lin_page]= (uint32_t)(phys_page | (linkmode << 30u) | (dirty ? PHYSPAGE_DIRTY : 0) | (nx ? PHYSPAGE_NX : 0));
	switch(outcome) {
	case ACMAP_RW:
		// read
		if (handler->getFlags() & PFLAG_READABLE) paging.tlb.read[lin_page] = 
			handler->GetHostReadPt(phys_page)-lin_base;
		else
			paging.tlb.read[lin_page]=nullptr;
		paging.tlb.readhandler[lin_page]=ReadHandler(lin_page,handler);

		// write
		if (dirty) { // in case it is already dirty we don't need to check
			if (handler->getFlags() & PFLAG_WRITEABLE) paging.tlb.write[lin_page] = 
				handler->GetHostWritePt(phys_page)-lin_base;
			else
				paging.tlb.write[lin_page]=nullptr;
			paging.tlb.writehandler[lin_page]=handler;
		} else {
			paging.tlb.writehandler[lin_page]= &foiling_handler;
			paging.tlb.write[lin_page]=nullptr;
		}
		break;
	case ACMAP_RE:
		// read
		if (handler->getFlags() & PFLAG_READABLE) paging.tlb.read[lin_page] = 
			handler->GetHostReadPt(phys_page)-lin_base;
		else
			paging.tlb.read[lin_page]=nullptr;
		paging.tlb.readhandler[lin_page]=ReadHandler(lin_page,handler);
		// exception
		paging.tlb.writehandler[lin_page]= &exception_handler;
		paging.tlb.write[lin_page]=nullptr;
		break;
	case ACMAP_EE:
		paging.tlb.readhandler[lin_page]= &exception_handler;
		paging.tlb.writehandler[lin_page]= &exception_handler;
		paging.tlb.read[lin_page]=nullptr;
		paging.tlb.write[lin_page]=nullptr;
		break;
	}

	switch(linkmode) {
		case ACCESS_KR:
			paging.kr_links.entries[paging.kr_links.used++]=(uint32_t)lin_page;
			break;
		case ACCESS_KRW:
			paging.krw_links.entries[paging.krw_links.used++]= (uint32_t)lin_page;
			break;
		case ACCESS_UR:
			paging.ur_links.entries[paging.ur_links.used++]= (uint32_t)lin_page;
			break;
		case ACCESS_URW:	// with this access right everything is possible
			// thus no need to modify it on a us <-> sv switch
			break;
	}
	paging.links.entries[paging.links.used++]= (uint32_t)lin_page; // "master table"
	if (GCC_UNLIKELY(dbg_npages != 0)) PAGING_DebugReapply();
}

void PAGING_LinkPage(PageNum lin_page,PageNum phys_page) {
	PAGING_FetchCacheInvalidate();
	PageHandler * const handler = MEM_GetPageHandler(phys_page);
	const LinearPt lin_base = LinearPt(lin_page << 12);

	//NTS: phys_page is not used to index anything, however it must not use bits 31-30 used for other info. Stay within PHYSPAGE_ADDR.
	phys_page &= PHYSPAGE_ADDR;

	if (lin_page>=TLB_SIZE)
		return E_Exit("Illegal page");

	if (paging.links.used>=PAGING_LINKS) {
		LOG(LOG_PAGING,LOG_NORMAL)("Not enough paging links, resetting cache");
		PAGING_ClearTLB();
	}

	paging.tlb.phys_page[lin_page]= (uint32_t)phys_page;
	if (handler->getFlags() & PFLAG_READABLE) paging.tlb.read[lin_page]=handler->GetHostReadPt(phys_page)-lin_base;
	else paging.tlb.read[lin_page]=nullptr;
	if (handler->getFlags() & PFLAG_WRITEABLE) paging.tlb.write[lin_page]=handler->GetHostWritePt(phys_page)-lin_base;
	else paging.tlb.write[lin_page]=nullptr;

	paging.links.entries[paging.links.used++]= (uint32_t)lin_page;
	paging.tlb.readhandler[lin_page]=handler;
	paging.tlb.writehandler[lin_page]=handler;
	if (GCC_UNLIKELY(dbg_npages != 0)) PAGING_DebugReapply();
}

// parameter is the new cpl mode
void PAGING_SwitchCPL(bool isUser) {
	PAGING_FetchCacheInvalidate();
//	LOG_MSG("SWCPL u%d kr%d, krw%d, ur%d",
//		isUser, paging.kro_links.used, paging.krw_links.used, paging.ure_links.used);
	
	// this function is worth optimizing
	// some of this cold be pre-stored?

	// krw - same for WP1 and WP0
	if (isUser) {
		// sv -> us: rw -> ee 
		for(Bitu i = 0; i < paging.krw_links.used; i++) {
			const tlbentry_t tlb_index = paging.krw_links.entries[i];
			paging.tlb.readhandler[tlb_index] = &exception_handler;
			paging.tlb.writehandler[tlb_index] = &exception_handler;
			paging.tlb.read[tlb_index] = nullptr;
			paging.tlb.write[tlb_index] = nullptr;
		}
	} else {
		// us -> sv: ee -> rw
		for(Bitu i = 0; i < paging.krw_links.used; i++) {
			const tlbentry_t tlb_index = paging.krw_links.entries[i];
			const PageNum phys_page = paging.tlb.phys_page[tlb_index] & PHYSPAGE_ADDR;
			const LinearPt lin_base = LinearPt(tlb_index << 12u);
			const bool dirty = (phys_page & PHYSPAGE_DIRTY) ? true : false;
			PageHandler* const handler = MEM_GetPageHandler(phys_page);
			
			// map read handler
			paging.tlb.readhandler[tlb_index] = ReadHandler(tlb_index,handler);
			if (handler->getFlags()&PFLAG_READABLE)
				paging.tlb.read[tlb_index] = handler->GetHostReadPt(phys_page)-lin_base;
			else
				paging.tlb.read[tlb_index] = nullptr;
			
			// map write handler
			if (dirty) {
				paging.tlb.writehandler[tlb_index] = handler;
				if (handler->getFlags()&PFLAG_WRITEABLE)
					paging.tlb.write[tlb_index] = handler->GetHostWritePt(phys_page)-lin_base;
				else
					paging.tlb.write[tlb_index] = nullptr;
			} else {
				paging.tlb.writehandler[tlb_index] = &foiling_handler;
				paging.tlb.write[tlb_index] = nullptr;
			}
		}
	}
	
	if (GCC_UNLIKELY(paging.wp)) {
		// ur: no change with WP=1
		// kr
		if (isUser) {
			// sv -> us: re -> ee 
			for(Bitu i = 0; i < paging.kr_links.used; i++) {
				const tlbentry_t tlb_index = paging.kr_links.entries[i];
				paging.tlb.readhandler[tlb_index] = &exception_handler;
				paging.tlb.read[tlb_index] = nullptr;
			}
		} else {
			// us -> sv: ee -> re
			for(Bitu i = 0; i < paging.kr_links.used; i++) {
				const tlbentry_t tlb_index = paging.kr_links.entries[i];
				const LinearPt lin_base = LinearPt(tlb_index << 12);
				const PageNum phys_page = paging.tlb.phys_page[tlb_index] & PHYSPAGE_ADDR;
				PageHandler* const handler = MEM_GetPageHandler(phys_page);

				paging.tlb.readhandler[tlb_index] = ReadHandler(tlb_index,handler);
				if (handler->getFlags()&PFLAG_READABLE)
					paging.tlb.read[tlb_index] = handler->GetHostReadPt(phys_page)-lin_base;
				else
					paging.tlb.read[tlb_index] = nullptr;
			}
		}
	} else { // WP=0
		// ur
		if (isUser) {
			// sv -> us: rw -> re 
			for(Bitu i = 0; i < paging.ur_links.used; i++) {
				const tlbentry_t tlb_index = paging.ur_links.entries[i];
				paging.tlb.writehandler[tlb_index] = &exception_handler;
				paging.tlb.write[tlb_index] = nullptr;
			}
		} else {
			// us -> sv: re -> rw
			for(Bitu i = 0; i < paging.ur_links.used; i++) {
				const tlbentry_t tlb_index = paging.ur_links.entries[i];
				const PageNum phys_page = paging.tlb.phys_page[tlb_index] & PHYSPAGE_ADDR;
				const bool dirty = (phys_page & PHYSPAGE_DIRTY) ? true : false;
				PageHandler* const handler = MEM_GetPageHandler(phys_page);

				if (dirty) {
					const LinearPt lin_base = LinearPt(tlb_index << 12);
					paging.tlb.writehandler[tlb_index] = handler;
					if (handler->getFlags()&PFLAG_WRITEABLE)
						paging.tlb.write[tlb_index] = handler->GetHostWritePt(phys_page)-lin_base;
					else
						paging.tlb.write[tlb_index] = nullptr;
				} else {
					paging.tlb.writehandler[tlb_index] = &foiling_handler;
					paging.tlb.write[tlb_index] = nullptr;
				}
			}
		}
	}
	if (GCC_UNLIKELY(dbg_npages != 0)) PAGING_DebugReapply();
}

#define USERWRITE_PROHIBITED			((cpu.cpl&cpu.mpl)==3)
class InitPageUserROHandler : public PageHandler {
public:
	InitPageUserROHandler() {
		flags=PFLAG_INIT|PFLAG_NOCODE;
	}
	void writeb(PhysPt addr,uint8_t val) override {
		InitPage(addr,true,false);
		host_writeb(get_tlb_read(addr)+addr,(uint8_t)(val&0xff));
	}
	void writew(PhysPt addr,uint16_t val) override {
		InitPage(addr,true,false);
		host_writew(get_tlb_read(addr)+addr,(uint16_t)(val&0xffff));
	}
	void writed(PhysPt addr,uint32_t val) override {
		InitPage(addr,true,false);
		host_writed(get_tlb_read(addr)+addr,(uint32_t)val);
	}
	bool writeb_checked(PhysPt addr,uint8_t val) override {
		const uint8_t writecode = InitPageCheckOnly(addr);
		if (writecode) {
			HostPt tlb_addr;
			if (writecode>1) tlb_addr=get_tlb_read(addr);
			else tlb_addr=get_tlb_write(addr);
			host_writeb(tlb_addr+addr,(uint8_t)(val&0xff));
			return false;
		}
		return true;
	}
	bool writew_checked(PhysPt addr,uint16_t val) override {
		const uint8_t writecode = InitPageCheckOnly(addr);
		if (writecode) {
			HostPt tlb_addr;
			if (writecode>1) tlb_addr=get_tlb_read(addr);
			else tlb_addr=get_tlb_write(addr);
			host_writew(tlb_addr+addr,(uint16_t)(val&0xffff));
			return false;
		}
		return true;
	}
	bool writed_checked(PhysPt addr,uint32_t val) override {
		const uint8_t writecode = InitPageCheckOnly(addr);
		if (writecode) {
			HostPt tlb_addr;
			if (writecode>1) tlb_addr=get_tlb_read(addr);
			else tlb_addr=get_tlb_write(addr);
			host_writed(tlb_addr+addr,(uint32_t)val);
			return false;
		}
		return true;
	}
	bool InitPage(PhysPt lin_addr, bool writing, bool prepare_only) {
		(void)prepare_only;
		(void)writing;
		const PageNum lin_page = PageNum(lin_addr >> 12);
		PageNum phys_page;
		if (paging.enabled) {
			if (!USERWRITE_PROHIBITED) return true;

			X86PageEntry table;
			X86PageEntry entry;
			InitPageCheckPresence(lin_addr,true,table,entry);
			const PhysPt64 dir_addr = GetPageDirectoryEntryAddr(lin_addr);
			const PhysPt64 table_addr = IsLargePage(table) ? dir_addr : GetPageTableEntryAddr(lin_addr,table,dir_addr);

			LOG(LOG_PAGING,LOG_NORMAL)("Page access denied: cpl=%i, %x:%x:%x:%x",
				(int)cpu.cpl,entry.block.us,table.block.us,entry.block.wr,table.block.wr);
			PAGING_PageFault(lin_addr,table_addr,0x07);

			if (!table.block.a) {
				table.block.a=1;		//Set access
				PT_Write(dir_addr,table.load);
			}
			if (IsLargePage(table)) { // 4MB PSE page
				phys_page = GetLargePageBase(table,dir_addr,lin_page);
			}
			else {
				if ((!entry.block.a) || (!entry.block.d)) {
					entry.block.a=1;	//Set access
					entry.block.d=1;	//Set dirty
					PT_Write(table_addr,entry.load);
				}
				phys_page = GetEntryBase(entry,table_addr);
			}
			PAGING_LinkPage(lin_page,phys_page);
		} else {
			if (lin_page<LINK_START) phys_page = paging.firstmb[lin_page];
			else phys_page = lin_page;
			PAGING_LinkPage(lin_page,phys_page);
		}
		return false;
	}
	uint8_t InitPageCheckOnly(const PhysPt lin_addr) {
		const PageNum lin_page = PageNum(lin_addr >> 12);
		if (paging.enabled) {
			if (!USERWRITE_PROHIBITED) return 2;

			X86PageEntry table, entry;
			if (!InitPageCheckPresence_CheckOnly(lin_addr,true,table,entry)) return 0;
			const PhysPt64 dir_addr = GetPageDirectoryEntryAddr(lin_addr);
			const PhysPt64 table_addr = IsLargePage(table) ? dir_addr : GetPageTableEntryAddr(lin_addr,table,dir_addr);
			if (IsLargePage(table)) entry = table; /* its own access bits */

			if (InitPage_CheckUseraccess(entry.block.us,table.block.us) || (((entry.block.wr==0) || (table.block.wr==0)))) {
				LOG(LOG_PAGING,LOG_NORMAL)("Page access denied: cpl=%i, %x:%x:%x:%x",
					(int)cpu.cpl,entry.block.us,table.block.us,entry.block.wr,table.block.wr);
				paging.cr2=lin_addr;
				cpu.exception.which=EXCEPTION_PF;
				cpu.exception.error=0x07;
				return 0;
			}
			PAGING_LinkPage(lin_page,IsLargePage(table) ? GetLargePageBase(table,dir_addr,lin_page) : GetEntryBase(entry,table_addr));
		} else {
			PageNum phys_page;
			if (lin_page<LINK_START) phys_page = paging.firstmb[lin_page];
			else phys_page = lin_page;
			PAGING_LinkPage(lin_page,phys_page);
		}
		return 1;
	}
	void InitPageForced(const LinearPt lin_addr) {
		const PageNum lin_page = PageNum(lin_addr >> 12);
		PageNum phys_page;

		if (paging.enabled) {
			X86PageEntry table, entry;
			InitPageCheckPresence((PhysPt)lin_addr,true,table,entry);
			const PhysPt64 dir_addr = GetPageDirectoryEntryAddr(lin_addr);
			const PhysPt64 table_addr = IsLargePage(table) ? dir_addr : GetPageTableEntryAddr(lin_addr,table,dir_addr);

			if (!table.block.a) {
				table.block.a=1;		//Set access
				PT_Write(dir_addr,table.load);
			}

			if (IsLargePage(table)) { // 4MB PSE page
				phys_page = GetLargePageBase(table,dir_addr,lin_page);
			}
			else {
				if (!entry.block.a) {
					entry.block.a=1;	//Set access
					PT_Write(table_addr,entry.load);
				}
				phys_page = GetEntryBase(entry,table_addr);
			}
		} else {
			if (lin_page < LINK_START) phys_page = paging.firstmb[lin_page];
			else phys_page = lin_page;
		}
		PAGING_LinkPage(lin_page,phys_page);
	}
};

static InitPageUserROHandler init_page_handler_userro;

/* A write that crosses a page boundary must leave both pages unchanged when either page faults:
 * the CPU translates both pages before it writes anything. The unaligned write functions
 * (memory.cpp) write a byte at a time, so they call this for both pages first. Otherwise a fault
 * on the second page (not present, or read-only such as copy-on-write) left the bytes on the
 * first page written, and the restarted instruction worked on half updated data: Windows XP's
 * loader applies the relocation fixups with ADD [mem],reg, and a fixup that crosses into a
 * copy-on-write page got part of its delta twice.
 *
 * Nothing happens when the TLB already maps the page for writing, or maps it with a handler that
 * does not fault on writes (the dirty bit foiler, devices). Otherwise the page tables are checked
 * as InitPage does and the same page fault is raised (prepared, if prepare_only). Returns true
 * when prepare_only and a page fault was prepared. */
bool PAGING_CheckWritable(const LinearPt lin_addr,const bool prepare_only) {
	if (!paging.enabled) return false;

	for (;;) {
		if (get_tlb_write(lin_addr) != nullptr) return false;

		const PageHandler *wh = get_tlb_writehandler(lin_addr);
		if (wh != &init_page_handler && wh != &init_page_handler_userro && wh != &exception_handler) return false;

		const bool isUser = ((cpu.cpl & cpu.mpl) == 3);
		const PhysPt64 dirEntryAddr = GetPageDirectoryEntryAddr(lin_addr);
		X86PageEntry dir_entry, table_entry;
		PhysPt64 entryAddr = dirEntryAddr;
		Bitu faultcode = 2u | (isUser ? 4u : 0u); /* not present, writing */
		bool fault = false;

		dir_entry.load = ReadDirEntry(lin_addr,dirEntryAddr);
		if (!dir_entry.dirblock.p) {
			fault = true;
		}
		else if (HasReservedBits(dir_entry, dirEntryAddr, dir_entry.dirblock.ps)) {
			faultcode |= 9u;
			fault = true;
		}
		else {
			uint8_t result = 0;

			if (IsLargePage(dir_entry)) { // 4MB PSE page
				result = page_access_bits(dir_entry);
			}
			else {
				entryAddr = GetPageTableEntryAddr(lin_addr, dir_entry, dirEntryAddr);
				table_entry.load = PT_Read(entryAddr);
				if (!table_entry.block.p) fault = true;
				else if (HasReservedBits(table_entry, entryAddr, false)) {
					faultcode |= 9u;
					fault = true;
				}
				else result = page_access_bits(dir_entry, table_entry);
			}

			if (!fault && fault_table[result | 8u | (isUser ? 4u : 0u) | (paging.wp ? 16u : 0u)]) {
				faultcode |= 1u; /* protection violation */
				fault = true;
			}
		}

		if (!fault) return false;

		PAGING_NewPageFault(lin_addr, entryAddr, prepare_only, faultcode);
		if (prepare_only) return true;
		/* the guest handled the page fault (recursive mode): check again */
	}
}

bool PAGING_ForcePageInit(LinearPt lin_addr) {
	PageHandler * const handler = get_tlb_readhandler((PhysPt)lin_addr);
	if (handler==&init_page_handler) {
		init_page_handler.InitPageForced(lin_addr);
		return true;
	} else if (handler==&init_page_handler_userro) {
		PAGING_UnlinkPages(lin_addr>>12,1);
		init_page_handler_userro.InitPageForced(lin_addr);
		return true;
	}
	return false;
}

void PAGING_SetDirBase(Bitu cr3) {
	paging.cr3=cr3;
	paging.pdpte_valid=false;

	paging.base.page=cr3 >> 12U;
	paging.base.addr=cr3 & ~0xFFFU;
//	LOG(LOG_PAGING,LOG_NORMAL)("CR3:%X Base %X",cr3,paging.base.page);
	if (paging.enabled) {
		PAGING_ClearTLB();
	}
}

void PAGING_SetWP(bool wp) {
	paging.wp = wp;
	if (paging.enabled)
		PAGING_ClearTLB();
}


void PAGING_Enable(bool enabled) {
	/* If paging is disabled, we work from a default paging table */
	if (paging.enabled==enabled) return;
	paging.enabled=enabled;
	/* stays on after that: DOS extenders turn paging off and on for each DOS call, and the dynamic_x86
	 * core has to drop its translated code when this changes */
	if (auto_determine_dynamic_core_paging && enabled) use_dynamic_core_with_paging = true;
	if (enabled) {
//		LOG(LOG_PAGING,LOG_NORMAL)("Enabled");
		PAGING_SetDirBase(paging.cr3);
	}
	PAGING_ClearTLB();
}

bool PAGING_Enabled(void) {
	return paging.enabled;
}

void PAGING_Init() {
	uint16_t i;

	// log
	LOG(LOG_MISC,LOG_DEBUG)("Initializing paging system (CPU linear -> physical mapping system)");

	/* Setup default Page Directory, force it to update */
	paging.enabled=false;
	paging.wp=false;
	PAGING_InitTLB();
	for (i=0;i<LINK_START;i++) paging.firstmb[i]=i;
	MEM_NotifyMapChange(MEM_MAPCHANGE_FIRSTMB,0,0);
	pf_queue.used=0;
}

// save state support
void POD_Save_CPU_Paging( std::ostream& stream )
{
	WRITE_POD( &paging.cr3, paging.cr3 );
	WRITE_POD( &paging.cr2, paging.cr2 );
//	WRITE_POD( &paging.wp, paging.wp );
	WRITE_POD( &paging.base, paging.base );

	WRITE_POD( &paging.tlb.read, paging.tlb.read );
	WRITE_POD( &paging.tlb.write, paging.tlb.write );
	WRITE_POD( &paging.tlb.phys_page, paging.tlb.phys_page );

	WRITE_POD( &paging.links, paging.links );
//	WRITE_POD( &paging.ur_links, paging.ur_links );
//	WRITE_POD( &paging.krw_links, paging.krw_links );
//	WRITE_POD( &paging.kr_links, paging.kr_links );

	WRITE_POD( &paging.firstmb, paging.firstmb );
	WRITE_POD( &paging.enabled, paging.enabled );

	WRITE_POD( &pf_queue, pf_queue );
}

void POD_Load_CPU_Paging( std::istream& stream )
{
	READ_POD( &paging.cr3, paging.cr3 );
	READ_POD( &paging.cr2, paging.cr2 );
//	READ_POD( &paging.wp, paging.wp );
	READ_POD( &paging.base, paging.base );

	READ_POD( &paging.tlb.read, paging.tlb.read );
	READ_POD( &paging.tlb.write, paging.tlb.write );
	READ_POD( &paging.tlb.phys_page, paging.tlb.phys_page );

	READ_POD( &paging.links, paging.links );
//	READ_POD( &paging.ur_links, paging.ur_links );
//	READ_POD( &paging.krw_links, paging.krw_links );
//	READ_POD( &paging.kr_links, paging.kr_links );

	READ_POD( &paging.firstmb, paging.firstmb );
	MEM_NotifyMapChange(MEM_MAPCHANGE_FIRSTMB,0,0);
	READ_POD( &paging.enabled, paging.enabled );
	if (auto_determine_dynamic_core_paging && paging.enabled) use_dynamic_core_with_paging = true; /* as PAGING_Enable() does */

	READ_POD( &pf_queue, pf_queue );
	paging.pdpte_valid = false; /* until the component "CPU_SystemPAE" is loaded, see cpu.cpp */
	do_nxe = false; /* the same, "CPU_SystemNX" */

	// reset all information
	paging.links.used = PAGING_LINKS;
	PAGING_ClearTLB();

	PAGING_FetchCacheInvalidate();
	for( int lcv=0; lcv<TLB_SIZE; lcv++ ) {
		paging.tlb.read[lcv] = nullptr;
		paging.tlb.write[lcv] = nullptr;
		paging.tlb.readhandler[lcv] = &init_page_handler;
		paging.tlb.writehandler[lcv] = &init_page_handler;
	}
}

uint8_t PageHandler_HostPtReadB(PageHandler *p,PhysPt addr) {
	return p->GetHostReadPt(PAGING_GetPhysicalPageNumber(addr))[addr&0xFFF];
}

uint16_t PageHandler_HostPtReadW(PageHandler *p,PhysPt addr) {
	if ((addr&0xFFF) < 0xFFF) {
		return host_readw(&(p->GetHostReadPt(PAGING_GetPhysicalPageNumber(addr))[addr&0xFFF]));
	}
	else {
		return 	 PageHandler_HostPtReadB(p,addr) +
			(PageHandler_HostPtReadB(p,addr+PhysPt(1u)) << 8u);
	}
}

uint32_t PageHandler_HostPtReadD(PageHandler *p,PhysPt addr) {
	if ((addr&0xFFF) < 0xFFD) {
		return host_readd(&(p->GetHostReadPt(PAGING_GetPhysicalPageNumber(addr))[addr&0xFFF]));
	}
	else {
		return 	 PageHandler_HostPtReadB(p,addr) +
			(PageHandler_HostPtReadB(p,addr+PhysPt(1u)) << 8u) +
			(PageHandler_HostPtReadB(p,addr+PhysPt(2u)) << 16u) +
			(PageHandler_HostPtReadB(p,addr+PhysPt(3u)) << 24u);
	}
}

void PageHandler_HostPtWriteB(PageHandler *p,PhysPt addr,uint8_t val) {
	p->GetHostWritePt(PAGING_GetPhysicalPageNumber(addr))[addr&0xFFF] = val;
}

void PageHandler_HostPtWriteW(PageHandler *p,PhysPt addr,uint16_t val) {
	if ((addr&0xFFF) < 0xFFF) {
		host_writew(&(p->GetHostWritePt(PAGING_GetPhysicalPageNumber(addr))[addr&0xFFF]),val);
	}
	else {
		PageHandler_HostPtWriteB(p,addr,            val     &0xFFu);
		PageHandler_HostPtWriteB(p,addr+PhysPt(1u),(val>>8u)&0xFFu);
	}
}

void PageHandler_HostPtWriteD(PageHandler *p,PhysPt addr,uint32_t val) {
	if ((addr&0xFFF) < 0xFFD) {
		host_writed(&(p->GetHostWritePt(PAGING_GetPhysicalPageNumber(addr))[addr&0xFFF]),val);
	}
	else {
		PageHandler_HostPtWriteB(p,addr,            val      &0xFFu);
		PageHandler_HostPtWriteB(p,addr+PhysPt(1u),(val>> 8u)&0xFFu);
		PageHandler_HostPtWriteB(p,addr+PhysPt(2u),(val>>16u)&0xFFu);
		PageHandler_HostPtWriteB(p,addr+PhysPt(3u),(val>>24u)&0xFFu);
	}
}
