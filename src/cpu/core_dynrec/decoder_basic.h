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



/*
	This file provides some definitions and basic level functions
	that use code generating functions from risc_?.h
	Important is the function call generation including parameter
	loading, the effective address calculation and the memory
	access functions.
*/


// instructions that use one operand
enum SingleOps {
	SOP_INC,SOP_DEC,
	SOP_NOT,SOP_NEG
};

// instructions that use two operand
enum DualOps {
	DOP_ADD,DOP_ADC,
	DOP_SUB,DOP_SBB,
	DOP_CMP,DOP_XOR,
	DOP_AND,DOP_OR,
	DOP_TEST,
	DOP_MOV,
	DOP_XCHG
};

// shift and rotate functions
enum ShiftOps {
	SHIFT_ROL,SHIFT_ROR,
	SHIFT_RCL,SHIFT_RCR,
	SHIFT_SHL,SHIFT_SHR,
	SHIFT_SAL,SHIFT_SAR
};

// branch conditions
enum BranchTypes {
	BR_O,BR_NO,BR_B,BR_NB,
	BR_Z,BR_NZ,BR_BE,BR_NBE,
	BR_S,BR_NS,BR_P,BR_NP,
	BR_L,BR_NL,BR_LE,BR_NLE
};

// string instructions
enum StringOps {
	STR_OUTSB=0,STR_OUTSW,STR_OUTSD,
	STR_INSB=4,STR_INSW,STR_INSD,
	STR_MOVSB=8,STR_MOVSW,STR_MOVSD,
	STR_LODSB=12,STR_LODSW,STR_LODSD,
	STR_STOSB=16,STR_STOSW,STR_STOSD,
	STR_SCASB=20,STR_SCASW,STR_SCASD,
	STR_CMPSB=24,STR_CMPSW,STR_CMPSD
};

// repeat prefix type (for string operations)
enum REP_Type {
	REP_NONE=0,REP_NZ,REP_Z
};

// loop type
enum LoopTypes {
	LOOP_NONE,LOOP_NE,LOOP_E,LOOP_JCXZ
};

// rotate operand type
enum grp2_types {
	grp2_1,grp2_imm,grp2_cl
};

// opcode mapping for group1 instructions
static DualOps grp1_table[8]={
	DOP_ADD,DOP_OR,DOP_ADC,DOP_SBB,DOP_AND,DOP_SUB,DOP_XOR,DOP_CMP
};


// decoding information used during translation of a code block
static struct DynDecodeDynRec {
	PhysPt code;			// pointer to next byte in the instruction stream
	PhysPt code_start;		// pointer to the start of the current code block
	PhysPt op_start;		// pointer to the start of the current instruction
	bool big_op;			// operand modifier
	bool big_addr;			// address modifier
	REP_Type rep;			// current repeat prefix
	Bitu cycles;			// number cycles used by currently translated code
	bool seg_prefix_used;	// segment overridden
	uint8_t seg_prefix;		// segment prefix (if seg_prefix_used==true)
	uint8_t ea_seg;			// segment of the memory operand in FC_ADDR (DRC_EA_SEG_NONE: no limit check)
	struct {
		uint32_t insn;		// fpu_last.insn after the last x87 instruction, 0: none in this block
		bool ip;			// this block has stored the CS:EIP of fpu_last
		uint8_t seg;		// the segment in fpu_last.ds and ds_base (DRC_EA_SEG_NONE: not stored by this block)
	} fpu_last,insn_fpu_last;	// now, and before the current instruction (see dyn_pf_drop_insn)

	// block that contains the first instruction translated
	CacheBlockDynRec * block;
	// block that contains the current byte of the instruction stream
	CacheBlockDynRec * active_block;

	// the active page (containing the current byte of the instruction stream)
	struct {
		CodePageHandlerDynRec * code;
		Bitu index;		// index to the current byte of the instruction stream
		uint8_t * wmap;	// write map that indicates code presence for every byte of this page
		uint8_t * invmap;	// invalidation map
		Bitu first;		// page number 
	} page;

	// modrm state of the current instruction (if used)
	struct {
//		Bitu val;
		Bitu mod;
		uint8_t rm;
		Bitu reg;
	} modrm;

	// guest page fault handling (see dyn_pf_safe_call)
	bool pf_safe;			// translate helper calls that can fault through dyn_pf_safe_call
	Bitu pf_restore;		// DRC_PFR_* state to restore if the current instruction faults
	bool pf_eip_set;		// the code of the current instruction has set reg_eip to its start
	uint8_t * insn_cache_pos;	// where the code of the current instruction starts (see dyn_pf_drop_insn)
	Bitu insn_save_info;		// and its first entry in save_info_dynrec
	bool pf_abort;			// the instruction stream ran into a page that can't be used as code

	uint8_t media_ready;		// MEDIA_READY_*: checks that an instruction before in this block has passed
} decode;

#define MEDIA_READY_SSE	1u	// SSE instructions can run: CR0.EM, CR0.TS, CR4.OSFXSR
#define MEDIA_READY_MMX	2u	// the x87 registers are in MMX state, CR0.EM and CR0.TS are clear


static bool MakeCodePage(Bitu lin_addr,CodePageHandlerDynRec * &cph) {
	uint8_t rdval;
	//Ensure page contains memory:
	if (GCC_UNLIKELY(PAGING_CheckFetch((LinearPt)lin_addr,true))) return true;
	if (GCC_UNLIKELY(mem_readb_checked((PhysPt)lin_addr,&rdval))) return true;

	PageHandler * handler=get_tlb_readhandler((PhysPt)lin_addr);
	if (handler->flags & PFLAG_HASCODE) {
		// this is a codepage handler, and the one that we're looking for
		cph=(CodePageHandlerDynRec *)handler;
		return false;
	}
	if (handler->flags & PFLAG_NOCODE) {
		if (false) { // PAGING_ForcePageInit(lin_addr)) {
			handler=get_tlb_readhandler((PhysPt)lin_addr);
			if (handler->flags & PFLAG_HASCODE) {
				cph=(CodePageHandlerDynRec *)handler;
				return false;
			}
		}
		if (handler->flags & PFLAG_NOCODE) {
			LOG_MSG("DYNREC:Can't run code in this page");
			cph=nullptr;
			return false;
		}
	} 
	const PageNum lin_page = PageNum(lin_addr >> 12u);
	PageNum phys_page = lin_page;
	// find the physical page that the linear page is mapped to
	if (!PAGING_MakePhysPage(phys_page)) {
		LOG_MSG("DYNREC:Can't find physpage");
		cph=nullptr;
		return false;
	}
	// find a free CodePage
	if (!cache.free_pages && cache.pages_made<CACHE_PAGES*cache_factor) {
		cache.free_pages=new CodePageHandlerDynRec();
		cache.free_pages->next=nullptr;
		cache.pages_made++;
	}
	if (!cache.free_pages) {
		if (cache.used_pages!=decode.page.code) cache.used_pages->ClearRelease();
		else {
			// try another page to avoid clearing our source-crosspage
			if ((cache.used_pages->next) && (cache.used_pages->next!=decode.page.code))
				cache.used_pages->next->ClearRelease();
			else {
				LOG_MSG("DYNREC:Invalid cache links");
				cache.used_pages->ClearRelease();
			}
		}
	}
	CodePageHandlerDynRec * cpagehandler=cache.free_pages;
    if (cache.free_pages != NULL) {
        cache.free_pages = cache.free_pages->next;
        // adjust previous and next page pointer
        cpagehandler->prev = cache.last_page;
        cpagehandler->next = nullptr;
        if (cache.last_page) cache.last_page->next = cpagehandler;
        cache.last_page = cpagehandler;
        if (!cache.used_pages) cache.used_pages = cpagehandler;
    }
    else {
        E_Exit("NULL cache.free_pages in MakeCodePage");
    }

	// initialize the code page handler and add the handler to the memory page
	cpagehandler->SetupAt(phys_page,handler);
	MEM_SetPageHandler(phys_page,1,cpagehandler);
	PAGING_UnlinkPages(lin_page,1);
	cph=cpagehandler;
	return false;
}

static void decode_advancepage(void) {
	if (GCC_UNLIKELY(decode.pf_abort)) return;
	if (decode.pf_safe) {
		// The instruction stream continues on the next page. Check that it
		// can be used as code without raising a guest page fault in the middle
		// of translating: MakeCodePage only probes with a checked read. If it
		// can't be used, the instruction is dropped from the block (see
		// CreateCacheBlock) and run by the normal core, which raises the fault
		// properly. The probe must not leave guest-visible state behind.
		const auto saved_cr2=paging.cr2;
		const auto saved_which=cpu.exception.which;
		const auto saved_error=cpu.exception.error;
		CodePageHandlerDynRec * next_page=nullptr;
		const bool unusable=MakeCodePage((decode.page.first+1) << 12,next_page) || !next_page;
		paging.cr2=saved_cr2;
		cpu.exception.which=saved_which;
		cpu.exception.error=saved_error;
		if (unusable) {
			decode.pf_abort=true;
			return;
		}
		decode.active_block->page.end=4095;
		decode.page.first++;
		decode.page.code=next_page;
	} else {
	// Advance to the next page
	decode.active_block->page.end=4095;
	// trigger possible page fault here
	decode.page.first++;
	Bitu faddr=decode.page.first << 12;
	PAGING_FetchNX((LinearPt)faddr,1);
	mem_readb((PhysPt)faddr);
	MakeCodePage(faddr,decode.page.code);
	}
	CacheBlockDynRec * newblock=cache_getblock();
	decode.active_block->crossblock=newblock;
	newblock->crossblock=decode.active_block;
	decode.active_block=newblock;
	decode.active_block->page.start=0;
	decode.page.code->AddCrossBlock(decode.active_block);
	decode.page.wmap=decode.page.code->write_map;
	decode.page.invmap=decode.page.code->invalidation_map;
	decode.page.index=0;
}

// fetch the next byte of the instruction stream
static uint8_t decode_fetchb(void) {
	if (GCC_UNLIKELY(decode.page.index>=4096)) {
		decode_advancepage();
	}
	if (GCC_UNLIKELY(decode.pf_abort)) return 0;	// translation of the instruction is being dropped
	decode.page.wmap[decode.page.index]+=0x01;
	decode.page.index++;
	decode.code+=1;
	return mem_readb(decode.code-1);
}
// fetch the next word of the instruction stream
static uint16_t decode_fetchw(void) {
	if (GCC_UNLIKELY(decode.pf_abort)) return 0;	// translation of the instruction is being dropped
	if (GCC_UNLIKELY(decode.page.index>=4095)) {
   		uint16_t val=decode_fetchb();
		val|=decode_fetchb() << 8;
		return val;
	}
	*(uint16_t *)&decode.page.wmap[decode.page.index]+=0x0101;
	decode.code+=2;decode.page.index+=2;
	return mem_readw(decode.code-2);
}
// fetch the next dword of the instruction stream
static uint32_t decode_fetchd(void) {
	if (GCC_UNLIKELY(decode.pf_abort)) return 0;	// translation of the instruction is being dropped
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
}

#define START_WMMEM 64

// adjust writemap mask to care for map holes due to special
// codefetch functions
static void INLINE decode_increase_wmapmask(Bitu size) {
	Bitu mapidx;
	CacheBlockDynRec* activecb=decode.active_block; 
	if (GCC_UNLIKELY(!activecb->cache.wmapmask)) {
		// no mask memory yet allocated, start with a small buffer
		activecb->cache.wmapmask=(uint8_t*)malloc(START_WMMEM);
        if (activecb->cache.wmapmask != NULL)
            memset(activecb->cache.wmapmask, 0, START_WMMEM);
        else
            E_Exit("Memory allocation failed in decode_increase_wmapmask");
		activecb->cache.maskstart=(uint16_t)decode.page.index;	// start of buffer is current code position
		activecb->cache.masklen=START_WMMEM;
		mapidx=0;
	} else {
		mapidx=decode.page.index-activecb->cache.maskstart;
		if (GCC_UNLIKELY(mapidx+size>=activecb->cache.masklen)) {
			// mask buffer too small, increase
			Bitu newmasklen=activecb->cache.masklen*(Bitu)4;
			if (newmasklen<mapidx+size) newmasklen=((mapidx+size)&~3)*2;
			uint8_t* tempmem=(uint8_t*)malloc(newmasklen);
            if (tempmem != NULL) {
                memset(tempmem, 0, newmasklen);
                memcpy(tempmem, activecb->cache.wmapmask, activecb->cache.masklen);
                free(activecb->cache.wmapmask);
                activecb->cache.wmapmask = tempmem;
                activecb->cache.masklen = (uint16_t)newmasklen;
            }
            else
                E_Exit("Memory allocation failed in decode_increase_wmapmask");
        }
    }
    // update mask entries
    if (activecb->cache.wmapmask != NULL) {
        switch (size) {
        case 1: activecb->cache.wmapmask[mapidx] += 0x01; break;
        case 2: (*(uint16_t*)& activecb->cache.wmapmask[mapidx]) += 0x0101; break;
        case 4: (*(uint32_t*)& activecb->cache.wmapmask[mapidx]) += 0x01010101; break;
        }
    }
}

// fetch a byte, val points to the code location if possible,
// otherwise val contains the current value read from the position
static bool decode_fetchb_imm(Bitu & val) {
	if (GCC_UNLIKELY(decode.page.index>=4096)) {
		decode_advancepage();
	}
	if (GCC_UNLIKELY(decode.pf_abort)) {	// translation of the instruction is being dropped
		val=0;
		return false;
	}
	// see if position is directly accessible
	if (decode.page.invmap != NULL) {
		if (decode.page.invmap[decode.page.index] == 0) {
			// position not yet modified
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
	// first time decoding or not directly accessible, just fetch the value
	val=(uint32_t)decode_fetchb();
	return false;
}

// fetch a word, val points to the code location if possible,
// otherwise val contains the current value read from the position
static bool decode_fetchw_imm(Bitu & val) {
	if (GCC_UNLIKELY(decode.pf_abort)) {	// translation of the instruction is being dropped
		val=0;
		return false;
	}
	if (decode.page.index<4095) {
		if (decode.page.invmap != NULL) {
			if ((decode.page.invmap[decode.page.index] == 0) &&
				(decode.page.invmap[decode.page.index + 1] == 0)) {
				// position not yet modified
				val=decode_fetchw();
				return false;
			}

			HostPt tlb_addr=get_tlb_read(decode.code);
			// see if position is directly accessible
			if (tlb_addr) {
				val=(Bitu)(tlb_addr+decode.code);
				decode_increase_wmapmask(2);
				decode.code+=2;
				decode.page.index+=2;
				return true;
			}
		}
	}
	// first time decoding or not directly accessible, just fetch the value
	val=decode_fetchw();
	return false;
}

// fetch a dword, val points to the code location if possible,
// otherwise val contains the current value read from the position
static bool decode_fetchd_imm(Bitu & val) {
	if (GCC_UNLIKELY(decode.pf_abort)) {	// translation of the instruction is being dropped
		val=0;
		return false;
	}
	if (decode.page.index<4093) {
		if (decode.page.invmap != NULL) {
			if ((decode.page.invmap[decode.page.index] == 0) &&
				(decode.page.invmap[decode.page.index + 1] == 0) &&
				(decode.page.invmap[decode.page.index + 2] == 0) &&
				(decode.page.invmap[decode.page.index + 3] == 0)) {
				// position not yet modified
				val=decode_fetchd();
				return false;
			}

			HostPt tlb_addr=get_tlb_read(decode.code);
			// see if position is directly accessible
			if (tlb_addr) {
				val=(Bitu)(tlb_addr+decode.code);
				decode_increase_wmapmask(4);
				decode.code+=4;
				decode.page.index+=4;
				return true;
			}
		}
	}
	// first time decoding or not directly accessible, just fetch the value
	val=decode_fetchd();
	return false;
}


// modrm decoding helper
static void INLINE dyn_get_modrm(void) {
	Bitu val=decode_fetchb();
	decode.modrm.mod=(val >> 6) & 3;
	decode.modrm.reg=(val >> 3) & 7;
	decode.modrm.rm=(val & 7);
}


#ifdef DRC_USE_SEGS_ADDR

#define MOV_SEG_VAL_TO_HOST_REG(host_reg, seg_index) gen_mov_seg16_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_SEG_VAL(seg_index)) - (DRC_PTR_SIZE_IM)(&Segs))

#define MOV_SEG_PHYS_TO_HOST_REG(host_reg, seg_index) gen_mov_seg32_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_SEG_PHYS(seg_index)) - (DRC_PTR_SIZE_IM)(&Segs))
#define ADD_SEG_PHYS_TO_HOST_REG(host_reg, seg_index) gen_add_seg32_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_SEG_PHYS(seg_index)) - (DRC_PTR_SIZE_IM)(&Segs))

#else

#define MOV_SEG_VAL_TO_HOST_REG(host_reg, seg_index) gen_mov_word_to_reg(host_reg,DRCD_SEG_VAL(seg_index),false)

#define MOV_SEG_PHYS_TO_HOST_REG(host_reg, seg_index) gen_mov_word_to_reg(host_reg,DRCD_SEG_PHYS(seg_index),true)
#define ADD_SEG_PHYS_TO_HOST_REG(host_reg, seg_index) gen_add(host_reg,DRCD_SEG_PHYS(seg_index))

#endif


#ifdef DRC_USE_REGS_ADDR

#define MOV_REG_VAL_TO_HOST_REG(host_reg, reg_index) gen_mov_regval32_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_VAL(reg_index)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define ADD_REG_VAL_TO_HOST_REG(host_reg, reg_index) gen_add_regval32_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_VAL(reg_index)) - (DRC_PTR_SIZE_IM)(&cpu_regs))

#define MOV_REG_WORD16_TO_HOST_REG(host_reg, reg_index) gen_mov_regval16_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_WORD(reg_index,false)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define MOV_REG_WORD32_TO_HOST_REG(host_reg, reg_index) gen_mov_regval32_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_WORD(reg_index,true)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define MOV_REG_WORD_TO_HOST_REG(host_reg, reg_index, dword) gen_mov_regword_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_WORD(reg_index,dword)) - (DRC_PTR_SIZE_IM)(&cpu_regs), dword)

#define MOV_REG_WORD16_FROM_HOST_REG(host_reg, reg_index) gen_mov_regval16_from_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_WORD(reg_index,false)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define MOV_REG_WORD32_FROM_HOST_REG(host_reg, reg_index) gen_mov_regval32_from_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_WORD(reg_index,true)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define MOV_REG_WORD_FROM_HOST_REG(host_reg, reg_index, dword) gen_mov_regword_from_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_WORD(reg_index,dword)) - (DRC_PTR_SIZE_IM)(&cpu_regs), dword)

#define MOV_REG_BYTE_TO_HOST_REG_LOW(host_reg, reg_index, high_byte) gen_mov_regbyte_to_reg_low(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_BYTE(reg_index,high_byte)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(host_reg, reg_index, high_byte) gen_mov_regbyte_to_reg_low_canuseword(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_BYTE(reg_index,high_byte)) - (DRC_PTR_SIZE_IM)(&cpu_regs))
#define MOV_REG_BYTE_FROM_HOST_REG_LOW(host_reg, reg_index, high_byte) gen_mov_regbyte_from_reg_low(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_BYTE(reg_index,high_byte)) - (DRC_PTR_SIZE_IM)(&cpu_regs))

#define MOV_FLAGS_TO_HOST_REG(host_reg) gen_mov_regval32_to_reg(host_reg,(DRC_PTR_SIZE_IM)(DRCD_REG_FLAGS) - (DRC_PTR_SIZE_IM)(&cpu_regs))

#else

#define MOV_REG_VAL_TO_HOST_REG(host_reg, reg_index) gen_mov_word_to_reg(host_reg,DRCD_REG_VAL(reg_index),true)
#define ADD_REG_VAL_TO_HOST_REG(host_reg, reg_index) gen_add(host_reg,DRCD_REG_VAL(reg_index))

#define MOV_REG_WORD16_TO_HOST_REG(host_reg, reg_index) gen_mov_word_to_reg(host_reg,DRCD_REG_WORD(reg_index,false),false)
#define MOV_REG_WORD32_TO_HOST_REG(host_reg, reg_index) gen_mov_word_to_reg(host_reg,DRCD_REG_WORD(reg_index,true),true)
#define MOV_REG_WORD_TO_HOST_REG(host_reg, reg_index, dword) gen_mov_word_to_reg(host_reg,DRCD_REG_WORD(reg_index,dword),dword)

#define MOV_REG_WORD16_FROM_HOST_REG(host_reg, reg_index) gen_mov_word_from_reg(host_reg,DRCD_REG_WORD(reg_index,false),false)
#define MOV_REG_WORD32_FROM_HOST_REG(host_reg, reg_index) gen_mov_word_from_reg(host_reg,DRCD_REG_WORD(reg_index,true),true)
#define MOV_REG_WORD_FROM_HOST_REG(host_reg, reg_index, dword) gen_mov_word_from_reg(host_reg,DRCD_REG_WORD(reg_index,dword),dword)

#define MOV_REG_BYTE_TO_HOST_REG_LOW(host_reg, reg_index, high_byte) gen_mov_byte_to_reg_low(host_reg,DRCD_REG_BYTE(reg_index,high_byte))
#define MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(host_reg, reg_index, high_byte) gen_mov_byte_to_reg_low_canuseword(host_reg,DRCD_REG_BYTE(reg_index,high_byte))
#define MOV_REG_BYTE_FROM_HOST_REG_LOW(host_reg, reg_index, high_byte) gen_mov_byte_from_reg_low(host_reg,DRCD_REG_BYTE(reg_index,high_byte))

#define MOV_FLAGS_TO_HOST_REG(host_reg) gen_mov_word_to_reg(host_reg,DRCD_REG_FLAGS,true)

#endif


#define DYN_LEA_MEM_MEM(ea_reg, op1, op2, scale, imm) dyn_lea_mem_mem(ea_reg,op1,op2,scale,imm)

#if defined(DRC_USE_REGS_ADDR) && defined(DRC_USE_SEGS_ADDR)

#define DYN_LEA_SEG_PHYS_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_segphys_regval(ea_reg,op1_index,op2_index,scale,imm)
#define DYN_LEA_REG_VAL_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_regval_regval(ea_reg,op1_index,op2_index,scale,imm)
#define DYN_LEA_MEM_REG_VAL(ea_reg, op1, op2_index, scale, imm) dyn_lea_mem_regval(ea_reg,op1,op2_index,scale,imm)

#elif defined(DRC_USE_REGS_ADDR)

#define DYN_LEA_SEG_PHYS_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_mem_regval(ea_reg,DRCD_SEG_PHYS(op1_index),op2_index,scale,imm)
#define DYN_LEA_REG_VAL_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_regval_regval(ea_reg,op1_index,op2_index,scale,imm)
#define DYN_LEA_MEM_REG_VAL(ea_reg, op1, op2_index, scale, imm) dyn_lea_mem_regval(ea_reg,op1,op2_index,scale,imm)

#elif defined(DRC_USE_SEGS_ADDR)

#define DYN_LEA_SEG_PHYS_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_segphys_mem(ea_reg,op1_index,DRCD_REG_VAL(op2_index),scale,imm)
#define DYN_LEA_REG_VAL_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_mem_mem(ea_reg,DRCD_REG_VAL(op1_index),DRCD_REG_VAL(op2_index),scale,imm)
#define DYN_LEA_MEM_REG_VAL(ea_reg, op1, op2_index, scale, imm) dyn_lea_mem_mem(ea_reg,op1,DRCD_REG_VAL(op2_index),scale,imm)

#else

#define DYN_LEA_SEG_PHYS_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_mem_mem(ea_reg,DRCD_SEG_PHYS(op1_index),DRCD_REG_VAL(op2_index),scale,imm)
#define DYN_LEA_REG_VAL_REG_VAL(ea_reg, op1_index, op2_index, scale, imm) dyn_lea_mem_mem(ea_reg,DRCD_REG_VAL(op1_index),DRCD_REG_VAL(op2_index),scale,imm)
#define DYN_LEA_MEM_REG_VAL(ea_reg, op1, op2_index, scale, imm) dyn_lea_mem_mem(ea_reg,op1,DRCD_REG_VAL(op2_index),scale,imm)

#endif



// store fpu_last.insn (dyn_fpu_last_instruction), on every way out of the block
static void dyn_fpu_last_flush(void) {
	if (decode.fpu_last.insn) gen_mov_direct_dword(&fpu_last.insn,decode.fpu_last.insn);
}

// adjust CPU_Cycles value
static void dyn_reduce_cycles(void) {
	dyn_fpu_last_flush();
	if (!decode.cycles) decode.cycles++;
	gen_sub_direct_word(&CPU_Cycles,(uint32_t)decode.cycles,true);
}


// set reg to the start of the next instruction
// set reg_eip to the start of the current instruction
static INLINE void dyn_set_eip_last_end(HostReg reg) {
	gen_mov_word_to_reg(reg,&reg_eip,true);
	gen_add_imm(reg,(uint32_t)(decode.code-decode.code_start));
	gen_add_direct_word(&reg_eip,decode.op_start-decode.code_start,cpu.code.big);
	decode.pf_eip_set=true;
}

// set reg_eip to the start of the current instruction
static INLINE void dyn_set_eip_last(void) {
	gen_add_direct_word(&reg_eip,decode.op_start-decode.code_start,cpu.code.big);
}

// set reg_eip to the start of the next instruction
static INLINE void dyn_set_eip_end(void) {
	gen_add_direct_word(&reg_eip,decode.code-decode.code_start,cpu.code.big);
}

// set reg_eip to the start of the next instruction plus an offset (imm)
static INLINE void dyn_set_eip_end(HostReg reg,uint32_t imm=0) {
	gen_mov_word_to_reg(reg,&reg_eip,true); //get_extend_word will mask off the upper bits
	//gen_mov_word_to_reg(reg,&reg_eip,decode.big_op);
	gen_add_imm(reg,(uint32_t)(decode.code-decode.code_start+imm));
	if (!decode.big_op) gen_extend_word(false,reg);
}



// the following functions generate function calls
// parameters are loaded by generating code using gen_load_param_ which
// is architecture dependent
// R=host register; I=32bit immediate value; A=address value; m=memory

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_R(const T func,Bitu op) {
    gen_load_param_reg(op,0);
    return gen_call_function_setup(func, 1);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_R3(const T func,Bitu op) {
    gen_load_param_reg(op,2);
    return gen_call_function_setup(func, 3, true);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_RI(const T func,Bitu op1,Bitu op2) {
    gen_load_param_imm(op2,1);
    gen_load_param_reg(op1,0);
    return gen_call_function_setup(func, 2);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_RA(const T func,Bitu op1,DRC_PTR_SIZE_IM op2) {
    gen_load_param_addr(op2,1);
    gen_load_param_reg(op1,0);
    return gen_call_function_setup(func, 2);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_RR(const T func,Bitu op1,Bitu op2) {
    gen_load_param_reg(op2,1);
    gen_load_param_reg(op1,0);
    return gen_call_function_setup(func, 2);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_IR(const T func,Bitu op1,Bitu op2) {
    gen_load_param_reg(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 2);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_IRA(const T func,Bitu op1,Bitu op2,DRC_PTR_SIZE_IM op3) {
    gen_load_param_addr(op3,2);
    gen_load_param_reg(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 3);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_I(const T func,Bitu op) {
    gen_load_param_imm(op,0);
    return gen_call_function_setup(func, 1);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_II(const T func,Bitu op1,Bitu op2) {
    gen_load_param_imm(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 2);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_III(const T func,Bitu op1,Bitu op2,Bitu op3) {
    gen_load_param_imm(op3,2);
    gen_load_param_imm(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 3);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_IA(const T func,Bitu op1,DRC_PTR_SIZE_IM op2) {
    gen_load_param_addr(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 2);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_IIR(const T func,Bitu op1,Bitu op2,Bitu op3) {
    gen_load_param_reg(op3,2);
    gen_load_param_imm(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 3);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_IIIR(const T func,Bitu op1,Bitu op2,Bitu op3,Bitu op4) {
    gen_load_param_reg(op4,3);
    gen_load_param_imm(op3,2);
    gen_load_param_imm(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 4);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_IRRR(const T func,Bitu op1,Bitu op2,Bitu op3,Bitu op4) {
    gen_load_param_reg(op4,3);
    gen_load_param_reg(op3,2);
    gen_load_param_reg(op2,1);
    gen_load_param_imm(op1,0);
    return gen_call_function_setup(func, 4);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_m(const T func,Bitu op) {
    gen_load_param_mem(op,2);
    return gen_call_function_setup(func, 3, true);
}

template <typename T> static DRC_PTR_SIZE_IM INLINE gen_call_function_mm(const T func,Bitu op1,Bitu op2) {
    gen_load_param_mem(op2,3);
	gen_load_param_mem(op1,2);
	return gen_call_function_setup(func, 4, true);
}



enum save_info_type_dynrec {db_exception, cycle_check, string_break, trap, normal, string_normal_core, page_fault};


/*
	Guest page faults in paging-safe translations (decode.pf_safe)

	Helpers that access guest memory without the _checked functions (stack,
	string and descriptor table accesses, far control transfers, FPU loads and
	stores, ...) are called through dyn_pf_safe_call. It runs the helper with
	nonrecursive page faults enabled, so a page fault throws
	GuestPageFaultException, and catches it in C++ (it never unwinds through
	generated code). The generated code then tests dynrec_pf.pagefault and branches
	to DynRunPageFault, which puts the instruction back into the state it
	started in and raises the fault, so the instruction is restarted once the
	guest has handled it. Without this, the fault would be handled recursively
	by PageFaultCore, which only works if the guest returns straight back to
	the faulting instruction.

	Most instructions only change guest state after all their memory accesses
	succeeded. Those that don't record what to put back in decode.pf_restore.
*/
enum {
	DRC_PFR_ESP=1,			// restore ESP saved at the start of the instruction
	DRC_PFR_EBP=2,			// restore EBP saved at the start of the instruction
	DRC_PFR_STRING_ECX=4,	// REP string op, 32-bit addressing: ECX=iterations still to do
	DRC_PFR_STRING_CX=8		// REP string op, 16-bit addressing: CX=iterations still to do
};

static struct {
	void * call_func;			// helper called by dyn_pf_safe_call
	uint8_t pagefault;			// set by dyn_pf_safe_call: 1=page fault, 2=general protection fault
	Bitu faultcode;				// page fault error code
	uint32_t old_esp,old_ebp;	// saved at the start of instructions that restore them
	uint32_t string_remaining;	// set by string helpers that fault in the middle of their loop
} dynrec_pf;

// put back guest state changed by an instruction that is restarted after a fault
static void dyn_pf_restore_state(uint32_t restore) {
	if (restore & DRC_PFR_ESP) reg_esp=dynrec_pf.old_esp;
	if (restore & DRC_PFR_EBP) reg_ebp=dynrec_pf.old_ebp;
	if (restore & DRC_PFR_STRING_ECX) reg_ecx=dynrec_pf.string_remaining;
	if (restore & DRC_PFR_STRING_CX) reg_cx=(uint16_t)dynrec_pf.string_remaining;
}

// function that is called on exceptions
static BlockReturnDynRec DynRunException(uint32_t eip_add,uint32_t cycle_sub,uint32_t restore) {
	dyn_pf_restore_state(restore);
	reg_eip+=eip_add;
	CPU_Cycles-=cycle_sub;
	if (cpu.exception.which==SMC_CURRENT_BLOCK) return BR_SMCBlock;
	CPU_ExceptionCatchReset(cpu.exception.which,cpu.exception.error);
	return BR_Normal;
}

#ifdef DRC_PAGING_SAFE
#ifdef DRC_PF_TYPED_CALL
// call dynrec_pf.call_func, a helper of type FUNC, catching guest faults
template <typename R, typename FUNC, typename... A> static INLINE R dyn_pf_catch(A... a) {
	const bool saved_allow=dosbox_allow_nonrecursive_page_fault;
	struct Restore {
		const bool allow;
		~Restore() { dosbox_allow_nonrecursive_page_fault=allow; }
	} restore={saved_allow};
	dosbox_allow_nonrecursive_page_fault=true;
	try {
		return ((FUNC)dynrec_pf.call_func)(a...);
	} catch (const GuestPageFaultException &pf) {
		dynrec_pf.faultcode=pf.faultcode;
		dynrec_pf.pagefault=1;
	} catch (const GuestGenFaultException &) {
		dynrec_pf.pagefault=2;
	}
	return R();
}

// the wrappers have the type of the helper, which says where the parameters are and who removes them
template <typename R, typename... A> static R dyn_pf_safe_call_std(A... a) {
	return dyn_pf_catch<R,R (*)(A...),A...>(a...);
}
// a class, because GCC forgets the fastcall attribute of a function template
template <typename R, typename... A> struct dyn_pf_safe_call_fc {
	static R DRC_CALL_CONV call(A... a) DRC_FC;
};
template <typename R, typename... A> R DRC_CALL_CONV dyn_pf_safe_call_fc<R,A...>::call(A... a) {
	return dyn_pf_catch<R,R (DRC_FC_PTR)(A...),A...>(a...);
}
#else
// call dynrec_pf.call_func with up to four arguments, catching guest faults
static Bitu DRC_CALL_CONV dyn_pf_safe_call(Bitu a1,Bitu a2,Bitu a3,Bitu a4) DRC_FC;
static Bitu DRC_CALL_CONV dyn_pf_safe_call(Bitu a1,Bitu a2,Bitu a3,Bitu a4) {
	const bool saved_allow=dosbox_allow_nonrecursive_page_fault;
	dosbox_allow_nonrecursive_page_fault=true;
	try {
		const Bitu ret=((Bitu (*)(Bitu,Bitu,Bitu,Bitu))dynrec_pf.call_func)(a1,a2,a3,a4);
		dosbox_allow_nonrecursive_page_fault=saved_allow;
		return ret;
	} catch (const GuestPageFaultException &pf) {
		dosbox_allow_nonrecursive_page_fault=saved_allow;
		dynrec_pf.faultcode=pf.faultcode;
		dynrec_pf.pagefault=1;
	} catch (const GuestGenFaultException &) {
		dosbox_allow_nonrecursive_page_fault=saved_allow;
		dynrec_pf.pagefault=2;
	}
	return 0;
}
#endif

// called from generated code when a helper called through dyn_pf_safe_call faulted
static BlockReturnDynRec DynRunPageFault(uint32_t eip_add,uint32_t cycle_sub,uint32_t restore) {
	dyn_pf_restore_state(restore);
	reg_eip+=eip_add;
	CPU_Cycles-=cycle_sub;
	const uint8_t kind=dynrec_pf.pagefault;
	dynrec_pf.pagefault=0;
	// as for faults raised by the normal core (see Normal_Loop): the guest is
	// about to change the page tables to resolve the fault
	PAGING_ClearTLB();
	const bool saved_allow=dosbox_allow_nonrecursive_page_fault;
	dosbox_allow_nonrecursive_page_fault=false;
	if (kind==2) CPU_ExceptionCatchReset(EXCEPTION_GP,0);
	else CPU_ExceptionCatchReset(EXCEPTION_PF,dynrec_pf.faultcode);
	dosbox_allow_nonrecursive_page_fault=saved_allow;
	return BR_Normal;
}
#endif



// array with information about code that is generated at the
// end of a cache block because it is rarely reached (like exceptions)
static struct {
	save_info_type_dynrec type;
	DRC_PTR_SIZE_IM branch_pos;
	uint32_t eip_change;
	Bitu cycles;
	uint32_t restore;	// DRC_PFR_* state to restore (db_exception, page_fault)
	uint32_t fpu_last_insn;			// decode.fpu_last.insn here
} save_info_dynrec[512];

Bitu used_save_info_dynrec=0;


// return from current block, with returncode
static void dyn_return(BlockReturnDynRec retcode,bool ret_exception=false) {
#ifdef DRC_DISPATCH
	// look the next block up in the generated code first (gen_dispatch_init)
	if (retcode==BR_Normal && !ret_exception && drc_dispatch_stub) {
		gen_dispatch_jmp();
		return;
	}
#endif
	if (!ret_exception) {
		gen_mov_dword_to_reg_imm(FC_RETOP,retcode);
	}
	gen_return_function();
}

#ifdef DRC_DH_FPU
static void dh_fpu_init_stubs(void);
#endif

/* the dispatch stub and the host FPU stubs in the link block page, after the link and run
 * code (cache_init/reset) */
static void dyn_dispatch_init(void) {
#ifdef DRC_PAGE_CHECK
	cache.pos=&cache_code_link_blocks[256];
	gen_link_check_init(0);
	cache.pos=&cache_code_link_blocks[384];
	gen_link_check_init(1);
#endif
#ifdef DRC_DISPATCH
	cache.pos=&cache_code_link_blocks[512];
	gen_dispatch_init();
	gen_mov_dword_to_reg_imm(FC_RETOP,BR_Normal);
	gen_return_function();
#endif
#ifdef DRC_DH_FPU
	dh_fpu_init_stubs();
#endif
}

static void dyn_dispatch_note(uint32_t lin,CacheBlockDynRec * block) {
#if defined(DRC_DISPATCH) && !(C_DEBUG && C_HEAVY_DEBUG)
	gen_dispatch_note(lin,block);
#else
	(void)lin;(void)block;
#endif
}

#ifndef DRC_DISPATCH_FORGET
static void gen_dispatch_forget(CacheBlockDynRec * block) {
	(void)block;
}
#endif

#ifndef DRC_LINK_PATCH
static void gen_link_patch(CacheBlockDynRec * from,Bitu index) {
	(void)from;(void)index;
}
#endif

// Blocks are found by their physical page, but the guest can map another page behind the one a block
// starts on, or none, and the same page can have different ones behind it elsewhere in the address
// space. So a block that continues on the next page is entered through a check of that page, and an exit
// to another page checks it before it follows a link. Backends with DRC_PAGE_CHECK do both inline, the
// others that run paging guests use the dispatch stub and a helper. The rest use the normal core for them.
#if !defined(DRC_PAGE_CHECK) && defined(DRC_PAGING_SAFE)
#define DRC_PAGE_CHECK_CALL

// the block about to start (cache.block.running) continues on the page it was translated from
static uint32_t DRC_CALL_CONV dynrec_next_page_ok(void) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_next_page_ok(void) {
	const CacheBlockDynRec * next=cache.block.running->crossblock;
	const PhysPt next_ip=(PhysPt)(((SegPhys(cs)+reg_eip)|0xfffu)+1u);
	return (next && get_tlb_readhandler(next_ip)==(PageHandler*)next->page.handler) ? 1 : 0;
}
#endif

static void dyn_check_crosspage(void) {
#if defined(DRC_PAGE_CHECK) || defined(DRC_PAGE_CHECK_CALL)
	if (decode.active_block==decode.block) return;
	uint8_t * entry=(uint8_t*)cache_rwtox(cache.pos);
#ifdef DRC_PAGE_CHECK
	gen_jmp_next_page_is(decode.active_block->page.handler,decode.block->cache.xbody);
	gen_mov_direct_ptr(&cache.block.running,(DRC_PTR_SIZE_IM)decode.block);
#else
	gen_mov_direct_ptr(&cache.block.running,(DRC_PTR_SIZE_IM)decode.block);
	gen_call_function_raw(dynrec_next_page_ok);
	const DRC_PTR_SIZE_IM miss=gen_create_branch_on_zero(FC_RETOP,true);
	gen_jmp_ptr(&cache.block.running,offsetof(CacheBlockDynRec,cache.xbody));
	gen_fill_branch(miss);
#endif
	dyn_return(BR_CrossPage);
	decode.block->cache.xstart=entry;
#endif
}

// jump to the block linked to exit ind of this block (link_blocks[ind] until linked), target is
// where the guest continues
static void dyn_jmp_link(Bitu ind,PhysPt target) {
	if ((target^decode.code_start)>>12) {
#if defined(DRC_PAGE_CHECK)
		gen_jmp_link_checked(&decode.block->link[ind].to,ind);
		return;
#elif defined(DRC_PAGE_CHECK_CALL)
		dyn_return(BR_Normal);
		return;
#endif
	}
#ifdef DRC_LINK_PATCH
	// a no-op until the exit is linked, then a direct branch to the block (gen_link_patch)
	decode.block->link[ind].site=cache.pos;
	gen_link_site();
	// the run loop links the block that left through the link code (BR_Link1/2); only an
	// exit that is not linked yet gets there, so only that path says which block it was
	gen_mov_direct_ptr(&cache.block.running,(DRC_PTR_SIZE_IM)decode.block);
#endif
	gen_jmp_ptr(&decode.block->link[ind].to,offsetof(CacheBlockDynRec,cache.xstart));
}

static void dyn_run_code(void) {
	gen_run_code();
	gen_return_function();
}

// the largest out-of-line stub dyn_fill_blocks has emitted so far, in bytes, starting at a floor;
// a block's stubs are only turned into code when it closes, so the decoder reserves room for them
// while it is still decoding (see CreateCacheBlock)
static Bitu dyn_stub_bytes_max=64;

// fill in code at the end of the block that contains rarely-executed code
// which is executed conditionally (like exceptions)
static void dyn_fill_blocks(void) {
	for (Bitu sct=0; sct<used_save_info_dynrec; sct++) {
		const uint8_t* const stub_start=cache.pos;
		gen_fill_branch_long(save_info_dynrec[sct].branch_pos);
		decode.fpu_last.insn=save_info_dynrec[sct].fpu_last_insn;
		dyn_fpu_last_flush();
		decode.fpu_last.insn=0;
		switch (save_info_dynrec[sct].type) {
			case db_exception:
				// code for exception handling, load cycles and call DynRunException
				decode.cycles=save_info_dynrec[sct].cycles;
				if (cpu.code.big) gen_call_function_III(DynRunException,save_info_dynrec[sct].eip_change,save_info_dynrec[sct].cycles,save_info_dynrec[sct].restore);
				else gen_call_function_III(DynRunException,save_info_dynrec[sct].eip_change&0xffff,save_info_dynrec[sct].cycles,save_info_dynrec[sct].restore);
				dyn_return(BR_Normal,true);
				break;
#ifdef DRC_PAGING_SAFE
			case page_fault:
				// a helper called through dyn_pf_safe_call faulted, restart the instruction
				decode.cycles=save_info_dynrec[sct].cycles;
				gen_call_function_III(DynRunPageFault,save_info_dynrec[sct].eip_change,save_info_dynrec[sct].cycles,save_info_dynrec[sct].restore);
				dyn_return(BR_Normal,true);
				break;
#endif
			case cycle_check:
				// cycles are <=0 so exit the core
				dyn_return(BR_Cycles);
				break;
			case string_break:
				// interrupt looped string instruction, can be continued later
				gen_add_direct_word(&reg_eip,save_info_dynrec[sct].eip_change,cpu.code.big);
				dyn_return(BR_Cycles);
				break;
			case trap:
				// trapflag is set, switch to trap-aware decoder
				decode.cycles=save_info_dynrec[sct].cycles;
				dyn_reduce_cycles();
				gen_add_direct_word(&reg_eip,save_info_dynrec[sct].eip_change,cpu.code.big);
				dyn_return(BR_Trap);
				break;
			case normal:
				decode.cycles=save_info_dynrec[sct].cycles;
				dyn_reduce_cycles();
				gen_add_direct_word(&reg_eip,save_info_dynrec[sct].eip_change,cpu.code.big);
				dyn_return(BR_Cycles);
				break;
			case string_normal_core:
				// a string instruction whose accesses need the segment limit checks
				// (dynrec_string_slow): the normal core runs it, as an untranslated opcode
				decode.cycles=save_info_dynrec[sct].cycles;
				dyn_reduce_cycles();
				gen_add_direct_word(&reg_eip,save_info_dynrec[sct].eip_change,cpu.code.big);
				dyn_return(BR_Opcode);
				break;
		}
		const Bitu stub_bytes=(Bitu)(cache.pos-stub_start);
		if (stub_bytes>dyn_stub_bytes_max) dyn_stub_bytes_max=stub_bytes;
	}
	used_save_info_dynrec=0;
}


static void dyn_pf_drop_insn(void);

static void dyn_closeblock(void) {
	// an instruction that ends the block (a jump, a call) ran into a page that can't be used as code:
	// the normal core runs it instead
	if (GCC_UNLIKELY(decode.pf_abort)) {
		dyn_pf_drop_insn();
		dyn_set_eip_last();
		dyn_reduce_cycles();
		dyn_return(BR_Opcode);
	}
	//Shouldn't create empty block normally but let's do it like this
	dyn_fill_blocks();
	dyn_check_crosspage();
	cache_block_before_close();
	perf_jit_block_done("dynrec",cache_rwtox(decode.block->cache.start),decode.block->cache.start,cache.pos);
	cache_closeblock();
	cache_block_closing(decode.block->cache.start,decode.block->cache.size);
}


// add a check that can branch to the exception handling
static void dyn_check_exception(HostReg reg) {
	save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_nonzero(reg,false);
	if (!decode.cycles) decode.cycles++;
	save_info_dynrec[used_save_info_dynrec].cycles=decode.cycles;
	// in case of an exception eip will point to the start of the current instruction
	save_info_dynrec[used_save_info_dynrec].eip_change=decode.op_start-decode.code_start;
	if (!cpu.code.big) save_info_dynrec[used_save_info_dynrec].eip_change&=0xffff;
	save_info_dynrec[used_save_info_dynrec].type=db_exception;
	save_info_dynrec[used_save_info_dynrec].restore=(uint32_t)decode.pf_restore;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
}

// Helpers that can raise a guest page fault are called as
//   gen_call_function_X(dyn_pf(helper),...); dyn_check_pagefault();
// In paging-safe translations dyn_pf() stores the helper in dynrec_pf.call_func
// and returns dyn_pf_safe_call to call instead. Must be used before the
// parameters are loaded (it is an argument of the gen_call_function_ call).
#ifdef DRC_PF_TYPED_CALL
template <typename R, typename... A> static auto dyn_pf(R (*func)(A...)) -> R (*)(A...) {
	if (!decode.pf_safe) return func;
	gen_mov_direct_ptr_keep(&dynrec_pf.call_func,(DRC_PTR_SIZE_IM)func);
	return &dyn_pf_safe_call_std<R,A...>;
}
template <typename R, typename... A> static auto dyn_pf(R (DRC_FC_PTR func)(A...)) -> R (DRC_FC_PTR)(A...) {
	if (!decode.pf_safe) return func;
	gen_mov_direct_ptr_keep(&dynrec_pf.call_func,(DRC_PTR_SIZE_IM)func);
	return &dyn_pf_safe_call_fc<R,A...>::call;
}
#else
template <typename T> static T dyn_pf(const T func) {
#ifdef DRC_PAGING_SAFE
	if (decode.pf_safe) {
		gen_mov_direct_ptr_keep(&dynrec_pf.call_func,(DRC_PTR_SIZE_IM)func);
		// same registers in, same register out: the wrapper passes them through
		return reinterpret_cast<T>(reinterpret_cast<uintptr_t>(dyn_pf_safe_call));
	}
#endif
	return func;
}
#endif

// after a call through dyn_pf(): branch to the page fault handling if the
// helper faulted. Keeps FC_RETOP.
static void dyn_check_pagefault(void) {
#ifdef DRC_PAGING_SAFE
	if (!decode.pf_safe) return;
	save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_on_byte_nonzero(&dynrec_pf.pagefault);
	if (!decode.cycles) decode.cycles++;
	save_info_dynrec[used_save_info_dynrec].cycles=decode.cycles;
	// the instruction is restarted once the guest handled the fault
	save_info_dynrec[used_save_info_dynrec].eip_change=decode.pf_eip_set ? 0 : decode.op_start-decode.code_start;
	if (!cpu.code.big) save_info_dynrec[used_save_info_dynrec].eip_change&=0xffff;
	save_info_dynrec[used_save_info_dynrec].type=page_fault;
	save_info_dynrec[used_save_info_dynrec].restore=(uint32_t)decode.pf_restore;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
#endif
}

// the current instruction changes guest state that has to be put back if it
// faults later on (DRC_PFR_*); saves ESP/EBP as they are now, so call it
// before the instruction changes them
static void dyn_pf_save_state(Bitu restore) {
	if (!decode.pf_safe) return;
	if (restore & DRC_PFR_ESP) {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_ESP,true);
		gen_mov_word_from_reg(FC_OP1,&dynrec_pf.old_esp,true);
	}
	if (restore & DRC_PFR_EBP) {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_EBP,true);
		gen_mov_word_from_reg(FC_OP1,&dynrec_pf.old_ebp,true);
	}
	decode.pf_restore|=restore;
}


// check and branch if the trap flag is turned on
static void dyn_check_trapflag(void) {
	MOV_FLAGS_TO_HOST_REG(FC_OP1);
	gen_and_imm(FC_OP1, FLAG_TF);
	save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_nonzero(FC_OP1,true);
	save_info_dynrec[used_save_info_dynrec].cycles=decode.cycles;
	save_info_dynrec[used_save_info_dynrec].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info_dynrec[used_save_info_dynrec].eip_change&=0xffff;
	save_info_dynrec[used_save_info_dynrec].type=trap;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
}



bool DRC_CALL_CONV mem_readb_checked_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_readb_checked_drc(PhysPt address) {
	HostPt tlb_addr=get_tlb_read(address);
	if (tlb_addr) {
		*((uint8_t*)(&core_dynrec.readdata))=host_readb(tlb_addr+address);
		return false;
	} else {
		return get_tlb_readhandler(address)->readb_checked(address, (uint8_t*)(&core_dynrec.readdata));
	}
}

bool DRC_CALL_CONV mem_writeb_checked_drc(PhysPt address,uint8_t val) DRC_FC;
bool DRC_CALL_CONV mem_writeb_checked_drc(PhysPt address,uint8_t val) {
	HostPt tlb_addr=get_tlb_write(address);
	if (tlb_addr) {
		host_writeb(tlb_addr+address,val);
		return false;
	} else return get_tlb_writehandler(address)->writeb_checked(address,val);
}

bool DRC_CALL_CONV mem_readw_checked_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_readw_checked_drc(PhysPt address) {
	if ((address & 0xfff)<0xfff) {
		HostPt tlb_addr=get_tlb_read(address);
		if (tlb_addr) {
			*((uint16_t*)(&core_dynrec.readdata))=host_readw(tlb_addr+address);
			return false;
		} else return get_tlb_readhandler(address)->readw_checked(address, (uint16_t*)(&core_dynrec.readdata));
	} else return mem_unalignedreadw_checked(address, ((uint16_t*)(&core_dynrec.readdata)));
}

bool DRC_CALL_CONV mem_readd_checked_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_readd_checked_drc(PhysPt address) {
	if ((address & 0xfff)<0xffd) {
		HostPt tlb_addr=get_tlb_read(address);
		if (tlb_addr) {
			*((uint32_t*)(&core_dynrec.readdata))=host_readd(tlb_addr+address);
			return false;
		} else return get_tlb_readhandler(address)->readd_checked(address, (uint32_t*)(&core_dynrec.readdata));
	} else return mem_unalignedreadd_checked(address, ((uint32_t*)(&core_dynrec.readdata)));
}

bool DRC_CALL_CONV mem_writew_checked_drc(PhysPt address,uint16_t val) DRC_FC;
bool DRC_CALL_CONV mem_writew_checked_drc(PhysPt address,uint16_t val) {
	if ((address & 0xfff)<0xfff) {
		HostPt tlb_addr=get_tlb_write(address);
		if (tlb_addr) {
			host_writew(tlb_addr+address,val);
			return false;
		} else return get_tlb_writehandler(address)->writew_checked(address,val);
	} else return mem_unalignedwritew_checked(address,val);
}

bool DRC_CALL_CONV mem_writed_checked_drc(PhysPt address,uint32_t val) DRC_FC;
bool DRC_CALL_CONV mem_writed_checked_drc(PhysPt address,uint32_t val) {
	if ((address & 0xfff)<0xffd) {
		HostPt tlb_addr=get_tlb_write(address);
		if (tlb_addr) {
			host_writed(tlb_addr+address,val);
			return false;
		} else return get_tlb_writehandler(address)->writed_checked(address,val);
	} else return mem_unalignedwrited_checked(address,val);
}


/* Segment limit and type checks for memory operands (ModR/M operands and MOV moffs).
 *
 * dyn_fill_ea and the moffs instructions record the operand's segment in decode.ea_seg.
 * An access through FC_ADDR with a recorded segment first stores segment, size and
 * read/write in dynrec_seg_access, then calls one of the *_seg_drc functions below,
 * which check the access before doing it. A violation raises #GP(0) (#SS(0) for SS)
 * through the usual exception exit, with EIP at the start of the instruction, the same
 * rules as Core_SegLimitCheckSlow (core_normal/seglimit.h) and the dynamic core's
 * dyn_seglimit_slow. Stack and string accesses are done by C functions and are not
 * checked here (string limits: dyn_string_limit_check); FPU operands are checked as a whole
 * by dyn_fpu_ea_limit_check. Controlled by the "segment limits" setting (do_seg_limits). */

#define DRC_EA_SEG_NONE		0xFFu

static uint32_t dynrec_seg_access;	// segment | size << 8 | write << 16 of the next checked access

static bool dynrec_seglimit_slow(const PhysPt lin) {
	const SegNames s = (SegNames)(dynrec_seg_access & 0xFFu);
	const uint32_t size = (dynrec_seg_access >> 8u) & 0xFFu;
	const bool write = ((dynrec_seg_access >> 16u) & 1u) != 0;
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

/* true if the access faults (the exception is prepared); the common case, a segment whose
 * type allows the access and an access within its limit (Segs_check), stays inline */
#define DYNREC_SEG_CHECKED 0xFFu	// dynrec_seg_access: the inline check passed, only the TLB missed

static inline bool dynrec_seglimit(const PhysPt lin) {
	const unsigned int s = dynrec_seg_access & 0xFFu;
	if (s == DYNREC_SEG_CHECKED) return false;
	if (Segs_check[s].access & ((dynrec_seg_access & 0x10000u) ? 2u : 1u)) {
		const uint64_t last = (uint64_t)(uint32_t)(lin - Segs_check[s].base) + (uint64_t)((dynrec_seg_access >> 8u) & 0xFFu) - 1ull;
		if (last <= (uint64_t)Segs_check[s].limit) return false;
	}
	return dynrec_seglimit_slow(lin);
}

bool DRC_CALL_CONV mem_readb_seg_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_readb_seg_drc(PhysPt address) {
	if (dynrec_seglimit(address)) return true;
	return mem_readb_checked_drc(address);
}
bool DRC_CALL_CONV mem_readw_seg_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_readw_seg_drc(PhysPt address) {
	if (dynrec_seglimit(address)) return true;
	return mem_readw_checked_drc(address);
}
bool DRC_CALL_CONV mem_readd_seg_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_readd_seg_drc(PhysPt address) {
	if (dynrec_seglimit(address)) return true;
	return mem_readd_checked_drc(address);
}
bool DRC_CALL_CONV mem_writeb_seg_drc(PhysPt address,uint8_t val) DRC_FC;
bool DRC_CALL_CONV mem_writeb_seg_drc(PhysPt address,uint8_t val) {
	if (dynrec_seglimit(address)) return true;
	return mem_writeb_checked_drc(address,val);
}
bool DRC_CALL_CONV mem_writew_seg_drc(PhysPt address,uint16_t val) DRC_FC;
bool DRC_CALL_CONV mem_writew_seg_drc(PhysPt address,uint16_t val) {
	if (dynrec_seglimit(address)) return true;
	return mem_writew_checked_drc(address,val);
}
bool DRC_CALL_CONV mem_writed_seg_drc(PhysPt address,uint32_t val) DRC_FC;
bool DRC_CALL_CONV mem_writed_seg_drc(PhysPt address,uint32_t val) {
	if (dynrec_seglimit(address)) return true;
	return mem_writed_checked_drc(address,val);
}

/* ADC/SBB and RCL/RCR to memory take CF as an input, and their operation changes the lazy
 * flags before the memory write. A page fault on that write (a read-only page) would restart
 * the instruction with its own carry out, so their read also checks that the operand can be
 * written, raising the page fault before the flags change (PAGING_CheckWritable, as the
 * unaligned writes in memory.cpp do). */
static bool dynrec_rmw_unwritable(const PhysPt addr,const Bitu size) {
	if (PAGING_CheckWritable(addr,true)) return true;
	if (((addr & 0xFFFu) + size) > 0x1000u && PAGING_CheckWritable((PhysPt)(addr + size - 1u),true)) return true;
	return false;
}

#define DRC_RMW_READ(name,rd,size)						\
bool DRC_CALL_CONV name(PhysPt address) DRC_FC;			\
bool DRC_CALL_CONV name(PhysPt address) {				\
	if (rd(address)) return true;					\
	return dynrec_rmw_unwritable(address,size);			\
}
DRC_RMW_READ(mem_readb_rmw_drc,mem_readb_checked_drc,1)
DRC_RMW_READ(mem_readw_rmw_drc,mem_readw_checked_drc,2)
DRC_RMW_READ(mem_readd_rmw_drc,mem_readd_checked_drc,4)
DRC_RMW_READ(mem_readb_rmw_seg_drc,mem_readb_seg_drc,1)
DRC_RMW_READ(mem_readw_rmw_seg_drc,mem_readw_seg_drc,2)
DRC_RMW_READ(mem_readd_rmw_seg_drc,mem_readd_seg_drc,4)
#undef DRC_RMW_READ

/* true if an access through reg_addr is to be checked */
static bool dyn_seg_checked(HostReg reg_addr) {
	return do_seg_limits && decode.ea_seg != DRC_EA_SEG_NONE && reg_addr == FC_ADDR;
}

/* stores what the *_seg_drc helper is to check */
static void dyn_seg_access_store(unsigned int size,bool write) {
	gen_mov_direct_dword(&dynrec_seg_access,decode.ea_seg | (size << 8u) | (write ? 0x10000u : 0u));
}

/* only the check, for operands larger than a dword (the FPU's) */
bool DRC_CALL_CONV mem_check_seg_drc(PhysPt address) DRC_FC;
bool DRC_CALL_CONV mem_check_seg_drc(PhysPt address) {
	return dynrec_seglimit(address);
}

/* FPU escape esc (0-7) with its memory operand address in FC_ADDR (right after dyn_fill_ea):
 * check the whole operand (size by FPU_EAOperandSize, fpu.h, as in the normal core) before
 * the FPU operation, so a fault leaves the FPU state unchanged and a store writes nothing;
 * the accesses that follow (the C FPU code or the host FPU path's dword pieces) are not
 * checked again. */
/* fpu_last (fpu.h), the last x87 instruction and memory operand, as in core_dyn_x86/decoder.h: the
 * opcode and offset of the instruction are only noted, and stored on the way out of the block
 * (dyn_fpu_last_flush); the address of an operand is stored at once; CS:EIP of the block and the
 * segment only when the block has not stored them since the last instruction that reads or replaces
 * fpu_last. Before the instruction, so a page fault finds the record of the one that is run again. */
static INLINE void dyn_fpu_last_forget(void) {
	decode.fpu_last.insn=0;
	decode.fpu_last.ip=false;
	decode.fpu_last.seg=DRC_EA_SEG_NONE;
}

static INLINE void dyn_fpu_last_forget_seg(const unsigned int seg) {
	if (decode.fpu_last.seg == seg) decode.fpu_last.seg=DRC_EA_SEG_NONE;
}

// uses FC_OP1
static void dyn_fpu_last_instruction(const unsigned int esc) {
	const uint32_t modrm=(uint32_t)((decode.modrm.mod << 6) | (decode.modrm.reg << 3) | decode.modrm.rm);
	if (FPU_AccessesPointers(esc,modrm)) {
		dyn_fpu_last_flush();
		dyn_fpu_last_forget();
	}
	if (!FPU_UpdatesPointers(esc,modrm)) return;
	if (!decode.fpu_last.ip) {
		gen_mov_word_to_reg(FC_OP1,&reg_eip,true);
		gen_mov_word_from_reg(FC_OP1,&fpu_last.eip,true);
		gen_mov_word_to_reg(FC_OP1,DRCD_SEG_VAL(cs),true);	// Segs.val is a Bitu, the upper half is 0
		gen_mov_word_from_reg(FC_OP1,&fpu_last.cs,true);
		decode.fpu_last.ip=true;
	}
	decode.fpu_last.insn=((uint32_t)(decode.op_start-decode.code_start) << FPU_LAST_OFFSET_SHIFT) |
		FPU_LAST_VALID | (cpu.code.big ? FPU_LAST_BIG : 0u) | (esc << 8u) | modrm;
}

// the memory operand in FC_ADDR (kept), uses FC_OP1
static void dyn_fpu_last_operand(const unsigned int esc,const uint8_t seg) {
	if (seg == DRC_EA_SEG_NONE || !FPU_UpdatesPointers(esc,decode.modrm.reg << 3)) return;
	if (decode.fpu_last.seg != seg) {
		gen_mov_word_to_reg(FC_OP1,DRCD_SEG_VAL(seg),true);
		gen_mov_word_from_reg(FC_OP1,&fpu_last.ds,true);
		MOV_SEG_PHYS_TO_HOST_REG(FC_OP1,seg);
		gen_mov_word_from_reg(FC_OP1,&fpu_last.ds_base,true);
		decode.fpu_last.seg=seg;
	}
	gen_mov_word_from_reg(FC_ADDR,&fpu_last.ea,true);
}

static void dyn_fpu_wait();	// decoder.h

// the ModR/M byte of an x87 instruction, and the exception that is pending if the instruction waits for it
static void dyn_fpu_get_modrm(const unsigned int esc) {
	dyn_get_modrm();
	if (FPU_Waits(esc,(Bitu)((decode.modrm.mod << 6) | (decode.modrm.reg << 3) | decode.modrm.rm))) dyn_fpu_wait();
	if (decode.modrm.mod == 3) dyn_fpu_last_instruction(esc);
}

static void dyn_fpu_ea_limit_check(const unsigned int esc) {
	bool write;
	const uint32_t size=FPU_EAOperandSize(esc,decode.modrm.reg,!decode.big_op,
	                                      CPU_HasFISTTP(),write);
	if (size && dyn_seg_checked(FC_ADDR)) {
#ifdef DRC_INLINE_MEM
		uint8_t* done=gen_seg_limit_inline(FC_ADDR,size,write,decode.ea_seg);
#endif
		dyn_seg_access_store(size,write);
		gen_mov_regs(FC_OP1,FC_ADDR);
		gen_call_function_raw(mem_check_seg_drc);
		dyn_check_exception(FC_RETOP);
#ifdef DRC_INLINE_MEM
		gen_im_fill(done);
#endif
	}
	dyn_fpu_last_instruction(esc);
	dyn_fpu_last_operand(esc,decode.ea_seg);
	decode.ea_seg=DRC_EA_SEG_NONE;
}

#ifdef DRC_INLINE_MEM
#define DYN_IDLE_SKIP
#include "../dyn_idle.h"

static void DRC_CALL_CONV dynrec_idle_skip(void) DRC_FC;
static void DRC_CALL_CONV dynrec_idle_skip(void) {
	dyn_idle_skip();
}

// called with gen_call_function_II: the default calling convention
static void dynrec_idle_skip_call(uint32_t idx,uint32_t block_lin) {
	dyn_idle_skip_call(idx,block_lin);
}
#endif

// in an idle loop block, a read on the slow path keeps this pass from skipping
static void dyn_idle_slowread_mark(void) {
#ifdef DYN_IDLE_SKIP
	if (dyn_idle.active) gen_mov_direct_ptr(&dyn_idle_slowread,(DRC_PTR_SIZE_IM)1);
#endif
}

/* The inline fast path (DRC_INLINE_MEM backends) before the helper call; returns the jump
 * over the slow path, or nullptr. The read-modify-write reads take it only when the page can
 * also be written directly (no fault possible on the write). */
#ifdef DRC_INLINE_MEM_TLBFIX
static DrcInlineMemFix dyn_mem_tlbfix;	// of the last dyn_mem_inline, see dyn_seg_access_slow
#endif

static uint8_t* dyn_mem_inline(HostReg reg_addr,HostReg reg,unsigned int size,bool write,bool chk,bool rmw) {
#ifdef DRC_INLINE_MEM
#ifdef DRC_INLINE_MEM_TLBFIX
	dyn_mem_tlbfix.count=0;
	return gen_mem_inline(reg_addr,reg,size,write,chk ? (unsigned int)decode.ea_seg : DRC_IM_NOSEG,rmw,&dyn_mem_tlbfix);
#else
	return gen_mem_inline(reg_addr,reg,size,write,chk ? (unsigned int)decode.ea_seg : DRC_IM_NOSEG,rmw);
#endif
#else
	(void)reg_addr;(void)reg;(void)size;(void)write;(void)chk;(void)rmw;
	return nullptr;
#endif
}

/* The dynrec_seg_access store of a checked access's slow path, right after dyn_mem_inline.
 * Where the inline segment check passed and only the TLB missed (dyn_mem_tlbfix), the store is
 * DYNREC_SEG_CHECKED instead, so the *_seg_drc helper does not check the limit again. */
static void dyn_seg_access_slow(unsigned int size,bool write) {
#ifdef DRC_INLINE_MEM_TLBFIX
	if (dyn_mem_tlbfix.count) {
		dyn_seg_access_store(size,write);
		uint8_t* join=gen_im_b();
		gen_im_fill_all(dyn_mem_tlbfix);
		dyn_mem_tlbfix.count=0;
		gen_mov_direct_dword(&dynrec_seg_access,DYNREC_SEG_CHECKED);
		gen_im_fill(join);
		return;
	}
#endif
	dyn_seg_access_store(size,write);
}

static void dyn_mem_inline_done(uint8_t* done) {
#ifdef DRC_INLINE_MEM
	if (done) gen_im_fill(done);
#else
	(void)done;
#endif
}


// functions that enable access to the memory

// read a byte from a given address and store it in reg_dst
static void dyn_read_byte(HostReg reg_addr,HostReg reg_dst,bool rmw=false) {
	const bool chk = dyn_seg_checked(reg_addr);
	uint8_t* done = dyn_mem_inline(reg_addr,reg_dst,1,false,chk,rmw);
	if (chk) dyn_seg_access_slow(1,false);
	gen_mov_regs(FC_OP1,reg_addr);
	if (rmw) {
		if (chk) gen_call_function_raw(mem_readb_rmw_seg_drc);
		else gen_call_function_raw(mem_readb_rmw_drc);
	}
	else if (chk) gen_call_function_raw(mem_readb_seg_drc);
	else gen_call_function_raw(mem_readb_checked_drc);
	dyn_check_exception(FC_RETOP);
	dyn_idle_slowread_mark();
	gen_mov_byte_to_reg_low(reg_dst,&core_dynrec.readdata);
	dyn_mem_inline_done(done);
}
static void dyn_read_byte_canuseword(HostReg reg_addr,HostReg reg_dst,bool rmw=false) {
	const bool chk = dyn_seg_checked(reg_addr);
	uint8_t* done = dyn_mem_inline(reg_addr,reg_dst,1,false,chk,rmw);
	if (chk) dyn_seg_access_slow(1,false);
	gen_mov_regs(FC_OP1,reg_addr);
	if (rmw) {
		if (chk) gen_call_function_raw(mem_readb_rmw_seg_drc);
		else gen_call_function_raw(mem_readb_rmw_drc);
	}
	else if (chk) gen_call_function_raw(mem_readb_seg_drc);
	else gen_call_function_raw(mem_readb_checked_drc);
	dyn_check_exception(FC_RETOP);
	dyn_idle_slowread_mark();
	gen_mov_byte_to_reg_low_canuseword(reg_dst,&core_dynrec.readdata);
	dyn_mem_inline_done(done);
}

// write a byte from reg_val into the memory given by the address
static void dyn_write_byte(HostReg reg_addr,HostReg reg_val) {
	const bool chk = dyn_seg_checked(reg_addr);
	uint8_t* done = dyn_mem_inline(reg_addr,reg_val,1,true,chk,false);
	if (chk) dyn_seg_access_slow(1,true);
	gen_mov_regs(FC_OP2,reg_val);
	gen_mov_regs(FC_OP1,reg_addr);
	if (chk) gen_call_function_raw(mem_writeb_seg_drc);
	else gen_call_function_raw(mem_writeb_checked_drc);
	dyn_check_exception(FC_RETOP);
	dyn_mem_inline_done(done);
}

// read a 32bit (dword=true) or 16bit (dword=false) value
// from a given address and store it in reg_dst
static void dyn_read_word(HostReg reg_addr,HostReg reg_dst,bool dword,bool rmw=false) {
	const bool chk = dyn_seg_checked(reg_addr);
	uint8_t* done = dyn_mem_inline(reg_addr,reg_dst,dword ? 4 : 2,false,chk,rmw);
	if (chk) dyn_seg_access_slow(dword ? 4 : 2,false);
	gen_mov_regs(FC_OP1,reg_addr);
	if (rmw) {
		if (chk) {
			if (dword) gen_call_function_raw(mem_readd_rmw_seg_drc);
			else gen_call_function_raw(mem_readw_rmw_seg_drc);
		} else {
			if (dword) gen_call_function_raw(mem_readd_rmw_drc);
			else gen_call_function_raw(mem_readw_rmw_drc);
		}
	} else if (chk) {
		if (dword) gen_call_function_raw(mem_readd_seg_drc);
		else gen_call_function_raw(mem_readw_seg_drc);
	} else {
		if (dword) gen_call_function_raw(mem_readd_checked_drc);
		else gen_call_function_raw(mem_readw_checked_drc);
	}
	dyn_check_exception(FC_RETOP);
	dyn_idle_slowread_mark();
	gen_mov_word_to_reg(reg_dst,&core_dynrec.readdata,dword);
	dyn_mem_inline_done(done);
}

// write a 32bit (dword=true) or 16bit (dword=false) value
// from reg_val into the memory given by the address
static void dyn_write_word(HostReg reg_addr,HostReg reg_val,bool dword) {
//	if (!dword) gen_extend_word(false,reg_val);
	const bool chk = dyn_seg_checked(reg_addr);
	uint8_t* done = dyn_mem_inline(reg_addr,reg_val,dword ? 4 : 2,true,chk,false);
	if (chk) dyn_seg_access_slow(dword ? 4 : 2,true);
	gen_mov_regs(FC_OP2,reg_val);
	gen_mov_regs(FC_OP1,reg_addr);
	if (chk) {
		if (dword) gen_call_function_raw(mem_writed_seg_drc);
		else gen_call_function_raw(mem_writew_seg_drc);
	} else {
		if (dword) gen_call_function_raw(mem_writed_checked_drc);
		else gen_call_function_raw(mem_writew_checked_drc);
	}
	dyn_check_exception(FC_RETOP);
	dyn_mem_inline_done(done);
}



// effective address calculation helper, op2 has to be present!
// loads op1 into ea_reg and adds the scaled op2 and the immediate to it
static void dyn_lea_mem_mem(HostReg ea_reg,void* op1,void* op2,Bitu scale,Bits imm) {
	if (scale || imm) {
		if (op1!=NULL) {
			gen_mov_word_to_reg(ea_reg,op1,true);
			gen_mov_word_to_reg(TEMP_REG_DRC,op2,true);

			gen_lea(ea_reg,TEMP_REG_DRC,scale,imm);
		} else {
			gen_mov_word_to_reg(ea_reg,op2,true);
			gen_lea(ea_reg,scale,imm);
		}
	} else {
		gen_mov_word_to_reg(ea_reg,op2,true);
		if (op1!=NULL) gen_add(ea_reg,op1);
	}
}

#ifdef DRC_USE_REGS_ADDR
// effective address calculation helper
// loads op1 into ea_reg and adds the scaled op2 and the immediate to it
// op1 is cpu_regs[op1_index], op2 is cpu_regs[op2_index] 
static void dyn_lea_regval_regval(HostReg ea_reg,Bitu op1_index,Bitu op2_index,Bitu scale,Bits imm) {
	if (scale || imm) {
		MOV_REG_VAL_TO_HOST_REG(ea_reg,op1_index);
		MOV_REG_VAL_TO_HOST_REG(TEMP_REG_DRC,op2_index);

		gen_lea(ea_reg,TEMP_REG_DRC,scale,imm);
	} else {
		MOV_REG_VAL_TO_HOST_REG(ea_reg,op2_index);
		ADD_REG_VAL_TO_HOST_REG(ea_reg,op1_index);
	}
}

// effective address calculation helper
// loads op1 into ea_reg and adds the scaled op2 and the immediate to it
// op2 is cpu_regs[op2_index] 
static void dyn_lea_mem_regval(HostReg ea_reg,void* op1,Bitu op2_index,Bitu scale,Bits imm) {
	if (scale || imm) {
		if (op1!=NULL) {
			gen_mov_word_to_reg(ea_reg,op1,true);
			MOV_REG_VAL_TO_HOST_REG(TEMP_REG_DRC,op2_index);

			gen_lea(ea_reg,TEMP_REG_DRC,scale,imm);
		} else {
			MOV_REG_VAL_TO_HOST_REG(ea_reg,op2_index);
			gen_lea(ea_reg,scale,imm);
		}
	} else {
		MOV_REG_VAL_TO_HOST_REG(ea_reg,op2_index);
		if (op1!=NULL) gen_add(ea_reg,op1);
	}
}
#endif

#ifdef DRC_USE_SEGS_ADDR
#ifdef DRC_USE_REGS_ADDR
// effective address calculation helper
// loads op1 into ea_reg and adds the scaled op2 and the immediate to it
// op1 is Segs[op1_index], op2 is cpu_regs[op2_index] 
static void dyn_lea_segphys_regval(HostReg ea_reg,Bitu op1_index,Bitu op2_index,Bitu scale,Bits imm) {
	if (scale || imm) {
		MOV_SEG_PHYS_TO_HOST_REG(ea_reg,op1_index);
		MOV_REG_VAL_TO_HOST_REG(TEMP_REG_DRC,op2_index);

		gen_lea(ea_reg,TEMP_REG_DRC,scale,imm);
	} else {
		MOV_REG_VAL_TO_HOST_REG(ea_reg,op2_index);
		ADD_SEG_PHYS_TO_HOST_REG(ea_reg,op1_index);
	}
}

#else

// effective address calculation helper, op2 has to be present!
// loads op1 into ea_reg and adds the scaled op2 and the immediate to it
// op1 is Segs[op1_index] 
static void dyn_lea_segphys_mem(HostReg ea_reg,Bitu op1_index,void* op2,Bitu scale,Bits imm) {
	if (scale || imm) {
		MOV_SEG_PHYS_TO_HOST_REG(ea_reg,op1_index);
		gen_mov_word_to_reg(TEMP_REG_DRC,op2,true);

		gen_lea(ea_reg,TEMP_REG_DRC,scale,imm);
	} else {
		gen_mov_word_to_reg(ea_reg,op2,true);
		ADD_SEG_PHYS_TO_HOST_REG(ea_reg,op1_index);
	}
}
#endif
#endif

// calculate the effective address and store it in ea_reg
static void dyn_fill_ea_inner(HostReg ea_reg,bool addseg,uint8_t &seg_base);
static void dyn_fill_ea(HostReg ea_reg,bool addseg=true) {
	uint8_t seg_base=DRC_SEG_DS;
	dyn_fill_ea_inner(ea_reg,addseg,seg_base);
	decode.ea_seg = (addseg && ea_reg == FC_ADDR) ? (decode.seg_prefix_used ? decode.seg_prefix : seg_base) : DRC_EA_SEG_NONE;
}
static void dyn_fill_ea_inner(HostReg ea_reg,bool addseg,uint8_t &seg_base) {
	if (!decode.big_addr) {
		Bits imm=0;
#ifdef DRC_SMC_DISP
		/* a displacement that was modified before (self-modifying code that changes the address,
		 * as a sample player's pointer) is read from the code page at run time, as the modified
		 * immediates are (decode_fetchw_imm), instead of being retranslated after each change */
		void* disp_ptr=nullptr;
#endif
		switch (decode.modrm.mod) {
		case 0:imm=0;break;
		case 1:imm=(int8_t)decode_fetchb();break;
		case 2:
#ifdef DRC_SMC_DISP
			{ Bitu val;
			if (decode_fetchw_imm(val)) disp_ptr=(void*)val;
			else imm=(int16_t)val; }
#else
			imm=(int16_t)decode_fetchw();
#endif
			break;
		}
		switch (decode.modrm.rm) {
		case 0:// BX+SI
			DYN_LEA_REG_VAL_REG_VAL(ea_reg,DRC_REG_EBX,DRC_REG_ESI,0,imm);
			break;
		case 1:// BX+DI
			DYN_LEA_REG_VAL_REG_VAL(ea_reg,DRC_REG_EBX,DRC_REG_EDI,0,imm);
			break;
		case 2:// BP+SI
			DYN_LEA_REG_VAL_REG_VAL(ea_reg,DRC_REG_EBP,DRC_REG_ESI,0,imm);
			seg_base=DRC_SEG_SS;
			break;
		case 3:// BP+DI
			DYN_LEA_REG_VAL_REG_VAL(ea_reg,DRC_REG_EBP,DRC_REG_EDI,0,imm);
			seg_base=DRC_SEG_SS;
			break;
		case 4:// SI
			MOV_REG_VAL_TO_HOST_REG(ea_reg,DRC_REG_ESI);
			if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
			break;
		case 5:// DI
			MOV_REG_VAL_TO_HOST_REG(ea_reg,DRC_REG_EDI);
			if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
			break;
		case 6:// imm/BP
			if (!decode.modrm.mod) {
#ifdef DRC_SMC_DISP
				Bitu val;
				if (decode_fetchw_imm(val)) {
					gen_mov_word_to_reg(ea_reg,(void*)val,false);
					gen_extend_word(false,ea_reg);
					goto skip_extend_word;
				}
				imm=(Bits)val;
#else
				imm=decode_fetchw();
#endif
				gen_mov_dword_to_reg_imm(ea_reg,(uint32_t)imm);
				goto skip_extend_word;
			} else {
				MOV_REG_VAL_TO_HOST_REG(ea_reg,DRC_REG_EBP);
				gen_add_imm(ea_reg,(uint32_t)imm);
				seg_base=DRC_SEG_SS;
			}
			break;
		case 7: // BX
			MOV_REG_VAL_TO_HOST_REG(ea_reg,DRC_REG_EBX);
			if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
			break;
		}
#ifdef DRC_SMC_DISP
		if (disp_ptr) gen_add_word_mem(ea_reg,disp_ptr);
#endif
		// zero out the high 16bit so ea_reg can be used as full register
		gen_extend_word(false,ea_reg);
skip_extend_word:
		if (addseg) {
			// add the physical segment value if requested
			ADD_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
		}
	} else {
		Bits imm=0;
		uint8_t base_reg=0;
		switch (decode.modrm.rm) {
		case 0:base_reg=DRC_REG_EAX;break;
		case 1:base_reg=DRC_REG_ECX;break;
		case 2:base_reg=DRC_REG_EDX;break;
		case 3:base_reg=DRC_REG_EBX;break;
		case 4:	// SIB
			{
				Bitu sib=decode_fetchb();
				bool scaled_reg_used=false;
				static uint8_t scaledtable[8]={
					DRC_REG_EAX,DRC_REG_ECX,DRC_REG_EDX,DRC_REG_EBX,
							0,DRC_REG_EBP,DRC_REG_ESI,DRC_REG_EDI
				};
				// see if scaling should be used and which register is to be scaled in this case
				if (((sib >> 3) &7)!=4) scaled_reg_used=true;
				uint8_t scaled_reg=scaledtable[(sib >> 3) &7];
				Bitu scale=(sib >> 6);

				switch (sib & 7) {
				case 0:base_reg=DRC_REG_EAX;break;
				case 1:base_reg=DRC_REG_ECX;break;
				case 2:base_reg=DRC_REG_EDX;break;
				case 3:base_reg=DRC_REG_EBX;break;
				case 4:base_reg=DRC_REG_ESP;seg_base=DRC_SEG_SS;break;
				case 5:
					if (decode.modrm.mod) {
						base_reg=DRC_REG_EBP;seg_base=DRC_SEG_SS;
					} else {
						// no basereg, maybe scalereg
						Bitu val;
						// try to get a pointer to the next dword code position
						if (decode_fetchd_imm(val)) {
							// succeeded, use the pointer to avoid code invalidation
							if (!addseg) {
								if (!scaled_reg_used) {
									gen_mov_word_to_reg(ea_reg,(void*)val,true);
								} else {
									DYN_LEA_MEM_REG_VAL(ea_reg,NULL,scaled_reg,scale,0);
									gen_add(ea_reg,(void*)val);
								}
							} else {
								if (!scaled_reg_used) {
									MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
								} else {
									DYN_LEA_SEG_PHYS_REG_VAL(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base),scaled_reg,scale,0);
								}
								gen_add(ea_reg,(void*)val);
							}
							return;
						}
						// couldn't get a pointer, use the current value
						imm=(int32_t)val;

						if (!addseg) {
							if (!scaled_reg_used) {
								gen_mov_dword_to_reg_imm(ea_reg,(uint32_t)imm);
							} else {
								DYN_LEA_MEM_REG_VAL(ea_reg,NULL,scaled_reg,scale,imm);
							}
						} else {
							if (!scaled_reg_used) {
								MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
								if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
							} else {
								DYN_LEA_SEG_PHYS_REG_VAL(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base),scaled_reg,scale,imm);
							}
						}

						return;
					}
					break;
				case 6:base_reg=DRC_REG_ESI;break;
				case 7:base_reg=DRC_REG_EDI;break;
				}
				// basereg, maybe scalereg
				switch (decode.modrm.mod) {
				case 1:
					imm=(int8_t)decode_fetchb();
					break;
				case 2: {
					Bitu val;
					// try to get a pointer to the next dword code position
					if (decode_fetchd_imm(val)) {
						// succeeded, use the pointer to avoid code invalidation
						if (!addseg) {
							if (!scaled_reg_used) {
								MOV_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
								gen_add(ea_reg,(void*)val);
							} else {
								DYN_LEA_REG_VAL_REG_VAL(ea_reg,base_reg,scaled_reg,scale,0);
								gen_add(ea_reg,(void*)val);
							}
						} else {
							if (!scaled_reg_used) {
								MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
							} else {
								DYN_LEA_SEG_PHYS_REG_VAL(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base),scaled_reg,scale,0);
							}
							ADD_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
							gen_add(ea_reg,(void*)val);
						}
						return;
					}
					// couldn't get a pointer, use the current value
					imm=(int32_t)val;
					break;
					}
				}

				if (!addseg) {
					if (!scaled_reg_used) {
						MOV_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
						gen_add_imm(ea_reg,(uint32_t)imm);
					} else {
						DYN_LEA_REG_VAL_REG_VAL(ea_reg,base_reg,scaled_reg,scale,imm);
					}
				} else {
					if (!scaled_reg_used) {
						MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
						ADD_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
						if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
					} else {
						DYN_LEA_SEG_PHYS_REG_VAL(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base),scaled_reg,scale,imm);
						ADD_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
					}
				}

				return;
			}	
			break;	// SIB Break
		case 5:
			if (decode.modrm.mod) {
				base_reg=DRC_REG_EBP;seg_base=DRC_SEG_SS;
			} else {
				// no base, no scalereg
#ifdef DRC_SMC_DISP
				Bitu val;
				if (decode_fetchd_imm(val)) {
					// a modified displacement: read from the code page at run time
					if (!addseg) {
						gen_mov_word_to_reg(ea_reg,(void*)val,true);
					} else {
						MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
						gen_add(ea_reg,(void*)val);
					}
					return;
				}
				imm=(int32_t)val;
#else
				imm=(int32_t)decode_fetchd();
#endif
				if (!addseg) {
					gen_mov_dword_to_reg_imm(ea_reg,(uint32_t)imm);
				} else {
					MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
					if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
				}

				return;
			}
			break;
		case 6:base_reg=DRC_REG_ESI;break;
		case 7:base_reg=DRC_REG_EDI;break;
		}

		// no scalereg, but basereg

		switch (decode.modrm.mod) {
		case 1:
			imm=(int8_t)decode_fetchb();
			break;
		case 2: {
			Bitu val;
			// try to get a pointer to the next dword code position
			if (decode_fetchd_imm(val)) {
				// succeeded, use the pointer to avoid code invalidation
				if (!addseg) {
					MOV_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
					gen_add(ea_reg,(void*)val);
				} else {
					MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
					ADD_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
					gen_add(ea_reg,(void*)val);
				}
				return;
			}
			// couldn't get a pointer, use the current value
			imm=(int32_t)val;
			break;
			}
		}

		if (!addseg) {
			MOV_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
			if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
		} else {
			MOV_SEG_PHYS_TO_HOST_REG(ea_reg,(decode.seg_prefix_used ? decode.seg_prefix : seg_base));
			ADD_REG_VAL_TO_HOST_REG(ea_reg,base_reg);
			if (imm) gen_add_imm(ea_reg,(uint32_t)imm);
		}
	}
}

// save back the address register
static void gen_protect_addr_reg(void) {
#ifdef DRC_PROTECT_ADDR_REG
	gen_mov_word_from_reg(FC_ADDR,&core_dynrec.protected_regs[FC_ADDR],true);
#endif
}

// restore the address register
static void gen_restore_addr_reg(void) {
#ifdef DRC_PROTECT_ADDR_REG
	gen_mov_word_to_reg(FC_ADDR,&core_dynrec.protected_regs[FC_ADDR],true);
#endif
}

// save back an arbitrary register
static void gen_protect_reg(HostReg reg) {
	gen_mov_word_from_reg(reg,&core_dynrec.protected_regs[reg],true);
}

// restore an arbitrary register
static void gen_restore_reg(HostReg reg) {
	gen_mov_word_to_reg(reg,&core_dynrec.protected_regs[reg],true);
}

// restore an arbitrary register into a different register
static void gen_restore_reg(HostReg reg,HostReg dest_reg) {
	gen_mov_word_to_reg(dest_reg,&core_dynrec.protected_regs[reg],true);
}



// flags optimization functions
// they try to find out if a function can be replaced by another
// one that does not generate any flags at all

static Bitu mf_functions_num=0;
static struct {
	uint8_t* pos;
	void* fct_ptr;
	Bitu ftype;
} mf_functions[64];

static void InitFlagsOptimization(void) {
	mf_functions_num=0;
}

// replace all queued functions with their simpler variants
// because the current instruction destroys all condition flags and
// the flags are not required before
static void InvalidateFlags(void) {
#ifdef DRC_FLAGS_INVALIDATION
	// (an instruction that is being dropped decodes as something else, and may need the flags)
	if (GCC_LIKELY(!decode.pf_abort)) for (Bitu ct=0; ct<mf_functions_num; ct++) {
		if (mf_functions[ct].pos) gen_fill_function_ptr(mf_functions[ct].pos,mf_functions[ct].fct_ptr,mf_functions[ct].ftype);
	}
	mf_functions_num=0;
#endif
}

// replace all queued functions with their simpler variants
// because the current instruction destroys all condition flags and
// the flags are not required before
template <typename T> static void InvalidateFlags(const T current_simple_function,Bitu flags_type) {
#ifdef DRC_FLAGS_INVALIDATION
	// (an instruction that is being dropped decodes as something else, and may need the flags)
	if (GCC_LIKELY(!decode.pf_abort)) for (Bitu ct=0; ct<mf_functions_num; ct++) {
		if (mf_functions[ct].pos) gen_fill_function_ptr(mf_functions[ct].pos,mf_functions[ct].fct_ptr,mf_functions[ct].ftype);
	}
	mf_functions_num=1;
	mf_functions[0].pos=cache.pos;
	mf_functions[0].fct_ptr=reinterpret_cast<void*>((uintptr_t)current_simple_function);
	mf_functions[0].ftype=flags_type;
#endif
}

// enqueue this instruction, if later an instruction is encountered that
// destroys all condition flags and the flags weren't needed in-between
// this function can be replaced by a simpler one as well
template <typename T> static void InvalidateFlagsPartially(const T current_simple_function,Bitu flags_type) {
#ifdef DRC_FLAGS_INVALIDATION
	mf_functions[mf_functions_num].pos=cache.pos;
	mf_functions[mf_functions_num].fct_ptr=reinterpret_cast<void*>((uintptr_t)current_simple_function);
	mf_functions[mf_functions_num].ftype=flags_type;
	mf_functions_num++;
#endif
}

// enqueue this instruction, if later an instruction is encountered that
// destroys all condition flags and the flags weren't needed in-between
// this function can be replaced by a simpler one as well
template <typename T> static void InvalidateFlagsPartially(const T current_simple_function,DRC_PTR_SIZE_IM cpos,Bitu flags_type) {
#ifdef DRC_FLAGS_INVALIDATION
	mf_functions[mf_functions_num].pos=(uint8_t*)cpos;
	mf_functions[mf_functions_num].fct_ptr=reinterpret_cast<void*>((uintptr_t)current_simple_function);
	mf_functions[mf_functions_num].ftype=flags_type;
	mf_functions_num++;
#endif
}

#ifdef DRC_INLINE_LAZYFLAGS
// the Jcc that directly follows an ALU op with inline lazy flags (its address, 0 for none) and
// that op's flags type: the Jcc redoes the op on the host and jumps on the host flags
static PhysPt drc_lazy_jcc_at=0;
static Bitu drc_lazy_jcc_ftype=0;

// queue only the flags type of an instruction whose code must not be rewritten (no position):
// the inline conditions of a following Jcc look at the type of the last queued entry
static void dyn_queue_ftype(Bitu flags_type) {
#ifdef DRC_FLAGS_INVALIDATION
	mf_functions[mf_functions_num].pos=nullptr;
	mf_functions[mf_functions_num].fct_ptr=nullptr;
	mf_functions[mf_functions_num].ftype=flags_type;
	mf_functions_num++;
#else
	(void)flags_type;
#endif
}

// the next instruction (not yet decoded) is a Jcc (70h-7Fh, 0Fh 80h-8Fh), without prefixes;
// false when it is not in the current code page
static bool dyn_next_is_jcc(void) {
	if (decode.page.index>=4095) return false;
	const uint8_t b=mem_readb(decode.code);
	if (b>=0x70 && b<=0x7f) return true;
	return b==0x0f && (mem_readb(decode.code+1)&0xf0)==0x80;
}

// a Jcc comes after at most 3 MOV/LEA (88h-8Bh, 8Dh, without prefixes) that leave the flags
// as they are, all in the current code page: the flags of the current instruction are read
static bool dyn_jcc_soon(void) {
	Bitu idx=decode.page.index;
	PhysPt at=decode.code;
	for (unsigned int n=0;n<4;n++) {
		if (idx+2>=4096) return false;
		const uint8_t b=mem_readb(at);
		if (b>=0x70 && b<=0x7f) return true;
		if (b==0x0f) return (mem_readb(at+1)&0xf0)==0x80;
		if (n==3 || !((b>=0x88 && b<=0x8b) || b==0x8d)) return false;
		const uint8_t modrm=mem_readb(at+1);
		const unsigned int mod=modrm>>6u,rm=modrm&7u;
		Bitu len=2;
		if (decode.big_addr) {
			if (mod!=3 && rm==4) {
				if (idx+2>=4095) return false;
				const uint8_t sib=mem_readb(at+2);
				len++;
				if (mod==0 && (sib&7u)==5) len+=4;
			}
			if (mod==0 && rm==5) len+=4;
			else if (mod==1) len+=1;
			else if (mod==2) len+=4;
		} else {
			if (mod==0 && rm==6) len+=2;
			else if (mod==1) len+=1;
			else if (mod==2) len+=2;
		}
		idx+=len;
		at+=(PhysPt)len;
	}
	return false;
}
#endif

// the current function needs the condition flags thus reset the queue
static void AcquireFlags(Bitu flags_mask) {
	(void)flags_mask;

#ifdef DRC_FLAGS_INVALIDATION
	mf_functions_num=0;
#endif
}

/* The instruction being translated continues on a page that can't be used as code (not present, or
 * not code): drop the code generated for it, so the block ends before it, and let the normal core run
 * it, which raises the page fault properly. Flag functions queued for the simplification may lie in the
 * dropped code, so forget them all. The exits of the block (link sites) belong to its last instruction. */
static void dyn_pf_drop_insn(void) {
	cache.pos=decode.insn_cache_pos;
	used_save_info_dynrec=decode.insn_save_info;
	decode.fpu_last=decode.insn_fpu_last;
	decode.block->link[0].site=nullptr;
	decode.block->link[1].site=nullptr;
	InitFlagsOptimization();
#ifdef DRC_INLINE_LAZYFLAGS
	drc_lazy_jcc_at=0;
#endif
	decode.pf_restore=0;
	decode.pf_eip_set=false;
	decode.pf_abort=false;
}
