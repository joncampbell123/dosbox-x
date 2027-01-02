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

#include "inout.h"
#include <stddef.h>

#define X86_DYNFPU_DH_ENABLED
#define X86_INLINED_MEMACCESS

/* idle loops end the slice at their back edge (dyn_idle.h); needs the inline RAM reads */
#ifdef X86_INLINED_MEMACCESS
#define DYN_IDLE_SKIP
#include "../dyn_idle.h"
#endif

#define X86_DYNREC_MMX_ENABLED

enum REP_Type {
	REP_NONE=0,REP_NZ,REP_Z
};

union pagefault_restore {
	struct {
		uint32_t stack:1;
#ifdef CPU_FPU
		uint32_t fpu_top:1;
#ifdef X86_DYNFPU_DH_ENABLED
		uint32_t dh_fpu_inst:8;
		uint32_t dh_fpu_group:5;
#endif
#endif
	} data;
	uint32_t dword;
};

static struct DynDecodeDynX86 {
	PhysPt code;
	PhysPt code_start;
	PhysPt eip_location;
	PhysPt op_start;
	bool big_op;
	bool big_addr;
	bool ea_check;			/* dyn_fill_ea added a segment base: memory accesses through ea_reg get a limit check */
	uint8_t ea_seg;			/* segment register of that operand */
	uint32_t fpu_last_insn;	/* fpu_last.insn after the last x87 instruction, 0: none in this block */
	bool fpu_last_ip;		/* this block has stored the CS:EIP of fpu_last */
	uint8_t fpu_last_seg;	/* the segment in fpu_last.ds and ds_base, 0xFF: not stored by this block */
	DynReg * ea_reg;
	REP_Type rep;
	Bitu cycles;
	CacheBlock * block;
	CacheBlock * active_block;
	struct {
		CodePageHandler * code;	
		Bitu index;
		uint8_t * wmap;
		uint8_t * invmap;
		Bitu first;
	} page;
	struct {
		Bitu val;
		Bitu mod;
		Bitu rm;
		Bitu reg;
	} modrm;
	DynReg * segprefix;
	pagefault_restore pf_restore;
#ifdef DYN_DEBUG_PAGEFAULT
	const char * debug_message;
#endif
} decode;

bool PAGING_ForcePageInit(LinearPt lin_addr);
static bool MakeCodePage(LinearPt lin_addr,CodePageHandler * &cph) {
	uint8_t rdval;
	const Bitu cflag = cpu.code.big ? PFLAG_HASCODE32:PFLAG_HASCODE16;
	//Ensure page contains memory:
	if (GCC_UNLIKELY(PAGING_CheckFetch(lin_addr,true))) return true;
	if (GCC_UNLIKELY(mem_readb_checked((PhysPt)lin_addr,&rdval))) return true;
	PageHandler * handler=get_tlb_readhandler((PhysPt)lin_addr);
	if (handler->flags & PFLAG_HASCODE) {
		cph=( CodePageHandler *)handler;
		if (handler->flags & cflag) return false;
		cph->ClearRelease();
		cph=nullptr;
		handler=get_tlb_readhandler((PhysPt)lin_addr);
	}
	if (handler->flags & PFLAG_NOCODE) {
		if (PAGING_ForcePageInit(lin_addr)) {
			handler=get_tlb_readhandler((PhysPt)lin_addr);
			if (handler->flags & PFLAG_HASCODE) {
				cph=( CodePageHandler *)handler;
				if (handler->flags & cflag) return false;
				cph->ClearRelease();
				cph=nullptr;
				handler=get_tlb_readhandler((PhysPt)lin_addr);
			}
		}
		if (handler->flags & PFLAG_NOCODE) {
			LOG_MSG("DYNX86:Can't run code in this page!");
			cph=nullptr;		return false;
		}
	} 
	const PageNum lin_page = PageNum(lin_addr >> 12);
	PageNum phys_page = lin_page;
	if (!PAGING_MakePhysPage(phys_page)) {
		LOG_MSG("DYNX86:Can't find physpage");
		cph=nullptr;		return false;
	}
	/* Find a free CodePage */
	if (!cache.free_pages && cache.pages_made<CACHE_PAGES*cache_factor) {
		cache.free_pages=new CodePageHandler();
		cache.free_pages->next=nullptr;
		cache.pages_made++;
	}
	if (!cache.free_pages) {
		if (cache.used_pages!=decode.page.code) cache.used_pages->ClearRelease();
		else {
			if ((cache.used_pages->next) && (cache.used_pages->next!=decode.page.code))
				cache.used_pages->next->ClearRelease();
			else {
				LOG_MSG("DYNX86:Invalid cache links");
				cache.used_pages->ClearRelease();
			}
		}
	}
	CodePageHandler * cpagehandler=cache.free_pages;
	cache.free_pages=cache.free_pages->next;
	cpagehandler->prev=cache.last_page;
	cpagehandler->next=nullptr;
	if (cache.last_page) cache.last_page->next=cpagehandler;
	cache.last_page=cpagehandler;
	if (!cache.used_pages) cache.used_pages=cpagehandler;
	cpagehandler->SetupAt(phys_page,handler);
	MEM_SetPageHandler(phys_page,1,cpagehandler);
	PAGING_UnlinkPages(lin_page,1);
	cph=cpagehandler;
	return false;
}

static uint8_t decode_fetchb(void) {
	if (decoder_pagefault.had_pagefault) return 0;
	try {
		if (GCC_UNLIKELY(decode.page.index>=4096)) {
			/* Advance to the next page */
			decode.active_block->page.end=4095;
			/* trigger possible page fault here */
			decode.page.first++;
			Bitu fetchaddr=decode.page.first << 12;
			PAGING_FetchNX((LinearPt)fetchaddr,1);
			mem_readb((PhysPt)fetchaddr);
			MakeCodePage(fetchaddr,decode.page.code);
			CacheBlock * newblock=cache_getblock();
			decode.active_block->crossblock=newblock;
			newblock->crossblock=decode.active_block;
			decode.active_block=newblock;
			decode.active_block->page.start=0;
			decode.page.code->AddCrossBlock(decode.active_block);
			decode.page.wmap=decode.page.code->write_map;
			decode.page.invmap=decode.page.code->invalidation_map;
			decode.page.index=0;
		}
		decode.page.wmap[decode.page.index]+=0x01;
		decode.page.index++;
		decode.code+=1;
		return mem_readb(decode.code-1);
	} catch (const GuestPageFaultException& pf) {
		decoder_pagefault = { true, pf.lin_addr, pf.page_addr, pf.faultcode };
		return 0;
	}
}
static uint16_t decode_fetchw(void) {
	if (decoder_pagefault.had_pagefault) return 0;
	try {
		if (GCC_UNLIKELY(decode.page.index>=4095)) {
			uint16_t val=decode_fetchb();
			val|=decode_fetchb() << 8;
			return val;
		}
		*(uint16_t *)&decode.page.wmap[decode.page.index]+=0x0101;
		decode.code+=2;decode.page.index+=2;
		return mem_readw(decode.code-2);
	} catch (const GuestPageFaultException& pf) {
		decoder_pagefault = { true, pf.lin_addr, pf.page_addr, pf.faultcode };
		return 0;
	}
}
static uint32_t decode_fetchd(void) {
	if (decoder_pagefault.had_pagefault) return 0;
	try {
		if (GCC_UNLIKELY(decode.page.index>=4093)) {
			uint32_t val=decode_fetchb();
			val|=decode_fetchb() << 8;
			val|=decode_fetchb() << 16;
			val|=decode_fetchb() << 24;
			return val;
			/* Advance to the next page */
		}
		*(uint32_t *)&decode.page.wmap[decode.page.index]+=0x01010101;
		decode.code+=4;decode.page.index+=4;
		return mem_readd(decode.code-4);
	} catch (const GuestPageFaultException& pf) {
		decoder_pagefault = { true, pf.lin_addr, pf.page_addr, pf.faultcode };
		return 0;
	}
}

#define START_WMMEM 64

static INLINE void decode_increase_wmapmask(Bitu size) {
	Bitu mapidx;
	CacheBlock* activecb=decode.active_block; 
	if (GCC_UNLIKELY(!activecb->cache.wmapmask)) {
		activecb->cache.wmapmask=(uint8_t*)malloc(START_WMMEM);
		memset(activecb->cache.wmapmask,0,START_WMMEM);
		activecb->cache.maskstart=(uint16_t)decode.page.index;
		activecb->cache.masklen=START_WMMEM;
		mapidx=0;
	} else {
		mapidx=decode.page.index-activecb->cache.maskstart;
		if (GCC_UNLIKELY(mapidx+size>=activecb->cache.masklen)) {
			Bitu newmasklen=activecb->cache.masklen*4;
			if (newmasklen<mapidx+size) newmasklen=((mapidx+size)&~3)*2;
			uint8_t* tempmem=(uint8_t*)malloc(newmasklen);
			memset(tempmem,0,newmasklen);
			memcpy(tempmem,activecb->cache.wmapmask,activecb->cache.masklen);
			free(activecb->cache.wmapmask);
			activecb->cache.wmapmask=tempmem;
			activecb->cache.masklen=(uint16_t)newmasklen;
		}
	}
	switch (size) {
		case 1 : activecb->cache.wmapmask[mapidx]+=0x01; break;
		case 2 : (*(uint16_t*)&activecb->cache.wmapmask[mapidx])+=0x0101; break;
		case 4 : (*(uint32_t*)&activecb->cache.wmapmask[mapidx])+=0x01010101; break;
	}
}

static bool decode_fetchb_imm(Bitu & val) {
	if (decode.page.index<4096) {
		if (decode.page.invmap != NULL) {
			if (decode.page.invmap[decode.page.index] == 0) {
				val=(uint32_t)decode_fetchb();
				return false;
			}
			HostPt tlb_addr=get_tlb_read(decode.code);
			if (tlb_addr) {
				val=(Bitu)(tlb_addr+decode.code);
				decode_increase_wmapmask(1);
				decode.code++;
				decode.page.index++;
				return true;
			}
		}
	}
	val=(uint32_t)decode_fetchb();
	return false;
}
static bool decode_fetchw_imm(Bitu & val) {
	if (decode.page.index<4095) {
        if (decode.page.invmap != NULL) {
            if ((decode.page.invmap[decode.page.index] == 0) &&
                (decode.page.invmap[decode.page.index + 1] == 0)
            ) {
				val=decode_fetchw();
				return false;
			}
			HostPt tlb_addr=get_tlb_read(decode.code);
			if (tlb_addr) {
				val=(Bitu)(tlb_addr+decode.code);
				decode_increase_wmapmask(2);
				decode.code+=2;
				decode.page.index+=2;
				return true;
			}
		}
	}
	val=decode_fetchw();
	return false;
}
static bool decode_fetchd_imm(Bitu & val) {
	if (decode.page.index<4093) {
        if (decode.page.invmap != NULL) {
            if ((decode.page.invmap[decode.page.index] == 0) &&
                (decode.page.invmap[decode.page.index + 1] == 0) &&
                (decode.page.invmap[decode.page.index + 2] == 0) &&
                (decode.page.invmap[decode.page.index + 3] == 0)
            ) {
				val=decode_fetchd();
				return false;
			}
			HostPt tlb_addr=get_tlb_read(decode.code);
			if (tlb_addr) {
				val=(Bitu)(tlb_addr+decode.code);
				decode_increase_wmapmask(4);
				decode.code+=4;
				decode.page.index+=4;
				return true;
			}
		}
	}
	val=decode_fetchd();
	return false;
}


/* store fpu_last.insn (dyn_fpu_last_instruction), on every way out of the block */
static void dyn_fpu_last_flush(void) {
	if (decode.fpu_last_insn) gen_save_host_direct(&fpu_last.insn,decode.fpu_last_insn);
}

static void dyn_reduce_cycles(void) {
	dyn_fpu_last_flush();
	gen_protectflags();
	if (!decode.cycles) decode.cycles++;
	gen_dop_word_imm(DOP_SUB,true,DREG(CYCLES),decode.cycles);
}

static void dyn_save_vmware_relevant_regs(void) {
	// VMware interface uses these registers for bidirectional
	// communication with guest side tools, they have to be
	// up to date when reading the magic IO port
	gen_releasereg(DREG(EAX));
	gen_releasereg(DREG(ECX));
	gen_releasereg(DREG(EDX));
	gen_releasereg(DREG(EBX));
}

static void dyn_save_noncritical_regs(void) {
	gen_releasereg(DREG(EAX));
	gen_releasereg(DREG(ECX));
	gen_releasereg(DREG(EDX));
	gen_releasereg(DREG(EBX));
	gen_releasereg(DREG(ESP));
	gen_releasereg(DREG(EBP));
	gen_releasereg(DREG(ESI));
	gen_releasereg(DREG(EDI));
}

static void dyn_save_critical_regs(void) {
	dyn_save_noncritical_regs();
	gen_releasereg(DREG(FLAGS));
	gen_releasereg(DREG(EIP));
	gen_releasereg(DREG(CYCLES));
}

static void dyn_set_eip_last_end(DynReg * endreg) {
	gen_protectflags();
	gen_lea(endreg,DREG(EIP),nullptr,0,decode.code-decode.code_start);
	gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(EIP),decode.op_start-decode.code_start);
	decode.eip_location=decode.op_start; // this is the only place where a pagefault can happen after changing eip
}

static INLINE void dyn_set_eip_end(void) {
	gen_protectflags();
	gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(EIP),decode.code-decode.code_start);
}

static INLINE void dyn_set_eip_end(DynReg * endreg) {
    (void)endreg;//UNUSED
	gen_protectflags();
	if (cpu.code.big) gen_dop_word(DOP_MOV,true,DREG(TMPW),DREG(EIP));
	else gen_extend_word(false,DREG(TMPW),DREG(EIP));
	gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(TMPW),decode.code-decode.code_start);
}

static INLINE void dyn_set_eip_last(void) {
	gen_protectflags();
	gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(EIP),decode.op_start-decode.code_start);
}


enum save_info_type_dynx86 {db_exception, cycle_check, normal, fpu_restore, trap, page_fault, mem_exception, coproc_exception, sti_irq};


static struct {
	save_info_type_dynx86 type;
	DynState state;
	uint8_t * branch_pos;
	uint32_t eip_change;
	Bitu cycles;
	uint8_t * return_pos;
	uint32_t fpu_last_insn;		// decode.fpu_last_insn here
	void * coproc_check;		// coproc_exception: the C check that sets cpu.exception
	pagefault_restore pf_restore;
#ifdef DYN_DEBUG_PAGEFAULT
	const char * debug_message;
#endif
} save_info[512];

Bitu used_save_info=0;


static BlockReturnDynX86 DynRunException(uint32_t eip_add,uint32_t cycle_sub,uint32_t dflags) {
	reg_flags=(dflags&FMASK_TEST) | (reg_flags&(~FMASK_TEST));
	reg_eip+=eip_add;
	CPU_Cycles-=cycle_sub;
	if (cpu.exception.which==SMC_CURRENT_BLOCK) return BR_SMCBlock;
	// TODO: Not sure how to handle it
	bool saved_allow = dosbox_allow_nonrecursive_page_fault;
	dosbox_allow_nonrecursive_page_fault = false;
	CPU_ExceptionCatchReset(cpu.exception.which,cpu.exception.error);
	dosbox_allow_nonrecursive_page_fault = saved_allow;
	return BR_Normal;
}

static BlockReturnDynX86 DynRunPageFault(uint32_t eip_add,uint32_t cycle_sub,uint32_t pf_restore,uint32_t dflags) {
	pagefault_restore pf_restore_struct;
	pf_restore_struct.dword = pf_restore;
	reg_flags=(dflags&FMASK_TEST) | (reg_flags&(~FMASK_TEST));
	reg_eip+=eip_add;
	if (pf_restore_struct.data.stack)
		reg_esp = (uint32_t)core_dyn.pagefault_old_stack;
#ifdef CPU_FPU
	if (pf_restore_struct.data.fpu_top)
		TOP = (uint32_t)core_dyn.pagefault_old_fpu_top;
#endif
	CPU_Cycles-=cycle_sub;
	bool saved_allow = dosbox_allow_nonrecursive_page_fault;
	dosbox_allow_nonrecursive_page_fault = false;
	CPU_ExceptionCatchReset(EXCEPTION_PF, core_dyn.pagefault_faultcode);
	dosbox_allow_nonrecursive_page_fault = saved_allow;
	return BR_Normal;
}

/* a memory access failed: a page fault (core_dyn.pagefault) or another exception (cpu.exception) */
static BlockReturnDynX86 DynRunMemException(uint32_t eip_add,uint32_t cycle_sub,uint32_t pf_restore,uint32_t dflags) {
	if (core_dyn.pagefault) return DynRunPageFault(eip_add,cycle_sub,pf_restore,dflags);
	return DynRunException(eip_add,cycle_sub,dflags);
}

#ifdef DYN_DEBUG_PAGEFAULT
static void DynDebugPageFault(uint32_t eip_add,const char * debug_message) {
	LOG_MSG("Page fault during dynamic. EIP=%08X caller: %s", reg_eip + eip_add, debug_message);
}
#endif

static void dyn_check_bool_exception(DynReg * check) {
	gen_dop_byte(DOP_TEST,check,0,check,0);
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.op_start-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=db_exception;
	save_info[used_save_info].pf_restore=decode.pf_restore;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

static void dyn_check_bool_exception_al(void) {
	cache_addw(0xC084);     // test al,al
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.op_start-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=db_exception;
	save_info[used_save_info].pf_restore=decode.pf_restore;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

#ifdef X86_DYNFPU_DH_ENABLED
static void dyn_check_bool_normal_al(void) {
	cache_addw(0xC084);     // test al,al
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=normal;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

static void dyn_dh_fpu_post_instruction(void) {
	gen_call_function((void *)&dh_fpu_update_mode, "");
	gen_call_function((void *)&dh_fpu_mode_change_pending, "");
	dyn_check_bool_normal_al();
}
#endif

#include "pic.h"

static void dyn_check_irqrequest(void) {
	gen_load_host(&PIC_IRQCheck,DREG(TMPB),4);
	gen_dop_word(DOP_TEST,true,DREG(TMPB),DREG(TMPB));
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	gen_releasereg(DREG(TMPB));
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=normal;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

/* end the block after an IN or OUT instruction that raised an NMI (CPU_Raise_NMI()), so the NMI
 * comes before the next instruction, as on the normal core (the Ensoniq AudioPCI legacy event
 * capture: its NMI handler reads the registers of the I/O instruction) */
static void dyn_check_nmirequest(void) {
	gen_test_host_byte(&CPU_NMI_pending, 1);
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=normal;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

static void dyn_fpu_post_instruction(void) {
	decode.pf_restore.dword = 0;		// the instruction is complete
#ifdef X86_DYNFPU_DH_ENABLED
	if (dyn_dh_fpu.dh_fpu_allowed) dyn_dh_fpu_post_instruction();
#endif
	dyn_check_irqrequest();
}

/* an exception of an earlier x87 instruction, before an x87 or MMX instruction that waits for it. While
 * the blocks use the host FPU all exceptions are masked */
static void dyn_fpu_wait(void) {
#ifdef X86_DYNFPU_DH_ENABLED
	if (dyn_dh_fpu.dh_fpu_enabled) return;
#endif
	gen_call_function((void *)&FPU_NumericException, "");
	dyn_check_bool_exception_al();
}

static void dyn_fpu_post_wait() {
	gen_call_function((void *)&FPU_NumericException, "");
	dyn_check_bool_exception_al();
	dyn_check_irqrequest();
}

/* FPU_CoprocessorException and MMX_CoprocessorException raise an exception exactly when CR0.EM or
 * CR0.TS is set: test the bits inline and call the check only then, out of line (coproc_exception) */
static void dyn_coproc_check_inline(void * check) {
	gen_protectflags();
	gen_test_host_byte(&cpu.cr0, (uint8_t)(CR0_FPUEMULATION|CR0_TASKSWITCH));
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.op_start-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].coproc_check=check;
	save_info[used_save_info].type=coproc_exception;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

static void dyn_fpu_pre_instruction(void) {
	dyn_coproc_check_inline((void *)&FPU_CoprocessorException);
}

#ifdef X86_DYNREC_MMX_ENABLED
static void dyn_mmx_pre_instruction(void) {
	dyn_coproc_check_inline((void *)&MMX_CoprocessorException);
}
#endif

static void dyn_check_trapflag(void) {
	gen_dop_word_imm(DOP_TEST,true,DREG(FLAGS),FLAG_TF);
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	gen_releasereg(DREG(FLAGS));
	dyn_savestate(&save_info[used_save_info].state);
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=trap;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

/* after STI: if an interrupt is waiting, leave the block and let the normal core run the next
 * instruction, after which the main loop raises the interrupt */
static void dyn_check_sti_irq(void) {
	gen_load_host(&PIC_IRQCheck,DREG(TMPB),4);
	gen_dop_word(DOP_TEST,true,DREG(TMPB),DREG(TMPB));
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	gen_releasereg(DREG(TMPB));
	dyn_savestate(&save_info[used_save_info].state);
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=sti_irq;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

static void dyn_check_pagefault(void) {
	gen_test_host_byte(&core_dyn.pagefault, 1);
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.op_start-decode.eip_location;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=page_fault;
	save_info[used_save_info].pf_restore=decode.pf_restore;
#ifdef DYN_DEBUG_PAGEFAULT
	save_info[used_save_info].debug_message=decode.debug_message;
#endif
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

/* after a memory access with one of the *_checked_pagefault functions (*_checked without paging): they
 * return true in AL for a page fault too, so one check and one way out of the block do for both */
static void dyn_check_mem_exception_al(void) {
#if C_TARGETCPU == X86_64
	dyn_check_bool_exception_al();
	if (use_dynamic_core_with_paging) {
		save_info[used_save_info-1].type=mem_exception;
#ifdef DYN_DEBUG_PAGEFAULT
		save_info[used_save_info-1].debug_message=decode.debug_message;
#endif
	}
#else
	if (use_dynamic_core_with_paging) dyn_check_pagefault();
	dyn_check_bool_exception_al();
#endif
}

static void dyn_save_stack_for_pagefault(void) {
	gen_save_host(&core_dyn.pagefault_old_stack, DREG(ESP), 4);
	decode.pf_restore.data.stack = 1;
}

Bitu call_function_pagefault_safe_0() {
	DYN_PAGEFAULT_CHECK({
		return ((Bitu (*)())core_dyn.call_func)();
	});
}

Bitu call_function_pagefault_safe_1(Bitu arg1) {
	DYN_PAGEFAULT_CHECK({
		return ((Bitu (*)(Bitu))core_dyn.call_func)(arg1);
	});
}

Bitu call_function_pagefault_safe_2(Bitu arg1, Bitu arg2) {
	DYN_PAGEFAULT_CHECK({
		return ((Bitu (*)(Bitu,Bitu))core_dyn.call_func)(arg1, arg2);
	});
}

Bitu call_function_pagefault_safe_3(Bitu arg1, Bitu arg2, Bitu arg3) {
	DYN_PAGEFAULT_CHECK({
		return ((Bitu (*)(Bitu,Bitu,Bitu))core_dyn.call_func)(arg1, arg2, arg3);
	});
}

Bitu call_function_pagefault_safe_4(Bitu arg1, Bitu arg2, Bitu arg3, Bitu arg4) {
	DYN_PAGEFAULT_CHECK({
		return ((Bitu (*)(Bitu,Bitu,Bitu,Bitu))core_dyn.call_func)(arg1, arg2, arg3, arg4);
	});
}

static void * get_wrapped_call_function(const char* ops) {
	int num_args = 0; \
	while (*(ops++)) \
		if (*(ops-1)=='%' && (*ops == 'D' || *ops == 'I' || *ops == 'F')) \
			num_args++; \
	switch (num_args) {
		case 0: return (void*)&call_function_pagefault_safe_0;
		case 1: return (void*)&call_function_pagefault_safe_1;
		case 2: return (void*)&call_function_pagefault_safe_2;
		case 3: return (void*)&call_function_pagefault_safe_3;
		case 4: return (void*)&call_function_pagefault_safe_4;
		default:
			IllegalOption("dyn_call_function_pagefault_check unsupported number of arguments");
			return NULL;
	}
}

#define dyn_call_function_pagefault_check_impl(func, ops, ...) { \
	if (use_dynamic_core_with_paging) { \
		gen_save_host_direct(&core_dyn.call_func, (Bitu)(func)); \
		gen_call_function(get_wrapped_call_function(ops), ops, __VA_ARGS__); \
		dyn_check_pagefault(); \
	} else { \
		gen_call_function(func, ops, __VA_ARGS__); \
	} \
}

#ifdef DYN_DEBUG_PAGEFAULT
#define STRINGIZE_DETAIL(x) #x
#define STRINGIZE(x) STRINGIZE_DETAIL(x)
#define dyn_call_function_pagefault_check(...) { \
	decode.debug_message = __FILE__ ":" STRINGIZE(__LINE__); \
	dyn_call_function_pagefault_check_impl(__VA_ARGS__); \
}
#else
#define dyn_call_function_pagefault_check dyn_call_function_pagefault_check_impl
#endif

#ifdef X86_DYNFPU_DH_ENABLED
static void dh_fpu_mem_revert(uint8_t inst, uint8_t group);
#endif

/* After an x87 store that a function did: if it has changed translated code, leave the block, the
 * instructions after it may be new. The normal core runs the next one. */
static void dyn_fpu_check_code_changed(const unsigned int esc) {
	bool write;
	if (decode.modrm.val >= 0xc0) return;
	const uint32_t size=FPU_EAOperandSize(esc,decode.modrm.reg,!decode.big_op,CPU_HasFISTTP(),write);
	if (!size || !write) return;
#ifdef X86_DYNFPU_DH_ENABLED
	// the memory access code of dh_fpu_write_temp has checked this already; FNSTCW calls a function
	if (dyn_dh_fpu.dh_fpu_enabled && !(esc==1 && decode.modrm.reg==7) &&
	    (size<=4 || (size==8 && C_TARGETCPU==X86_64))) return;
#endif
	gen_protectflags();
	gen_test_host_byte(&cache_cleared,1);
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
	dyn_savestate(&save_info[used_save_info].state);
	if (!decode.cycles) decode.cycles++;
	save_info[used_save_info].cycles=decode.cycles;
	save_info[used_save_info].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
	save_info[used_save_info].type=sti_irq;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
}

// the largest stub dyn_fill_blocks has emitted, so the decoder reserves room for the owed ones
static Bitu dyn_stub_bytes_max=64;

// EIP is changed with the size of the code segment: decode.big_op is that of the last opcode of the block here
static void dyn_fill_blocks(void) {
	for (Bitu sct=0; sct<used_save_info; sct++) {
		const uint8_t* const stub_start=cache.pos;
		gen_fill_branch_long(save_info[sct].branch_pos);
		if (save_info[sct].type != fpu_restore) {	// that one returns to the block
			decode.fpu_last_insn=save_info[sct].fpu_last_insn;
			dyn_fpu_last_flush();
		}
		decode.fpu_last_insn=0;
		switch (save_info[sct].type) {
			case db_exception:
				dyn_loadstate(&save_info[sct].state);
				decode.cycles=save_info[sct].cycles;
				dyn_save_critical_regs();
#ifdef X86_DYNFPU_DH_ENABLED
				// the write of a popping FPU store failed: the instruction runs again and needs the value back
				if (save_info[sct].pf_restore.data.dh_fpu_inst)
					dh_fpu_mem_revert(save_info[sct].pf_restore.data.dh_fpu_inst, save_info[sct].pf_restore.data.dh_fpu_group);
#endif
				if (cpu.code.big) gen_call_function((void *)&DynRunException,"%Id%Id%F",save_info[sct].eip_change,save_info[sct].cycles);
				else gen_call_function((void *)&DynRunException,"%Iw%Id%F",save_info[sct].eip_change,save_info[sct].cycles);
				gen_return_fast(BR_Normal,true);
				break;
			case coproc_exception:
				// CR0.EM or CR0.TS set: the check sets cpu.exception (#NM, or #UD for MMX with EM)
				dyn_loadstate(&save_info[sct].state);
				decode.cycles=save_info[sct].cycles;
				dyn_save_critical_regs();
				gen_call_function(save_info[sct].coproc_check,"");
				if (cpu.code.big) gen_call_function((void *)&DynRunException,"%Id%Id%F",save_info[sct].eip_change,save_info[sct].cycles);
				else gen_call_function((void *)&DynRunException,"%Iw%Id%F",save_info[sct].eip_change,save_info[sct].cycles);
				gen_return_fast(BR_Normal,true);
				break;
			case page_fault:
			case mem_exception:
				dyn_loadstate(&save_info[sct].state);
				decode.cycles=save_info[sct].cycles;
				dyn_save_critical_regs();
#ifdef X86_DYNFPU_DH_ENABLED
				if (save_info[sct].pf_restore.data.dh_fpu_inst)
					dh_fpu_mem_revert(save_info[sct].pf_restore.data.dh_fpu_inst, save_info[sct].pf_restore.data.dh_fpu_group);
#endif
#ifdef DYN_DEBUG_PAGEFAULT
				gen_call_function((void *)&DynDebugPageFault,"%Id%Ip",save_info[sct].eip_change,save_info[sct].debug_message);
#endif
				{
				void * const func=save_info[sct].type==page_fault ? (void *)&DynRunPageFault : (void *)&DynRunMemException;
				if (cpu.code.big) gen_call_function(func,"%Id%Id%Id%F",save_info[sct].eip_change,save_info[sct].cycles,save_info[sct].pf_restore.dword);
				else gen_call_function(func,"%Iw%Id%Id%F",save_info[sct].eip_change,save_info[sct].cycles,save_info[sct].pf_restore.dword);
				}
				gen_return_fast(BR_Normal,true);
				break;
			case cycle_check:
				gen_return(BR_Cycles);
				break;
			case normal:
				dyn_loadstate(&save_info[sct].state);
				gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(EIP),save_info[sct].eip_change);
				dyn_save_critical_regs();
				gen_return(BR_Cycles);
				break;
			case trap:
			case sti_irq:
				dyn_loadstate(&save_info[sct].state);
				decode.cycles=save_info[sct].cycles;
				dyn_reduce_cycles();
				gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(EIP),save_info[sct].eip_change);
				dyn_save_critical_regs();
				gen_return(save_info[sct].type==trap ? BR_Trap : BR_Opcode);
				break;
#ifdef X86_DYNFPU_DH_ENABLED
			case fpu_restore:
				dyn_loadstate(&save_info[sct].state);
#if C_TARGETCPU == X86
				cache_addb(0xd9);   // FNSTCW fpu.host_cw
				cache_addb(0x3d);
				cache_addd((uintptr_t)(&dyn_dh_fpu.host_cw));
				cache_addb(0xdd);	// FRSTOR fpu.state (fpu_restore)
				cache_addb(0x25);
				cache_addd((uintptr_t)(&dyn_dh_fpu.state));
				cache_addb(0xC6);   // mov byte [fpu.state_used], 1
				cache_addb(0x05);
				cache_addd((uintptr_t)(&dyn_dh_fpu.state_used));
				cache_addb(1);
				cache_addb(0xC6);   // mov byte [fpu.state_dirty], 1
				cache_addb(0x05);
				cache_addd((uintptr_t)(&dyn_dh_fpu.state_dirty));
				cache_addb(1);
#else // X86_64
				opcode(7).setabsaddr(&dyn_dh_fpu.host_cw).Emit8(0xD9); // FNSTCW [&fpu.host_cw]
				opcode(4).setabsaddr(&dyn_dh_fpu.state).Emit8(0xDD); // FRSTOR [&fpu.state]
				opcode(0).setimm(1,1).setabsaddr(&dyn_dh_fpu.state_used).Emit8(0xC6); // mov byte[], imm8
				opcode(0).setimm(1,1).setabsaddr(&dyn_dh_fpu.state_dirty).Emit8(0xC6); // state_dirty=1
#endif
				dyn_synchstate(&save_info[sct].state);
				gen_create_jump(save_info[sct].return_pos);
				break;
#endif
		}
		const Bitu stub_bytes=(Bitu)(cache.pos-stub_start);
		if (stub_bytes>dyn_stub_bytes_max) dyn_stub_bytes_max=stub_bytes;
	}
	used_save_info=0;
}


/* Slow path of the segment limit check of a ModR/M memory operand (see core_normal/seglimit.h),
 * called by the code dyn_seglimit_check generates when the inline fast path fails: it also handles
 * expand-down segments (ending at FFFFh without the B bit), the unchecked limit FFFFFFFFh, the
 * "segment limits" setting and the protected mode type checks (Segs_fast sends every segment that
 * needs them here). segsize is the segment register index | access size << 8 | write << 16. */
static bool dyn_seglimit_slow(PhysPt lin,Bitu segsize) {
	const SegNames s = (SegNames)(segsize & 0xFFu);
	const uint32_t size = (uint32_t)((segsize >> 8u) & 0xFFu);
	const bool write = ((segsize >> 16u) & 1u) != 0;
	if (!do_seg_limits) return false;

	const uint32_t off = (uint32_t)(lin - SegPhys(s));
	const uint64_t last = (uint64_t)off + (uint64_t)size - 1ull;
	const uint32_t lim = (uint32_t)SegLimit(s);
	bool bad;

	if (Segs.expanddown[s])
		bad = (off <= lim && lim != 0) || last > CPU_SegExpandDownTop(s);
	else
		bad = last > (uint64_t)lim && (lim != 0xFFFFFFFFu || CPU_SegLimitWrapFaults());

	if (bad) return CPU_PrepareException((s == ss) ? EXCEPTION_SS : EXCEPTION_GP,0);
	if (cpu.pmode && !(reg_flags & FLAG_VM) && CPU_SegTypeFaults(s,write)) return CPU_PrepareException(EXCEPTION_GP,0);
	return false;
}

#if !defined(X86_INLINED_MEMACCESS)
static void dyn_read_byte(DynReg * addr,DynReg * dst,bool high) {
	gen_protectflags();
	dyn_call_function_pagefault_check((void *)&mem_readb_checked,"%Dd%Ip",addr,&core_dyn.readdata);
	dyn_check_bool_exception_al();
	gen_mov_host(&core_dyn.readdata,dst,1,high?4:0);
}
static void dyn_write_byte(DynReg * addr,DynReg * val,bool high) {
	gen_protectflags();
	if (high) dyn_call_function_pagefault_check((void *)&mem_writeb_checked,"%Dd%Dh",addr,val)
	else dyn_call_function_pagefault_check((void *)&mem_writeb_checked,"%Dd%Dd",addr,val)
	dyn_check_bool_exception_al();
}
static void dyn_read_word(DynReg * addr,DynReg * dst,bool dword) {
	gen_protectflags();
	if (dword) dyn_call_function_pagefault_check((void *)&mem_readd_checked,"%Dd%Ip",addr,&core_dyn.readdata)
	else dyn_call_function_pagefault_check((void *)&mem_readw_checked,"%Dd%Ip",addr,&core_dyn.readdata)
	dyn_check_bool_exception_al();
	gen_mov_host(&core_dyn.readdata,dst,dword?4:2);
}
static void dyn_write_word(DynReg * addr,DynReg * val,bool dword) {
	gen_protectflags();
	if (dword) dyn_call_function_pagefault_check((void *)&mem_writed_checked_pf,"%Dd%Dd",addr,val)
	else dyn_call_function_pagefault_check((void *)&mem_writew_checked_pf,"%Dd%Dd",addr,val)
	dyn_check_bool_exception_al();
}
static void dyn_read_byte_release(DynReg * addr,DynReg * dst,bool high) {
	gen_protectflags();
	dyn_call_function_pagefault_check((void *)&mem_readb_checked,"%Drd%Ip",addr,&core_dyn.readdata);
	dyn_check_bool_exception_al();
	gen_mov_host(&core_dyn.readdata,dst,1,high?4:0);
}
static void dyn_write_byte_release(DynReg * addr,DynReg * val,bool high) {
	gen_protectflags();
	if (high) dyn_call_function_pagefault_check((void *)&mem_writeb_checked,"%Drd%Dh",addr,val)
	else dyn_call_function_pagefault_check((void *)&mem_writeb_checked,"%Drd%Dd",addr,val)
	dyn_check_bool_exception_al();
}
static void dyn_read_word_release(DynReg * addr,DynReg * dst,bool dword) {
	gen_protectflags();
	if (dword) dyn_call_function_pagefault_check((void *)&mem_readd_checked,"%Drd%Ip",addr,&core_dyn.readdata)
	else dyn_call_function_pagefault_check((void *)&mem_readw_checked,"%Drd%Ip",addr,&core_dyn.readdata)
	dyn_check_bool_exception_al();
	gen_mov_host(&core_dyn.readdata,dst,dword?4:2);
}
static void dyn_write_word_release(DynReg * addr,DynReg * val,bool dword) {
	gen_protectflags();
	if (dword) dyn_call_function_pagefault_check((void *)&mem_writed_checked,"%Drd%Dd",addr,val)
	else dyn_call_function_pagefault_check((void *)&mem_writew_checked,"%Drd%Dd",addr,val)
	dyn_check_bool_exception_al();
}

#else
// in an idle loop block, a read on the slow path keeps this pass from skipping
static void dyn_idle_slowread_mark(void) {
	if (dyn_idle.active) gen_save_host_direct(&dyn_idle_slowread,1);
}

#if C_TARGETCPU == X86

/* Segment limit check of a ModR/M memory operand, 32-bit x86 code generator. Emitted by the
 * memory access functions right after dyn_read_intro/dyn_write_intro, with the linear address in
 * both EAX and ECX and the flags already protected. The fast path is inline: ECX = address -
 * base + size-1, compared with the limit, both from Segs_check (regs.h); a carry
 * (access past offset FFFFFFFFh) or a failed compare calls dyn_seglimit_slow, which decides.
 * EDX may hold a guest register here and is kept. Both EAX and ECX hold the address afterwards.
 * A byte access with a 16-bit address in real or V86 mode cannot exceed a 64KB limit, so it gets
 * no check at all. */
static void dyn_seglimit_check_x86(DynReg * addr,const unsigned int size,const bool write) {
	if (!decode.ea_check || addr != decode.ea_reg || !do_seg_limits) return;
	if (size == 1 && !decode.big_addr && (!cpu.pmode || (reg_flags & FLAG_VM))) return;

	const unsigned int s = decode.ea_seg;

	cache_addw(0x05f6);		// test byte [Segs_check[s].access],read 1 / write 2: zero takes the slow path
	cache_addd((uint32_t)(uintptr_t)&Segs_check[s].access);
	cache_addb(write ? 0x02 : 0x01);
	uint8_t *ed=gen_create_branch(BR_Z);
	cache_addw(0x0d2b);		// sub ecx,[Segs_check[s].base]: the offset
	cache_addd((uint32_t)(uintptr_t)&Segs_check[s].base);
	cache_addw(0xc183);		// add ecx,size-1: carry when it runs past FFFFFFFFh
	cache_addb((uint8_t)(size-1u));
	uint8_t *wrap=gen_create_branch(BR_B);
	cache_addw(0x0d3b);		// cmp ecx,[Segs_check[s].limit]
	cache_addd((uint32_t)(uintptr_t)&Segs_check[s].limit);
	uint8_t *ok=gen_create_branch(BR_BE);
	gen_fill_branch(ed);
	gen_fill_branch(wrap);

	cache_addb(0x52);		// push edx
	cache_addb(0x50);		// push eax (the address, popped into ecx)
	cache_addb(0x68);		// push s | size << 8 | write << 16
	cache_addd((uint32_t)(s | (size << 8u) | (write ? 0x10000u : 0u)));
	cache_addb(0x50);		// push eax
	cache_addb(0xe8);		// call dyn_seglimit_slow
	cache_addd((uintptr_t)(&dyn_seglimit_slow) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	cache_addw(0xc483);		// add esp,8
	cache_addb(0x08);
	cache_addb(0x59);		// pop ecx
	cache_addb(0x5a);		// pop edx
	dyn_check_bool_exception_al();
	cache_addw(0xc18b);		// mov eax,ecx

	gen_fill_branch(ok);
	cache_addw(0xc88b);		// mov ecx,eax
}

static void dyn_read_intro(DynReg * addr,bool release_addr=true) {
	gen_protectflags();

	if (addr->genreg) {
		// addr already in a register
		uint8_t reg_idx=(uint8_t)addr->genreg->index;
		x86gen.regs[X86_REG_ECX]->Clear();
		if (reg_idx!=1) {
			cache_addw(0xc88b+(reg_idx<<8));	//Mov ecx,reg
		}
		x86gen.regs[X86_REG_EAX]->Clear();
		if (release_addr) gen_releasereg(addr);
	} else {
		// addr still in memory, directly move into ecx
		x86gen.regs[X86_REG_EAX]->Clear();
		x86gen.regs[X86_REG_ECX]->Clear();
		cache_addw(0x0d8b);		//Mov ecx,[data]
		cache_addd((uintptr_t)addr->data);
	}
	x86gen.regs[X86_REG_EDX]->Clear();

	cache_addw(0xc18b);		// mov eax,ecx
}

static bool mem_readb_checked_dcx86(PhysPt address) {
	return get_tlb_readhandler(address)->readb_checked(address, (uint8_t*)(&core_dyn.readdata));
}

static bool mem_readb_checked_dcx86_pagefault(PhysPt address) {
	DYN_PAGEFAULT_CHECK({
		return mem_readb_checked_dcx86(address);
	});
}

static void dyn_read_byte(DynReg * addr,DynReg * dst,bool high,bool release=false) {
	dyn_read_intro(addr,release);
	dyn_seglimit_check_x86(addr,1u,false);

	cache_addw(0xe8c1);		// shr eax,0x0c
	cache_addb(0x0c);
	cache_addw(0x048b);		// mov eax,paging.tlb.read[eax*TYPE uint32_t]
	cache_addb(0x85);
	cache_addd((uintptr_t)(&paging.tlb.read[0]));
	cache_addw(0xc085);		// test eax,eax
	uint8_t* je_loc=gen_create_branch(BR_Z);


	cache_addw(0x048a);		// mov al,[eax+ecx]
	cache_addb(0x08);

	uint8_t* jmp_loc=gen_create_jump();
	gen_fill_branch(je_loc);
	cache_addb(0x51);		// push ecx
	cache_addb(0xe8);
	cache_addd((uintptr_t)(&(use_dynamic_core_with_paging ? mem_readb_checked_dcx86_pagefault : mem_readb_checked_dcx86)) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	cache_addw(0xc483);		// add esp,4
	cache_addb(0x04);

	if (use_dynamic_core_with_paging) dyn_check_pagefault();
	dyn_check_bool_exception_al();
	dyn_idle_slowread_mark();

	cache_addw(0x058a);		//mov al,[]
	cache_addd((uintptr_t)(&core_dyn.readdata));

	gen_fill_jump(jmp_loc);

	x86gen.regs[X86_REG_EAX]->notusable=true;
	GenReg * genreg=FindDynReg(dst);
	x86gen.regs[X86_REG_EAX]->notusable=false;
	cache_addw(0xc08a+(genreg->index<<11)+(high?0x2000:0));
	dst->flags|=DYNFLG_CHANGED;
}

static bool mem_readd_checked_dcx86(PhysPt address) {
	if ((address & 0xfff)<0xffd) {
		HostPt tlb_addr=get_tlb_read(address);
		if (tlb_addr) {
			core_dyn.readdata=host_readd(tlb_addr+address);
			return false;
		} else {
			return get_tlb_readhandler(address)->readd_checked(address, (uint32_t*)&core_dyn.readdata);
		}
	} else return mem_unalignedreadd_checked(address, (uint32_t*)&core_dyn.readdata);
}

static bool mem_readd_checked_dcx86_pagefault(PhysPt address) {
	DYN_PAGEFAULT_CHECK({
		return mem_readd_checked_dcx86(address);
	});
}

static bool mem_readw_checked_dcx86(PhysPt address) {
	if ((address & 0xfff)<0xfff) {
		HostPt tlb_addr=get_tlb_read(address);
		if (tlb_addr) {
			*(uint16_t*)&core_dyn.readdata=host_readw(tlb_addr+address);
			return false;
		} else {
			return get_tlb_readhandler(address)->readw_checked(address, (uint16_t*)&core_dyn.readdata);
		}
	} else return mem_unalignedreadw_checked(address, (uint16_t*)&core_dyn.readdata);
}

static bool mem_readw_checked_dcx86_pagefault(PhysPt address) {
	DYN_PAGEFAULT_CHECK({
		return mem_readw_checked_dcx86(address);
	});
}

static void dyn_read_word(DynReg * addr,DynReg * dst,bool dword,bool release=false) {
	dyn_read_intro(addr,release);
	dyn_seglimit_check_x86(addr,dword?4u:2u,false);

	if (!dword) {
		x86gen.regs[X86_REG_EAX]->notusable=true;
		x86gen.regs[X86_REG_ECX]->notusable=true;
	}
	GenReg * genreg=FindDynReg(dst,dword);
	if (!dword) {
		x86gen.regs[X86_REG_EAX]->notusable=false;
		x86gen.regs[X86_REG_ECX]->notusable=false;
	}

	cache_addw(0xc8c1);     // ror eax, 12
	cache_addb(0x0c);
	cache_addb(0x3d);       // cmp eax, 0xFFD00000/0xFFF00000
	cache_addd(dword ? 0xffd00000:0xfff00000);
	uint8_t* jb_loc1=gen_create_branch(BR_NB);
	cache_addb(0x25);       // and eax, 0x000FFFFF
	cache_addd(0x000fffff);
	cache_addw(0x048b);		// mov eax,paging.tlb.read[eax*TYPE uint32_t]
	cache_addb(0x85);
	cache_addd((uintptr_t)(&paging.tlb.read[0]));
	cache_addw(0xc085);		// test eax,eax
	uint8_t* je_loc=gen_create_branch(BR_Z);

	if (!dword) cache_addb(0x66);
	cache_addw(0x048b+(genreg->index <<(8+3)));		// mov dest,[eax+ecx]
	cache_addb(0x08);

	uint8_t* jmp_loc=gen_create_jump();
	gen_fill_branch(jb_loc1);
	gen_fill_branch(je_loc);

	if (!dword) {
		cache_addw(0x0589+(genreg->index<<11));   // mov [core_dyn.readdata], dst
		cache_addd((uintptr_t)&core_dyn.readdata);
	}
	cache_addb(0x51);		// push ecx
	cache_addb(0xe8);
	if (dword) cache_addd((uintptr_t)(&(use_dynamic_core_with_paging ? mem_readd_checked_dcx86_pagefault : mem_readd_checked_dcx86)) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	else cache_addd((uintptr_t)(&(use_dynamic_core_with_paging ? mem_readw_checked_dcx86_pagefault : mem_readw_checked_dcx86)) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	cache_addw(0xc483);		// add esp,4
	cache_addb(0x04);

	if (use_dynamic_core_with_paging) dyn_check_pagefault();
	dyn_check_bool_exception_al();
	dyn_idle_slowread_mark();

	gen_mov_host(&core_dyn.readdata,dst,4);
	dst->flags|=DYNFLG_CHANGED;

	gen_fill_jump(jmp_loc);
}

static void dyn_write_intro(DynReg * addr,bool release_addr=true) {
	gen_protectflags();

	if (addr->genreg) {
		// addr in a register
		uint8_t reg_idx_addr=(uint8_t)addr->genreg->index;

		x86gen.regs[X86_REG_EAX]->Clear();
		x86gen.regs[X86_REG_EAX]->notusable=true;
		x86gen.regs[X86_REG_ECX]->Clear();
		x86gen.regs[X86_REG_ECX]->notusable=true;

		if (reg_idx_addr) {
			// addr!=eax
			cache_addb(0x8b);		//Mov eax,reg
			cache_addb(0xc0+reg_idx_addr);
		}
		if (release_addr) gen_releasereg(addr);
	} else {
		// addr still in memory, directly move into eax
		x86gen.regs[X86_REG_EAX]->Clear();
		x86gen.regs[X86_REG_EAX]->notusable=true;
		x86gen.regs[X86_REG_ECX]->Clear();
		x86gen.regs[X86_REG_ECX]->notusable=true;
		cache_addb(0xa1);		//Mov eax,[data]
		cache_addd((uintptr_t)addr->data);
	}

	cache_addw(0xc88b);		// mov ecx,eax
}

static void dyn_write_byte(DynReg * addr,DynReg * val,bool high,bool release=false) {
	dyn_write_intro(addr,release);
	dyn_seglimit_check_x86(addr,1u,true);

	GenReg * genreg=FindDynReg(val);
	cache_addw(0xe9c1);		// shr ecx,0x0c
	cache_addb(0x0c);
	cache_addw(0x0c8b);		// mov ecx,paging.tlb.write[ecx*TYPE uint32_t]
	cache_addb(0x8d);
	cache_addd((uintptr_t)(&paging.tlb.write[0]));
	cache_addw(0xc985);		// test ecx,ecx
	uint8_t* je_loc=gen_create_branch(BR_Z);

	cache_addw(0x0488+(genreg->index<<11)+(high?0x2000:0));		// mov [eax+ecx],reg
	cache_addb(0x08);

	uint8_t* jmp_loc=gen_create_jump();
	gen_fill_branch(je_loc);

	cache_addb(0x52);	// push edx
	if (GCC_UNLIKELY(high)) cache_addw(0xe086+((genreg->index+(genreg->index<<3))<<8));
	cache_addb(0x50+genreg->index);
	cache_addb(0x50);	// push eax
	if (GCC_UNLIKELY(high)) cache_addw(0xe086+((genreg->index+(genreg->index<<3))<<8));
	cache_addb(0xe8);
	cache_addd((uintptr_t)(&(use_dynamic_core_with_paging ? mem_writeb_checked_pagefault : mem_writeb_checked)) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	cache_addw(0xc483);		// add esp,8
	cache_addb(0x08);
	cache_addb(0x5a);		// pop edx

	// Restore registers to be used again
	x86gen.regs[X86_REG_EAX]->notusable=false;
	x86gen.regs[X86_REG_ECX]->notusable=false;

	if (use_dynamic_core_with_paging) dyn_check_pagefault();
	dyn_check_bool_exception_al();

	gen_fill_jump(jmp_loc);
}

static void dyn_write_word(DynReg * addr,DynReg * val,bool dword,bool release=false) {
	dyn_write_intro(addr,release);
	dyn_seglimit_check_x86(addr,dword?4u:2u,true);

	GenReg * genreg=FindDynReg(val);
	cache_addw(0xc9c1);     // ror ecx, 12
	cache_addb(0x0c);
	cache_addw(0xf981);     // cmp ecx, 0xFFD00000/0xFFF00000
	cache_addd(dword ? 0xffd00000:0xfff00000);
	uint8_t* jb_loc1=gen_create_branch(BR_NB);
	cache_addw(0xe181);     // and ecx, 0x000FFFFF
	cache_addd(0x000fffff);
	cache_addw(0x0c8b);		// mov ecx,paging.tlb.write[ecx*TYPE uint32_t]
	cache_addb(0x8d);
	cache_addd((uintptr_t)(&paging.tlb.write[0]));
	cache_addw(0xc985);		// test ecx,ecx
	uint8_t* je_loc=gen_create_branch(BR_Z);

	if (!dword) cache_addb(0x66);
	cache_addw(0x0489+(genreg->index <<(8+3)));		// mov [eax+ecx],reg
	cache_addb(0x08);

	uint8_t* jmp_loc=gen_create_jump();
	gen_fill_branch(jb_loc1);
	gen_fill_branch(je_loc);

	cache_addb(0x52);	// push edx
	cache_addb(0x50+genreg->index);
	cache_addb(0x50);	// push eax
	cache_addb(0xe8);
	if (dword) cache_addd((uintptr_t)(&(use_dynamic_core_with_paging ? mem_writed_checked_pagefault : mem_writed_checked)) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	else cache_addd((uintptr_t)(&(use_dynamic_core_with_paging ? mem_writew_checked_pagefault : mem_writew_checked)) - (uintptr_t)cache_rwtox(cache.pos) - (uintptr_t)4);
	cache_addw(0xc483);		// add esp,8
	cache_addb(0x08);
	cache_addb(0x5a);		// pop edx

	// Restore registers to be used again
	x86gen.regs[X86_REG_EAX]->notusable=false;
	x86gen.regs[X86_REG_ECX]->notusable=false;

	if (use_dynamic_core_with_paging) dyn_check_pagefault();
	dyn_check_bool_exception_al();

	gen_fill_jump(jmp_loc);
}

#else // X86_64

/* Segment limit check of a ModR/M memory operand (see core_normal/seglimit.h).
 * The fast path is inline: offset = addr - base, plus size-1, compared with the limit, both
 * from Segs_check (regs.h), which also covers expand-down segments. An access that runs past
 * offset FFFFFFFFh (carry from the add) takes the slow path too. Only when it fails does
 * dyn_seglimit_slow decide, which also handles the unchecked limit FFFFFFFFh and the "segment
 * limits" setting.
 * A byte access with a 16-bit address in real or V86 mode cannot exceed a 64KB
 * limit, so it gets no check at all. */
static bool dyn_stack_limit_faults(const LinearPt lin,const uint32_t size);

/* The limit check of an access: segment | size << 8 | write << 16, as dyn_seglimit_slow takes it, or
 * DYN_LIMIT_STACK added for PUSH and POP, whose slow check is dyn_stack_limit_faults, the stack rule
 * (expand-down top from the stack size, no fault at the FFFFFFFFh limit). 0: no check */
#define DYN_LIMIT_STACK 0x20000u
static Bitu dyn_limit_info(DynReg * addr,const unsigned int size,const bool write,const bool stack) {
	if (!do_seg_limits) return 0;
	const Bitu access = (size << 8u) | (write ? 0x10000u : 0u);
	if (stack) return (Bitu)ss | access | DYN_LIMIT_STACK;
	if (!decode.ea_check || addr != decode.ea_reg) return 0;
	if (size == 1 && !decode.big_addr && (!cpu.pmode || (reg_flags & FLAG_VM))) return 0;
	return (Bitu)decode.ea_seg | access;
}

/* The inline compare for the linear address in host register src, tmp is changed. The branches to take
 * when it cannot decide go to slow, returns how many (up to three) */
static unsigned int dyn_limit_fast(const int src,const int tmp,const Bitu info,uint8_t ** slow) {
	const Bitu s = info & 0xFFu;
	const Bitu size = (info >> 8u) & 0xFFu;
	unsigned int n = 0;

	opcode(0).setea(5,-1,0,(Bits)&Segs_check[s].access-(Bits)&cpu_regs).setimm((info & 0x10000u)?2:1,1).Emit8(0xF6); // test byte [Segs_check[s].access],read 1 / write 2
	slow[n++]=gen_create_branch(BR_Z);
	opcode(tmp).setrm(src).Emit8(0x8B); // mov tmpd,src
	opcode(tmp).setea(5,-1,0,(Bits)&Segs_check[s].base-(Bits)&cpu_regs).Emit8(0x2B); // sub tmpd,[Segs_check[s].base]: the offset
	if (size > 1) {
		opcode(0).setrm(tmp).setimm(size-1,1).Emit8(0x83); // add tmpd,size-1: carry when it runs past FFFFFFFFh
		slow[n++]=gen_create_branch(BR_B);
	}
	opcode(tmp).setea(5,-1,0,(Bits)&Segs_check[s].limit-(Bits)&cpu_regs).Emit8(0x3B); // cmp tmpd,[Segs_check[s].limit]
	slow[n++]=gen_create_branch(BR_NBE);
	return n;
}

/* the limit check without an access: for operands that a function reads or writes, or in two parts */
static void dyn_seglimit_check(DynReg * addr,const unsigned int size,const bool write) {
	const Bitu info = dyn_limit_info(addr,size,write,false);
	if (!info) return;

	DynState callstate;
	uint8_t tmp;

	gen_protectflags();
	GenReg *gensrc = FindDynReg(addr);
	gensrc->notusable = true;
	tmp = GetNextReg();
	gensrc->notusable = false;
	dyn_savestate(&callstate);

	uint8_t *slow[3];
	const unsigned int slow_count = dyn_limit_fast(gensrc->index,tmp,info,slow);
	uint8_t *ok=gen_create_short_jump();
	for (unsigned int i=0;i<slow_count;i++) gen_fill_branch(slow[i]);

	if (gensrc->index != ARG0_REG) {
		x64gen.regs[reg_args[0]]->Clear();
		opcode(ARG0_REG).setrm(gensrc->index).Emit8(0x8B); // mov ARG0,src
	}
	x64gen.regs[reg_args[1]]->Clear();
	gen_load_imm(ARG1_REG,info);
	gen_call_ptr((void*)&dyn_seglimit_slow);
	dyn_check_bool_exception_al();

	dyn_synchstate(&callstate);
	gen_fill_short_jump(ok);
}

#define DYN_INLINE_STACK_ACCESS

/* The slow path of an access, for all cases that the inline code leaves: the limit check has to look
 * closer (limit is from dyn_limit_info), an operand across two pages, no direct TLB pointer. Return
 * true for an exception, the _pf functions for a page fault too. */
static INLINE bool dyn_access_limit_faults(const PhysPt address,const Bitu limit) {
	if (!limit) return false;
	// the inline compare again: mostly the limit is fine and the page has no TLB pointer (video memory)
	const SegCheck &c = Segs_check[limit & 0xFFu];
	const uint32_t first = (uint32_t)address - c.base;
	const uint32_t last = first + (uint32_t)((limit >> 8u) & 0xFFu) - 1u;
	if ((c.access & ((limit & 0x10000u) ? 2u : 1u)) && last >= first && last <= c.limit) return false;
	if (limit & DYN_LIMIT_STACK) return dyn_stack_limit_faults((LinearPt)address,(uint32_t)((limit >> 8u) & 0xFFu));
	return dyn_seglimit_slow(address,limit);
}
static bool dyn_access_readb(PhysPt address,uint8_t * dst,Bitu limit) {
	return dyn_access_limit_faults(address,limit) || mem_readb_checked(address,dst);
}
static bool dyn_access_readb_pf(PhysPt address,uint8_t * dst,Bitu limit) {
	DYN_PAGEFAULT_CHECK_MEM({
		return dyn_access_readb(address,dst,limit);
	});
}
static bool dyn_access_writeb(PhysPt address,Bitu val,Bitu limit) {
	return dyn_access_limit_faults(address,limit) || mem_writeb_checked(address,(uint8_t)val);
}
static bool dyn_access_writeb_pf(PhysPt address,Bitu val,Bitu limit) {
	DYN_PAGEFAULT_CHECK_MEM({
		return dyn_access_writeb(address,val,limit);
	});
}
static bool dyn_access_readw(PhysPt address,uint16_t * dst,Bitu limit) {
	return dyn_access_limit_faults(address,limit) || mem_readw_checked(address,dst);
}
static bool dyn_access_readw_pf(PhysPt address,uint16_t * dst,Bitu limit) {
	DYN_PAGEFAULT_CHECK_MEM({
		return dyn_access_readw(address,dst,limit);
	});
}
static bool dyn_access_writew(PhysPt address,Bitu val,Bitu limit) {
	return dyn_access_limit_faults(address,limit) || mem_writew_checked(address,(uint16_t)val);
}
static bool dyn_access_writew_pf(PhysPt address,Bitu val,Bitu limit) {
	DYN_PAGEFAULT_CHECK_MEM({
		return dyn_access_writew(address,val,limit);
	});
}
static bool dyn_access_readd(PhysPt address,uint32_t * dst,Bitu limit) {
	return dyn_access_limit_faults(address,limit) || mem_readd_checked(address,dst);
}
static bool dyn_access_readd_pf(PhysPt address,uint32_t * dst,Bitu limit) {
	DYN_PAGEFAULT_CHECK_MEM({
		return dyn_access_readd(address,dst,limit);
	});
}
static bool dyn_access_writed(PhysPt address,Bitu val,Bitu limit) {
	return dyn_access_limit_faults(address,limit) || mem_writed_checked(address,(uint32_t)val);
}
static bool dyn_access_writed_pf(PhysPt address,Bitu val,Bitu limit) {
	DYN_PAGEFAULT_CHECK_MEM({
		return dyn_access_writed(address,val,limit);
	});
}

/* the third argument and the call */
static void dyn_access_call(void * func,const Bitu limit) {
	GenReg *gen = x64gen.regs[reg_args[2]];
	gen->Clear();
	gen_load_imm(gen->index,limit);
	gen_call_ptr(func);
	dyn_check_mem_exception_al();
}

static void dyn_read_word(DynReg * addr,DynReg * dst,bool dword,bool release=false,bool stack=false) {
	DynState callstate;
	uint8_t tmp;

	const Bitu limit = dyn_limit_info(addr,dword?4u:2u,false,stack);
	gen_protectflags();
	GenReg *gensrc = FindDynReg(addr);
	if (dword && release) gen_releasereg(addr);
	GenReg *gendst = FindDynReg(dst,dword);
	if (!dword && release) gen_releasereg(addr);
	gensrc->notusable = true;
	tmp = GetNextReg();
	gensrc->notusable = false;
	dyn_savestate(&callstate);

	uint8_t *slow[4];
	unsigned int slow_count = limit ? dyn_limit_fast(gensrc->index,tmp,limit,slow) : 0;
	opcode(tmp).set64().setea(gensrc->index,-1,0,dword?3:1).Emit8(0x8D); // lea tmp, [dst+(dword?3:1)]
	if (dword) {
		opcode(4).set64().setimm(~0xFFF,4).setrm(tmp).Emit8(0x81); // and tmp, ~0xFFF
		opcode(gensrc->index).set64().setrm(tmp).Emit8(0x39); // cmp tmp,src
		slow[slow_count++]=gen_create_branch(BR_NBE);
	} else {
		opcode(0,false).setimm(0xFFF,2).setrm(tmp).Emit8(0xF7); // test tmpw,0xFFF
		slow[slow_count++]=gen_create_branch(BR_Z);
	}

	opcode(5).setrm(tmp).setimm(12,1).Emit8(0xC1); // shr tmpd,12
	// mov tmp, [8*tmp+paging.tlb.read(rbp)]
	opcode(tmp).set64().setea(5,tmp,3,(Bits)paging.tlb.read-(Bits)&cpu_regs).Emit8(0x8B);
	opcode(tmp).set64().setrm(tmp).Emit8(0x85); // test tmp,tmp
	uint8_t *nomap=gen_create_branch(BR_Z);
	//mov dst, [tmp+src]
	opcode(gendst->index,dword).setea(tmp,gensrc->index).Emit8(0x8B);
	uint8_t* jmp_loc = gen_create_jump();

	gen_fill_branch(nomap);
	for (unsigned int i=0;i<slow_count;i++) gen_fill_branch(slow[i]);

	if (gensrc->index != ARG0_REG) {
		x64gen.regs[reg_args[0]]->Clear();
		opcode(ARG0_REG).setrm(gensrc->index).Emit8(0x8B);
	}
	gendst->Clear();
	x64gen.regs[reg_args[1]]->Clear();
	gen_load_imm(ARG1_REG, (Bitu)dst->data);
	if (use_dynamic_core_with_paging) dyn_access_call(dword ? (void*)&dyn_access_readd_pf : (void*)&dyn_access_readw_pf,limit);
	else dyn_access_call(dword ? (void*)&dyn_access_readd : (void*)&dyn_access_readw,limit);
	dyn_idle_slowread_mark();

	dyn_synchstate(&callstate);
	dst->flags |= DYNFLG_CHANGED;
	gen_fill_jump(jmp_loc);
}

static void dyn_read_byte(DynReg * addr,DynReg * dst,bool high,bool release=false) {
	DynState callstate;
	uint8_t tmp;

	const Bitu limit = dyn_limit_info(addr,1u,false,false);
	gen_protectflags();
	GenReg *gensrc = FindDynReg(addr);
	GenReg *gendst = FindDynReg(dst);
	tmp = GetNextReg(high);
	if (release) gen_releasereg(addr);
	dyn_savestate(&callstate);

	if (high && gendst->index>3) IllegalOption("dyn_read_byte");

	uint8_t *slow[3];
	const unsigned int slow_count = limit ? dyn_limit_fast(gensrc->index,tmp,limit,slow) : 0;

	opcode(tmp).setrm(gensrc->index).Emit8(0x8B); // mov tmp, src
	opcode(5).setrm(tmp).setimm(12,1).Emit8(0xC1); // shr tmp,12
	// mov tmp, [8*tmp+paging.tlb.read(rbp)]
	opcode(tmp).set64().setea(5,tmp,3,(Bits)paging.tlb.read-(Bits)&cpu_regs).Emit8(0x8B);
	opcode(tmp).set64().setrm(tmp).Emit8(0x85); // test tmp,tmp
	uint8_t *nomap=gen_create_branch(BR_Z);

	int src = gensrc->index;
	if (high && src>=8) { // can't use REX prefix with high-byte reg
		opcode(tmp).set64().setrm(src).Emit8(0x03); // add tmp, src
		src = -1;
	}
	// mov dst, byte [tmp+src]
	opcode(gendst->index,true,high?4:0).setea(tmp,src).Emit8(0x8A);
	uint8_t* jmp_loc=gen_create_jump();

	gen_fill_branch(nomap);
	for (unsigned int i=0;i<slow_count;i++) gen_fill_branch(slow[i]);
	if (gensrc->index != ARG0_REG) {
		x64gen.regs[reg_args[0]]->Clear();
		opcode(ARG0_REG).setrm(gensrc->index).Emit8(0x8B); // mov ARG0,src
	}
	x64gen.regs[reg_args[1]]->Clear();
	gen_load_imm(ARG1_REG, (Bitu)(high?((uint8_t*)dst->data)+1:dst->data));
	gendst->Clear();
	dyn_access_call(use_dynamic_core_with_paging ? (void*)&dyn_access_readb_pf : (void*)&dyn_access_readb,limit);
	dyn_idle_slowread_mark();

	dyn_synchstate(&callstate);
	dst->flags |= DYNFLG_CHANGED;
	gen_fill_jump(jmp_loc);
}

/* A write of size bytes of val at the linear address in addr whose page has no direct pointer in
 * the TLB: when its write handler is a dynamic core code page (the CodePageHandler vtable) that
 * takes writes directly (fast_write) and no translated code covers the bytes written (write_map),
 * store into the page memory and jump to done; else go on to the C call that follows. tmp and tmp2
 * are free registers (both below 8 for a high byte register value). Returns false and emits
 * nothing when paging.tlb.writehandler is out of reach of a 32-bit displacement from cpu_regs. */
static bool dyn_codepage_write_inline(int addr,int val,int tmp,int tmp2,unsigned int size,bool high,uint8_t** done) {
	const Bits wh=(Bits)paging.tlb.writehandler-(Bits)&cpu_regs;
	if (wh != (Bits)(int32_t)wh) return false;
	dyn_codepage_layout_init();
	uint8_t* slow[3];

	opcode(tmp).setrm(addr).Emit8(0x8B);				// mov tmpd,addrd
	opcode(5).setrm(tmp).setimm(12,1).Emit8(0xC1);			// shr tmpd,12
	opcode(tmp).set64().setea(5,tmp,3,wh).Emit8(0x8B);		// mov tmp,[rbp+tmp*8+writehandler]
	gen_load_imm(tmp2,(Bitu)dyn_codepage_layout.vptr);		// mov tmp2,vptr
	opcode(tmp2).set64().setea(tmp).Emit8(0x39);			// cmp [tmp],tmp2
	slow[0]=gen_create_branch(BR_NZ);
	opcode(tmp2).setrm(addr).Emit8(0x8B);				// mov tmp2d,addrd
	opcode(4).setrm(tmp2).setimm(0xFFF,4).Emit8(0x81);		// and tmp2d,0xfff
	if (size==1) opcode(7).setea(tmp,tmp2,0,dyn_codepage_layout.write_map).setimm(0,1).Emit8(0x80);
	else opcode(7,size==4).setea(tmp,tmp2,0,dyn_codepage_layout.write_map).setimm(0,1).Emit8(0x83);
	slow[1]=gen_create_branch(BR_NZ);				// cmp byte/word/dword [tmp+tmp2+write_map],0
	opcode(tmp).set64().setea(tmp,-1,0,dyn_codepage_layout.fast_write).Emit8(0x8B);	// mov tmp,[tmp+fast_write]
	opcode(tmp).set64().setrm(tmp).Emit8(0x85);			// test tmp,tmp
	slow[2]=gen_create_branch(BR_Z);
	if (size==1) opcode(val,true,high?4:0).setea(tmp,tmp2).Emit8(0x88);	// mov [tmp+tmp2],val8
	else opcode(val,size==4).setea(tmp,tmp2).Emit8(0x89);		// mov [tmp+tmp2],val16/32
	*done=gen_create_jump();
	for (unsigned int i=0;i<3;i++) gen_fill_branch(slow[i]);
	return true;
}

/* The same as a shared routine for these registers, made when it is needed first: nearly every write needs
 * this code, few run it. The routine returns with the carry flag set when it has stored the value. */
static bool dyn_codepage_write_shared(int addr,int val,int tmp,int tmp2,unsigned int size,bool high,uint8_t** done) {
	static std::unordered_map<uint32_t,uint8_t*> routines;
	static Bitu used=0;

	const uint32_t key=(uint32_t)(addr | (val<<4) | (tmp<<8) | (tmp2<<12)) | (size<<16) | (high?0x80000u:0u);
	uint8_t* &routine=routines[key];
	if (!routine) {
		if (used+128 > CACHE_SHARED) return dyn_codepage_write_inline(addr,val,tmp,tmp2,size,high,done);
		uint8_t* const pos=cache.pos;
		uint8_t* const start=cache.pos=cache_code_shared+used;
		uint8_t* stored=nullptr;
		if (!dyn_codepage_write_inline(addr,val,tmp,tmp2,size,high,&stored)) {
			cache.pos=pos;
			return false;
		}
		cache_addw(0xc3f8);			// clc; ret
		gen_fill_jump(stored);
		cache_addw(0xc3f9);			// stc; ret
		used+=((Bitu)(cache.pos-start)+15u)&~(Bitu)15u;
		cache.pos=pos;
		routine=start;
	}
	cache_addb(0xe8);				// call routine
	cache_addd((uint32_t)(routine-(cache.pos+4)));
	*done=gen_create_branch_long(BR_B);
	return true;
}

static void dyn_write_word(DynReg * addr,DynReg * val,bool dword,bool release=false,bool stack=false) {
	DynState callstate;
	uint8_t tmp;

	const Bitu limit = dyn_limit_info(addr,dword?4u:2u,true,stack);
	gen_protectflags();
	GenReg *gendst = FindDynReg(addr);
	GenReg *genval = FindDynReg(val);
	tmp = GetNextReg();
	GenReg* gentmp = dyn_genreg_of_index(tmp);
	gentmp->notusable=true;
	const uint8_t tmp2 = GetNextReg();
	gentmp->notusable=false;
	if (release) gen_releasereg(addr);
	dyn_savestate(&callstate);

	uint8_t *slow[4];
	unsigned int slow_count = limit ? dyn_limit_fast(gendst->index,tmp,limit,slow) : 0;
	opcode(tmp).set64().setea(gendst->index,-1,0,dword?3:1).Emit8(0x8D); // lea tmp, [dst+(dword?3:1)]
	if (dword) {
		opcode(4).set64().setimm(~0xFFF,4).setrm(tmp).Emit8(0x81); // and tmp, ~0xFFF
		opcode(gendst->index).set64().setrm(tmp).Emit8(0x39); // cmp tmp,dst
		slow[slow_count++]=gen_create_branch(BR_NBE);
	} else {
		opcode(0,false).setimm(0xFFF,2).setrm(tmp).Emit8(0xF7); // test tmpw,0xFFF
		slow[slow_count++]=gen_create_branch(BR_Z);
	}

	opcode(5).setrm(tmp).setimm(12,1).Emit8(0xC1); // shr tmpd,12
	// mov tmp, [8*tmp+paging.tlb.write(rbp)]
	opcode(tmp).set64().setea(5,tmp,3,(Bits)paging.tlb.write-(Bits)&cpu_regs).Emit8(0x8B);
	opcode(tmp).set64().setrm(tmp).Emit8(0x85); // test tmp,tmp
	uint8_t *nomap=gen_create_branch(BR_Z);
	//mov [tmp+src], dst
	opcode(genval->index,dword).setea(tmp,gendst->index).Emit8(0x89);
	uint8_t* jmp_loc = gen_create_jump();

	for (unsigned int i=0;i<slow_count;i++) gen_fill_branch(slow[i]);
	uint8_t* slow_jmp = gen_create_short_jump();
	gen_fill_branch(nomap);
	uint8_t* cp_done=nullptr;
	dyn_codepage_write_shared(gendst->index,genval->index,tmp,tmp2,dword?4u:2u,false,&cp_done);
	gen_fill_short_jump(slow_jmp);

	if (gendst->index != ARG0_REG) {
		x64gen.regs[reg_args[0]]->Clear();
		opcode(ARG0_REG).setrm(gendst->index).Emit8(0x8B);
	}
	gen_load_arg_reg(1, val, dword ? "d":"w");
	if (use_dynamic_core_with_paging) dyn_access_call(dword ? (void*)&dyn_access_writed_pf : (void*)&dyn_access_writew_pf,limit);
	else dyn_access_call(dword ? (void*)&dyn_access_writed : (void*)&dyn_access_writew,limit);
	dyn_synchstate(&callstate);
	gen_fill_jump(jmp_loc);
	if (cp_done) gen_fill_branch_long(cp_done);
}

static void dyn_write_byte(DynReg * addr,DynReg * val,bool high,bool release=false) {
	DynState callstate;
	uint8_t tmp;

	const Bitu limit = dyn_limit_info(addr,1u,true,false);
	gen_protectflags();
	GenReg *gendst = FindDynReg(addr);
	GenReg *genval = FindDynReg(val);
	tmp = GetNextReg(high);
	GenReg* gentmp = dyn_genreg_of_index(tmp);
	gentmp->notusable=true;
	const uint8_t tmp2 = GetNextReg(high);
	gentmp->notusable=false;
	if (release) gen_releasereg(addr);
	dyn_savestate(&callstate);

	if (genval->index>3) IllegalOption("dyn_write_byte");

	uint8_t *slow[3];
	const unsigned int slow_count = limit ? dyn_limit_fast(gendst->index,tmp,limit,slow) : 0;

	opcode(tmp).setrm(gendst->index).Emit8(0x8B); // mov tmpd, dst
	opcode(5).setrm(tmp).setimm(12,1).Emit8(0xC1); // shr tmpd,12
	// mov tmp, [8*tmp+paging.tlb.write(rbp)]
	opcode(tmp).set64().setea(5,tmp,3,(Bits)paging.tlb.write-(Bits)&cpu_regs).Emit8(0x8B);
	opcode(tmp).set64().setrm(tmp).Emit8(0x85); // test tmp,tmp
	uint8_t *nomap=gen_create_branch(BR_Z);

	int dst = gendst->index;
	if (high && dst>=8) { // can't use REX prefix with high-byte reg
		opcode(tmp).set64().setrm(dst).Emit8(0x03); // add tmp, dst
		dst = -1;
	}
	// mov byte [tmp+src], val
	opcode(genval->index,true,high?4:0).setea(tmp,dst).Emit8(0x88);

	uint8_t* jmp_loc=gen_create_jump();	// long: the inline code page write follows
	uint8_t* slow_jmp=nullptr;
	if (slow_count) {
		for (unsigned int i=0;i<slow_count;i++) gen_fill_branch(slow[i]);
		slow_jmp=gen_create_short_jump();
	}
	gen_fill_branch(nomap);
	uint8_t* cp_done=nullptr;
	dyn_codepage_write_shared(gendst->index,genval->index,tmp,tmp2,1u,high,&cp_done);
	if (slow_jmp) gen_fill_short_jump(slow_jmp);

	if (gendst->index != ARG0_REG) {
		x64gen.regs[reg_args[0]]->Clear();
		opcode(ARG0_REG).setrm(gendst->index).Emit8(0x8B); // mov ARG0,dst
	}
	gen_load_arg_reg(1, val, high ? "h":"l");
	dyn_access_call(use_dynamic_core_with_paging ? (void*)&dyn_access_writeb_pf : (void*)&dyn_access_writeb,limit);

	dyn_synchstate(&callstate);
	gen_fill_jump(jmp_loc);
	if (cp_done) gen_fill_branch_long(cp_done);
}

#endif
static void dyn_read_word_release(DynReg * addr,DynReg * dst,bool dword) {
	dyn_read_word(addr,dst,dword,addr!=dst);
}
static void dyn_read_byte_release(DynReg * addr,DynReg * dst,bool high) {
	dyn_read_byte(addr,dst,high,addr!=dst);
}
static void dyn_write_word_release(DynReg * addr,DynReg * val,bool dword) {
	dyn_write_word(addr,val,dword,true);
}
static void dyn_write_byte_release(DynReg * addr,DynReg * src,bool high) {
	dyn_write_byte(addr,src,high,true);
}
#endif


/* The stack limit check of PUSH and POP (as Core_StackLimitCheck in core_normal/seglimit.h): the
 * offset is the linear address less the SS base; an expand-down stack ends at FFFFFFFFh with the B
 * bit (a 32-bit stack), else FFFFh. A violation raises #SS(0). */
static bool dyn_stack_limit_faults(const LinearPt lin,const uint32_t size) {
	if (!do_seg_limits) return false;
	const uint32_t off = (uint32_t)(lin - SegPhys(ss));
	const uint64_t last = (uint64_t)off + (uint64_t)size - 1ull;
	const uint32_t lim = (uint32_t)SegLimit(ss);
	bool bad;
	if (Segs.expanddown[ss])
		bad = (off <= lim && lim != 0) || last > (cpu.stack.big ? 0xFFFFFFFFull : 0xFFFFull);
	else
		bad = last > (uint64_t)lim && lim != 0xFFFFFFFFu;
	return bad && CPU_PrepareException(EXCEPTION_SS,0);
}
#if !defined(DYN_INLINE_STACK_ACCESS)
static bool dyn_stack_writew(const LinearPt address,const uint16_t val) {
	if (dyn_stack_limit_faults(address,2u)) return true;
	return mem_writew_checked(address,val);
}
static bool dyn_stack_writed(const LinearPt address,const uint32_t val) {
	if (dyn_stack_limit_faults(address,4u)) return true;
	return mem_writed_checked(address,val);
}
static bool dyn_stack_readw(const LinearPt address,uint16_t * const val) {
	if (dyn_stack_limit_faults(address,2u)) return true;
	return mem_readw_checked(address,val);
}
static bool dyn_stack_readd(const LinearPt address,uint32_t * const val) {
	if (dyn_stack_limit_faults(address,4u)) return true;
	return mem_readd_checked(address,val);
}
#endif

/* PUSHA and POPA, the registers in memory. The usual case, a stack frame inside one page with a direct
 * TLB pointer, takes one limit check and no calls. The rest goes element by element, with a stack
 * that wraps around too. A fault leaves ESP as it was and the instruction restarts (POPA: the registers
 * already read keep their new values, as on a real CPU). A frame on a page with translated code may
 * end this block, the normal core then runs PUSHA again. */
static const uint8_t dyn_pusha_order[8] = {REGI_DI,REGI_SI,REGI_BP,REGI_SP,REGI_BX,REGI_DX,REGI_CX,REGI_AX};	// from the lowest address

static bool dyn_pusha(Bitu big) {
	const uint32_t size = big ? 4u : 2u;
	const uint32_t off = (reg_esp - 8u*size) & cpu.stack.mask;
	const LinearPt lin = SegPhys(ss) + off;

	if (off <= cpu.stack.mask - (8u*size-1u) && (lin & 0xFFFu) <= 0x1000u - 8u*size) {
		const HostPt tlb = get_tlb_write(lin);
		if (tlb) {
			if (dyn_stack_limit_faults(lin,8u*size)) return true;
			const HostPt p = tlb + lin;
			for (unsigned int i=0;i < 8;i++) {
				if (big) host_writed(p+i*4u,reg_32(dyn_pusha_order[i]));
				else host_writew(p+i*2u,reg_16(dyn_pusha_order[i]));
			}
			reg_esp = (reg_esp & cpu.stack.notmask) | off;
			return false;
		}
	}
	for (unsigned int i=8;i-- > 0;) {
		const LinearPt a = SegPhys(ss) + ((off + i*size) & cpu.stack.mask);
		if (dyn_stack_limit_faults(a,size)) return true;
		if (big) { if (mem_writed_checked(a,reg_32(dyn_pusha_order[i]))) return true; }
		else if (mem_writew_checked(a,reg_16(dyn_pusha_order[i]))) return true;
	}
	reg_esp = (reg_esp & cpu.stack.notmask) | off;
	return false;
}

static bool dyn_popa(Bitu big) {
	const uint32_t size = big ? 4u : 2u;
	const uint32_t off = reg_esp & cpu.stack.mask;
	const LinearPt lin = SegPhys(ss) + off;

	const HostPt tlb = (off <= cpu.stack.mask - (8u*size-1u) && (lin & 0xFFFu) <= 0x1000u - 8u*size) ? get_tlb_read(lin) : nullptr;
	if (tlb && dyn_stack_limit_faults(lin,8u*size)) return true;
	for (unsigned int i=0;i < 8;i++) {
		const LinearPt a = SegPhys(ss) + ((off + i*size) & cpu.stack.mask);
		uint32_t val;
		if (tlb) {
			val = big ? host_readd(tlb+a) : host_readw(tlb+a);
		} else {
			if (dyn_stack_limit_faults(a,size)) return true;
			val = big ? mem_readd(a) : mem_readw(a);
		}
		if (i == 3) continue;	// not (E)SP
		if (big) reg_32(dyn_pusha_order[i]) = val;
		else reg_16(dyn_pusha_order[i]) = (uint16_t)val;
	}
	reg_esp = (reg_esp & cpu.stack.notmask) | ((off + 8u*size) & cpu.stack.mask);
	return false;
}

static void dyn_pusha_popa(void * func) {
	gen_protectflags();
	dyn_save_noncritical_regs();
	dyn_call_function_pagefault_check(func,"%Id",decode.big_op?1:0);
	dyn_check_bool_exception_al();
}

static void dyn_push(DynReg * dynreg) {
	gen_protectflags();
	gen_lea(DREG(STACK),DREG(ESP),nullptr,0,decode.big_op?(-4):(-2));
	gen_dop_word(DOP_MOV,true,DREG(NEWESP),DREG(ESP));
	gen_dop_word_var(DOP_AND,true,DREG(STACK),&cpu.stack.mask);
	gen_dop_word_var(DOP_AND,true,DREG(NEWESP),&cpu.stack.notmask);
	gen_dop_word(DOP_OR,true,DREG(NEWESP),DREG(STACK));
	gen_dop_word(DOP_ADD,true,DREG(STACK),DREG(SS));
#if defined(DYN_INLINE_STACK_ACCESS)
	/* inline limit check and TLB fast path; the slow paths raise the same faults as the helpers */
	dyn_write_word(DREG(STACK),dynreg,decode.big_op,true,true);
#else
	if (decode.big_op) {
		dyn_call_function_pagefault_check((void *)&dyn_stack_writed,"%Drd%Dd",DREG(STACK),dynreg);
	} else {
		//Can just push the whole 32-bit word as operand
		dyn_call_function_pagefault_check((void *)&dyn_stack_writew,"%Drd%Dd",DREG(STACK),dynreg);
	}
	dyn_check_bool_exception_al();
#endif
	/* everything was ok, change register now */
	gen_dop_word(DOP_MOV,true,DREG(ESP),DREG(NEWESP));
	gen_releasereg(DREG(NEWESP));
}

/* read a stack element at linear address DREG(STACK), with the limit check; the register is written only
 * when the read succeeds */
static void dyn_stack_read(DynReg * dynreg) {
#if defined(DYN_INLINE_STACK_ACCESS)
	dyn_read_word(DREG(STACK),dynreg,decode.big_op,true,true);
#else
	if (decode.big_op) {
		dyn_call_function_pagefault_check((void *)&dyn_stack_readd,"%Drd%Ip",DREG(STACK),&core_dyn.readdata);
	} else {
		dyn_call_function_pagefault_check((void *)&dyn_stack_readw,"%Drd%Ip",DREG(STACK),&core_dyn.readdata);
	}
	dyn_check_bool_exception_al();
	gen_mov_host(&core_dyn.readdata,dynreg,decode.big_op?4:2);
#endif
}

static void dyn_pop(DynReg * dynreg) {
	gen_protectflags();
	gen_dop_word(DOP_MOV,true,DREG(STACK),DREG(ESP));
	gen_dop_word_var(DOP_AND,true,DREG(STACK),&cpu.stack.mask);
	gen_dop_word(DOP_ADD,true,DREG(STACK),DREG(SS));
	dyn_stack_read(dynreg);
	if (dynreg!=DREG(ESP)) {
		gen_lea(DREG(STACK),DREG(ESP),nullptr,0,decode.big_op?4:2);
		gen_dop_word_var(DOP_AND,true,DREG(STACK),&cpu.stack.mask);
		gen_dop_word_var(DOP_AND,true,DREG(ESP),&cpu.stack.notmask);
		gen_dop_word(DOP_OR,true,DREG(ESP),DREG(STACK));
		gen_releasereg(DREG(STACK));
	}
}

static INLINE void dyn_get_modrm(void) {
	decode.modrm.val=decode_fetchb();
	decode.modrm.mod=(decode.modrm.val >> 6) & 3;
	decode.modrm.reg=(decode.modrm.val >> 3) & 7;
	decode.modrm.rm=(decode.modrm.val & 7);
}

/* fpu_last (fpu.h), the last x87 instruction and memory operand. The opcode and the offset of the
 * instruction are only noted here and stored on the way out of the block (dyn_fpu_last_flush); the
 * address of an operand is stored at once; CS:EIP of the block and the segment of the operand only when
 * the block has not done so since the last instruction that reads or replaces them. This comes before
 * the instruction: when that has a page fault, the record is already the one of the instruction that
 * will be run again. */
static INLINE void dyn_fpu_last_forget(void) {
	decode.fpu_last_insn=0;
	decode.fpu_last_ip=false;
	decode.fpu_last_seg=0xFFu;
}

static INLINE void dyn_fpu_last_forget_seg(const unsigned int seg) {
	if (decode.fpu_last_seg == seg) decode.fpu_last_seg=0xFFu;
}

static void dyn_fpu_last_instruction(const unsigned int esc) {
	if (FPU_AccessesPointers(esc,decode.modrm.val)) {
		dyn_fpu_last_flush();
		dyn_fpu_last_forget();
	}
	if (!FPU_UpdatesPointers(esc,decode.modrm.val)) return;
	if (!decode.fpu_last_ip) {
		gen_load_host(&reg_eip,DREG(TMPB),4);
		gen_save_host(&fpu_last.eip,DREG(TMPB),4);
		gen_load_host(&Segs.val[cs],DREG(TMPB),2);
		gen_save_host(&fpu_last.cs,DREG(TMPB),4);
		gen_releasereg(DREG(TMPB));
		decode.fpu_last_ip=true;
	}
	decode.fpu_last_insn=((uint32_t)(decode.op_start-decode.code_start) << FPU_LAST_OFFSET_SHIFT) |
		FPU_LAST_VALID | (cpu.code.big ? FPU_LAST_BIG : 0u) | (esc << 8u) | (uint32_t)decode.modrm.val;
}

/* the memory operand in DREG(EA) */
static void dyn_fpu_last_operand(const unsigned int esc) {
	if (!FPU_UpdatesPointers(esc,decode.modrm.val) || decode.ea_seg == 0xFFu) return;
	if (decode.fpu_last_seg != decode.ea_seg) {
		gen_load_host(&Segs.val[decode.ea_seg],DREG(TMPB),2);
		gen_save_host(&fpu_last.ds,DREG(TMPB),4);
		gen_load_host(&Segs.phys[decode.ea_seg],DREG(TMPB),4);
		gen_save_host(&fpu_last.ds_base,DREG(TMPB),4);
		gen_releasereg(DREG(TMPB));
		decode.fpu_last_seg=decode.ea_seg;
	}
	gen_save_host(&fpu_last.ea,DREG(EA),4);
}

/* the ModR/M byte of an x87 instruction, and the exception that is pending if the instruction waits for it */
static void dyn_fpu_get_modrm(const unsigned int esc) {
	dyn_get_modrm();
	if (FPU_Waits(esc,decode.modrm.val)) dyn_fpu_wait();
	if (decode.modrm.val >= 0xc0) dyn_fpu_last_instruction(esc);
}

static DynReg * dyn_ea_segbase;		/* default segment of the last dyn_fill_ea_inner */

static void dyn_fill_ea_inner(bool addseg, DynReg * reg_ea) {
	DynReg * segbase;
	if (!decode.big_addr) {
		Bits imm=0;
		switch (decode.modrm.mod) {
			case 1:imm=(int8_t)decode_fetchb();break;
			case 2:imm=(int16_t)decode_fetchw();break;
			default:imm=0;break;
		}
		DynReg * extend_src=reg_ea;
		switch (decode.modrm.rm) {
		case 0:/* BX+SI */
			gen_lea(reg_ea,DREG(EBX),DREG(ESI),0,imm);
			segbase=dyn_ea_segbase=DREG(DS);
			break;
		case 1:/* BX+DI */
			gen_lea(reg_ea,DREG(EBX),DREG(EDI),0,imm);
			segbase=dyn_ea_segbase=DREG(DS);
			break;
		case 2:/* BP+SI */
			gen_lea(reg_ea,DREG(EBP),DREG(ESI),0,imm);
			segbase=dyn_ea_segbase=DREG(SS);
			break;
		case 3:/* BP+DI */
			gen_lea(reg_ea,DREG(EBP),DREG(EDI),0,imm);
			segbase=dyn_ea_segbase=DREG(SS);
			break;
		case 4:/* SI */
			if (imm) gen_lea(reg_ea,DREG(ESI),nullptr,0,imm);
			else extend_src=DREG(ESI);
			segbase=dyn_ea_segbase=DREG(DS);
			break;
		case 5:/* DI */
			if (imm) gen_lea(reg_ea,DREG(EDI),nullptr,0,imm);
			else extend_src=DREG(EDI);
			segbase=dyn_ea_segbase=DREG(DS);
			break;
		case 6:/* imm/BP */
			if (!decode.modrm.mod) {
				imm=decode_fetchw();
                gen_dop_word_imm(DOP_MOV,true,reg_ea,imm);
				segbase=dyn_ea_segbase=DREG(DS);
				goto skip_extend_word;
			} else {
				gen_lea(reg_ea,DREG(EBP),nullptr,0,imm);
				segbase=dyn_ea_segbase=DREG(SS);
			}
			break;
		case 7: /* BX */
			if (imm) gen_lea(reg_ea,DREG(EBX),nullptr,0,imm);
			else extend_src=DREG(EBX);
			segbase=dyn_ea_segbase=DREG(DS);
			break;
		}
		gen_extend_word(false,reg_ea,extend_src);
skip_extend_word:
		if (addseg) {
			gen_lea(reg_ea,reg_ea,decode.segprefix ? decode.segprefix : segbase,0,0);
		}
	} else {
		Bits imm=0;
		DynReg * base=nullptr;DynReg * scaled=nullptr;Bitu scale=0;
		switch (decode.modrm.rm) {
		case 0:base=DREG(EAX);segbase=dyn_ea_segbase=DREG(DS);break;
		case 1:base=DREG(ECX);segbase=dyn_ea_segbase=DREG(DS);break;
		case 2:base=DREG(EDX);segbase=dyn_ea_segbase=DREG(DS);break;
		case 3:base=DREG(EBX);segbase=dyn_ea_segbase=DREG(DS);break;
		case 4:	/* SIB */
			{
				Bitu sib=decode_fetchb();
				static DynReg * scaledtable[8]={
					DREG(EAX),DREG(ECX),DREG(EDX),DREG(EBX),
							nullptr,DREG(EBP),DREG(ESI),DREG(EDI),
				};
				scaled=scaledtable[(sib >> 3) &7];
				scale=(sib >> 6);
				switch (sib & 7) {
				case 0:base=DREG(EAX);segbase=dyn_ea_segbase=DREG(DS);break;
				case 1:base=DREG(ECX);segbase=dyn_ea_segbase=DREG(DS);break;
				case 2:base=DREG(EDX);segbase=dyn_ea_segbase=DREG(DS);break;
				case 3:base=DREG(EBX);segbase=dyn_ea_segbase=DREG(DS);break;
				case 4:base=DREG(ESP);segbase=dyn_ea_segbase=DREG(SS);break;
				case 5:
					if (decode.modrm.mod) {
						base=DREG(EBP);segbase=dyn_ea_segbase=DREG(SS);
					} else {
						segbase=dyn_ea_segbase=DREG(DS);
						Bitu val;
						if (decode_fetchd_imm(val)) {
							gen_dop_word_imm_mem(DOP_MOV,true,DREG(EA),(void*)val);
							if (!addseg) {
								gen_lea(reg_ea,DREG(EA),scaled,scale,0);
							} else {
								DynReg** seg = decode.segprefix ? &decode.segprefix : &segbase;
								gen_lea(DREG(EA),DREG(EA),scaled,scale,0);
								gen_lea(reg_ea,DREG(EA),*seg,0,0);
							}
							if (reg_ea!=DREG(EA)) gen_releasereg(DREG(EA));
							return;
						}
						imm=(int32_t)val;
					}
					break;
				case 6:base=DREG(ESI);segbase=dyn_ea_segbase=DREG(DS);break;
				case 7:base=DREG(EDI);segbase=dyn_ea_segbase=DREG(DS);break;
				}
			}	
			break;	/* SIB Break */
		case 5:
			if (decode.modrm.mod) {
				base=DREG(EBP);segbase=dyn_ea_segbase=DREG(SS);
			} else {
				imm=(int32_t)decode_fetchd();segbase=dyn_ea_segbase=DREG(DS);
			}
			break;
		case 6:base=DREG(ESI);segbase=dyn_ea_segbase=DREG(DS);break;
		case 7:base=DREG(EDI);segbase=dyn_ea_segbase=DREG(DS);break;
		}
		switch (decode.modrm.mod) {
		case 1:imm=(int8_t)decode_fetchb();break;
		case 2: {
			Bitu val;
			if (decode_fetchd_imm(val)) {
				gen_dop_word_imm_mem(DOP_MOV,true,DREG(EA),(void*)val);
				if (!addseg) {
					gen_lea(DREG(EA),DREG(EA),scaled,scale,0);
					gen_lea(reg_ea,DREG(EA),base,0,0);
				} else {
					DynReg** seg = decode.segprefix ? &decode.segprefix : &segbase;
					if (!base) {
						gen_lea(DREG(EA),DREG(EA),scaled,scale,0);
						gen_lea(reg_ea,DREG(EA),*seg,0,0);
					} else if (!scaled) {
						gen_lea(DREG(EA),DREG(EA),*seg,0,0);
						gen_lea(reg_ea,DREG(EA),base,0,0);
					} else {
						gen_lea(DREG(EA),DREG(EA),scaled,scale,0);
						gen_lea(DREG(EA),DREG(EA),base,0,0);
						gen_lea(reg_ea,DREG(EA),decode.segprefix ? decode.segprefix : segbase,0,0);
					}
				}
				if (reg_ea!=DREG(EA)) gen_releasereg(DREG(EA));
				return;
			}
			
			imm=(int32_t)val;
			break;
			}
		}
		if (!addseg) {
			gen_lea(reg_ea,base,scaled,scale,imm);
		} else {
			DynReg** seg = decode.segprefix ? &decode.segprefix : &segbase;
			if (!base) gen_lea(reg_ea,*seg,scaled,scale,imm);
			else if (!scaled) gen_lea(reg_ea,base,*seg,0,imm);
			else {
				gen_lea(DREG(EA),base,scaled,scale,imm);
				gen_lea(reg_ea,DREG(EA),decode.segprefix ? decode.segprefix : segbase,0,0);
				if (reg_ea!=DREG(EA)) gen_releasereg(DREG(EA));
			}
		}
	}
}

static uint8_t dyn_segreg_index(const DynReg * r) {
	if (r == DREG(ES)) return (uint8_t)es;
	if (r == DREG(CS)) return (uint8_t)cs;
	if (r == DREG(SS)) return (uint8_t)ss;
	if (r == DREG(DS)) return (uint8_t)ds;
	if (r == DREG(FS)) return (uint8_t)fs;
	if (r == DREG(GS)) return (uint8_t)gs;
	return 0xFFu;
}

/* compute the effective address of the ModR/M operand. With addseg, remember which
 * segment it uses so the memory access functions can check the segment limit */
/* MOV AL/AX to or from a direct address: the operand is in DREG(EA), DS unless overridden */
static void dyn_ea_note_direct(void) {
	decode.ea_seg=dyn_segreg_index(decode.segprefix ? decode.segprefix : DREG(DS));
	decode.ea_reg=DREG(EA);
	decode.ea_check=(decode.ea_seg != 0xFFu);
}

static void dyn_fill_ea(bool addseg=true, DynReg * reg_ea=DREG(EA)) {
	dyn_ea_segbase=nullptr;
	dyn_fill_ea_inner(addseg,reg_ea);
	decode.ea_check=false;
	if (addseg) {
		decode.ea_seg=dyn_segreg_index(decode.segprefix ? decode.segprefix : dyn_ea_segbase);
		decode.ea_reg=reg_ea;
		decode.ea_check=(decode.ea_seg != 0xFFu);
	}
}


static void dyn_dop_word_imm(DualOps op,bool dword,DynReg * dr1) {
	Bitu val;
	if (dword) {
		if (decode_fetchd_imm(val)) {
			gen_dop_word_imm_mem(op,true,dr1,(void*)val);
			return;
		}
	} else {
		if (decode_fetchw_imm(val)) {
			gen_dop_word_imm_mem(op,false,dr1,(void*)val);
			return;
		}
	}
	gen_dop_word_imm(op,dword,dr1,val);
}

static void dyn_dop_byte_imm(DualOps op,DynReg * dr1,uint8_t di1) {
	Bitu val;
	if (decode_fetchb_imm(val)) {
		gen_dop_byte_imm_mem(op,dr1,di1,(void*)val);
	} else {
		gen_dop_byte_imm(op,dr1,di1,(uint8_t)val);
	}
}


#include "helpers.h"
#include "string.h"

/* ADC/SBB and RCL/RCR to memory take CF as an input. Their memory write comes after the
 * operation, which has already changed the guest flags in the host flags, so a page fault
 * on the write (a read-only page) would restart the instruction with its own carry out.
 * After the read, these check that the operand can be written and raise the page fault
 * from there, before the flags change (PAGING_CheckWritable, as the unaligned writes in
 * memory.cpp do). Not needed when the write cannot fault after a read that did not. */
static bool dyn_rmw_unwritable(PhysPt addr,Bitu size) {
	if (PAGING_CheckWritable(addr,true)) return true;
	if (((addr & 0xFFFu) + size) > 0x1000u && PAGING_CheckWritable((PhysPt)(addr + size - 1u),true)) return true;
	return false;
}

static void dyn_check_rmw_writable(const unsigned int size) {
	gen_protectflags();
	dyn_call_function_pagefault_check((void *)&dyn_rmw_unwritable,"%Dd%Id",DREG(EA),(Bitu)size);
	dyn_check_bool_exception_al();
}


static void dyn_dop_ebgb(DualOps op) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg&3];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((op<=DOP_TEST) && (op!=DOP_ADC && op!=DOP_SBB)) set_skipflags(true);
		dyn_read_byte(DREG(EA),DREG(TMPB),false);
		if (op==DOP_ADC || op==DOP_SBB) dyn_check_rmw_writable(1);
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else set_skipflags(false);
		}
		gen_dop_byte(op,DREG(TMPB),0,rm_reg,decode.modrm.reg&4);
		if (op!=DOP_CMP) dyn_write_byte_release(DREG(EA),DREG(TMPB),false);
		else gen_releasereg(DREG(EA));
		gen_releasereg(DREG(TMPB));
	} else {
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else gen_discardflags();
		}
		gen_dop_byte(op,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4,rm_reg,decode.modrm.reg&4);
	}
}

static void dyn_dop_ebgb_xchg(void) {
	dyn_get_modrm();
	DynReg *rm_reg=&DynRegs[decode.modrm.reg&3];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_byte(DREG(EA),DREG(TMPB),false);
		dyn_write_byte_release(DREG(EA),rm_reg,(decode.modrm.reg&4)!=0);
		gen_dop_byte(DOP_MOV,rm_reg,decode.modrm.reg&4,DREG(TMPB),0);
		gen_releasereg(DREG(TMPB));
	} else gen_dop_byte(DOP_XCHG,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4,rm_reg,decode.modrm.reg&4);
}

static void dyn_dop_gbeb(DualOps op) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg&3];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((op<=DOP_TEST) && (op!=DOP_ADC && op!=DOP_SBB)) set_skipflags(true);
		dyn_read_byte_release(DREG(EA),DREG(TMPB),false);
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else set_skipflags(false);
		}
		gen_dop_byte(op,rm_reg,decode.modrm.reg&4,DREG(TMPB),0);
		gen_releasereg(DREG(TMPB));
	} else {
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else gen_discardflags();
		}
		gen_dop_byte(op,rm_reg,decode.modrm.reg&4,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
	}
}

static void dyn_mov_ebib(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		gen_call_write(DREG(EA),decode_fetchb(),1);
		dyn_check_mem_exception_al();
	} else {
		gen_dop_byte_imm(DOP_MOV,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4,decode_fetchb());
	}
}

static void dyn_mov_ebgb(void) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg&3];Bitu rm_regi=decode.modrm.reg&4;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_write_byte_release(DREG(EA),rm_reg,rm_regi!=0);
	} else {
		gen_dop_byte(DOP_MOV,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4,rm_reg,rm_regi);
	}
}

static void dyn_mov_gbeb(void) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg&3];Bitu rm_regi=decode.modrm.reg&4;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_byte_release(DREG(EA),rm_reg,rm_regi!=0);
	} else {
		gen_dop_byte(DOP_MOV,rm_reg,rm_regi,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
	}
}

static void dyn_dop_evgv(DualOps op) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((op<=DOP_TEST) && (op!=DOP_ADC && op!=DOP_SBB)) set_skipflags(true);
		dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
		if (op==DOP_ADC || op==DOP_SBB) dyn_check_rmw_writable(decode.big_op ? 4 : 2);
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else set_skipflags(false);
		}
		gen_dop_word(op,decode.big_op,DREG(TMPW),rm_reg);
		if (op!=DOP_CMP) dyn_write_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		else gen_releasereg(DREG(EA));
		gen_releasereg(DREG(TMPW));
	} else {
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else gen_discardflags();
		}
		gen_dop_word(op,decode.big_op,&DynRegs[decode.modrm.rm],rm_reg);
	}
}

static void dyn_dop_evgv_xchg(void) {
	dyn_get_modrm();
	DynReg *rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		DynReg *tmp = decode.modrm.reg >= 4 ? DREG(TMPW) : DREG(TMPB);
		if (!decode.big_op) gen_dop_word(DOP_MOV,true,tmp,rm_reg);
		dyn_read_word(DREG(EA),tmp,decode.big_op);
		dyn_write_word_release(DREG(EA),rm_reg,decode.big_op);
		gen_dop_word(DOP_XCHG,true,tmp,rm_reg);
		gen_releasereg(tmp);
	} else gen_dop_word(DOP_XCHG,decode.big_op,&DynRegs[decode.modrm.rm],rm_reg);
}

static void dyn_imul_gvev(Bitu immsize) {
	dyn_get_modrm();DynReg * src;
	DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();dyn_read_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		src=DREG(TMPW);
	} else {
		src=&DynRegs[decode.modrm.rm];
	}
	gen_needflags();
	switch (immsize) {
	case 0:gen_imul_word(decode.big_op,rm_reg,src);break;
	case 1:gen_imul_word_imm(decode.big_op,rm_reg,src,(int8_t)decode_fetchb());break;
	case 2:gen_imul_word_imm(decode.big_op,rm_reg,src,(int16_t)decode_fetchw());break;
	case 4:gen_imul_word_imm(decode.big_op,rm_reg,src,(int32_t)decode_fetchd());break;
	}
	gen_releasereg(DREG(TMPW));
}

static void dyn_dop_gvev(DualOps op) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((op<=DOP_TEST) && (op!=DOP_ADC && op!=DOP_SBB)) set_skipflags(true);
		dyn_read_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else set_skipflags(false);
		}
		gen_dop_word(op,decode.big_op,rm_reg,DREG(TMPW));
		gen_releasereg(DREG(TMPW));
	} else {
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else gen_discardflags();
		}
		gen_dop_word(op,decode.big_op,rm_reg,&DynRegs[decode.modrm.rm]);
	}
}

static void dyn_set_cc(BranchTypes btype) {
	DynReg * rm_reg = DREG(TMPB); Bitu rm_regi = 0;

	dyn_get_modrm();
	if (decode.modrm.mod<3)  { 
		dyn_fill_ea();
	} else {
		rm_reg=&DynRegs[decode.modrm.rm&3];
		rm_regi=decode.modrm.rm&4;
	}
	
	gen_needflags();
	gen_preloadreg(rm_reg);
	uint8_t * mov_1_start = gen_create_branch(btype);
	gen_dop_byte_imm(DOP_MOV,rm_reg,rm_regi,0);
	uint8_t * mov_0_end = gen_create_short_jump();
	gen_fill_branch(mov_1_start);
	gen_dop_byte_imm(DOP_MOV,rm_reg,rm_regi,1);
	gen_fill_short_jump(mov_0_end);

	if (decode.modrm.mod<3) {
		dyn_write_byte_release(DREG(EA),DREG(TMPB),false);
		gen_releasereg(DREG(TMPB));
	}
}

static void dyn_mov_evgv(void) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_write_word_release(DREG(EA),rm_reg,decode.big_op);
	} else {
		gen_dop_word(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.rm],rm_reg);
	}
}

static void dyn_mov_gvev(void) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word_release(DREG(EA),rm_reg,decode.big_op);
	} else {
		gen_dop_word(DOP_MOV,decode.big_op,rm_reg,&DynRegs[decode.modrm.rm]);
	}
}
static void dyn_mov_eviv(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		gen_call_write(DREG(EA),decode.big_op ? decode_fetchd() : decode_fetchw(),decode.big_op?4:2);
		dyn_check_mem_exception_al();
	} else {
		gen_dop_word_imm(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.rm],decode.big_op ? decode_fetchd() : decode_fetchw());
	}
}

static void dyn_mov_ev_gb(bool sign) {
	dyn_get_modrm();DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_byte_release(DREG(EA),DREG(TMPB),false);
		gen_extend_byte(sign,decode.big_op,rm_reg,DREG(TMPB),0);
		gen_releasereg(DREG(TMPB));
	} else {
		gen_extend_byte(sign,decode.big_op,rm_reg,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
	}
}

static void dyn_mov_ev_gw(bool sign) {
	if (!decode.big_op) {
		dyn_mov_gvev();
		return;
	}
	dyn_get_modrm();DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word_release(DREG(EA),DREG(TMPW),false);
		gen_extend_word(sign,rm_reg,DREG(TMPW));
		gen_releasereg(DREG(TMPW));
	} else {
		gen_extend_word(sign,rm_reg,&DynRegs[decode.modrm.rm]);
	}
}

/* CMOVcc Gv,Ev: a memory operand is read, and can fault, whatever the condition is */
static void dyn_cmov_gvev(BranchTypes btype) {
	dyn_get_modrm();
	DynReg * src=&DynRegs[decode.modrm.rm];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		src=DREG(TMPW);
	}
	gen_needflags();
	gen_cmov_word(btype,decode.big_op,&DynRegs[decode.modrm.reg],src);
	if (decode.modrm.mod<3) gen_releasereg(DREG(TMPW));
}

static void dyn_cmpxchg_evgv(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
		// update flags after write
		gen_protectflags();
	} else {
		gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPW),&DynRegs[decode.modrm.rm]);
		// immediate dest can't fault, update flags from initial cmp
		gen_discardflags();
	}
	gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPB),&DynRegs[decode.modrm.reg]);
	// TMPB=src,TMPW=temp
	gen_dop_word(DOP_CMP,decode.big_op,DREG(EAX),DREG(TMPW));
	uint8_t * branch=gen_create_branch(BR_Z);
	// if eax!=temp: TMPB=temp
	gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPB),DREG(TMPW));
	gen_fill_branch(branch);
	// dest=TMPB,eax=TMPW
	if (decode.modrm.mod<3) {
		dyn_write_word_release(DREG(EA),DREG(TMPB),decode.big_op);
		gen_releasereg(DREG(TMPB));
		// safe to update flags now
		gen_discardflags();
		gen_dop_word(DOP_CMP,decode.big_op,DREG(EAX),DREG(TMPW));
		gen_dop_word(DOP_MOV,decode.big_op,DREG(EAX),DREG(TMPW));
		gen_releasereg(DREG(TMPW));
		return;
	}
	// if eax and dest are same register, skip eax output
	if (decode.modrm.rm != G_EAX)
		gen_dop_word(DOP_MOV,decode.big_op,DREG(EAX),DREG(TMPW));
	gen_releasereg(DREG(TMPW));
	gen_dop_word(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.rm],DREG(TMPB));
	gen_releasereg(DREG(TMPB));
}

static void dyn_cmpxchg_ebgb(void) {
	dyn_get_modrm();
	DynReg * src=&DynRegs[decode.modrm.reg&3];const uint8_t src_i=decode.modrm.reg&4;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_byte(DREG(EA),DREG(TMPB),false);
		// the flags change after the write
		gen_protectflags();
		// TMPW keeps the old value
		gen_dop_word(DOP_MOV,true,DREG(TMPW),DREG(TMPB));
		// all registers of the conditional MOV are loaded before the branch
		gen_preloadreg(src);
		gen_dop_byte(DOP_CMP,DREG(EAX),0,DREG(TMPB),0);
		uint8_t * branch=gen_create_branch(BR_NZ);
		gen_dop_byte(DOP_MOV,DREG(TMPB),0,src,src_i);
		gen_fill_branch(branch);
		dyn_write_byte_release(DREG(EA),DREG(TMPB),false);
		gen_dop_word(DOP_MOV,true,DREG(TMPB),DREG(TMPW));
		gen_releasereg(DREG(TMPW));
		gen_discardflags();
		gen_dop_byte(DOP_CMP,DREG(EAX),0,DREG(TMPB),0);
		gen_dop_byte(DOP_MOV,DREG(EAX),0,DREG(TMPB),0);
	} else {
		DynReg * dst=&DynRegs[decode.modrm.rm&3];const uint8_t dst_i=decode.modrm.rm&4;
		gen_discardflags();
		gen_dop_byte(DOP_MOV,DREG(TMPB),0,dst,dst_i);
		gen_preloadreg(src);
		// at most four registers, as many as can hold bytes: all stay loaded
		gen_dop_byte(DOP_CMP,DREG(EAX),0,DREG(TMPB),0);
		uint8_t * branch=gen_create_branch(BR_NZ);
		gen_dop_byte(DOP_MOV,dst,dst_i,src,src_i);
		gen_fill_branch(branch);
		// AL as the destination was equal and has the new value
		if (decode.modrm.rm!=G_EAX) gen_dop_byte(DOP_MOV,DREG(EAX),0,DREG(TMPB),0);
	}
	gen_releasereg(DREG(TMPB));
}

static void dyn_xadd_ebgb(void) {
	dyn_get_modrm();
	DynReg * src=&DynRegs[decode.modrm.reg&3];const uint8_t src_i=decode.modrm.reg&4;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_byte(DREG(EA),DREG(TMPB),false);
		// the flags and the register change after the write. TMPW keeps the old value
		gen_protectflags();
		gen_dop_word(DOP_MOV,true,DREG(TMPW),DREG(TMPB));
		gen_dop_byte(DOP_ADD,DREG(TMPB),0,src,src_i);
		dyn_write_byte_release(DREG(EA),DREG(TMPB),false);
		gen_dop_word(DOP_MOV,true,DREG(TMPB),DREG(TMPW));
		gen_releasereg(DREG(TMPW));
		gen_discardflags();
		gen_dop_byte(DOP_ADD,src,src_i,DREG(TMPB),0);
		gen_dop_byte(DOP_MOV,src,src_i,DREG(TMPB),0);
	} else {
		DynReg * dst=&DynRegs[decode.modrm.rm&3];const uint8_t dst_i=decode.modrm.rm&4;
		gen_discardflags();
		gen_dop_byte(DOP_MOV,DREG(TMPB),0,dst,dst_i);
		gen_dop_byte(DOP_ADD,DREG(TMPB),0,src,src_i);
		gen_dop_byte(DOP_MOV,src,src_i,dst,dst_i);
		gen_dop_byte(DOP_MOV,dst,dst_i,DREG(TMPB),0);
	}
	gen_releasereg(DREG(TMPB));
}

static void dyn_xadd_evgv(void) {
	dyn_get_modrm();
	DynReg * src=&DynRegs[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
		// the flags and the register change after the write
		gen_protectflags();
		gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPB),DREG(TMPW));
		gen_dop_word(DOP_ADD,decode.big_op,DREG(TMPB),src);
		dyn_write_word_release(DREG(EA),DREG(TMPB),decode.big_op);
		gen_releasereg(DREG(TMPB));
		gen_discardflags();
		gen_dop_word(DOP_ADD,decode.big_op,src,DREG(TMPW));
		gen_dop_word(DOP_MOV,decode.big_op,src,DREG(TMPW));
	} else {
		DynReg * dst=&DynRegs[decode.modrm.rm];
		gen_discardflags();
		gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPW),dst);
		gen_dop_word(DOP_ADD,decode.big_op,DREG(TMPW),src);
		gen_dop_word(DOP_MOV,decode.big_op,src,dst);
		gen_dop_word(DOP_MOV,decode.big_op,dst,DREG(TMPW));
	}
	gen_releasereg(DREG(TMPW));
}

static void dyn_dshift_ev_gv(bool left,bool immediate) {
	dyn_get_modrm();
	DynReg * rm_reg=&DynRegs[decode.modrm.reg];
	DynReg * ea_reg;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();ea_reg=DREG(TMPW);
		dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
	} else ea_reg=&DynRegs[decode.modrm.rm];
	/* A helper with the normal core's flags where the host CPU's differ: on cputypes other than
	 * 486, pentium and pentium_mmx every SHLD/SHRD (AF/OF/CF), on those 16-bit operands with a
	 * count of CL or 16 and more (the Pentium's AF/OF rules, CPU_UndefFlagsP5) */
	const bool p5 = CPU_UndefFlagsP5();
	if (!p5 || !decode.big_op) {
		uint8_t imm = immediate ? decode_fetchb() : 0;
		if (!p5 || !immediate || (imm & 0x1f) >= 16) {
			void * func = decode.big_op ? (left ? (void *)&dyn_helper_dshld : (void *)&dyn_helper_dshrd) :
				(left ? (void *)&dyn_helper_dshlw : (void *)&dyn_helper_dshrw);
			gen_protectflags();
			dyn_flags_gen_to_host();
			if (decode.big_op) {
				if (immediate) gen_call_function(func,"%Rd%Dd%Dd%Id",ea_reg,ea_reg,rm_reg,(uint32_t)imm);
				else gen_call_function(func,"%Rd%Dd%Dd%Dl",ea_reg,ea_reg,rm_reg,DREG(ECX));
			}
			else {
				if (immediate) gen_call_function(func,"%Rw%Dw%Dw%Id",ea_reg,ea_reg,rm_reg,(uint32_t)imm);
				else gen_call_function(func,"%Rw%Dw%Dw%Dl",ea_reg,ea_reg,rm_reg,DREG(ECX));
			}
			dyn_flags_host_to_gen();
		} else {
			gen_needflags();
			gen_dshift_imm(decode.big_op,left,ea_reg,rm_reg,imm);
		}
	} else {
		gen_needflags();
		if (immediate) gen_dshift_imm(decode.big_op,left,ea_reg,rm_reg,decode_fetchb());
		else gen_dshift_cl(decode.big_op,left,ea_reg,rm_reg,DREG(ECX));
	}
	if (decode.modrm.mod<3) {
		dyn_write_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		gen_releasereg(DREG(TMPW));
	}
}


/* BT, BTS, BTR, BTC (op 0-3) Ev,Gv, or Ev,Ib (imm: the caller has fetched the ModR/M byte, its
 * reg field is the operation). With a register bit number the offset of a memory operand moves
 * by the signed bit number / 16 or 32, before the segment base is added, so the limit check sees
 * the word or dword that is accessed. CF is the tested bit; the host instruction leaves the other
 * flags alone. On a 486 or Pentium OF is bit n-1 XOR bit n-2 of the operand (BT_Flags): ROR by
 * n-1, then by 1, which defines OF. The flags are computed again if the write faults. */
static void dyn_bit_test(unsigned int op,bool imm) {
	if (!imm) dyn_get_modrm();
	DynReg * bit_reg=&DynRegs[decode.modrm.reg];
	DynReg * ea_reg=&DynRegs[decode.modrm.rm];
	if (decode.modrm.mod<3) {
		if (imm) {
			dyn_fill_ea();
		} else {
			dyn_ea_segbase=nullptr;
			dyn_fill_ea_inner(false,DREG(EA));
			DynReg * seg=decode.segprefix ? decode.segprefix : dyn_ea_segbase;
			gen_protectflags();
			if (decode.big_op) gen_dop_word(DOP_MOV,true,DREG(TMPB),bit_reg);
			else gen_extend_word(true,DREG(TMPB),bit_reg);
			gen_shift_word_imm(7,true,DREG(TMPB),decode.big_op ? 5 : 4);	// SAR
			gen_lea(DREG(EA),DREG(EA),DREG(TMPB),decode.big_op ? 2 : 1,0);
			gen_releasereg(DREG(TMPB));
			if (!decode.big_addr) gen_extend_word(false,DREG(EA),DREG(EA));
			gen_lea(DREG(EA),DREG(EA),seg,0,0);
			decode.ea_seg=dyn_segreg_index(seg);
			decode.ea_reg=DREG(EA);
			decode.ea_check=(decode.ea_seg != 0xFFu);
		}
		ea_reg=DREG(TMPW);
		dyn_read_word(DREG(EA),ea_reg,decode.big_op);
	}
	const uint8_t bit=imm ? decode_fetchb() : 0;
	gen_needflags();
	if (CPU_UndefFlagsP5()) {
		gen_dop_word(DOP_MOV,true,DREG(TMPD),ea_reg);
		if (imm) {
			const uint8_t rot=(uint8_t)((bit-1u) & (decode.big_op ? 31u : 15u));
			if (rot) gen_shift_word_imm(1,decode.big_op,DREG(TMPD),rot);
		} else {
			gen_lea(DREG(TMPB),bit_reg,nullptr,0,-1);
			gen_shift_word_cl(1,decode.big_op,DREG(TMPD),DREG(TMPB));
			gen_releasereg(DREG(TMPB));
		}
		gen_shift_word_imm(1,decode.big_op,DREG(TMPD),1);
		gen_releasereg(DREG(TMPD));
	}
	if (imm) gen_bit_test_imm(op,decode.big_op,ea_reg,bit);
	else gen_bit_test(op,decode.big_op,ea_reg,bit_reg);
	if (decode.modrm.mod<3) {
		if (op) dyn_write_word_release(DREG(EA),ea_reg,decode.big_op);
		else gen_releasereg(DREG(EA));
		gen_releasereg(ea_reg);
	}
}


static DualOps grp1_table[8]={DOP_ADD,DOP_OR,DOP_ADC,DOP_SBB,DOP_AND,DOP_SUB,DOP_XOR,DOP_CMP};
static void dyn_grp1_eb_ib(void) {
	dyn_get_modrm();
	DualOps op=grp1_table[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((op<=DOP_TEST) && (op!=DOP_ADC && op!=DOP_SBB)) set_skipflags(true);
		dyn_read_byte(DREG(EA),DREG(TMPB),false);
		if (op==DOP_ADC || op==DOP_SBB) dyn_check_rmw_writable(1);
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else set_skipflags(false);
		}
		gen_dop_byte_imm(op,DREG(TMPB),0,decode_fetchb());
		if (op!=DOP_CMP) dyn_write_byte_release(DREG(EA),DREG(TMPB),false);
		else gen_releasereg(DREG(EA));
		gen_releasereg(DREG(TMPB));
	} else {
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else gen_discardflags();
		}
		dyn_dop_byte_imm(op,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
	}
}

static void dyn_grp1_ev_ivx(bool withbyte) {
	dyn_get_modrm();
	DualOps op=grp1_table[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((op<=DOP_TEST) && (op!=DOP_ADC && op!=DOP_SBB)) set_skipflags(true);
		dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
		if (op==DOP_ADC || op==DOP_SBB) dyn_check_rmw_writable(decode.big_op ? 4 : 2);
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else set_skipflags(false);
		}
		if (!withbyte) {
			dyn_dop_word_imm(op,decode.big_op,DREG(TMPW));
		} else {
			gen_dop_word_imm(op,decode.big_op,DREG(TMPW),(int8_t)decode_fetchb());
		}
		if (op!=DOP_CMP) dyn_write_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		else gen_releasereg(DREG(EA));
		gen_releasereg(DREG(TMPW));
	} else {
		if (op<=DOP_TEST) {
			if (op==DOP_ADC || op==DOP_SBB) gen_needcarry();
			else gen_discardflags();
		}
		if (!withbyte) {
			dyn_dop_word_imm(op,decode.big_op,&DynRegs[decode.modrm.rm]);
		} else {
			gen_dop_word_imm(op,decode.big_op,&DynRegs[decode.modrm.rm],(int8_t)decode_fetchb());
		}
	}
}

enum grp2_types {
	grp2_1,grp2_imm,grp2_cl,
};

/* cputype=486 (a real 486DX2 agrees with the Pentium) and later: 8-bit SHL/SHR/SAL by more than 7 (always the case for a CL count, which
 * is not known here) go through a helper with the normal core's flags; the host CPU's flags
 * differ from the Pentium's for counts of 16 and 24. */
static bool dyn_shift_byte_needs_helper(Bitu op,bool cl,uint8_t imm) {
	if (CPU_ArchitectureType < CPU_ARCHTYPE_486NEW) return false;
	if (op != 4 && op != 5 && op != 6) return false;
	return cl || imm >= 8;
}

static void dyn_shift_byte_helper(Bitu op,DynReg * src,uint8_t src_i,DynReg * cnt,uint8_t imm) {
	void * func = (op == 5) ? (void *)&dyn_helper_shrb : (void *)&dyn_helper_shlb;
	gen_protectflags();
	dyn_flags_gen_to_host();
	if (cnt) gen_call_function(func,src_i ? "%Rh%Dh%Dl" : "%Rl%Dl%Dl",src,src,cnt);
	else gen_call_function(func,src_i ? "%Rh%Dh%Id" : "%Rl%Dl%Id",src,src,(uint32_t)imm);
	dyn_flags_host_to_gen();
}

/* Before cputype=486 (the 486 with CPUID behaves as the Pentium here), 8/16-bit RCL/RCR by a count that is 0 modulo 9/17 (after masking to 5
 * bits) is a no-op in the normal core; the host CPU sets OF as for a rotate by 1. Immediate counts
 * are known (no code is generated), CL counts go through a helper */
static bool dyn_rotc_pre_p5(Bitu op) {
	return CPU_ArchitectureType < CPU_ARCHTYPE_486NEW && (op == 2 || op == 3);
}

static void dyn_rotc_helper(Bitu op,bool word,DynReg * src,uint8_t src_i,DynReg * cnt) {
	void * func = word ? ((op == 2) ? (void *)&dyn_helper_rclw : (void *)&dyn_helper_rcrw) :
		((op == 2) ? (void *)&dyn_helper_rclb : (void *)&dyn_helper_rcrb);
	gen_protectflags();
	dyn_flags_gen_to_host();
	if (word) gen_call_function(func,"%Rw%Dw%Dl",src,src,cnt);
	else gen_call_function(func,src_i ? "%Rh%Dh%Dl" : "%Rl%Dl%Dl",src,src,cnt);
	dyn_flags_host_to_gen();
}

static void dyn_grp2_eb(grp2_types type) {
	dyn_get_modrm();DynReg * src;uint8_t src_i;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();dyn_read_byte(DREG(EA),DREG(TMPB),false);
		if (decode.modrm.reg == 2 || decode.modrm.reg == 3) dyn_check_rmw_writable(1);	/* RCL, RCR */
		src=DREG(TMPB);
		src_i=0;
	} else {
		src=&DynRegs[decode.modrm.rm&3];
		src_i=decode.modrm.rm&4;
	}
	switch (type) {
	case grp2_1:
		/* rotates (first 4 ops) alter cf/of only; shifts (last 4 ops) alter all flags */
		if (decode.modrm.reg < 4) gen_needflags();
		else gen_discardflags();
		gen_shift_byte_imm(decode.modrm.reg,src,src_i,1);
		break;
	case grp2_imm: {
		/* count 0 (or 32, ...): flags unchanged, but a memory operand is still written */
		const uint8_t imm=decode_fetchb() & 0x1f;
		if (!imm) break;
		if (dyn_shift_byte_needs_helper(decode.modrm.reg,false,imm)) {
			dyn_shift_byte_helper(decode.modrm.reg,src,src_i,NULL,imm);
		} else if (!dyn_rotc_pre_p5(decode.modrm.reg) || imm % 9u != 0) {	/* else a no-op, as imm == 0 */
			/* rotates (first 4 ops) alter cf/of only; shifts (last 4 ops) alter all flags */
			if (decode.modrm.reg < 4) gen_needflags();
			else gen_discardflags();
			gen_shift_byte_imm(decode.modrm.reg,src,src_i,imm);
		}
		}
		break;
	case grp2_cl:
		if (dyn_shift_byte_needs_helper(decode.modrm.reg,true,0)) {
			dyn_shift_byte_helper(decode.modrm.reg,src,src_i,DREG(ECX),0);
			break;
		}
		if (dyn_rotc_pre_p5(decode.modrm.reg)) {
			dyn_rotc_helper(decode.modrm.reg,false,src,src_i,DREG(ECX));
			break;
		}
		gen_needflags();	/* flags must not be changed on ecx==0 */
		gen_shift_byte_cl (decode.modrm.reg,src,src_i,DREG(ECX));
		break;
	}
	if (decode.modrm.mod<3) {
		dyn_write_byte_release(DREG(EA),src,false);
		gen_releasereg(src);
	}
}

static void dyn_grp2_ev(grp2_types type) {
	dyn_get_modrm();DynReg * src;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
		if (decode.modrm.reg == 2 || decode.modrm.reg == 3) dyn_check_rmw_writable(decode.big_op ? 4 : 2);	/* RCL, RCR */
		src=DREG(TMPW);
	} else {
		src=&DynRegs[decode.modrm.rm];
	}
	switch (type) {
	case grp2_1:
		/* rotates (first 4 ops) alter cf/of only; shifts (last 4 ops) alter all flags */
		if (decode.modrm.reg < 4) gen_needflags();
		else gen_discardflags();
		gen_shift_word_imm(decode.modrm.reg,decode.big_op,src,1);
		break;
	case grp2_imm: {
		Bitu val;
		if (decode_fetchb_imm(val)) {
			if (!decode.big_op && dyn_rotc_pre_p5(decode.modrm.reg)) {
				gen_dop_byte_imm_mem(DOP_MOV,DREG(TMPB),0,(void*)val);
				dyn_rotc_helper(decode.modrm.reg,true,src,0,DREG(TMPB));
				gen_releasereg(DREG(TMPB));
				break;
			}
			if (decode.modrm.reg < 4) gen_needflags();
			else gen_discardflags();
			gen_dop_byte_imm_mem(DOP_MOV,DREG(TMPB),0,(void*)val);
			gen_shift_word_cl(decode.modrm.reg,decode.big_op,src,DREG(TMPB));
			gen_releasereg(DREG(TMPB));
			break;
		}
		/* count 0 (or 32, ...): flags unchanged, but a memory operand is still written */
		const uint8_t imm=(uint8_t)val & 0x1f;
		if (!decode.big_op && dyn_rotc_pre_p5(decode.modrm.reg) && imm % 17u == 0) break;	/* no-op */
		if (imm) {
			/* rotates (first 4 ops) alter cf/of only; shifts (last 4 ops) alter all flags */
			if (decode.modrm.reg < 4) gen_needflags();
			else gen_discardflags();
			gen_shift_word_imm(decode.modrm.reg,decode.big_op,src,imm);
		}
		}
		break;
	case grp2_cl:
		if (!decode.big_op && dyn_rotc_pre_p5(decode.modrm.reg)) {
			dyn_rotc_helper(decode.modrm.reg,true,src,0,DREG(ECX));
			break;
		}
		gen_needflags();	/* flags must not be changed on ecx==0 */
		gen_shift_word_cl (decode.modrm.reg,decode.big_op,src,DREG(ECX));
		break;
	}
	if (decode.modrm.mod<3) {
		dyn_write_word_release(DREG(EA),src,decode.big_op);
		gen_releasereg(src);
	}
}

static void dyn_grp3_eb(void) {
	dyn_get_modrm();DynReg * src;uint8_t src_i;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		if ((decode.modrm.reg==0) || (decode.modrm.reg==3)) set_skipflags(true);
		dyn_read_byte(DREG(EA),DREG(TMPB),false);
		src=DREG(TMPB);src_i=0;
	} else {
		src=&DynRegs[decode.modrm.rm&3];
		src_i=decode.modrm.rm&4;
	}
	switch (decode.modrm.reg) {
	case 0x0:	/* test eb,ib */
		set_skipflags(false);gen_dop_byte_imm(DOP_TEST,src,src_i,decode_fetchb());
		goto skipsave;
	case 0x2:	/* NOT Eb */
		gen_sop_byte(SOP_NOT,src,src_i);
		break;
	case 0x3:	/* NEG Eb */
		set_skipflags(false);gen_sop_byte(SOP_NEG,src,src_i);
		break;
	case 0x4:	/* mul Eb */
	case 0x5:	/* imul Eb */
		/* pentium/pentium_mmx leave SF/ZF/AF/PF unchanged, which is what the host MUL gives on the
		 * hosts tested; other cputypes go through a helper with the normal core's flag rules */
		if (CPU_IsPentiumP5()) {
			gen_needflags();gen_mul_byte(decode.modrm.reg==5,DREG(EAX),src,src_i);
			goto skipsave;
		}
		if (decode.modrm.mod==3)
			gen_dop_byte(DOP_MOV,DREG(TMPB),0,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
		gen_releasereg(DREG(EAX));
		gen_protectflags();
		dyn_flags_gen_to_host();
		gen_call_function((void *)&dyn_helper_mulb,"%Drl%Id",DREG(TMPB),(uint32_t)(decode.modrm.reg==5));
		dyn_flags_host_to_gen();
		goto skipsave;
	case 0x6:	/* div Eb */
	case 0x7:	/* idiv Eb */
		/* EAX could be used, so precache it */
		if (decode.modrm.mod==3)
			gen_dop_byte(DOP_MOV,DREG(TMPB),0,&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
		gen_releasereg(DREG(EAX));
		/* the helper also sets the undefined flags in reg_flags, as the normal core does */
		gen_protectflags(); dyn_flags_gen_to_host();
		gen_call_function((decode.modrm.reg==6) ? (void *)&dyn_helper_divb : (void *)&dyn_helper_idivb,
			"%Rd%Drd",DREG(TMPB),DREG(TMPB));
		dyn_check_bool_exception(DREG(TMPB));
		dyn_flags_host_to_gen();
		goto skipsave;
	}
	/* Save the result if memory op */
	if (decode.modrm.mod<3) dyn_write_byte_release(DREG(EA),src,false);
skipsave:
	gen_releasereg(DREG(TMPB));gen_releasereg(DREG(EA));
}

static void dyn_grp3_ev(void) {
	dyn_get_modrm();DynReg * src;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();src=DREG(TMPW);
		if ((decode.modrm.reg==0) || (decode.modrm.reg==3)) set_skipflags(true);
		dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
	} else src=&DynRegs[decode.modrm.rm];
	switch (decode.modrm.reg) {
	case 0x0:	/* test ev,iv */
		set_skipflags(false);gen_dop_word_imm(DOP_TEST,decode.big_op,src,decode.big_op ? decode_fetchd() : decode_fetchw());
		goto skipsave;
	case 0x2:	/* NOT Ev */
		gen_sop_word(SOP_NOT,decode.big_op,src);
		break;
	case 0x3:	/* NEG Eb */
		set_skipflags(false);gen_sop_word(SOP_NEG,decode.big_op,src);
		break;
	case 0x4:	/* mul Ev */
	case 0x5:	/* imul Ev */
		/* see dyn_grp3_eb */
		if (CPU_IsPentiumP5()) {
			gen_needflags();gen_mul_word(decode.modrm.reg==5,DREG(EAX),DREG(EDX),decode.big_op,src);
			goto skipsave;
		}
		if (decode.modrm.mod==3)
			gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPW),&DynRegs[decode.modrm.rm]);
		gen_releasereg(DREG(EAX));gen_releasereg(DREG(EDX));
		gen_protectflags();
		dyn_flags_gen_to_host();
		gen_call_function(decode.big_op ? (void *)&dyn_helper_muld : (void *)&dyn_helper_mulw,
			decode.big_op ? "%Drd%Id" : "%Drw%Id",DREG(TMPW),(uint32_t)(decode.modrm.reg==5));
		dyn_flags_host_to_gen();
		goto skipsave;
	case 0x6:	/* div Eb */
	case 0x7:	/* idiv Eb */
		/* EAX could be used, so precache it */
		if (decode.modrm.mod==3)
			gen_dop_word(DOP_MOV,decode.big_op,DREG(TMPW),&DynRegs[decode.modrm.rm]);
		gen_releasereg(DREG(EAX));gen_releasereg(DREG(EDX));
		void * func=(decode.modrm.reg==6) ?
			(decode.big_op ? (void *)&dyn_helper_divd : (void *)&dyn_helper_divw) :
			(decode.big_op ? (void *)&dyn_helper_idivd : (void *)&dyn_helper_idivw);
		gen_protectflags(); dyn_flags_gen_to_host();
		gen_call_function(func,"%Rd%Drd",DREG(TMPB),DREG(TMPW));
		dyn_check_bool_exception(DREG(TMPB));
		dyn_flags_host_to_gen();
		gen_releasereg(DREG(TMPB));
		goto skipsave;
	}
	/* Save the result if memory op */
	if (decode.modrm.mod<3) dyn_write_word_release(DREG(EA),src,decode.big_op);
skipsave:
	gen_releasereg(DREG(TMPW));gen_releasereg(DREG(EA));
}

static void dyn_mov_ev_seg(void) {
	dyn_get_modrm();
	gen_load_host(&Segs.val[decode.modrm.reg],DREG(TMPW),2);
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_write_word_release(DREG(EA),DREG(TMPW),false);
	} else {
		gen_dop_word(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.rm],DREG(TMPW));
	}
	gen_releasereg(DREG(TMPW));
}

static void dyn_load_seg(SegNames seg,DynReg * src) {
	dyn_fpu_last_forget_seg(seg);
	dyn_call_function_pagefault_check((void *)&CPU_SetSegGeneral,"%Rd%Id%Drw",DREG(TMPB),seg,src);
	dyn_check_bool_exception(DREG(TMPB));
	gen_releasereg(DREG(TMPB));
	gen_releasereg(&DynRegs[G_ES+seg]);
}


static void dyn_load_seg_off_ea(SegNames seg) {
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		gen_lea(DREG(TMPB),DREG(EA),nullptr,0,decode.big_op ? 4:2);
		dyn_read_word(DREG(TMPB),DREG(TMPB),false);
		dyn_read_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		dyn_load_seg(seg,DREG(TMPB));gen_releasereg(DREG(TMPB));
		gen_dop_word(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.reg],DREG(TMPW));
		gen_releasereg(DREG(TMPW));
	} else {
		IllegalOption("dyn_load_seg_off_ea");
	}
}

static void dyn_mov_seg_ev(void) {
	SegNames seg=(SegNames)decode.modrm.reg;
	if (GCC_UNLIKELY(seg==cs)) IllegalOption("dyn_mov_seg_ev");
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word(DREG(EA),DREG(EA),false);
		dyn_load_seg(seg,DREG(EA));
		gen_releasereg(DREG(EA));
	} else {
		dyn_load_seg(seg,&DynRegs[decode.modrm.rm]);
	}
}

static void dyn_push_seg(SegNames seg) {
	gen_load_host(&Segs.val[seg],DREG(TMPW),2);
	dyn_push(DREG(TMPW));
	gen_releasereg(DREG(TMPW));
}

static void dyn_pop_seg(SegNames seg) {
	gen_releasereg(DREG(ESP));
	dyn_fpu_last_forget_seg(seg);
	dyn_call_function_pagefault_check((void *)&CPU_PopSeg,"%Rd%Id%Id",DREG(TMPB),seg,decode.big_op);
	dyn_check_bool_exception(DREG(TMPB));
	gen_releasereg(DREG(TMPB));
	gen_releasereg(&DynRegs[G_ES+seg]);
	gen_releasereg(DREG(ESP));
}

static void dyn_pop_ev(void) {
	if (use_dynamic_core_with_paging) dyn_save_stack_for_pagefault();
	dyn_pop(DREG(TMPW));
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
//		dyn_write_word_release(DREG(EA),DREG(TMPW),decode.big_op);
		if (decode.big_op) dyn_call_function_pagefault_check((void *)&mem_writed_inline,"%Drd%Dd",DREG(EA),DREG(TMPW))
		else dyn_call_function_pagefault_check((void *)&mem_writew_inline,"%Drd%Dd",DREG(EA),DREG(TMPW))
	} else {
		gen_dop_word(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.rm],DREG(TMPW));
	}
	gen_releasereg(DREG(TMPW));
}

static void dyn_enter(void) {
	gen_releasereg(DREG(ESP));
	gen_releasereg(DREG(EBP));
	Bitu bytes=decode_fetchw();
	Bitu level=decode_fetchb();
	dyn_call_function_pagefault_check((void *)&CPU_ENTER,"%Id%Id%Id",decode.big_op,bytes,level);
}

static void dyn_leave(void) {
	gen_protectflags();
	/* the frame is at SS:(E)BP, ESP goes past it. Both registers change only after the read */
	gen_dop_word(DOP_MOV,true,DREG(STACK),DREG(EBP));
	gen_dop_word_var(DOP_AND,true,DREG(STACK),&cpu.stack.mask);
	gen_lea(DREG(NEWESP),DREG(STACK),nullptr,0,decode.big_op?4:2);
	gen_dop_word_var(DOP_AND,true,DREG(NEWESP),&cpu.stack.mask);
	gen_dop_word(DOP_MOV,true,DREG(TMPW),DREG(ESP));
	gen_dop_word_var(DOP_AND,true,DREG(TMPW),&cpu.stack.notmask);
	gen_dop_word(DOP_OR,true,DREG(NEWESP),DREG(TMPW));
	gen_releasereg(DREG(TMPW));
	gen_dop_word(DOP_ADD,true,DREG(STACK),DREG(SS));
	dyn_stack_read(DREG(EBP));
	gen_dop_word(DOP_MOV,true,DREG(ESP),DREG(NEWESP));
	gen_releasereg(DREG(NEWESP));
}

static void dyn_segprefix(SegNames seg) {
//	if (GCC_UNLIKELY((Bitu)(decode.segprefix))) IllegalOption("dyn_segprefix");
	decode.segprefix=&DynRegs[G_ES+seg];
}

// The guest can map another page behind the one a block starts on, or none, and the same page can have
// different ones behind it elsewhere in the address space: blocks are found by their physical page.
// Check the next page before a block that continues there.
static void dyn_check_crosspage(void) {
	if (decode.active_block==decode.block) return;
	uint8_t * entry=(uint8_t*)cache_rwtox(cache.pos);
	gen_crosspage_entry(decode.block,decode.active_block->page.handler);
	decode.block->cache.xstart=entry;
}

// jump to the block linked to this exit, target is where the guest continues
static void dyn_jmp_link(Bitu index,PhysPt target) {
	if ((target^decode.code_start)>>12) gen_jmp_link_checked(decode.block,index);
	else gen_jmp_ptr(&decode.block->link[index].to,offsetof(CacheBlock,cache.xstart));
}

static void dyn_closeblock(void) {
	//Shouldn't create empty block normally but let's do it like this
	gen_protectflags();
	dyn_fill_blocks();
	dyn_check_crosspage();
	perf_jit_block_done("dynx86",cache_rwtox(cache.block.active->cache.start),cache.block.active->cache.start,cache.pos);
	cache_closeblock();
}

static void dyn_exit_link(Bits eip_change) {
	gen_protectflags();
	gen_dop_word_imm(DOP_ADD,decode.big_op,DREG(EIP),(decode.code-decode.code_start)+eip_change);
	dyn_reduce_cycles();
	dyn_save_critical_regs();
	dyn_jmp_link(0,(PhysPt)(decode.code+eip_change));
	dyn_closeblock();
}

static void dyn_branched_exit(BranchTypes btype,int32_t eip_add) {
	Bitu eip_base=decode.code-decode.code_start;
 	gen_needflags();
 	gen_protectflags();
	dyn_save_noncritical_regs();
	gen_releasereg(DREG(FLAGS));
	gen_releasereg(DREG(EIP));

	gen_preloadreg(DREG(CYCLES));
	gen_preloadreg(DREG(EIP));
	DynReg save_cycles,save_eip;
	dyn_saveregister(DREG(CYCLES),&save_cycles);
	dyn_saveregister(DREG(EIP),&save_eip);
	uint8_t * data=gen_create_branch(btype);

 	/* Branch not taken */
	dyn_reduce_cycles();
 	gen_dop_word_imm(DOP_ADD,cpu.code.big,DREG(EIP),eip_base);
	gen_releasereg(DREG(CYCLES));
 	gen_releasereg(DREG(EIP));
	dyn_jmp_link(0,decode.code);
 	gen_fill_branch(data);

 	/* Branch taken */
	dyn_restoreregister(&save_cycles,DREG(CYCLES));
	dyn_restoreregister(&save_eip,DREG(EIP));
	dyn_reduce_cycles();
 	gen_dop_word_imm(DOP_ADD,decode.big_op,DREG(EIP),eip_base+eip_add);
	gen_releasereg(DREG(CYCLES));
 	gen_releasereg(DREG(EIP));
#ifdef DYN_IDLE_SKIP
	// back to the start of an idle loop block (dyn_idle.h): the cycles and EIP are stored,
	// nothing is held in host registers; dyn_idle_skip ends the slice unless a read of this
	// pass went to a device
	if (dyn_idle_backedge((uint32_t)(eip_base+(uint32_t)eip_add))) gen_call_function((void *)&dyn_idle_skip,"");
	dyn_idle.active=false;
#endif
	dyn_jmp_link(1,(PhysPt)(decode.code+eip_add));
 	dyn_closeblock();
}

enum LoopTypes {
	LOOP_NONE,LOOP_NE,LOOP_E,LOOP_JCXZ
};

static void dyn_loop(LoopTypes type) {
	Bits eip_add=(int8_t)decode_fetchb();
	uint8_t * branch1=nullptr;uint8_t * branch2=nullptr;
	gen_preloadreg(DREG(ECX));
	gen_preloadreg(DREG(CYCLES));
	gen_preloadreg(DREG(EIP));
	switch (type) {
		case LOOP_E:
			gen_needflags();
			gen_protectflags();
			branch1=gen_create_branch(BR_NZ);
			break;
		case LOOP_NE:
			gen_needflags();
			gen_protectflags();
			branch1=gen_create_branch(BR_Z);
			break;
		default:
			gen_protectflags();
	}
	switch (type) {
		case LOOP_E:
		case LOOP_NE:
		case LOOP_NONE:
			gen_sop_word(SOP_DEC,decode.big_addr,DREG(ECX));
			branch2=gen_create_branch(BR_Z);
			break;
		case LOOP_JCXZ:
			gen_dop_word(DOP_TEST,decode.big_addr,DREG(ECX),DREG(ECX));
			branch2=gen_create_branch(BR_NZ);
			break;
		default:
			break;
	}
	/* Branch taken */
	dyn_reduce_cycles();
	dyn_set_eip_end();
	gen_dop_word_imm(DOP_ADD,decode.big_op,DREG(EIP),eip_add);
	DynState st;
	dyn_savestate(&st);
	dyn_save_critical_regs();
	dyn_jmp_link(0,(PhysPt)(decode.code+eip_add));
	dyn_loadstate(&st);
	if (branch1) {
		gen_fill_branch(branch1);
		gen_sop_word(SOP_DEC,decode.big_addr,DREG(ECX));
	}
	/* Branch not taken */
	gen_fill_branch(branch2);
	dyn_reduce_cycles();
	dyn_set_eip_end();
	dyn_save_critical_regs();
	dyn_jmp_link(1,decode.code);
	dyn_closeblock();
}

static void dyn_ret_near(Bitu bytes) {
	gen_protectflags();
	dyn_reduce_cycles();
	if (use_dynamic_core_with_paging) dyn_save_stack_for_pagefault();
	dyn_pop(DREG(EIP));
	if (bytes) gen_dop_word_imm(DOP_ADD,true,DREG(ESP),bytes);
	dyn_save_critical_regs();
	gen_dispatch_return();
	dyn_closeblock();
}

static void dyn_call_near_imm(void) {
	Bits imm;
	if (decode.big_op) imm=(int32_t)decode_fetchd();
	else imm=(int16_t)decode_fetchw();
	dyn_set_eip_end(DREG(TMPW));
	dyn_push(DREG(TMPW));
	gen_dop_word_imm(DOP_ADD,decode.big_op,DREG(TMPW),imm);
	if (cpu.code.big) gen_dop_word(DOP_MOV,true,DREG(EIP),DREG(TMPW));
	else gen_extend_word(false,DREG(EIP),DREG(TMPW));
	dyn_reduce_cycles();
	dyn_save_critical_regs();
	dyn_jmp_link(0,(PhysPt)(decode.code+imm));
	dyn_closeblock();
}

static void dyn_ret_far(Bitu bytes) {
	gen_protectflags();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(DREG(TMPW));
	dyn_flags_gen_to_host();
	dyn_save_critical_regs();
	dyn_call_function_pagefault_check((void*)&CPU_RET,"%Id%Id%Drd",decode.big_op,bytes,DREG(TMPW));
	gen_dispatch_return_fast();
	dyn_closeblock();
}

static void dyn_call_far_imm(void) {
	Bitu sel,off;
	off=decode.big_op ? decode_fetchd() : decode_fetchw();
	sel=decode_fetchw();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(DREG(TMPW));
	dyn_flags_gen_to_host();
	dyn_save_critical_regs();
	dyn_call_function_pagefault_check((void*)&CPU_CALL,"%Id%Id%Id%Drd",decode.big_op,sel,off,DREG(TMPW));
	gen_dispatch_return_fast();
	dyn_closeblock();
}

static void dyn_jmp_far_imm(void) {
	Bitu sel,off;
	gen_protectflags();
	off=decode.big_op ? decode_fetchd() : decode_fetchw();
	sel=decode_fetchw();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(DREG(TMPW));
	dyn_flags_gen_to_host();
	dyn_save_critical_regs();
	dyn_call_function_pagefault_check((void*)&CPU_JMP,"%Id%Id%Id%Drd",decode.big_op,sel,off,DREG(TMPW));
	gen_dispatch_return_fast();
	dyn_closeblock();
}

static void dyn_iret(void) {
	gen_protectflags();
	dyn_flags_gen_to_host();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(DREG(TMPW));
	dyn_save_critical_regs();
	dyn_call_function_pagefault_check((void*)&CPU_IRET,"%Id%Drd",decode.big_op,DREG(TMPW));
	gen_return_fast(BR_Iret);
	dyn_closeblock();
}

#if !(C_DEBUG)
static void dyn_interrupt(Bitu num) {
	gen_protectflags();
	dyn_flags_gen_to_host();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(DREG(TMPW));
	dyn_save_critical_regs();
	dyn_call_function_pagefault_check((void*)&CPU_Interrupt,"%Id%Id%Drd",num,CPU_INT_SOFTWARE,DREG(TMPW));
	gen_dispatch_return_fast();
	dyn_closeblock();
}
#endif

static bool dyn_io_writeB(Bitu port,uint8_t val) {
	bool ex = CPU_IO_Exception(port,1);
	if (!ex) IO_WriteB(port,val);
	return ex;
}

static bool dyn_io_writeW(Bitu port,uint16_t val) {
	bool ex = CPU_IO_Exception(port,2);
	if (!ex) IO_WriteW(port,val);
	return ex;
}

static bool dyn_io_writeD(Bitu port,uint32_t val) {
	bool ex = CPU_IO_Exception(port,4);
	if (!ex) IO_WriteD(port,val);
	return ex;
}

static bool dyn_io_readB(Bitu port) {
	bool ex = CPU_IO_Exception(port,1);
	if (!ex) core_dyn.readdata = IO_ReadB(port);
	return ex;
}

static bool dyn_io_readW(Bitu port) {
	bool ex = CPU_IO_Exception(port,2);
	if (!ex) core_dyn.readdata = IO_ReadW(port);
	return ex;
}

static bool dyn_io_readD(Bitu port) {
	bool ex = CPU_IO_Exception(port,4);
	if (!ex) core_dyn.readdata = IO_ReadD(port);
	return ex;
}

/* INS and OUTS, with or without REP: the elements run here as in DoString of the normal core, until
 * the count, the time slice or the next element's checks end the run. Each element stores its
 * progress in (E)SI, (E)DI and (E)CX, so the instruction can restart after a fault or at the end of
 * the slice. The destination of INS is made writable before the port is read: a read can not be
 * repeated. A destination on a page with translated code (maybe of this block), or on a page not in
 * the TLB yet, goes to the normal core, one element at a time.
 * flags: element size | segment register index << 8 | DYN_IOSTR_* */
#define DYN_IOSTR_IN	0x10000u
#define DYN_IOSTR_REP	0x20000u
#define DYN_IOSTR_A32	0x40000u

static INLINE bool dyn_io_string_no_target(const PhysPt addr) {
	return get_tlb_write(addr) == nullptr && (get_tlb_writehandler(addr)->getFlags() & (PFLAG_HASCODE|PFLAG_INIT));
}

static bool dyn_io_string(Bitu flags) {
	const unsigned int size = (unsigned int)(flags & 0xFFu);
	const SegNames seg = (SegNames)((flags >> 8u) & 0xFFu);
	const bool in = (flags & DYN_IOSTR_IN) != 0;
	const bool rep = (flags & DYN_IOSTR_REP) != 0;
	const uint32_t mask = (flags & DYN_IOSTR_A32) ? 0xFFFFFFFFu : 0xFFFFu;
	const uint32_t step = (uint32_t)cpu.direction * size;
	const Bitu seginfo = (Bitu)seg | ((Bitu)size << 8u) | (in ? 0x10000u : 0u);
	uint32_t &index = in ? reg_edi : reg_esi;
	const Bitu port = reg_dx;

	if (CPU_IO_Exception(port,size)) return true;
	if (rep && !(reg_ecx & mask)) return false;

	CPU_Cycles = (Bits)((int32_t)CPU_Cycles);	// translated code changes the low 32 bits only
	bool first = true;
	do {
		const PhysPt addr = SegPhys(seg) + (index & mask);
		if (dyn_seglimit_slow(addr,seginfo)) return true;
		if (in) {
			PAGING_PrepareWrite(addr,size);
			if (dyn_io_string_no_target(addr) || dyn_io_string_no_target(addr+size-1u)) {
				if (!first) return false;	// restarts here
				cpu.exception.which = SMC_CURRENT_BLOCK;
				return true;
			}
			switch (size) {
				case 1: mem_writeb(addr,IO_ReadB(port)); break;
				case 2: mem_writew(addr,IO_ReadW(port)); break;
				default: mem_writed(addr,IO_ReadD(port)); break;
			}
		} else {
			switch (size) {
				case 1: IO_WriteB(port,mem_readb(addr)); break;
				case 2: IO_WriteW(port,mem_readw(addr)); break;
				default: IO_WriteD(port,mem_readd(addr)); break;
			}
		}
		index = (index & ~mask) | ((index + step) & mask);
		if (!rep) return false;
		reg_ecx = (reg_ecx & ~mask) | ((reg_ecx - 1u) & mask);
		CPU_Cycles--;
		first = false;
	} while ((reg_ecx & mask) && CPU_Cycles > 0 && !CPU_NMI_pending);
	return false;
}

static void dyn_ins_outs(bool in,unsigned int size) {
	DynReg * seg=in ? DREG(ES) : (decode.segprefix ? decode.segprefix : DREG(DS));
	Bitu flags=size | ((Bitu)dyn_segreg_index(seg) << 8u);
	if (in) flags|=DYN_IOSTR_IN;
	if (decode.rep) flags|=DYN_IOSTR_REP;
	if (decode.big_addr) flags|=DYN_IOSTR_A32;

	gen_protectflags();
	if (decode.rep) {
		gen_dop_word_imm(DOP_SUB,true,DREG(CYCLES),decode.cycles);
		gen_releasereg(DREG(CYCLES));
		decode.cycles=0;
	}
	dyn_save_critical_regs();
	dyn_call_function_pagefault_check((void*)&dyn_io_string,"%Id",flags);
	dyn_check_bool_exception_al();
	if (decode.rep) {
		/* elements left: leave the block, the instruction restarts */
		gen_dop_word(DOP_TEST,decode.big_addr,DREG(ECX),DREG(ECX));
		dyn_savestate(&save_info[used_save_info].state);
		save_info[used_save_info].branch_pos=gen_create_branch_long(BR_NZ);
		save_info[used_save_info].eip_change=decode.op_start-decode.code_start;
		if (!cpu.code.big) save_info[used_save_info].eip_change&=0xffff;
		save_info[used_save_info].type=normal;
		save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
	}
	dyn_check_nmirequest();
}

static void dyn_xlat(void) {
	gen_extend_byte(false,true,DREG(TMPW),DREG(EAX),0);
	gen_lea(DREG(TMPW),DREG(TMPW),DREG(EBX),0,0);
	if (!decode.big_addr) gen_extend_word(false,DREG(TMPW),DREG(TMPW));
	gen_lea(DREG(TMPW),DREG(TMPW),decode.segprefix ? decode.segprefix : DREG(DS),0,0);
	dyn_read_byte_release(DREG(TMPW),DREG(EAX),false);
}

static void dyn_larlsl(bool islar) {
	dyn_get_modrm();
	gen_protectflags();
	// 32-bit code = protected mode, no need to check
	if (!cpu.code.big) {
		// LAR/LSL is undefined in real/v86 mode
		gen_load_host(&cpu.pmode,DREG(TMPW),1);
		gen_dop_word_imm(DOP_SUB,true,DREG(TMPW),1); // tmpw = cpu.pmode ? 0:0xffffffff
		gen_dop_word(DOP_OR,true,DREG(TMPW),DREG(FLAGS));
		gen_dop_word_imm(DOP_TEST,true,DREG(TMPW),FLAG_VM);
		gen_releasereg(DREG(TMPW));
		DynState s;
		dyn_savestate(&s);
		uint8_t *is_pmode = gen_create_branch(BR_Z);
		gen_call_function((void*)CPU_PrepareException,"%Id%Id",EXCEPTION_UD,0);
		dyn_check_bool_exception_al();
		gen_fill_branch(is_pmode);
		dyn_loadstate(&s);
	}
	void *func = islar ? (void*)CPU_LAR : (void*)CPU_LSL;
	if (decode.modrm.mod<3) {
		dyn_fill_ea();
		dyn_read_word_release(DREG(EA),DREG(TMPW),false);
		dyn_flags_gen_to_host();
		dyn_call_function_pagefault_check(func,"%Drw%Ip",DREG(TMPW),&core_dyn.readdata);
	} else {
		dyn_flags_gen_to_host();
		dyn_call_function_pagefault_check(func,"%Dw%Ip",&DynRegs[decode.modrm.rm],&core_dyn.readdata);
	}
	dyn_flags_host_to_gen();
	gen_needflags();
	gen_preloadreg(&DynRegs[decode.modrm.reg]);
	uint8_t *br = gen_create_branch(BR_NZ);
	gen_mov_host(&core_dyn.readdata, &DynRegs[decode.modrm.reg], decode.big_op?4:2);
	gen_fill_branch(br);
}

/* FPU escape code (0-7) with a memory operand: check the whole operand right after dyn_fill_ea,
 * before any host FPU instruction (a store pops or reinitializes the host FPU before the memory
 * access), so a fault leaves the FPU state unchanged; the accesses after it are not checked again.
 * Size by FPU_EAOperandSize (fpu.h), as in the normal core. */
static void dyn_fpu_ea_limit_check(const unsigned int code) {
	bool write;
	const uint32_t size=FPU_EAOperandSize(code,decode.modrm.reg,!decode.big_op,CPU_HasFISTTP(),write);
#if C_TARGETCPU == X86_64
	if (size) dyn_seglimit_check(DREG(EA),size,write);
#else
	if (size && decode.ea_check && do_seg_limits) {
		dyn_read_intro(DREG(EA),false);		// the address in EAX and ECX, flags protected
		dyn_seglimit_check_x86(DREG(EA),size,write);
	}
#endif
	decode.ea_check=false;
	dyn_fpu_last_instruction(code);
	dyn_fpu_last_operand(code);
}

#ifdef X86_DYNFPU_DH_ENABLED
#include "dyn_fpu_dh.h"
#define dh_fpu_startup() {		\
	fpu_used=true;				\
	gen_protectflags();			\
	gen_load_host(&dyn_dh_fpu.state_used,DREG(TMPB),1);	\
	gen_dop_byte(DOP_TEST,DREG(TMPB),0,DREG(TMPB),0);		\
	gen_releasereg(DREG(TMPB));							\
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_Z);		\
	dyn_savestate(&save_info[used_save_info].state);	\
	save_info[used_save_info].return_pos=cache.pos;		\
	save_info[used_save_info].type=fpu_restore;			\
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;									\
}
#endif
#include "dyn_fpu.h"

#ifdef X86_DYNREC_MMX_ENABLED
#include "dyn_mmx.h"
#define dyn_mmx_check()                                                   \
	do {                                                                   \
		dyn_mmx_pre_instruction();                                       \
		dyn_fpu_wait();                                                  \
		if ((dyn_dh_fpu.dh_fpu_enabled) && (!fpu_used)) dh_fpu_startup(); \
	} while (0)
#endif

#if C_FPU
#include "media_insn.h"

/* The operand address is the first parameter: DREG(EA) is gone if its register is loaded with another one */
static bool dyn_media_load(PhysPt ea,uint32_t insn) {
	return CPU_MediaInsn(insn,ea);
}

/* If a store of an MMX or SSE register changed the code of the block it is in, the rest of the block is out
 * of date: leave it, the normal core does the store once more and goes on from there. Every
 * block sets cache.block.running when it is entered. */
static bool dyn_media_store(PhysPt ea,uint32_t insn) {
	if (CPU_MediaInsn(insn,ea)) return true;
	if (GCC_LIKELY(cache.block.running->page.handler!=nullptr)) return false;
	cpu.exception.which=SMC_CURRENT_BLOCK;
	return true;
}

#ifdef X86_DYNFPU_DH_ENABLED
static void dh_fpu_copy_to_common();
static void dh_fpu_copy_from_common();

/* The same for instructions that use the MMX registers while those are in the host FPU: they go to the
 * common FPU and back. The host FPU has the ones of the host then, translated code loads them again. */
static bool dyn_media_dh(PhysPt ea,uint32_t insn) {
	if (dyn_dh_fpu.state_used) gen_dh_fpu_save();
	if (dyn_dh_fpu.state_dirty) dh_fpu_copy_to_common();
	struct Back { ~Back() { dh_fpu_copy_from_common(); } } back; (void)back;	// after a page fault too
	return dyn_media_store(ea,insn);
}

/* and for those that only use them without SSE2: rare, for the normal core */
static bool dyn_media_sse2(PhysPt ea,uint32_t insn) {
	if (CPU_SSE2()) return dyn_media_store(ea,insn);
	cpu.exception.which=SMC_CURRENT_BLOCK;
	return true;
}
#endif

/* MMX, 3DNow! and SSE instructions, 0F op: a call of CPU_MediaInsn, which has the checks (CPU type, CR0, CR4,
 * segment limit, alignment) and raises the exceptions. False if they are left to the normal core.
 * host_fpu: this block has the FPU registers in the host FPU, false if they are not there any more. */
static bool dyn_media(uint8_t op,bool & host_fpu) {
	if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) return false;
	// two prefixes that select an instruction: only the normal core knows which one was the last
	const bool prefix66=(decode.big_op!=cpu.code.big);
	if (prefix66 && decode.rep!=REP_NONE) return false;
	MediaDecoded in;
	in.prefix=prefix66 ? MP_66 : (decode.rep==REP_NZ) ? MP_F2 : (decode.rep==REP_Z) ? MP_F3 : MP_NONE;
	in.first=in.op=op;
	if (op==0x38 || op==0x3a) {
		if (!CPU_HasSSE4()) return false;
		in.map=(op==0x38) ? MEDIA_MAP_0F38 : MEDIA_MAP_0F3A;
		in.op=decode_fetchb();
	}
	uint8_t imm=0;
	decode.modrm.val=0xc0;
	decode.modrm.mod=3;
	if (in.HasModRM()) {
		dyn_get_modrm();
		// FXSAVE, FXRSTOR and what came later: rare, and they use the whole FPU state
		if (in.first==0xae && (decode.modrm.reg<2 || decode.modrm.reg==4)) return false;
		if (decode.modrm.mod<3) dyn_fill_ea();
		if (in.HasImm8()) imm=decode_fetchb();
	}
	const bool memory=(decode.modrm.mod<3);

	void * func=(void*)&dyn_media_store;
#ifdef X86_DYNFPU_DH_ENABLED
	if (dyn_dh_fpu.dh_fpu_enabled) {
		const MediaDecoded::MMXUse mmx=in.UsesMMX();
		if (mmx==MediaDecoded::MEDIA_MMX_YES) {
			func=(void*)&dyn_media_dh;
			host_fpu=false;
		}
		else if (mmx==MediaDecoded::MEDIA_MMX_UNLESS_SSE2) func=(void*)&dyn_media_sse2;
	}
#endif
	if (func==(void*)&dyn_media_store && !(memory && in.IsStore())) func=(void*)&dyn_media_load;

	// the helper uses the general registers in cpu_regs
	if (in.UsesGeneralRegs(!memory)) for (unsigned int i=G_EAX;i<=G_EDI;i++) gen_releasereg(&DynRegs[i]);
	const bool flags=in.ChangesFlags();
	gen_protectflags();
	if (flags) dyn_flags_gen_to_host();

	const uint32_t insn=MediaInsn(in.op,(uint8_t)decode.modrm.val,imm,in.map,in.prefix,decode.big_op,memory && decode.ea_check ? decode.ea_seg : 7u);
	decode.ea_check=false;
	if (memory) {
		dyn_call_function_pagefault_check(func,"%Drd%Id",DREG(EA),insn);
	}
	else gen_call_function(func,"%Id%Id",0u,insn);
	dyn_check_bool_exception_al();
	if (flags) dyn_flags_host_to_gen();
	return true;
}
#endif

#include "lock.h"
static INLINE uint8_t LockPrefixRead(PhysPt address) {
	return mem_readb(address);
}

/* FCMOVcc, FCOMI and the other Pentium Pro FPU instructions raise #UD on earlier CPUs:
 * hand them to the normal core, which raises it. A ModR/M byte on the next page is left
 * to the normal core too, so that this look-ahead cannot fault. */
static bool dyn_fpu_is_p6_instruction(const unsigned int esc) {
	if (CPU_ArchitectureType >= CPU_ARCHTYPE_PPROSLOW) return false;
	if (decode.page.index >= 4096) return true;
	return FPU_IsP6Instruction(esc,mem_readb(decode.code));
}

static CacheBlock * CreateCacheBlock(CodePageHandler * codepage,PhysPt start,Bitu max_opcodes) {
	Bits i;

	cache_remap_rw();
	perf_jit_block_start();

/* Init a load of variables */
	decode.code_start=start;
	decode.eip_location=start;
	decode.code=start;
	decode.page.code=codepage;
	decode.page.index=start&4095;
	decode.page.wmap=codepage->write_map;
	decode.page.invmap=codepage->invalidation_map;
	decode.page.first=start >> 12;
	decode.active_block=decode.block=cache_openblock();
	decode.block->page.start=(uint16_t)decode.page.index;
	codepage->AddCacheBlock(decode.block);

	for (i=0;i<G_MAX;i++) {
		DynRegs[i].flags&=~(DYNFLG_ACTIVE|DYNFLG_CHANGED);
		DynRegs[i].genreg=nullptr;
	}
	gen_reinit();
	gen_save_host_direct(&cache.block.running,(uintptr_t)decode.block);
	/* Start with the cycles check */
	gen_protectflags();
	gen_dop_word(DOP_TEST,true,DREG(CYCLES),DREG(CYCLES));
	save_info[used_save_info].branch_pos=gen_create_branch_long(BR_LE);
	save_info[used_save_info].type=cycle_check;
	save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;
	gen_releasereg(DREG(CYCLES));
	decode.cycles=0;
	dyn_fpu_last_forget();
#ifdef DYN_IDLE_SKIP
	dyn_idle.next=0;
	dyn_idle.active=dyn_idle_scan(start);
	if (dyn_idle.active) gen_save_host_direct(&dyn_idle_slowread,0);
#endif
#ifdef X86_DYNFPU_DH_ENABLED
	bool fpu_used=false;
#endif
	// Stop while the largest opcodes seen and the stubs owed still fit the cache block; the
	// reserve is an estimate from this block's own opcodes, not a proof.
	bool started=false;
	bool sti_shadow=false;	// the last opcode was an STI: the next one must be in this block
	Bitu op_bytes_max=0,op_stubs_max=0,op_stubs=0;
	const uint8_t* op_pos=nullptr;
	while (max_opcodes--) {
		// an opcode adds at most six saved entries (an x87 memory op with the exceptions unmasked)
		if (used_save_info + 7 > 512 && !sti_shadow) break;
		if (started) {
			const Bitu bytes=(Bitu)(cache.pos-op_pos);
			if (bytes>op_bytes_max) op_bytes_max=bytes;
			const Bitu stubs=used_save_info-op_stubs;
			if (stubs>op_stubs_max) op_stubs_max=stubs;
			const Bitu used=(Bitu)(cache.pos-decode.block->cache.start);
			if (used+256/*links, dyn_check_crosspage*/+3*op_bytes_max+(used_save_info+op_stubs_max+1)*dyn_stub_bytes_max>decode.block->cache.size && !sti_shadow) break;
		}
		op_pos=cache.pos;
		op_stubs=used_save_info;
		started=true;
		if (decoder_pagefault.had_pagefault) goto illegalopcode;
/* Init prefixes */
		decode.big_addr=cpu.code.big;
		decode.big_op=cpu.code.big;
		decode.segprefix=nullptr;
		decode.ea_check=false;
		decode.rep=REP_NONE;
		decode.cycles++;
		decode.op_start=decode.code;
#ifdef DYN_IDLE_SKIP
		dyn_idle_next(decode.op_start,decode.code_start);
#endif
		decode.pf_restore.dword=0;
#ifdef DYN_DEBUG_PAGEFAULT
		decode.debug_message = "";
#endif
restart_prefix:
		Bitu opcode;
		if (!decode.page.invmap) opcode=decode_fetchb();
		else {
			if (decode.page.index<4096) {
				if (GCC_UNLIKELY(decode.page.invmap[decode.page.index]>=4)) goto illegalopcode;
				opcode=decode_fetchb();
			} else {
				opcode=decode_fetchb();
				if (GCC_UNLIKELY(decode.page.invmap && 
					(decode.page.invmap[decode.page.index-1]>=4))) goto illegalopcode;
			}
		}
		switch (opcode) {

		case 0x00:dyn_dop_ebgb(DOP_ADD);break;
		case 0x01:dyn_dop_evgv(DOP_ADD);break;
		case 0x02:dyn_dop_gbeb(DOP_ADD);break;
		case 0x03:dyn_dop_gvev(DOP_ADD);break;
		case 0x04:gen_discardflags();gen_dop_byte_imm(DOP_ADD,DREG(EAX),0,decode_fetchb());break;
		case 0x05:gen_discardflags();dyn_dop_word_imm(DOP_ADD,decode.big_op,DREG(EAX));break;
		case 0x06:dyn_push_seg(es);break;
		case 0x07:dyn_pop_seg(es);break;

		case 0x08:dyn_dop_ebgb(DOP_OR);break;
		case 0x09:dyn_dop_evgv(DOP_OR);break;
		case 0x0a:dyn_dop_gbeb(DOP_OR);break;
		case 0x0b:dyn_dop_gvev(DOP_OR);break;
		case 0x0c:gen_discardflags();gen_dop_byte_imm(DOP_OR,DREG(EAX),0,decode_fetchb());break;
		case 0x0d:gen_discardflags();gen_dop_word_imm(DOP_OR,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x0e:dyn_push_seg(cs);break;
		case 0x0f:
		{
			Bitu dual_code=decode_fetchb();
			switch (dual_code) {
			/* LAR */
			case 0x02: dyn_larlsl(true);break;
			/* LSL */
			case 0x03: dyn_larlsl(false);break;
			/* hinting NOPs */
			case 0x18:case 0x19:case 0x1a:case 0x1b:case 0x1c:case 0x1d:case 0x1e:case 0x1f:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PPROSLOW) goto illegalopcode;
				dyn_get_modrm();	/* NOP Ev: decode the operand bytes, access nothing */
				if (decode.modrm.mod<3) {
					dyn_fill_ea(false);
					gen_releasereg(DREG(EA));
				}
				break;
			/* CMOVcc */
			case 0x40:case 0x41:case 0x42:case 0x43:case 0x44:case 0x45:case 0x46:case 0x47:
			case 0x48:case 0x49:case 0x4a:case 0x4b:case 0x4c:case 0x4d:case 0x4e:case 0x4f:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PPROSLOW) goto illegalopcode;
				dyn_cmov_gvev((BranchTypes)(dual_code&0xf));
				break;
			/* BSWAP: with a 16-bit operand the register becomes 0, as in the normal core */
			case 0xc8:case 0xc9:case 0xca:case 0xcb:case 0xcc:case 0xcd:case 0xce:case 0xcf:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
				if (decode.big_op) gen_bswap(&DynRegs[dual_code&7]);
				else gen_dop_word_imm(DOP_MOV,false,&DynRegs[dual_code&7],0);
				break;
			/* Short conditional jumps */
			case 0x80:case 0x81:case 0x82:case 0x83:case 0x84:case 0x85:case 0x86:case 0x87:	
			case 0x88:case 0x89:case 0x8a:case 0x8b:case 0x8c:case 0x8d:case 0x8e:case 0x8f:	
				dyn_branched_exit((BranchTypes)(dual_code&0xf),
					decode.big_op ? (int32_t)decode_fetchd() : (int16_t)decode_fetchw());	
				goto finish_block;
			/* SETcc */
			case 0x90:case 0x91:case 0x92:case 0x93:case 0x94:case 0x95:case 0x96:case 0x97:	
			case 0x98:case 0x99:case 0x9a:case 0x9b:case 0x9c:case 0x9d:case 0x9e:case 0x9f:
				dyn_set_cc((BranchTypes)(dual_code&0xf)); break;
			/* PUSH/POP FS */
			case 0xa0:dyn_push_seg(fs);break;
			case 0xa1:dyn_pop_seg(fs);break;
			/* BT,BTS,BTR,BTC */
			case 0xa3:dyn_bit_test(0,false);break;
			case 0xab:dyn_bit_test(1,false);break;
			case 0xb3:dyn_bit_test(2,false);break;
			case 0xbb:dyn_bit_test(3,false);break;
			case 0xba:
				dyn_get_modrm();
				if (decode.modrm.reg<4) goto illegalopcode;
				dyn_bit_test(decode.modrm.reg & 3u,true);
				break;
			/* SHLD Imm/cl*/
			case 0xa4:dyn_dshift_ev_gv(true,true);break;
			case 0xa5:dyn_dshift_ev_gv(true,false);break;
			/* PUSH/POP GS */
			case 0xa8:dyn_push_seg(gs);break;
			case 0xa9:dyn_pop_seg(gs);break;
			/* SHRD Imm/cl*/
			case 0xac:dyn_dshift_ev_gv(false,true);break;
			case 0xad:dyn_dshift_ev_gv(false,false);break;		
			/* Imul Ev,Gv */
			case 0xaf:dyn_imul_gvev(0);break;
			/* CMPXCHG */
			case 0xb0:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
				dyn_cmpxchg_ebgb();break;
			case 0xb1:
				if (CPU_ArchitectureType<(decode.big_op ? CPU_ARCHTYPE_486NEW : CPU_ARCHTYPE_486OLD)) goto illegalopcode;
				dyn_cmpxchg_evgv();break;
			/* XADD */
			case 0xc0:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
				dyn_xadd_ebgb();break;
			case 0xc1:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
				dyn_xadd_evgv();break;
			/* LFS,LGS */
			case 0xb4:
				dyn_get_modrm();
				if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
				dyn_load_seg_off_ea(fs);
				break;
			case 0xb5:
				dyn_get_modrm();
				if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
				dyn_load_seg_off_ea(gs);
				break;
			/* MOVZX Gv,Eb/Ew */
			case 0xb6:dyn_mov_ev_gb(false);break;
			case 0xb7:dyn_mov_ev_gw(false);break;
			/* MOVSX Gv,Eb/Ew */
			case 0xbe:dyn_mov_ev_gb(true);break;
			case 0xbf:dyn_mov_ev_gw(true);break;

#if defined(X86_DYNREC_MMX_ENABLED) && defined(X86_DYNFPU_DH_ENABLED)
			
			/* OP mm, mm/m64 */
			/* pack/unpacks, compares */
			case 0x60:case 0x61:case 0x62:case 0x63:case 0x64:case 0x65:
			case 0x66:case 0x67:case 0x68:case 0x69:case 0x6a:case 0x6b:
			case 0x74:case 0x75:case 0x76:
			/* mm-directed shifts, add/sub, bitwise, multiplies */
			case 0xd1:case 0xd2:case 0xd3:case 0xd5:case 0xd8:		/* not 0xd4: PADDQ is SSE2, the normal core decides */
			case 0xd9:case 0xdb:case 0xdc:case 0xdd:case 0xdf:case 0xe1:
			case 0xe2:case 0xe5:case 0xe8:case 0xe9:case 0xeb:case 0xec:
			case 0xed:case 0xef:case 0xf1:case 0xf2:case 0xf3:case 0xf5:
			case 0xf8:case 0xf9:case 0xfa:case 0xfc:case 0xfd:case 0xfe:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;	/* 66/F2/F3 0F xx is SSE2 */
				dyn_mmx_check(); dyn_mmx_op(dual_code); break;
			/* SHIFT mm, imm8*/
			case 0x71:case 0x72:case 0x73:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;	/* 66/F2/F3 0F xx is SSE2 */
				/* register operand with /2, /4 (not 0F 73) or /6 only. The rest is #UD and must not
				 * reach the host CPU (SIGILL): the normal core raises it */
				dyn_get_modrm();
				if (decode.modrm.mod != 3 || !(decode.modrm.reg == 2 || decode.modrm.reg == 6 ||
					(decode.modrm.reg == 4 && dual_code != 0x73))) goto illegalopcode;
				dyn_mmx_check(); dyn_mmx_shift_imm8((uint8_t)dual_code); break;
			/* MOVD mm, r/m32 */
			case 0x6e:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;	/* 66/F2/F3 0F xx is SSE2 */
				dyn_mmx_check(); dyn_mmx_movd_pqed(); break;
			/* MOVQ mm, mm/m64 */
			case 0x6f:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;	/* 66/F2/F3 0F xx is SSE2 */
				dyn_mmx_check(); dyn_mmx_movq_pqqq(); break;
			/* MOVD r/m32, mm */
			case 0x7e:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;	/* 66/F2/F3 0F xx is SSE2 */
				dyn_mmx_check(); dyn_mmx_movd_edpq(); break;
			/* MOVQ mm/m64, mm */
			case 0x7f:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;	/* 66/F2/F3 0F xx is SSE2 */
				dyn_mmx_check(); dyn_mmx_movq_qqpq(); break;
			/* PREFETCH, PREFETCHW (AMD): decode the operand bytes, access nothing */
			case 0x0d:
				if (!CPU_Has3DNow() || (decode.page.index < 4096 && mem_readb(decode.code) >= 0xc0)) goto illegalopcode;
				dyn_get_modrm();
				if (decode.modrm.mod == 3) goto illegalopcode;
				dyn_fill_ea(false);
				gen_releasereg(DREG(EA));
				break;
			/* 3DNow! mm, mm/m64 */
			case 0x0f: {
				if (!CPU_Has3DNow()) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled || decode.rep != REP_NONE || decode.big_op != cpu.code.big) goto media;
				const int suffix = dyn_3dnow_suffix();
				if (suffix < 0 || !AMD3DNow_Valid((uint8_t)suffix)) goto illegalopcode;
				dyn_mmx_check(); dyn_mmx_3dnow(); break;
			}
			/* FEMMS */
			case 0x0e:
				if (!CPU_Has3DNow()) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled) goto media;
				dyn_mmx_check(); dyn_mmx_emms(); break;
			/* EMMS */
			case 0x77:
				if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
				if (!dyn_dh_fpu.dh_fpu_enabled) goto media;
				dyn_mmx_check(); dyn_mmx_emms(); break;
#endif

#if C_FPU
			/* SSE, and MMX that is not translated above. Not MASKMOVQ (F7), which writes to EDI */
			case 0x10:case 0x11:case 0x12:case 0x13:case 0x14:case 0x15:case 0x16:case 0x17:
			case 0x28:case 0x29:case 0x2a:case 0x2b:case 0x2c:case 0x2d:case 0x2e:case 0x2f:
			case 0x38:case 0x3a:
			case 0x50:case 0x51:case 0x52:case 0x53:case 0x54:case 0x55:case 0x56:case 0x57:
			case 0x58:case 0x59:case 0x5a:case 0x5b:case 0x5c:case 0x5d:case 0x5e:case 0x5f:
			case 0x6c:case 0x6d:case 0x70:case 0x7c:case 0x7d:
			case 0xae:case 0xb8:case 0xc2:case 0xc3:case 0xc4:case 0xc5:case 0xc6:
			case 0xd0:case 0xd4:case 0xd6:case 0xd7:case 0xda:case 0xde:case 0xe0:case 0xe3:
			case 0xe4:case 0xe6:case 0xe7:case 0xea:case 0xee:case 0xf0:case 0xf4:case 0xf6:case 0xfb:
#if defined(X86_DYNREC_MMX_ENABLED) && defined(X86_DYNFPU_DH_ENABLED)
#if C_TARGETCPU == X86_64
				if (dyn_dh_fpu.dh_fpu_enabled && decode.rep == REP_NONE && decode.big_op == cpu.code.big && dyn_mmx_sse_translated(dual_code)) {
					dyn_mmx_check(); dyn_mmx_sse(dual_code); break;
				}
#endif
			media:
			{
				bool host_fpu=fpu_used;
				if (!dyn_media((uint8_t)dual_code,host_fpu)) goto illegalopcode;
				fpu_used=host_fpu;
				break;
			}
#else
			{
				bool host_fpu=false;
				if (!dyn_media((uint8_t)dual_code,host_fpu)) goto illegalopcode;
				break;
			}
#endif
#endif

			default:

#if DYN_LOG
				LOG_MSG("Unhandled dual opcode 0F%02X",dual_code);
#endif
				goto illegalopcode;
			}
		}break;

		case 0x10:dyn_dop_ebgb(DOP_ADC);break;
		case 0x11:dyn_dop_evgv(DOP_ADC);break;
		case 0x12:dyn_dop_gbeb(DOP_ADC);break;
		case 0x13:dyn_dop_gvev(DOP_ADC);break;
		case 0x14:gen_needcarry();gen_dop_byte_imm(DOP_ADC,DREG(EAX),0,decode_fetchb());break;
		case 0x15:gen_needcarry();gen_dop_word_imm(DOP_ADC,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x16:dyn_push_seg(ss);break;
		case 0x17:dyn_pop_seg(ss);break;

		case 0x18:dyn_dop_ebgb(DOP_SBB);break;
		case 0x19:dyn_dop_evgv(DOP_SBB);break;
		case 0x1a:dyn_dop_gbeb(DOP_SBB);break;
		case 0x1b:dyn_dop_gvev(DOP_SBB);break;
		case 0x1c:gen_needcarry();gen_dop_byte_imm(DOP_SBB,DREG(EAX),0,decode_fetchb());break;
		case 0x1d:gen_needcarry();gen_dop_word_imm(DOP_SBB,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x1e:dyn_push_seg(ds);break;
		case 0x1f:dyn_pop_seg(ds);break;
		case 0x20:dyn_dop_ebgb(DOP_AND);break;
		case 0x21:dyn_dop_evgv(DOP_AND);break;
		case 0x22:dyn_dop_gbeb(DOP_AND);break;
		case 0x23:dyn_dop_gvev(DOP_AND);break;
		case 0x24:gen_discardflags();gen_dop_byte_imm(DOP_AND,DREG(EAX),0,decode_fetchb());break;
		case 0x25:gen_discardflags();dyn_dop_word_imm(DOP_AND,decode.big_op,DREG(EAX));break;
		case 0x26:dyn_segprefix(es);goto restart_prefix;

		case 0x28:dyn_dop_ebgb(DOP_SUB);break;
		case 0x29:dyn_dop_evgv(DOP_SUB);break;
		case 0x2a:dyn_dop_gbeb(DOP_SUB);break;
		case 0x2b:dyn_dop_gvev(DOP_SUB);break;
		case 0x2c:gen_discardflags();gen_dop_byte_imm(DOP_SUB,DREG(EAX),0,decode_fetchb());break;
		case 0x2d:gen_discardflags();gen_dop_word_imm(DOP_SUB,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x2e:dyn_segprefix(cs);goto restart_prefix;

		case 0x30:dyn_dop_ebgb(DOP_XOR);break;
		case 0x31:dyn_dop_evgv(DOP_XOR);break;
		case 0x32:dyn_dop_gbeb(DOP_XOR);break;
		case 0x33:dyn_dop_gvev(DOP_XOR);break;
		case 0x34:gen_discardflags();gen_dop_byte_imm(DOP_XOR,DREG(EAX),0,decode_fetchb());break;
		case 0x35:gen_discardflags();gen_dop_word_imm(DOP_XOR,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x36:dyn_segprefix(ss);goto restart_prefix;

		case 0x38:dyn_dop_ebgb(DOP_CMP);break;
		case 0x39:dyn_dop_evgv(DOP_CMP);break;
		case 0x3a:dyn_dop_gbeb(DOP_CMP);break;
		case 0x3b:dyn_dop_gvev(DOP_CMP);break;
		case 0x3c:gen_discardflags();gen_dop_byte_imm(DOP_CMP,DREG(EAX),0,decode_fetchb());break;
		case 0x3d:gen_discardflags();gen_dop_word_imm(DOP_CMP,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x3e:dyn_segprefix(ds);goto restart_prefix;

		/* INC/DEC general register */
		case 0x40:case 0x41:case 0x42:case 0x43:case 0x44:case 0x45:case 0x46:case 0x47:	
			gen_needcarry();gen_sop_word(SOP_INC,decode.big_op,&DynRegs[opcode&7]);
			break;
		case 0x48:case 0x49:case 0x4a:case 0x4b:case 0x4c:case 0x4d:case 0x4e:case 0x4f:	
			gen_needcarry();gen_sop_word(SOP_DEC,decode.big_op,&DynRegs[opcode&7]);
			break;
		/* PUSH/POP General register */
		case 0x50:case 0x51:case 0x52:case 0x53:case 0x55:case 0x56:case 0x57:	
			dyn_push(&DynRegs[opcode&7]);
			break;
		case 0x54:		/* PUSH SP is special */
			gen_dop_word(DOP_MOV,true,DREG(TMPW),DREG(ESP));
			dyn_push(DREG(TMPW));
			gen_releasereg(DREG(TMPW));
			break;
		case 0x58:case 0x59:case 0x5a:case 0x5b:case 0x5c:case 0x5d:case 0x5e:case 0x5f:	
			dyn_pop(&DynRegs[opcode&7]);
			break;
		case 0x60:dyn_pusha_popa((void*)&dyn_pusha);break;
		case 0x61:dyn_pusha_popa((void*)&dyn_popa);break;
		//segprefix FS,GS
		case 0x64:dyn_segprefix(fs);goto restart_prefix;
		case 0x65:dyn_segprefix(gs);goto restart_prefix;
		//Push immediates
		//Operand size		
		case 0x66:decode.big_op=!cpu.code.big;goto restart_prefix;
		//Address size		
		case 0x67:decode.big_addr=!cpu.code.big;goto restart_prefix;
		case 0x68:		/* PUSH Iv */
			gen_dop_word_imm(DOP_MOV,decode.big_op,DREG(TMPW),decode.big_op ? decode_fetchd() : decode_fetchw());
			dyn_push(DREG(TMPW));
			gen_releasereg(DREG(TMPW));
			break;
		/* Imul Ivx */
		case 0x69:dyn_imul_gvev(decode.big_op ? 4 : 2);break;
		case 0x6a:		/* PUSH Ibx */
			gen_dop_word_imm(DOP_MOV,true,DREG(TMPW),(int8_t)decode_fetchb());
			dyn_push(DREG(TMPW));
			gen_releasereg(DREG(TMPW));
			break;
		/* Imul Ibx */
		case 0x6b:dyn_imul_gvev(1);break;
		/* INSB/W/D, OUTSB/W/D */
		case 0x6c:dyn_ins_outs(true,1);break;
		case 0x6d:dyn_ins_outs(true,decode.big_op ? 4 : 2);break;
		case 0x6e:dyn_ins_outs(false,1);break;
		case 0x6f:dyn_ins_outs(false,decode.big_op ? 4 : 2);break;
		/* Short conditional jumps */
		case 0x70:case 0x71:case 0x72:case 0x73:case 0x74:case 0x75:case 0x76:case 0x77:	
		case 0x78:case 0x79:case 0x7a:case 0x7b:case 0x7c:case 0x7d:case 0x7e:case 0x7f:	
			dyn_branched_exit((BranchTypes)(opcode&0xf),(int8_t)decode_fetchb());	
			goto finish_block;
		/* Group 1 */
		case 0x80:dyn_grp1_eb_ib();break;
		case 0x81:dyn_grp1_ev_ivx(false);break;
		case 0x82:dyn_grp1_eb_ib();break;
		case 0x83:dyn_grp1_ev_ivx(true);break;
		/* TEST Gb,Eb Gv,Ev */
		case 0x84:dyn_dop_gbeb(DOP_TEST);break;
		case 0x85:dyn_dop_gvev(DOP_TEST);break;
		/* XCHG Eb,Gb Ev,Gv */
		case 0x86:dyn_dop_ebgb_xchg();break;
		case 0x87:dyn_dop_evgv_xchg();break;
		/* MOV e,g and g,e */
		case 0x88:dyn_mov_ebgb();break;
		case 0x89:dyn_mov_evgv();break;
		case 0x8a:dyn_mov_gbeb();break;
		case 0x8b:dyn_mov_gvev();break;
		/* MOV ev,seg */
		case 0x8c:dyn_mov_ev_seg();break;
		/* LEA Gv */
		case 0x8d:
			dyn_get_modrm();
			if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;  // Direct register causes #UD exception
			if (decode.big_op) {
				dyn_fill_ea(false,&DynRegs[decode.modrm.reg]);
			} else {
				dyn_fill_ea(false);
				gen_dop_word(DOP_MOV,decode.big_op,&DynRegs[decode.modrm.reg],DREG(EA));
				gen_releasereg(DREG(EA));
			}
			break;
		/* Mov seg,ev */
		case 0x8e:
			dyn_get_modrm();
			// MOV CS and segment registers 6/7 raise #UD
			if (GCC_UNLIKELY((SegNames)decode.modrm.reg==cs || decode.modrm.reg>(unsigned int)gs)) goto illegalopcode;
			dyn_mov_seg_ev();
			break;
		/* POP Ev */
		case 0x8f:dyn_pop_ev();break;
		case 0x90:	//NOP
			break;
		case 0x9b:	//WAIT/FWAIT
			gen_call_function((void *)&FPU_WaitException, "");
			dyn_check_bool_exception_al();
#ifdef CPU_FPU
#ifdef X86_DYNFPU_DH_ENABLED
			if (!dyn_dh_fpu.dh_fpu_enabled)
#endif
				dyn_fpu_post_wait();
#endif
			break;
		//XCHG ax,reg
		case 0x91:case 0x92:case 0x93:case 0x94:case 0x95:case 0x96:case 0x97:	
			gen_dop_word(DOP_XCHG,decode.big_op,DREG(EAX),&DynRegs[opcode&07]);
			break;
		/* CBW/CWDE */
		case 0x98:
			gen_cbw(decode.big_op,DREG(EAX));
			break;
		/* CWD/CDQ */
		case 0x99:
			gen_cwd(decode.big_op,DREG(EAX),DREG(EDX));
			break;
		/* CALL FAR Ip */
		case 0x9a:dyn_call_far_imm();goto finish_block;
		case 0x9c:		//PUSHF
			gen_protectflags();
			gen_releasereg(DREG(ESP));
			dyn_flags_gen_to_host();
			dyn_call_function_pagefault_check((void *)&CPU_PUSHF,"%Rd%Id",DREG(TMPB),decode.big_op);
			dyn_check_bool_exception(DREG(TMPB));
			gen_releasereg(DREG(TMPB));
			break;
		case 0x9d:		//POPF
			gen_releasereg(DREG(ESP));
			gen_releasereg(DREG(FLAGS));
			dyn_call_function_pagefault_check((void *)&CPU_POPF,"%Rd%Id",DREG(TMPB),decode.big_op);
			dyn_check_bool_exception(DREG(TMPB));
			dyn_flags_host_to_gen();
			gen_releasereg(DREG(TMPB));
			dyn_check_trapflag();
			dyn_check_irqrequest();
			break;
		/* MOV AL,direct addresses */
		case 0xa0:
			dyn_ea_note_direct();
			gen_lea(DREG(EA),decode.segprefix ? decode.segprefix : DREG(DS),nullptr,0,
				decode.big_addr ? decode_fetchd() : decode_fetchw());
			dyn_read_byte_release(DREG(EA),DREG(EAX),false);
			break;
		/* MOV AX,direct addresses */
		case 0xa1:
			dyn_ea_note_direct();
			gen_lea(DREG(EA),decode.segprefix ? decode.segprefix : DREG(DS),nullptr,0,
				decode.big_addr ? decode_fetchd() : decode_fetchw());
			dyn_read_word_release(DREG(EA),DREG(EAX),decode.big_op);
			break;
		/* MOV direct address,AL */
		case 0xa2:
			dyn_ea_note_direct();
			if (decode.big_addr) {
				Bitu val;
				if (decode_fetchd_imm(val)) {
					gen_lea_imm_mem(DREG(EA),decode.segprefix ? decode.segprefix : DREG(DS),(void*)val);
				} else {
					gen_lea(DREG(EA),decode.segprefix ? decode.segprefix : DREG(DS),nullptr,0,(Bits)val);
				}
				dyn_write_byte_release(DREG(EA),DREG(EAX),false);
			} else {
				gen_lea(DREG(EA),decode.segprefix ? decode.segprefix : DREG(DS),nullptr,0,decode_fetchw());
				dyn_write_byte_release(DREG(EA),DREG(EAX),false);
			}
			break;
		/* MOV direct addresses,AX */
		case 0xa3:
			dyn_ea_note_direct();
			gen_lea(DREG(EA),decode.segprefix ? decode.segprefix : DREG(DS),nullptr,0,
				decode.big_addr ? decode_fetchd() : decode_fetchw());
			dyn_write_word_release(DREG(EA),DREG(EAX),decode.big_op);
			break;
		/* MOVSB/W/D*/
		case 0xa4:dyn_string(STR_MOVSB);break;
		case 0xa5:dyn_string(decode.big_op ? STR_MOVSD : STR_MOVSW);break;
		/* CMPSB/W/D*/
		case 0xa6:dyn_string(STR_CMPSB);break;
		case 0xa7:dyn_string(decode.big_op ? STR_CMPSD : STR_CMPSW);break;
		/* TEST AL,AX Imm */
		case 0xa8:gen_discardflags();gen_dop_byte_imm(DOP_TEST,DREG(EAX),0,decode_fetchb());break;
		case 0xa9:gen_discardflags();gen_dop_word_imm(DOP_TEST,decode.big_op,DREG(EAX),decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		/* STOSB/W/D*/
		case 0xaa:dyn_string(STR_STOSB);break;
		case 0xab:dyn_string(decode.big_op ? STR_STOSD : STR_STOSW);break;
		/* LODSB/W/D*/
		case 0xac:dyn_string(STR_LODSB);break;
		case 0xad:dyn_string(decode.big_op ? STR_LODSD : STR_LODSW);break;
		/* SCASB/W/D*/
		case 0xae:dyn_string(STR_SCASB);break;
		case 0xaf:dyn_string(decode.big_op ? STR_SCASD : STR_SCASW);break;
		//Mov Byte reg,Imm byte
		case 0xb0:case 0xb1:case 0xb2:case 0xb3:case 0xb4:case 0xb5:case 0xb6:case 0xb7:	
			gen_dop_byte_imm(DOP_MOV,&DynRegs[opcode&3],opcode&4,decode_fetchb());
			break;
		//Mov word reg imm byte,word,
		case 0xb8:case 0xb9:case 0xba:case 0xbb:case 0xbc:case 0xbd:case 0xbe:case 0xbf:	
			if (decode.big_op) {
				dyn_dop_word_imm(DOP_MOV,decode.big_op,&DynRegs[opcode&7]);break;
			} else {
				gen_dop_word_imm(DOP_MOV,decode.big_op,&DynRegs[opcode&7],decode_fetchw());break;
			}
			break;
		//GRP2 Eb/Ev,Ib
		case 0xc0:dyn_grp2_eb(grp2_imm);break;
		case 0xc1:dyn_grp2_ev(grp2_imm);break;
		//RET near Iw / Ret
		case 0xc2:dyn_ret_near(decode_fetchw());goto finish_block;
		case 0xc3:dyn_ret_near(0);goto finish_block;
		//LES
		case 0xc4:
			dyn_get_modrm();
			if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
			dyn_load_seg_off_ea(es);
			break;
		//LDS
		case 0xc5:
			dyn_get_modrm();
			if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
			dyn_load_seg_off_ea(ds);
			break;
		// MOV Eb/Ev,Ib/Iv
		case 0xc6:dyn_mov_ebib();break;
		case 0xc7:dyn_mov_eviv();break;
		//ENTER and LEAVE
		case 0xc8:dyn_enter();break;
		case 0xc9:dyn_leave();break;
		//RET far Iw / Ret
		case 0xca:dyn_ret_far(decode_fetchw());goto finish_block;
		case 0xcb:dyn_ret_far(0);goto finish_block;
		/* Interrupt */
#if !(C_DEBUG)
		case 0xcd:dyn_interrupt(decode_fetchb());goto finish_block;
#endif
		/* IRET */
		case 0xcf:dyn_iret();goto finish_block;

		//GRP2 Eb/Ev,1
		case 0xd0:dyn_grp2_eb(grp2_1);break;
		case 0xd1:dyn_grp2_ev(grp2_1);break;
		//GRP2 Eb/Ev,CL
		case 0xd2:dyn_grp2_eb(grp2_cl);break;
		case 0xd3:dyn_grp2_ev(grp2_cl);break;
		// SALC
		case 0xd6:gen_needflags();gen_protectflags();gen_dop_byte(DOP_SBB,DREG(EAX),0,DREG(EAX),0);break;
		// XLAT
		case 0xd7:dyn_xlat();break;
		//FPU
#ifdef CPU_FPU
		case 0xd8:
			if (!enable_fpu) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc0();
				else {
					dh_fpu_startup();
					dh_fpu_esc0();
				}
			} else
#endif
			{
				dyn_fpu_esc0();
				dyn_fpu_post_instruction();
			}
			break;
		case 0xd9:
			if (!enable_fpu) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc1();
				else {
					dh_fpu_startup();
					dh_fpu_esc1();
				}
			} else
#endif
			{
				dyn_fpu_esc1();
				dyn_fpu_post_instruction();
			}
			dyn_fpu_check_code_changed(1);
			break;
		case 0xda:
			if (!enable_fpu) goto let_normal_core_handle_it;
			if (dyn_fpu_is_p6_instruction(2)) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc2();
				else {
					dh_fpu_startup();
					dh_fpu_esc2();
				}
			} else
#endif
			{
				dyn_fpu_esc2();
				dyn_fpu_post_instruction();
			}
			break;
		case 0xdb:
			if (!enable_fpu) goto let_normal_core_handle_it;
			if (dyn_fpu_is_p6_instruction(3)) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc3();
				else {
					dh_fpu_startup();
					dh_fpu_esc3();
				}
			} else
#endif
			{
				dyn_fpu_esc3();
				dyn_fpu_post_instruction();
			}
			dyn_fpu_check_code_changed(3);
			break;
		case 0xdc:
			if (!enable_fpu) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc4();
				else {
					dh_fpu_startup();
					dh_fpu_esc4();
				}
			} else
#endif
			{
				dyn_fpu_esc4();
				dyn_fpu_post_instruction();
			}
			break;
		case 0xdd:
			if (!enable_fpu) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc5();
				else {
					dh_fpu_startup();
					dh_fpu_esc5();
				}
			} else
#endif
			{
				dyn_fpu_esc5();
				dyn_fpu_post_instruction();
			}
			dyn_fpu_check_code_changed(5);
			break;
		case 0xde:
			if (!enable_fpu) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc6();
				else {
					dh_fpu_startup();
					dh_fpu_esc6();
				}
			} else
#endif
			{
				dyn_fpu_esc6();
				dyn_fpu_post_instruction();
			}
			break;
		case 0xdf:
			if (!enable_fpu) goto let_normal_core_handle_it;
			if (dyn_fpu_is_p6_instruction(7)) goto let_normal_core_handle_it;
			dyn_fpu_pre_instruction();
#ifdef X86_DYNFPU_DH_ENABLED
			if (dyn_dh_fpu.dh_fpu_enabled) {
				if (fpu_used) dh_fpu_esc7();
				else {
					dh_fpu_startup();
					dh_fpu_esc7();
				}
			} else
#endif
			{
				dyn_fpu_esc7();
				dyn_fpu_post_instruction();
			}
			dyn_fpu_check_code_changed(7);
			break;
#endif
		//Loops
		case 0xe0:dyn_loop(LOOP_NE);goto finish_block;
		case 0xe1:dyn_loop(LOOP_E);goto finish_block;
		case 0xe2:dyn_loop(LOOP_NONE);goto finish_block;
		case 0xe3:dyn_loop(LOOP_JCXZ);goto finish_block;
		//IN AL/AX,imm
		case 0xe4:
			dyn_call_function_pagefault_check((void*)&dyn_io_readB,"%Id",decode_fetchb());
			dyn_check_bool_exception_al();
			gen_mov_host(&core_dyn.readdata,DREG(EAX),1);
			dyn_check_nmirequest();
			break;
		case 0xe5:
			if (!decode.big_op) {
				dyn_call_function_pagefault_check((void*)&dyn_io_readW,"%Id",decode_fetchb());
			} else {
				dyn_call_function_pagefault_check((void*)&dyn_io_readD,"%Id",decode_fetchb());
			}
			dyn_check_bool_exception_al();
			gen_mov_host(&core_dyn.readdata,DREG(EAX),decode.big_op?4:2);
			dyn_check_nmirequest();
			break;
		//OUT imm,AL
		case 0xe6:
			dyn_call_function_pagefault_check((void*)&dyn_io_writeB,"%Id%Dl",decode_fetchb(),DREG(EAX));
			dyn_check_bool_exception_al();
			dyn_check_nmirequest();
			break;
		case 0xe7:
			if (!decode.big_op) {
				dyn_call_function_pagefault_check((void*)&dyn_io_writeW,"%Id%Dw",decode_fetchb(),DREG(EAX));
			} else {
				dyn_call_function_pagefault_check((void*)&dyn_io_writeD,"%Id%Dd",decode_fetchb(),DREG(EAX));
			}
			dyn_check_bool_exception_al();
			dyn_check_nmirequest();
			break;
		case 0xe8:		/* CALL Ivx */
			dyn_call_near_imm();
			goto finish_block;
		case 0xe9:		/* Jmp Ivx */
			dyn_exit_link(decode.big_op ? (int32_t)decode_fetchd() : (int16_t)decode_fetchw());
			goto finish_block;
		case 0xea:		/* JMP FAR Ip */
			dyn_jmp_far_imm();
			goto finish_block;
			/* Jmp Ibx */
		case 0xeb:dyn_exit_link((int8_t)decode_fetchb());goto finish_block;
		/* IN AL/AX,DX*/
		case 0xec:
			dyn_save_vmware_relevant_regs();
			dyn_call_function_pagefault_check((void*)&dyn_io_readB,"%Dw",DREG(EDX));
			dyn_check_bool_exception_al();
			gen_mov_host(&core_dyn.readdata,DREG(EAX),1);
			dyn_check_nmirequest();
			break;
		case 0xed:
			dyn_save_vmware_relevant_regs();
			if (!decode.big_op) {
				dyn_call_function_pagefault_check((void*)&dyn_io_readW,"%Dw",DREG(EDX));
			} else {
				dyn_call_function_pagefault_check((void*)&dyn_io_readD,"%Dw",DREG(EDX));
			}
			dyn_check_bool_exception_al();
			gen_mov_host(&core_dyn.readdata,DREG(EAX),decode.big_op?4:2);
			dyn_check_nmirequest();
			break;
		/* OUT DX,AL/AX */
		case 0xee:
			dyn_call_function_pagefault_check((void*)&dyn_io_writeB,"%Dw%Dl",DREG(EDX),DREG(EAX));
			dyn_check_bool_exception_al();
			dyn_check_nmirequest();
			break;
		case 0xef:
			if (!decode.big_op) {
				dyn_call_function_pagefault_check((void*)&dyn_io_writeW,"%Dw%Dw",DREG(EDX),DREG(EAX));
			} else {
				dyn_call_function_pagefault_check((void*)&dyn_io_writeD,"%Dw%Dd",DREG(EDX),DREG(EAX));
			}
			dyn_check_bool_exception_al();
			dyn_check_nmirequest();
			break;
		case 0xf0:		//LOCK
			// the look-ahead must not fault, it would leave a half translated block behind:
			// near the end of the page the normal core runs the instruction
			if (decode.page.index >= 4096-16) goto illegalopcode;
			if (CPU_ArchitectureType >= CPU_ARCHTYPE_80186 &&
				!CPU_LockPrefixValid(decode.code, LockPrefixRead))
				goto illegalopcode;
			goto restart_prefix;
		case 0xf2:		//REPNE/NZ
			decode.rep=REP_NZ;
			goto restart_prefix;
		case 0xf3:		//REPE/Z
			decode.rep=REP_Z;
			goto restart_prefix;
		/* Change carry flag */
		case 0xf5:		//CMC
		case 0xf8:		//CLC
		case 0xf9:		//STC
			gen_needflags();
			cache_addb((uint8_t)opcode);break;
		/* GRP 3 Eb/EV */
		case 0xf6:dyn_grp3_eb();break;
		case 0xf7:dyn_grp3_ev();break;
		/* Change interrupt flag */
		case 0xfa:		//CLI
			gen_releasereg(DREG(FLAGS));
			gen_call_function((void *)&CPU_CLI,"%Rd",DREG(TMPB));
			dyn_check_bool_exception(DREG(TMPB));
			gen_releasereg(DREG(TMPB));
			break;
		case 0xfb:		//STI
			/* The interrupts it enables wait until after the next instruction, which Windows XP
			 * depends on. Interrupts are only raised outside of translated code, so the next
			 * instruction must follow in this block, without the checks that end a block before
			 * it. The normal core runs both if that could go wrong: no room for it (the reserve
			 * is far more than any opcode takes), it may reach into the next page, or a run of STI. */
			if (sti_shadow || decode.page.index+16 > 4096 || used_save_info+32 > 512 ||
				(Bitu)(cache.pos-decode.block->cache.start)+1024+(used_save_info+16)*dyn_stub_bytes_max>decode.block->cache.size)
				goto illegalopcode2; // the normal core runs two instructions
			gen_releasereg(DREG(FLAGS));
			gen_call_function((void *)&CPU_STI,"%Rd",DREG(TMPB));
			dyn_check_bool_exception(DREG(TMPB));
			gen_releasereg(DREG(TMPB));
			dyn_check_sti_irq();
			sti_shadow=true;
			if (!max_opcodes) max_opcodes=1;
			continue;
		case 0xfc:		//CLD
			gen_protectflags();
			gen_dop_word_imm(DOP_AND,true,DREG(FLAGS),~FLAG_DF);
			gen_save_host_direct(&cpu.direction,1);
			break;
		case 0xfd:		//STD
			gen_protectflags();
			gen_dop_word_imm(DOP_OR,true,DREG(FLAGS),FLAG_DF);
			gen_save_host_direct(&cpu.direction,-1);
			break;
		/* GRP 4 Eb and callback's */
		case 0xfe:
            dyn_get_modrm();
			switch (decode.modrm.reg) {
			case 0x0://INC Eb
			case 0x1://DEC Eb
				if (decode.modrm.mod<3) {
					dyn_fill_ea();dyn_read_byte(DREG(EA),DREG(TMPB),false);
					gen_needcarry();
					gen_sop_byte(decode.modrm.reg==0 ? SOP_INC : SOP_DEC,DREG(TMPB),0);
					dyn_write_byte_release(DREG(EA),DREG(TMPB),false);
					gen_releasereg(DREG(TMPB));
				} else {
					gen_needcarry();
					gen_sop_byte(decode.modrm.reg==0 ? SOP_INC : SOP_DEC,
						&DynRegs[decode.modrm.rm&3],decode.modrm.rm&4);
				}
				break;
			case 0x7:		//CALLBACK Iw
				gen_save_host_direct(&core_dyn.callback,decode_fetchw());
				dyn_set_eip_end();
				dyn_reduce_cycles();
				dyn_save_critical_regs();
				gen_return(BR_CallBack);
				dyn_closeblock();
				goto finish_block;
			default:		// undefined: #UD
				goto illegalopcode;
			}
			break;

		case 0xff: 
			{
            dyn_get_modrm();DynReg * src;
			if (decode.modrm.mod<3) {
				dyn_fill_ea();
				dyn_read_word(DREG(EA),DREG(TMPW),decode.big_op);
				src=DREG(TMPW);
			} else src=&DynRegs[decode.modrm.rm];
			switch (decode.modrm.reg) {
			case 0x0://INC Ev
			case 0x1://DEC Ev
				gen_needcarry();
				gen_sop_word(decode.modrm.reg==0 ? SOP_INC : SOP_DEC,decode.big_op,src);
				if (decode.modrm.mod<3){
					dyn_write_word_release(DREG(EA),DREG(TMPW),decode.big_op);
					gen_releasereg(DREG(TMPW));
				}
				break;
			case 0x2:	/* CALL Ev */
				gen_lea(DREG(TMPB),DREG(EIP),nullptr,0,decode.code-decode.code_start);
				dyn_push(DREG(TMPB));
				gen_releasereg(DREG(TMPB));
				gen_dop_word(DOP_MOV,decode.big_op,DREG(EIP),src);
				goto core_close_block;
			case 0x4:	/* JMP Ev */
				gen_dop_word(DOP_MOV,decode.big_op,DREG(EIP),src);
				goto core_close_block;
			case 0x3:	/* CALL Ep */
			case 0x5:	/* JMP Ep */
				gen_protectflags();
				dyn_flags_gen_to_host();
				gen_lea(DREG(EA),DREG(EA),nullptr,0,decode.big_op ? 4: 2);
				dyn_read_word(DREG(EA),DREG(EA),false);
				dyn_set_eip_last_end(DREG(TMPB));
				dyn_save_critical_regs();
				if (decode.big_op) {
					dyn_call_function_pagefault_check(
						decode.modrm.reg == 3 ? (void*)&CPU_CALL : (void*)&CPU_JMP,
						"%Id%Drw%Drd%Drd",
						decode.big_op,DREG(EA),DREG(TMPW),DREG(TMPB));
				} else {
					dyn_call_function_pagefault_check(
						decode.modrm.reg == 3 ? (void*)&CPU_CALL : (void*)&CPU_JMP,
						"%Id%Drw%Drw%Drd",
						decode.big_op,DREG(EA),DREG(TMPW),DREG(TMPB));
				}
				dyn_flags_host_to_gen();
				goto core_close_block;
			case 0x6:		/* PUSH Ev */
				gen_releasereg(DREG(EA));
				dyn_push(src);
				gen_releasereg(DREG(TMPW));
				break;
			default:
				LOG(LOG_CPU,LOG_ERROR)("CPU:GRP5:Illegal opcode 0xff");
				goto illegalopcode;
			}}
			break;
		let_normal_core_handle_it:
		default:
#if DYN_LOG
//			LOG_MSG("Dynamic unhandled opcode %X",opcode);
#endif
			goto illegalopcode;
		}
		sti_shadow=false;
	}
	// link to next block because the maximum number of opcodes has been reached
	dyn_set_eip_end();
	dyn_reduce_cycles();
	dyn_save_critical_regs();
	dyn_jmp_link(0,decode.code);
	dyn_closeblock();
	goto finish_block;
core_close_block:
	dyn_reduce_cycles();
	dyn_save_critical_regs();
	gen_dispatch_return();
	dyn_closeblock();
	goto finish_block;
illegalopcode:
	dyn_set_eip_last();
	dyn_reduce_cycles();
	dyn_save_critical_regs();
	gen_return(BR_Opcode);
	dyn_closeblock();
	goto finish_block;
illegalopcode2:
	dyn_set_eip_last();
	dyn_reduce_cycles();
	dyn_save_critical_regs();
	gen_return(BR_Opcode2);
	dyn_closeblock();
	goto finish_block;
finish_block:
	/* Setup the correct end-address */
	decode.active_block->page.end=(uint16_t)--decode.page.index;
//	LOG_MSG("Created block size %d start %d end %d",decode.block->cache.size,decode.block->page.start,decode.block->page.end);
	cache_remap_rx();
	return decode.block;
}
