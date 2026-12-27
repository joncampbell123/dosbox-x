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

switch (inst.code.load) {
/* General loading */
	case L_POPwRM:
		inst_op1_w = Pop_16();
		goto case_L_MODRM;
	case L_POPdRM:
		inst_op1_d = Pop_32();
		goto case_L_MODRM;
	case L_MODRM_NVM:
		if ((reg_flags & FLAG_VM) || !cpu.pmode) goto illegalopcode;
		goto case_L_MODRM;
	case L_MODRM_P6:
		/* Pentium Pro and later: CMOVcc, and 0F 18-1F hint/reserved NOPs (and PREFETCHh), whose ModRM
		 * operand is decoded but not accessed (the table entry has no load, op or save) */
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PPROSLOW) goto illegalopcode;
		goto case_L_MODRM;
	case L_MMX:
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
#if C_FPU
		if ((inst.entry & 0xffu) == 0x77u || (inst.entry & 0xffu) == 0x0eu) goto l_MMX;	/* EMMS and FEMMS have no ModR/M byte */
		if ((inst.entry & 0xffu) == 0x38u || (inst.entry & 0xffu) == 0x3au) {
			if (!CPU_HasSSE4()) goto illegalopcode;
			inst.opcode3=Fetchb();
		}
		goto case_L_MODRM;
l_MMX:
		switch (inst.entry & 0xffu) {
		#include "core_normal/prefix_0f_mmx.h"
		default:
			goto illegalopcode;
		}
		goto nextopcode;
#else
		goto illegalopcode;
#endif
case_L_MODRM:
	case L_MODRM:
		if (inst.code.op == O_FPU && FPU_CoprocessorException()) EXCEPTION(EXCEPTION_NM);
		inst.rm=Fetchb();
		inst.rm_index=(inst.rm >> 3) & 7;
		inst.rm_eai=inst.rm&07;
		inst.rm_mod=inst.rm>>6;
		/* Decode address of mod/rm if needed */
		if (inst.rm<0xc0) {
			if (!(inst.prefix & PREFIX_ADDR))
			#include "ea_lookup.h"
		}
		if (inst.code.op == O_FPU) break;	/* the FPU loads its operand, "extra" is the operand size */
#if C_FPU
		if (inst.code.load == L_MMX) goto l_MMX;
#endif
l_MODRMswitch:
		switch (inst.code.extra) {	
/* Byte */
		case M_Ib:
			inst_op1_d=Fetchb();
			break;
		case M_Ebx:
			if (inst.rm<0xc0) inst_op1_ds=(int8_t)LoadMb(inst.rm_eaa);
			else inst_op1_ds=(int8_t)reg_8(inst.rm_eai);
			break;
		case M_EbIb:
			inst_op2_d=Fetchb();
		case M_Eb:
			if (inst.rm<0xc0) inst_op1_d=LoadMb(inst.rm_eaa);
			else inst_op1_d=reg_8(inst.rm_eai);
			break;
		case M_EbGb:
			if (inst.rm<0xc0) inst_op1_d=LoadMb(inst.rm_eaa);
			else inst_op1_d=reg_8(inst.rm_eai);
			inst_op2_d=reg_8(inst.rm_index);
			break;
		case M_GbEb:
			if (inst.rm<0xc0) inst_op2_d=LoadMb(inst.rm_eaa);
			else inst_op2_d=reg_8(inst.rm_eai);
		case M_Gb:
			inst_op1_d=reg_8(inst.rm_index);;
			break;
/* Word */
		case M_Iw:
			inst_op1_d=Fetchw();
			break;
		case M_EwxGwx:
			inst_op2_ds=(int16_t)reg_16(inst.rm_index);
			goto l_M_Ewx;
		case M_EwxIbx:
			inst_op2_ds=Fetchbs();
			goto l_M_Ewx;
		case M_EwxIwx:
			inst_op2_ds=Fetchws();
l_M_Ewx:		
		case M_Ewx:
			if (inst.rm<0xc0) inst_op1_ds=(int16_t)LoadMw(inst.rm_eaa);
			else inst_op1_ds=(int16_t)reg_16(inst.rm_eai);
			break;
		case M_EwIb:
			inst_op2_d=Fetchb();
			goto l_M_Ew;
		case M_EwIbx:
			inst_op2_ds=Fetchbs();
			goto l_M_Ew;		
		case M_EwIw:
			inst_op2_d=Fetchw();
			goto l_M_Ew;
		case M_EwGwCL:
			inst_imm_d=reg_cl;
			goto l_M_EwGw;
		case M_EwGwIb:
			inst_imm_d=Fetchb();
			goto l_M_EwGw;
		case M_EwGwt:
			inst_op2_d=reg_16(inst.rm_index);
			AddBitOffset((uint32_t)(((int16_t)inst_op2_d >> 4) * 2));
			goto l_M_Ew;
l_M_EwGw:			
		case M_EwGw:
			inst_op2_d=reg_16(inst.rm_index);
l_M_Ew:
		case M_Ew:
			if (inst.rm<0xc0) inst_op1_d=LoadMw(inst.rm_eaa);
			else inst_op1_d=reg_16(inst.rm_eai);
			break;
		case M_GwEw:
			if (inst.rm<0xc0) inst_op2_d=LoadMw(inst.rm_eaa);
			else inst_op2_d=reg_16(inst.rm_eai);
		case M_Gw:
			inst_op1_d=reg_16(inst.rm_index);;
			break;
/* DWord */
		case M_Id:
			inst_op1_d=Fetchd();
			break;
		case M_EdxGdx:
			inst_op2_ds=(int32_t)reg_32(inst.rm_index);
		case M_Edx:
			if (inst.rm<0xc0) inst_op1_d=(uint32_t)((int32_t)LoadMd(inst.rm_eaa));
			else inst_op1_d=(uint32_t)((int32_t)reg_32(inst.rm_eai));
			break;
		case M_EdIb:
			inst_op2_d=Fetchb();
			goto l_M_Ed;
		case M_EdIbx:
			inst_op2_ds=Fetchbs();
			goto l_M_Ed;
		case M_EdId:
			inst_op2_d=Fetchd();
			goto l_M_Ed;			
		case M_EdGdCL:
			inst_imm_d=reg_cl;
			goto l_M_EdGd;
		case M_EdGdt:
			inst_op2_d=reg_32(inst.rm_index);
			AddBitOffset((uint32_t)(((int32_t)inst_op2_d >> 5) * 4));
			goto l_M_Ed;
		case M_EdGdIb:
			inst_imm_d=Fetchb();
			goto l_M_EdGd;
l_M_EdGd:
		case M_EdGd:
			inst_op2_d=reg_32(inst.rm_index);
l_M_Ed:
		case M_Ed:
			if (inst.rm<0xc0) inst_op1_d=LoadMd(inst.rm_eaa);
			else inst_op1_d=reg_32(inst.rm_eai);
			break;
		case M_GdEd:
			if (inst.rm<0xc0) inst_op2_d=LoadMd(inst.rm_eaa);
			else inst_op2_d=reg_32(inst.rm_eai);
		case M_Gd:
			inst_op1_d=reg_32(inst.rm_index);
			break;
/* Others */		

		case M_SEG:
			//TODO Check for limit
			inst_op1_d=SegValue((SegNames)inst.rm_index);
			break;
		case M_Efw:
			if (inst.rm>=0xc0) goto illegalopcode;
			inst_op1_d=LoadMw(inst.rm_eaa);
			inst_op2_d=LoadMw(inst.rm_eaa+2);
			break;
		case M_Efd:
			if (inst.rm>=0xc0) goto illegalopcode;
			inst_op1_d=LoadMd(inst.rm_eaa);
			inst_op2_d=LoadMw(inst.rm_eaa+4);
			break;
		case M_EA:
			if (inst.rm>=0xc0) goto illegalopcode;
			inst_op1_d=inst.rm_off;
			break;
		case M_POPw:
			inst_op1_d = Pop_16();
			break;
		case M_POPd:
			inst_op1_d = Pop_32();
			break;
		/* 0F 00 and 0F 01: only some of the instructions read their operand (INVLPG [address] must not) */
		case M_GRP6:	/* LLDT, LTR, VERR, VERW */
			if (inst.rm_index>=2 && inst.rm_index<=5) goto l_M_Ew;
			break;
		case M_GRP7:	/* LMSW */
			if (inst.rm_index==6) goto l_M_Ew;
			break;
		case M_GRP:
			inst.code=Groups[inst.code.op][inst.rm_index];
			if (!inst.code.extra) goto illegalopcode;	/* undefined: FE /2-6, FF /7, 0F BA /0-3 */
			goto l_MODRMswitch;
		case M_SHIFT_Ib:
			inst_op2_d = Fetchb() & 0x1f;
			inst.code=Groups[inst.code.op][inst.rm_index];
			if (!inst_op2_d) {		/* count 0: flags unchanged, but memory is still written */
				if (inst.rm>=0xc0) goto nextopcode;
				inst.code.op=0;
			}
			goto l_MODRMswitch;
		case M_SHIFT_CL:
			inst_op2_d = reg_cl & 0x1f;
			inst.code=Groups[inst.code.op][inst.rm_index];
			if (!inst_op2_d) {		/* count 0: flags unchanged, but memory is still written */
				if (inst.rm>=0xc0) goto nextopcode;
				inst.code.op=0;
			}
			goto l_MODRMswitch;
		case M_SHIFT_1:
			inst_op2_d=1;
			inst.code=Groups[inst.code.op][inst.rm_index];
			goto l_MODRMswitch;
		case 0:
			break;
		default:
			LOG(LOG_CPU,LOG_ERROR)("MODRM:Unhandled load %d entry %lx",inst.code.extra,(unsigned long)inst.entry);
			break;
		}
		break;
	case L_POPw:
		inst_op1_d = Pop_16();
		break;
	case L_POPd:
		inst_op1_d = Pop_32();
		break;
	case L_POPfw:
		inst_op1_d = Pop_16();
		inst_op2_d = Pop_16();
		break;
	case L_POPfd:
		inst_op1_d = Pop_32();
		inst_op2_d = Pop_16();
		break;
	case L_Ib:
		inst_op1_d=Fetchb();
		break;
	case L_Ibx:
		inst_op1_ds=Fetchbs();
		break;
	case L_Iw:
		inst_op1_d=Fetchw();
		break;
	case L_Iwx:
		inst_op1_ds=Fetchws();
		break;
	case L_Idx:
	case L_Id:
		inst_op1_d=Fetchd();
		break;
	case L_Ifw:
		inst_op1_d=Fetchw();
		inst_op2_d=Fetchw();
		break;
	case L_Ifd:
		inst_op1_d=Fetchd();
		inst_op2_d=Fetchw();
		break;
/* Direct load of registers */
	case L_REGbIb:
		inst_op2_d=Fetchb();
	case L_REGb:
		inst_op1_d=reg_8(inst.code.extra);
		break;
	case L_REGwIw:
		inst_op2_d=Fetchw();
	case L_REGw:
		inst_op1_d=reg_16(inst.code.extra);
		break;
	case L_REGdId:
		inst_op2_d=Fetchd();
	case L_REGd:
		inst_op1_d=reg_32(inst.code.extra);
		break;
	case L_SEG:
		inst_op1_d=SegValue((SegNames)inst.code.extra);
		break;
/* Depending on addressize */
	case L_OP:
		if (inst.prefix & PREFIX_ADDR) {
			inst.rm_eaa=Fetchd();
		} else {
			inst.rm_eaa=Fetchw();
		}
		if (inst.prefix & PREFIX_SEG) {
			inst.rm_eaa+=inst.seg.base;
			inst.rm_seg=inst.seg.idx;
		} else {
			inst.rm_eaa+=SegBase(ds);
			inst.rm_seg=(uint8_t)ds;
		}
		break;
	/* Special cases */
	case L_DOUBLE:
		inst.entry|=0x100;
		goto restartopcode;
	case L_PRESEG:
		inst.prefix|=PREFIX_SEG;
		inst.seg.base=SegBase((SegNames)inst.code.extra);
		inst.seg.idx=(uint8_t)inst.code.extra;
		goto restartopcode;
	case L_PREREPNE:
		inst.prefix|=PREFIX_REP;
		inst.repz=false;
		inst.opt_prefix=MP_F2;
		goto restartopcode;
	case L_PREREP:
		inst.prefix|=PREFIX_REP;
		inst.repz=true;
		inst.opt_prefix=MP_F3;
		goto restartopcode;
	case L_PREOP:
		if (inst.opt_prefix != MP_F2 && inst.opt_prefix != MP_F3) inst.opt_prefix=MP_66;	/* those count more, in any order */
		inst.entry=(cpu.code.big ^ 1u) * 0x200u;
		goto restartopcode;
	case L_PREADD:
		inst.prefix=(inst.prefix & ~1u) | (cpu.code.big ^ 1u);
		goto restartopcode;
	case L_VAL:
		inst_op1_d=inst.code.extra;
		break;
	case L_INTO:
		if (!get_OF()) goto nextopcode;
		inst_op1_d=4;
		break;
	case D_IRETw:
		CPU_IRET(false,GetIP());
		if (GETFLAG(IF) && PIC_IRQCheck) {
			return CBRET_NONE;
		}
		continue;
	case D_IRETd:
		CPU_IRET(true,GetIP());
		if (GETFLAG(IF) && PIC_IRQCheck) 
			return CBRET_NONE;
		continue;
	case D_RETFwIw:
		{
			Bitu words=Fetchw();
			FillFlags();	
			CPU_RET(false,words,GetIP());
			continue;
		}
	case D_RETFw:
		FillFlags();
		CPU_RET(false,0,GetIP());
		continue;
	case D_RETFdIw:
		{
			Bitu words=Fetchw();
			FillFlags();	
			CPU_RET(true,words,GetIP());
			continue;
		}
	case D_RETFd:
		FillFlags();
		CPU_RET(true,0,GetIP());
		continue;
/* Direct operations */
	case L_STRING:
		#include "string.h"
		goto nextopcode;
	case D_PUSHAw:
		if (CPU_ArchitectureType<CPU_ARCHTYPE_80186) goto illegalopcode;
		{
			try {
				uint16_t old_sp = (CPU_ArchitectureType >= CPU_ARCHTYPE_286 ? reg_sp : (reg_sp-10));
				Push_16(reg_ax);Push_16(reg_cx);Push_16(reg_dx);Push_16(reg_bx);
				Push_16(old_sp);Push_16(reg_bp);Push_16(reg_si);Push_16(reg_di);
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				LOG_MSG("PUSHA interrupted by page fault");
				reg_esp = old_esp;
				throw;
			}
		} goto nextopcode;
	case D_PUSHAd:
		{
			try {
				uint32_t tmpesp = reg_esp;
				Push_32(reg_eax);Push_32(reg_ecx);Push_32(reg_edx);Push_32(reg_ebx);
				Push_32(tmpesp);Push_32(reg_ebp);Push_32(reg_esi);Push_32(reg_edi);
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				LOG_MSG("PUSHAD interrupted by page fault");
				reg_esp = old_esp;
				throw;
			}
		} goto nextopcode;
	case D_POPAw:
		if (CPU_ArchitectureType<CPU_ARCHTYPE_80186) goto illegalopcode;
		{
			try {
				reg_di=Pop_16();reg_si=Pop_16();reg_bp=Pop_16();Pop_16();//Don't save SP
				reg_bx=Pop_16();reg_dx=Pop_16();reg_cx=Pop_16();reg_ax=Pop_16();
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				LOG_MSG("POPA interrupted by page fault");
				reg_esp = old_esp;
				throw;
			}
		} goto nextopcode;
	case D_POPAd:
		{
			try {
				reg_edi=Pop_32();reg_esi=Pop_32();reg_ebp=Pop_32();Pop_32();//Don't save ESP
				reg_ebx=Pop_32();reg_edx=Pop_32();reg_ecx=Pop_32();reg_eax=Pop_32();
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				LOG_MSG("POPAD interrupted by page fault");
				reg_esp = old_esp;
				throw;
			}
		} goto nextopcode;
	case D_POPSEGw:
		if (CPU_PopSeg((SegNames)inst.code.extra,false)) RunException();
		goto nextopcode;
	case D_POPSEGd:
		if (CPU_PopSeg((SegNames)inst.code.extra,true)) RunException();
		goto nextopcode;
	case D_SETALC:
		reg_al = get_CF() ? 0xFF : 0;
		goto nextopcode;
	case D_XLAT:
		if (inst.prefix & PREFIX_SEG) {
			if (inst.prefix & PREFIX_ADDR) {
				reg_al=LoadMb(inst.seg.base+(uint32_t)(reg_ebx+reg_al));
			} else {
				reg_al=LoadMb(inst.seg.base+(uint16_t)(reg_bx+reg_al));
			}
		} else {
			if (inst.prefix & PREFIX_ADDR) {
				reg_al=LoadMb(SegBase(ds)+(uint32_t)(reg_ebx+reg_al));
			} else {
				reg_al=LoadMb(SegBase(ds)+(uint16_t)(reg_bx+reg_al));
			}
		}
		goto nextopcode;
	case D_CBW:
		reg_ax=(uint16_t)((int8_t)reg_al);
		goto nextopcode;
	case D_CWDE:
		reg_eax=(uint32_t)((int16_t)reg_ax);
		goto nextopcode;
	case D_CWD:
		if (reg_ax & 0x8000) reg_dx=0xffff;
		else reg_dx=0;
		goto nextopcode;
	case D_CDQ:
		if (reg_eax & 0x80000000) reg_edx=0xffffffff;
		else reg_edx=0;
		goto nextopcode;
	case D_CLI:
		if (CPU_CLI()) RunException();
		goto nextopcode;
	case D_STI:
		{
			const bool if_before=GETFLAG(IF)!=0;
			if (CPU_STI()) RunException();
			if (CPU_STI_SliceEnd(if_before)) {
				// the next instruction runs before an interrupt
				CPU_CycleLeft+=CPU_Cycles-1;
				CPU_Cycles=1;
			}
		}
		goto nextopcode;
	case D_STC:
		FillFlags();SETFLAGBIT(CF,true);
		goto nextopcode;
	case D_CLC:
		FillFlags();SETFLAGBIT(CF,false);
		goto nextopcode;
	case D_CMC:
		FillFlags();
		SETFLAGBIT(CF,!(reg_flags & FLAG_CF));
		goto nextopcode;
	case D_CLD:
		SETFLAGBIT(DF,false);
		cpu.direction=1;
		goto nextopcode;
	case D_STD:
		SETFLAGBIT(DF,true);
		cpu.direction=-1;
		goto nextopcode;
	case D_PUSHF:
		if (CPU_PUSHF(inst.code.extra)) RunException();
		goto nextopcode;
	case D_POPF:
		if (CPU_POPF(inst.code.extra)) RunException();
		if (GETFLAG(IF) && PIC_IRQCheck) {
			SaveIP();
			return CBRET_NONE;
		}
		goto nextopcode;
	case D_SAHF:
		SETFLAGSb(reg_ah);
		goto nextopcode;
	case D_LAHF:
		FillFlags();
		reg_ah=reg_flags&0xff;
		goto nextopcode;
	case D_WAIT:
		if (FPU_WaitException()) EXCEPTION(EXCEPTION_NM);
#if C_FPU
		if (FPU_NumericException()) RunException();
#endif
		goto nextopcode;
	case D_NOP:
		goto nextopcode;
	case D_LOCK:
		if (CPU_ArchitectureType >= CPU_ARCHTYPE_80186 &&
			!CPU_LockPrefixValid(inst.cseip, LockPrefixRead))
			EXCEPTION(EXCEPTION_UD);
		goto restartopcode;
	case D_ENTERw:
		{
			Bitu bytes=Fetchw();
			Bitu level=Fetchb();
			CPU_ENTER(false,bytes,level);
			goto nextopcode;
		}
	case D_ENTERd:
		{
			Bitu bytes=Fetchw();
			Bitu level=Fetchb();
			CPU_ENTER(true,bytes,level);
			goto nextopcode;
		}
	case D_LEAVEw:
		{
			reg_esp &= cpu.stack.notmask;
			reg_esp |= reg_ebp&cpu.stack.mask;
			try {
				reg_bp = Pop_16();
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				reg_esp = old_esp;
				throw;
			}
		} goto nextopcode;
	case D_LEAVEd:
		{
			reg_esp &= cpu.stack.notmask;
			reg_esp |= reg_ebp&cpu.stack.mask;
			try {
				reg_ebp = Pop_32();
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				reg_esp = old_esp;
				throw;
			}
		} goto nextopcode;
	case D_DAA:
		DAA();
		goto nextopcode;
	case D_DAS:
		DAS();
		goto nextopcode;
	case D_AAA:
		AAA();
		goto nextopcode;
	case D_AAS:
		AAS();
		goto nextopcode;
	case D_CPUID:
		if (!CPU_CPUID()) goto illegalopcode;
		goto nextopcode;
	case D_HLT:
		if (cpu.pmode && cpu.cpl) EXCEPTION(EXCEPTION_GP);
		FillFlags();
		CPU_HLT(GetIP());
		return CBRET_NONE;
	case D_CLTS:
		if (cpu.pmode && cpu.cpl) EXCEPTION(EXCEPTION_GP);
		cpu.cr0&=(~CR0_TASKSWITCH);
		goto nextopcode;
	case D_ICEBP:
		CPU_SW_Interrupt_NoIOPLCheck(1,GetIP());
		continue;
	case D_RDTSC: {
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PENTIUM) goto illegalopcode;
		if ((cpu.cr4 & 4u) && cpu.pmode && cpu.cpl) EXCEPTION(EXCEPTION_GP); /* CR4.TSD */
		const int64_t tsc=CPU_RDTSC();
		reg_edx=(uint32_t)(tsc>>32);
		reg_eax=(uint32_t)(tsc&0xffffffff);
		break;
		}
	case D_RDMSR:
	case D_WRMSR:
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PENTIUM) goto illegalopcode;
		/* #UD if the CPU has no MSRs ("enable msr" off), #GP(0) outside ring 0 (V86 mode included)
		 * and for an MSR the CPU does not have */
		if (!enable_msr) goto illegalopcode;
		if (cpu.pmode && cpu.cpl) EXCEPTION(EXCEPTION_GP);
		if (!(inst.code.load == D_RDMSR ? CPU_RDMSR() : CPU_WRMSR())) EXCEPTION(EXCEPTION_GP);
		goto nextopcode;
	case D_INVD:	/* and WBINVD */
		if (CPU_ArchitectureType<CPU_ARCHTYPE_486OLD) goto illegalopcode;
		if (cpu.pmode && cpu.cpl) EXCEPTION(EXCEPTION_GP);
		goto nextopcode;
	case D_RDPMC:
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PMMXSLOW) goto illegalopcode;
		if (!CPU_RDPMC()) EXCEPTION(EXCEPTION_GP);
		goto nextopcode;
	case D_SYSENTER:
	case D_SYSEXIT:
		if (CPU_ArchitectureType<CPU_ARCHTYPE_PENTIUMII || !enable_syscall) goto illegalopcode;
		if (!(inst.code.load == D_SYSENTER ? CPU_SYSENTER() : CPU_SYSEXIT())) EXCEPTION(EXCEPTION_GP);
		continue;	/* they set EIP */
	case D_SYSCALL:
		if (!CPU_HasSYSCALL() || !CPU_SYSCALL((uint32_t)(inst.cseip-SegBase(cs)))) goto illegalopcode;
		continue;
	case D_SYSRET:
		if (!CPU_HasSYSCALL()) goto illegalopcode;
		switch (CPU_SYSRET()) {
			case 0: goto illegalopcode;
			case -1: EXCEPTION(EXCEPTION_GP);
		}
		continue;
	default:
		LOG(LOG_CPU,LOG_ERROR)("LOAD:Unhandled code %d opcode %lx",inst.code.load,(unsigned long)inst.entry);
		goto illegalopcode;
}
