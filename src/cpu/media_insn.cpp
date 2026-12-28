/*
 *  Copyright (C) 2026  The DOSBox-X Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

/* MMX, 3DNow! and SSE instructions for the translated code of the dynamic cores, one at a time
 * (media_insn.h). In a file of its own, because prefix_0f_mmx.h is a lot of work for the compiler. */

#include "dosbox.h"

#include "regs.h"
#include "cpu.h"
#include "logging.h"
#include "lazyflags.h"
#include "paging.h"
#include "fpu.h"
#include "mmx.h"
#include "media_insn.h"

#if C_FPU

#define CPU_CORE CPU_ARCHTYPE_386
#define SegBase(c)	SegPhys(c)

#define SEGLIMIT_NO_CORE_STRUCT
#include "core_normal/seglimit.h"

#include "instructions.h"

#define SUPPORT_SSE_ONLY
#include "core_normal/support.h"
#include "modrm.h"

/* The names that prefix_0f_mmx.h uses. It has variables of its own with short names (imm, ea, op), so
 * those of this file are called insn_*. */
#undef GetRM
#undef GetEAa
#undef EXCEPTION
#undef RUNEXCEPTION
#define GetRM			const uint8_t rm=insn_modrm
#define GetEAa			const PhysPt eaa=insn_ea; (void)eaa
#define LoadMb(off)		(Core_SegLimitCheck(insn_seg,off,1u),mem_readb_inline(off))
#define LoadMw(off)		(Core_SegLimitCheck(insn_seg,off,2u),mem_readw_inline(off))
#define LoadMd(off)		(Core_SegLimitCheck(insn_seg,off,4u),mem_readd_inline(off))
#define LoadMq(off)		(Core_SegLimitCheck(insn_seg,off,8u),mem_readq_inline(off))
#define SaveMb(off,val)	(Core_SegLimitCheck(insn_seg,off,1u,true),mem_writeb_inline(off,val))
#define SaveMw(off,val)	(Core_SegLimitCheck(insn_seg,off,2u,true),mem_writew_inline(off,val))
#define SaveMd(off,val)	(Core_SegLimitCheck(insn_seg,off,4u,true),mem_writed_inline(off,val))
#define SaveMq(off,val)	(Core_SegLimitCheck(insn_seg,off,8u,true),mem_writeq_inline(off,(uint64_t)(val)))
#define SSE_LoadMq		LoadMq
#define SSE_SaveMq		SaveMq
#define Fetchb()			insn_imm
#define CASE_0F_MMX(x)	case x:
#define EXCEPTION(n)		return CPU_PrepareException(n,0)
#define RUNEXCEPTION()	return true
#define MEDIA_ADDRESS		PhysPt
#define MEDIA_OPCODE3()	insn_op
#define MEDIA_IMMEDIATE()	insn_imm
#define MEDIA_SIZE()		((insn & (1u << 28u)) ? 4u : 2u)
/* MASKMOVQ and MASKMOVDQU, which the decoders leave to the normal core */
#define BaseDS			SegBase(ds)
#define TEST_PREFIX_ADDR	1

static const uint32_t AddrMaskTable[2]={0x0000ffffu,0xffffffffu};

static bool MediaInsnRun(const uint32_t insn,const PhysPt insn_ea) {
	const uint8_t insn_op=(uint8_t)insn;
	const uint8_t insn_modrm=(uint8_t)(insn >> 8u);
	const uint8_t insn_imm=(uint8_t)(insn >> 16u);
	const unsigned int insn_map=(insn >> 24u) & 3u;
	const uint8_t last_prefix=(uint8_t)((insn >> 26u) & 3u);
	const uint8_t insn_seg=(insn >> 29u) == 7u ? (uint8_t)CORE_EA_NONE : (uint8_t)(insn >> 29u);

	switch (insn_map == MEDIA_MAP_0F ? insn_op : insn_map == MEDIA_MAP_0F38 ? 0x38u : 0x3Au) {
		#include "core_normal/prefix_0f_mmx.h"
		default:
		illegal_opcode:
			return CPU_PrepareException(EXCEPTION_UD,0);
	}
	return false;
}

bool CPU_MediaInsn(uint32_t insn,PhysPt ea) {
	try {
		return MediaInsnRun(insn,ea);
	}
	catch (const CoreSegLimitFault &f) {
		return CPU_PrepareException(f.vector,0);
	}
}

#endif
