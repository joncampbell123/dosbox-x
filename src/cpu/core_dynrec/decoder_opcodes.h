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

#include <stddef.h>

/*
	The functions in this file are called almost exclusively by	decoder.h,
	they translate an (or a set of) instruction(s) into hostspecific code
	and use the lower-level functions from decoder_basic.h and generating
	functions from risc_?.h
	Some complex instructions as well as most instructions that can modify
	the condition flags are translated by generating a call to a C-function
	(see operators.h). Parameter loading and result writeback is done
	according to the instruction.
*/

static void dyn_dop_ebgb(DualOps op) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_byte_canuseword(FC_ADDR,FC_OP1,op==DOP_ADC || op==DOP_SBB);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		dyn_dop_byte_gencall(op);

		if ((op!=DOP_CMP) && (op!=DOP_TEST)) {
			gen_restore_addr_reg();
			dyn_write_byte(FC_ADDR,FC_RETOP);
		}
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		dyn_dop_byte_gencall(op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

static void dyn_dop_ebgb_mov(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		dyn_write_byte(FC_ADDR,FC_TMP_BA1);
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

static void dyn_dop_ebib_mov(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_mov_byte_to_reg_low_imm(FC_TMP_BA1,decode_fetchb());
		dyn_write_byte(FC_ADDR,FC_TMP_BA1);
	} else {
		gen_mov_byte_to_reg_low_imm(FC_TMP_BA1,decode_fetchb());
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

static void dyn_dop_ebgb_xchg(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_byte(FC_ADDR,FC_TMP_BA1);
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));

		gen_protect_reg(FC_TMP_BA1);
		gen_restore_addr_reg();
		dyn_write_byte(FC_ADDR,FC_TMP_BA2);
		gen_restore_reg(FC_TMP_BA1);
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA2,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

static void dyn_dop_gbeb(DualOps op) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_byte_canuseword(FC_ADDR,FC_OP2);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		dyn_dop_byte_gencall(op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		dyn_dop_byte_gencall(op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
	}
}

static void dyn_dop_gbeb_mov(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_byte(FC_ADDR,FC_TMP_BA1);
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
	}
}

static void dyn_dop_evgv(DualOps op) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op,op==DOP_ADC || op==DOP_SBB);
		gen_protect_addr_reg();
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		dyn_dop_word_gencall(op,decode.big_op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) {
			gen_restore_addr_reg();
			dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
		}
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		dyn_dop_word_gencall(op,decode.big_op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}

static void dyn_dop_evgv_mov(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
		dyn_write_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
}

static void dyn_dop_eviv_mov(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP1,decode_fetchd());
		else gen_mov_word_to_reg_imm(FC_OP1,decode_fetchw());
		dyn_write_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP1,decode_fetchd());
		else gen_mov_word_to_reg_imm(FC_OP1,decode_fetchw());
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
}

static void dyn_dop_evgv_xchg(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);

		gen_protect_reg(FC_OP1);
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_OP2,decode.big_op);
		gen_restore_reg(FC_OP1);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP2,decode.modrm.rm,decode.big_op);
	}
}

static void dyn_xchg_ax(uint8_t reg) {
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_EAX,decode.big_op);
	MOV_REG_WORD_TO_HOST_REG(FC_OP2,reg,decode.big_op);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP1,reg,decode.big_op);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP2,DRC_REG_EAX,decode.big_op);
}

static void dyn_dop_gvev(DualOps op) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP2,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
		dyn_dop_word_gencall(op,decode.big_op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) {
			gen_restore_addr_reg();
			MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.reg,decode.big_op);
		}
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.rm,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
		dyn_dop_word_gencall(op,decode.big_op);
		if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.reg,decode.big_op);
	}
}

static void dyn_dop_gvev_mov(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	}
}

static void dyn_dop_byte_imm(DualOps op,uint8_t reg,uint8_t idx) {
	MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,reg,idx);
	gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,decode_fetchb());
	dyn_dop_byte_gencall(op);
	if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,reg,idx);
}

static void dyn_dop_byte_imm_mem(DualOps op,uint8_t reg,uint8_t idx) {
	MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,reg,idx);
	Bitu val;
	if (decode_fetchb_imm(val)) {
		gen_mov_byte_to_reg_low_canuseword(FC_OP2,(void*)val);
	} else {
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,(uint8_t)val);
	}
	dyn_dop_byte_gencall(op);
	if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,reg,idx);
}

static void dyn_prep_word_imm(uint8_t reg) {
	(void)reg;

	Bitu val;
	if (decode.big_op) {
		if (decode_fetchd_imm(val)) {
			gen_mov_word_to_reg(FC_OP2,(void*)val,true);
			return;
		}
	} else {
		if (decode_fetchw_imm(val)) {
			gen_mov_word_to_reg(FC_OP2,(void*)val,false);
			return;
		}
	}
	if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,(uint32_t)val);
	else gen_mov_word_to_reg_imm(FC_OP2,(uint16_t)val);
}

static void dyn_dop_word_imm(DualOps op,uint8_t reg) {
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,reg,decode.big_op);
	dyn_prep_word_imm(reg);
	dyn_dop_word_gencall(op,decode.big_op);
	if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,reg,decode.big_op);
}

static void dyn_dop_word_imm_old(DualOps op,uint8_t reg,Bitu imm) {
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,reg,decode.big_op);
	if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,(uint32_t)imm);
	else gen_mov_word_to_reg_imm(FC_OP2,(uint16_t)imm);
	dyn_dop_word_gencall(op,decode.big_op);
	if ((op!=DOP_CMP) && (op!=DOP_TEST)) MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,reg,decode.big_op);
}

static void dyn_mov_byte_imm(uint8_t reg,uint8_t idx,uint8_t imm) {
	gen_mov_byte_to_reg_low_imm(FC_TMP_BA1,imm);
	MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,reg,idx);
}

static void dyn_mov_word_imm(uint8_t reg) {
	Bitu val;
	if (decode.big_op) {
		if (decode_fetchd_imm(val)) {
			gen_mov_word_to_reg(FC_OP1,(void*)val,true);
			MOV_REG_WORD32_FROM_HOST_REG(FC_OP1,reg);
			return;
		}
	} else {
		if (decode_fetchw_imm(val)) {
			gen_mov_word_to_reg(FC_OP1,(void*)val,false);
			MOV_REG_WORD16_FROM_HOST_REG(FC_OP1,reg);
			return;
		}
	}
	if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP1,(uint32_t)val);
	else gen_mov_word_to_reg_imm(FC_OP1,(uint16_t)val);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP1,reg,decode.big_op);
}


static void dyn_sop_word(SingleOps op,uint8_t reg) {
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,reg,decode.big_op);
	dyn_sop_word_gencall(op,decode.big_op);
	MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,reg,decode.big_op);
}


static void dyn_mov_byte_al_direct(uint32_t imm) {
	MOV_SEG_PHYS_TO_HOST_REG(FC_ADDR,(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS));
	decode.ea_seg=(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS);
	gen_add_imm(FC_ADDR,imm);
	dyn_read_byte(FC_ADDR,FC_TMP_BA1);
	MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,DRC_REG_EAX,0);
}

static void dyn_mov_byte_ax_direct(uint32_t imm) {
	MOV_SEG_PHYS_TO_HOST_REG(FC_ADDR,(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS));
	decode.ea_seg=(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS);
	gen_add_imm(FC_ADDR,imm);
	dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP1,DRC_REG_EAX,decode.big_op);
}

static void dyn_mov_byte_direct_al() {
	MOV_SEG_PHYS_TO_HOST_REG(FC_ADDR,(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS));
	decode.ea_seg=(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS);
	if (decode.big_addr) {
		Bitu val;
		if (decode_fetchd_imm(val)) {
			gen_add(FC_ADDR,(void*)val);
		} else {
			gen_add_imm(FC_ADDR,(uint32_t)val);
		}
	} else {
		gen_add_imm(FC_ADDR,decode_fetchw());
	}
	MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,DRC_REG_EAX,0);
	dyn_write_byte(FC_ADDR,FC_TMP_BA1);
}

static void dyn_mov_byte_direct_ax(uint32_t imm) {
	MOV_SEG_PHYS_TO_HOST_REG(FC_ADDR,(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS));
	decode.ea_seg=(decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS);
	gen_add_imm(FC_ADDR,imm);
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_EAX,decode.big_op);
	dyn_write_word(FC_ADDR,FC_OP1,decode.big_op);
}


static void dyn_movx_ev_gb(bool sign) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_byte(FC_ADDR,FC_TMP_BA1);
		gen_extend_byte(sign,FC_TMP_BA1);
		MOV_REG_WORD_FROM_HOST_REG(FC_TMP_BA1,decode.modrm.reg,decode.big_op);
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		gen_extend_byte(sign,FC_TMP_BA1);
		MOV_REG_WORD_FROM_HOST_REG(FC_TMP_BA1,decode.modrm.reg,decode.big_op);
	}
}

static void dyn_movx_ev_gw(bool sign) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_OP1,false);
		gen_extend_word(sign,FC_OP1);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	} else {
		MOV_REG_WORD16_TO_HOST_REG(FC_OP1,decode.modrm.rm);
		gen_extend_word(sign,FC_OP1);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	}
}


static void dyn_mov_ev_seg(void) {
	dyn_get_modrm();
	MOV_SEG_VAL_TO_HOST_REG(FC_OP1,decode.modrm.reg);
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_write_word(FC_ADDR,FC_OP1,false);
	} else {
		if (decode.big_op) gen_extend_word(false,FC_OP1);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
}


static void dyn_lea(void) {
	dyn_fill_ea(FC_ADDR,false);
	MOV_REG_WORD_FROM_HOST_REG(FC_ADDR,decode.modrm.reg,decode.big_op);
}


// push FC_OP1 (dword or word); a stack fault leaves through the exception exit
static void dyn_call_push(bool dword) {
#ifdef DRC_INLINE_MEM
	uint8_t* done=gen_stack_inline(true,dword ? 4 : 2,FC_OP1);
#endif
	if (dword) gen_call_function_raw(dyn_pf(dynrec_push_dword));
	else gen_call_function_raw(dyn_pf(dynrec_push_word));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
#ifdef DRC_INLINE_MEM
	gen_im_fill(done);
#endif
}

// pop a dword or word into FC_RETOP; a stack fault leaves through the exception exit
static void dyn_call_pop(bool dword) {
#ifdef DRC_INLINE_MEM
	uint8_t* done=gen_stack_inline(false,dword ? 4 : 2,FC_RETOP);
#endif
	if (dword) gen_call_function_raw(dyn_pf(dynrec_pop_dword));
	else gen_call_function_raw(dyn_pf(dynrec_pop_word));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
	gen_mov_word_to_reg(FC_RETOP,&core_dynrec.readdata,true);
#ifdef DRC_INLINE_MEM
	gen_im_fill(done);
#endif
}

static void dyn_push_seg(uint8_t seg) {
	MOV_SEG_VAL_TO_HOST_REG(FC_OP1,seg);
	if (decode.big_op) {
		gen_extend_word(false,FC_OP1);
	}
	dyn_call_push(decode.big_op);
}

static void dyn_pop_seg(uint8_t seg) {
	dyn_fpu_last_forget_seg(seg);
	{ gen_call_function_II(dyn_pf(CPU_PopSeg),seg,decode.big_op); dyn_check_pagefault(); }
	dyn_check_exception(FC_RETOP);
}

static void dyn_push_reg(uint8_t reg) {
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,reg,decode.big_op);
	dyn_call_push(decode.big_op);
}

static void dyn_pop_reg(uint8_t reg) {
	dyn_call_pop(decode.big_op);
	MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,reg,decode.big_op);
}

static void dyn_push_byte_imm(int8_t imm) {
	gen_mov_dword_to_reg_imm(FC_OP1,(uint32_t)imm);
	dyn_call_push(decode.big_op);
}

static void dyn_push_word_imm(uint32_t imm) {
	if (decode.big_op) {
		gen_mov_dword_to_reg_imm(FC_OP1,imm);
	} else {
		gen_mov_word_to_reg_imm(FC_OP1,(uint16_t)imm);
	}
	dyn_call_push(decode.big_op);
}

static void dyn_pop_ev(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		// save original ESP
		MOV_REG_WORD32_TO_HOST_REG(FC_OP2,DRC_REG_ESP);
		gen_protect_reg(FC_OP2);
		dyn_call_pop(decode.big_op);
		dyn_fill_ea(FC_ADDR);
		const bool chk = dyn_seg_checked(FC_ADDR);
		if (chk) dyn_seg_access_store(decode.big_op ? 4 : 2,true);
		gen_mov_regs(FC_OP2,FC_RETOP);
		gen_mov_regs(FC_OP1,FC_ADDR);
		if (chk) {
			if (decode.big_op) gen_call_function_raw(mem_writed_seg_drc);
			else gen_call_function_raw(mem_writew_seg_drc);
		} else {
			if (decode.big_op) gen_call_function_raw(mem_writed_checked_drc);
			else gen_call_function_raw(mem_writew_checked_drc);
		}
		gen_extend_byte(false,FC_RETOP); // bool -> dword
		DRC_PTR_SIZE_IM no_fault = gen_create_branch_on_zero(FC_RETOP, true);
		// restore original ESP
		gen_restore_reg(FC_OP2);
		MOV_REG_WORD32_FROM_HOST_REG(FC_OP2,DRC_REG_ESP);
		dyn_check_exception(FC_RETOP);
		gen_fill_branch(no_fault);
	} else {
		dyn_call_pop(decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}


static void dyn_segprefix(uint8_t seg) {
//	if (GCC_UNLIKELY(decode.seg_prefix_used)) IllegalOptionDynrec("dyn_segprefix");
	decode.seg_prefix=seg;
	decode.seg_prefix_used=true;
}

 static void dyn_mov_seg_ev(void) {
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_RETOP,false);
	} else {
		MOV_REG_WORD16_TO_HOST_REG(FC_RETOP,decode.modrm.rm);
	}
	dyn_fpu_last_forget_seg((unsigned int)decode.modrm.reg);
	{ gen_call_function_IR(dyn_pf(CPU_SetSegGeneral),decode.modrm.reg,FC_RETOP); dyn_check_pagefault(); }
	dyn_check_exception(FC_RETOP);
}

static void dyn_load_seg_off_ea(uint8_t seg) {
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
		gen_protect_reg(FC_OP1);

		gen_restore_addr_reg();
		gen_add_imm(FC_ADDR,decode.big_op ? 4:2);
		dyn_read_word(FC_ADDR,FC_RETOP,false);

		dyn_fpu_last_forget_seg(seg);
		{ gen_call_function_IR(dyn_pf(CPU_SetSegGeneral),seg,FC_RETOP); dyn_check_pagefault(); }
		dyn_check_exception(FC_RETOP);

		gen_restore_reg(FC_OP1);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	} else {
		IllegalOptionDynrec("dyn_load_seg_off_ea");
	}
}



static void dyn_imul_gvev(Bitu immsize) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}

	switch (immsize) {
		case 0:
			MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
			break;
		case 1:
			if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,(int8_t)decode_fetchb());
			else  gen_mov_word_to_reg_imm(FC_OP2,(int8_t)decode_fetchb());
			break;
		case 2:
			if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,(int16_t)decode_fetchw());
			else gen_mov_word_to_reg_imm(FC_OP2,(int16_t)decode_fetchw());
			break;
		case 4:
			if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,(int32_t)decode_fetchd());
			else gen_mov_word_to_reg_imm(FC_OP2,(uint16_t)((int32_t)decode_fetchd()));
			break;
	}

	if (decode.big_op) {
		// CF/OF only: an instruction setting all flags after it, with no flags read before, drops them
		DRC_PTR_SIZE_IM proc_addr=gen_call_function_setup(dynrec_dimul_dword,2,true);
		InvalidateFlagsPartially(dynrec_dimul_dword_simple,proc_addr,DRC_FT_DIMULd);
	} else gen_call_function_raw(dynrec_dimul_word);

	MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.reg,decode.big_op);
}

static void dyn_dshift_ev_gv(bool left,bool immediate) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
	MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
	if (immediate) gen_mov_byte_to_reg_low_imm(FC_OP3,decode_fetchb());
	else MOV_REG_BYTE_TO_HOST_REG_LOW(FC_OP3,DRC_REG_ECX,0);
	if (decode.big_op) dyn_dpshift_dword_gencall(left);
	else dyn_dpshift_word_gencall(left);

	if (decode.modrm.mod<3) {
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
	} else {
		MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}


static void dyn_grp1_eb_ib(void) {
	dyn_get_modrm();
	DualOps op=grp1_table[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_byte_canuseword(FC_ADDR,FC_OP1,op==DOP_ADC || op==DOP_SBB);
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,decode_fetchb());
		dyn_dop_byte_gencall(op);

		if ((op!=DOP_CMP) && (op!=DOP_TEST)) {
			gen_restore_addr_reg();
			dyn_write_byte(FC_ADDR,FC_RETOP);
		}
	} else {
		dyn_dop_byte_imm_mem(op,decode.modrm.rm&3,(decode.modrm.rm>>2)&1);
	}
}

static void dyn_grp1_ev_iv(bool withbyte) {
	dyn_get_modrm();
	DualOps op=grp1_table[decode.modrm.reg];
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op,op==DOP_ADC || op==DOP_SBB);

		if (!withbyte) {
			dyn_prep_word_imm(FC_OP2);
		} else {
			Bits imm=(int8_t)decode_fetchb(); 
			if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,(uint32_t)imm);
			else gen_mov_word_to_reg_imm(FC_OP2,(uint16_t)imm);
		}

		dyn_dop_word_gencall(op,decode.big_op);

		if ((op!=DOP_CMP) && (op!=DOP_TEST)) {
			gen_restore_addr_reg();
			dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
		}
	} else {
		if (!withbyte) {
			dyn_dop_word_imm(op,decode.modrm.rm);
		} else {
			Bits imm=withbyte ? (int8_t)decode_fetchb() : (decode.big_op ? decode_fetchd(): decode_fetchw()); 
			dyn_dop_word_imm_old(op,decode.modrm.rm,imm);
		}
	}
}


static void dyn_grp2_eb(grp2_types type) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_byte_canuseword(FC_ADDR,FC_OP1,decode.modrm.reg == 2 || decode.modrm.reg == 3);	/* RCL, RCR: see dynrec_rmw_unwritable */
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
	switch (type) {
	case grp2_1:
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,1);
		dyn_shift_byte_gencall((ShiftOps)decode.modrm.reg);
		break;
	case grp2_imm: {
		/* count 0 (or 32, ...): flags unchanged, but a memory operand is still written */
		const uint8_t imm=decode_fetchb()&0x1f;
		if (!imm && decode.modrm.mod==3) return;
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,imm);
		dyn_shift_byte_gencall((ShiftOps)decode.modrm.reg);
		}
		break;
	case grp2_cl:
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,DRC_REG_ECX,0);
		gen_and_imm(FC_OP2,0x1f);
		dyn_shift_byte_gencall((ShiftOps)decode.modrm.reg);
		break;
	}
	if (decode.modrm.mod<3) {
		gen_restore_addr_reg();
		dyn_write_byte(FC_ADDR,FC_RETOP);
	} else {
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

static void dyn_grp2_ev(grp2_types type) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op,decode.modrm.reg == 2 || decode.modrm.reg == 3);	/* RCL, RCR: see dynrec_rmw_unwritable */
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
	switch (type) {
	case grp2_1:
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,1);
		dyn_shift_word_gencall((ShiftOps)decode.modrm.reg,decode.big_op);
		break;
	case grp2_imm: {
		Bitu val;
		if (decode_fetchb_imm(val)) {
			gen_mov_byte_to_reg_low_canuseword(FC_OP2,(void*)val);
			gen_and_imm(FC_OP2,0x1f);
			dyn_shift_word_gencall((ShiftOps)decode.modrm.reg,decode.big_op);
			break;
		}
		/* count 0 (or 32, ...): flags unchanged, but a memory operand is still written */
		const uint8_t imm=(uint8_t)val&0x1f;
		if (!imm && decode.modrm.mod==3) return;
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,imm);
		dyn_shift_word_gencall((ShiftOps)decode.modrm.reg,decode.big_op);
		}
		break;
	case grp2_cl:
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,DRC_REG_ECX,0);
		gen_and_imm(FC_OP2,0x1f);
		dyn_shift_word_gencall((ShiftOps)decode.modrm.reg,decode.big_op);
		break;
	}
	if (decode.modrm.mod<3) {
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
	} else {
		MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}


static void dyn_grp3_eb(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		if ((decode.modrm.reg==2) || (decode.modrm.reg==3)) gen_protect_addr_reg();
		dyn_read_byte_canuseword(FC_ADDR,FC_OP1);
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
	switch (decode.modrm.reg) {
	case 0x0:	// test eb,ib
		gen_mov_byte_to_reg_low_imm_canuseword(FC_OP2,decode_fetchb());
		dyn_dop_byte_gencall(DOP_TEST);
		return;
	case 0x2:	// NOT Eb
		dyn_sop_byte_gencall(SOP_NOT);
		break;
	case 0x3:	// NEG Eb
		dyn_sop_byte_gencall(SOP_NEG);
		break;
	case 0x4:	// mul Eb
		gen_call_function_raw(dynrec_mul_byte);
		return;
	case 0x5:	// imul Eb
		gen_call_function_raw(dynrec_imul_byte);
		return;
	case 0x6:	// div Eb
		gen_call_function_raw(dynrec_div_byte);
		dyn_check_exception(FC_RETOP);
		return;
	case 0x7:	// idiv Eb
		gen_call_function_raw(dynrec_idiv_byte);
		dyn_check_exception(FC_RETOP);
		return;
	}
	// Save the result if memory op
	if (decode.modrm.mod<3) {
		gen_restore_addr_reg();
		dyn_write_byte(FC_ADDR,FC_RETOP);
	} else {
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

static void dyn_grp3_ev(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		if ((decode.modrm.reg==2) || (decode.modrm.reg==3)) gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
	switch (decode.modrm.reg) {
	case 0x0:	// test ev,iv
		if (decode.big_op) gen_mov_dword_to_reg_imm(FC_OP2,decode_fetchd());
		else gen_mov_word_to_reg_imm(FC_OP2,decode_fetchw());
		dyn_dop_word_gencall(DOP_TEST,decode.big_op);
		return;
	case 0x2:	// NOT Ev
		dyn_sop_word_gencall(SOP_NOT,decode.big_op);
		break;
	case 0x3:	// NEG Eb
		dyn_sop_word_gencall(SOP_NEG,decode.big_op);
		break;
	case 0x4:	// mul Eb
		if (decode.big_op) {
			// the flags dropped as for IMUL r32,r/m32
			DRC_PTR_SIZE_IM proc_addr=gen_call_function_setup(dynrec_mul_dword,1,true);
			InvalidateFlagsPartially(dynrec_mul_dword_simple,proc_addr,DRC_FT_MULd);
		} else gen_call_function_raw(dynrec_mul_word);
		return;
	case 0x5:	// imul Eb
		if (decode.big_op) {
			DRC_PTR_SIZE_IM proc_addr=gen_call_function_setup(dynrec_imul_dword,1,true);
			InvalidateFlagsPartially(dynrec_imul_dword_simple,proc_addr,DRC_FT_IMULd);
		} else gen_call_function_raw(dynrec_imul_word);
		return;
	case 0x6:	// div Eb
		if (decode.big_op) gen_call_function_raw(dynrec_div_dword);
		else gen_call_function_raw(dynrec_div_word);
		dyn_check_exception(FC_RETOP);
		return;
	case 0x7:	// idiv Eb
		if (decode.big_op) gen_call_function_raw(dynrec_idiv_dword);
		else gen_call_function_raw(dynrec_idiv_word);
		dyn_check_exception(FC_RETOP);
		return;
	}
	// Save the result if memory op
	if (decode.modrm.mod<3) {
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
	} else {
		MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}


// the caller has read the ModR/M byte, and leaves the undefined forms to the normal core
static bool dyn_grp4_eb(void) {
	switch (decode.modrm.reg) {
	case 0x0://INC Eb
	case 0x1://DEC Eb
		if (decode.modrm.mod<3) {
			dyn_fill_ea(FC_ADDR);
			gen_protect_addr_reg();
			dyn_read_byte_canuseword(FC_ADDR,FC_OP1);
			dyn_sop_byte_gencall(decode.modrm.reg==0 ? SOP_INC : SOP_DEC);
			gen_restore_addr_reg();
			dyn_write_byte(FC_ADDR,FC_RETOP);
		} else {
			MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
			dyn_sop_byte_gencall(decode.modrm.reg==0 ? SOP_INC : SOP_DEC);
			MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		}
		break;
	case 0x7:		//CALLBACK Iw
		gen_mov_direct_dword(&core_dynrec.callback,decode_fetchw());
		dyn_set_eip_end();
		dyn_reduce_cycles();
		dyn_return(BR_CallBack);
		dyn_closeblock();
		return true;
	default:
		IllegalOptionDynrec("dyn_grp4_eb");
		break;
	}
	return false;
}

static Bitu dyn_grp4_ev(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		if ((decode.modrm.reg<2) || (decode.modrm.reg==3) || (decode.modrm.reg==5))  gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
	switch (decode.modrm.reg) {
	case 0x0://INC Ev
	case 0x1://DEC Ev
		dyn_sop_word_gencall(decode.modrm.reg==0 ? SOP_INC : SOP_DEC,decode.big_op);
		if (decode.modrm.mod<3) {
			gen_restore_addr_reg();
			dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
		} else {
			MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
		}
		break;
	case 0x2:	// CALL Ev
		gen_mov_regs(FC_ADDR,FC_OP1);
		gen_protect_addr_reg();
		gen_mov_word_to_reg(FC_OP1,decode.big_op?(void*)(&reg_eip):(void*)(&reg_ip),decode.big_op);
		gen_add_imm(FC_OP1,(uint32_t)(decode.code-decode.code_start));
		dyn_call_push(decode.big_op);

		gen_restore_addr_reg();
		gen_mov_word_from_reg(FC_ADDR,decode.big_op?(void*)(&reg_eip):(void*)(&reg_ip),decode.big_op);
		return 1;
	case 0x4:	// JMP Ev
		gen_mov_word_from_reg(FC_OP1,decode.big_op?(void*)(&reg_eip):(void*)(&reg_ip),decode.big_op);
		return 1;
	case 0x3:	// CALL Ep
	case 0x5:	// JMP Ep
		if (!decode.big_op) gen_extend_word(false,FC_OP1);
		if (decode.modrm.mod<3) gen_restore_addr_reg();
		gen_protect_reg(FC_OP1);
		gen_add_imm(FC_ADDR,decode.big_op?4:2);
		dyn_read_word(FC_ADDR,FC_OP2,decode.big_op);
		gen_extend_word(false,FC_OP2);

		dyn_set_eip_last_end(FC_RETOP);
		gen_restore_reg(FC_OP1,FC_ADDR);
		gen_call_function_IRRR(dyn_pf(decode.modrm.reg == 3 ? CPU_CALL : CPU_JMP),
			decode.big_op,FC_OP2,FC_ADDR,FC_RETOP);
		dyn_check_pagefault();
		return 1;
	case 0x6:		// PUSH Ev
		dyn_call_push(decode.big_op);
		break;
	default:
//		IllegalOptionDynrec("dyn_grp4_ev");
		return 2;
	}
	return 0;
}


// the caller has read the ModR/M byte, and leaves LLDT, LTR and the undefined forms to the normal core
static bool dyn_grp6(void) {
	switch (decode.modrm.reg) {
		case 0x00:	// SLDT
		case 0x01:	// STR
			if (decode.modrm.reg==0) gen_call_function_raw(CPU_SLDT);
			else gen_call_function_raw(CPU_STR);
			if (decode.modrm.mod<3) {
				dyn_fill_ea(FC_ADDR);
				dyn_write_word(FC_ADDR,FC_RETOP,false);
			} else {
				MOV_REG_WORD16_FROM_HOST_REG(FC_RETOP,decode.modrm.rm);
			}
			break;
		case 0x04:	// VERR
		case 0x05:	// VERW
			if (decode.modrm.mod<3) {
				dyn_fill_ea(FC_ADDR);
				dyn_read_word(FC_ADDR,FC_RETOP,false);
			} else {
				MOV_REG_WORD16_TO_HOST_REG(FC_RETOP,decode.modrm.rm);
			}
			gen_extend_word(false,FC_RETOP);
			switch (decode.modrm.reg) {
				case 0x04:	// VERR
					{ gen_call_function_R(dyn_pf(CPU_VERR),FC_RETOP); dyn_check_pagefault(); }
					break;
				case 0x05:	// VERW
					{ gen_call_function_R(dyn_pf(CPU_VERW),FC_RETOP); dyn_check_pagefault(); }
					break;
			}
			break;
		default: IllegalOptionDynrec("dyn_grp6");
	}
	return false;
}

// the caller has read the ModR/M byte, and leaves LGDT, LIDT, INVLPG and the undefined forms to the normal core
static bool dyn_grp7(void) {
	if (decode.modrm.mod<3) {
		switch (decode.modrm.reg) {
			case 0x00:	// SGDT
				gen_call_function_raw(CPU_SGDT_limit);
				dyn_fill_ea(FC_ADDR);
				gen_protect_addr_reg();
				dyn_write_word(FC_ADDR,FC_RETOP,false);
				gen_call_function_raw(CPU_SGDT_base);
				gen_restore_addr_reg();
				gen_add_imm(FC_ADDR,2);
				dyn_write_word(FC_ADDR,FC_RETOP,true);
				break;
			case 0x01:	// SIDT
				gen_call_function_raw(CPU_SIDT_limit);
				dyn_fill_ea(FC_ADDR);
				gen_protect_addr_reg();
				dyn_write_word(FC_ADDR,FC_RETOP,false);
				gen_call_function_raw(CPU_SIDT_base);
				gen_restore_addr_reg();
				gen_add_imm(FC_ADDR,2);
				dyn_write_word(FC_ADDR,FC_RETOP,true);
				break;
			case 0x04:	// SMSW
				gen_call_function_raw(CPU_SMSW);
				dyn_fill_ea(FC_ADDR);
				dyn_write_word(FC_ADDR,FC_RETOP,false);
				break;
			case 0x06:	// LMSW
				dyn_fill_ea(FC_ADDR);
				dyn_read_word(FC_ADDR,FC_RETOP,false);
				gen_call_function_R(CPU_LMSW,FC_RETOP);
				dyn_check_exception(FC_RETOP);
				dyn_set_eip_end();
				dyn_reduce_cycles();
				dyn_return(BR_Normal);
				dyn_closeblock();
				return true;
			default: IllegalOptionDynrec("dyn_grp7_1");
		}
	} else {
		switch (decode.modrm.reg) {
			case 0x04:	// SMSW
				gen_call_function_raw(CPU_SMSW);
				MOV_REG_WORD16_FROM_HOST_REG(FC_RETOP,decode.modrm.rm);
				break;
			case 0x06:	// LMSW
				MOV_REG_WORD16_TO_HOST_REG(FC_RETOP,decode.modrm.rm);
				gen_call_function_R(CPU_LMSW,FC_RETOP);
				dyn_check_exception(FC_RETOP);
				dyn_set_eip_end();
				dyn_reduce_cycles();
				dyn_return(BR_Normal);
				dyn_closeblock();
				return true;
			default: IllegalOptionDynrec("dyn_grp7_2");
		}
	}
	return false;
}


/*
static void dyn_larlsl(bool is_lar) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_RETOP,false);
	} else {
		MOV_REG_WORD16_TO_HOST_REG(FC_RETOP,decode.modrm.rm);
	}
	gen_extend_word(false,FC_RETOP);
	if (is_lar) gen_call_function((void*)CPU_LAR,"%R%A",FC_RETOP,(DRC_PTR_SIZE_IM)&core_dynrec.readdata);
	else gen_call_function((void*)CPU_LSL,"%R%A",FC_RETOP,(DRC_PTR_SIZE_IM)&core_dynrec.readdata);
	DRC_PTR_SIZE_IM brnz=gen_create_branch_on_nonzero(FC_RETOP,true);
	gen_mov_word_to_reg(FC_OP2,&core_dynrec.readdata,true);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
	gen_fill_branch(brnz);
}
*/


static void dyn_mov_from_crx(void) {
	dyn_get_modrm();
	gen_call_function_IA(CPU_READ_CRX,decode.modrm.reg,(DRC_PTR_SIZE_IM)&core_dynrec.readdata);
	dyn_check_exception(FC_RETOP);
	gen_mov_word_to_reg(FC_OP2,&core_dynrec.readdata,true);
	MOV_REG_WORD32_FROM_HOST_REG(FC_OP2,decode.modrm.rm);
}

static void dyn_mov_to_crx(void) {
	dyn_get_modrm();
	MOV_REG_WORD32_TO_HOST_REG(FC_RETOP,decode.modrm.rm);
	gen_call_function_IR(CPU_WRITE_CRX,decode.modrm.reg,FC_RETOP);
	dyn_check_exception(FC_RETOP);
	dyn_set_eip_end();
	dyn_reduce_cycles();
	dyn_return(BR_Normal);
	dyn_closeblock();
}


static void dyn_cbw(void) {
	if (decode.big_op) {
		MOV_REG_WORD16_TO_HOST_REG(FC_OP1,DRC_REG_EAX);
		gen_call_function_raw(dynrec_cwde);
		MOV_REG_WORD32_FROM_HOST_REG(FC_RETOP,DRC_REG_EAX);
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,DRC_REG_EAX,0);
		gen_call_function_raw(dynrec_cbw);
		MOV_REG_WORD16_FROM_HOST_REG(FC_RETOP,DRC_REG_EAX);
	}
}

static void dyn_cwd(void) {
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_EAX,decode.big_op);
	if (decode.big_op) {
		gen_call_function_raw(dynrec_cdq);
		MOV_REG_WORD32_FROM_HOST_REG(FC_RETOP,DRC_REG_EDX);
	} else {
		gen_call_function_raw(dynrec_cwd);
		MOV_REG_WORD16_FROM_HOST_REG(FC_RETOP,DRC_REG_EDX);
	}
}

static void dyn_sahf(void) {
	// SAHF keeps OF, which dynrec_sahf takes from the lazy flags: the instructions before
	// must keep their flag-setting versions
	AcquireFlags(FLAG_OF);
	MOV_REG_WORD16_TO_HOST_REG(FC_OP1,DRC_REG_EAX);
	gen_call_function_raw(dynrec_sahf);
}


static void dyn_exit_link(int32_t eip_change) {
	gen_add_direct_word(&reg_eip,(decode.code-decode.code_start)+eip_change,decode.big_op);
	dyn_reduce_cycles();
	dyn_jmp_link(0,decode.code+eip_change);
	dyn_closeblock();
}


static void dyn_branched_exit(BranchTypes btype,int32_t eip_add) {
	uint32_t eip_base=decode.code-decode.code_start;
	dyn_reduce_cycles();

	DRC_PTR_SIZE_IM data;
#ifdef DRC_INLINE_LAZYFLAGS
	if (drc_lazy_jcc_at!=0 && drc_lazy_jcc_at==decode.op_start) {
		// directly after the ALU op that set the lazy flags inline: the type is known
		data=gen_lazyflags_jcc((unsigned int)btype,drc_lazy_jcc_ftype);
	} else
#endif
	{
		dyn_branchflag_to_reg(btype);
		data=gen_create_branch_on_nonzero(FC_RETOP,true);
	}

 	// Branch not taken
	gen_add_direct_word(&reg_eip,eip_base,cpu.code.big);
 	dyn_jmp_link(0,decode.code);
 	gen_fill_branch(data);

 	// Branch taken
#ifdef DYN_IDLE_SKIP
	// back to the start of an idle loop block (dyn_idle.h): end the slice unless a read
	// of this pass went to a device
	if (dyn_idle_backedge((uint32_t)(eip_base+(uint32_t)eip_add))) {
		gen_mov_word_to_reg(FC_OP1,&dyn_idle_slowread,true);
		DRC_PTR_SIZE_IM noskip=gen_create_branch_on_nonzero(FC_OP1,true);
		gen_call_function_raw(dynrec_idle_skip);
		gen_fill_branch(noskip);
	} else if (dyn_idle_backedge_call((uint32_t)(eip_base+(uint32_t)eip_add))) {
		// back to the CALL before an idle loop block that goes through a function
		gen_mov_word_to_reg(FC_OP1,&dyn_idle_slowread,true);
		DRC_PTR_SIZE_IM noskip=gen_create_branch_on_nonzero(FC_OP1,true);
		gen_call_function_II(dynrec_idle_skip_call,dyn_idle.call_idx,(uint32_t)decode.code_start);
		gen_fill_branch(noskip);
	}
	dyn_idle.active=false;
#endif
	gen_add_direct_word(&reg_eip,eip_base+eip_add,decode.big_op);
 	dyn_jmp_link(1,decode.code+eip_add);
 	dyn_closeblock();
}

/* SETcc Eb: the address first (the condition's C call keeps FC_ADDR, protected on the backends
 * that need it), then the condition with the inline form of the block's last flag-setting
 * instruction (dyn_branchflag_to_reg), 0 or 1 in FC_RETOP, then the flags are needed (AcquireFlags). */
static void dyn_set_byte_on_condition(BranchTypes btype) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
	}
	dyn_branchflag_to_reg(btype);
	AcquireFlags(FMASK_TEST);
	if (decode.modrm.mod<3) {
		gen_restore_addr_reg();
		dyn_write_byte(FC_ADDR,FC_RETOP);
	} else {
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,(decode.modrm.rm>>2)&1);
	}
}

/* CMOVcc Gv,Ev: a memory operand is read, and can fault, whatever the condition is. The source waits
 * in FC_ADDR, which the condition's C call keeps (protected on the backends that need it). */
static void dyn_cmov_gvev(BranchTypes btype) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
		gen_mov_regs(FC_ADDR,FC_OP1);
		gen_protect_addr_reg();
	}
	dyn_branchflag_to_reg(btype);
	AcquireFlags(FMASK_TEST);
	if (decode.modrm.mod<3) gen_restore_addr_reg();
#ifdef DRC_HAS_SELECT
	else MOV_REG_WORD_TO_HOST_REG(FC_ADDR,decode.modrm.rm,decode.big_op);
	MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
	gen_mov_if_nonzero(FC_OP2,FC_ADDR,FC_RETOP);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
#else
	const DRC_PTR_SIZE_IM unchanged=gen_create_branch_on_zero(FC_RETOP,true);
	if (decode.modrm.mod==3) MOV_REG_WORD_TO_HOST_REG(FC_ADDR,decode.modrm.rm,decode.big_op);
	MOV_REG_WORD_FROM_HOST_REG(FC_ADDR,decode.modrm.reg,decode.big_op);
	gen_fill_branch(unchanged);
#endif
}

#ifndef DRC_HAS_BSWAP
static uint32_t DRC_CALL_CONV dynrec_bswap(uint32_t value) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_bswap(uint32_t value) {
	BSWAPD(value);
	return value;
}
#endif

// BSWAP reg. With a 16-bit operand the register becomes 0, as in the normal core
static void dyn_bswap(uint8_t reg) {
	if (!decode.big_op) {
		gen_mov_dword_to_reg_imm(FC_OP1,0);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,reg,false);
		return;
	}
	MOV_REG_WORD_TO_HOST_REG(FC_OP1,reg,true);
#ifdef DRC_HAS_BSWAP
	gen_bswap(FC_OP1);
	MOV_REG_WORD_FROM_HOST_REG(FC_OP1,reg,true);
#else
	gen_call_function_raw(dynrec_bswap);
	MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,reg,true);
#endif
}

/* CMPXCHG: the value to store in the destination, whose value is mem. The _reg functions are for a
 * register destination and also load the accumulator, before the generated code stores the result. */
#define DRC_CMPXCHG(size,type,acc)																	\
static uint32_t DRC_CALL_CONV dynrec_cmpxchg_##size(uint32_t mem,uint32_t src) DRC_FC;				\
static uint32_t DRC_CALL_CONV dynrec_cmpxchg_##size(uint32_t mem,uint32_t src) {					\
	return acc==(type)mem ? src : mem;																\
}																									\
static uint32_t DRC_CALL_CONV dynrec_cmpxchg_reg_##size(uint32_t mem,uint32_t src) DRC_FC;			\
static uint32_t DRC_CALL_CONV dynrec_cmpxchg_reg_##size(uint32_t mem,uint32_t src) {				\
	if (acc==(type)mem) return src;																	\
	acc=(type)mem;																					\
	return mem;																						\
}
DRC_CMPXCHG(byte,uint8_t,reg_al)
DRC_CMPXCHG(word,uint16_t,reg_ax)
DRC_CMPXCHG(dword,uint32_t,reg_eax)
#undef DRC_CMPXCHG

/* CMPXCHG Eb,Gb. The memory is always written, and the accumulator and the flags (those of CMP
 * accumulator,destination) change after the write, which can fault. */
static void dyn_cmpxchg_ebgb(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_byte_canuseword(FC_ADDR,FC_OP1);
		gen_protect_reg(FC_OP1);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		gen_call_function_raw(dynrec_cmpxchg_byte);
		gen_restore_addr_reg();
		dyn_write_byte(FC_ADDR,FC_RETOP);
		gen_restore_reg(FC_OP1,FC_TMP_BA2);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,DRC_REG_EAX,0);
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA2,DRC_REG_EAX,0);
		gen_mov_regs(FC_OP2,FC_TMP_BA2);
		dyn_dop_byte_gencall(DOP_CMP);
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,DRC_REG_EAX,0);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		dyn_dop_byte_gencall(DOP_CMP);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		gen_call_function_raw(dynrec_cmpxchg_reg_byte);
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

// CMPXCHG Ev,Gv
static void dyn_cmpxchg_evgv(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
		gen_protect_reg(FC_OP1);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		if (decode.big_op) gen_call_function_raw(dynrec_cmpxchg_dword);
		else gen_call_function_raw(dynrec_cmpxchg_word);
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
		gen_restore_reg(FC_OP1,FC_OP2);
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_EAX,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP2,DRC_REG_EAX,decode.big_op);
		dyn_dop_word_gencall(DOP_CMP,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_EAX,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.rm,decode.big_op);
		dyn_dop_word_gencall(DOP_CMP,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		if (decode.big_op) gen_call_function_raw(dynrec_cmpxchg_reg_dword);
		else gen_call_function_raw(dynrec_cmpxchg_reg_word);
		MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}

// XADD Eb,Gb: ADD, then the old destination goes to the source register, after the memory write
static void dyn_xadd_ebgb(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_byte_canuseword(FC_ADDR,FC_OP1);
		gen_protect_reg(FC_OP1);
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		dyn_dop_byte_gencall(DOP_ADD);
		gen_restore_addr_reg();
		dyn_write_byte(FC_ADDR,FC_RETOP);
		gen_restore_reg(FC_OP1,FC_TMP_BA1);
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
	} else {
		MOV_REG_BYTE_TO_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
		MOV_REG_BYTE_TO_HOST_REG_LOW_CANUSEWORD(FC_OP2,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_TMP_BA1,decode.modrm.reg&3,((decode.modrm.reg>>2)&1));
		gen_mov_regs(FC_OP1,FC_TMP_BA1);
		dyn_dop_byte_gencall(DOP_ADD);
		MOV_REG_BYTE_FROM_HOST_REG_LOW(FC_RETOP,decode.modrm.rm&3,((decode.modrm.rm>>2)&1));
	}
}

// XADD Ev,Gv
static void dyn_xadd_evgv(void) {
	dyn_get_modrm();
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		gen_protect_addr_reg();
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
		gen_protect_reg(FC_OP1);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		dyn_dop_word_gencall(DOP_ADD,decode.big_op);
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
		gen_restore_reg(FC_OP1);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,decode.modrm.reg,decode.big_op);
		dyn_dop_word_gencall(DOP_ADD,decode.big_op);
		MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
	}
}

static void dyn_bit_test_gencall(unsigned int op,bool dword) {
	switch (op | (dword ? 4u : 0u)) {
	case 0:gen_call_function_raw(dynrec_bt_word);break;
	case 1:gen_call_function_raw(dynrec_bts_word);break;
	case 2:gen_call_function_raw(dynrec_btr_word);break;
	case 3:gen_call_function_raw(dynrec_btc_word);break;
	case 4:gen_call_function_raw(dynrec_bt_dword);break;
	case 5:gen_call_function_raw(dynrec_bts_dword);break;
	case 6:gen_call_function_raw(dynrec_btr_dword);break;
	default:gen_call_function_raw(dynrec_btc_dword);break;
	}
}

/* BSF (reverse false), BSR Gv,Ev: the source read first (a fault leaves the flags), then a C
 * helper with the source and the old destination does the flags and returns the new
 * destination (unchanged for a zero source). The helper reads the flags before it. */
static void dyn_bit_scan(bool reverse) {
	dyn_get_modrm();
	AcquireFlags(FMASK_TEST);
	if (decode.modrm.mod<3) {
		dyn_fill_ea(FC_ADDR);
		dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	} else {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
	}
	MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
	if (decode.big_op) {
		if (reverse) gen_call_function_raw(dynrec_bsr_dword);
		else gen_call_function_raw(dynrec_bsf_dword);
	} else {
		if (reverse) gen_call_function_raw(dynrec_bsr_word);
		else gen_call_function_raw(dynrec_bsf_word);
	}
	MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.reg,decode.big_op);
}

/* BT, BTS, BTR, BTC (op 0-3) Ev,Gv (imm false) or Ev,Ib (imm true; the modrm reg field is the
 * operation): a C helper with the value and the bit number does the flags as the normal core
 * and returns the new value. With a register bit number, the memory operand's offset moves by
 * the signed bit number / 16 or 32 (dynrec_bt_offset_*) before the segment base is added, so
 * the limit check sees the word or dword that is accessed. The helper reads the flags before
 * it (FillFlags), so they are needed (AcquireFlags). A write fault after the flags changed
 * restarts the instruction, which computes the same flags again. */
static void dyn_bit_test(unsigned int op,bool imm) {
	dyn_get_modrm();
	AcquireFlags(FMASK_TEST);
	if (imm) op=(unsigned int)(decode.modrm.reg & 3);
	if (decode.modrm.mod==3) {
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,decode.modrm.rm,decode.big_op);
		if (imm) gen_mov_dword_to_reg_imm(FC_OP2,decode_fetchb());
		else MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		dyn_bit_test_gencall(op,decode.big_op);
		if (op) MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,decode.modrm.rm,decode.big_op);
		return;
	}
	if (imm) {
		dyn_fill_ea(FC_ADDR);
	} else {
		uint8_t seg_base=DRC_SEG_DS;
		dyn_fill_ea_inner(FC_ADDR,false,seg_base);
		const uint8_t seg=decode.seg_prefix_used ? decode.seg_prefix : seg_base;
		gen_mov_regs(FC_OP1,FC_ADDR);
		MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
		if (decode.big_addr) {
			if (decode.big_op) gen_call_function_raw(dynrec_bt_offset_d32);
			else gen_call_function_raw(dynrec_bt_offset_w32);
		} else {
			if (decode.big_op) gen_call_function_raw(dynrec_bt_offset_d16);
			else gen_call_function_raw(dynrec_bt_offset_w16);
		}
		gen_mov_regs(FC_ADDR,FC_RETOP);
		ADD_SEG_PHYS_TO_HOST_REG(FC_ADDR,seg);
		decode.ea_seg=seg;
	}
	dyn_read_word(FC_ADDR,FC_OP1,decode.big_op);
	if (op) gen_protect_addr_reg();
	if (imm) gen_mov_dword_to_reg_imm(FC_OP2,decode_fetchb());
	else MOV_REG_WORD_TO_HOST_REG(FC_OP2,decode.modrm.reg,decode.big_op);
	dyn_bit_test_gencall(op,decode.big_op);
	if (op) {
		gen_restore_addr_reg();
		dyn_write_word(FC_ADDR,FC_RETOP,decode.big_op);
	}
}

static void dyn_loop(LoopTypes type) {
	dyn_reduce_cycles();
	int8_t eip_add=(int8_t)decode_fetchb();
	uint32_t eip_base=decode.code-decode.code_start;
	DRC_PTR_SIZE_IM branch1=0;
	DRC_PTR_SIZE_IM branch2=0;
	switch (type) {
	case LOOP_E:
		dyn_branchflag_to_reg(BR_NZ);
		branch1=gen_create_branch_on_nonzero(FC_RETOP,true);
		break;
	case LOOP_NE:
		dyn_branchflag_to_reg(BR_Z);
		branch1=gen_create_branch_on_nonzero(FC_RETOP,true);
		break;
	default:
		break;
	}
	switch (type) {
	case LOOP_E:
	case LOOP_NE:
	case LOOP_NONE:
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_ECX,decode.big_addr);
		gen_add_imm(FC_OP1,(uint32_t)(-1));
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,DRC_REG_ECX,decode.big_addr);
		branch2=gen_create_branch_on_zero(FC_OP1,decode.big_addr);
		break;
	case LOOP_JCXZ:
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_ECX,decode.big_addr);
		branch2=gen_create_branch_on_nonzero(FC_OP1,decode.big_addr);
		break;
	default:
		break;
	}
	gen_add_direct_word(&reg_eip,eip_base+eip_add,true);
	dyn_jmp_link(0,decode.code+eip_add);
	if (branch1) {
		gen_fill_branch(branch1);
		MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_ECX,decode.big_addr);
		gen_add_imm(FC_OP1,(uint32_t)(-1));
		MOV_REG_WORD_FROM_HOST_REG(FC_OP1,DRC_REG_ECX,decode.big_addr);
	}
	// Branch taken
	gen_fill_branch(branch2);
	gen_add_direct_word(&reg_eip,eip_base,cpu.code.big);
	dyn_jmp_link(1,decode.code);
	dyn_closeblock();
}


static void dyn_ret_near(uint16_t bytes) {
	dyn_reduce_cycles();

	dyn_call_pop(decode.big_op);
	if (!decode.big_op) gen_extend_word(false,FC_RETOP);
	gen_mov_word_from_reg(FC_RETOP,decode.big_op?(void*)(&reg_eip):(void*)(&reg_ip),true);

	if (bytes) gen_add_direct_word(&reg_esp,bytes,true);
	dyn_return(BR_Normal);
	dyn_closeblock();
}

static void dyn_call_near_imm(void) {
	int32_t imm;
	if (decode.big_op) imm=(int32_t)decode_fetchd();
	else imm=(int16_t)decode_fetchw();
	dyn_set_eip_end(FC_OP1);
	dyn_call_push(decode.big_op);

	dyn_set_eip_end(FC_OP1,imm);
	gen_mov_word_from_reg(FC_OP1,decode.big_op?(void*)(&reg_eip):(void*)(&reg_ip),decode.big_op);

	dyn_reduce_cycles();
	dyn_jmp_link(0,decode.code+imm);
	dyn_closeblock();
}

static void dyn_ret_far(Bitu bytes) {
	dyn_reduce_cycles();
	dyn_set_eip_last_end(FC_RETOP);
	{ gen_call_function_IIR(dyn_pf(CPU_RET),decode.big_op,bytes,FC_RETOP); dyn_check_pagefault(); }
	dyn_return(BR_Normal);
	dyn_closeblock();
}

static void dyn_call_far_imm(void) {
	Bitu sel,off;
	off=decode.big_op ? decode_fetchd() : decode_fetchw();
	sel=decode_fetchw();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(FC_RETOP);
	{ gen_call_function_IIIR(dyn_pf(CPU_CALL),decode.big_op,sel,off,FC_RETOP); dyn_check_pagefault(); }
	dyn_return(BR_Normal);
	dyn_closeblock();
}

static void dyn_jmp_far_imm(void) {
    uint16_t sel;
    uint32_t off;
	off=decode.big_op ? decode_fetchd() : decode_fetchw();
	sel=decode_fetchw();
	dyn_reduce_cycles();
	dyn_set_eip_last_end(FC_RETOP);
	{ gen_call_function_IIIR(dyn_pf(CPU_JMP),decode.big_op,sel,off,FC_RETOP); dyn_check_pagefault(); }
	dyn_return(BR_Normal);
	dyn_closeblock();
}

static void dyn_iret(void) {
	dyn_reduce_cycles();
	dyn_set_eip_last_end(FC_RETOP);
	{ gen_call_function_IR(dyn_pf(CPU_IRET),decode.big_op,FC_RETOP); dyn_check_pagefault(); }
	dyn_return(BR_Iret);
	dyn_closeblock();
}

#if !(C_DEBUG)
static void dyn_interrupt(uint8_t num) {
	dyn_reduce_cycles();
	dyn_set_eip_last_end(FC_RETOP);
	{ gen_call_function_IIR(dyn_pf(CPU_Interrupt),num,CPU_INT_SOFTWARE,FC_RETOP); dyn_check_pagefault(); }
	dyn_return(BR_Normal);
	dyn_closeblock();
}
#endif


/* the string helpers do no segment limit checks: when the accesses need them, the normal core
 * runs the instruction (dynrec_string_slow). Returns the info word of dynrec_string_slow. */
static uint32_t dyn_string_limit_check(StringOps op) {
	{
		const uint8_t src_seg=decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS;
		const bool uses_si=(op<STR_STOSB) || (op>=STR_CMPSB);
		const bool uses_di=(op<STR_LODSB || op>=STR_STOSB);
		const bool di_read=(op>=STR_SCASB);
		const uint32_t info=(uses_si ? src_seg : 7u) | (uses_di ? 8u : 0u) |
			((uint32_t)(1u << (op & 3u)) << 4u) | (decode.rep ? 0x80u : 0u) | (decode.big_addr ? 0x100u : 0u) |
			(di_read ? 0x200u : 0u);
#ifdef DRC_INLINE_MEM
		uint8_t* checked=gen_string_limit_inline(info);
		gen_call_function_I(dynrec_string_slow,info);
		gen_im_fill(checked);
#else
		gen_call_function_I(dynrec_string_slow,info);
#endif
		save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_nonzero(FC_RETOP,true);
		save_info_dynrec[used_save_info_dynrec].cycles=decode.cycles;
		save_info_dynrec[used_save_info_dynrec].eip_change=decode.op_start-decode.code_start;
		save_info_dynrec[used_save_info_dynrec].type=string_normal_core;
		save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
		return info;
	}
}

/* SCAS and CMPS: one C call (dynrec_scas_cmps) that also sets the flags. The flags before it must
 * be real (a REP count of 0 keeps them), and the call's flags cannot be dropped. */
static void dyn_string_compare(StringOps op) {
	AcquireFlags(FMASK_TEST);
	uint32_t info=dyn_string_limit_check(op);
	if (op>=STR_CMPSB) info|=0x400u;
	if (decode.rep==REP_Z) info|=0x800u;
	{ gen_call_function_I(dyn_pf(dynrec_scas_cmps),info); dyn_check_pagefault(); }
	save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_nonzero(FC_RETOP,true);
	save_info_dynrec[used_save_info_dynrec].eip_change=decode.op_start-decode.code_start;
	save_info_dynrec[used_save_info_dynrec].type=string_break;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
}

static void dyn_string(StringOps op) {
	dyn_string_limit_check(op);
	// a REP string op that faults restarts with the iterations still to do
	if (decode.rep) dyn_pf_save_state(decode.big_addr ? DRC_PFR_STRING_ECX : DRC_PFR_STRING_CX);
	if (decode.rep) MOV_REG_WORD_TO_HOST_REG(FC_OP1,DRC_REG_ECX,decode.big_addr);
	else gen_mov_dword_to_reg_imm(FC_OP1,1);
	gen_mov_word_to_reg(FC_OP2,&cpu.direction,true);
	uint8_t di_base_addr=decode.seg_prefix_used ? decode.seg_prefix : DRC_SEG_DS;
	switch (op) {
		case STR_MOVSB:
			if (decode.big_addr) { gen_call_function_mm(dyn_pf(dynrec_movsb_dword),(Bitu)DRCD_SEG_PHYS(di_base_addr),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			else { gen_call_function_mm(dyn_pf(dynrec_movsb_word),(Bitu)DRCD_SEG_PHYS(di_base_addr),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			break;
		case STR_MOVSW:
			if (decode.big_addr) { gen_call_function_mm(dyn_pf(dynrec_movsw_dword),(Bitu)DRCD_SEG_PHYS(di_base_addr),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			else { gen_call_function_mm(dyn_pf(dynrec_movsw_word),(Bitu)DRCD_SEG_PHYS(di_base_addr),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			break;
		case STR_MOVSD:
			if (decode.big_addr) { gen_call_function_mm(dyn_pf(dynrec_movsd_dword),(Bitu)DRCD_SEG_PHYS(di_base_addr),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			else { gen_call_function_mm(dyn_pf(dynrec_movsd_word),(Bitu)DRCD_SEG_PHYS(di_base_addr),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			break;

		case STR_LODSB:
			if (decode.big_addr) { gen_call_function_m(dyn_pf(dynrec_lodsb_dword),(Bitu)DRCD_SEG_PHYS(di_base_addr)); dyn_check_pagefault(); }
			else { gen_call_function_m(dyn_pf(dynrec_lodsb_word),(Bitu)DRCD_SEG_PHYS(di_base_addr)); dyn_check_pagefault(); }
			break;
		case STR_LODSW:
			if (decode.big_addr) { gen_call_function_m(dyn_pf(dynrec_lodsw_dword),(Bitu)DRCD_SEG_PHYS(di_base_addr)); dyn_check_pagefault(); }
			else { gen_call_function_m(dyn_pf(dynrec_lodsw_word),(Bitu)DRCD_SEG_PHYS(di_base_addr)); dyn_check_pagefault(); }
			break;
		case STR_LODSD:
			if (decode.big_addr) { gen_call_function_m(dyn_pf(dynrec_lodsd_dword),(Bitu)DRCD_SEG_PHYS(di_base_addr)); dyn_check_pagefault(); }
			else { gen_call_function_m(dyn_pf(dynrec_lodsd_word),(Bitu)DRCD_SEG_PHYS(di_base_addr)); dyn_check_pagefault(); }
			break;

		case STR_STOSB:
			if (decode.big_addr) { gen_call_function_m(dyn_pf(dynrec_stosb_dword),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			else { gen_call_function_m(dyn_pf(dynrec_stosb_word),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			break;
		case STR_STOSW:
			if (decode.big_addr) { gen_call_function_m(dyn_pf(dynrec_stosw_dword),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			else { gen_call_function_m(dyn_pf(dynrec_stosw_word),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			break;
		case STR_STOSD:
			if (decode.big_addr) { gen_call_function_m(dyn_pf(dynrec_stosd_dword),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			else { gen_call_function_m(dyn_pf(dynrec_stosd_word),(Bitu)DRCD_SEG_PHYS(DRC_SEG_ES)); dyn_check_pagefault(); }
			break;
		default: IllegalOptionDynrec("dyn_string");
	}
	if (decode.rep) MOV_REG_WORD_FROM_HOST_REG(FC_RETOP,DRC_REG_ECX,decode.big_addr);

	if (op<STR_SCASB) {
		// those string operations are allowed for premature termination
		// when not enough cycles left
		if (!decode.big_addr) gen_extend_word(false,FC_RETOP);
		save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_nonzero(FC_RETOP,true);
		save_info_dynrec[used_save_info_dynrec].eip_change=decode.op_start-decode.code_start;
		save_info_dynrec[used_save_info_dynrec].type=string_break;
		save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
	}
}


static bool DynNMIPending()
{
	return CPU_NMI_pending;
}

/* end the block after an IN or OUT instruction that raised an NMI (CPU_Raise_NMI()), so the NMI
 * comes before the next instruction, as on the normal core (the Ensoniq AudioPCI legacy event
 * capture: its NMI handler reads the registers of the I/O instruction) */
static void dyn_check_nmirequest(void) {
	gen_call_function_raw(DynNMIPending);
	save_info_dynrec[used_save_info_dynrec].branch_pos=gen_create_branch_long_nonzero(FC_RETOP,false);
	if (!decode.cycles) decode.cycles++;
	save_info_dynrec[used_save_info_dynrec].cycles=decode.cycles;
	save_info_dynrec[used_save_info_dynrec].eip_change=decode.code-decode.code_start;
	if (!cpu.code.big) save_info_dynrec[used_save_info_dynrec].eip_change&=0xffff;
	save_info_dynrec[used_save_info_dynrec].type=normal;
	save_info_dynrec[used_save_info_dynrec++].fpu_last_insn=decode.fpu_last.insn;
}

static void dyn_read_port_byte_direct(uint8_t port) {
	gen_mov_dword_to_reg_imm(FC_OP1,port);
	gen_call_function_raw(dyn_pf(dynrec_io_readB));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
	dyn_check_nmirequest();
}

static void dyn_read_port_word_direct(uint8_t port) {
    gen_mov_dword_to_reg_imm(FC_OP1, port);
    if(decode.big_op)
        gen_call_function_raw(dyn_pf(dynrec_io_readD));
    else
        gen_call_function_raw(dyn_pf(dynrec_io_readW));
    dyn_check_pagefault();
    dyn_check_exception(FC_RETOP);
    dyn_check_nmirequest();
}

static void dyn_write_port_byte_direct(uint8_t port) {
	gen_mov_dword_to_reg_imm(FC_OP1,port);
	gen_call_function_raw(dyn_pf(dynrec_io_writeB));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
	dyn_check_nmirequest();
}

static void dyn_write_port_word_direct(uint8_t port) {
    gen_mov_dword_to_reg_imm(FC_OP1, port);
    if(decode.big_op)
        gen_call_function_raw(dyn_pf(dynrec_io_writeD));
    else
        gen_call_function_raw(dyn_pf(dynrec_io_writeW));
    dyn_check_pagefault();
    dyn_check_exception(FC_RETOP);
    dyn_check_nmirequest();
}


static void dyn_read_port_byte(void) {
	MOV_REG_WORD16_TO_HOST_REG(FC_OP1,DRC_REG_EDX);
	gen_extend_word(false,FC_OP1);
	gen_call_function_raw(dyn_pf(dynrec_io_readB));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
	dyn_check_nmirequest();
}

static void dyn_read_port_word(void) {
    MOV_REG_WORD16_TO_HOST_REG(FC_OP1, DRC_REG_EDX);
    gen_extend_word(false, FC_OP1);
    if(decode.big_op)
        gen_call_function_raw(dyn_pf(dynrec_io_readD));
    else
        gen_call_function_raw(dyn_pf(dynrec_io_readW));
    dyn_check_pagefault();
    dyn_check_exception(FC_RETOP);
    dyn_check_nmirequest();
}

static void dyn_write_port_byte(void) {
	MOV_REG_WORD16_TO_HOST_REG(FC_OP1,DRC_REG_EDX);
	gen_extend_word(false,FC_OP1);
	gen_call_function_raw(dyn_pf(dynrec_io_writeB));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
	dyn_check_nmirequest();
}

static void dyn_write_port_word(void) {
    MOV_REG_WORD16_TO_HOST_REG(FC_OP1, DRC_REG_EDX);
    gen_extend_word(false, FC_OP1);
    if(decode.big_op)
        gen_call_function_raw(dyn_pf(dynrec_io_writeD));
    else
        gen_call_function_raw(dyn_pf(dynrec_io_writeW));
    dyn_check_pagefault();
    dyn_check_exception(FC_RETOP);
    dyn_check_nmirequest();
}


static void dyn_enter(void) {
	Bitu bytes=decode_fetchw();
	Bitu level=decode_fetchb();
	dyn_pf_save_state(DRC_PFR_ESP|DRC_PFR_EBP);
	{ gen_call_function_III(dyn_pf(CPU_ENTER),decode.big_op,bytes,level); dyn_check_pagefault(); }
}

/* LEAVE, PUSHA and POPA return true on a stack limit fault (it is prepared). ESP changes only when all
 * memory accesses succeeded; the registers POPA has read before a fault keep their new values, as on
 * a real CPU */
template <typename T> static INLINE bool dynrec_leave(void) {
	const uint32_t off = reg_ebp & cpu.stack.mask;
	const PhysPt lin = SegPhys(ss) + off;
	if (dynrec_stack_faults(lin,sizeof(T))) return true;
	if (sizeof(T) == 4) reg_ebp = mem_readd(lin);
	else reg_bp = mem_readw(lin);
	reg_esp = (reg_esp & cpu.stack.notmask) | ((off + (uint32_t)sizeof(T)) & cpu.stack.mask);
	return false;
}

static bool DRC_CALL_CONV dynrec_leave_word(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_leave_word(void) { return dynrec_leave<uint16_t>(); }
static bool DRC_CALL_CONV dynrec_leave_dword(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_leave_dword(void) { return dynrec_leave<uint32_t>(); }

static void dyn_leave(void) {
	if (decode.big_op) gen_call_function_raw(dyn_pf(dynrec_leave_dword));
	else gen_call_function_raw(dyn_pf(dynrec_leave_word));
	dyn_check_pagefault();
	dyn_check_exception(FC_RETOP);
}


static const uint8_t dynrec_pusha_order[8] = {REGI_DI,REGI_SI,REGI_BP,REGI_SP,REGI_BX,REGI_DX,REGI_CX,REGI_AX};	// from the lowest address

/* the host address of the frame of PUSHA or POPA (off, the lowest offset) when it does not wrap around
 * and is in one page that the TLB has a pointer for, else nullptr */
static INLINE HostPt dynrec_pusha_block(const uint32_t off,const uint32_t len,const bool write) {
	const PhysPt lin = SegPhys(ss) + off;
	if (off > cpu.stack.mask - (len-1u) || (lin & 0xFFFu) > 0x1000u - len) return nullptr;
	const HostPt tlb = write ? get_tlb_write(lin) : get_tlb_read(lin);
	return tlb ? tlb+lin : nullptr;
}

template <typename T> static INLINE bool dynrec_pusha(void) {
	const uint32_t size = (uint32_t)sizeof(T);
	const uint32_t off = (reg_esp - 8u*size) & cpu.stack.mask;

	if (const HostPt p = dynrec_pusha_block(off,8u*size,true)) {
		if (dynrec_stack_faults(SegPhys(ss)+off,8u*size)) return true;
		for (unsigned int i=0;i < 8;i++) {
			if (sizeof(T) == 4) host_writed(p+i*4u,reg_32(dynrec_pusha_order[i]));
			else host_writew(p+i*2u,reg_16(dynrec_pusha_order[i]));
		}
	} else {
		for (unsigned int i=8;i-- > 0;) {
			const PhysPt a = SegPhys(ss) + ((off + i*size) & cpu.stack.mask);
			if (dynrec_stack_faults(a,size)) return true;
			/* true: a page fault, or a write to this block. The instruction starts again. (With
			 * mem_writed the page fault handler would run inside this loop, and its frame would
			 * overwrite the registers pushed so far: ESP is still the old one.) */
			if (sizeof(T) == 4) { if (mem_writed_checked(a,reg_32(dynrec_pusha_order[i]))) return true; }
			else if (mem_writew_checked(a,reg_16(dynrec_pusha_order[i]))) return true;
		}
	}
	reg_esp = (reg_esp & cpu.stack.notmask) | off;
	return false;
}

template <typename T> static INLINE bool dynrec_popa(void) {
	const uint32_t size = (uint32_t)sizeof(T);
	const uint32_t off = reg_esp & cpu.stack.mask;
	const HostPt p = dynrec_pusha_block(off,8u*size,false);

	if (p && dynrec_stack_faults(SegPhys(ss)+off,8u*size)) return true;
	for (unsigned int i=0;i < 8;i++) {
		const PhysPt a = SegPhys(ss) + ((off + i*size) & cpu.stack.mask);
		if (!p && dynrec_stack_faults(a,size)) return true;
		if (sizeof(T) == 4) {
			const uint32_t val = p ? host_readd(p+i*4u) : mem_readd(a);
			if (i != 3) reg_32(dynrec_pusha_order[i]) = val;	// not ESP
		} else {
			const uint16_t val = p ? host_readw(p+i*2u) : mem_readw(a);
			if (i != 3) reg_16(dynrec_pusha_order[i]) = val;
		}
	}
	reg_esp = (reg_esp & cpu.stack.notmask) | ((off + 8u*size) & cpu.stack.mask);
	return false;
}

static bool DRC_CALL_CONV dynrec_pusha_word(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_pusha_word(void) { return dynrec_pusha<uint16_t>(); }
static bool DRC_CALL_CONV dynrec_pusha_dword(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_pusha_dword(void) { return dynrec_pusha<uint32_t>(); }
static bool DRC_CALL_CONV dynrec_popa_word(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_popa_word(void) { return dynrec_popa<uint16_t>(); }
static bool DRC_CALL_CONV dynrec_popa_dword(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_popa_dword(void) { return dynrec_popa<uint32_t>(); }
