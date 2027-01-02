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

#ifndef DOSBOX_REGS_H
#define DOSBOX_REGS_H

#include "mem.h"

#define FLAG_CF		0x00000001U
#define FLAG_PF		0x00000004U
#define FLAG_AF		0x00000010U
#define FLAG_ZF		0x00000040U
#define FLAG_SF		0x00000080U
#define FLAG_OF		0x00000800U

#define FLAG_TF		0x00000100U
#define FLAG_IF		0x00000200U
#define FLAG_DF		0x00000400U

#define FLAG_IOPL	0x00003000U
#define FLAG_NT		0x00004000U
#define FLAG_RF		0x00010000U
#define FLAG_VM		0x00020000U
#define FLAG_AC		0x00040000U
#define FLAG_VIF	0x00080000U
#define FLAG_VIP	0x00100000U
#define FLAG_ID		0x00200000U

#define FMASK_TEST		(FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF | FLAG_OF)
#define FMASK_NORMAL	(FMASK_TEST | FLAG_DF | FLAG_TF | FLAG_IF )	
#define FMASK_ALL		(FMASK_NORMAL | FLAG_IOPL | FLAG_NT)

#define SETFLAGBIT(TYPE,TEST) if (TEST) reg_flags|=FLAG_ ## TYPE; else reg_flags&=~FLAG_ ## TYPE

#define GETFLAG(TYPE) (reg_flags & FLAG_ ## TYPE)
#define GETFLAGBOOL(TYPE) ((reg_flags & FLAG_ ## TYPE) ? true : false )

#define GETFLAG_IOPL ((reg_flags & FLAG_IOPL) >> 12)

struct Segment {
	uint16_t val;
	PhysPt phys;							/* The physical address start in emulated machine */
	PhysPt limit;
};

enum SegNames { es=0,cs,ss,ds,fs,gs};

struct Segments {
	Bitu val[8];
	PhysPt phys[8];
	PhysPt limit[8];
	bool expanddown[8];
	/* The access rights in the hidden part of each segment register, as the CPU keeps them: the
	 * descriptor's type (bits 0-3), S (4), DPL (5-6), P (7), AVL (12), L (13), D/B (14) and G (15),
	 * as VMX and KVM give them, and SEG_AR_UNUSABLE for a null selector in protected mode. A
	 * protected mode load takes them from the descriptor (with the accessed bit set), a virtual
	 * 8086 mode load sets SEG_AR_V86, and a real mode load leaves them as they are, as the CPU
	 * does. */
	uint32_t ar[8];
};

#define SEG_AR_UNUSABLE		(1u << 16u)
#define SEG_AR_DB		(1u << 14u)	/* D/B: an expand-down data segment ends at FFFFFFFFh, else FFFFh */
#define SEG_AR_REAL_CODE	0x9Bu	/* after a reset: present, DPL 0, execute/read, accessed */
#define SEG_AR_REAL_DATA	0x93u	/* after a reset: present, DPL 0, read/write, accessed */
#define SEG_AR_V86		0xF3u	/* virtual 8086 mode: present, DPL 3, read/write, accessed */

union GenReg32 {
	uint32_t dword[1];
	uint16_t word[2];
	uint8_t byte[4];
};

#ifdef WORDS_BIGENDIAN

#define DW_INDEX 0
#define W_INDEX 1
#define BH_INDEX 2
#define BL_INDEX 3

#else

#define DW_INDEX 0
#define W_INDEX 0
#define BH_INDEX 1
#define BL_INDEX 0

#endif

struct CPU_Regs {
	GenReg32 regs[8],ip;
	Bitu flags;
};

extern Segments Segs;
extern CPU_Regs cpu_regs;

/* Which accesses through each segment register may skip the slow limit check of the dynamic core
 * (bit 0 reads, bit 1 writes): an expand-up data segment, writable for bit 1, or a readable code
 * segment for bit 0. Everything else (expand-down, null, execute-only or read-only) goes through
 * the slow check, which also does the protected mode type checks. Bit 2 (with bit 0 or 1): base 0
 * and limit FFFFFFFFh, a flat segment whose limit only an access wrapping past 4 GB can exceed.
 * Bits 3 and 4: bit 2 with bit 0 (reads), with bit 1 (writes), for a single bit test.
 * Kept outside Segments, which save states store as it is; CPU_SetSegAR() and
 * CPU_SegUpdateFast() keep it current: call CPU_SegUpdateFast() after changing Segs.phys or
 * Segs.limit too. */
extern uint8_t Segs_fast[8];

#define SEGS_FAST_FLAT 4u
#define SEGS_FAST_FLAT_READ_BIT 3u
#define SEGS_FAST_FLAT_WRITE_BIT 4u

/* The limit check of the dynamic cores as one subtraction and one unsigned comparison, which also covers
 * expand-down data segments (the data segment of Win32 programs in Windows 95): an access of size
 * bytes at a linear address is allowed if (address - base) + size - 1 <= limit without a carry from
 * the addition. Expand-up: base and limit of the segment. Expand-down, where the offsets limit + 1
 * to FFFFFFFFh (or FFFFh) are valid: the base is moved up by limit + 1, so that the offsets below
 * wrap around to values past the end. access is as bits 0 and 1 of Segs_fast; with the bit clear,
 * or if the comparison fails, the slow check decides. Set together with Segs_fast. */
struct SegCheck {
	uint32_t base;
	uint32_t limit;
	uint32_t access;
};
extern SegCheck Segs_check[8];

static INLINE void CPU_SegUpdateFast(unsigned int s) {
	const uint32_t a = Segs.ar[s];
	uint8_t f = 0;
	if (!Segs.expanddown[s] && !(a & SEG_AR_UNUSABLE) && (a & 0x10u)) {
		if (!(a & 0x08u)) f = (a & 0x02u) ? 3u : 1u;	/* data: read, write if W */
		else if (a & 0x02u) f = 1u;			/* code: read if R */
		if (Segs.phys[s] == 0 && Segs.limit[s] == 0xFFFFFFFFu) f |= SEGS_FAST_FLAT | (uint8_t)(f << SEGS_FAST_FLAT_READ_BIT);
	}
	Segs_fast[s] = f;

	SegCheck &c = Segs_check[s];
	c.base = (uint32_t)Segs.phys[s];
	c.limit = (uint32_t)Segs.limit[s];
	c.access = f & 3u;
	if (Segs.expanddown[s] && (a & 0x18u) == 0x10u && !(a & SEG_AR_UNUSABLE)) {
		const uint32_t top = (a & SEG_AR_DB) ? 0xFFFFFFFFu : 0xFFFFu;
		if (c.limit != 0 && c.limit < top) { /* limit 0: the slow check lets offset 0 through */
			c.base += c.limit + 1u;
			c.limit = top - c.limit - 1u;
			c.access = (a & 0x02u) ? 3u : 1u;
		}
	}
}

static INLINE void CPU_SegUpdateFastAll(void) {
	for (unsigned int s=0;s < 8;s++) CPU_SegUpdateFast(s);
}

/* set the access rights of a segment register (after its expand-down flag) */
static INLINE void CPU_SetSegAR(unsigned int s,uint32_t ar) {
	Segs.ar[s] = ar;
	CPU_SegUpdateFast(s);
}

/* the last offset of an expand-down segment: FFFFFFFFh with the B bit set, else FFFFh (the 286 has
 * no B bit) */
static INLINE uint64_t CPU_SegExpandDownTop(unsigned int s) {
	return (Segs.ar[s] & SEG_AR_DB) ? 0xFFFFFFFFull : 0xFFFFull;
}

/* the protected mode type checks of a data access through segment register s: no writes through
 * a code segment or a read-only data segment, no reads through an execute-only code segment (null
 * selectors fault through their limit). Not in real or virtual 8086 mode. */
static INLINE bool CPU_SegTypeFaults(unsigned int s,bool write) {
	const uint32_t a = Segs.ar[s];
	if (!(a & 0x10u) || (a & SEG_AR_UNUSABLE)) return false;
	if (write) return (a & 0x08u) || !(a & 0x02u);
	return (a & 0x0Au) == 0x08u;
}

static INLINE PhysPt SegLimit(SegNames index) {
	return Segs.limit[index];
}

static INLINE PhysPt SegPhys(SegNames index) {
	return Segs.phys[index];
}

static INLINE uint16_t SegValue(SegNames index) {
	return (uint16_t)Segs.val[index];
}
	
static INLINE RealPt RealMakeSeg(SegNames index,uint16_t off) {
	return RealMake(SegValue(index),off);	
}


static INLINE void SegSet16(Bitu index,uint16_t val) {
	Segs.val[index]=(Bitu)val;
	Segs.phys[index]=(PhysPt)((unsigned int)val << 4U);
	CPU_SegUpdateFast((unsigned int)index);
	/* real mode does not update limit */
}

enum {
	REGI_AX, REGI_CX, REGI_DX, REGI_BX,
	REGI_SP, REGI_BP, REGI_SI, REGI_DI
};

enum {
	REGI_AL, REGI_CL, REGI_DL, REGI_BL,
	REGI_AH, REGI_CH, REGI_DH, REGI_BH
};


//macros to convert a 3-bit register index to the correct register
#define reg_8l(reg) (cpu_regs.regs[(reg)].byte[BL_INDEX])
#define reg_8h(reg) (cpu_regs.regs[(reg)].byte[BH_INDEX])
#define reg_8(reg) ((reg & 4) ? reg_8h((reg) & 3) : reg_8l((reg) & 3))
#define reg_16(reg) (cpu_regs.regs[(reg)].word[W_INDEX])
#define reg_32(reg) (cpu_regs.regs[(reg)].dword[DW_INDEX])

#define reg_al cpu_regs.regs[REGI_AX].byte[BL_INDEX]
#define reg_ah cpu_regs.regs[REGI_AX].byte[BH_INDEX]
#define reg_ax cpu_regs.regs[REGI_AX].word[W_INDEX]
#define reg_eax cpu_regs.regs[REGI_AX].dword[DW_INDEX]

#define reg_bl cpu_regs.regs[REGI_BX].byte[BL_INDEX]
#define reg_bh cpu_regs.regs[REGI_BX].byte[BH_INDEX]
#define reg_bx cpu_regs.regs[REGI_BX].word[W_INDEX]
#define reg_ebx cpu_regs.regs[REGI_BX].dword[DW_INDEX]

#define reg_cl cpu_regs.regs[REGI_CX].byte[BL_INDEX]
#define reg_ch cpu_regs.regs[REGI_CX].byte[BH_INDEX]
#define reg_cx cpu_regs.regs[REGI_CX].word[W_INDEX]
#define reg_ecx cpu_regs.regs[REGI_CX].dword[DW_INDEX]

#define reg_dl cpu_regs.regs[REGI_DX].byte[BL_INDEX]
#define reg_dh cpu_regs.regs[REGI_DX].byte[BH_INDEX]
#define reg_dx cpu_regs.regs[REGI_DX].word[W_INDEX]
#define reg_edx cpu_regs.regs[REGI_DX].dword[DW_INDEX]

#define reg_si cpu_regs.regs[REGI_SI].word[W_INDEX]
#define reg_esi cpu_regs.regs[REGI_SI].dword[DW_INDEX]

#define reg_di cpu_regs.regs[REGI_DI].word[W_INDEX]
#define reg_edi cpu_regs.regs[REGI_DI].dword[DW_INDEX]

#define reg_sp cpu_regs.regs[REGI_SP].word[W_INDEX]
#define reg_esp cpu_regs.regs[REGI_SP].dword[DW_INDEX]

#define reg_bp cpu_regs.regs[REGI_BP].word[W_INDEX]
#define reg_ebp cpu_regs.regs[REGI_BP].dword[DW_INDEX]

#define reg_ip cpu_regs.ip.word[W_INDEX]
#define reg_eip cpu_regs.ip.dword[DW_INDEX]

#define reg_flags cpu_regs.flags

#endif
