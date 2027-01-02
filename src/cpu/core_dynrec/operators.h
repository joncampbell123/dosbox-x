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



static uint8_t DRC_CALL_CONV dynrec_add_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_add_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=(uint8_t)(lf_var1b+lf_var2b);
	lflags.type=t_ADDb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_add_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_add_byte_simple(uint8_t op1,uint8_t op2) {
	return op1+op2;
}

static uint8_t DRC_CALL_CONV dynrec_adc_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_adc_byte(uint8_t op1,uint8_t op2) {
	lflags.oldcf=get_CF()!=0;
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=(uint8_t)(lf_var1b+lf_var2b+lflags.oldcf);
	lflags.type=t_ADCb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_adc_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_adc_byte_simple(uint8_t op1,uint8_t op2) {
	return (uint8_t)(op1+op2+(Bitu)(get_CF()!=0));
}

static uint8_t DRC_CALL_CONV dynrec_sub_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_sub_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=(uint8_t)(lf_var1b-lf_var2b);
	lflags.type=t_SUBb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_sub_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_sub_byte_simple(uint8_t op1,uint8_t op2) {
	return op1-op2;
}

static uint8_t DRC_CALL_CONV dynrec_sbb_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_sbb_byte(uint8_t op1,uint8_t op2) {
	lflags.oldcf=get_CF()!=0;
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=(uint8_t)(lf_var1b-(lf_var2b+lflags.oldcf));
	lflags.type=t_SBBb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_sbb_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_sbb_byte_simple(uint8_t op1,uint8_t op2) {
	return (uint8_t)(op1-(op2+(Bitu)(get_CF()!=0)));
}

static void DRC_CALL_CONV dynrec_cmp_byte(uint8_t op1,uint8_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_cmp_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=(uint8_t)(lf_var1b-lf_var2b);
	lflags.type=t_CMPb;
}

static void DRC_CALL_CONV dynrec_cmp_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_cmp_byte_simple(uint8_t op1,uint8_t op2) {
	(void)op1;
	(void)op2;
}

static uint8_t DRC_CALL_CONV dynrec_xor_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_xor_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=lf_var1b ^ lf_var2b;
	lflags.type=t_XORb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_xor_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_xor_byte_simple(uint8_t op1,uint8_t op2) {
	return op1 ^ op2;
}

static uint8_t DRC_CALL_CONV dynrec_and_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_and_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=lf_var1b & lf_var2b;
	lflags.type=t_ANDb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_and_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_and_byte_simple(uint8_t op1,uint8_t op2) {
	return op1 & op2;
}

static uint8_t DRC_CALL_CONV dynrec_or_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_or_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=lf_var1b | lf_var2b;
	lflags.type=t_ORb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_or_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_or_byte_simple(uint8_t op1,uint8_t op2) {
	return op1 | op2;
}

static void DRC_CALL_CONV dynrec_test_byte(uint8_t op1,uint8_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_test_byte(uint8_t op1,uint8_t op2) {
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=lf_var1b & lf_var2b;
	lflags.type=t_TESTb;
}

static void DRC_CALL_CONV dynrec_test_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_test_byte_simple(uint8_t op1,uint8_t op2) {
	(void)op1;
	(void)op2;
}

static uint16_t DRC_CALL_CONV dynrec_add_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_add_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=(uint16_t)(lf_var1w+lf_var2w);
	lflags.type=t_ADDw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_add_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_add_word_simple(uint16_t op1,uint16_t op2) {
	return op1+op2;
}

static uint16_t DRC_CALL_CONV dynrec_adc_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_adc_word(uint16_t op1,uint16_t op2) {
	lflags.oldcf=get_CF()!=0;
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=(uint16_t)(lf_var1w+lf_var2w+lflags.oldcf);
	lflags.type=t_ADCw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_adc_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_adc_word_simple(uint16_t op1,uint16_t op2) {
	return (uint16_t)(op1+op2+(Bitu)(get_CF()!=0));
}

static uint16_t DRC_CALL_CONV dynrec_sub_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_sub_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=(uint16_t)(lf_var1w-lf_var2w);
	lflags.type=t_SUBw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_sub_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_sub_word_simple(uint16_t op1,uint16_t op2) {
	return op1-op2;
}

static uint16_t DRC_CALL_CONV dynrec_sbb_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_sbb_word(uint16_t op1,uint16_t op2) {
	lflags.oldcf=get_CF()!=0;
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=(uint16_t)(lf_var1w-(lf_var2w+lflags.oldcf));
	lflags.type=t_SBBw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_sbb_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_sbb_word_simple(uint16_t op1,uint16_t op2) {
	return (uint16_t)(op1-(op2+(Bitu)(get_CF()!=0)));
}

static void DRC_CALL_CONV dynrec_cmp_word(uint16_t op1,uint16_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_cmp_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=(uint16_t)(lf_var1w-lf_var2w);
	lflags.type=t_CMPw;
}

static void DRC_CALL_CONV dynrec_cmp_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_cmp_word_simple(uint16_t op1,uint16_t op2) {
	(void)op1;
	(void)op2;
}

static uint16_t DRC_CALL_CONV dynrec_xor_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_xor_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=lf_var1w ^ lf_var2w;
	lflags.type=t_XORw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_xor_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_xor_word_simple(uint16_t op1,uint16_t op2) {
	return op1 ^ op2;
}

static uint16_t DRC_CALL_CONV dynrec_and_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_and_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=lf_var1w & lf_var2w;
	lflags.type=t_ANDw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_and_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_and_word_simple(uint16_t op1,uint16_t op2) {
	return op1 & op2;
}

static uint16_t DRC_CALL_CONV dynrec_or_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_or_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=lf_var1w | lf_var2w;
	lflags.type=t_ORw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_or_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_or_word_simple(uint16_t op1,uint16_t op2) {
	return op1 | op2;
}

static void DRC_CALL_CONV dynrec_test_word(uint16_t op1,uint16_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_test_word(uint16_t op1,uint16_t op2) {
	lf_var1w=op1;
	lf_var2w=op2;
	lf_resw=lf_var1w & lf_var2w;
	lflags.type=t_TESTw;
}

static void DRC_CALL_CONV dynrec_test_word_simple(uint16_t op1,uint16_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_test_word_simple(uint16_t op1,uint16_t op2) {
	(void)op1;
	(void)op2;
}

static uint32_t DRC_CALL_CONV dynrec_add_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_add_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d+lf_var2d;
	lflags.type=t_ADDd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_add_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_add_dword_simple(uint32_t op1,uint32_t op2) {
	return op1 + op2;
}

static uint32_t DRC_CALL_CONV dynrec_adc_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_adc_dword(uint32_t op1,uint32_t op2) {
	lflags.oldcf=get_CF()!=0;
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d+lf_var2d+lflags.oldcf;
	lflags.type=t_ADCd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_adc_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_adc_dword_simple(uint32_t op1,uint32_t op2) {
	return op1+op2+(Bitu)(get_CF()!=0);
}

static uint32_t DRC_CALL_CONV dynrec_sub_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_sub_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d-lf_var2d;
	lflags.type=t_SUBd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_sub_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_sub_dword_simple(uint32_t op1,uint32_t op2) {
	return op1-op2;
}

static uint32_t DRC_CALL_CONV dynrec_sbb_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_sbb_dword(uint32_t op1,uint32_t op2) {
	lflags.oldcf=get_CF()!=0;
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d-(lf_var2d+lflags.oldcf);
	lflags.type=t_SBBd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_sbb_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_sbb_dword_simple(uint32_t op1,uint32_t op2) {
	return op1-(op2+(Bitu)(get_CF()!=0));
}

static void DRC_CALL_CONV dynrec_cmp_dword(uint32_t op1,uint32_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_cmp_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d-lf_var2d;
	lflags.type=t_CMPd;
}

static void DRC_CALL_CONV dynrec_cmp_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_cmp_dword_simple(uint32_t op1,uint32_t op2) {
	(void)op1;
	(void)op2;
}

static uint32_t DRC_CALL_CONV dynrec_xor_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_xor_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d ^ lf_var2d;
	lflags.type=t_XORd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_xor_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_xor_dword_simple(uint32_t op1,uint32_t op2) {
	return op1 ^ op2;
}

static uint32_t DRC_CALL_CONV dynrec_and_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_and_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d & lf_var2d;
	lflags.type=t_ANDd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_and_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_and_dword_simple(uint32_t op1,uint32_t op2) {
	return op1 & op2;
}

static uint32_t DRC_CALL_CONV dynrec_or_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_or_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d | lf_var2d;
	lflags.type=t_ORd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_or_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_or_dword_simple(uint32_t op1,uint32_t op2) {
	return op1 | op2;
}

static void DRC_CALL_CONV dynrec_test_dword(uint32_t op1,uint32_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_test_dword(uint32_t op1,uint32_t op2) {
	lf_var1d=op1;
	lf_var2d=op2;
	lf_resd=lf_var1d & lf_var2d;
	lflags.type=t_TESTd;
}

static void DRC_CALL_CONV dynrec_test_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static void DRC_CALL_CONV dynrec_test_dword_simple(uint32_t op1,uint32_t op2) {
	(void)op1;
	(void)op2;
}


static void dyn_dop_byte_gencall(DualOps op) {
	switch (op) {
		case DOP_ADD:
			InvalidateFlags(dynrec_add_byte_simple,t_ADDb);
			gen_call_function_raw(dynrec_add_byte);
			break;
		case DOP_ADC:
			AcquireFlags(FLAG_CF);
			InvalidateFlagsPartially(dynrec_adc_byte_simple,t_ADCb);
			gen_call_function_raw(dynrec_adc_byte);
			break;
		case DOP_SUB:
			InvalidateFlags(dynrec_sub_byte_simple,t_SUBb);
			gen_call_function_raw(dynrec_sub_byte);
			break;
		case DOP_SBB:
			AcquireFlags(FLAG_CF);
			InvalidateFlagsPartially(dynrec_sbb_byte_simple,t_SBBb);
			gen_call_function_raw(dynrec_sbb_byte);
			break;
		case DOP_CMP:
			InvalidateFlags(dynrec_cmp_byte_simple,t_CMPb);
			gen_call_function_raw(dynrec_cmp_byte);
			break;
		case DOP_XOR:
			InvalidateFlags(dynrec_xor_byte_simple,t_XORb);
			gen_call_function_raw(dynrec_xor_byte);
			break;
		case DOP_AND:
			InvalidateFlags(dynrec_and_byte_simple,t_ANDb);
			gen_call_function_raw(dynrec_and_byte);
			break;
		case DOP_OR:
			InvalidateFlags(dynrec_or_byte_simple,t_ORb);
			gen_call_function_raw(dynrec_or_byte);
			break;
		case DOP_TEST:
			InvalidateFlags(dynrec_test_byte_simple,t_TESTb);
			gen_call_function_raw(dynrec_test_byte);
			break;
		default: IllegalOptionDynrec("dyn_dop_byte_gencall");
	}
}

#ifdef DRC_INLINE_LAZYCALL
#define DYN_DWORD_LAZYCALL(fct,ftype) gen_lazyflags_call_dword(ftype)
#else
#define DYN_DWORD_LAZYCALL(fct,ftype) gen_call_function_raw(fct)
#endif

#ifdef DRC_INLINE_LAZYFLAGS
// the flags of the dword ALU op are read by the next instruction, a Jcc: set the lazy flags in
// the generated code (gen_lazyflags_dword) instead of calling the helper
static bool dyn_dop_dword_lazyinline(DualOps op) {
	Bitu ftype;
	switch (op) {
		case DOP_ADD: ftype=t_ADDd; break;
		case DOP_SUB: ftype=t_SUBd; break;
		case DOP_CMP: ftype=t_CMPd; break;
		case DOP_AND: ftype=t_ANDd; break;
		case DOP_OR:  ftype=t_ORd; break;
		case DOP_XOR: ftype=t_XORd; break;
		case DOP_TEST: ftype=t_TESTd; break;
		default: return false;
	}
	if (!dyn_next_is_jcc()) return false;
	InvalidateFlags();
	dyn_queue_ftype(ftype);
	gen_lazyflags_dword(ftype);
	drc_lazy_jcc_at=decode.code;
	drc_lazy_jcc_ftype=ftype;
	return true;
}
#endif

static void dyn_dop_word_gencall(DualOps op,bool dword) {
	if (dword) {
#ifdef DRC_INLINE_LAZYFLAGS
		if (dyn_dop_dword_lazyinline(op)) return;
#endif
		switch (op) {
			case DOP_ADD:
				InvalidateFlags(dynrec_add_dword_simple,t_ADDd);
				DYN_DWORD_LAZYCALL(dynrec_add_dword,t_ADDd);
				break;
			case DOP_ADC:
				AcquireFlags(FLAG_CF);
				InvalidateFlagsPartially(dynrec_adc_dword_simple,t_ADCd);
				gen_call_function_raw(dynrec_adc_dword);
				break;
			case DOP_SUB:
				InvalidateFlags(dynrec_sub_dword_simple,t_SUBd);
				DYN_DWORD_LAZYCALL(dynrec_sub_dword,t_SUBd);
				break;
			case DOP_SBB:
				AcquireFlags(FLAG_CF);
				InvalidateFlagsPartially(dynrec_sbb_dword_simple,t_SBBd);
				gen_call_function_raw(dynrec_sbb_dword);
				break;
			case DOP_CMP:
				InvalidateFlags(dynrec_cmp_dword_simple,t_CMPd);
				DYN_DWORD_LAZYCALL(dynrec_cmp_dword,t_CMPd);
				break;
			case DOP_XOR:
				InvalidateFlags(dynrec_xor_dword_simple,t_XORd);
				DYN_DWORD_LAZYCALL(dynrec_xor_dword,t_XORd);
				break;
			case DOP_AND:
				InvalidateFlags(dynrec_and_dword_simple,t_ANDd);
				DYN_DWORD_LAZYCALL(dynrec_and_dword,t_ANDd);
				break;
			case DOP_OR:
				InvalidateFlags(dynrec_or_dword_simple,t_ORd);
				DYN_DWORD_LAZYCALL(dynrec_or_dword,t_ORd);
				break;
			case DOP_TEST:
				InvalidateFlags(dynrec_test_dword_simple,t_TESTd);
				DYN_DWORD_LAZYCALL(dynrec_test_dword,t_TESTd);
				break;
			default: IllegalOptionDynrec("dyn_dop_dword_gencall");
		}
	} else {
		switch (op) {
			case DOP_ADD:
				InvalidateFlags(dynrec_add_word_simple,t_ADDw);
				gen_call_function_raw(dynrec_add_word);
				break;
			case DOP_ADC:
				AcquireFlags(FLAG_CF);
				InvalidateFlagsPartially(dynrec_adc_word_simple,t_ADCw);
				gen_call_function_raw(dynrec_adc_word);
				break;
			case DOP_SUB:
				InvalidateFlags(dynrec_sub_word_simple,t_SUBw);
				gen_call_function_raw(dynrec_sub_word);
				break;
			case DOP_SBB:
				AcquireFlags(FLAG_CF);
				InvalidateFlagsPartially(dynrec_sbb_word_simple,t_SBBw);
				gen_call_function_raw(dynrec_sbb_word);
				break;
			case DOP_CMP:
				InvalidateFlags(dynrec_cmp_word_simple,t_CMPw);
				gen_call_function_raw(dynrec_cmp_word);
				break;
			case DOP_XOR:
				InvalidateFlags(dynrec_xor_word_simple,t_XORw);
				gen_call_function_raw(dynrec_xor_word);
				break;
			case DOP_AND:
				InvalidateFlags(dynrec_and_word_simple,t_ANDw);
				gen_call_function_raw(dynrec_and_word);
				break;
			case DOP_OR:
				InvalidateFlags(dynrec_or_word_simple,t_ORw);
				gen_call_function_raw(dynrec_or_word);
				break;
			case DOP_TEST:
				InvalidateFlags(dynrec_test_word_simple,t_TESTw);
				gen_call_function_raw(dynrec_test_word);
				break;
			default: IllegalOptionDynrec("dyn_dop_word_gencall");
		}
	}
}


static uint8_t DRC_CALL_CONV dynrec_inc_byte(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_inc_byte(uint8_t op) {
	LoadCF;
	lf_var1b=op;
	lf_resb=lf_var1b+1;
	lflags.type=t_INCb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_inc_byte_simple(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_inc_byte_simple(uint8_t op) {
	return op+1;
}

static uint8_t DRC_CALL_CONV dynrec_dec_byte(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_dec_byte(uint8_t op) {
	LoadCF;
	lf_var1b=op;
	lf_resb=lf_var1b-1;
	lflags.type=t_DECb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_dec_byte_simple(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_dec_byte_simple(uint8_t op) {
	return op-1;
}

static uint8_t DRC_CALL_CONV dynrec_not_byte(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_not_byte(uint8_t op) {
	return ~op;
}

static uint8_t DRC_CALL_CONV dynrec_neg_byte(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_neg_byte(uint8_t op) {
	lf_var1b=op;
	lf_resb=0-lf_var1b;
	lflags.type=t_NEGb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_neg_byte_simple(uint8_t op) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_neg_byte_simple(uint8_t op) {
	return 0-op;
}

static uint16_t DRC_CALL_CONV dynrec_inc_word(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_inc_word(uint16_t op) {
	LoadCF;
	lf_var1w=op;
	lf_resw=lf_var1w+1;
	lflags.type=t_INCw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_inc_word_simple(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_inc_word_simple(uint16_t op) {
	return op+1;
}

static uint16_t DRC_CALL_CONV dynrec_dec_word(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dec_word(uint16_t op) {
	LoadCF;
	lf_var1w=op;
	lf_resw=lf_var1w-1;
	lflags.type=t_DECw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_dec_word_simple(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dec_word_simple(uint16_t op) {
	return op-1;
}

static uint16_t DRC_CALL_CONV dynrec_not_word(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_not_word(uint16_t op) {
	return ~op;
}

static uint16_t DRC_CALL_CONV dynrec_neg_word(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_neg_word(uint16_t op) {
	lf_var1w=op;
	lf_resw=0-lf_var1w;
	lflags.type=t_NEGw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_neg_word_simple(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_neg_word_simple(uint16_t op) {
	return 0-op;
}

static uint32_t DRC_CALL_CONV dynrec_inc_dword(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_inc_dword(uint32_t op) {
	LoadCF;
	lf_var1d=op;
	lf_resd=lf_var1d+1;
	lflags.type=t_INCd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_inc_dword_simple(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_inc_dword_simple(uint32_t op) {
	return op+1;
}

static uint32_t DRC_CALL_CONV dynrec_dec_dword(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dec_dword(uint32_t op) {
	LoadCF;
	lf_var1d=op;
	lf_resd=lf_var1d-1;
	lflags.type=t_DECd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_dec_dword_simple(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dec_dword_simple(uint32_t op) {
	return op-1;
}

static uint32_t DRC_CALL_CONV dynrec_not_dword(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_not_dword(uint32_t op) {
	return ~op;
}

static uint32_t DRC_CALL_CONV dynrec_neg_dword(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_neg_dword(uint32_t op) {
	lf_var1d=op;
	lf_resd=0-lf_var1d;
	lflags.type=t_NEGd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_neg_dword_simple(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_neg_dword_simple(uint32_t op) {
	return 0-op;
}


static void dyn_sop_byte_gencall(SingleOps op) {
	switch (op) {
		case SOP_INC:
			InvalidateFlagsPartially(dynrec_inc_byte_simple,t_INCb);
			gen_call_function_raw(dynrec_inc_byte);
			break;
		case SOP_DEC:
			InvalidateFlagsPartially(dynrec_dec_byte_simple,t_DECb);
			gen_call_function_raw(dynrec_dec_byte);
			break;
		case SOP_NOT:
			gen_call_function_raw(dynrec_not_byte);
			break;
		case SOP_NEG:
			InvalidateFlags(dynrec_neg_byte_simple,t_NEGb);
			gen_call_function_raw(dynrec_neg_byte);
			break;
		default: IllegalOptionDynrec("dyn_sop_byte_gencall");
	}
}

#ifdef DRC_INLINE_INCDEC
// INC/DEC dword whose flags a Jcc reads (dyn_jcc_soon; gen_incdec_dword_inline)
static bool dyn_sop_dword_incdec_inline(SingleOps op) {
	if ((op!=SOP_INC && op!=SOP_DEC) || !mf_functions_num || !dyn_jcc_soon()) return false;
	const bool inc=(op==SOP_INC);
	uint8_t* done=gen_incdec_dword_inline(inc,mf_functions[mf_functions_num-1].ftype);
	if (!done) return false;
	if (inc) gen_call_function_raw(dynrec_inc_dword);
	else gen_call_function_raw(dynrec_dec_dword);
	gen_im_fill(done);
	dyn_queue_ftype(inc ? t_INCd : t_DECd);
	return true;
}
#endif

static void dyn_sop_word_gencall(SingleOps op,bool dword) {
	if (dword) {
#ifdef DRC_INLINE_INCDEC
		if (dyn_sop_dword_incdec_inline(op)) return;
#endif
		switch (op) {
			case SOP_INC:
				InvalidateFlagsPartially(dynrec_inc_dword_simple,t_INCd);
				gen_call_function_raw(dynrec_inc_dword);
				break;
			case SOP_DEC:
				InvalidateFlagsPartially(dynrec_dec_dword_simple,t_DECd);
				gen_call_function_raw(dynrec_dec_dword);
				break;
			case SOP_NOT:
				gen_call_function_raw(dynrec_not_dword);
				break;
			case SOP_NEG:
				InvalidateFlags(dynrec_neg_dword_simple,t_NEGd);
				gen_call_function_raw(dynrec_neg_dword);
				break;
			default: IllegalOptionDynrec("dyn_sop_dword_gencall");
		}
	} else {
		switch (op) {
			case SOP_INC:
				InvalidateFlagsPartially(dynrec_inc_word_simple,t_INCw);
				gen_call_function_raw(dynrec_inc_word);
				break;
			case SOP_DEC:
				InvalidateFlagsPartially(dynrec_dec_word_simple,t_DECw);
				gen_call_function_raw(dynrec_dec_word);
				break;
			case SOP_NOT:
				gen_call_function_raw(dynrec_not_word);
				break;
			case SOP_NEG:
				InvalidateFlags(dynrec_neg_word_simple,t_NEGw);
				gen_call_function_raw(dynrec_neg_word);
				break;
			default: IllegalOptionDynrec("dyn_sop_word_gencall");
		}
	}
}


static uint8_t DRC_CALL_CONV dynrec_rol_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_rol_byte(uint8_t op1,uint8_t op2) {
	if (!(op2&0x7)) {
		if (op2&0x18) {
			FillFlagsNoCFOF();
			SETFLAGBIT(CF,op1 & 1);
			SETFLAGBIT(OF,(op1 & 1) ^ (op1 >> 7));
		}
		return op1;
	}
	FillFlagsNoCFOF();
	lf_var1b=op1;
	lf_var2b=op2&0x07;
	lf_resb=(lf_var1b << lf_var2b) | (lf_var1b >> (8-lf_var2b));
	SETFLAGBIT(CF,lf_resb & 1);
	SETFLAGBIT(OF,(lf_resb & 1) ^ (lf_resb >> 7));
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_rol_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_rol_byte_simple(uint8_t op1,uint8_t op2) {
	if (!(op2&0x7)) return op1;
	return (op1 << (op2&0x07)) | (op1 >> (8-(op2&0x07)));
}

static uint8_t DRC_CALL_CONV dynrec_ror_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_ror_byte(uint8_t op1,uint8_t op2) {
	if (!(op2&0x7)) {
		if (op2&0x18) {
			FillFlagsNoCFOF();
			SETFLAGBIT(CF,op1>>7);
			SETFLAGBIT(OF,(op1>>7) ^ ((op1>>6) & 1));
		}
		return op1;
	}
	FillFlagsNoCFOF();
	lf_var1b=op1;
	lf_var2b=op2&0x07;
	lf_resb=(lf_var1b >> lf_var2b) | (lf_var1b << (8-lf_var2b));
	SETFLAGBIT(CF,lf_resb & 0x80);
	SETFLAGBIT(OF,(lf_resb ^ (lf_resb<<1)) & 0x80);
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_ror_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_ror_byte_simple(uint8_t op1,uint8_t op2) {
	if (!(op2&0x7)) return op1;
	return (op1 >> (op2&0x07)) | (op1 << (8-(op2&0x07)));
}

static uint8_t DRC_CALL_CONV dynrec_rcl_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_rcl_byte(uint8_t op1,uint8_t op2) {
	if (op2%9) {
		uint8_t cf=(uint8_t)FillFlags()&0x1;
		lf_var1b=op1;
		lf_var2b=op2%9;
		lf_resb=(lf_var1b << lf_var2b) | (cf << (lf_var2b-1)) | (lf_var1b >> (9-lf_var2b));
		SETFLAGBIT(CF,((lf_var1b >> (8-lf_var2b)) & 1));
		SETFLAGBIT(OF,(reg_flags & 1) ^ (lf_resb >> 7));
		return lf_resb;
	}
	/* count a multiple of 9: operand and CF unchanged, a Pentium still sets OF as for a
	 * rotate by 1 (as in instructions.h RCLB) */
	if (op2 && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	/* a count of 0 changes no flags */
		FillFlags();
		SETFLAGBIT(OF,(reg_flags & 1u) ^ ((unsigned int)op1 >> 7u));
	}
	return op1;
}

static uint8_t DRC_CALL_CONV dynrec_rcr_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_rcr_byte(uint8_t op1,uint8_t op2) {
	if (op2%9) {
		uint8_t cf=(uint8_t)FillFlags()&0x1;
		lf_var1b=op1;
		lf_var2b=op2%9;
	 	lf_resb=(lf_var1b >> lf_var2b) | (cf << (8-lf_var2b)) | (lf_var1b << (9-lf_var2b));					\
		SETFLAGBIT(CF,(lf_var1b >> (lf_var2b - 1)) & 1);
		SETFLAGBIT(OF,(lf_resb ^ (lf_resb<<1)) & 0x80);
		return lf_resb;
	}
	/* count a multiple of 9: a Pentium sets OF as for a rotate by 1 (instructions.h RCRB) */
	if (op2 && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	/* a count of 0 changes no flags */
		const unsigned int v=op1;
		FillFlags();
		SETFLAGBIT(OF,(v ^ (v<<1u)) & 0x80u);
	}
	return op1;
}

static uint8_t DRC_CALL_CONV dynrec_shl_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_shl_byte(uint8_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=lf_var1b << lf_var2b;
	/* 8-bit shift by 16 or 24: a Pentium sets the flags as for a count of 8 (instructions.h) */
	if ((lf_var2b == 16u || lf_var2b == 24u) && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) lf_var2b=8u;
	lflags.type=t_SHLb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_shl_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_shl_byte_simple(uint8_t op1,uint8_t op2) {
	if (!op2) return op1;
	return op1 << op2;
}

static uint8_t DRC_CALL_CONV dynrec_shr_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_shr_byte(uint8_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1b=op1;
	lf_var2b=op2;
	lf_resb=lf_var1b >> lf_var2b;
	/* 8-bit shift by 16 or 24: a Pentium sets the flags as for a count of 8 (instructions.h) */
	if ((lf_var2b == 16u || lf_var2b == 24u) && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) lf_var2b=8u;
	lflags.type=t_SHRb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_shr_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_shr_byte_simple(uint8_t op1,uint8_t op2) {
	if (!op2) return op1;
	return op1 >> op2;
}

static uint8_t DRC_CALL_CONV dynrec_sar_byte(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_sar_byte(uint8_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1b=op1;
	lf_var2b=op2;
	if (lf_var2b>8) lf_var2b=8;
    if (lf_var1b & 0x80) {
		lf_resb=(lf_var1b >> lf_var2b)| (0xff << (8 - lf_var2b));
	} else {
		lf_resb=lf_var1b >> lf_var2b;
    }
	lflags.type=t_SARb;
	return lf_resb;
}

static uint8_t DRC_CALL_CONV dynrec_sar_byte_simple(uint8_t op1,uint8_t op2) DRC_FC;
static uint8_t DRC_CALL_CONV dynrec_sar_byte_simple(uint8_t op1,uint8_t op2) {
	if (!op2) return op1;
	if (op2>8) op2=8;
    if (op1 & 0x80) return (op1 >> op2) | (0xff << (8 - op2));
	else return op1 >> op2;
}

static uint16_t DRC_CALL_CONV dynrec_rol_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_rol_word(uint16_t op1,uint8_t op2) {
	if (!(op2&0xf)) {
		if (op2&0x10) {
			FillFlagsNoCFOF();
			SETFLAGBIT(CF,op1 & 1);
			SETFLAGBIT(OF,(op1 & 1) ^ (op1 >> 15));
		}
		return op1;
	}
	FillFlagsNoCFOF();
	lf_var1w=op1;
	lf_var2b=op2&0xf;
	lf_resw=(lf_var1w << lf_var2b) | (lf_var1w >> (16-lf_var2b));
	SETFLAGBIT(CF,lf_resw & 1);
	SETFLAGBIT(OF,(lf_resw & 1) ^ (lf_resw >> 15));
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_rol_word_simple(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_rol_word_simple(uint16_t op1,uint8_t op2) {
	if (!(op2&0xf)) return op1;
	return (op1 << (op2&0xf)) | (op1 >> (16-(op2&0xf)));
}

static uint16_t DRC_CALL_CONV dynrec_ror_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_ror_word(uint16_t op1,uint8_t op2) {
	if (!(op2&0xf)) {
		if (op2&0x10) {
			FillFlagsNoCFOF();
			SETFLAGBIT(CF,op1>>15);
			SETFLAGBIT(OF,(op1>>15) ^ ((op1>>14) & 1));
		}
		return op1;
	}
	FillFlagsNoCFOF();
	lf_var1w=op1;
	lf_var2b=op2&0xf;
	lf_resw=(lf_var1w >> lf_var2b) | (lf_var1w << (16-lf_var2b));
	SETFLAGBIT(CF,lf_resw & 0x8000);
	SETFLAGBIT(OF,(lf_resw ^ (lf_resw<<1)) & 0x8000);
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_ror_word_simple(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_ror_word_simple(uint16_t op1,uint8_t op2) {
	if (!(op2&0xf)) return op1;
	return (op1 >> (op2&0xf)) | (op1 << (16-(op2&0xf)));
}

static uint16_t DRC_CALL_CONV dynrec_rcl_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_rcl_word(uint16_t op1,uint8_t op2) {
	if (op2%17) {
		uint16_t cf=(uint16_t)FillFlags()&0x1;
		lf_var1w=op1;
		lf_var2b=op2%17;
		lf_resw=(lf_var1w << lf_var2b) | (cf << (lf_var2b-1)) | (lf_var1w >> (17-lf_var2b));
		SETFLAGBIT(CF,((lf_var1w >> (16-lf_var2b)) & 1));
		SETFLAGBIT(OF,(reg_flags & 1) ^ (lf_resw >> 15));
		return lf_resw;
	}
	/* count a multiple of 17: operand and CF unchanged, a Pentium still sets OF as for a
	 * rotate by 1 (as in instructions.h RCLW) */
	if (op2 && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	/* a count of 0 changes no flags */
		FillFlags();
		SETFLAGBIT(OF,(reg_flags & 1u) ^ ((unsigned int)op1 >> 15u));
	}
	return op1;
}

static uint16_t DRC_CALL_CONV dynrec_rcr_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_rcr_word(uint16_t op1,uint8_t op2) {
	if (op2%17) {
		uint16_t cf=(uint16_t)FillFlags()&0x1;
		lf_var1w=op1;
		lf_var2b=op2%17;
	 	lf_resw=(lf_var1w >> lf_var2b) | (cf << (16-lf_var2b)) | (lf_var1w << (17-lf_var2b));
		SETFLAGBIT(CF,(lf_var1w >> (lf_var2b - 1)) & 1);
		SETFLAGBIT(OF,(lf_resw ^ (lf_resw<<1)) & 0x8000);
		return lf_resw;
	}
	/* count a multiple of 17: a Pentium sets OF as for a rotate by 1 (instructions.h RCRW) */
	if (op2 && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	/* a count of 0 changes no flags */
		const unsigned int v=op1;
		FillFlags();
		SETFLAGBIT(OF,(v ^ (v<<1u)) & 0x8000u);
	}
	return op1;
}

static uint16_t DRC_CALL_CONV dynrec_shl_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_shl_word(uint16_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1w=op1;
	lf_var2b=op2;
	lf_resw=lf_var1w << lf_var2b;
	lflags.type=t_SHLw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_shl_word_simple(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_shl_word_simple(uint16_t op1,uint8_t op2) {
	if (!op2) return op1;
	return op1 << op2;
}

static uint16_t DRC_CALL_CONV dynrec_shr_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_shr_word(uint16_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1w=op1;
	lf_var2b=op2;
	lf_resw=lf_var1w >> lf_var2b;
	lflags.type=t_SHRw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_shr_word_simple(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_shr_word_simple(uint16_t op1,uint8_t op2) {
	if (!op2) return op1;
	return op1 >> op2;
}

static uint16_t DRC_CALL_CONV dynrec_sar_word(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_sar_word(uint16_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1w=op1;
	lf_var2b=op2;
	if (lf_var2b>16) lf_var2b=16;
	if (lf_var1w & 0x8000) {
		lf_resw=(lf_var1w >> lf_var2b) | (0xffff << (16 - lf_var2b));
	} else {
		lf_resw=lf_var1w >> lf_var2b;
    }
	lflags.type=t_SARw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_sar_word_simple(uint16_t op1,uint8_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_sar_word_simple(uint16_t op1,uint8_t op2) {
	if (!op2) return op1;
	if (op2>16) op2=16;
	if (op1 & 0x8000) return (op1 >> op2) | (0xffff << (16 - op2));
	else return op1 >> op2;
}

static uint32_t DRC_CALL_CONV dynrec_rol_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_rol_dword(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	FillFlagsNoCFOF();
	lf_var1d=op1;
	lf_var2b=op2;
	lf_resd=(lf_var1d << lf_var2b) | (lf_var1d >> (32-lf_var2b));
	SETFLAGBIT(CF,lf_resd & 1);
	SETFLAGBIT(OF,(lf_resd & 1) ^ (lf_resd >> 31));
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_rol_dword_simple(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_rol_dword_simple(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	return (op1 << op2) | (op1 >> (32-op2));
}

static uint32_t DRC_CALL_CONV dynrec_ror_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_ror_dword(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	FillFlagsNoCFOF();
	lf_var1d=op1;
	lf_var2b=op2;
	lf_resd=(lf_var1d >> lf_var2b) | (lf_var1d << (32-lf_var2b));
	SETFLAGBIT(CF,lf_resd & 0x80000000);
	SETFLAGBIT(OF,(lf_resd ^ (lf_resd<<1)) & 0x80000000);
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_ror_dword_simple(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_ror_dword_simple(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	return (op1 >> op2) | (op1 << (32-op2));
}

static uint32_t DRC_CALL_CONV dynrec_rcl_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_rcl_dword(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	uint32_t cf=(uint32_t)FillFlags()&0x1;
	lf_var1d=op1;
	lf_var2b=op2;
	if (lf_var2b==1) {
		lf_resd=(lf_var1d << 1) | cf;
	} else 	{
		lf_resd=(lf_var1d << lf_var2b) | (cf << (lf_var2b-1)) | (lf_var1d >> (33-lf_var2b));
	}
	SETFLAGBIT(CF,((lf_var1d >> (32-lf_var2b)) & 1));
	SETFLAGBIT(OF,(reg_flags & 1) ^ (lf_resd >> 31));
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_rcr_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_rcr_dword(uint32_t op1,uint8_t op2) {
	if (op2) {
		uint32_t cf=(uint32_t)FillFlags()&0x1;
		lf_var1d=op1;
		lf_var2b=op2;
		if (lf_var2b==1) {
			lf_resd=lf_var1d >> 1 | cf << 31;
		} else {
 			lf_resd=(lf_var1d >> lf_var2b) | (cf << (32-lf_var2b)) | (lf_var1d << (33-lf_var2b));
		}
		SETFLAGBIT(CF,(lf_var1d >> (lf_var2b - 1)) & 1);
		SETFLAGBIT(OF,(lf_resd ^ (lf_resd<<1)) & 0x80000000);
		return lf_resd;
	} else return op1;
}

static uint32_t DRC_CALL_CONV dynrec_shl_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_shl_dword(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1d=op1;
	lf_var2b=op2;
	lf_resd=lf_var1d << lf_var2b;
	lflags.type=t_SHLd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_shl_dword_simple(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_shl_dword_simple(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	return op1 << op2;
}

static uint32_t DRC_CALL_CONV dynrec_shr_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_shr_dword(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var1d=op1;
	lf_var2b=op2;
	lf_resd=lf_var1d >> lf_var2b;
	lflags.type=t_SHRd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_shr_dword_simple(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_shr_dword_simple(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	return op1 >> op2;
}

static uint32_t DRC_CALL_CONV dynrec_sar_dword(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_sar_dword(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	lf_var2b=op2;
	lf_var1d=op1;
	if (lf_var1d & 0x80000000) {
		lf_resd=(lf_var1d >> lf_var2b) | (0xffffffff << (32 - lf_var2b));
	} else {
		lf_resd=lf_var1d >> lf_var2b;
    }
	lflags.type=t_SARd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_sar_dword_simple(uint32_t op1,uint8_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_sar_dword_simple(uint32_t op1,uint8_t op2) {
	if (!op2) return op1;
	if (op1 & 0x80000000) return (op1 >> op2) | (0xffffffff << (32 - op2));
	else return op1 >> op2;
}

static void dyn_shift_byte_gencall(ShiftOps op) {
	switch (op) {
		case SHIFT_ROL:
			InvalidateFlagsPartially(dynrec_rol_byte_simple,t_ROLb);
			gen_call_function_raw(dynrec_rol_byte);
			break;
		case SHIFT_ROR:
			InvalidateFlagsPartially(dynrec_ror_byte_simple,t_RORb);
			gen_call_function_raw(dynrec_ror_byte);
			break;
		case SHIFT_RCL:
			AcquireFlags(FLAG_CF);
			gen_call_function_raw(dynrec_rcl_byte);
			break;
		case SHIFT_RCR:
			AcquireFlags(FLAG_CF);
			gen_call_function_raw(dynrec_rcr_byte);
			break;
		case SHIFT_SHL:
		case SHIFT_SAL:
			InvalidateFlagsPartially(dynrec_shl_byte_simple,t_SHLb);
			gen_call_function_raw(dynrec_shl_byte);
			break;
		case SHIFT_SHR:
			InvalidateFlagsPartially(dynrec_shr_byte_simple,t_SHRb);
			gen_call_function_raw(dynrec_shr_byte);
			break;
		case SHIFT_SAR:
			InvalidateFlagsPartially(dynrec_sar_byte_simple,t_SARb);
			gen_call_function_raw(dynrec_sar_byte);
			break;
		default: IllegalOptionDynrec("dyn_shift_byte_gencall");
	}
}

static void dyn_shift_word_gencall(ShiftOps op,bool dword) {
	if (dword) {
		switch (op) {
			case SHIFT_ROL:
				InvalidateFlagsPartially(dynrec_rol_dword_simple,t_ROLd);
				gen_call_function_raw(dynrec_rol_dword);
				break;
			case SHIFT_ROR:
				InvalidateFlagsPartially(dynrec_ror_dword_simple,t_RORd);
				gen_call_function_raw(dynrec_ror_dword);
				break;
			case SHIFT_RCL:
				AcquireFlags(FLAG_CF);
				gen_call_function_raw(dynrec_rcl_dword);
				break;
			case SHIFT_RCR:
				AcquireFlags(FLAG_CF);
				gen_call_function_raw(dynrec_rcr_dword);
				break;
			case SHIFT_SHL:
			case SHIFT_SAL:
				InvalidateFlagsPartially(dynrec_shl_dword_simple,t_SHLd);
				gen_call_function_raw(dynrec_shl_dword);
				break;
			case SHIFT_SHR:
				InvalidateFlagsPartially(dynrec_shr_dword_simple,t_SHRd);
				gen_call_function_raw(dynrec_shr_dword);
				break;
			case SHIFT_SAR:
				InvalidateFlagsPartially(dynrec_sar_dword_simple,t_SARd);
				gen_call_function_raw(dynrec_sar_dword);
				break;
			default: IllegalOptionDynrec("dyn_shift_dword_gencall");
		}
	} else {
		switch (op) {
			case SHIFT_ROL:
				InvalidateFlagsPartially(dynrec_rol_word_simple,t_ROLw);
				gen_call_function_raw(dynrec_rol_word);
				break;
			case SHIFT_ROR:
				InvalidateFlagsPartially(dynrec_ror_word_simple,t_RORw);
				gen_call_function_raw(dynrec_ror_word);
				break;
			case SHIFT_RCL:
				AcquireFlags(FLAG_CF);
				gen_call_function_raw(dynrec_rcl_word);
				break;
			case SHIFT_RCR:
				AcquireFlags(FLAG_CF);
				gen_call_function_raw(dynrec_rcr_word);
				break;
			case SHIFT_SHL:
			case SHIFT_SAL:
				InvalidateFlagsPartially(dynrec_shl_word_simple,t_SHLw);
				gen_call_function_raw(dynrec_shl_word);
				break;
			case SHIFT_SHR:
				InvalidateFlagsPartially(dynrec_shr_word_simple,t_SHRw);
				gen_call_function_raw(dynrec_shr_word);
				break;
			case SHIFT_SAR:
				InvalidateFlagsPartially(dynrec_sar_word_simple,t_SARw);
				gen_call_function_raw(dynrec_sar_word);
				break;
			default: IllegalOptionDynrec("dyn_shift_word_gencall");
		}
	}
}

static uint16_t DRC_CALL_CONV dynrec_dshl_word(uint16_t op1,uint16_t op2,uint8_t op3) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dshl_word(uint16_t op1,uint16_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	lf_var2b=val;
	lf_var1d=(op1<<16)|op2;
	uint32_t tempd=lf_var1d << lf_var2b;
  	if (lf_var2b>16) tempd |= (op2 << (lf_var2b - 16));
	lf_resw=(uint16_t)(tempd >> 16);
	lflags.type=t_DSHLw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_dshl_word_simple(uint16_t op1,uint16_t op2,uint8_t op3) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dshl_word_simple(uint16_t op1,uint16_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	uint32_t tempd=(uint32_t)((((uint32_t)op1)<<16)|op2) << val;
  	if (val>16) tempd |= (op2 << (val - 16));
	return (uint16_t)(tempd >> 16);
}

static uint32_t DRC_CALL_CONV dynrec_dshl_dword(uint32_t op1,uint32_t op2,uint8_t op3) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dshl_dword(uint32_t op1,uint32_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	lf_var2b=val;
	lf_var1d=op1;
	lf_resd=(lf_var1d << lf_var2b) | (op2 >> (32-lf_var2b));
	lflags.type=t_DSHLd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_dshl_dword_simple(uint32_t op1,uint32_t op2,uint8_t op3) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dshl_dword_simple(uint32_t op1,uint32_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	return (op1 << val) | (op2 >> (32-val));
}

static uint16_t DRC_CALL_CONV dynrec_dshr_word(uint16_t op1,uint16_t op2,uint8_t op3) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dshr_word(uint16_t op1,uint16_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	lf_var2b=val;
	lf_var1d=(op2<<16)|op1;
	uint32_t tempd=lf_var1d >> lf_var2b;
  	if (lf_var2b>16) tempd |= (op2 << (32-lf_var2b ));
	lf_resw=(uint16_t)(tempd);
	lflags.type=t_DSHRw;
	return lf_resw;
}

static uint16_t DRC_CALL_CONV dynrec_dshr_word_simple(uint16_t op1,uint16_t op2,uint8_t op3) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dshr_word_simple(uint16_t op1,uint16_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	uint32_t tempd=(uint32_t)((((uint32_t)op2)<<16)|op1) >> val;
  	if (val>16) tempd |= (op2 << (32-val));
	return (uint16_t)(tempd);
}

static uint32_t DRC_CALL_CONV dynrec_dshr_dword(uint32_t op1,uint32_t op2,uint8_t op3) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dshr_dword(uint32_t op1,uint32_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	lf_var2b=val;
	lf_var1d=op1;
	lf_resd=(lf_var1d >> lf_var2b) | (op2 << (32-lf_var2b));
	lflags.type=t_DSHRd;
	return lf_resd;
}

static uint32_t DRC_CALL_CONV dynrec_dshr_dword_simple(uint32_t op1,uint32_t op2,uint8_t op3) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dshr_dword_simple(uint32_t op1,uint32_t op2,uint8_t op3) {
	uint8_t val=op3 & 0x1f;
	if (!val) return op1;
	return (op1 >> val) | (op2 << (32-val));
}

static void dyn_dpshift_word_gencall(bool left) {
	if (left) {
		DRC_PTR_SIZE_IM proc_addr=gen_call_function_R3(dynrec_dshl_word,FC_OP3);
		InvalidateFlagsPartially(dynrec_dshl_word_simple,proc_addr,t_DSHLw);
	} else {
		DRC_PTR_SIZE_IM proc_addr=gen_call_function_R3(dynrec_dshr_word,FC_OP3);
		InvalidateFlagsPartially(dynrec_dshr_word_simple,proc_addr,t_DSHRw);
	}
}

static void dyn_dpshift_dword_gencall(bool left) {
	if (left) {
		DRC_PTR_SIZE_IM proc_addr=gen_call_function_R3(dynrec_dshl_dword,FC_OP3);
		InvalidateFlagsPartially(dynrec_dshl_dword_simple,proc_addr,t_DSHLd);
	} else {
		DRC_PTR_SIZE_IM proc_addr=gen_call_function_R3(dynrec_dshr_dword,FC_OP3);
		InvalidateFlagsPartially(dynrec_dshr_dword_simple,proc_addr,t_DSHRd);
	}
}



/* the conditions as 0 or 1 (SETcc stores the value; TFLG_P and the flag getters can return a
 * flag bit) */
static uint32_t DRC_CALL_CONV dynrec_get_of(void)		DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_of(void)		{ return TFLG_O ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_nof(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_nof(void)	{ return TFLG_NO ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_cf(void)		DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_cf(void)		{ return TFLG_B ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_ncf(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_ncf(void)	{ return TFLG_NB ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_zf(void)		DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_zf(void)		{ return TFLG_Z ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_nzf(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_nzf(void)	{ return TFLG_NZ ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_sf(void)		DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_sf(void)		{ return TFLG_S ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_nsf(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_nsf(void)	{ return TFLG_NS ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_pf(void)		DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_pf(void)		{ return TFLG_P ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_npf(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_npf(void)	{ return TFLG_NP ? 1u : 0u; }

static uint32_t DRC_CALL_CONV dynrec_get_cf_or_zf(void)			DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_cf_or_zf(void)			{ return TFLG_BE ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_ncf_and_nzf(void)		DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_ncf_and_nzf(void)		{ return TFLG_NBE ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_sf_neq_of(void)			DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_sf_neq_of(void)			{ return TFLG_L ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_sf_eq_of(void)			DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_sf_eq_of(void)			{ return TFLG_NL ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_zf_or_sf_neq_of(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_zf_or_sf_neq_of(void)	{ return TFLG_LE ? 1u : 0u; }
static uint32_t DRC_CALL_CONV dynrec_get_nzf_and_sf_eq_of(void)	DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_get_nzf_and_sf_eq_of(void)	{ return TFLG_NLE ? 1u : 0u; }


/* BT, BTS, BTR, BTC on a word or dword value with the bit number in bit: the flags as in the
 * normal core (FillFlags, then CF and the Pentium's OF by BT_Flags); returns the new value */
#define DRC_BT_HELPER(name,type,bits,result)								\
static uint32_t DRC_CALL_CONV name(uint32_t value,uint32_t bit) DRC_FC;		\
static uint32_t DRC_CALL_CONV name(uint32_t value,uint32_t bit) {			\
	FillFlags();															\
	const type v=(type)value;												\
	const type mask=(type)(1u << (bit & (bits-1u)));						\
	BT_Flags(v,mask,bits);													\
	return (type)(result);													\
}
DRC_BT_HELPER(dynrec_bt_word,uint16_t,16u,v)
DRC_BT_HELPER(dynrec_bts_word,uint16_t,16u,v|mask)
DRC_BT_HELPER(dynrec_btr_word,uint16_t,16u,v&~mask)
DRC_BT_HELPER(dynrec_btc_word,uint16_t,16u,v^mask)
DRC_BT_HELPER(dynrec_bt_dword,uint32_t,32u,v)
DRC_BT_HELPER(dynrec_bts_dword,uint32_t,32u,v|mask)
DRC_BT_HELPER(dynrec_btr_dword,uint32_t,32u,v&~mask)
DRC_BT_HELPER(dynrec_btc_dword,uint32_t,32u,v^mask)
#undef DRC_BT_HELPER

/* BSF, BSR of value as in the normal core (FillFlags, the Pentium's undefined flags, ZF);
 * returns the bit index, or old (the destination unchanged) when value is 0 */
#define DRC_BS_HELPER(name,T,bits,reverse)								\
static uint32_t DRC_CALL_CONV name(uint32_t value,uint32_t old) DRC_FC;	\
static uint32_t DRC_CALL_CONV name(uint32_t value,uint32_t old) {		\
	T v=(T)value;													\
	FillFlags();														\
	if (CPU_UndefFlagsP5()) P5_BitScanFlags(v,bits,reverse);				\
	lflags.type=t_UNKNOWN;												\
	if (v==0) {															\
		SETFLAGBIT(ZF,true);											\
		return old;														\
	}																	\
	if (!CPU_UndefFlagsP5()) { SETFLAGBIT(ZF,false); }				\
	T result;														\
	if (reverse) {														\
		result=(T)(bits-1u);											\
		while ((v & (T)(1u << (bits-1u)))==0) { result--; v=(T)(v<<1); }	\
	} else {															\
		result=0;														\
		while ((v & 1u)==0) { result++; v=(T)(v>>1); }				\
	}																	\
	return result;														\
}
DRC_BS_HELPER(dynrec_bsf_word,uint16_t,16u,false)
DRC_BS_HELPER(dynrec_bsr_word,uint16_t,16u,true)
DRC_BS_HELPER(dynrec_bsf_dword,uint32_t,32u,false)
DRC_BS_HELPER(dynrec_bsr_dword,uint32_t,32u,true)
#undef DRC_BS_HELPER

/* the memory operand offset of BT* Ev,Gv: the bit number selects the word or dword relative
 * to the operand (signed), the sum wraps at 16 bits with 16-bit addressing (FixEA16) */
static uint32_t DRC_CALL_CONV dynrec_bt_offset_w16(uint32_t off,uint32_t bit) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_bt_offset_w16(uint32_t off,uint32_t bit) {
	return (uint16_t)(off + (uint32_t)((((int16_t)bit) >> 4) * 2));
}
static uint32_t DRC_CALL_CONV dynrec_bt_offset_d16(uint32_t off,uint32_t bit) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_bt_offset_d16(uint32_t off,uint32_t bit) {
	return (uint16_t)(off + (uint32_t)((((int32_t)bit) >> 5) * 4));
}
static uint32_t DRC_CALL_CONV dynrec_bt_offset_w32(uint32_t off,uint32_t bit) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_bt_offset_w32(uint32_t off,uint32_t bit) {
	return off + (uint32_t)((((int16_t)bit) >> 4) * 2);
}
static uint32_t DRC_CALL_CONV dynrec_bt_offset_d32(uint32_t off,uint32_t bit) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_bt_offset_d32(uint32_t off,uint32_t bit) {
	return off + (uint32_t)((((int32_t)bit) >> 5) * 4);
}

static void dyn_branchflag_to_reg(BranchTypes btype) {
#ifdef DRC_INLINE_CONDITIONS
	// the type of the last flag-setting instruction of this block, checked at run time
	uint8_t* done=nullptr;
	if (mf_functions_num) done=gen_branchflag_inline((unsigned int)btype,mf_functions[mf_functions_num-1].ftype);
#endif
	switch (btype) {
		case BR_O:gen_call_function_raw(dynrec_get_of);break;
		case BR_NO:gen_call_function_raw(dynrec_get_nof);break;
		case BR_B:gen_call_function_raw(dynrec_get_cf);break;
		case BR_NB:gen_call_function_raw(dynrec_get_ncf);break;
		case BR_Z:gen_call_function_raw(dynrec_get_zf);break;
		case BR_NZ:gen_call_function_raw(dynrec_get_nzf);break;
		case BR_BE:gen_call_function_raw(dynrec_get_cf_or_zf);break;
		case BR_NBE:gen_call_function_raw(dynrec_get_ncf_and_nzf);break;

		case BR_S:gen_call_function_raw(dynrec_get_sf);break;
		case BR_NS:gen_call_function_raw(dynrec_get_nsf);break;
		case BR_P:gen_call_function_raw(dynrec_get_pf);break;
		case BR_NP:gen_call_function_raw(dynrec_get_npf);break;
		case BR_L:gen_call_function_raw(dynrec_get_sf_neq_of);break;
		case BR_NL:gen_call_function_raw(dynrec_get_sf_eq_of);break;
		case BR_LE:gen_call_function_raw(dynrec_get_zf_or_sf_neq_of);break;
		case BR_NLE:gen_call_function_raw(dynrec_get_nzf_and_sf_eq_of);break;
	}
#ifdef DRC_INLINE_CONDITIONS
	if (done) gen_im_fill(done);
#endif
}


static void DRC_CALL_CONV dynrec_mul_byte(uint8_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_mul_byte(uint8_t op) {
	FillFlagsNoCFOF();
	reg_ax=reg_al*op;
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */
		SETFLAGBIT(ZF,reg_al == 0);
	}
	if (reg_ax & 0xff00) {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	} else {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	}
}

static void DRC_CALL_CONV dynrec_imul_byte(uint8_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_imul_byte(uint8_t op) {
	FillFlagsNoCFOF();
	reg_ax=((int8_t)reg_al) * ((int8_t)op);
	if ((reg_ax & 0xff80)==0xff80 || (reg_ax & 0xff80)==0x0000) {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	} else {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	}
}

static void DRC_CALL_CONV dynrec_mul_word(uint16_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_mul_word(uint16_t op) {
	FillFlagsNoCFOF();
	Bitu tempu=(Bitu)reg_ax*(Bitu)op;
	reg_ax=(uint16_t)(tempu);
	reg_dx=(uint16_t)(tempu >> 16);
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */
		SETFLAGBIT(ZF,reg_ax == 0);
	}
	if (reg_dx) {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	} else {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	}
}

static void DRC_CALL_CONV dynrec_imul_word(uint16_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_imul_word(uint16_t op) {
	FillFlagsNoCFOF();
	Bits temps=Bits((int16_t)reg_ax)*Bits((int16_t)op);
	reg_ax=(int16_t)(temps);
	reg_dx=(int16_t)(temps >> 16);
	if (((temps & 0xffff8000)==0xffff8000 || (temps & 0xffff8000)==0x0000)) {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	} else {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	}
}

static void DRC_CALL_CONV dynrec_mul_dword(uint32_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_mul_dword(uint32_t op) {
	FillFlagsNoCFOF();
	uint64_t tempu=(uint64_t)reg_eax*(uint64_t)op;
	reg_eax=(uint32_t)(tempu);
	reg_edx=(uint32_t)(tempu >> 32);
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */
		SETFLAGBIT(ZF,reg_eax == 0);
	}
	if (reg_edx) {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	} else {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	}
}

/* MUL/IMUL without the flags: what the flags optimization puts in their place when nothing reads
 * the flags before an instruction that sets them all (the ARM64 backend writes the operation
 * into the call slot instead) */
static void DRC_CALL_CONV dynrec_mul_dword_simple(uint32_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_mul_dword_simple(uint32_t op) {
	const uint64_t tempu=(uint64_t)reg_eax*(uint64_t)op;
	reg_eax=(uint32_t)(tempu);
	reg_edx=(uint32_t)(tempu >> 32);
}
static void DRC_CALL_CONV dynrec_imul_dword_simple(uint32_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_imul_dword_simple(uint32_t op) {
	const int64_t temps=((int64_t)((int32_t)reg_eax))*((int64_t)((int32_t)op));
	reg_eax=(uint32_t)(temps);
	reg_edx=(uint32_t)((uint64_t)temps >> 32);
}

static void DRC_CALL_CONV dynrec_imul_dword(uint32_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_imul_dword(uint32_t op) {
	FillFlagsNoCFOF();
	int64_t temps=((int64_t)((int32_t)reg_eax))*((int64_t)((int32_t)op));
	reg_eax=(uint32_t)(temps);
	reg_edx=(uint32_t)(temps >> 32);
	if ((reg_edx==0xffffffff) && (reg_eax & 0x80000000) ) {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	} else if ( (reg_edx==0x00000000) && (reg_eax< 0x80000000) ) {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	} else {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	}
}


static bool DRC_CALL_CONV dynrec_div_byte(uint8_t op) DRC_FC;
static bool DRC_CALL_CONV dynrec_div_byte(uint8_t op) {
	Bitu val=op;
	if (val==0) return CPU_PrepareException(0,0);
	Bitu quo=reg_ax / val;
	uint8_t rem=(uint8_t)(reg_ax % val);
	uint8_t quo8=(uint8_t)(quo&0xff);
	if (quo>0xff) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) {	/* the Pentium's undefined DIV/IDIV flags; other CPUs keep the flags */
		FillFlags();
		P5_DivFlags(reg_ax,val,8);
	}
	reg_ah=rem;
	reg_al=quo8;
	return false;
}

static bool DRC_CALL_CONV dynrec_idiv_byte(uint8_t op) DRC_FC;
static bool DRC_CALL_CONV dynrec_idiv_byte(uint8_t op) {
	Bits val=(int8_t)op;
	if (val==0) return CPU_PrepareException(0,0);
	Bits quo=((int16_t)reg_ax) / val;
	int8_t rem=(int8_t)((int16_t)reg_ax % val);
	int8_t quo8s=(int8_t)(quo&0xff);
	if (quo!=(int16_t)quo8s) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) {
		FillFlags();
		P5_DivFlags((uint64_t)((int16_t)reg_ax < 0 ? -(int32_t)(int16_t)reg_ax : (int16_t)reg_ax),(uint64_t)(val < 0 ? -val : val),8);
	}
	reg_ah=rem;
	reg_al=quo8s;
	return false;
}

static bool DRC_CALL_CONV dynrec_div_word(uint16_t op) DRC_FC;
static bool DRC_CALL_CONV dynrec_div_word(uint16_t op) {
	Bitu val=op;
	if (val==0)	return CPU_PrepareException(0,0);
	Bitu num=((uint32_t)reg_dx<<16)|reg_ax;
	Bitu quo=num/val;
	uint16_t rem=(uint16_t)(num % val);
	uint16_t quo16=(uint16_t)(quo&0xffff);
	if (quo!=(uint32_t)quo16) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) {
		FillFlags();
		P5_DivFlags(num,val,16);
	}
	reg_dx=rem;
	reg_ax=quo16;
	return false;
}

static bool DRC_CALL_CONV dynrec_idiv_word(uint16_t op) DRC_FC;
static bool DRC_CALL_CONV dynrec_idiv_word(uint16_t op) {
	Bits val=(int16_t)op;
	if (val==0) return CPU_PrepareException(0,0);
	Bits num=(int32_t)((reg_dx<<16)|reg_ax);
	if (val==-1 && num==INT32_MIN) return CPU_PrepareException(0,0);	// the host's division would trap
	Bits quo=num/val;
	int16_t rem=(int16_t)(num % val);
	int16_t quo16s=(int16_t)quo;
	if (quo!=(int32_t)quo16s) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) {
		FillFlags();
		P5_DivFlags((uint64_t)(num < 0 ? -(int64_t)num : (int64_t)num),(uint64_t)(val < 0 ? -val : val),16);
	}
	reg_dx=rem;
	reg_ax=quo16s;
	return false;
}

static bool DRC_CALL_CONV dynrec_div_dword(uint32_t op) DRC_FC;
static bool DRC_CALL_CONV dynrec_div_dword(uint32_t op) {
	Bitu val=op;
	if (val==0) return CPU_PrepareException(0,0);
	uint64_t num=(((uint64_t)reg_edx)<<32)|reg_eax;
	uint64_t quo=num/val;
	uint32_t rem=(uint32_t)(num % val);
	uint32_t quo32=(uint32_t)(quo&0xffffffff);
	if (quo!=(uint64_t)quo32) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) {
		FillFlags();
		P5_DivFlags(num,val,32);
	}
	reg_edx=rem;
	reg_eax=quo32;
	return false;
}

static bool DRC_CALL_CONV dynrec_idiv_dword(uint32_t op) DRC_FC;
static bool DRC_CALL_CONV dynrec_idiv_dword(uint32_t op) {
	Bits val=(int32_t)op;
	if (val==0) return CPU_PrepareException(0,0);
	int64_t num=(((uint64_t)reg_edx)<<32)|reg_eax;	
	if (val==-1 && num==INT64_MIN) return CPU_PrepareException(0,0);	// the host's division would trap
	int64_t quo=num/val;
	int32_t rem=(int32_t)(num % val);
	int32_t quo32s=(int32_t)(quo&0xffffffff);
	if (quo!=(int64_t)quo32s) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) {
		FillFlags();
		P5_DivFlags(num < 0 ? (uint64_t)0-(uint64_t)num : (uint64_t)num,(uint64_t)(val < 0 ? -(int64_t)val : (int64_t)val),32);
	}
	reg_edx=rem;
	reg_eax=quo32s;
	return false;
}


static uint16_t DRC_CALL_CONV dynrec_dimul_word(uint16_t op1,uint16_t op2) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_dimul_word(uint16_t op1,uint16_t op2) {
	FillFlagsNoCFOF();
	Bits res=Bits((int16_t)op1) * Bits((int16_t)op2);
	if ((res>=-32768) && (res<=32767)) {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	} else {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	}
	return (uint16_t)(res & 0xffff);
}

static uint32_t DRC_CALL_CONV dynrec_dimul_dword_simple(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dimul_dword_simple(uint32_t op1,uint32_t op2) {
	return op1*op2;
}
static uint32_t DRC_CALL_CONV dynrec_dimul_dword(uint32_t op1,uint32_t op2) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_dimul_dword(uint32_t op1,uint32_t op2) {
	FillFlagsNoCFOF();
	int64_t res=((int64_t)((int32_t)op1))*((int64_t)((int32_t)op2));
	if ((res>=-((int64_t)(2147483647)+1)) && (res<=(int64_t)2147483647)) {
		SETFLAGBIT(CF,false);
		SETFLAGBIT(OF,false);
	} else {
		SETFLAGBIT(CF,true);
		SETFLAGBIT(OF,true);
	}
	return (int32_t)res;
}



static uint16_t DRC_CALL_CONV dynrec_cbw(uint8_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_cbw(uint8_t op) {
	return (int8_t)op;
}

static uint32_t DRC_CALL_CONV dynrec_cwde(uint16_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_cwde(uint16_t op) {
	return (int16_t)op;
}

static uint16_t DRC_CALL_CONV dynrec_cwd(uint16_t op) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_cwd(uint16_t op) {
	if (op & 0x8000) return 0xffff;
	else return 0;
}

static uint32_t DRC_CALL_CONV dynrec_cdq(uint32_t op) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_cdq(uint32_t op) {
	if (op & 0x80000000) return 0xffffffff;
	else return 0;
}


static void DRC_CALL_CONV dynrec_sahf(uint16_t op) DRC_FC;
static void DRC_CALL_CONV dynrec_sahf(uint16_t op) {
	SETFLAGBIT(OF,get_OF());
	lflags.type=t_UNKNOWN;
	CPU_SetFlags(op>>8,FMASK_NORMAL & 0xff);
}


static void DRC_CALL_CONV dynrec_cmc(void) DRC_FC;
static void DRC_CALL_CONV dynrec_cmc(void) {
	FillFlags();
	SETFLAGBIT(CF,!(reg_flags & FLAG_CF));
}
static void DRC_CALL_CONV dynrec_clc(void) DRC_FC;
static void DRC_CALL_CONV dynrec_clc(void) {
	FillFlags();
	SETFLAGBIT(CF,false);
}
static void DRC_CALL_CONV dynrec_stc(void) DRC_FC;
static void DRC_CALL_CONV dynrec_stc(void) {
	FillFlags();
	SETFLAGBIT(CF,true);
}
static void DRC_CALL_CONV dynrec_cld(void) DRC_FC;
static void DRC_CALL_CONV dynrec_cld(void) {
	SETFLAGBIT(DF,false);
	cpu.direction=1;
}
static void DRC_CALL_CONV dynrec_std(void) DRC_FC;
static void DRC_CALL_CONV dynrec_std(void) {
	SETFLAGBIT(DF,true);
	cpu.direction=-1;
}


/* Nonzero when the string helpers below may not run a MOVS, LODS or STOS: they do no segment limit
 * checks, so every access the instruction makes (all (E)CX of them with REP) must be inside the
 * limits of a segment that needs no other check (Segs_check: the right type). Else the
 * normal core runs it (string_normal_core), which raises #GP/#SS where the limit is crossed,
 * with (E)SI, (E)DI and (E)CX at that point. Windows 98 gives Win32 programs an expand-down
 * flat data selector, so a NULL pointer access there must fault. info: bits 0-2 the source
 * segment (7 none), bit 3 ES:(E)DI written, bits 4-6 the access size, bit 7 REP, bit 8 a
 * 32-bit address size. */
static bool dynrec_string_range_ok(unsigned int s,uint32_t start,uint64_t count,unsigned int size,bool big,uint8_t need) {
	const SegCheck &c = Segs_check[s];
	if (!(c.access & need)) return false;
	const uint32_t first = c.base - (uint32_t)Segs.phys[s];	// first valid offset: 0, or limit + 1 (expand-down)
	const uint64_t span = (count - 1u) * size;
	uint64_t hi;
	if (cpu.direction > 0) {
		if (start < first) return false;
		hi = (uint64_t)start + span + size - 1u;
	} else {
		if (span > start || start - span < first) return false;	// runs below the first offset
		hi = (uint64_t)start + size - 1u;
	}
	if (!big && hi > 0xFFFFu) return false;	// wraps or crosses the 64 KB end: let the normal core decide
	if (hi > 0xFFFFFFFFull) return false;
	return hi - first <= (uint64_t)c.limit;
}

/* called with gen_call_function_I: the default calling convention, not DRC_CALL_CONV/DRC_FC
 * (fastcall on 32-bit x86 hosts, where gen_call_function_I pushes the parameter) */
static uint32_t dynrec_string_slow(uint32_t info) {
	if (!do_seg_limits) return 0;
	const bool big = (info & 0x100u) != 0;
	const uint64_t count = (info & 0x80u) ? (big ? (uint64_t)reg_ecx : (uint64_t)reg_cx) : 1u;
	if (!count) return 0;
	const unsigned int size = (info >> 4u) & 7u;
	const unsigned int si_seg = info & 7u;
	if (si_seg != 7u && !dynrec_string_range_ok(si_seg,big ? reg_esi : reg_si,count,size,big,1u)) return 1;
	if ((info & 8u) && !dynrec_string_range_ok(es,big ? reg_edi : reg_di,count,size,big,(info & 0x200u) ? 1u : 2u)) return 1;
	return 0;
}

/* SCAS and CMPS, with REPE/REPNE or none, after dynrec_string_slow: info as there plus bit 10 CMPS
 * (else SCAS) and bit 11 REPE. Like the normal core (DoString): the flags are those of CMP of the
 * last pair compared, unchanged when a REP count is 0. Returns nonzero when the cycles ran out with
 * the repeat condition still true (string_break: the instruction runs again). */
template <typename T> static inline T dynrec_scmp_read(PhysPt addr) {
	if (sizeof(T)==1) return (T)mem_readb(addr);
	if (sizeof(T)==2) return (T)mem_readw(addr);
	return (T)mem_readd(addr);
}

template <typename T> static uint32_t dynrec_scas_cmps_t(uint32_t info) {
	const bool big=(info & 0x100u)!=0;
	const bool rep=(info & 0x80u)!=0;
	const bool cmps=(info & 0x400u)!=0;
	const bool rep_zero=(info & 0x800u)!=0;
	const uint32_t add_mask=big ? 0xFFFFFFFFu : 0xFFFFu;
	uint32_t count=rep ? (reg_ecx & add_mask) : 1u;
	if (!count) return 0;
	const PhysPt si_base=cmps ? Segs.phys[info & 7u] : 0;
	const PhysPt di_base=SegPhys(es);
	uint32_t si=reg_esi & add_mask,di=reg_edi & add_mask;
	const uint32_t step=(uint32_t)((int32_t)cpu.direction*(int32_t)sizeof(T));
	T v1,v2;
	bool again=false;
	for (;;) {
		v1=cmps ? dynrec_scmp_read<T>(si_base+si) : (T)reg_eax;
		v2=dynrec_scmp_read<T>(di_base+di);
		si=(si+step) & add_mask;
		di=(di+step) & add_mask;
		count--;
		if (!rep) break;
		if ((--CPU_Cycles) <= 0) {
			again=(count!=0) && ((v1==v2)==rep_zero);
			break;
		}
		if ((v1==v2)!=rep_zero) break;
		if (!count) break;
	}
	if (cmps) reg_esi=(reg_esi & ~add_mask) | si;
	reg_edi=(reg_edi & ~add_mask) | di;
	if (rep) reg_ecx=(reg_ecx & ~add_mask) | count;
	if (sizeof(T)==1) { lf_var1b=(uint8_t)v1; lf_var2b=(uint8_t)v2; lf_resb=(uint8_t)(v1-v2); lflags.type=t_CMPb; }
	else if (sizeof(T)==2) { lf_var1w=(uint16_t)v1; lf_var2w=(uint16_t)v2; lf_resw=(uint16_t)(v1-v2); lflags.type=t_CMPw; }
	else { lf_var1d=(uint32_t)v1; lf_var2d=(uint32_t)v2; lf_resd=(uint32_t)(v1-v2); lflags.type=t_CMPd; }
	return again ? 1u : 0u;
}

/* called with gen_call_function_I: the default calling convention, not DRC_CALL_CONV/DRC_FC
 * (fastcall on 32-bit x86 hosts, where gen_call_function_I pushes the parameter) */
static uint32_t dynrec_scas_cmps(uint32_t info) {
	switch ((info >> 4u) & 7u) {
		case 1: return dynrec_scas_cmps_t<uint8_t>(info);
		case 2: return dynrec_scas_cmps_t<uint16_t>(info);
		default: return dynrec_scas_cmps_t<uint32_t>(info);
	}
}

/* REP MOVS/STOS element loops. Runs of elements whose bytes stay in one page with a direct TLB
 * pointer (read for the source, write for the destination: code pages, ROM and I/O handlers have
 * none) and do not wrap the index are done on host pointers, element by element in the same order
 * as before (an overlapping MOVSB still repeats the pattern). A destination page whose handler
 * has a direct write function (video memory) takes such a run through it, without the TLB
 * lookup and virtual call of mem_write* (it cannot fault). Other elements go through mem_read*
 * and mem_write* one at a time. SI/DI are stored after each run or element, as before. */
template <typename T> static inline T drc_str_host_read(const HostPt p) {
	if (sizeof(T)==1) return (T)host_readb(p);
	if (sizeof(T)==2) return (T)host_readw(p);
	return (T)host_readd(p);
}
template <typename T> static inline void drc_str_host_write(const HostPt p,const T v) {
	if (sizeof(T)==1) host_writeb(p,(uint8_t)v);
	else if (sizeof(T)==2) host_writew(p,(uint16_t)v);
	else host_writed(p,(uint32_t)v);
}
template <typename T> static inline void drc_str_mem_write(const PhysPt addr,const T v) {
	if (sizeof(T)==1) mem_writeb(addr,(uint8_t)v);
	else if (sizeof(T)==2) mem_writew(addr,(uint16_t)v);
	else mem_writed(addr,(uint32_t)v);
}
/* the direct write function (PageHandler::direct_write) of the handler of the page at linear
 * address addr for elements of type T, nullptr if it has none (RAM pages have a host pointer
 * instead): such a write never faults, a run of elements in the page can call it directly */
template <typename T> static inline void (*drc_str_direct_write(const PhysPt addr))(PhysPt,uint32_t) {
	return get_tlb_writehandler(addr)->direct_write[sizeof(T)==1 ? 0 : (sizeof(T)==2 ? 1 : 2)];
}
/* elements of size bytes from index idx on, stepping up (DF=0) or down, that stay in the page of
 * base+idx and in the index range 0..mask; 0 when the first one does not */
static inline uint32_t drc_str_run(const PhysPt base,const uint32_t idx,const bool up,const uint32_t mask,const uint32_t size) {
	const uint32_t off=(uint32_t)(base+idx) & 0xfffu;
	if (off+size>0x1000u || idx>mask-(size-1u)) return 0;
	if (up) {
		const uint32_t in_page=(0x1000u-off-size)/size+1u;
		const uint32_t in_index=(mask-(size-1u)-idx)/size+1u;
		return in_page<in_index ? in_page : in_index;
	} else {
		const uint32_t in_page=off/size+1u;
		const uint32_t in_index=idx/size+1u;
		return in_page<in_index ? in_page : in_index;
	}
}
template <typename T,bool big> static inline void drc_str_set_index(const unsigned int reg,const uint32_t v) {
	if (big) cpu_regs.regs[reg].dword[DW_INDEX]=v;
	else cpu_regs.regs[reg].word[W_INDEX]=(uint16_t)v;
}
template <typename T,bool big> static void drc_movs_run(uint32_t count,const int32_t dir,const PhysPt si_base,const PhysPt di_base,const uint32_t count_left) {
	const uint32_t mask=big ? 0xFFFFFFFFu : 0xFFFFu;
	const bool up=dir>0;
	const uint32_t step=(uint32_t)(dir*(int32_t)sizeof(T));
	while (count) {
		uint32_t si=big ? reg_esi : reg_si,di=big ? reg_edi : reg_di;
		uint32_t n=drc_str_run(si_base,si,up,mask,sizeof(T));
		if (n) { const uint32_t nd=drc_str_run(di_base,di,up,mask,sizeof(T)); if (nd<n) n=nd; }
		const HostPt rp=n ? get_tlb_read(si_base+si) : nullptr;
		const HostPt wp=rp ? get_tlb_write(di_base+di) : nullptr;
		void (*dw)(PhysPt,uint32_t)=nullptr;
		if (wp) {
			if (n>count) n=count;
			HostPt s=rp+(PhysPt)(si_base+si),d=wp+(PhysPt)(di_base+di);
			for (uint32_t i=0;i<n;i++) {
				drc_str_host_write<T>(d,drc_str_host_read<T>(s));
				s+=(intptr_t)(int32_t)step;d+=(intptr_t)(int32_t)step;
			}
			si+=n*step;di+=n*step;count-=n;
		} else if (rp && (dw=drc_str_direct_write<T>(di_base+di))!=nullptr) {
			// to a page whose handler writes directly (video memory): no fault, no TLB lookups
			if (n>count) n=count;
			HostPt s=rp+(PhysPt)(si_base+si);
			PhysPt d=di_base+di;
			for (uint32_t i=0;i<n;i++) {
				dw(d,(uint32_t)drc_str_host_read<T>(s));
				s+=(intptr_t)(int32_t)step;d+=step;
			}
			si+=n*step;di+=n*step;count-=n;
		} else {
			// the only access that can fault: a restart after a page fault does the elements left
			dynrec_pf.string_remaining=count_left+count;
			drc_str_mem_write<T>(di_base+di,dynrec_scmp_read<T>(si_base+si));
			si+=step;di+=step;count--;
		}
		drc_str_set_index<T,big>(REGI_SI,si & mask);
		drc_str_set_index<T,big>(REGI_DI,di & mask);
	}
}
template <typename T,bool big> static void drc_stos_run(uint32_t count,const int32_t dir,const PhysPt di_base,const uint32_t count_left) {
	const uint32_t mask=big ? 0xFFFFFFFFu : 0xFFFFu;
	const bool up=dir>0;
	const uint32_t step=(uint32_t)(dir*(int32_t)sizeof(T));
	const T v=(T)reg_eax;
	while (count) {
		uint32_t di=big ? reg_edi : reg_di;
		uint32_t n=drc_str_run(di_base,di,up,mask,sizeof(T));
		const HostPt wp=n ? get_tlb_write(di_base+di) : nullptr;
		void (*dw)(PhysPt,uint32_t)=nullptr;
		if (wp) {
			if (n>count) n=count;
			HostPt d=wp+(PhysPt)(di_base+di);
			for (uint32_t i=0;i<n;i++) {
				drc_str_host_write<T>(d,v);
				d+=(intptr_t)(int32_t)step;
			}
			di+=n*step;count-=n;
		} else if (n && (dw=drc_str_direct_write<T>(di_base+di))!=nullptr) {
			// to a page whose handler writes directly (video memory): no fault, no TLB lookups
			if (n>count) n=count;
			PhysPt d=di_base+di;
			for (uint32_t i=0;i<n;i++) {
				dw(d,(uint32_t)v);
				d+=step;
			}
			di+=n*step;count-=n;
		} else {
			// the only access that can fault: a restart after a page fault does the elements left
			dynrec_pf.string_remaining=count_left+count;
			drc_str_mem_write<T>(di_base+di,v);
			di+=step;count--;
		}
		drc_str_set_index<T,big>(REGI_DI,di & mask);
	}
}

static uint16_t DRC_CALL_CONV dynrec_movsb_word(uint16_t count,int16_t add_index,PhysPt si_base,PhysPt di_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_movsb_word(uint16_t count,int16_t add_index,PhysPt si_base,PhysPt di_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_movs_run<uint8_t,false>(count,add_index,si_base,di_base,count_left);
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_movsb_dword(uint32_t count,int32_t add_index,PhysPt si_base,PhysPt di_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_movsb_dword(uint32_t count,int32_t add_index,PhysPt si_base,PhysPt di_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count-CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_movs_run<uint8_t,true>(count,add_index,si_base,di_base,count_left);
	return count_left;
}

static uint16_t DRC_CALL_CONV dynrec_movsw_word(uint16_t count,int16_t add_index,PhysPt si_base,PhysPt di_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_movsw_word(uint16_t count,int16_t add_index,PhysPt si_base,PhysPt di_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_movs_run<uint16_t,false>(count,add_index,si_base,di_base,count_left);
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_movsw_dword(uint32_t count,int32_t add_index,PhysPt si_base,PhysPt di_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_movsw_dword(uint32_t count,int32_t add_index,PhysPt si_base,PhysPt di_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count-CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_movs_run<uint16_t,true>(count,add_index,si_base,di_base,count_left);
	return count_left;
}

static uint16_t DRC_CALL_CONV dynrec_movsd_word(uint16_t count,int16_t add_index,PhysPt si_base,PhysPt di_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_movsd_word(uint16_t count,int16_t add_index,PhysPt si_base,PhysPt di_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_movs_run<uint32_t,false>(count,add_index,si_base,di_base,count_left);
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_movsd_dword(uint32_t count,int32_t add_index,PhysPt si_base,PhysPt di_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_movsd_dword(uint32_t count,int32_t add_index,PhysPt si_base,PhysPt di_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_movs_run<uint32_t,true>(count,add_index,si_base,di_base,count_left);
	return count_left;
}


static uint16_t DRC_CALL_CONV dynrec_lodsb_word(uint16_t count,int16_t add_index,PhysPt si_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_lodsb_word(uint16_t count,int16_t add_index,PhysPt si_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	for (;count>0;count--) {
		dynrec_pf.string_remaining=(uint32_t)(count_left+count);	// for a restart after a page fault
		reg_al=mem_readb(si_base+reg_si);
		reg_si+=add_index;
	}
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_lodsb_dword(uint32_t count,int32_t add_index,PhysPt si_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_lodsb_dword(uint32_t count,int32_t add_index,PhysPt si_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	for (;count>0;count--) {
		dynrec_pf.string_remaining=(uint32_t)(count_left+count);	// for a restart after a page fault
		reg_al=mem_readb(si_base+reg_esi);
		reg_esi+=add_index;
	}
	return count_left;
}

static uint16_t DRC_CALL_CONV dynrec_lodsw_word(uint16_t count,int16_t add_index,PhysPt si_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_lodsw_word(uint16_t count,int16_t add_index,PhysPt si_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	add_index<<=1;
	for (;count>0;count--) {
		dynrec_pf.string_remaining=(uint32_t)(count_left+count);	// for a restart after a page fault
		reg_ax=mem_readw(si_base+reg_si);
		reg_si+=add_index;
	}
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_lodsw_dword(uint32_t count,int32_t add_index,PhysPt si_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_lodsw_dword(uint32_t count,int32_t add_index,PhysPt si_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	add_index<<=1;
	for (;count>0;count--) {
		dynrec_pf.string_remaining=(uint32_t)(count_left+count);	// for a restart after a page fault
		reg_ax=mem_readw(si_base+reg_esi);
		reg_esi+=add_index;
	}
	return count_left;
}

static uint16_t DRC_CALL_CONV dynrec_lodsd_word(uint16_t count,int16_t add_index,PhysPt si_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_lodsd_word(uint16_t count,int16_t add_index,PhysPt si_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	add_index<<=2;
	for (;count>0;count--) {
		dynrec_pf.string_remaining=(uint32_t)(count_left+count);	// for a restart after a page fault
		reg_eax=mem_readd(si_base+reg_si);
		reg_si+=add_index;
	}
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_lodsd_dword(uint32_t count,int32_t add_index,PhysPt si_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_lodsd_dword(uint32_t count,int32_t add_index,PhysPt si_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	add_index<<=2;
	for (;count>0;count--) {
		dynrec_pf.string_remaining=(uint32_t)(count_left+count);	// for a restart after a page fault
		reg_eax=mem_readd(si_base+reg_esi);
		reg_esi+=add_index;
	}
	return count_left;
}


static uint16_t DRC_CALL_CONV dynrec_stosb_word(uint16_t count,int16_t add_index,PhysPt di_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_stosb_word(uint16_t count,int16_t add_index,PhysPt di_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_stos_run<uint8_t,false>(count,add_index,di_base,count_left);
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_stosb_dword(uint32_t count,int32_t add_index,PhysPt di_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_stosb_dword(uint32_t count,int32_t add_index,PhysPt di_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count= (uint32_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_stos_run<uint8_t,true>(count,add_index,di_base,count_left);
	return count_left;
}

static uint16_t DRC_CALL_CONV dynrec_stosw_word(uint16_t count,int16_t add_index,PhysPt di_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_stosw_word(uint16_t count,int16_t add_index,PhysPt di_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_stos_run<uint16_t,false>(count,add_index,di_base,count_left);
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_stosw_dword(uint32_t count,int32_t add_index,PhysPt di_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_stosw_dword(uint32_t count,int32_t add_index,PhysPt di_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count=(uint32_t) CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_stos_run<uint16_t,true>(count,add_index,di_base,count_left);
	return count_left;
}

static uint16_t DRC_CALL_CONV dynrec_stosd_word(uint16_t count,int16_t add_index,PhysPt di_base) DRC_FC;
static uint16_t DRC_CALL_CONV dynrec_stosd_word(uint16_t count,int16_t add_index,PhysPt di_base) {
	uint16_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left=(uint16_t)(count-CPU_Cycles);
		count=(uint16_t)CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_stos_run<uint32_t,false>(count,add_index,di_base,count_left);
	return count_left;
}

static uint32_t DRC_CALL_CONV dynrec_stosd_dword(uint32_t count,int32_t add_index,PhysPt di_base) DRC_FC;
static uint32_t DRC_CALL_CONV dynrec_stosd_dword(uint32_t count,int32_t add_index,PhysPt di_base) {
	uint32_t count_left;
	if (count<(Bitu)CPU_Cycles) {
		count_left=0;
	} else {
		count_left= (uint32_t)(count - CPU_Cycles);
		count=(uint32_t) CPU_Cycles;
		CPU_Cycles=0;
	}
	drc_stos_run<uint32_t,true>(count,add_index,di_base,count_left);
	return count_left;
}


/* stack limit check for a push or pop of size bytes at linear address lin (the rules of
 * Core_StackLimitCheck in the normal core); true if #SS(0) is to be raised (it is prepared) */
static bool dynrec_stack_faults(const PhysPt lin,const uint32_t size) {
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

/* the push and pop functions return true on an exception (ESP unchanged then);
 * the pops leave the value in core_dynrec.readdata */
static bool DRC_CALL_CONV dynrec_push_word(uint16_t value) DRC_FC;
static bool DRC_CALL_CONV dynrec_push_word(uint16_t value) {
	uint32_t new_esp=(reg_esp&cpu.stack.notmask)|((reg_esp-2)&cpu.stack.mask);
	const PhysPt lin=SegPhys(ss) + (new_esp & cpu.stack.mask);
	if (dynrec_stack_faults(lin,2)) return true;
	mem_writew(lin,value);
	reg_esp=new_esp;
	return false;
}

static bool DRC_CALL_CONV dynrec_push_dword(uint32_t value) DRC_FC;
static bool DRC_CALL_CONV dynrec_push_dword(uint32_t value) {
	uint32_t new_esp=(reg_esp&cpu.stack.notmask)|((reg_esp-4)&cpu.stack.mask);
	const PhysPt lin=SegPhys(ss) + (new_esp & cpu.stack.mask);
	if (dynrec_stack_faults(lin,4)) return true;
	mem_writed(lin,value);
	reg_esp=new_esp;
	return false;
}

static bool DRC_CALL_CONV dynrec_pop_word(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_pop_word(void) {
	const PhysPt lin=SegPhys(ss) + (reg_esp & cpu.stack.mask);
	if (dynrec_stack_faults(lin,2)) return true;
	core_dynrec.readdata=mem_readw(lin);
	reg_esp=(reg_esp&cpu.stack.notmask)|((reg_esp+2)&cpu.stack.mask);
	return false;
}

static bool DRC_CALL_CONV dynrec_pop_dword(void) DRC_FC;
static bool DRC_CALL_CONV dynrec_pop_dword(void) {
	const PhysPt lin=SegPhys(ss) + (reg_esp & cpu.stack.mask);
	if (dynrec_stack_faults(lin,4)) return true;
	core_dynrec.readdata=mem_readd(lin);
	reg_esp=(reg_esp&cpu.stack.notmask)|((reg_esp+4)&cpu.stack.mask);
	return false;
}

/* port handlers are C code that may use the host FPU (long double): not on the guest
 * x87 state of the host FPU path (dyn_fpu_dh.h). They do not use the common FPU state,
 * so the host FPU is only saved, not copied into it. */
#ifdef DRC_DH_FPU
static void dh_fpu_save_io(void);
#define DRC_DH_FLUSH() dh_fpu_save_io()
#else
#define DRC_DH_FLUSH() do {} while (0)
#endif

static bool DRC_CALL_CONV dynrec_io_writeB(Bitu port) DRC_FC;
static bool DRC_CALL_CONV dynrec_io_writeB(Bitu port) {
	DRC_DH_FLUSH();
	bool ex = CPU_IO_Exception(port,1);
	if (!ex) IO_WriteB(port,reg_al);
	return ex;
}

static bool DRC_CALL_CONV dynrec_io_writeW(Bitu port) DRC_FC;
static bool DRC_CALL_CONV dynrec_io_writeW(Bitu port) {
	DRC_DH_FLUSH();
	bool ex = CPU_IO_Exception(port,2);
	if (!ex) IO_WriteW(port,reg_ax);
	return ex;
}

static bool DRC_CALL_CONV dynrec_io_writeD(Bitu port) DRC_FC;
static bool DRC_CALL_CONV dynrec_io_writeD(Bitu port) {
	DRC_DH_FLUSH();
	bool ex = CPU_IO_Exception(port,4);
	if (!ex) IO_WriteD(port,reg_eax);
	return ex;
}

static bool DRC_CALL_CONV dynrec_io_readB(Bitu port) DRC_FC;
static bool DRC_CALL_CONV dynrec_io_readB(Bitu port) {
	DRC_DH_FLUSH();
	bool ex = CPU_IO_Exception(port,1);
	if (!ex) reg_al = (uint8_t)IO_ReadB(port);
	return ex;
}

static bool DRC_CALL_CONV dynrec_io_readW(Bitu port) DRC_FC;
static bool DRC_CALL_CONV dynrec_io_readW(Bitu port) {
	DRC_DH_FLUSH();
	bool ex = CPU_IO_Exception(port,2);
	if (!ex) reg_ax = (uint16_t)IO_ReadW(port);
	return ex;
}

static bool DRC_CALL_CONV dynrec_io_readD(Bitu port) DRC_FC;
static bool DRC_CALL_CONV dynrec_io_readD(Bitu port) {
	DRC_DH_FLUSH();
	bool ex = CPU_IO_Exception(port,4);
	if (!ex) reg_eax = (uint32_t)IO_ReadD(port);
	return ex;
}
