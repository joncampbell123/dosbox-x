
#include "mmx.h"

static MMX_reg mmxtmp;

#if C_TARGETCPU != X86_64
static void MMX_LOAD_64(PhysPt addr) {
	mmxtmp.ud.d0 = mem_readd(addr);
	mmxtmp.ud.d1 = mem_readd(addr + 4);
}

/* true if it changed the code of the running block: the normal core does the store once more */
static bool MMX_STORE_64(PhysPt addr) {
	mem_writed(addr, mmxtmp.ud.d0);
	mem_writed(addr + 4, mmxtmp.ud.d1);
	if (GCC_LIKELY(cache.block.running->page.handler != nullptr)) return false;
	cpu.exception.which = SMC_CURRENT_BLOCK;
	return true;
}
#endif

#if C_TARGETCPU != X86_64
/* the segment limit check of the memory access functions for an 8-byte operand in C */
static void dyn_mmx_seglimit_check(const bool write) {
	if (!decode.ea_check || !do_seg_limits) return;
	gen_protectflags();
	gen_call_function((void*)&dyn_seglimit_slow, "%Dd%Id", DREG(EA),
		(uint32_t)decode.ea_seg | (8u << 8u) | (write ? 0x10000u : 0u));
	dyn_check_bool_exception_al();
}
#endif

/* Memory operands: the memory access of the translated code (dyn_read_word/dyn_write_word: TLB
 * fast path inline, the segment limit check, page faults as for other accesses) moves the value
 * between guest memory and mmxtmp, which the host MMX instruction reads or wrote. A 64-bit operand
 * is two dword accesses after one 8-byte limit check (x86-64 hosts; 32-bit hosts call C for it).
 * Releases DREG(EA), as the "%Ddr" C calls did. */
static void dyn_mmx_load_tmp32(void) {
	dyn_read_word(DREG(EA),DREG(TMPW),true,true);
	gen_save_host(&mmxtmp.ud.d0,DREG(TMPW),4);
	gen_releasereg(DREG(TMPW));
}

static void dyn_mmx_store_tmp32(void) {
	gen_load_host(&mmxtmp.ud.d0,DREG(TMPW),4);
	dyn_write_word(DREG(EA),DREG(TMPW),true,true);
	gen_releasereg(DREG(TMPW));
}

static void dyn_mmx_load_tmp64(void) {
#if C_TARGETCPU == X86_64
	dyn_seglimit_check(DREG(EA),8u,false);
	const bool ea_check=decode.ea_check;
	decode.ea_check=false;			// checked for all 8 bytes above
	gen_lea(DREG(TMPD),DREG(EA),0,0,4);
	dyn_read_word(DREG(EA),DREG(TMPW),true,true);
	dyn_read_word(DREG(TMPD),DREG(TMPB),true,true);
	/* one 64-bit store: two dword stores read back by the 64-bit MMX operand would miss store
	 * forwarding (a stall of 10+ host cycles per instruction). The dword loads zero-extend. */
	const int lo=FindDynReg(DREG(TMPW))->index;
	const int hi=FindDynReg(DREG(TMPB))->index;
	opcode(4).set64().setrm(hi).setimm(32,1).Emit8(0xC1);	// shl hi,32
	opcode(hi).set64().setrm(lo).Emit8(0x09);		// or lo,hi
	opcode(lo).set64().setabsaddr(&mmxtmp).Emit8(0x89);	// mov [mmxtmp],lo
	gen_releasereg(DREG(TMPW));
	gen_releasereg(DREG(TMPB));
	decode.ea_check=ea_check;
#else
	dyn_mmx_seglimit_check(false);
	dyn_call_function_pagefault_check((void*)&MMX_LOAD_64, "%Ddr", DREG(EA));
#endif
}

static void dyn_mmx_store_tmp64(void) {
#if C_TARGETCPU == X86_64
	dyn_seglimit_check(DREG(EA),8u,true);
	const bool ea_check=decode.ea_check;
	decode.ea_check=false;			// checked for all 8 bytes above
	gen_lea(DREG(TMPD),DREG(EA),0,0,4);
	gen_load_host(&mmxtmp.ud.d0,DREG(TMPW),4);
	dyn_write_word(DREG(EA),DREG(TMPW),true,true);
	gen_load_host(&mmxtmp.ud.d1,DREG(TMPW),4);
	dyn_write_word(DREG(TMPD),DREG(TMPW),true,true);
	gen_releasereg(DREG(TMPW));
	decode.ea_check=ea_check;
#else
	dyn_mmx_seglimit_check(true);
	dyn_call_function_pagefault_check((void*)&MMX_STORE_64, "%Ddr", DREG(EA));
	dyn_check_bool_exception_al();
#endif
}

// add simple instruction (that operates only with mm regs)
static void dyn_mmx_simple(Bitu op, uint8_t modrm) {
	cache_addw((uint16_t)(0x0F | (op << 8))); cache_addb(modrm);
}

// same but with imm8 also
static void dyn_mmx_simple_imm8(uint8_t op, uint8_t modrm, uint8_t imm) {
	cache_addw(0x0F | (op << 8)); cache_addb(modrm); cache_addb(imm);
}

static void dyn_mmx_mem(Bitu op, Bitu reg=decode.modrm.reg, void* mem=&mmxtmp) {
#if C_TARGETCPU == X86
	cache_addw(0x0F | (op << 8));
	cache_addb(0x05|(reg<<3));
	cache_addd((uint32_t)(mem));
#else // X86_64
	opcode((int)reg).setabsaddr(mem).Emit16((uint16_t)(0x0F | (op << 8)));
#endif
}

extern uint32_t * lookupRMEAregd[256];

#define LoadMd(off) mem_readd_inline(off)
#define LoadMq(off) ((uint64_t)((uint64_t)mem_readd_inline(off+4)<<32 | (uint64_t)mem_readd_inline(off)))
#define SaveMd(off,val)	mem_writed_inline(off,val)
#define SaveMq(off,val) {mem_writed_inline(off,val&0xffffffff);mem_writed_inline(off+4,(val>>32)&0xffffffff);}

#define CASE_0F_MMX(opcode) case(opcode):
#define GetRM
#define GetEAa
#define Fetchb() imm
#define GetEArd	uint32_t * eard=lookupRMEAregd[rm];

/* UNUSED
static void gen_mmx_op(Bitu op, Bitu rm, Bitu imm = 0, PhysPt eaa = 0) {
	switch (op)
	{
#include "../core_normal/prefix_0f_mmx.h"
	default:
		break;
	}
illegal_opcode:
	return;
}*/

static void dyn_mmx_op(Bitu op) {
	//Bitu imm = 0;
	dyn_get_modrm();

	if (decode.modrm.mod < 3) {
		dyn_fill_ea();
        //dyn_call_function_pagefault_check((void*)&gen_mmx_op, "%I%I%I%Ddr", op, decode.modrm.val, imm, DREG(EA));
		if (op >= 0x60 && op <= 0x62) dyn_mmx_load_tmp32(); /* PUNPCKLBW/WD/DQ read 4 bytes */
		else dyn_mmx_load_tmp64();
		dyn_mmx_mem(op);
	} else {
        //if ((op == 0x71) || (op == 0x72) || (op == 0x73)) decode_fetchb_imm(imm);
        //dyn_call_function_pagefault_check((void*)&gen_mmx_op, "%I%I%I", op, decode.modrm.val, imm);
		dyn_mmx_simple(op, (uint8_t)decode.modrm.val);
    }
}

// mmx SHIFT mm, imm8 template (the decoder has read and checked the modrm byte)
static void dyn_mmx_shift_imm8(uint8_t op) {
	uint8_t imm = decode_fetchb();

	dyn_mmx_simple_imm8(op, (uint8_t)decode.modrm.val, imm);
}

// 0x6E - MOVD mm, r/m32
static void dyn_mmx_movd_pqed() {
	dyn_get_modrm();

	if (decode.modrm.mod < 3) {
		// movd mm, m32 - resolve EA and load data
		dyn_fill_ea();
		// generate call to mmxtmp load
		dyn_mmx_load_tmp32();
		// mmxtmp contains loaded value - finish by loading it to mm
		dyn_mmx_mem(0x6E); // movd  mm, m32
	}
	else {
		// movd mm, r32 - r32->mmxtmp->mm
		gen_save_host((void*)&mmxtmp, &DynRegs[decode.modrm.rm], 4);
		// mmxtmp contains loaded value - finish by loading it to mm
		dyn_mmx_mem(0x6E); // movd  mm, m32
	}
}


// 0x6F - MOVQ mm, mm/m64
static void dyn_mmx_movq_pqqq() {
	dyn_get_modrm();

	if (decode.modrm.mod < 3) {
		// movq mm, m64 - resolve EA and load data
		dyn_fill_ea();
		// generate call to mmxtmp load
		dyn_mmx_load_tmp64();
		// mmxtmp contains loaded value - finish by loading it to mm
		dyn_mmx_mem(0x6F); // movq  mm, m64
	}
	else {
		// movq mm, mm
		dyn_mmx_simple(0x6F, (uint8_t)decode.modrm.val);
	}
}

// 0x7E - MOVD r/m32, mm
static void dyn_mmx_movd_edpq() {
	dyn_get_modrm();

	if (decode.modrm.mod < 3) {
		// movd m32, mm - resolve EA and load data
		dyn_fill_ea();
		// fill mmxtmp
		dyn_mmx_mem(0x7E); // movd  mm, m32
		// generate call to mmxtmp store
		dyn_mmx_store_tmp32();
	}
	else {
		// movd r32, mm - mm->mmxtmp->r32
		// fill mmxtmp
		dyn_mmx_mem(0x7E); // movd  mm, m32
		// move from mmxtmp to genreg
		gen_load_host((void*)&mmxtmp, &DynRegs[decode.modrm.rm], 4);
	}
}

// 0x7F - MOVQ mm/m64, mm
static void dyn_mmx_movq_qqpq() {
	dyn_get_modrm();

	if (decode.modrm.mod < 3) {
		// movq m64, mm - resolve EA and load data
		dyn_fill_ea();
		// fill mmxtmp
		dyn_mmx_mem(0x7F); // movq  mm, m64
		// generate call to mmxtmp store
		dyn_mmx_store_tmp64();
	}
	else {
		// movq mm, mm
		dyn_mmx_simple(0x7F, (uint8_t)decode.modrm.val);
	}
}

// 0x77 - EMMS
static void dyn_mmx_emms() {
    //gen_call_function((void*)&setFPUTagEmpty, "");
	cache_addw(0x770F);
}

/* 3DNow! (AMD K6-2): the byte after the operands, or -1 if the instruction goes on in the next page. That is
 * looked up before anything is translated, the normal core raises #UD for bytes that are no instruction */
static int dyn_3dnow_suffix(void) {
	if (decode.page.index >= 4096) return -1;
	const uint8_t modrm = mem_readb(decode.code);
	const uint8_t mod = modrm >> 6u,rm = modrm & 7u;
	unsigned int n = 1;
	if (mod != 3) {
		if (decode.big_addr) {
			if (rm == 4) {
				if (decode.page.index + 1u >= 4096) return -1;
				if (mod == 0 && (mem_readb(decode.code + 1u) & 7u) == 5) n += 4;
				n++;
			}
			else if (mod == 0 && rm == 5) n += 4;
			if (mod == 1) n++;
			else if (mod == 2) n += 4;
		}
		else {
			if (mod == 0 && rm == 6) n += 2;
			else n += mod;
		}
	}
	if (decode.page.index + n >= 4096) return -1;
	return mem_readb(decode.code + n);
}

static uint64_t mmx3dnow_dest;

static void dyn_3dnow_call(const uint32_t suffix) {
	AMD3DNow((uint8_t)suffix,mmx3dnow_dest,mmxtmp.q);
}

// 0F 0F - 3DNow! mm, mm/m64
static void dyn_mmx_3dnow(void) {
	dyn_get_modrm();

	if (decode.modrm.mod < 3) {
		dyn_fill_ea();
		dyn_mmx_load_tmp64();
	}
	else {
		dyn_mmx_mem(0x7F,decode.modrm.rm); // movq mmxtmp, mm
	}
	const uint8_t suffix = decode_fetchb();
	dyn_mmx_mem(0x7F,decode.modrm.reg,&mmx3dnow_dest);
	gen_call_function((void*)&dyn_3dnow_call,"%Id",(uint32_t)suffix);
	dyn_mmx_mem(0x6F,decode.modrm.reg,&mmx3dnow_dest);
}

#if C_TARGETCPU == X86_64
/* The MMX instructions that came with SSE (Pentium III), without a prefix: every x86-64 host has them. Is this one
 * (0F op) translated by dyn_mmx_sse? Not PINSRW from memory, forms that are #UD, and a ModR/M byte in the next page. */
static bool dyn_mmx_sse_translated(Bitu op) {
	if (CPU_ArchitectureType < CPU_ARCHTYPE_PENTIUMIII || decode.page.index >= 4096) return false;
	const bool reg_form = mem_readb(decode.code) >= 0xc0;
	switch (op) {
		case 0x70: case 0xda: case 0xde: case 0xe0: case 0xe3: case 0xe4: case 0xea: case 0xee: case 0xf6:
			return true;
		case 0xc4: case 0xc5: case 0xd7:
			return reg_form;
		case 0xe7:
			return !reg_form;
		default:
			return false;
	}
}

static void dyn_mmx_sse(Bitu op) {
	const uint16_t host_op = (uint16_t)(0x0F | (op << 8));
	uint8_t imm;
	DynReg * dst;
	switch (op) {
		case 0x70:	/* PSHUFW mm, mm/m64, imm8 */
			dyn_get_modrm();
			if (decode.modrm.mod < 3) {
				dyn_fill_ea();
				dyn_mmx_load_tmp64();
				imm = decode_fetchb();
				opcode((int)decode.modrm.reg).setimm(imm,1).setabsaddr(&mmxtmp).Emit16(host_op);
			}
			else dyn_mmx_shift_imm8((uint8_t)op);
			break;
		case 0xc4:	/* PINSRW mm, r32, imm8 */
			dyn_get_modrm();
			imm = decode_fetchb();
			opcode((int)decode.modrm.reg).setimm(imm,1).setrm(FindDynReg(&DynRegs[decode.modrm.rm])->index).Emit16(host_op);
			break;
		case 0xc5:	/* PEXTRW r32, mm, imm8 */
			dyn_get_modrm();
			imm = decode_fetchb();
			dst = &DynRegs[decode.modrm.reg];
			opcode(FindDynReg(dst,true)->index).setimm(imm,1).setrm((int)decode.modrm.rm).Emit16(host_op);
			dst->flags |= DYNFLG_CHANGED;
			break;
		case 0xd7:	/* PMOVMSKB r32, mm */
			dyn_get_modrm();
			dst = &DynRegs[decode.modrm.reg];
			opcode(FindDynReg(dst,true)->index).setrm((int)decode.modrm.rm).Emit16(host_op);
			dst->flags |= DYNFLG_CHANGED;
			break;
		case 0xe7:	/* MOVNTQ m64, mm: as MOVQ */
			dyn_mmx_movq_qqpq();
			break;
		default:
			dyn_mmx_op(op);
			break;
	}
}
#endif
