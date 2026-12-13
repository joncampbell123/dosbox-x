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

/* From flags.cpp (declared in lazyflags.h, which this core does not include). They set guest
 * flags in reg_flags: the generated code stores the live flags there before the call
 * (dyn_flags_gen_to_host) and loads them back after it (dyn_flags_host_to_gen). */
void P5_DivFlags(uint64_t n,uint64_t d,unsigned int bits);
uint8_t Flags_ShiftByte(uint8_t val,unsigned int count,bool left);
uint16_t Flags_DShiftWord(uint16_t dst,uint16_t src,unsigned int count,bool left);
void Flags_Mul(uint32_t val,unsigned int bits,bool sign);
void Flags_DivNonP5(uint32_t quo,uint32_t rem,unsigned int bits);
uint32_t Flags_DShiftDword(uint32_t dst,uint32_t src,unsigned int count,bool left);
uint32_t Flags_RotateCarry(uint32_t val,unsigned int count,unsigned int bits,bool left);

/* 8-bit SHL/SHR and 16-bit SHLD/SHRD with the normal core's flags (Pentium rules) */
static uint32_t dyn_helper_shlb(uint32_t val,uint32_t count) { return Flags_ShiftByte((uint8_t)val,count,true); }
static uint32_t dyn_helper_shrb(uint32_t val,uint32_t count) { return Flags_ShiftByte((uint8_t)val,count,false); }
static uint32_t dyn_helper_dshlw(uint32_t dst,uint32_t src,uint32_t count) { return Flags_DShiftWord((uint16_t)dst,(uint16_t)src,count,true); }
static uint32_t dyn_helper_dshrw(uint32_t dst,uint32_t src,uint32_t count) { return Flags_DShiftWord((uint16_t)dst,(uint16_t)src,count,false); }
/* 8/16-bit RCL/RCR by CL on cputypes before the Pentium (count 0 modulo 9/17 changes nothing) */
static uint32_t dyn_helper_rclb(uint32_t val,uint32_t count) { return Flags_RotateCarry(val,count,8,true); }
static uint32_t dyn_helper_rcrb(uint32_t val,uint32_t count) { return Flags_RotateCarry(val,count,8,false); }
static uint32_t dyn_helper_rclw(uint32_t val,uint32_t count) { return Flags_RotateCarry(val,count,16,true); }
static uint32_t dyn_helper_rcrw(uint32_t val,uint32_t count) { return Flags_RotateCarry(val,count,16,false); }
static uint32_t dyn_helper_dshld(uint32_t dst,uint32_t src,uint32_t count) { return Flags_DShiftDword(dst,src,count,true); }
static uint32_t dyn_helper_dshrd(uint32_t dst,uint32_t src,uint32_t count) { return Flags_DShiftDword(dst,src,count,false); }

/* One-operand MUL/IMUL with the normal core's flags, for cputypes other than pentium and
 * pentium_mmx (the host CPU's ZF/SF/PF differ from the normal core's rules) */
static void dyn_helper_mulb(uint32_t val,uint32_t sign) { Flags_Mul(val,8,sign != 0); }
static void dyn_helper_mulw(uint32_t val,uint32_t sign) { Flags_Mul(val,16,sign != 0); }
static void dyn_helper_muld(uint32_t val,uint32_t sign) { Flags_Mul(val,32,sign != 0); }

/* DIV/IDIV also set the undefined flags as the normal core does: the Pentium's (P5_DivFlags) on
 * pentium and pentium_mmx, Flags_DivNonP5 on the other cputypes. The decoder then loads them into
 * the host flags. */
static bool dyn_helper_divb(uint8_t val) {
	if (!val) return CPU_PrepareException(0,0);
	Bitu quo=reg_ax / val;
	uint8_t rem=(uint8_t)(reg_ax % val);
	uint8_t quo8=(uint8_t)(quo&0xff);
	if (quo>0xff) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) P5_DivFlags(reg_ax,val,8);
	else Flags_DivNonP5((uint32_t)quo8,rem,8);
	reg_ah=rem;
	reg_al=quo8;
	return false;
}

static bool dyn_helper_idivb(int8_t val) {
	if (!val) return CPU_PrepareException(0,0);
	Bits quo=(int16_t)reg_ax / val;
	int8_t rem=(int8_t)((int16_t)reg_ax % val);
	int8_t quo8s=(int8_t)(quo&0xff);
	if (quo!=(int16_t)quo8s) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5())
		P5_DivFlags((uint64_t)((int16_t)reg_ax < 0 ? -(int32_t)(int16_t)reg_ax : (int16_t)reg_ax),(uint64_t)(val < 0 ? -(int32_t)val : val),8);
	else Flags_DivNonP5((uint32_t)(uint8_t)quo8s,(uint32_t)(uint8_t)rem,8);
	reg_ah=rem;
	reg_al=quo8s;
	return false;
}

static bool dyn_helper_divw(uint16_t val) {
	if (!val) return CPU_PrepareException(0,0);
	uint32_t num=(((uint32_t)reg_dx)<<16)|reg_ax;
	uint32_t quo=num/val;
	uint16_t rem=(uint16_t)(num % val);
	uint16_t quo16=(uint16_t)(quo&0xffff);
	if (quo!=(uint32_t)quo16) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) P5_DivFlags(num,val,16);
	else Flags_DivNonP5(quo16,rem,16);
	reg_dx=rem;
	reg_ax=quo16;
	return false;
}

static bool dyn_helper_idivw(int16_t val) {
	if (!val) return CPU_PrepareException(0,0);
	int32_t num=(((uint32_t)reg_dx)<<16)|reg_ax;
	if (val==-1 && num==INT32_MIN) return CPU_PrepareException(0,0);	// the host's division would trap
	int32_t quo=num/val;
	int16_t rem=(int16_t)(num % val);
	int16_t quo16s=(int16_t)quo;
	if (quo!=(int32_t)quo16s) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5())
		P5_DivFlags((uint64_t)(num < 0 ? -(int64_t)num : (int64_t)num),(uint64_t)(val < 0 ? -(int32_t)val : val),16);
	else Flags_DivNonP5((uint32_t)(uint16_t)quo16s,(uint32_t)(uint16_t)rem,16);
	reg_dx=rem;
	reg_ax=quo16s;
	return false;
}

static bool dyn_helper_divd(uint32_t val) {
	if (!val) return CPU_PrepareException(0,0);
	uint64_t num=(((uint64_t)reg_edx)<<32)|reg_eax;
	uint64_t quo=num/val;
	uint32_t rem=(uint32_t)(num % val);
	uint32_t quo32=(uint32_t)(quo&0xffffffff);
	if (quo!=(uint64_t)quo32) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5()) P5_DivFlags(num,val,32);
	else Flags_DivNonP5(quo32,rem,32);
	reg_edx=rem;
	reg_eax=quo32;
	return false;
}

static bool dyn_helper_idivd(int32_t val) {
	if (!val) return CPU_PrepareException(0,0);
	int64_t num=(((uint64_t)reg_edx)<<32)|reg_eax;
	if (val==-1 && num==INT64_MIN) return CPU_PrepareException(0,0);	// the host's division would trap
	int64_t quo=num/val;
	int32_t rem=(int32_t)(num % val);
	int32_t quo32s=(int32_t)(quo&0xffffffff);
	if (quo!=(int64_t)quo32s) return CPU_PrepareException(0,0);
	if (CPU_IsPentiumP5())
		P5_DivFlags(num < 0 ? (uint64_t)0-(uint64_t)num : (uint64_t)num,(uint64_t)(val < 0 ? -(int64_t)val : (int64_t)val),32);
	else Flags_DivNonP5((uint32_t)quo32s,(uint32_t)rem,32);
	reg_edx=rem;
	reg_eax=quo32s;
	return false;
}
