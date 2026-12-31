/*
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


#ifndef DOSBOX_SSE4_H
#define DOSBOX_SSE4_H

#include <stdint.h>
#include "fpu.h"

/* SSSE3, SSE4.1 and SSE4.2: the instructions with the opcodes 0F 38 and 0F 3A, in software. The cores
 * fetch the operands, see core_normal/prefix_0f_sse4.h. */

enum SSE4_Kind : uint8_t {
	SSE4_NONE = 0,			/* no such instruction */
	SSE4_MMX,			/* MMX registers, the operand can be 8 bytes in memory */
	SSE4_XMM,			/* XMM registers. SSE4_Operand::size bytes in memory, 16 have to be aligned */
	SSE4_UNALIGNED,			/* the same, but they do not have to be: the string instructions */
	SSE4_LOAD,			/* only from memory: MOVNTDQA */
	SSE4_FROM,			/* from a general register, or 'size' bytes in memory: PINSRB, ... */
	SSE4_TO,			/* to a general register (at least 32 bits), or 'size' bytes in memory: PEXTRB, ... */
	SSE4_CRC			/* only general registers: CRC32 */
};

struct SSE4_Operand {
	uint8_t		map,op;		/* 38h or 3Ah, and the byte after it */
	uint8_t		imm;
	bool		wide;		/* REX.W */
	bool		has_flags,has_ecx;	/* the results that there are */
	uint8_t		size;		/* of the operand in memory */
	XMM_Reg		d,s;		/* the lower half for MMX registers */
	uint64_t	value;		/* SSE4_FROM, SSE4_TO */
	uint64_t	rax,rdx;	/* PCMPESTRI and PCMPESTRM: the lengths, as signed 64-bit numbers */
	uint32_t	ecx,flags;
};

/* which kind it is, and its size. os: operand size, prefix: MP_NONE, MP_66, MP_F2 or MP_F3 */
SSE4_Kind SSE4_Decode(SSE4_Operand &o,uint8_t prefix,unsigned os);

/* d = d op s. true: an unmasked SIMD exception, nothing has changed except the MXCSR */
bool SSE4_Execute(SSE4_Operand &o,SSE4_Kind kind);

uint32_t SSE4_CRC32(uint32_t crc,uint64_t v,unsigned bytes);
/* POPCNT also sets ZF for 0 and clears the other arithmetic flags, that is up to the caller */
uint32_t SSE4_PopCount(uint64_t v);

#endif
