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

/* Runs it, with the code of the normal core (core_normal/prefix_0f_mmx.h). ea: linear address of the memory
 * operand. True if it raised an exception, which is then in cpu.exception: nothing was changed. A page
 * fault is raised as by every memory access in C++ code. */
bool CPU_MediaInsn(uint32_t insn,PhysPt ea);

#endif
