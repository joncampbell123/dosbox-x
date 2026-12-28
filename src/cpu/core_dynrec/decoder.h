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



#include "decoder_basic.h"
#include "operators.h"
#include "decoder_opcodes.h"

#include "dyn_fpu.h"
#include <stddef.h>

#ifndef DRC_INLINE_FPU_CHECKS
static bool DynFpuInterruptPending()
{
	return PIC_IRQCheck != 0;
}
#endif

// the branch leaves the block after the current instruction
template <typename B> static void dyn_fpu_exit_after(B branch)
{
	save_info_dynrec[used_save_info_dynrec].branch_pos = branch;
	if (!decode.cycles) decode.cycles++;
	save_info_dynrec[used_save_info_dynrec].cycles = decode.cycles;
	save_info_dynrec[used_save_info_dynrec].eip_change =
	        decode.code - decode.code_start;
	if (!cpu.code.big)
		save_info_dynrec[used_save_info_dynrec].eip_change &= 0xffff;
	save_info_dynrec[used_save_info_dynrec].type = normal;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
}

static void dyn_fpu_check_irqrequest()
{
#ifdef DRC_INLINE_FPU_CHECKS
	// PIC_IRQCheck is 0 or 1
	gen_mov_word_to_reg(FC_RETOP,(void*)&PIC_IRQCheck,true);
	dyn_fpu_exit_after(gen_create_branch_long_nonzero(FC_RETOP, true));
#else
	gen_call_function_raw(DynFpuInterruptPending);
	dyn_fpu_exit_after(gen_create_branch_long_nonzero(FC_RETOP, false));
#endif
}

#ifdef DRC_DH_FPU
static void dh_emit_mode_exit(void);
static bool dh_fpu_block(void);
#endif

// dh_mode: the block is translated for the host FPU (dyn_fpu_dh.h), and this instruction
// ran in the common FPU code and may have unmasked an exception. An exception of the
// instruction comes at the next one that waits (dyn_fpu_wait)
static void dyn_fpu_post_instruction(bool dh_mode=false)
{
#ifdef DRC_DH_FPU
	if (dh_mode) dh_emit_mode_exit();
#else
	(void)dh_mode;
#endif
	dyn_fpu_check_irqrequest();
}

static void dyn_fpu_post_wait()
{
	gen_call_function_raw(FPU_NumericException);
	dyn_check_exception(FC_RETOP);
	dyn_fpu_check_irqrequest();
}

// an exception of an earlier x87 instruction, before one that waits for it (dyn_fpu_get_modrm)
static void dyn_fpu_wait()
{
#ifdef DRC_DH_FPU
	// all exceptions are masked in these blocks
	if (dh_fpu_block()) return;
#endif
#ifdef DRC_INLINE_FPU_CHECKS
	// FPU_NumericException does nothing unless an unmasked exception is
	// pending: (sw & ~cw & 3Fh) != 0
	uint8_t* none=gen_fpu_no_unmasked_exception();
#endif
	gen_call_function_raw(FPU_NumericException);
	dyn_check_exception(FC_RETOP);
#ifdef DRC_INLINE_FPU_CHECKS
	gen_im_fill(none);
#endif
}

static void dyn_fpu_pre_instruction()
{
#ifdef DRC_INLINE_FPU_CHECKS
	// FPU_CoprocessorException does nothing unless CR0.EM or CR0.TS is set
	uint8_t* none=gen_fpu_no_coprocessor_exception();
#endif
	gen_call_function_raw(FPU_CoprocessorException);
	dyn_check_exception(FC_RETOP);
#ifdef DRC_INLINE_FPU_CHECKS
	gen_im_fill(none);
#endif
}

#ifdef DRC_DH_FPU
#include "dyn_fpu_dh.h"
#define DYN_FPU_ESC(n,p6)											\
			if (!enable_fpu) goto let_normal_core_handle_it;		\
			if (p6 && dyn_fpu_is_p6_instruction(n)) goto let_normal_core_handle_it; \
			dyn_fpu_pre_instruction();								\
			if (drc_dh.active) {									\
				dh_fpu_instruction(n,dyn_fpu_esc##n);				\
				break;												\
			}														\
			dyn_fpu_esc##n();										\
			dyn_fpu_post_instruction();								\
			break;
#else
#define DYN_FPU_ESC(n,p6)											\
			if (!enable_fpu) goto let_normal_core_handle_it;		\
			if (p6 && dyn_fpu_is_p6_instruction(n)) goto let_normal_core_handle_it; \
			dyn_fpu_pre_instruction();								\
			dyn_fpu_esc##n();										\
			dyn_fpu_post_instruction();								\
			break;
#endif

#if C_FPU
#include "media_insn.h"

#ifdef DRC_DH_FPU
// before an instruction that uses the XMM registers with SSE2, and the MMX registers without it
static void dh_fpu_flush_no_sse2(void) {
	if (!CPU_SSE2()) dh_fpu_flush();
}
#endif

/* An MMX or SSE instruction that stores a register. If that changed the code of the block it is in, the rest of the
 * block is out of date: leave it, the normal core does the store once more and goes on from there. */
static bool dynrec_media_store(uint32_t insn,PhysPt ea,const CacheBlockDynRec * block) {
	if (CPU_MediaInsn(insn,ea)) return true;
	if (GCC_LIKELY(block->page.handler!=nullptr)) return false;
	cpu.exception.which=SMC_CURRENT_BLOCK;
	return true;
}

// is 0F op (map: 0F 38 op, 0F 3A op) with a memory operand a store?
static bool dyn_media_is_store(uint8_t op,unsigned int map,unsigned int prefix) {
	if (map==MEDIA_MAP_0F38) return false;
	if (map==MEDIA_MAP_0F3A) return op>=0x14 && op<=0x17;	// PEXTRx, EXTRACTPS
	switch (op) {
		case 0x11:case 0x13:case 0x17:case 0x29:case 0x2b:case 0x7f:
		case 0xae:case 0xc3:case 0xd6:case 0xe7:
			return true;
		case 0x7e:		// F3: MOVQ to a register
			return prefix!=MP_F3 || !CPU_HasSSE2();
		default:
			return false;
	}
}

/* MMX, 3DNow! and SSE instructions, 0F op: a call of CPU_MediaInsn, which has the checks (CPU type, CR0, CR4,
 * segment limit, alignment) and raises the exceptions. False if they are left to the normal core. */
static bool dyn_media(uint8_t op) {
	if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) return false;
	// two prefixes that select an instruction: only the normal core knows which one was the last
	const bool prefix66=(decode.big_op!=cpu.code.big);
	if (prefix66 && decode.rep!=REP_NONE) return false;
	const unsigned int prefix=prefix66 ? MP_66 : (decode.rep==REP_NZ) ? MP_F2 : (decode.rep==REP_Z) ? MP_F3 : MP_NONE;

	const uint8_t first=op;
	unsigned int map=MEDIA_MAP_0F;
	if (op==0x38 || op==0x3a) {
		if (!CPU_HasSSE4()) return false;
		map=(op==0x38) ? MEDIA_MAP_0F38 : MEDIA_MAP_0F3A;
		op=decode_fetchb();
	}
	const bool no_modrm=(first==0x77 || first==0x0e);	// EMMS, FEMMS
	uint8_t modrm=0,imm=0,seg=0;
	bool memory=false;
	if (!no_modrm) {
		dyn_get_modrm();
		modrm=(uint8_t)((decode.modrm.mod<<6)|(decode.modrm.reg<<3)|decode.modrm.rm);
		memory=(decode.modrm.mod<3);
		// FXSAVE, FXRSTOR and what came later: rare, and they use the whole FPU state
		if (first==0xae && (decode.modrm.reg<2 || decode.modrm.reg==4)) return false;
		if (memory) {
			dyn_fill_ea(FC_ADDR);
			seg=decode.ea_seg;
			decode.ea_seg=DRC_EA_SEG_NONE;
		}
		if ((first>=0x70 && first<=0x73) || first==0xc2 || (first>=0xc4 && first<=0xc6) || first==0x0f || first==0x3a) imm=decode_fetchb();
	}

#ifdef DRC_DH_FPU
	if (drc_dh.active) {
		// the MMX registers are in the host FPU
		if (first==0x2a || first==0x2c || first==0x2d) {
			if (prefix==MP_NONE || prefix==MP_66) gen_call_function_raw(dh_fpu_flush);
		}
		else if (first==0x0f || first==0x0e || first==0x38 || first==0x3a || (first>=0x60 && first!=0xc2 && first!=0xc6)) {
			if (prefix==MP_NONE || first==0xd6) gen_call_function_raw(dh_fpu_flush);
			else gen_call_function_raw(dh_fpu_flush_no_sse2);
		}
	}
#endif
	// COMISS, UCOMISS, POPCNT, PTEST and PCMPxSTRx fill the flags and change some or all of them
	if (first==0x2e || first==0x2f || first==0xb8 || (first==0x38 && op==0x17) ||
		(first==0x3a && op>=0x60 && op<=0x63)) AcquireFlags(FMASK_TEST);

	const uint32_t insn=MediaInsn(op,modrm,imm,map,prefix,decode.big_op,seg);
	if (memory) {
		if (dyn_media_is_store(op,map,prefix)) gen_call_function_IRA(dyn_pf(dynrec_media_store),insn,FC_ADDR,(DRC_PTR_SIZE_IM)decode.block);
		else gen_call_function_IR(dyn_pf(CPU_MediaInsn),insn,FC_ADDR);
		dyn_check_pagefault();
	}
	else gen_call_function_II(CPU_MediaInsn,insn,0);
	dyn_check_exception(FC_RETOP);
	return true;
}
#endif

#include "lock.h"
static INLINE uint8_t LockPrefixRead(PhysPt address) {
	return mem_readb(address);
}

/*
	The function CreateCacheBlock translates the instruction stream
	until either an unhandled instruction is found, the maximum
	number of translated instructions is reached or some critical
	instruction is encountered.
*/

#ifdef CPU_FPU
/* FCMOVcc, FCOMI and the other Pentium Pro FPU instructions raise #UD on earlier CPUs:
 * hand them to the normal core, which raises it. A ModR/M byte on the next page is left
 * to the normal core too, so that this look-ahead cannot fault. */
static bool dyn_fpu_is_p6_instruction(const unsigned int esc) {
	if (CPU_ArchitectureType >= CPU_ARCHTYPE_PPROSLOW) return false;
	if (decode.page.index >= 4096) return true;
	return FPU_IsP6Instruction(esc,mem_readb(decode.code));
}
#endif

static CacheBlockDynRec * CreateCacheBlock(CodePageHandlerDynRec * codepage,PhysPt start,Bitu max_opcodes) {
	cache_remap_rw();
	perf_jit_block_start();

	// initialize a load of variables
	decode.code_start=start;
	decode.code=start;
	decode.page.code=codepage;
	decode.page.index=start&4095;
	decode.page.wmap=codepage->write_map;
	decode.page.invmap=codepage->invalidation_map;
	decode.page.first=start >> 12;
	decode.active_block=decode.block=cache_openblock();
	decode.block->page.start=(uint16_t)decode.page.index;
	codepage->AddCacheBlock(decode.block);

	InitFlagsOptimization();

#ifdef DRC_PAGING_SAFE
	decode.pf_safe=true;
#else
	decode.pf_safe=false;
#endif
	decode.pf_abort=false;
	decode.pf_restore=0;
	decode.pf_eip_set=false;
	decode.insn_cache_pos=nullptr;
	decode.insn_save_info=0;

	// every codeblock that is run sets cache.block.running to itself
	// so the block linking knows the last executed block
#ifndef DRC_LINK_PATCH
	gen_mov_direct_ptr(&cache.block.running,(DRC_PTR_SIZE_IM)decode.block);
#endif

	// start with the cycles check
	gen_mov_word_to_reg(FC_RETOP,&CPU_Cycles,true);
	save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_leqzero(FC_RETOP);
	save_info_dynrec[used_save_info_dynrec].type=cycle_check;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;

	decode.cycles=0;
	dyn_fpu_last_forget();
	decode.insn_fpu_last=decode.fpu_last;
#ifdef DYN_IDLE_SKIP
	dyn_idle.next=0;
	dyn_idle.active=dyn_idle_scan(start,true);
	if (dyn_idle.active) gen_mov_direct_ptr(&dyn_idle_slowread,(DRC_PTR_SIZE_IM)0);
#endif
	// Stop while the largest opcodes seen and the stubs owed still fit the cache block; the
	// reserve is an estimate from this block's own opcodes, not a proof.
	bool started=false,sti_shadow=false;
	Bitu sti_run=0;
	// A run of STI grants an extra opcode each; cap it well inside the cache block, whose byte check
	// is skipped while the shadow is pending, so the 33rd STI ends the block.
	const Bitu sti_run_max=32;
	Bitu op_bytes_max=0,op_stubs_max=0,op_stubs=0;
	const uint8_t* op_pos=nullptr;
#ifdef DRC_INLINE_LAZYFLAGS
	drc_lazy_jcc_at=0;
#endif
	while (max_opcodes--) {
		// an opcode adds at most four saved entries (an x87 escape's two checks, its irq and the
		// page fault check of its helper call)
		if (used_save_info_dynrec + 5 > 512) break;
		if (started) {
			const Bitu bytes=(Bitu)(cache.pos-op_pos);
			if (bytes>op_bytes_max) op_bytes_max=bytes;
			const Bitu stubs=used_save_info_dynrec-op_stubs;
			if (stubs>op_stubs_max) op_stubs_max=stubs;
			const Bitu used=(Bitu)(cache.pos-decode.block->cache.start);
			// the opcode after an STI is always decoded: the interrupt it enables waits for it
			if (!sti_shadow && used+256/*dyn_check_crosspage*/+3*op_bytes_max+(used_save_info_dynrec+op_stubs_max+1)*dyn_stub_bytes_max>decode.block->cache.size) break;
		}
		if (GCC_UNLIKELY(decode.pf_abort)) goto illegalopcode;
		decode.pf_restore=0;
		decode.pf_eip_set=false;
		decode.insn_cache_pos=cache.pos;
		decode.insn_save_info=used_save_info_dynrec;
		decode.insn_fpu_last=decode.fpu_last;
		sti_shadow=false;
		op_pos=cache.pos;
		op_stubs=used_save_info_dynrec;
		started=true;
		// Init prefixes
		decode.big_addr=cpu.code.big;
		decode.big_op=cpu.code.big;
		decode.seg_prefix=0;
		decode.seg_prefix_used=false;
		decode.rep=REP_NONE;
		decode.ea_seg=DRC_EA_SEG_NONE;
		decode.cycles++;
		decode.op_start=decode.code;
#ifdef DYN_IDLE_SKIP
		dyn_idle_next(decode.op_start,decode.code_start);
#endif
restart_prefix:
		Bitu opcode;
		if (!decode.page.invmap) opcode=decode_fetchb();
		else {
			// some entries in the invalidation map, see if the next
			// instruction is known to be modified a lot
			if (decode.page.index<4096) {
				if (GCC_UNLIKELY(decode.page.invmap[decode.page.index]>=4)) goto illegalopcode;
				opcode=decode_fetchb();
			} else {
				// switch to the next page
				opcode=decode_fetchb();
				if (GCC_UNLIKELY(decode.page.invmap && 
					(decode.page.invmap[decode.page.index-1]>=4))) goto illegalopcode;
			}
		}
		switch (opcode) {
		// instructions 'op reg8,reg8' and 'op [],reg8'
		case 0x00:dyn_dop_ebgb(DOP_ADD);break;
		case 0x08:dyn_dop_ebgb(DOP_OR);break;
		case 0x10:dyn_dop_ebgb(DOP_ADC);break;
		case 0x18:dyn_dop_ebgb(DOP_SBB);break;
		case 0x20:dyn_dop_ebgb(DOP_AND);break;
		case 0x28:dyn_dop_ebgb(DOP_SUB);break;
		case 0x30:dyn_dop_ebgb(DOP_XOR);break;
		case 0x38:dyn_dop_ebgb(DOP_CMP);break;

		// instructions 'op reg8,reg8' and 'op reg8,[]'
		case 0x02:dyn_dop_gbeb(DOP_ADD);break;
		case 0x0a:dyn_dop_gbeb(DOP_OR);break;
		case 0x12:dyn_dop_gbeb(DOP_ADC);break;
		case 0x1a:dyn_dop_gbeb(DOP_SBB);break;
		case 0x22:dyn_dop_gbeb(DOP_AND);break;
		case 0x2a:dyn_dop_gbeb(DOP_SUB);break;
		case 0x32:dyn_dop_gbeb(DOP_XOR);break;
		case 0x3a:dyn_dop_gbeb(DOP_CMP);break;

		// instructions 'op reg16/32,reg16/32' and 'op [],reg16/32'
		case 0x01:dyn_dop_evgv(DOP_ADD);break;
		case 0x09:dyn_dop_evgv(DOP_OR);break;
		case 0x11:dyn_dop_evgv(DOP_ADC);break;
		case 0x19:dyn_dop_evgv(DOP_SBB);break;
		case 0x21:dyn_dop_evgv(DOP_AND);break;
		case 0x29:dyn_dop_evgv(DOP_SUB);break;
		case 0x31:dyn_dop_evgv(DOP_XOR);break;
		case 0x39:dyn_dop_evgv(DOP_CMP);break;

		// instructions 'op reg16/32,reg16/32' and 'op reg16/32,[]'
		case 0x03:dyn_dop_gvev(DOP_ADD);break;
		case 0x0b:dyn_dop_gvev(DOP_OR);break;
		case 0x13:dyn_dop_gvev(DOP_ADC);break;
		case 0x1b:dyn_dop_gvev(DOP_SBB);break;
		case 0x23:dyn_dop_gvev(DOP_AND);break;
		case 0x2b:dyn_dop_gvev(DOP_SUB);break;
		case 0x33:dyn_dop_gvev(DOP_XOR);break;
		case 0x3b:dyn_dop_gvev(DOP_CMP);break;

		// instructions 'op reg8,imm8'
		case 0x04:dyn_dop_byte_imm(DOP_ADD,DRC_REG_EAX,0);break;
		case 0x0c:dyn_dop_byte_imm(DOP_OR,DRC_REG_EAX,0);break;
		case 0x14:dyn_dop_byte_imm(DOP_ADC,DRC_REG_EAX,0);break;
		case 0x1c:dyn_dop_byte_imm(DOP_SBB,DRC_REG_EAX,0);break;
		case 0x24:dyn_dop_byte_imm(DOP_AND,DRC_REG_EAX,0);break;
		case 0x2c:dyn_dop_byte_imm(DOP_SUB,DRC_REG_EAX,0);break;
		case 0x34:dyn_dop_byte_imm(DOP_XOR,DRC_REG_EAX,0);break;
		case 0x3c:dyn_dop_byte_imm(DOP_CMP,DRC_REG_EAX,0);break;

		// instructions 'op reg16/32,imm16/32'
		case 0x05:dyn_dop_word_imm(DOP_ADD,DRC_REG_EAX);break;
		case 0x0d:dyn_dop_word_imm_old(DOP_OR,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x15:dyn_dop_word_imm_old(DOP_ADC,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x1d:dyn_dop_word_imm_old(DOP_SBB,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x25:dyn_dop_word_imm(DOP_AND,DRC_REG_EAX);break;
		case 0x2d:dyn_dop_word_imm_old(DOP_SUB,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x35:dyn_dop_word_imm_old(DOP_XOR,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;
		case 0x3d:dyn_dop_word_imm_old(DOP_CMP,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;

		// push segment register onto stack
		case 0x06:dyn_push_seg(DRC_SEG_ES);break;
		case 0x0e:dyn_push_seg(DRC_SEG_CS);break;
		case 0x16:dyn_push_seg(DRC_SEG_SS);break;
		case 0x1e:dyn_push_seg(DRC_SEG_DS);break;

		// pop segment register from stack
		case 0x07:dyn_pop_seg(DRC_SEG_ES);break;
		case 0x17:dyn_pop_seg(DRC_SEG_SS);break;
		case 0x1f:dyn_pop_seg(DRC_SEG_DS);break;

		// segment prefixes
		case 0x26:dyn_segprefix(DRC_SEG_ES);goto restart_prefix;
		case 0x2e:dyn_segprefix(DRC_SEG_CS);goto restart_prefix;
		case 0x36:dyn_segprefix(DRC_SEG_SS);goto restart_prefix;
		case 0x3e:dyn_segprefix(DRC_SEG_DS);goto restart_prefix;
		case 0x64:dyn_segprefix(DRC_SEG_FS);goto restart_prefix;
		case 0x65:dyn_segprefix(DRC_SEG_GS);goto restart_prefix;

//		case 0x27: DAA missing
//		case 0x2f: DAS missing
//		case 0x37: AAA missing
//		case 0x3f: AAS missing

		// dual opcodes
		case 0x0f:
		{
			Bitu dual_code=decode_fetchb();
			switch (dual_code) {
				case 0x00:
					if ((reg_flags & FLAG_VM) || (!cpu.pmode)) goto illegalopcode;
					dyn_get_modrm();
					// LLDT and LTR check the CPL, which blocks are not keyed on; /6 and /7 are undefined
					if (decode.modrm.reg==2 || decode.modrm.reg==3 || decode.modrm.reg>5) goto illegalopcode;
					dyn_grp6();
					break;
				case 0x01:
					dyn_get_modrm();
					// LGDT, LIDT and INVLPG check the CPL too; /5 and the other register forms are undefined
					if (decode.modrm.reg!=4 && decode.modrm.reg!=6 && (decode.modrm.reg>1 || decode.modrm.mod==3)) goto illegalopcode;
					if (dyn_grp7()) goto finish_block;
					break;
/*				case 0x02:
					if ((reg_flags & FLAG_VM) || (!cpu.pmode)) goto illegalopcode;
					dyn_larlsl(true);
					break;
				case 0x03:
					if ((reg_flags & FLAG_VM) || (!cpu.pmode)) goto illegalopcode;
					dyn_larlsl(false);
					break; */

#if C_FPU
				// MMX, 3DNow! and SSE. Not MASKMOVQ (F7), which writes to EDI
				case 0x0e:case 0x0f:
				case 0x10:case 0x11:case 0x12:case 0x13:case 0x14:case 0x15:case 0x16:case 0x17:
				case 0x28:case 0x29:case 0x2a:case 0x2b:case 0x2c:case 0x2d:case 0x2e:case 0x2f:
				case 0x38:case 0x3a:
				case 0x50:case 0x51:case 0x52:case 0x53:case 0x54:case 0x55:case 0x56:case 0x57:
				case 0x58:case 0x59:case 0x5a:case 0x5b:case 0x5c:case 0x5d:case 0x5e:case 0x5f:
				case 0x60:case 0x61:case 0x62:case 0x63:case 0x64:case 0x65:case 0x66:case 0x67:
				case 0x68:case 0x69:case 0x6a:case 0x6b:case 0x6c:case 0x6d:case 0x6e:case 0x6f:
				case 0x70:case 0x71:case 0x72:case 0x73:case 0x74:case 0x75:case 0x76:case 0x77:
				case 0x7c:case 0x7d:case 0x7e:case 0x7f:
				case 0xae:case 0xb8:case 0xc2:case 0xc3:case 0xc4:case 0xc5:case 0xc6:
				case 0xd0:case 0xd1:case 0xd2:case 0xd3:case 0xd4:case 0xd5:case 0xd6:case 0xd7:
				case 0xd8:case 0xd9:case 0xda:case 0xdb:case 0xdc:case 0xdd:case 0xde:case 0xdf:
				case 0xe0:case 0xe1:case 0xe2:case 0xe3:case 0xe4:case 0xe5:case 0xe6:case 0xe7:
				case 0xe8:case 0xe9:case 0xea:case 0xeb:case 0xec:case 0xed:case 0xee:case 0xef:
				case 0xf0:case 0xf1:case 0xf2:case 0xf3:case 0xf4:case 0xf5:case 0xf6:
				case 0xf8:case 0xf9:case 0xfa:case 0xfb:case 0xfc:case 0xfd:case 0xfe:
					if (!dyn_media((uint8_t)dual_code)) goto illegalopcode;
					break;
#endif

				// PREFETCH, PREFETCHW (AMD)
				case 0x0d:
					if (!CPU_Has3DNow()) goto illegalopcode;
					dyn_get_modrm();
					if (decode.modrm.mod==3) goto illegalopcode;
					dyn_fill_ea(FC_ADDR,false);
					break;

				// PREFETCHh and hinting NOPs
				case 0x18:
				case 0x19:case 0x1a:case 0x1b:case 0x1c:case 0x1d:case 0x1e:case 0x1f:
					if (CPU_ArchitectureType<CPU_ARCHTYPE_PPROSLOW) goto illegalopcode;
					dyn_get_modrm();	// NOP Ev: decode the operand bytes, access nothing
					if (decode.modrm.mod<3) dyn_fill_ea(FC_ADDR,false);
					break;

				case 0x20:dyn_mov_from_crx();break;
				case 0x22:dyn_mov_to_crx();goto finish_block;

				// short conditional jumps
				case 0x80:case 0x81:case 0x82:case 0x83:case 0x84:case 0x85:case 0x86:case 0x87:	
				case 0x88:case 0x89:case 0x8a:case 0x8b:case 0x8c:case 0x8d:case 0x8e:case 0x8f:	
					dyn_branched_exit((BranchTypes)(dual_code&0xf),
						decode.big_op ? (int32_t)decode_fetchd() : (int16_t)decode_fetchw());
					goto finish_block;

				// conditional byte set instructions
				case 0x90:case 0x91:case 0x92:case 0x93:case 0x94:case 0x95:case 0x96:case 0x97:
				case 0x98:case 0x99:case 0x9a:case 0x9b:case 0x9c:case 0x9d:case 0x9e:case 0x9f:
					dyn_set_byte_on_condition((BranchTypes)(dual_code&0xf));
					break;

				// conditional moves
				case 0x40:case 0x41:case 0x42:case 0x43:case 0x44:case 0x45:case 0x46:case 0x47:
				case 0x48:case 0x49:case 0x4a:case 0x4b:case 0x4c:case 0x4d:case 0x4e:case 0x4f:
					if (CPU_ArchitectureType<CPU_ARCHTYPE_PPROSLOW) goto illegalopcode;
					dyn_cmov_gvev((BranchTypes)(dual_code&0xf));
					break;

				// byte swaps
				case 0xc8:case 0xc9:case 0xca:case 0xcb:case 0xcc:case 0xcd:case 0xce:case 0xcf:
					if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
					dyn_bswap(dual_code&7);
					break;

				// CMPXCHG
				case 0xb0:
					if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
					dyn_cmpxchg_ebgb();
					break;
				case 0xb1:
					if (CPU_ArchitectureType<(decode.big_op ? CPU_ARCHTYPE_486NEW : CPU_ARCHTYPE_486OLD)) goto illegalopcode;
					dyn_cmpxchg_evgv();
					break;

				// XADD
				case 0xc0:
					if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
					dyn_xadd_ebgb();
					break;
				case 0xc1:
					if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
					dyn_xadd_evgv();
					break;

				// bit tests
				case 0xa3:dyn_bit_test(0,false);break;
				case 0xab:dyn_bit_test(1,false);break;
				case 0xb3:dyn_bit_test(2,false);break;
				case 0xbb:dyn_bit_test(3,false);break;
				case 0xba:
					// the ModR/M byte on the next page is left to the normal core, so this look-ahead cannot fault
					if (decode.page.index>=4096) goto illegalopcode;
					if ((mem_readb(decode.code) & 0x20) == 0) goto illegalopcode;	// /0-/3 are invalid
					dyn_bit_test(0,true);
					break;
				case 0xbc:dyn_bit_scan(false);break;
				case 0xbd:dyn_bit_scan(true);break;

				// push/pop segment registers
				case 0xa0:dyn_push_seg(DRC_SEG_FS);break;
				case 0xa1:dyn_pop_seg(DRC_SEG_FS);break;
				case 0xa8:dyn_push_seg(DRC_SEG_GS);break;
				case 0xa9:dyn_pop_seg(DRC_SEG_GS);break;

				// double shift instructions
				case 0xa4:dyn_dshift_ev_gv(true,true);break;
				case 0xa5:dyn_dshift_ev_gv(true,false);break;
				case 0xac:dyn_dshift_ev_gv(false,true);break;
				case 0xad:dyn_dshift_ev_gv(false,false);break;

				case 0xaf:dyn_imul_gvev(0);break;

				// lfs
				case 0xb4:
					dyn_get_modrm();
					if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
					dyn_load_seg_off_ea(DRC_SEG_FS);
					break;
				// lgs
				case 0xb5:
					dyn_get_modrm();
					if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
					dyn_load_seg_off_ea(DRC_SEG_GS);
					break;

				// zero-extending moves
				case 0xb6:dyn_movx_ev_gb(false);break;
				case 0xb7:dyn_movx_ev_gw(false);break;

				// sign-extending moves
				case 0xbe:dyn_movx_ev_gb(true);break;
				case 0xbf:dyn_movx_ev_gw(true);break;

				default:
#if DYN_LOG
//					LOG_MSG("Unhandled dual opcode 0F%02X",dual_code);
#endif
					goto illegalopcode;
			}
			break;
		}

		// 'inc/dec reg16/32'
		case 0x40:case 0x41:case 0x42:case 0x43:case 0x44:case 0x45:case 0x46:case 0x47:	
			dyn_sop_word(SOP_INC,opcode&7);
			break;
		case 0x48:case 0x49:case 0x4a:case 0x4b:case 0x4c:case 0x4d:case 0x4e:case 0x4f:	
			dyn_sop_word(SOP_DEC,opcode&7);
			break;

		// 'push/pop reg16/32'
		case 0x50:case 0x51:case 0x52:case 0x53:case 0x54:case 0x55:case 0x56:case 0x57:	
			dyn_push_reg(opcode&7);
			break;
		case 0x58:case 0x59:case 0x5a:case 0x5b:case 0x5c:case 0x5d:case 0x5e:case 0x5f:	
			dyn_pop_reg(opcode&7);
			break;

		case 0x60:
			if (decode.big_op) gen_call_function_raw(dyn_pf(dynrec_pusha_dword));
			else gen_call_function_raw(dyn_pf(dynrec_pusha_word));
			dyn_check_pagefault();
			dyn_check_exception(FC_RETOP);
			break;
		case 0x61:
			if (decode.big_op) gen_call_function_raw(dyn_pf(dynrec_popa_dword));
			else gen_call_function_raw(dyn_pf(dynrec_popa_word));
			dyn_check_pagefault();
			dyn_check_exception(FC_RETOP);
			break;

//		case 0x62: BOUND missing
//		case 0x61: ARPL missing

		case 0x66:decode.big_op=!cpu.code.big;goto restart_prefix;
		case 0x67:decode.big_addr=!cpu.code.big;goto restart_prefix;
		case 0xf0:	// lock
			// the look-ahead must not fault: near the end of the page the normal core runs it
			if (decode.page.index >= 4096-16) goto illegalopcode;
			if (CPU_ArchitectureType >= CPU_ARCHTYPE_80186 &&
				!CPU_LockPrefixValid(decode.code, LockPrefixRead))
				goto illegalopcode;
			goto restart_prefix;

		// 'push imm8/16/32'
		case 0x68:
			dyn_push_word_imm(decode.big_op ? decode_fetchd() :  decode_fetchw());
			break;
		case 0x6a:
			dyn_push_byte_imm((int8_t)decode_fetchb());
			break;

		// signed multiplication
		case 0x69:dyn_imul_gvev(decode.big_op ? 4 : 2);break;
		case 0x6b:dyn_imul_gvev(1);break;

//		case 0x6c to 0x6f missing (ins/outs)

		// short conditional jumps
		case 0x70:case 0x71:case 0x72:case 0x73:case 0x74:case 0x75:case 0x76:case 0x77:	
		case 0x78:case 0x79:case 0x7a:case 0x7b:case 0x7c:case 0x7d:case 0x7e:case 0x7f:	
			dyn_branched_exit((BranchTypes)(opcode&0xf),(int8_t)decode_fetchb());	
			goto finish_block;

		// 'op []/reg8,imm8'
		case 0x80:
		case 0x82:dyn_grp1_eb_ib();break;

		// 'op []/reg16/32,imm16/32'
		case 0x81:dyn_grp1_ev_iv(false);break;
		case 0x83:dyn_grp1_ev_iv(true);break;

		// 'test []/reg8/16/32,reg8/16/32'
		case 0x84:dyn_dop_gbeb(DOP_TEST);break;
		case 0x85:dyn_dop_gvev(DOP_TEST);break;

		// 'xchg reg8/16/32,[]/reg8/16/32'
		case 0x86:dyn_dop_ebgb_xchg();break;
		case 0x87:dyn_dop_evgv_xchg();break;

		// 'mov []/reg8/16/32,reg8/16/32'
		case 0x88:dyn_dop_ebgb_mov();break;
		case 0x89:dyn_dop_evgv_mov();break;
		// 'mov reg8/16/32,[]/reg8/16/32'
		case 0x8a:dyn_dop_gbeb_mov();break;
		case 0x8b:dyn_dop_gvev_mov();break;

		// move segment register into memory or a 16bit register
		case 0x8c:dyn_mov_ev_seg();break;

		// load effective address
		case 0x8d:
			dyn_get_modrm();
			if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;  // Direct register causes #UD exception
			dyn_lea();
			break;

		// move a value from memory or a 16bit register into a segment register
		case 0x8e:
			dyn_get_modrm();
			// MOV CS and segment registers 6/7 raise #UD
			if (GCC_UNLIKELY(decode.modrm.reg==DRC_SEG_CS || decode.modrm.reg>DRC_SEG_GS)) goto illegalopcode;
			dyn_mov_seg_ev();
			break;

		// 'pop []'
		case 0x8f:dyn_pop_ev();break;

		case 0x90:	// nop
			break;

		case 0x91:case 0x92:case 0x93:case 0x94:case 0x95:case 0x96:case 0x97:
			dyn_xchg_ax(opcode&7);
			break;

		// sign-extend al into ax/sign-extend ax into eax
		case 0x98:dyn_cbw();break;
		// sign-extend ax into dx:ax/sign-extend eax into edx:eax
		case 0x99:dyn_cwd();break;

		case 0x9a:dyn_call_far_imm();goto finish_block;

		case 0x9b:	// wait
			gen_call_function_raw(FPU_WaitException);
			dyn_check_exception(FC_RETOP);
#ifdef CPU_FPU
			dyn_fpu_post_wait();
#endif
			break;

		case 0x9c:	// pushf
			AcquireFlags(FMASK_TEST);
			{ gen_call_function_I(dyn_pf(CPU_PUSHF),decode.big_op); dyn_check_pagefault(); }
			dyn_check_exception(FC_RETOP);
			break;
		case 0x9d:	// popf
			{ gen_call_function_I(dyn_pf(CPU_POPF),decode.big_op); dyn_check_pagefault(); }
			dyn_check_exception(FC_RETOP);
			dyn_check_trapflag();
			InvalidateFlags();
			break;

		case 0x9e:dyn_sahf();break;
//		case 0x9f: LAHF missing

		// 'mov al/ax,[]'
		case 0xa0:
			dyn_mov_byte_al_direct(decode.big_addr ? decode_fetchd() : decode_fetchw());
			break;
		case 0xa1:
			dyn_mov_byte_ax_direct(decode.big_addr ? decode_fetchd() : decode_fetchw());
			break;
		// 'mov [],al/ax'
		case 0xa2:
			dyn_mov_byte_direct_al();
			break;
		case 0xa3:
			dyn_mov_byte_direct_ax(decode.big_addr ? decode_fetchd() : decode_fetchw());
			break;


//		case 0xa4 to 0xaf string operations

		// movsb/w/d
		case 0xa4:dyn_string(STR_MOVSB);break;
		case 0xa5:dyn_string(decode.big_op ? STR_MOVSD : STR_MOVSW);break;

		// stosb/w/d
		case 0xaa:dyn_string(STR_STOSB);break;
		case 0xab:dyn_string(decode.big_op ? STR_STOSD : STR_STOSW);break;

		// lodsb/w/d
		case 0xac:dyn_string(STR_LODSB);break;
		case 0xad:dyn_string(decode.big_op ? STR_LODSD : STR_LODSW);break;

		// cmpsb/w/d, scasb/w/d
		case 0xa6:dyn_string_compare(STR_CMPSB);break;
		case 0xa7:dyn_string_compare(decode.big_op ? STR_CMPSD : STR_CMPSW);break;
		case 0xae:dyn_string_compare(STR_SCASB);break;
		case 0xaf:dyn_string_compare(decode.big_op ? STR_SCASD : STR_SCASW);break;


		// 'test reg8/16/32,imm8/16/32'
		case 0xa8:dyn_dop_byte_imm(DOP_TEST,DRC_REG_EAX,0);break;
		case 0xa9:dyn_dop_word_imm_old(DOP_TEST,DRC_REG_EAX,decode.big_op ? decode_fetchd() :  decode_fetchw());break;

		// 'mov reg8/16/32,imm8/16/32'
		case 0xb0:case 0xb1:case 0xb2:case 0xb3:case 0xb4:case 0xb5:case 0xb6:case 0xb7:	
			dyn_mov_byte_imm(opcode&3,(opcode>>2)&1,decode_fetchb());
			break;
		case 0xb8:case 0xb9:case 0xba:case 0xbb:case 0xbc:case 0xbd:case 0xbe:case 0xbf:	
			dyn_mov_word_imm(opcode&7);
			break;

		// 'shiftop []/reg8,imm8/1/cl'
		case 0xc0:dyn_grp2_eb(grp2_imm);break;
		case 0xd0:dyn_grp2_eb(grp2_1);break;
		case 0xd2:dyn_grp2_eb(grp2_cl);break;

		// 'shiftop []/reg16/32,imm8/1/cl'
		case 0xc1:dyn_grp2_ev(grp2_imm);break;
		case 0xd1:dyn_grp2_ev(grp2_1);break;
		case 0xd3:dyn_grp2_ev(grp2_cl);break;

		// retn [param]
		case 0xc2:dyn_ret_near(decode_fetchw());goto finish_block;
		case 0xc3:dyn_ret_near(0);goto finish_block;

		// les
		case 0xc4:
			dyn_get_modrm();
			if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
			dyn_load_seg_off_ea(DRC_SEG_ES);
			break;
		// lds
		case 0xc5:
			dyn_get_modrm();
			if (GCC_UNLIKELY(decode.modrm.mod==3)) goto illegalopcode;
			dyn_load_seg_off_ea(DRC_SEG_DS);break;

		// 'mov []/reg8/16/32,imm8/16/32'
		case 0xc6:dyn_dop_ebib_mov();break;
		case 0xc7:dyn_dop_eviv_mov();break;

		case 0xc8:dyn_enter();break;
		case 0xc9:dyn_leave();break;

		// retf [param]
		case 0xca:dyn_ret_far(decode_fetchw());goto finish_block;
		case 0xcb:dyn_ret_far(0);goto finish_block;

		// int/iret
#if !(C_DEBUG)
		case 0xcd:dyn_interrupt(decode_fetchb());goto finish_block;
#endif
		case 0xcf:dyn_iret();goto finish_block;

//		case 0xd4: AAM missing
//		case 0xd5: AAD missing

//		case 0xd6: SALC missing
//		case 0xd7: XLAT missing


#ifdef CPU_FPU
		// floating point instructions
		case 0xd8: DYN_FPU_ESC(0,false)
		case 0xd9: DYN_FPU_ESC(1,false)
		case 0xda: DYN_FPU_ESC(2,true)
		case 0xdb: DYN_FPU_ESC(3,true)
		case 0xdc: DYN_FPU_ESC(4,false)
		case 0xdd: DYN_FPU_ESC(5,false)
		case 0xde: DYN_FPU_ESC(6,false)
		case 0xdf: DYN_FPU_ESC(7,true)
#endif


		// loop instructions
		case 0xe0:dyn_loop(LOOP_NE);goto finish_block;
		case 0xe1:dyn_loop(LOOP_E);goto finish_block;
		case 0xe2:dyn_loop(LOOP_NONE);goto finish_block;
		case 0xe3:dyn_loop(LOOP_JCXZ);goto finish_block;


		// 'in al/ax/eax,port_imm'
		case 0xe4:dyn_read_port_byte_direct(decode_fetchb());break;
		case 0xe5:dyn_read_port_word_direct(decode_fetchb());break;
		// 'out port_imm,al/ax/eax'
		case 0xe6:dyn_write_port_byte_direct(decode_fetchb());break;
		case 0xe7:dyn_write_port_word_direct(decode_fetchb());break;

		// 'in al/ax/eax,port_dx'
		case 0xec:dyn_read_port_byte();break;
		case 0xed:dyn_read_port_word();break;
		// 'out port_dx,al/ax/eax'
		case 0xee:dyn_write_port_byte();break;
		case 0xef:dyn_write_port_word();break;


		// 'call near imm16/32'
		case 0xe8:
			dyn_call_near_imm();
			goto finish_block;
		// 'jmp near imm16/32'
		case 0xe9:
			dyn_exit_link(decode.big_op ? (int32_t)decode_fetchd() : (int16_t)decode_fetchw());
			goto finish_block;
		// 'jmp far'
		case 0xea:
			dyn_jmp_far_imm();
			goto finish_block;
		// 'jmp short imm8'
		case 0xeb:
			dyn_exit_link((int8_t)decode_fetchb());
			goto finish_block;


		// repeat prefixes
		case 0xf2:
			decode.rep=REP_NZ;
			goto restart_prefix;
		case 0xf3:
			decode.rep=REP_Z;
			goto restart_prefix;

		case 0xf5:		//CMC
			gen_call_function_raw(dynrec_cmc);
			break;
		case 0xf8:		//CLC
			gen_call_function_raw(dynrec_clc);
			break;
		case 0xf9:		//STC
			gen_call_function_raw(dynrec_stc);
			break;

		case 0xf6:dyn_grp3_eb();break;
		case 0xf7:dyn_grp3_ev();break;

		case 0xfa:		//CLI
			gen_call_function_raw(CPU_CLI);
			dyn_check_exception(FC_RETOP);
			break;
		case 0xfb:		//STI
			gen_call_function_raw(CPU_STI);
			dyn_check_exception(FC_RETOP);
			// a run skips the byte check, so the first STI reserves the whole run's bytes
			if (sti_run == 0) {
				const Bitu used=(Bitu)(cache.pos-decode.block->cache.start);
				const Bitu run=(sti_run_max+1)*((Bitu)(cache.pos-op_pos)+dyn_stub_bytes_max);
				const Bitu tail=3*op_bytes_max+(op_stubs_max+4)*dyn_stub_bytes_max+128;
				if (used+run+tail>=decode.block->cache.size) { dyn_set_eip_end(); goto core_close_block; }
			}
			// Allow 1 extra opcode so the interrupt waits for it; the cap ends a run.
			if (sti_run < sti_run_max) max_opcodes=1;
			sti_run++;
			sti_shadow=true;
			break;

		case 0xfc:		//CLD
			gen_call_function_raw(dynrec_cld);
			break;
		case 0xfd:		//STD
			gen_call_function_raw(dynrec_std);
			break;

		case 0xfe:
			dyn_get_modrm();
			if (decode.modrm.reg>1 && decode.modrm.reg!=7) goto illegalopcode;	// undefined
			if (dyn_grp4_eb()) goto finish_block;
			break;
		case 0xff:
			switch (dyn_grp4_ev()) {
			case 0:
				break;
			case 1:
				goto core_close_block;
			case 2:
				goto illegalopcode;
			default:
				break;
			}
			break;

		let_normal_core_handle_it:
		default:
#if DYN_LOG
//			LOG_MSG("Dynrec unhandled opcode %X",opcode);
#endif
			goto illegalopcode;
		}
	}
	if (GCC_UNLIKELY(decode.pf_abort)) goto illegalopcode;
	// link to next block because the maximum number of opcodes has been reached
	dyn_set_eip_end();
	dyn_reduce_cycles();
	dyn_jmp_link(0,decode.code);
	dyn_closeblock();
    goto finish_block;
core_close_block:
	if (GCC_UNLIKELY(decode.pf_abort)) goto illegalopcode;
	dyn_reduce_cycles();
	dyn_return(BR_Normal);
	dyn_closeblock();
	goto finish_block;
illegalopcode:
	if (GCC_UNLIKELY(decode.pf_abort)) dyn_pf_drop_insn();
	// some unhandled opcode has been encountered
	dyn_set_eip_last();
	dyn_reduce_cycles();
	dyn_return(BR_Opcode);	// tell the core what happened
	dyn_closeblock();
	goto finish_block;
finish_block:

	// setup the correct end-address
	decode.page.index--;
	decode.active_block->page.end=(uint16_t)decode.page.index;
//	LOG_MSG("Created block size %d start %d end %d",decode.block->cache.size,decode.block->page.start,decode.block->page.end);

	cache_remap_rx();

	return decode.block;
}
