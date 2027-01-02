/*
 *  Copyright (C) 2026  The DOSBox-X Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#ifndef DOSBOX_MEDIA_INSN_H
#define DOSBOX_MEDIA_INSN_H

#include "mem.h"
#include "cpu.h"

/* An MMX, 3DNow! or SSE instruction that a dynamic core has decoded, in 32 bits:
 * 0-7 opcode, 8-15 ModR/M, 16-23 immediate (or the 3DNow! suffix), 24-25 opcode map, 26-27 prefix (MP_*),
 * 28 32-bit operand size, 29-31 segment register of the memory operand
 * (SegNames, 7: no limit check) */
#define MEDIA_MAP_0F		0u
#define MEDIA_MAP_0F38		1u
#define MEDIA_MAP_0F3A		2u

static inline uint32_t MediaInsn(const uint8_t op,const uint8_t modrm,const uint8_t imm,const unsigned int map,const unsigned int prefix,const bool big,const unsigned int seg) {
	return (uint32_t)op | ((uint32_t)modrm << 8u) | ((uint32_t)imm << 16u) | ((uint32_t)map << 24u) |
		((uint32_t)prefix << 26u) | (big ? 1u << 28u : 0u) | ((uint32_t)(seg & 7u) << 29u);
}

/* What a decoder has to know. first: the opcode after 0F, op: the same or the one after 0F 38 and 0F 3A */
struct MediaDecoded {
	uint8_t first = 0,op = 0;
	unsigned int map = MEDIA_MAP_0F,prefix = MP_NONE;

	bool HasModRM(void) const { return first != 0x77 && first != 0x0E; }	// EMMS, FEMMS
	// a byte after the operands
	bool HasImm8(void) const {
		return (first >= 0x70 && first <= 0x73) || first == 0xC2 || (first >= 0xC4 && first <= 0xC6) || first == 0x0F || first == 0x3A;
	}
	// with a memory operand: is it a store?
	bool IsStore(void) const {
		if (map == MEDIA_MAP_0F38) return false;
		if (map == MEDIA_MAP_0F3A) return op >= 0x14 && op <= 0x17;	// PEXTRx, EXTRACTPS
		switch (op) {
			case 0x11:case 0x13:case 0x17:case 0x29:case 0x2B:case 0x7F:
			case 0xAE:case 0xC3:case 0xD6:case 0xE7:
				return true;
			case 0x7E:		// F3: MOVQ to a register
				return prefix != MP_F3 || !CPU_HasSSE2();
			default:
				return false;
		}
	}
	// COMISS, UCOMISS, POPCNT, PTEST and PCMPxSTRx fill the flags and change some or all of them
	bool ChangesFlags(void) const {
		return first == 0x2E || first == 0x2F || first == 0xB8 || (first == 0x38 && op == 0x17) ||
			(first == 0x3A && op >= 0x60 && op <= 0x63);
	}
	// may it read or write a general register, other than for the address? reg_form: no memory operand
	bool UsesGeneralRegs(const bool reg_form) const {
		if (map == MEDIA_MAP_0F38) return op == 0xF0 || op == 0xF1;
		if (map == MEDIA_MAP_0F3A) return (op >= 0x60 && op <= 0x63) || (reg_form && ((op >= 0x14 && op <= 0x17) || op == 0x20 || op == 0x22));
		switch (op) {
			case 0x2C:case 0x2D:case 0x50:case 0xB8:case 0xC3:case 0xC5:case 0xD7:
				return true;
			case 0x2A:case 0x6E:case 0x7E:case 0xC4:
				return reg_form;
			default:
				return false;
		}
	}
	/* does it use the MMX registers? MEDIA_MMX_UNLESS_SSE2: the CPU ignores the prefix if SSE2 is missing
	 * or not enabled (CPU_SSE2), and the instruction is the MMX one then */
	enum MMXUse { MEDIA_MMX_NO, MEDIA_MMX_YES, MEDIA_MMX_UNLESS_SSE2 };
	MMXUse UsesMMX(void) const {
		if (first == 0x2A || first == 0x2C || first == 0x2D) return (prefix == MP_NONE || prefix == MP_66) ? MEDIA_MMX_YES : MEDIA_MMX_NO;
		if (first == 0x0E || first == 0x0F || first == 0x77 || first == 0xD6) return MEDIA_MMX_YES;
		if (first == 0x38 || first == 0x3A) return prefix == MP_NONE ? MEDIA_MMX_YES : MEDIA_MMX_NO;
		if (first < 0x60 || first == 0xAE || first == 0xB8 || first == 0xC2 || first == 0xC3 || first == 0xC6) return MEDIA_MMX_NO;
		return prefix == MP_NONE ? MEDIA_MMX_YES : MEDIA_MMX_UNLESS_SSE2;
	}
};

/* Runs it, with the code of the normal core (core_normal/prefix_0f_mmx.h). ea: linear address of the memory
 * operand. True if it raised an exception, which is then in cpu.exception: nothing was changed. A page
 * fault is raised as by every memory access in C++ code. */
bool CPU_MediaInsn(uint32_t insn,PhysPt ea);

#endif
