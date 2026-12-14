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

#ifndef DOSBOX_SSE_FP_H
#define DOSBOX_SSE_FP_H

#include <stdint.h>

/* SSE single precision arithmetic as a Pentium III does it, in software: the MXCSR rounding
 * control, FTZ, the six exception flags, the default NaN and NaN propagation, tininess detected
 * after rounding, and the rules for unmasked exceptions (nothing is written, #XM). The results do
 * not depend on the host FPU. Checked against a real Pentium III (family 6 model 8) with SSE.EXE
 * from DOSLIB (testing/cpu/ins).
 *
 * Every function returns true if an unmasked exception occurred: the destination has not been
 * changed, the MXCSR flags are set, and the caller raises #XM (or #UD if CR4.OSXMMEXCPT is clear). */

enum {
	SSEFP_ADD = 0,
	SSEFP_SUB,
	SSEFP_MUL,
	SSEFP_DIV,
	SSEFP_MIN,
	SSEFP_MAX,
	SSEFP_SQRT,
	SSEFP_CMP,
	SSEFP_RCP,
	SSEFP_RSQRT
};

/* d[i] = d[i] op s[i] for i < lanes (1 for the SS forms, 4 for the PS forms), imm = CMP predicate */
bool SSEFP_Arith(unsigned op,uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm);

/* COMISS (quiet = false) and UCOMISS (quiet = true): *zpc gets ZF, PF and CF in their EFLAGS positions */
bool SSEFP_Comiss(uint32_t a,uint32_t b,bool quiet,uint32_t *zpc);

/* int32 to float (CVTPI2PS, CVTSI2SS) */
bool SSEFP_FromInt(uint32_t *d,const uint32_t *s,unsigned lanes);

/* float to int32 (CVTPS2PI, CVTSS2SI, trunc: CVTTPS2PI, CVTTSS2SI) */
bool SSEFP_ToInt(uint32_t *d,const uint32_t *s,unsigned lanes,bool trunc);

#endif
