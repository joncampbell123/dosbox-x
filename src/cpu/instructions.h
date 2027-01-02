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

/* Jumps */

extern bool enable_fpu;

#ifndef DOSBOX_INSTRUCTIONS_P5_FLAG_HELPERS
#define DOSBOX_INSTRUCTIONS_P5_FLAG_HELPERS
/* Set all six arithmetic flags as an 8- or 16-bit ADD or SUB of a and b would. */
static inline void P5_ArithFlags(uint32_t a,uint32_t b,bool sub,unsigned int bits) {
	const uint32_t m = (1u << bits) - 1u, msb = 1u << (bits - 1u);
	a &= m; b &= m;
	const uint32_t res = (sub ? (a - b) : (a + b)) & m;
	SETFLAGBIT(CF,sub ? (a < b) : (res < a));
	SETFLAGBIT(OF,((sub ? ((a ^ b) & (a ^ res)) : (~(a ^ b) & (a ^ res))) & msb) != 0);
	SETFLAGBIT(ZF,res == 0);
	SETFLAGBIT(SF,(res & msb) != 0);
	SETFLAGBIT(AF,((a ^ b ^ res) & 0x10u) != 0);
	SETFLAGBIT(PF,parity_lookup[res & 0xffu] != 0);
}

/* BT/BTS/BTR/BTC: CF is the tested bit. OF is undefined: a Pentium sets it to bit idx-1 XOR
 * bit idx-2 of the operand (modulo the operand size; the OF of a ROR by idx), checked on a real
 * Pentium MMX; a real 486DX2 does the same (CPU_UndefFlagsP5). Other CPUs keep OF. Call after
 * FillFlags(). */
static inline void BT_Flags(uint32_t value,uint32_t mask,unsigned int bits) {
	SETFLAGBIT(CF,(value & mask) != 0);
	if (CPU_UndefFlagsP5()) {
		unsigned int idx = 0;
		while (!((mask >> idx) & 1u)) idx++;
		const unsigned int b1 = (idx + bits - 1u) % bits, b2 = (idx + bits - 2u) % bits;
		SETFLAGBIT(OF,((value >> b1) ^ (value >> b2)) & 1u);
	}
}
#endif

/* An instruction that writes memory must not change the lazy flags (lflags) before the write:
 * if the write raises a guest page fault, the instruction is restarted later and the flags of
 * the instruction before it must still be pending. ADC/SBB (carry input) and INC/DEC (CF kept)
 * read those flags, so they compute into locals and update lflags after the save. */

/* All Byte general instructions */
#define ADDB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b+lf_var2b;					\
	save(op1,lf_resb);								\
	lflags.type=t_ADDb;

#define ADCB(op1,op2,load,save)								\
{	const uint8_t fl_cf=get_CF()!=0;						\
	const uint8_t fl_v1=load(op1),fl_v2=op2;					\
	const uint8_t fl_r=(uint8_t)((unsigned int)fl_v1+(unsigned int)fl_v2+(unsigned int)fl_cf);	\
	save(op1,fl_r);									\
	lflags.oldcf=fl_cf;lf_var1b=fl_v1;lf_var2b=fl_v2;lf_resb=fl_r;	\
	lflags.type=t_ADCb;								\
}

#define SBBB(op1,op2,load,save)								\
{	const uint8_t fl_cf=get_CF()!=0;						\
	const uint8_t fl_v1=load(op1),fl_v2=op2;					\
	const uint8_t fl_r=(uint8_t)((unsigned int)fl_v1-((unsigned int)fl_v2+(unsigned int)fl_cf));	\
	save(op1,fl_r);									\
	lflags.oldcf=fl_cf;lf_var1b=fl_v1;lf_var2b=fl_v2;lf_resb=fl_r;	\
	lflags.type=t_SBBb;								\
}

#define SUBB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b-lf_var2b;					\
	save(op1,lf_resb);								\
	lflags.type=t_SUBb;

#define ORB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b | lf_var2b;				\
	save(op1,lf_resb);								\
	lflags.type=t_ORb;

#define XORB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b ^ lf_var2b;				\
	save(op1,lf_resb);								\
	lflags.type=t_XORb;

#define ANDB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b & lf_var2b;				\
	save(op1,lf_resb);								\
	lflags.type=t_ANDb;

#define CMPB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b-lf_var2b;					\
	lflags.type=t_CMPb;

#define TESTB(op1,op2,load,save)							\
	lf_var1b=load(op1);lf_var2b=op2;					\
	lf_resb=lf_var1b & lf_var2b;				\
	lflags.type=t_TESTb;

/* All Word General instructions */

#define ADDW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w+lf_var2w;					\
	save(op1,lf_resw);								\
	lflags.type=t_ADDw;

#define ADCW(op1,op2,load,save)								\
{	const uint8_t fl_cf=get_CF()!=0;						\
	const uint16_t fl_v1=load(op1),fl_v2=op2;					\
	const uint16_t fl_r=(uint16_t)((unsigned int)fl_v1+(unsigned int)fl_v2+(unsigned int)fl_cf);	\
	save(op1,fl_r);									\
	lflags.oldcf=fl_cf;lf_var1w=fl_v1;lf_var2w=fl_v2;lf_resw=fl_r;	\
	lflags.type=t_ADCw;								\
}

#define SBBW(op1,op2,load,save)								\
{	const uint8_t fl_cf=get_CF()!=0;						\
	const uint16_t fl_v1=load(op1),fl_v2=op2;					\
	const uint16_t fl_r=(uint16_t)((unsigned int)fl_v1-((unsigned int)fl_v2+(unsigned int)fl_cf));	\
	save(op1,fl_r);									\
	lflags.oldcf=fl_cf;lf_var1w=fl_v1;lf_var2w=fl_v2;lf_resw=fl_r;	\
	lflags.type=t_SBBw;								\
}

#define SUBW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w-lf_var2w;					\
	save(op1,lf_resw);								\
	lflags.type=t_SUBw;

#define ORW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w | lf_var2w;				\
	save(op1,lf_resw);								\
	lflags.type=t_ORw;

#define XORW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w ^ lf_var2w;				\
	save(op1,lf_resw);								\
	lflags.type=t_XORw;

#define ANDW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w & lf_var2w;				\
	save(op1,lf_resw);								\
	lflags.type=t_ANDw;

#define CMPW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w-lf_var2w;					\
	lflags.type=t_CMPw;

#define TESTW(op1,op2,load,save)							\
	lf_var1w=load(op1);lf_var2w=op2;					\
	lf_resw=lf_var1w & lf_var2w;				\
	lflags.type=t_TESTw;

/* All DWORD General Instructions */

#define ADDD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d+lf_var2d;					\
	save(op1,lf_resd);								\
	lflags.type=t_ADDd;

#define ADCD(op1,op2,load,save)								\
{	const uint8_t fl_cf=get_CF()!=0;						\
	const uint32_t fl_v1=load(op1),fl_v2=op2;					\
	const uint32_t fl_r=(uint32_t)((unsigned int)fl_v1+(unsigned int)fl_v2+(unsigned int)fl_cf);	\
	save(op1,fl_r);									\
	lflags.oldcf=fl_cf;lf_var1d=fl_v1;lf_var2d=fl_v2;lf_resd=fl_r;	\
	lflags.type=t_ADCd;								\
}

#define SBBD(op1,op2,load,save)								\
{	const uint8_t fl_cf=get_CF()!=0;						\
	const uint32_t fl_v1=load(op1),fl_v2=op2;					\
	const uint32_t fl_r=(uint32_t)((unsigned int)fl_v1-((unsigned int)fl_v2+(unsigned int)fl_cf));	\
	save(op1,fl_r);									\
	lflags.oldcf=fl_cf;lf_var1d=fl_v1;lf_var2d=fl_v2;lf_resd=fl_r;	\
	lflags.type=t_SBBd;								\
}

#define SUBD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d-lf_var2d;					\
	save(op1,lf_resd);								\
	lflags.type=t_SUBd;

#define ORD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d | lf_var2d;				\
	save(op1,lf_resd);								\
	lflags.type=t_ORd;

#define XORD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d ^ lf_var2d;				\
	save(op1,lf_resd);								\
	lflags.type=t_XORd;

#define ANDD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d & lf_var2d;				\
	save(op1,lf_resd);								\
	lflags.type=t_ANDd;

#define CMPD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d-lf_var2d;					\
	lflags.type=t_CMPd;


#define TESTD(op1,op2,load,save)							\
	lf_var1d=load(op1);lf_var2d=op2;					\
	lf_resd=lf_var1d & lf_var2d;				\
	lflags.type=t_TESTd;




#define INCB(op1,load,save)									\
{	const uint8_t fl_v1=load(op1);							\
	const uint8_t fl_r=(uint8_t)(fl_v1+1u);						\
	save(op1,fl_r);									\
	LoadCF;lf_var1b=fl_v1;lf_resb=fl_r;					\
	lflags.type=t_INCb;								\
}
#define INCW(op1,load,save)									\
{	const uint16_t fl_v1=load(op1);							\
	const uint16_t fl_r=(uint16_t)(fl_v1+1u);						\
	save(op1,fl_r);									\
	LoadCF;lf_var1w=fl_v1;lf_resw=fl_r;					\
	lflags.type=t_INCw;								\
}

#define INCD(op1,load,save)									\
{	const uint32_t fl_v1=load(op1);							\
	const uint32_t fl_r=(uint32_t)(fl_v1+1u);						\
	save(op1,fl_r);									\
	LoadCF;lf_var1d=fl_v1;lf_resd=fl_r;					\
	lflags.type=t_INCd;								\
}

#define DECB(op1,load,save)									\
{	const uint8_t fl_v1=load(op1);							\
	const uint8_t fl_r=(uint8_t)(fl_v1-1u);						\
	save(op1,fl_r);									\
	LoadCF;lf_var1b=fl_v1;lf_resb=fl_r;					\
	lflags.type=t_DECb;								\
}

#define DECW(op1,load,save)									\
{	const uint16_t fl_v1=load(op1);							\
	const uint16_t fl_r=(uint16_t)(fl_v1-1u);						\
	save(op1,fl_r);									\
	LoadCF;lf_var1w=fl_v1;lf_resw=fl_r;					\
	lflags.type=t_DECw;								\
}

#define DECD(op1,load,save)									\
{	const uint32_t fl_v1=load(op1);							\
	const uint32_t fl_r=(uint32_t)(fl_v1-1u);						\
	save(op1,fl_r);									\
	LoadCF;lf_var1d=fl_v1;lf_resd=fl_r;					\
	lflags.type=t_DECd;								\
}



#define ROLB(op1,op2,load,save)						\
	FillFlagsNoCFOF();								\
	lf_var1b=load(op1);								\
	lf_var2b=op2&0x07;								\
	lf_resb=(lf_var1b << lf_var2b) |				\
			(lf_var1b >> (8-lf_var2b));				\
	save(op1,lf_resb);								\
	SETFLAGBIT(CF,lf_resb & 1);						\
	SETFLAGBIT(OF,(lf_resb & 1) ^ (lf_resb >> 7));

#define ROLW(op1,op2,load,save)						\
	FillFlagsNoCFOF();								\
	lf_var1w=load(op1);								\
	lf_var2b=op2&0xf;								\
	lf_resw=(lf_var1w << lf_var2b) |				\
			(lf_var1w >> (16-lf_var2b));			\
	save(op1,lf_resw);								\
	SETFLAGBIT(CF,lf_resw & 1);						\
	SETFLAGBIT(OF,(lf_resw & 1) ^ (lf_resw >> 15));

#define ROLD(op1,op2,load,save)						\
	FillFlagsNoCFOF();								\
	lf_var1d=load(op1);								\
	lf_var2b=op2;									\
	lf_resd=(lf_var1d << lf_var2b) |				\
			(lf_var1d >> (32-lf_var2b));			\
	save(op1,lf_resd);								\
	SETFLAGBIT(CF,lf_resd & 1);						\
	SETFLAGBIT(OF,(lf_resd & 1) ^ (lf_resd >> 31));


#define RORB(op1,op2,load,save)						\
	FillFlagsNoCFOF();								\
	lf_var1b=load(op1);								\
	lf_var2b=op2&0x07;								\
	lf_resb=(lf_var1b >> lf_var2b) |				\
			(lf_var1b << (8-lf_var2b));				\
	save(op1,lf_resb);								\
	SETFLAGBIT(CF,lf_resb & 0x80);					\
	SETFLAGBIT(OF,(lf_resb ^ (lf_resb<<1)) & 0x80);

#define RORW(op1,op2,load,save)					\
	FillFlagsNoCFOF();							\
	lf_var1w=load(op1);							\
	lf_var2b=op2&0xf;							\
	lf_resw=(lf_var1w >> lf_var2b) |			\
			(lf_var1w << (16-lf_var2b));		\
	save(op1,lf_resw);							\
	SETFLAGBIT(CF,lf_resw & 0x8000);			\
	SETFLAGBIT(OF,(lf_resw ^ (lf_resw<<1)) & 0x8000);

#define RORD(op1,op2,load,save)					\
	FillFlagsNoCFOF();							\
	lf_var1d=load(op1);							\
	lf_var2b=op2;								\
	lf_resd=(lf_var1d >> lf_var2b) |			\
			(lf_var1d << (32-lf_var2b));		\
	save(op1,lf_resd);							\
	SETFLAGBIT(CF,lf_resd & 0x80000000);		\
	SETFLAGBIT(OF,(lf_resd ^ (lf_resd<<1)) & 0x80000000);


/* A shift or rotate to memory that leaves the operand as it is (masked count 0, or RCL/RCR by a
 * multiple of 9 or 17) is still a write on a 486: it faults on a read-only page (ROTNOP.COM,
 * PFW.COM on a real 486DX2). The 8086 and 286 cores were not checked and do not write. */
#if !defined(CPU_CORE) || CPU_CORE >= CPU_ARCHTYPE_386
#  define CPU_SHIFTOP_WRITES 1
#  define CPU_SHIFTOP_WRITEBACK(op1,v,save) save(op1,v)
#else
#  define CPU_SHIFTOP_WRITES 0
#  define CPU_SHIFTOP_WRITEBACK(op1,v,save) ((void)0)
#endif

/* A rotate through carry by a multiple of 9 (8-bit) or 17 (16-bit) leaves the operand and CF
 * as they are. A Pentium still sets OF from them, as for the same rotate by 1 (checked on a
 * real Pentium MMX and a real 486DX2, so from cputype=486 on; earlier CPUs keep OF here). */
#define RCLB(op1,op2,load,save)							\
	if (!(op2%9)) {										\
		if (CPU_SHIFTOP_WRITES || CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
			const unsigned int v=load(op1);				\
			CPU_SHIFTOP_WRITEBACK(op1,v,save);			\
			if (CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
				FillFlags();							\
				SETFLAGBIT(OF,(reg_flags & 1u) ^ (v >> 7u));	\
			}											\
		}												\
		break;											\
	}													\
{	uint8_t cf=(uint8_t)FillFlags()&0x1;					\
	lf_var1b=load(op1);									\
	lf_var2b=op2%9;										\
	lf_resb=(lf_var1b << lf_var2b) |					\
			(cf << (lf_var2b-1)) |						\
			(lf_var1b >> (9-lf_var2b));					\
 	save(op1,lf_resb);									\
	SETFLAGBIT(CF,(((unsigned int)lf_var1b >> (8u-lf_var2b)) & 1u));	\
	SETFLAGBIT(OF,(reg_flags & 1u) ^ ((unsigned int)lf_resb >> 7u));	\
}

#define RCLW(op1,op2,load,save)							\
	if (!(op2%17)) {									\
		if (CPU_SHIFTOP_WRITES || CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
			const unsigned int v=load(op1);				\
			CPU_SHIFTOP_WRITEBACK(op1,v,save);			\
			if (CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
				FillFlags();							\
				SETFLAGBIT(OF,(reg_flags & 1u) ^ (v >> 15u));	\
			}											\
		}												\
		break;											\
	}													\
{	uint16_t cf=(uint16_t)FillFlags()&0x1;					\
	lf_var1w=load(op1);									\
	lf_var2b=op2%17;									\
	lf_resw=(lf_var1w << lf_var2b) |					\
			(cf << (lf_var2b-1)) |						\
			(lf_var1w >> (17-lf_var2b));				\
	save(op1,lf_resw);									\
	SETFLAGBIT(CF,(((unsigned int)lf_var1w >> (16u-lf_var2b)) & 1u));	\
	SETFLAGBIT(OF,(reg_flags & 1u) ^ ((unsigned int)lf_resw >> 15u));	\
}

#define RCLD(op1,op2,load,save)							\
	if (!op2) break;									\
{	uint32_t cf=(uint32_t)FillFlags()&0x1;					\
	lf_var1d=load(op1);									\
	lf_var2b=op2;										\
	if (lf_var2b==1)	{								\
		lf_resd=(lf_var1d << 1) | cf;					\
	} else 	{											\
		lf_resd=(lf_var1d << lf_var2b) |				\
		(cf << (lf_var2b-1)) |							\
		(lf_var1d >> (33-lf_var2b));					\
	}													\
	save(op1,lf_resd);									\
	SETFLAGBIT(CF,(((unsigned int)lf_var1d >> (32u-lf_var2b)) & 1u));	\
	SETFLAGBIT(OF,(reg_flags & 1u) ^ ((unsigned int)lf_resd >> 31u));	\
}

#define RCRB(op1,op2,load,save)								\
	if (op2%9) {											\
		uint8_t cf=(uint8_t)FillFlags()&0x1;					\
		lf_var1b=load(op1);									\
		lf_var2b=op2%9;										\
	 	lf_resb=(lf_var1b >> lf_var2b) |					\
				(cf << (8-lf_var2b)) |						\
				(lf_var1b << (9-lf_var2b));					\
		save(op1,lf_resb);									\
		SETFLAGBIT(CF,((unsigned int)lf_var1b >> (lf_var2b - 1u)) & 1u);	\
		SETFLAGBIT(OF,(lf_resb ^ ((unsigned int)lf_resb<<1u)) & 0x80u);		\
	}														\
	else if (CPU_SHIFTOP_WRITES || CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
		const unsigned int v=load(op1);						\
		CPU_SHIFTOP_WRITEBACK(op1,v,save);				\
		if (CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
			FillFlags();									\
			SETFLAGBIT(OF,(v ^ (v<<1u)) & 0x80u);			\
		}													\
	}

#define RCRW(op1,op2,load,save)								\
	if (op2%17) {											\
		uint16_t cf=(uint16_t)FillFlags()&0x1;					\
		lf_var1w=load(op1);									\
		lf_var2b=op2%17;									\
	 	lf_resw=(lf_var1w >> lf_var2b) |					\
				(cf << (16-lf_var2b)) |						\
				(lf_var1w << (17-lf_var2b));				\
		save(op1,lf_resw);									\
		SETFLAGBIT(CF,((unsigned int)lf_var1w >> (lf_var2b - 1u)) & 1u);	\
		SETFLAGBIT(OF,(lf_resw ^ ((unsigned int)lf_resw<<1u)) & 0x8000u);	\
	}														\
	else if (CPU_SHIFTOP_WRITES || CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
		const unsigned int v=load(op1);						\
		CPU_SHIFTOP_WRITEBACK(op1,v,save);				\
		if (CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) {	\
			FillFlags();									\
			SETFLAGBIT(OF,(v ^ (v<<1u)) & 0x8000u);			\
		}													\
	}

#define RCRD(op1,op2,load,save)								\
	if (op2) {												\
		uint32_t cf=(uint32_t)FillFlags()&0x1;					\
		lf_var1d=load(op1);									\
		lf_var2b=op2;										\
		if (lf_var2b==1) {									\
			lf_resd=lf_var1d >> 1 | cf << 31;				\
		} else {											\
 			lf_resd=(lf_var1d >> lf_var2b) |				\
				(cf << (32-lf_var2b)) |						\
				(lf_var1d << (33-lf_var2b));				\
		}													\
		save(op1,lf_resd);									\
		SETFLAGBIT(CF,((unsigned int)lf_var1d >> (lf_var2b - 1u)) & 1u);	\
		SETFLAGBIT(OF,(lf_resd ^ ((unsigned int)lf_resd<<1u)) & 0x80000000u);	\
	}


/* 8-bit SHL/SHR by 16 or 24: a Pentium and a 486DX2 set the flags as for a count of 8 (checked on
 * a real Pentium MMX and 486DX2; other counts above 8 clear CF there, as here), so from
 * cputype=486 on. Earlier CPUs not checked. */
#define SHLB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;				\
	lf_resb=(lf_var2b < 8u) ? ((unsigned int)lf_var1b << lf_var2b) : 0;			\
	if ((lf_var2b == 16u || lf_var2b == 24u) && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) lf_var2b=8u;	\
	save(op1,lf_resb);								\
	lflags.type=t_SHLb;

#define SHLW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2b=op2 ;				\
	lf_resw=(lf_var2b < 16u) ? ((unsigned int)lf_var1w << lf_var2b) : 0;			\
	save(op1,lf_resw);								\
	lflags.type=t_SHLw;

#define SHLD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2b=op2;				\
	lf_resd=(lf_var2b < 32u) ? ((unsigned int)lf_var1d << lf_var2b) : 0;			\
	save(op1,lf_resd);								\
	lflags.type=t_SHLd;


#define SHRB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;				\
	lf_resb=(lf_var2b < 8u) ? ((unsigned int)lf_var1b >> lf_var2b) : 0;			\
	if ((lf_var2b == 16u || lf_var2b == 24u) && CPU_ArchitectureType>=CPU_ARCHTYPE_486NEW) lf_var2b=8u;	\
	save(op1,lf_resb);								\
	lflags.type=t_SHRb;

#define SHRW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2b=op2;				\
	lf_resw=(lf_var2b < 16u) ? ((unsigned int)lf_var1w >> lf_var2b) : 0;			\
	save(op1,lf_resw);								\
	lflags.type=t_SHRw;

#define SHRD(op1,op2,load,save)								\
	lf_var1d=load(op1);lf_var2b=op2;				\
	lf_resd=(lf_var2b < 32u) ? ((unsigned int)lf_var1d >> lf_var2b) : 0;			\
	save(op1,lf_resd);								\
	lflags.type=t_SHRd;


#define SARB(op1,op2,load,save)								\
	lf_var1b=load(op1);lf_var2b=op2;				\
	if (lf_var2b>8) lf_var2b=8;						\
    if (lf_var1b & 0x80) {								\
		lf_resb=(lf_var1b >> lf_var2b)|		\
		(0xff << (8 - lf_var2b));						\
	} else {												\
		lf_resb=lf_var1b >> lf_var2b;		\
    }														\
	save(op1,lf_resb);								\
	lflags.type=t_SARb;

#define SARW(op1,op2,load,save)								\
	lf_var1w=load(op1);lf_var2b=op2;			\
	if (lf_var2b>16) lf_var2b=16;					\
	if (lf_var1w & 0x8000) {							\
		lf_resw=(lf_var1w >> lf_var2b)|		\
		(0xffff << (16 - lf_var2b));					\
	} else {												\
		lf_resw=lf_var1w >> lf_var2b;		\
    }														\
	save(op1,lf_resw);								\
	lflags.type=t_SARw;

#define SARD(op1,op2,load,save)								\
	lf_var2b=op2;lf_var1d=load(op1);			\
	if (lf_var1d & 0x80000000) {						\
		lf_resd=(lf_var1d >> lf_var2b)|		\
		(0xffffffff << (32 - lf_var2b));				\
	} else {												\
		lf_resd=lf_var1d >> lf_var2b;		\
    }														\
	save(op1,lf_resd);								\
	lflags.type=t_SARd;



/* DAA, AAA, AAS, AAD on a Pentium and cputype=486 (checked on a real Pentium MMX and 486DX2): DAA sets OF as the add of
 * the adjustment to AL; AAA/AAS set ZF/SF/OF/PF as the 16-bit add/subtract of 106h (or 0) to AX;
 * AAD sets all flags as the add of AH*imm to AL. */
/* Differences of the 8086 (checked on a real one):
 * DAA and DAS: with AF set AL is compared with 9Fh, and DAS does not set CF for the borrow of AL-6.
 * AAA and AAS: AH changes by 1 without the carry or borrow of AL.
 * MUL, IMUL, IDIV: a REP prefix negates the product or the quotient. */
#if CPU_CORE == CPU_ARCHTYPE_8086
#define BCD_LIMIT_AF (get_AF() ? 0x9f : 0x99)
#define AAA_ADD() { reg_al=(uint8_t)(reg_al+6u); reg_ah=(uint8_t)(reg_ah+1u); }
#define AAS_SUB() { reg_al=(uint8_t)(reg_al-6u); reg_ah=(uint8_t)(reg_ah-1u); }
#define REP_NEGATES (TEST_PREFIX_REP != 0u)
#else
#define BCD_LIMIT_AF 0x99
#define AAA_ADD() { reg_ax += 0x106; }
#define AAS_SUB() { reg_ax -= 0x106; }
#define REP_NEGATES false
#endif

#define DAA()												\
{	const uint8_t daa_old_al=reg_al;						\
	FillFlags();											\
	if (((reg_al & 0x0F)>0x09) || get_AF()) {				\
		if ((reg_al > BCD_LIMIT_AF) || get_CF()) {			\
			reg_al+=0x60;									\
			SETFLAGBIT(CF,true);							\
		} else {											\
			SETFLAGBIT(CF,false);							\
		}													\
		reg_al+=0x06;										\
		SETFLAGBIT(AF,true);								\
	} else {												\
		if ((reg_al > 0x99) || get_CF()) {					\
			reg_al+=0x60;									\
			SETFLAGBIT(CF,true);							\
		} else {											\
			SETFLAGBIT(CF,false);							\
		}													\
		SETFLAGBIT(AF,false);								\
	}														\
	SETFLAGBIT(SF,(reg_al&0x80));							\
	SETFLAGBIT(ZF,(reg_al==0));								\
	SETFLAGBIT(PF,parity_lookup[reg_al]);					\
	if (CPU_UndefFlagsP5()) {								\
		const uint8_t adj=(uint8_t)(reg_al-daa_old_al);		\
		SETFLAGBIT(OF,((~(daa_old_al ^ adj) & (daa_old_al ^ reg_al)) & 0x80u) != 0);	\
	}														\
	lflags.type=t_UNKNOWN;									\
}


#define DAS()												\
{															\
	uint8_t osigned=reg_al & 0x80;							\
	if (((reg_al & 0x0f) > 9) || get_AF()) {				\
		if ((reg_al>BCD_LIMIT_AF) || get_CF()) {			\
			reg_al-=0x60;									\
			SETFLAGBIT(CF,true);							\
		} else {											\
			SETFLAGBIT(CF,(reg_al<=0x05) && CPU_CORE != CPU_ARCHTYPE_8086);	\
		}													\
		reg_al-=6;											\
		SETFLAGBIT(AF,true);								\
	} else {												\
		if ((reg_al>0x99) || get_CF()) {					\
			reg_al-=0x60;									\
			SETFLAGBIT(CF,true);							\
		} else {											\
			SETFLAGBIT(CF,false);							\
		}													\
		SETFLAGBIT(AF,false);								\
	}														\
	SETFLAGBIT(OF,osigned && ((reg_al&0x80)==0));			\
	SETFLAGBIT(SF,(reg_al&0x80));							\
	SETFLAGBIT(ZF,(reg_al==0));								\
	SETFLAGBIT(PF,parity_lookup[reg_al]);					\
	lflags.type=t_UNKNOWN;									\
}


#define AAA()												\
	FillFlags();											\
	if (CPU_UndefFlagsP5()) {								\
		const bool adj=((reg_al & 0xf) > 9) || get_AF();	\
		P5_ArithFlags(reg_ax,adj ? 0x106u : 0u,false,16);	\
		if (adj) reg_ax += 0x106;							\
		SETFLAGBIT(CF,adj);									\
		SETFLAGBIT(AF,adj);									\
		reg_al &= 0x0F;										\
		lflags.type=t_UNKNOWN;								\
	} else {												\
		SETFLAGBIT(SF,((reg_al>=0x7a) && (reg_al<=0xf9)));		\
		if ((reg_al & 0xf) > 9) {								\
			SETFLAGBIT(OF,(reg_al&0xf0)==0x70);					\
			AAA_ADD();									\
			SETFLAGBIT(CF,true);								\
			SETFLAGBIT(ZF,(reg_al == 0));						\
			SETFLAGBIT(AF,true);								\
		} else if (get_AF()) {									\
			AAA_ADD();									\
			SETFLAGBIT(OF,false);								\
			SETFLAGBIT(CF,true);								\
			SETFLAGBIT(ZF,false);								\
			SETFLAGBIT(AF,true);								\
		} else {												\
			SETFLAGBIT(OF,false);								\
			SETFLAGBIT(CF,false);								\
			SETFLAGBIT(ZF,(reg_al == 0));						\
			SETFLAGBIT(AF,false);								\
		}														\
		SETFLAGBIT(PF,parity_lookup[reg_al]);					\
		reg_al &= 0x0F;											\
		lflags.type=t_UNKNOWN;	\
	}

#define AAS()												\
	FillFlags();											\
	if (CPU_UndefFlagsP5()) {								\
		const bool adj=((reg_al & 0xf) > 9) || get_AF();	\
		P5_ArithFlags(reg_ax,adj ? 0x106u : 0u,true,16);	\
		if (adj) reg_ax -= 0x106;							\
		SETFLAGBIT(CF,adj);									\
		SETFLAGBIT(AF,adj);									\
		reg_al &= 0x0F;										\
		lflags.type=t_UNKNOWN;								\
	} else {												\
		if ((reg_al & 0x0f)>9) {								\
			SETFLAGBIT(SF,(reg_al>0x85));						\
			AAS_SUB();									\
			SETFLAGBIT(OF,false);								\
			SETFLAGBIT(CF,true);								\
			SETFLAGBIT(AF,true);								\
		} else if (get_AF()) {									\
			SETFLAGBIT(OF,((reg_al>=0x80) && (reg_al<=0x85)));	\
			SETFLAGBIT(SF,(reg_al<0x06) || (reg_al>0x85));		\
			AAS_SUB();									\
			SETFLAGBIT(CF,true);								\
			SETFLAGBIT(AF,true);								\
		} else {												\
			SETFLAGBIT(SF,(reg_al>=0x80));						\
			SETFLAGBIT(OF,false);								\
			SETFLAGBIT(CF,false);								\
			SETFLAGBIT(AF,false);								\
		}														\
		SETFLAGBIT(ZF,(reg_al == 0));							\
		SETFLAGBIT(PF,parity_lookup[reg_al]);					\
		reg_al &= 0x0F;											\
		lflags.type=t_UNKNOWN;	\
	}

#define AAM(op1)											\
{															\
	uint8_t dv=op1;											\
	if (dv!=0) {											\
		reg_ah=reg_al / dv;									\
		reg_al=reg_al % dv;									\
		SETFLAGBIT(SF,(reg_al & 0x80));						\
		SETFLAGBIT(ZF,(reg_al == 0));						\
		SETFLAGBIT(PF,parity_lookup[reg_al]);				\
		SETFLAGBIT(CF,false);								\
		SETFLAGBIT(OF,false);								\
		SETFLAGBIT(AF,false);								\
		lflags.type=t_UNKNOWN;								\
	} else {												\
		if (CPU_CORE == CPU_ARCHTYPE_8086) {	/* the flags pushed are those of a zero result */	\
			FillFlags();									\
			reg_flags=(reg_flags & ~FMASK_TEST) | FLAG_ZF | FLAG_PF;	\
		}													\
		if (CPU_CORE == CPU_ARCHTYPE_286 && CPU_ArchitectureType == CPU_ARCHTYPE_286) {	\
			FillFlags();									\
			reg_flags=(reg_flags & ~FMASK_TEST) | FLAG_PF;	\
		}													\
		EXCEPTION(0);										\
	}														\
}


//Took this from bochs, i seriously hate these weird bcd opcodes
#define AAD(op1)											\
	{														\
		uint16_t ax1 = reg_ah * op1;							\
		uint16_t ax2 = ax1 + reg_al;							\
		if (CPU_UndefFlagsP5()) {							\
			FillFlags();									\
			P5_ArithFlags(reg_al,ax1,false,8);				\
			reg_al = (uint8_t) ax2;							\
			reg_ah = 0;										\
			lflags.type=t_UNKNOWN;							\
		} else {											\
			reg_al = (uint8_t) ax2;								\
			reg_ah = 0;											\
			SETFLAGBIT(CF,false);								\
			SETFLAGBIT(OF,false);								\
			SETFLAGBIT(AF,false);								\
			SETFLAGBIT(SF,reg_al >= 0x80);						\
			SETFLAGBIT(ZF,reg_al == 0);							\
			SETFLAGBIT(PF,parity_lookup[reg_al]);				\
			lflags.type=t_UNKNOWN;								\
		}												\
	}

#define PARITY16(x)  (parity_lookup[((unsigned int)((uint16_t)(x))>>8u)&0xffu]^parity_lookup[((uint8_t)(x))&0xffu]^FLAG_PF)
#define PARITY32(x)  (PARITY16(((uint16_t)(x))&0xffffu)^PARITY16(((unsigned int)((uint32_t)(x))>>16u)&0xffffu)^FLAG_PF)

#define MULB(op1,load,save)									\
	reg_ax=reg_al*load(op1);								\
	if (REP_NEGATES) reg_ax=(uint16_t)(0u-reg_ax);			\
	FillFlagsNoCFOF();										\
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */	\
		SETFLAGBIT(ZF,reg_al == 0 && CPU_CORE >= CPU_ARCHTYPE_286);			\
		SETFLAGBIT(PF,PARITY16(reg_ax));					\
	}														\
	if (reg_ax & 0xff00) {									\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	} else {												\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	}

#define MULW(op1,load,save)									\
{															\
	Bitu tempu=(Bitu)reg_ax*(Bitu)(load(op1));				\
	if (REP_NEGATES) tempu=0u-tempu;						\
	reg_ax=(uint16_t)(tempu);									\
	reg_dx=(uint16_t)(tempu >> 16);							\
	FillFlagsNoCFOF();										\
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */	\
		SETFLAGBIT(ZF,reg_ax == 0 && CPU_CORE >= CPU_ARCHTYPE_286);			\
		SETFLAGBIT(PF,PARITY16(reg_ax)^PARITY16(reg_dx)^FLAG_PF);			\
	}														\
	if (reg_dx) {											\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	} else {												\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	}														\
}

#define MULD(op1,load,save)									\
{															\
	uint64_t tempu=(uint64_t)reg_eax*(uint64_t)(load(op1));		\
	reg_eax=(uint32_t)(tempu);								\
	reg_edx=(uint32_t)(tempu >> 32);							\
	FillFlagsNoCFOF();										\
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */	\
		SETFLAGBIT(ZF,reg_eax == 0 && CPU_CORE >= CPU_ARCHTYPE_286);			\
		SETFLAGBIT(PF,PARITY32(reg_eax)^PARITY32(reg_edx)^FLAG_PF);			\
	}														\
	if (reg_edx) {											\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	} else {												\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	}														\
}

#define DIVB(op1,load,save)									\
{															\
	Bitu val=load(op1);										\
	if (val==0)	EXCEPTION(0);								\
	Bitu quo=reg_ax / val;									\
	uint8_t rem=(uint8_t)(reg_ax % val);						\
	uint8_t quo8=(uint8_t)(quo&0xff);							\
	if (quo>0xff) EXCEPTION(0);								\
	reg_ah=rem;												\
	reg_al=quo8;											\
	FillFlags();											\
	if (CPU_IsPentiumP5()) P5_DivFlags((uint64_t)quo*val+rem,val,8);	/* AX already holds the result */	\
	else {													\
		SETFLAGBIT(AF,0);/*FIXME*/									\
		SETFLAGBIT(SF,0);/*FIXME*/									\
		SETFLAGBIT(OF,0);/*FIXME*/									\
		SETFLAGBIT(ZF,(rem==0)&&((quo8&1)!=0));								\
		SETFLAGBIT(CF,((rem&3) >= 1 && (rem&3) <= 2)); \
		SETFLAGBIT(PF,parity_lookup[rem&0xff]^parity_lookup[quo8&0xff]^FLAG_PF);					\
	}														\
}


#define DIVW(op1,load,save)									\
{															\
	Bitu val=load(op1);										\
	if (val==0)	EXCEPTION(0);								\
	Bitu num=((uint32_t)reg_dx<<16)|reg_ax;							\
	Bitu quo=num/val;										\
	uint16_t rem=(uint16_t)(num % val);							\
	uint16_t quo16=(uint16_t)(quo&0xffff);						\
	if (quo!=(uint32_t)quo16) EXCEPTION(0);					\
	reg_dx=rem;												\
	reg_ax=quo16;											\
	FillFlags();											\
	if (CPU_IsPentiumP5()) P5_DivFlags(num,val,16);	\
	else {													\
		SETFLAGBIT(AF,0);/*FIXME*/									\
		SETFLAGBIT(SF,0);/*FIXME*/									\
		SETFLAGBIT(OF,0);/*FIXME*/									\
		SETFLAGBIT(ZF,(rem==0)&&((quo16&1)!=0));								\
		SETFLAGBIT(CF,((rem&3) >= 1 && (rem&3) <= 2)); \
		SETFLAGBIT(PF,PARITY16(rem&0xffff)^PARITY16(quo16&0xffff)^FLAG_PF);					\
	}														\
}

#define DIVD(op1,load,save)									\
{															\
	Bitu val=load(op1);										\
	if (val==0) EXCEPTION(0);									\
	uint64_t num=(((uint64_t)reg_edx)<<32)|reg_eax;				\
	uint64_t quo=num/val;										\
	uint32_t rem=(uint32_t)(num % val);							\
	uint32_t quo32=(uint32_t)(quo&0xffffffff);					\
	if (quo!=(uint64_t)quo32) EXCEPTION(0);					\
	reg_edx=rem;											\
	reg_eax=quo32;											\
	FillFlags();											\
	if (CPU_IsPentiumP5()) P5_DivFlags(num,val,32);	\
	else {													\
		SETFLAGBIT(AF,0);/*FIXME*/									\
		SETFLAGBIT(SF,0);/*FIXME*/									\
		SETFLAGBIT(OF,0);/*FIXME*/									\
		SETFLAGBIT(ZF,(rem==0)&&((quo32&1)!=0));								\
		SETFLAGBIT(CF,((rem&3) >= 1 && (rem&3) <= 2)); \
		SETFLAGBIT(PF,PARITY32(rem&0xffffffff)^PARITY32(quo32&0xffffffff)^FLAG_PF);					\
	}														\
}

/* NTS: 8086 processors are said to treat a signed divide result of 0x8000 (-32768) as a
 *      divide overflow, while later processors allow it.
 *
 *      See also: [https://pdos.csail.mit.edu/6.828/2008/readings/i386/s14_07.htm]
 *
 *      11. IDIV exceptions for quotients of 80H or 8000H.
 *          The 80386 can generate the largest negative number as a quotient for
 *          the IDIV instruction. The 8086/8088 causes exception zero instead. */

/* NTS: A previous patch attempted to fix this by identifying quo == 0x80, quo == 0x8000,
 *      etc. The problem with that is that a signed divide does not give quo == 0x80/0x8000/etc,
 *      it gives -0x80/-0x8000/etc. The 8086 signed divide issue checks for THAT.
 *
 *      Note that each quotient overflow check uses the next largest datatype to check it,
 *      which would allow -32768 to work.
 *
 *      The 8086 cannot ever trigger IDIVD so IDIVD does not need to check for the 8086
 *      case.
 *
 *      Note Microsoft Flight Simulator 1.0 is affected here because of some internal math
 *      like FD28000h / 1FA5h = 8000h which is technically incorrect because the result
 *      is 32768, not -32768 [https://github.com/joncampbell123/dosbox-x/commit/9be458ba0689d8c60c962808ead4cb11b99c6740].
 *
 *      Some confusion exists here whether to throw an exception for x / y = 32768, and
 *      whether to throw an exception for x / y = -32768, more testing is needed on 8086
 *      and 386 processors. */

#define IDIVB(op1,load,save)								\
{															\
	Bits val=(int8_t)(load(op1));							\
	if (val==0)	EXCEPTION(0);								\
	Bits quo=((int16_t)reg_ax) / val;						\
	int8_t rem=(int8_t)((int16_t)reg_ax % val);				\
	int8_t quo8s=(int8_t)(quo&0xff);							\
	if (CPU_CORE == CPU_ARCHTYPE_8086 && (quo == -0x80 || quo == 0x80)) EXCEPTION(0);				\
	if (REP_NEGATES) quo=-quo, quo8s=(int8_t)(quo&0xff);	\
	if (quo!=(int16_t)quo8s) EXCEPTION(0);					\
	reg_ah=(uint8_t)rem;												\
	reg_al=(uint8_t)quo8s;											\
	FillFlags();											\
	if (CPU_IsPentiumP5()) {	/* magnitudes; AX already holds the result */	\
		const uint64_t ad=(uint64_t)(val < 0 ? -val : val);	\
		P5_DivFlags((uint64_t)(quo < 0 ? -quo : quo)*ad+(uint64_t)(rem < 0 ? -rem : rem),ad,8);	\
	}														\
	else {													\
		SETFLAGBIT(AF,0);/*FIXME*/									\
		SETFLAGBIT(SF,0);/*FIXME*/									\
		SETFLAGBIT(OF,0);/*FIXME*/									\
		SETFLAGBIT(ZF,(rem==0)&&((quo8s&1)!=0));								\
		SETFLAGBIT(CF,((rem&3) >= 1 && (rem&3) <= 2)); \
		SETFLAGBIT(PF,parity_lookup[rem&0xff]^parity_lookup[quo8s&0xff]^FLAG_PF);					\
	}														\
}


#define IDIVW(op1,load,save)								\
{															\
	Bits val=(int16_t)(load(op1));							\
	if (val==0) EXCEPTION(0);									\
	Bits num=(int32_t)(((unsigned int)reg_dx<<16u)|(unsigned int)reg_ax);					\
	if (val==-1 && num==INT32_MIN) EXCEPTION(0);	/* the host's division would trap */	\
	Bits quo=num/val;										\
	int16_t rem=(int16_t)(num % val);							\
	int16_t quo16s=(int16_t)(quo&0xffff);								\
	if (CPU_CORE == CPU_ARCHTYPE_8086 && (quo == -0x8000 || quo == 0x8000)) EXCEPTION(0);				\
	if (REP_NEGATES) quo=-quo, quo16s=(int16_t)quo;			\
	if (quo!=(int32_t)quo16s) EXCEPTION(0);					\
	reg_dx=(uint16_t)rem;												\
	reg_ax=(uint16_t)quo16s;											\
	FillFlags();											\
	if (CPU_IsPentiumP5()) P5_DivFlags((uint64_t)(num < 0 ? -(int64_t)num : (int64_t)num),(uint64_t)(val < 0 ? -val : val),16);	\
	else {													\
		SETFLAGBIT(AF,0);/*FIXME*/									\
		SETFLAGBIT(SF,0);/*FIXME*/									\
		SETFLAGBIT(OF,0);/*FIXME*/									\
		SETFLAGBIT(ZF,(rem==0)&&((quo16s&1)!=0));								\
		SETFLAGBIT(CF,((rem&3) >= 1 && (rem&3) <= 2)); \
		SETFLAGBIT(PF,PARITY16(rem&0xffff)^PARITY16(quo16s&0xffff)^FLAG_PF);					\
	}														\
}

#define IDIVD(op1,load,save)								\
{															\
	Bits val=(int32_t)(load(op1));							\
	if (val==0) EXCEPTION(0);									\
	int64_t num=(int64_t)((((uint64_t)reg_edx)<<(uint64_t)32)|(uint64_t)reg_eax);				\
	if (val==-1 && num==INT64_MIN) EXCEPTION(0);	/* the host's division would trap */	\
	int64_t quo=num/val;										\
	int32_t rem=(int32_t)(num % val);							\
	int32_t quo32s=(int32_t)(quo&0xffffffff);					\
	if (quo!=(int64_t)quo32s) EXCEPTION(0);					\
	reg_edx=(uint32_t)rem;											\
	reg_eax=(uint32_t)quo32s;											\
	FillFlags();											\
	if (CPU_IsPentiumP5()) P5_DivFlags(num < 0 ? (uint64_t)0-(uint64_t)num : (uint64_t)num,(uint64_t)(val < 0 ? -(int64_t)val : (int64_t)val),32);	\
	else {													\
		SETFLAGBIT(AF,0);/*FIXME*/									\
		SETFLAGBIT(SF,0);/*FIXME*/									\
		SETFLAGBIT(OF,0);/*FIXME*/									\
		SETFLAGBIT(ZF,(rem==0)&&((quo32s&1)!=0));								\
		SETFLAGBIT(CF,((rem&3) >= 1 && (rem&3) <= 2)); \
		SETFLAGBIT(PF,PARITY32((uint32_t)rem&0xffffffffu)^PARITY32((uint32_t)quo32s&0xffffffffu)^FLAG_PF);					\
	}														\
}

#define IMULB(op1,load,save)								\
{															\
	reg_ax=((int8_t)reg_al) * ((int8_t)(load(op1)));			\
	if (REP_NEGATES) reg_ax=(uint16_t)(0u-reg_ax);			\
	FillFlagsNoCFOF();										\
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */	\
		SETFLAGBIT(ZF,reg_al == 0);							\
		SETFLAGBIT(SF,reg_al & 0x80);						\
	}														\
	if ((reg_ax & 0xff80)==0xff80 ||						\
		(reg_ax & 0xff80)==0x0000) {						\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	} else {												\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	}														\
}
	

#define IMULW(op1,load,save)								\
{															\
	Bits temps=((int16_t)reg_ax)*((int16_t)(load(op1)));		\
	if (REP_NEGATES) temps=-temps;							\
	reg_ax=(uint16_t)(temps);									\
	reg_dx=(uint16_t)(temps >> 16);							\
	FillFlagsNoCFOF();										\
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */	\
		SETFLAGBIT(ZF,reg_ax == 0);							\
		SETFLAGBIT(SF,reg_ax & 0x8000);						\
	}														\
	if ((((unsigned int)temps & 0xffff8000)==0xffff8000 ||				\
		((unsigned int)temps & 0xffff8000)==0x0000)) {					\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	} else {												\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	}														\
}

#define IMULD(op1,load,save)								\
{															\
	int64_t temps=((int64_t)((int32_t)reg_eax))*				\
				 ((int64_t)((int32_t)(load(op1))));			\
	reg_eax=(uint32_t)(temps);								\
	reg_edx=(uint32_t)(temps >> 32);							\
	FillFlagsNoCFOF();										\
	if (!CPU_IsPentiumP5()) {	/* the Pentium leaves SF/ZF/AF/PF unchanged */	\
		SETFLAGBIT(ZF,reg_eax == 0);						\
		SETFLAGBIT(SF,reg_eax & 0x80000000);				\
	}														\
	if ((reg_edx==0xffffffff) &&							\
		(reg_eax & 0x80000000) ) {							\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	} else if ( (reg_edx==0x00000000) &&					\
				(reg_eax< 0x80000000) ) {					\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	} else {												\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	}														\
}

#define DIMULW(op1,op2,op3,load,save)						\
{															\
	Bits res=((int16_t)op2) * ((int16_t)op3);					\
	save(op1,res & 0xffff);									\
	FillFlagsNoCFOF();										\
	if ((res>= -32768)  && (res<=32767)) {					\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	} else {												\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	}														\
}

#define DIMULD(op1,op2,op3,load,save)						\
{															\
	int64_t res=((int64_t)((int32_t)op2))*((int64_t)((int32_t)op3));	\
	save(op1,(int32_t)res);									\
	FillFlagsNoCFOF();										\
	if ((res>=-((int64_t)(2147483647)+1)) &&					\
		(res<=(int64_t)2147483647)) {						\
		SETFLAGBIT(CF,false);SETFLAGBIT(OF,false);			\
	} else {												\
		SETFLAGBIT(CF,true);SETFLAGBIT(OF,true);			\
	}														\
}

#if CPU_CORE == CPU_ARCHTYPE_8086
#  define CPU_SHIFTOP_MASK(x,m) ((x) & 0xff)
#else
#  define CPU_SHIFTOP_MASK(x,m) ((x) & 0x1f)
#endif

/* FIXME: For 8086 core we care mostly about whether or not SHL/SHR emulate the non-masked shift count.
 *        Note that running this code compiled for Intel processors naturally imposes the shift count,
 *        compilers generate a shift instruction and do not consider the CPU masking the bit count.
 *
 *        unsigned int a = 0x12345678,b = 0x20,c;
 *        c = a << b;      <-- on Intel x86 builds, c == a because GCC will compile to shl eax,cl and Intel processors will act like c == a << (b&0x1F).
 *
 *        What we care about is that shift counts greater than or equal to the width of the target register come out to zero,
 *        or for SAR, that all bits become copies of the sign bit. When emulating the 8086 we want DOS programs to be able to
 *        test that we are an 8086 by executing shl ax,cl with cl == 32 and to get AX == 0 as a result instead of AX unchanged.
 *        the shift count mask test is one of the several tests DOS programs may do to differentiate 8086 from 80186. */
/* D0h-D3h /6: SETMO and SETMOC on the 8086 (all bits set, the flags those of an OR), else the same as SHL */
#if CPU_CORE == CPU_ARCHTYPE_8086
#define SETMO_FLAGS() { FillFlags(); reg_flags=(reg_flags & ~FMASK_TEST) | FLAG_SF | FLAG_PF; }
#define SHL6B(op1,op2,load,save) { save(op1,0xff); SETMO_FLAGS(); }
#define SHL6W(op1,op2,load,save) { save(op1,0xffff); SETMO_FLAGS(); }
#else
#define SHL6B(op1,op2,load,save) SHLB(op1,op2,load,save)
#define SHL6W(op1,op2,load,save) SHLW(op1,op2,load,save)
#endif

#define GRP2B(blah)											\
{															\
	GetRM;Bitu which=(rm>>3)&7;								\
	if (rm >= 0xc0) {										\
		GetEArb;											\
		uint8_t val=CPU_SHIFTOP_MASK(blah,7);								\
		if (!val) break;									\
		switch (which)	{									\
		case 0x00:ROLB(*earb,val,LoadRb,SaveRb);break;		\
		case 0x01:RORB(*earb,val,LoadRb,SaveRb);break;		\
		case 0x02:RCLB(*earb,val,LoadRb,SaveRb);break;		\
		case 0x03:RCRB(*earb,val,LoadRb,SaveRb);break;		\
		case 0x04:SHLB(*earb,val,LoadRb,SaveRb);break;	\
		case 0x06:SHL6B(*earb,val,LoadRb,SaveRb);break;	\
		case 0x05:SHRB(*earb,val,LoadRb,SaveRb);break;		\
		case 0x07:SARB(*earb,val,LoadRb,SaveRb);break;		\
		}													\
	} else {												\
		GetEAa;												\
		uint8_t val=CPU_SHIFTOP_MASK(blah,7);								\
		if (!val) { CPU_SHIFTOP_WRITEBACK(eaa,LoadMb(eaa),SaveMb); break; }	\
		switch (which) {									\
		case 0x00:ROLB(eaa,val,LoadMb,SaveMb);break;		\
		case 0x01:RORB(eaa,val,LoadMb,SaveMb);break;		\
		case 0x02:RCLB(eaa,val,LoadMb,SaveMb);break;		\
		case 0x03:RCRB(eaa,val,LoadMb,SaveMb);break;		\
		case 0x04:SHLB(eaa,val,LoadMb,SaveMb);break;	\
		case 0x06:SHL6B(eaa,val,LoadMb,SaveMb);break;	\
		case 0x05:SHRB(eaa,val,LoadMb,SaveMb);break;		\
		case 0x07:SARB(eaa,val,LoadMb,SaveMb);break;		\
		}													\
	}														\
}



#define GRP2W(blah)											\
{															\
	GetRM;Bitu which=(rm>>3)&7;								\
	if (rm >= 0xc0) {										\
		GetEArw;											\
		uint8_t val=CPU_SHIFTOP_MASK(blah,15);								\
		if (!val) break;									\
		switch (which)	{									\
		case 0x00:ROLW(*earw,val,LoadRw,SaveRw);break;		\
		case 0x01:RORW(*earw,val,LoadRw,SaveRw);break;		\
		case 0x02:RCLW(*earw,val,LoadRw,SaveRw);break;		\
		case 0x03:RCRW(*earw,val,LoadRw,SaveRw);break;		\
		case 0x04:SHLW(*earw,val,LoadRw,SaveRw);break;	\
		case 0x06:SHL6W(*earw,val,LoadRw,SaveRw);break;	\
		case 0x05:SHRW(*earw,val,LoadRw,SaveRw);break;		\
		case 0x07:SARW(*earw,val,LoadRw,SaveRw);break;		\
		}													\
	} else {												\
		GetEAa;												\
		uint8_t val=CPU_SHIFTOP_MASK(blah,15);								\
		if (!val) { CPU_SHIFTOP_WRITEBACK(eaa,LoadMw(eaa),SaveMw); break; }	\
		switch (which) {									\
		case 0x00:ROLW(eaa,val,LoadMw,SaveMw);break;		\
		case 0x01:RORW(eaa,val,LoadMw,SaveMw);break;		\
		case 0x02:RCLW(eaa,val,LoadMw,SaveMw);break;		\
		case 0x03:RCRW(eaa,val,LoadMw,SaveMw);break;		\
		case 0x04:SHLW(eaa,val,LoadMw,SaveMw);break;	\
		case 0x06:SHL6W(eaa,val,LoadMw,SaveMw);break;	\
		case 0x05:SHRW(eaa,val,LoadMw,SaveMw);break;		\
		case 0x07:SARW(eaa,val,LoadMw,SaveMw);break;		\
		}													\
	}														\
}


#define GRP2D(blah)											\
{															\
	GetRM;Bitu which=(rm>>3)&7;								\
	if (rm >= 0xc0) {										\
		GetEArd;											\
		uint8_t val=CPU_SHIFTOP_MASK(blah,31);								\
		if (!val) break;									\
		switch (which)	{									\
		case 0x00:ROLD(*eard,val,LoadRd,SaveRd);break;		\
		case 0x01:RORD(*eard,val,LoadRd,SaveRd);break;		\
		case 0x02:RCLD(*eard,val,LoadRd,SaveRd);break;		\
		case 0x03:RCRD(*eard,val,LoadRd,SaveRd);break;		\
		case 0x04:/* SHL and SAL are the same */			\
		case 0x06:SHLD(*eard,val,LoadRd,SaveRd);break;		\
		case 0x05:SHRD(*eard,val,LoadRd,SaveRd);break;		\
		case 0x07:SARD(*eard,val,LoadRd,SaveRd);break;		\
		}													\
	} else {												\
		GetEAa;												\
		uint8_t val=CPU_SHIFTOP_MASK(blah,31);								\
		if (!val) { CPU_SHIFTOP_WRITEBACK(eaa,LoadMd(eaa),SaveMd); break; }	\
		switch (which) {									\
		case 0x00:ROLD(eaa,val,LoadMd,SaveMd);break;		\
		case 0x01:RORD(eaa,val,LoadMd,SaveMd);break;		\
		case 0x02:RCLD(eaa,val,LoadMd,SaveMd);break;		\
		case 0x03:RCRD(eaa,val,LoadMd,SaveMd);break;		\
		case 0x04:/* SHL and SAL are the same */			\
		case 0x06:SHLD(eaa,val,LoadMd,SaveMd);break;		\
		case 0x05:SHRD(eaa,val,LoadMd,SaveMd);break;		\
		case 0x07:SARD(eaa,val,LoadMd,SaveMd);break;		\
		}													\
	}														\
}

/* let's hope bochs has it correct with the higher than 16 shifts */
/* double-precision shift left has low bits in second argument */
/* count 0: flags unchanged, but a memory operand is still read and written */
#define DSHLW(op1,op2,op3,load,save)									\
	uint8_t val=op3 & 0x1Fu;												\
	if (!val) { save(op1,load(op1)); break; }							\
	lf_var2b=val;lf_var1d=((unsigned int)load(op1)<<16u)|op2;					\
	uint32_t tempd=lf_var1d << lf_var2b;							\
  	if (lf_var2b>16u) tempd |= ((unsigned int)op2 << (lf_var2b - 16u));			\
	lf_resw=(uint16_t)((unsigned int)tempd >> 16u);								\
	save(op1,lf_resw);											\
	lflags.type=t_DSHLw;

#define DSHLD(op1,op2,op3,load,save)									\
	uint8_t val=op3 & 0x1Fu;												\
	if (!val) { save(op1,load(op1)); break; }							\
	lf_var2b=val;lf_var1d=load(op1);							\
	lf_resd=((unsigned int)lf_var1d << lf_var2b) | ((unsigned int)op2 >> (32u-lf_var2b));	\
	save(op1,lf_resd);											\
	lflags.type=t_DSHLd;

/* double-precision shift right has high bits in second argument */
#define DSHRW(op1,op2,op3,load,save)									\
	uint8_t val=op3 & 0x1Fu;												\
	if (!val) { save(op1,load(op1)); break; }							\
	lf_var2b=val;lf_var1d=((unsigned int)op2<<16u)|load(op1);					\
	uint32_t tempd=(unsigned int)lf_var1d >> lf_var2b;							\
  	if (lf_var2b>16u) tempd |= ((unsigned int)op2 << (32u-lf_var2b));			\
	lf_resw=(uint16_t)(tempd);										\
	save(op1,lf_resw);											\
	lflags.type=t_DSHRw;

#define DSHRD(op1,op2,op3,load,save)									\
	uint8_t val=op3 & 0x1Fu;												\
	if (!val) { save(op1,load(op1)); break; }							\
	lf_var2b=val;lf_var1d=load(op1);							\
	lf_resd=((unsigned int)lf_var1d >> lf_var2b) | ((unsigned int)op2 << (32u-lf_var2b));	\
	save(op1,lf_resd);											\
	lflags.type=t_DSHRd;

#define BSWAPW(op1)														\
	op1 = 0;

#define BSWAPD(op1)														\
	op1 = (op1>>24)|((op1>>8)&0xFF00)|((op1<<8)&0xFF0000)|((op1<<24)&0xFF000000);
