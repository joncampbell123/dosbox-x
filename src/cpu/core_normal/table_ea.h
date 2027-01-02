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

/* Cores that check segment limits on the ModR/M operand define these to record
 * which segment register the operand uses (see core_normal/seglimit.h) */
#ifndef EA_SEG_DS
#define EA_SEG_DS
#define EA_SEG_SS
#endif

/* The MOD/RM Decoder for EA for this decoder's addressing modes */
static PhysPt EA_16_00_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+reg_si); }
static PhysPt EA_16_01_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+reg_di); }
static PhysPt EA_16_02_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+reg_si); }
static PhysPt EA_16_03_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+reg_di); }
static PhysPt EA_16_04_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_si); }
static PhysPt EA_16_05_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_di); }
static PhysPt EA_16_06_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(Fetchw());}
static PhysPt EA_16_07_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx); }

static PhysPt EA_16_40_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+reg_si+(uint16_t)Fetchbs()); }
static PhysPt EA_16_41_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+reg_di+(uint16_t)Fetchbs()); }
static PhysPt EA_16_42_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+reg_si+(uint16_t)Fetchbs()); }
static PhysPt EA_16_43_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+reg_di+(uint16_t)Fetchbs()); }
static PhysPt EA_16_44_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_si+(uint16_t)Fetchbs()); }
static PhysPt EA_16_45_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_di+(uint16_t)Fetchbs()); }
static PhysPt EA_16_46_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+(uint16_t)Fetchbs()); }
static PhysPt EA_16_47_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+(uint16_t)Fetchbs()); }

static PhysPt EA_16_80_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+reg_si+(uint16_t)Fetchws()); }
static PhysPt EA_16_81_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+reg_di+(uint16_t)Fetchws()); }
static PhysPt EA_16_82_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+reg_si+(uint16_t)Fetchws()); }
static PhysPt EA_16_83_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+reg_di+(uint16_t)Fetchws()); }
static PhysPt EA_16_84_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_si+(uint16_t)Fetchws()); }
static PhysPt EA_16_85_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_di+(uint16_t)Fetchws()); }
static PhysPt EA_16_86_n(void) { EA_SEG_SS return BaseSS+(uint16_t)(reg_bp+(uint16_t)Fetchws()); }
static PhysPt EA_16_87_n(void) { EA_SEG_DS return BaseDS+(uint16_t)(reg_bx+(uint16_t)Fetchws()); }

static uint32_t SIBZero=0;
static uint32_t * SIBIndex[8]= { &reg_eax,&reg_ecx,&reg_edx,&reg_ebx,&SIBZero,&reg_ebp,&reg_esi,&reg_edi };

static INLINE PhysPt Sib(Bitu mode) {
	uint8_t sib=Fetchb();
	PhysPt base;
	switch (sib&7) {
	case 0:	/* EAX Base */
		EA_SEG_DS base=BaseDS+reg_eax;break;
	case 1:	/* ECX Base */
		EA_SEG_DS base=BaseDS+reg_ecx;break;
	case 2:	/* EDX Base */
		EA_SEG_DS base=BaseDS+reg_edx;break;
	case 3:	/* EBX Base */
		EA_SEG_DS base=BaseDS+reg_ebx;break;
	case 4:	/* ESP Base */
		EA_SEG_SS base=BaseSS+reg_esp;break;
	case 5:	/* #1 Base */
		if (!mode) {
			EA_SEG_DS base=BaseDS+Fetchd();break;
		} else {
			EA_SEG_SS base=BaseSS+reg_ebp;break;
		}
	case 6:	/* ESI Base */
		EA_SEG_DS base=BaseDS+reg_esi;break;
	case 7:	/* EDI Base */
		EA_SEG_DS base=BaseDS+reg_edi;break;
	}
	base+=*SIBIndex[(sib >> 3) &7] << (sib >> 6);
	return base;
}

static PhysPt EA_32_00_n(void) { EA_SEG_DS return BaseDS+reg_eax; }
static PhysPt EA_32_01_n(void) { EA_SEG_DS return BaseDS+reg_ecx; }
static PhysPt EA_32_02_n(void) { EA_SEG_DS return BaseDS+reg_edx; }
static PhysPt EA_32_03_n(void) { EA_SEG_DS return BaseDS+reg_ebx; }
static PhysPt EA_32_04_n(void) { return Sib(0);}
static PhysPt EA_32_05_n(void) { EA_SEG_DS return BaseDS+Fetchd(); }
static PhysPt EA_32_06_n(void) { EA_SEG_DS return BaseDS+reg_esi; }
static PhysPt EA_32_07_n(void) { EA_SEG_DS return BaseDS+reg_edi; }

static PhysPt EA_32_40_n(void) { EA_SEG_DS return BaseDS+reg_eax+(PhysPt)Fetchbs(); }
static PhysPt EA_32_41_n(void) { EA_SEG_DS return BaseDS+reg_ecx+(PhysPt)Fetchbs(); }
static PhysPt EA_32_42_n(void) { EA_SEG_DS return BaseDS+reg_edx+(PhysPt)Fetchbs(); }
static PhysPt EA_32_43_n(void) { EA_SEG_DS return BaseDS+reg_ebx+(PhysPt)Fetchbs(); }
static PhysPt EA_32_44_n(void) { PhysPt temp=Sib(1);return temp+(PhysPt)Fetchbs();}
//static PhysPt EA_32_44_n(void) { return Sib(1)+Fetchbs();}
static PhysPt EA_32_45_n(void) { EA_SEG_SS return BaseSS+reg_ebp+(PhysPt)Fetchbs(); }
static PhysPt EA_32_46_n(void) { EA_SEG_DS return BaseDS+reg_esi+(PhysPt)Fetchbs(); }
static PhysPt EA_32_47_n(void) { EA_SEG_DS return BaseDS+reg_edi+(PhysPt)Fetchbs(); }

static PhysPt EA_32_80_n(void) { EA_SEG_DS return BaseDS+reg_eax+(PhysPt)Fetchds(); }
static PhysPt EA_32_81_n(void) { EA_SEG_DS return BaseDS+reg_ecx+(PhysPt)Fetchds(); }
static PhysPt EA_32_82_n(void) { EA_SEG_DS return BaseDS+reg_edx+(PhysPt)Fetchds(); }
static PhysPt EA_32_83_n(void) { EA_SEG_DS return BaseDS+reg_ebx+(PhysPt)Fetchds(); }
static PhysPt EA_32_84_n(void) { PhysPt temp=Sib(2);return temp+(PhysPt)Fetchds();}
//static PhysPt EA_32_84_n(void) { return Sib(2)+Fetchds();}
static PhysPt EA_32_85_n(void) { EA_SEG_SS return BaseSS+reg_ebp+(PhysPt)Fetchds(); }
static PhysPt EA_32_86_n(void) { EA_SEG_DS return BaseDS+reg_esi+(PhysPt)Fetchds(); }
static PhysPt EA_32_87_n(void) { EA_SEG_DS return BaseDS+reg_edi+(PhysPt)Fetchds(); }

static GetEAHandler EATable[512]={
/* 00 */
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
	EA_16_00_n,EA_16_01_n,EA_16_02_n,EA_16_03_n,EA_16_04_n,EA_16_05_n,EA_16_06_n,EA_16_07_n,
/* 01 */
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
	EA_16_40_n,EA_16_41_n,EA_16_42_n,EA_16_43_n,EA_16_44_n,EA_16_45_n,EA_16_46_n,EA_16_47_n,
/* 10 */
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
	EA_16_80_n,EA_16_81_n,EA_16_82_n,EA_16_83_n,EA_16_84_n,EA_16_85_n,EA_16_86_n,EA_16_87_n,
/* 11 These are illegal so make em nullptr */
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
/* 00 */
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
	EA_32_00_n,EA_32_01_n,EA_32_02_n,EA_32_03_n,EA_32_04_n,EA_32_05_n,EA_32_06_n,EA_32_07_n,
/* 01 */
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
	EA_32_40_n,EA_32_41_n,EA_32_42_n,EA_32_43_n,EA_32_44_n,EA_32_45_n,EA_32_46_n,EA_32_47_n,
/* 10 */
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
	EA_32_80_n,EA_32_81_n,EA_32_82_n,EA_32_83_n,EA_32_84_n,EA_32_85_n,EA_32_86_n,EA_32_87_n,
/* 11 These are illegal so make em nullptr */
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
	nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
};

/* NTS: Despite my theories about segment limit check overflow, Intel processors do range check properly
 *      BUT a segment limit of 0xFFFFFFFF disables the check entirely. To emulate this the range check
 *      for 32-bit addresses is done with 64-bit integers. The 0xFFFFFFFF check is only done AFTER the
 *      range check because a segment limit violation is uncommon compared to normal code execution.
 *
 *      Based on current Intel hardware so far, a segment limit 0xFFFFFFFF seems to completely disable
 *      segment limit checks, else, offset+size-1 > limit triggers a fault.
 *
 *      Guess: If 0xFFFFFFFF disables normal segment limit checks, then perhaps 0x00000000 disables
 *             expand-down segment limit checks?
 *
 *      TODO: The above is based on CURRENT Intel hardware, what does the 286 and 386 do? Perhaps the
 *            286 has a bug that allows WORD reads at FFFFh to circumvent segment limits? */

#define GetEADirect(sz)						\
	PhysPt eaa;						\
	if (TEST_PREFIX_ADDR)					\
		eaa=Fetchd();					\
	else							\
		eaa=Fetchw();					\
	if (do_seg_limits) {					\
		if (Segs.expanddown[core.base_val_ds]) {	\
			if (eaa <= SegLimit(core.base_val_ds)) {\
				if (SegLimit(core.base_val_ds) != 0) { \
					LOG(LOG_CPU,LOG_NORMAL)("Limit check %x <= %x (E)",(unsigned int)eaa,(unsigned int)SegLimit(core.base_val_ds)); \
					goto gp_fault;		\
				}				\
			}					\
			/* upper bound of an expand-down segment: FFFFFFFFh with the B bit set, else FFFFh */ \
			if (((uint64_t)eaa+(uint64_t)(sz)-1ULL) > CPU_SegExpandDownTop(core.base_val_ds)) { \
				LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 past the top (E)",(unsigned int)eaa,(unsigned int)sz); \
				goto gp_fault;			\
			}					\
		}						\
		else {						\
			if (((uint64_t)eaa+(uint64_t)(sz)-1ULL) > (uint64_t)SegLimit(core.base_val_ds)) { \
				if (SegLimit(core.base_val_ds) != EANoSegmentLimitMagic || CPU_SegLimitWrapFaults()) { \
					LOG(LOG_CPU,LOG_NORMAL)("Limit check %x+%x-1 = %x > %x",(unsigned int)eaa,(unsigned int)sz,(unsigned int)(eaa+(sz)-1U),(unsigned int)SegLimit(core.base_val_ds)); \
					goto gp_fault;		\
				}				\
			}					\
		}						\
	}							\
	EA_SEG_DS	/* LoadM and SaveM do the protected mode type checks */ \
	eaa += BaseDS;

