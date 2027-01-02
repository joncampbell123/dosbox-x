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

/* SSE and SSE2 floating point arithmetic as a Pentium III does it, in software: the MXCSR rounding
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

/* d[i] = d[i] op s[i] for i < lanes (1 for the SS and SD forms, 2 for PD, 4 for PS), imm = CMP predicate.
 * uint32_t: the bits of a float, uint64_t: the bits of a double */
bool SSEFP_Arith(unsigned op,uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm);
bool SSEFP_Arith(unsigned op,uint64_t *d,const uint64_t *s,unsigned lanes,unsigned imm);

/* COMISS, COMISD (quiet = false) and UCOMISS, UCOMISD (quiet = true): *zpc gets ZF, PF and CF in their
 * EFLAGS positions */
bool SSEFP_Comis(uint32_t a,uint32_t b,bool quiet,uint32_t *zpc);
bool SSEFP_Comis(uint64_t a,uint64_t b,bool quiet,uint32_t *zpc);

/* int32 to float (CVTPI2PS, CVTSI2SS, CVTDQ2PS) and to double (CVTPI2PD, CVTSI2SD, CVTDQ2PD: always exact) */
bool SSEFP_FromInt(uint32_t *d,const uint32_t *s,unsigned lanes);
bool SSEFP_FromInt(uint64_t *d,const uint32_t *s,unsigned lanes);

/* float or double to int32 (CVTPS2PI, CVTSS2SI, CVTPS2DQ, CVTPD2PI, CVTSD2SI, CVTPD2DQ, trunc: the CVTT forms) */
bool SSEFP_ToInt(uint32_t *d,const uint32_t *s,unsigned lanes,bool trunc);
bool SSEFP_ToInt(uint32_t *d,const uint64_t *s,unsigned lanes,bool trunc);

/* the same with one int64, in 64-bit mode */
bool SSEFP_FromInt64(uint32_t *d,uint64_t s);
bool SSEFP_FromInt64(uint64_t *d,uint64_t s);
bool SSEFP_ToInt64(uint64_t &d,uint32_t s,bool trunc);
bool SSEFP_ToInt64(uint64_t &d,uint64_t s,bool trunc);

/* float to double (CVTPS2PD, CVTSS2SD) and double to float (CVTPD2PS, CVTSD2SS), lanes <= 2 */
bool SSEFP_Convert(uint64_t *d,const uint32_t *s,unsigned lanes);
bool SSEFP_Convert(uint32_t *d,const uint64_t *s,unsigned lanes);

/* SSE3: HADDPS, HADDPD, HSUBPS, HSUBPD (sub) and ADDSUBPS, ADDSUBPD */
bool SSEFP_Horizontal(uint32_t *d,const uint32_t *s,bool sub);
bool SSEFP_Horizontal(uint64_t *d,const uint64_t *s,bool sub);
bool SSEFP_AddSub(uint32_t *d,const uint32_t *s);
bool SSEFP_AddSub(uint64_t *d,const uint64_t *s);

/* SSE4.1: ROUNDPS, ROUNDSS, ROUNDPD, ROUNDSD and DPPS, DPPD with their immediate byte */
bool SSEFP_Round(uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm);
bool SSEFP_Round(uint64_t *d,const uint64_t *s,unsigned lanes,unsigned imm);
bool SSEFP_Dot(uint32_t *d,const uint32_t *s,unsigned lanes,unsigned imm);
bool SSEFP_Dot(uint64_t *d,const uint64_t *s,unsigned lanes,unsigned imm);

#endif
