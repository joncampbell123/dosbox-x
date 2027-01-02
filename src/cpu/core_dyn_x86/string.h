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

enum STRING_OP_DYNX86 {
	STR_OUTSB=0,STR_OUTSW,STR_OUTSD,
	STR_INSB=4,STR_INSW,STR_INSD,
	STR_MOVSB=8,STR_MOVSW,STR_MOVSD,
	STR_LODSB=12,STR_LODSW,STR_LODSD,
	STR_STOSB=16,STR_STOSW,STR_STOSD,
	STR_SCASB=20,STR_SCASW,STR_SCASD,
	STR_CMPSB=24,STR_CMPSW,STR_CMPSD
};

/* The memory accesses of a string instruction get the segment limit check of a ModR/M operand
 * (dyn_seglimit_check): the address in DREG(EA), segment seg_base. Windows 98 gives Win32
 * programs an expand-down flat data selector, and kernel32 lstrlenA(NULL) depends on REPNE SCASB
 * raising #GP there. A fault exits like a page fault does: (E)SI, (E)DI and (E)CX keep the
 * progress made and the instruction restarts. */
static void dyn_string_limit(DynReg * seg_base) {
	decode.ea_seg=dyn_segreg_index(seg_base);
	decode.ea_reg=DREG(EA);
	decode.ea_check=(decode.ea_seg != 0xFFu);
}

/* REP MOVS and REP STOS: the elements run here in one call, until the count or the time slice ends.
 * Elements that stay in one page with a direct TLB pointer (or a destination page whose handler has
 * a direct write function, video memory), do not wrap the index and pass the segment limit checks
 * are done as a run, element by element in the same order, so an overlapping copy still repeats its
 * pattern. Every other element goes through the checked accesses, the only ones that can fault or
 * change translated code. (E)SI, (E)DI and (E)CX always have the progress made, so the instruction
 * can restart. flags: element size | source segment register index << 8 | DYN_REPSTR_* */
#define DYN_REPSTR_MOVS	0x10000u
#define DYN_REPSTR_A32	0x20000u

/* elements of size bytes from index idx on, up or down, that stay in the page of base+idx and in the
 * index range 0..mask; 0 when the first one does not */
static INLINE uint32_t dyn_repstr_len(const PhysPt base,const uint32_t idx,const bool up,const uint32_t mask,const uint32_t size) {
	const uint32_t off = (uint32_t)(base+idx) & 0xfffu;
	if (off+size > 0x1000u || idx > mask-(size-1u)) return 0;
	const uint32_t in_page = up ? (0x1000u-off-size)/size+1u : off/size+1u;
	const uint32_t in_index = up ? (mask-(size-1u)-idx)/size+1u : idx/size+1u;
	return in_page < in_index ? in_page : in_index;
}

/* the n elements from index idx on pass the checks of dyn_seglimit_slow; raises nothing */
static INLINE bool dyn_repstr_limit_ok(const SegNames s,const uint32_t idx,const uint32_t n,const bool up,const uint32_t size,const bool write) {
	if (!do_seg_limits) return true;
	const uint32_t lo = up ? idx : idx-(n-1u)*size;
	const uint64_t last = (uint64_t)lo + (uint64_t)n*size - 1ull;
	const uint32_t lim = (uint32_t)SegLimit(s);
	if (Segs.expanddown[s]) {
		if ((lo <= lim && lim != 0) || last > CPU_SegExpandDownTop(s)) return false;
	} else if (last > (uint64_t)lim && (lim != 0xFFFFFFFFu || CPU_SegLimitWrapFaults())) return false;
	return !(cpu.pmode && !(reg_flags & FLAG_VM) && CPU_SegTypeFaults(s,write));
}

template <typename T> static INLINE T dyn_repstr_hread(const HostPt p) {
	if (sizeof(T) == 1) return (T)host_readb(p);
	if (sizeof(T) == 2) return (T)host_readw(p);
	return (T)host_readd(p);
}
template <typename T> static INLINE void dyn_repstr_hwrite(const HostPt p,const T v) {
	if (sizeof(T) == 1) host_writeb(p,(uint8_t)v);
	else if (sizeof(T) == 2) host_writew(p,(uint16_t)v);
	else host_writed(p,(uint32_t)v);
}
static INLINE bool dyn_repstr_read(const PhysPt a,uint8_t &v) { return mem_readb_checked(a,&v); }
static INLINE bool dyn_repstr_read(const PhysPt a,uint16_t &v) { return mem_readw_checked(a,&v); }
static INLINE bool dyn_repstr_read(const PhysPt a,uint32_t &v) { return mem_readd_checked(a,&v); }
static INLINE bool dyn_repstr_write(const PhysPt a,const uint8_t v) { return mem_writeb_checked(a,v); }
static INLINE bool dyn_repstr_write(const PhysPt a,const uint16_t v) { return mem_writew_checked(a,v); }
static INLINE bool dyn_repstr_write(const PhysPt a,const uint32_t v) { return mem_writed_checked(a,v); }

template <typename T> static bool dyn_repstr_run(const Bitu flags) {
	const SegNames seg = (SegNames)((flags >> 8u) & 0xFFu);
	const bool movs = (flags & DYN_REPSTR_MOVS) != 0;
	const uint32_t mask = (flags & DYN_REPSTR_A32) ? 0xFFFFFFFFu : 0xFFFFu;
	const bool up = cpu.direction > 0;
	const uint32_t step = (uint32_t)cpu.direction * (uint32_t)sizeof(T);
	const PhysPt si_base = movs ? SegPhys(seg) : 0, di_base = SegPhys(es);
	T v = (T)reg_eax;

	CPU_Cycles = (Bits)((int32_t)CPU_Cycles);	// translated code changes the low 32 bits only
	while (reg_ecx & mask) {
		const uint32_t si = reg_esi & mask, di = reg_edi & mask;
		uint32_t n = dyn_repstr_len(di_base,di,up,mask,sizeof(T));
		if (movs && n) { const uint32_t ns = dyn_repstr_len(si_base,si,up,mask,sizeof(T)); if (ns < n) n = ns; }
		if (n > (reg_ecx & mask)) n = reg_ecx & mask;
		if ((Bits)n > CPU_Cycles) n = CPU_Cycles > 0 ? (uint32_t)CPU_Cycles : 1u;
		HostPt rp = nullptr, wp = nullptr;
		void (*dw)(PhysPt,uint32_t) = nullptr;
		if (n && (!movs || (rp = get_tlb_read(si_base+si)) != nullptr)) {
			wp = get_tlb_write(di_base+di);
			if (!wp) dw = get_tlb_writehandler(di_base+di)->direct_write[sizeof(T) == 1 ? 0 : (sizeof(T) == 2 ? 1 : 2)];
		}
		if ((wp || dw) && dyn_repstr_limit_ok(es,di,n,up,sizeof(T),true) &&
			(!movs || dyn_repstr_limit_ok(seg,si,n,up,sizeof(T),false))) {
			HostPt s = movs ? rp + (PhysPt)(si_base+si) : nullptr;
			if (wp) {
				HostPt d = wp + (PhysPt)(di_base+di);
				if (movs) for (uint32_t i = 0;i < n;i++) { dyn_repstr_hwrite<T>(d,dyn_repstr_hread<T>(s)); s += (intptr_t)(int32_t)step; d += (intptr_t)(int32_t)step; }
				else for (uint32_t i = 0;i < n;i++) { dyn_repstr_hwrite<T>(d,v); d += (intptr_t)(int32_t)step; }
			} else {
				PhysPt d = di_base+di;
				if (movs) for (uint32_t i = 0;i < n;i++) { dw(d,(uint32_t)dyn_repstr_hread<T>(s)); s += (intptr_t)(int32_t)step; d += step; }
				else for (uint32_t i = 0;i < n;i++) { dw(d,(uint32_t)v); d += step; }
			}
		} else {
			n = 1;
			if (movs) {
				if (dyn_seglimit_slow(si_base+si,(Bitu)seg | (sizeof(T) << 8u))) return true;
				if (dyn_repstr_read(si_base+si,v)) return true;
			}
			if (dyn_seglimit_slow(di_base+di,(Bitu)es | (sizeof(T) << 8u) | 0x10000u)) return true;
			if (dyn_repstr_write(di_base+di,v)) return true;
		}
		if (movs) reg_esi = (reg_esi & ~mask) | ((si + n*step) & mask);
		reg_edi = (reg_edi & ~mask) | ((di + n*step) & mask);
		reg_ecx = (reg_ecx & ~mask) | ((reg_ecx - n) & mask);
		CPU_Cycles -= (Bits)n;
		if (CPU_Cycles <= 0) break;
	}
	return false;
}

/* From this many elements on the call is faster than the loop of dyn_string (measured on a Zen 4) */
#define DYN_REPSTR_MIN_MOVS	8
#define DYN_REPSTR_MIN_STOS	16

/* the call for the element count in (E)CX, flags are protected and the cycles before it are taken off */
static void dyn_rep_movs_stos(const bool movs,const unsigned int size) {
	DynReg * const seg = decode.segprefix ? decode.segprefix : DREG(DS);
	Bitu flags = size;
	if (movs) flags |= DYN_REPSTR_MOVS | ((Bitu)dyn_segreg_index(seg) << 8u);
	if (decode.big_addr) flags |= DYN_REPSTR_A32;

	dyn_save_critical_regs();
	void * const func = size == 1 ? (void*)&dyn_repstr_run<uint8_t> : (size == 2 ? (void*)&dyn_repstr_run<uint16_t> : (void*)&dyn_repstr_run<uint32_t>);
	dyn_call_function_pagefault_check(func,"%Id",flags);
	dyn_check_bool_exception_al();
	/* the time slice is over: leave the block, the instruction restarts for the elements left */
	gen_dop_word(DOP_TEST,true,DREG(CYCLES),DREG(CYCLES));
	gen_releasereg(DREG(CYCLES));
	dyn_savestate(&save_info[used_save_info].state);
	save_info[used_save_info].branch_pos = gen_create_branch_long(BR_LE);
	save_info[used_save_info].eip_change = decode.op_start-decode.code_start;
	if (!cpu.code.big) save_info[used_save_info].eip_change &= 0xffff;
	save_info[used_save_info].type = normal;
	save_info[used_save_info++].fpu_last_insn = decode.fpu_last_insn;
}

static void dyn_string(STRING_OP_DYNX86 op) {
	DynReg * si_base=decode.segprefix ? decode.segprefix : DREG(DS);
	DynReg * di_base=DREG(ES);
	DynReg * tmp_reg;bool usesi;bool usedi;bool cmp=false;
	gen_protectflags();
	if (decode.rep) {
		gen_dop_word_imm(DOP_SUB,true,DREG(CYCLES),decode.cycles);
		gen_releasereg(DREG(CYCLES));
		decode.cycles=0;
	}
	/* REP MOVS and REP STOS with many elements call a function, the loop below is for the others */
	const bool rep_movs=(op==STR_MOVSB || op==STR_MOVSW || op==STR_MOVSD);
	const bool rep_call=decode.rep && (rep_movs || op==STR_STOSB || op==STR_STOSW || op==STR_STOSD);
	DynState call_state;
	uint8_t * rep_call_jmp=NULL;
	if (rep_call) {
		gen_dop_word_imm(DOP_CMP,decode.big_addr,DREG(ECX),rep_movs ? DYN_REPSTR_MIN_MOVS : DYN_REPSTR_MIN_STOS);
		dyn_savestate(&call_state);
		rep_call_jmp=gen_create_branch_long(BR_NB);
	}
	/* Check what each string operation will be using */
	switch (op) {
	case STR_CMPSB:	case STR_CMPSW:	case STR_CMPSD:
		cmp=true;
	case STR_MOVSB:	case STR_MOVSW:	case STR_MOVSD:
		tmp_reg=DREG(TMPB);usesi=true;usedi=true;break;
	case STR_LODSB:	case STR_LODSW:	case STR_LODSD:
		tmp_reg=DREG(EAX);usesi=true;usedi=false;break;
	case STR_OUTSB:	case STR_OUTSW:	case STR_OUTSD:
		tmp_reg=DREG(TMPB);usesi=true;usedi=false;break;
	case STR_SCASB:	case STR_SCASW:	case STR_SCASD:
		cmp=true;
	case STR_STOSB:	case STR_STOSW:	case STR_STOSD:
		tmp_reg=DREG(EAX);usesi=false;usedi=true;break;
	case STR_INSB:	case STR_INSW:	case STR_INSD:
		tmp_reg=DREG(TMPB);usesi=false;usedi=true;break;
	default:
		IllegalOption("dyn_string op");
	}
	gen_load_host(&cpu.direction,DREG(TMPW),4);
	switch (op & 3) {
	case 0:break;
	case 1:gen_shift_word_imm(SHIFT_SHL,true,DREG(TMPW),1);break;
	case 2:gen_shift_word_imm(SHIFT_SHL,true,DREG(TMPW),2);break;
	default:
		IllegalOption("dyn_string shift");

	}
	if (usesi) {
		gen_preloadreg(DREG(ESI));
		DynRegs[G_ESI].flags|=DYNFLG_CHANGED;
		gen_preloadreg(si_base);
	}
	if (usedi) {
		gen_preloadreg(DREG(EDI));
		DynRegs[G_EDI].flags|=DYNFLG_CHANGED;
		gen_preloadreg(di_base);
	}
	if (decode.rep) {
		gen_preloadreg(DREG(ECX));
		DynRegs[G_ECX].flags|=DYNFLG_CHANGED;
	}
	DynState rep_state, cmp_state;
	dyn_savestate(&rep_state);
	uint8_t * rep_start=cache.pos;
	uint8_t * rep_ecx_jmp=NULL, * rep_cmp_jmp=NULL;
	/* Check if ECX!=zero */
	if (decode.rep) {
		gen_dop_word(DOP_TEST,decode.big_addr,DREG(ECX),DREG(ECX));
		rep_ecx_jmp=gen_create_branch_long(BR_Z);
	}
	if (usesi) {
		if (!decode.big_addr) {
			gen_extend_word(false,DREG(EA),DREG(ESI));
			gen_lea(DREG(EA),si_base,DREG(EA),0,0);
		} else {
			gen_lea(DREG(EA),si_base,DREG(ESI),0,0);
		}
		dyn_string_limit(si_base);
		switch (op&3) {
			case 0:dyn_read_byte(DREG(EA),tmp_reg,false);break;
			case 1:dyn_read_word(DREG(EA),tmp_reg,false);break;
			case 2:dyn_read_word(DREG(EA),tmp_reg,true);break;
		}
		switch (op) {
			case STR_OUTSB:
				gen_call_function((void*)&IO_WriteB,"%Dw%Dl",DREG(EDX),tmp_reg);break;
			case STR_OUTSW:
				gen_call_function((void*)&IO_WriteW,"%Dw%Dw",DREG(EDX),tmp_reg);break;
			case STR_OUTSD:
				gen_call_function((void*)&IO_WriteD,"%Dw%Dd",DREG(EDX),tmp_reg);break;
			default:
				break;
		}
	}
	if (usedi) {
		if (!decode.big_addr) {
			gen_extend_word(false,DREG(EA),DREG(EDI));
			gen_lea(DREG(EA),di_base,DREG(EA),0,0);
		} else {
			gen_lea(DREG(EA),di_base,DREG(EDI),0,0);
		}
		dyn_string_limit(di_base);
		if (cmp) {
			switch (op&3) {
			case 0:dyn_read_byte(DREG(EA),DREG(TMPD),false);break;
			case 1:dyn_read_word(DREG(EA),DREG(TMPD),false);break;
			case 2:dyn_read_word(DREG(EA),DREG(TMPD),true);break;
			}
			gen_needflags();
		}
		/* Maybe something special to be done to fill the value */
		switch (op) {
		case STR_INSB:
			gen_call_function((void*)&IO_ReadB,"%Dw%Rl",DREG(EDX),tmp_reg);
		case STR_MOVSB:
		case STR_STOSB:
			dyn_write_byte(DREG(EA),tmp_reg,false);
			break;
		case STR_CMPSB:
		case STR_SCASB:
			gen_dop_byte(DOP_CMP,tmp_reg,0,DREG(TMPD),0);
			break;
		case STR_INSW:
			gen_call_function((void*)&IO_ReadW,"%Dw%Rw",DREG(EDX),tmp_reg);
		case STR_MOVSW:
		case STR_STOSW:
			dyn_write_word(DREG(EA),tmp_reg,false);
			break;
		case STR_CMPSW:
		case STR_SCASW:
			gen_dop_word(DOP_CMP,false,tmp_reg,DREG(TMPD));
			break;
		case STR_INSD:
			gen_call_function((void*)&IO_ReadD,"%Dw%Rd",DREG(EDX),tmp_reg);
		case STR_MOVSD:
		case STR_STOSD:
			dyn_write_word(DREG(EA),tmp_reg,true);
			break;
		case STR_CMPSD:
		case STR_SCASD:
			gen_dop_word(DOP_CMP,true,tmp_reg,DREG(TMPD));
			break;
		default:
			IllegalOption("dyn_string op");
		}
		if (cmp) {
			gen_protectflags();
			
			if (decode.rep) {
				dyn_savestate(&cmp_state);
				rep_cmp_jmp=gen_create_branch_long(decode.rep == REP_NZ ? BR_Z : BR_NZ);
			}
		}
	}
	decode.ea_check=false;
	gen_releasereg(DREG(EA));gen_releasereg(DREG(TMPB));

	/* update registers */
	if (usesi) gen_dop_word(DOP_ADD,decode.big_addr,DREG(ESI),DREG(TMPW));
	if (usedi) gen_dop_word(DOP_ADD,decode.big_addr,DREG(EDI),DREG(TMPW));

	if (decode.rep) {
		gen_sop_word(SOP_DEC,decode.big_addr,DREG(ECX));
		gen_sop_word(SOP_DEC,true,DREG(CYCLES));
		gen_releasereg(DREG(CYCLES));
		dyn_savestate(&save_info[used_save_info].state);
		save_info[used_save_info].branch_pos=gen_create_branch_long(BR_LE);
		save_info[used_save_info].eip_change=decode.op_start-decode.code_start;
		save_info[used_save_info].type=normal;
		save_info[used_save_info++].fpu_last_insn=decode.fpu_last_insn;

		/* Jump back to start of ECX check */
		dyn_synchstate(&rep_state);
		gen_create_jump(rep_start);

		if (cmp) {
			dyn_loadstate(&cmp_state);
			gen_fill_branch_long(rep_cmp_jmp);

			/* update registers */
			if (usesi) gen_dop_word(DOP_ADD,decode.big_addr,DREG(ESI),DREG(TMPW));
			if (usedi) gen_dop_word(DOP_ADD,decode.big_addr,DREG(EDI),DREG(TMPW));

			gen_sop_word(SOP_DEC,decode.big_addr,DREG(ECX));

			dyn_synchstate(&rep_state);
		}

		dyn_loadstate(&rep_state);
		gen_fill_branch_long(rep_ecx_jmp);
	}
	gen_releasereg(DREG(TMPW));
	if (rep_call) {
		DynState end_state;
		dyn_savestate(&end_state);
		uint8_t * const end_jmp=gen_create_jump();
		gen_fill_branch_long(rep_call_jmp);
		dyn_loadstate(&call_state);
		dyn_rep_movs_stos(rep_movs,1u << (op & 3));
		dyn_synchstate(&end_state);
		gen_fill_jump(end_jmp);
	}
}
