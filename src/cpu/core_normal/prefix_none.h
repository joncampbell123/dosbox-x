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

	CASE_B(0x00)												/* ADD Eb,Gb */
		RMEbGb(ADDB);break;
	CASE_W(0x01)												/* ADD Ew,Gw */
		RMEwGw(ADDW);break;	
	CASE_B(0x02)												/* ADD Gb,Eb */
		RMGbEb(ADDB);break;
	CASE_W(0x03)												/* ADD Gw,Ew */
		RMGwEw(ADDW);break;
	CASE_B(0x04)												/* ADD AL,Ib */
		ALIb(ADDB);break;
	CASE_W(0x05)												/* ADD AX,Iw */
		AXIw(ADDW);break;
	CASE_W(0x06)												/* PUSH ES */		
		Push_16(SegValue(es));break;
	CASE_W(0x07)												/* POP ES */
		STACK_POP_CHECK_286(1);
		if (CPU_PopSeg(es,false)) RUNEXCEPTION();
		break;
	CASE_B(0x08)												/* OR Eb,Gb */
		RMEbGb(ORB);break;
	CASE_W(0x09)												/* OR Ew,Gw */
		RMEwGw(ORW);break;
	CASE_B(0x0a)												/* OR Gb,Eb */
		RMGbEb(ORB);break;
	CASE_W(0x0b)												/* OR Gw,Ew */
		RMGwEw(ORW);break;
	CASE_B(0x0c)												/* OR AL,Ib */
		ALIb(ORB);break;
	CASE_W(0x0d)												/* OR AX,Iw */
		AXIw(ORW);break;
	CASE_W(0x0e)												/* PUSH CS */		
		Push_16(SegValue(cs));break;
	CASE_B(0x0f)												/* 2 byte opcodes*/
#if CPU_CORE == CPU_ARCHTYPE_8086
	/* 8086 emulation: treat as "POP CS" */
	SAVEIP;
	if (CPU_PopSeg(cs,false)) RUNEXCEPTION();
	goto skip_saveip;
#else
#  if CPU_CORE == CPU_ARCHTYPE_286
	/* try not to slow down 386+ emulation with a check for 186 every time we hit an opcode starting with 0x0F,
	 * do this check only for the 80186 and 286 emulation provided by normal/prefetch 286 core code. */
        if (CPU_ArchitectureType < CPU_ARCHTYPE_286)
            goto illegal_opcode;
#  endif

        core.opcode_index|=OPCODE_0F;
        goto restart_opcode;
        break;
#endif
	CASE_B(0x10)												/* ADC Eb,Gb */
		RMEbGb(ADCB);break;
	CASE_W(0x11)												/* ADC Ew,Gw */
		RMEwGw(ADCW);break;	
	CASE_B(0x12)												/* ADC Gb,Eb */
		RMGbEb(ADCB);break;
	CASE_W(0x13)												/* ADC Gw,Ew */
		RMGwEw(ADCW);break;
	CASE_B(0x14)												/* ADC AL,Ib */
		ALIb(ADCB);break;
	CASE_W(0x15)												/* ADC AX,Iw */
		AXIw(ADCW);break;
	CASE_W(0x16)												/* PUSH SS */		
		Push_16(SegValue(ss));break;
	CASE_W(0x17)												/* POP SS */
		STACK_POP_CHECK_286(1);
		if (CPU_PopSeg(ss,false)) RUNEXCEPTION();
		CPU_Cycles++; //Always do another instruction
		break;
	CASE_B(0x18)												/* SBB Eb,Gb */
		RMEbGb(SBBB);break;
	CASE_W(0x19)												/* SBB Ew,Gw */
		RMEwGw(SBBW);break;
	CASE_B(0x1a)												/* SBB Gb,Eb */
		RMGbEb(SBBB);break;
	CASE_W(0x1b)												/* SBB Gw,Ew */
		RMGwEw(SBBW);break;
	CASE_B(0x1c)												/* SBB AL,Ib */
		ALIb(SBBB);break;
	CASE_W(0x1d)												/* SBB AX,Iw */
		AXIw(SBBW);break;
	CASE_W(0x1e)												/* PUSH DS */		
		Push_16(SegValue(ds));break;
	CASE_W(0x1f)												/* POP DS */
		STACK_POP_CHECK_286(1);
		if (CPU_PopSeg(ds,false)) RUNEXCEPTION();
		break;
	CASE_B(0x20)												/* AND Eb,Gb */
		RMEbGb(ANDB);break;
	CASE_W(0x21)												/* AND Ew,Gw */
		RMEwGw(ANDW);break;	
	CASE_B(0x22)												/* AND Gb,Eb */
		RMGbEb(ANDB);break;
	CASE_W(0x23)												/* AND Gw,Ew */
		RMGwEw(ANDW);break;
	CASE_B(0x24)												/* AND AL,Ib */
		ALIb(ANDB);break;
	CASE_W(0x25)												/* AND AX,Iw */
		AXIw(ANDW);break;
	CASE_B(0x26)												/* SEG ES: */
		DO_PREFIX_SEG(es);break;
	CASE_B(0x27)												/* DAA */
		DAA();break;
	CASE_B(0x28)												/* SUB Eb,Gb */
		RMEbGb(SUBB);break;
	CASE_W(0x29)												/* SUB Ew,Gw */
		RMEwGw(SUBW);break;
	CASE_B(0x2a)												/* SUB Gb,Eb */
		RMGbEb(SUBB);break;
	CASE_W(0x2b)												/* SUB Gw,Ew */
		RMGwEw(SUBW);break;
	CASE_B(0x2c)												/* SUB AL,Ib */
		ALIb(SUBB);break;
	CASE_W(0x2d)												/* SUB AX,Iw */
		AXIw(SUBW);break;
	CASE_B(0x2e)												/* SEG CS: */
		DO_PREFIX_SEG(cs);break;
	CASE_B(0x2f)												/* DAS */
		DAS();break;  
	CASE_B(0x30)												/* XOR Eb,Gb */
		RMEbGb(XORB);break;
	CASE_W(0x31)												/* XOR Ew,Gw */
		RMEwGw(XORW);break;	
	CASE_B(0x32)												/* XOR Gb,Eb */
		RMGbEb(XORB);break;
	CASE_W(0x33)												/* XOR Gw,Ew */
		RMGwEw(XORW);break;
	CASE_B(0x34)												/* XOR AL,Ib */
		ALIb(XORB);break;
	CASE_W(0x35)												/* XOR AX,Iw */
		AXIw(XORW);break;
	CASE_B(0x36)												/* SEG SS: */
		DO_PREFIX_SEG(ss);break;
	CASE_B(0x37)												/* AAA */
		AAA();break;  
	CASE_B(0x38)												/* CMP Eb,Gb */
		RMEbGb(CMPB);break;
	CASE_W(0x39)												/* CMP Ew,Gw */
		RMEwGw(CMPW);break;
	CASE_B(0x3a)												/* CMP Gb,Eb */
		RMGbEb(CMPB);break;
	CASE_W(0x3b)												/* CMP Gw,Ew */
		RMGwEw(CMPW);break;
	CASE_B(0x3c)												/* CMP AL,Ib */
		ALIb(CMPB);break;
	CASE_W(0x3d)												/* CMP AX,Iw */
		AXIw(CMPW);break;
	CASE_B(0x3e)												/* SEG DS: */
		DO_PREFIX_SEG(ds);break;
	CASE_B(0x3f)												/* AAS */
		AAS();break;
	CASE_W(0x40)												/* INC AX */
		INCW(reg_ax,LoadRw,SaveRw);break;
	CASE_W(0x41)												/* INC CX */
		INCW(reg_cx,LoadRw,SaveRw);break;
	CASE_W(0x42)												/* INC DX */
		INCW(reg_dx,LoadRw,SaveRw);break;
	CASE_W(0x43)												/* INC BX */
		INCW(reg_bx,LoadRw,SaveRw);break;
	CASE_W(0x44)												/* INC SP */
		INCW(reg_sp,LoadRw,SaveRw);break;
	CASE_W(0x45)												/* INC BP */
		INCW(reg_bp,LoadRw,SaveRw);break;
	CASE_W(0x46)												/* INC SI */
		INCW(reg_si,LoadRw,SaveRw);break;
	CASE_W(0x47)												/* INC DI */
		INCW(reg_di,LoadRw,SaveRw);break;
	CASE_W(0x48)												/* DEC AX */
		DECW(reg_ax,LoadRw,SaveRw);break;
	CASE_W(0x49)												/* DEC CX */
  		DECW(reg_cx,LoadRw,SaveRw);break;
	CASE_W(0x4a)												/* DEC DX */
		DECW(reg_dx,LoadRw,SaveRw);break;
	CASE_W(0x4b)												/* DEC BX */
		DECW(reg_bx,LoadRw,SaveRw);break;
	CASE_W(0x4c)												/* DEC SP */
		DECW(reg_sp,LoadRw,SaveRw);break;
	CASE_W(0x4d)												/* DEC BP */
		DECW(reg_bp,LoadRw,SaveRw);break;
	CASE_W(0x4e)												/* DEC SI */
		DECW(reg_si,LoadRw,SaveRw);break;
	CASE_W(0x4f)												/* DEC DI */
		DECW(reg_di,LoadRw,SaveRw);break;
	CASE_W(0x50)												/* PUSH AX */
		Push_16(reg_ax);break;
	CASE_W(0x51)												/* PUSH CX */
		Push_16(reg_cx);break;
	CASE_W(0x52)												/* PUSH DX */
		Push_16(reg_dx);break;
	CASE_W(0x53)												/* PUSH BX */
		Push_16(reg_bx);break;
	CASE_W(0x54)												/* PUSH SP */
		if (CPU_ArchitectureType >= CPU_ARCHTYPE_286)
			Push_16(reg_sp);
		else /* 8086 decrements SP then pushes it */
			Push_16(reg_sp-2u);
		break;
	CASE_W(0x55)												/* PUSH BP */
		Push_16(reg_bp);break;
	CASE_W(0x56)												/* PUSH SI */
		Push_16(reg_si);break;
	CASE_W(0x57)												/* PUSH DI */
		Push_16(reg_di);break;
	CASE_W(0x58)												/* POP AX */
		reg_ax=Pop_16();break;
	CASE_W(0x59)												/* POP CX */
		reg_cx=Pop_16();break;
	CASE_W(0x5a)												/* POP DX */
		reg_dx=Pop_16();break;
	CASE_W(0x5b)												/* POP BX */
		reg_bx=Pop_16();break;
	CASE_W(0x5c)												/* POP SP */
		reg_sp=Pop_16();break;
	CASE_W(0x5d)												/* POP BP */
		reg_bp=Pop_16();break;
	CASE_W(0x5e)												/* POP SI */
		reg_si=Pop_16();break;
	CASE_W(0x5f)												/* POP DI */
		reg_di=Pop_16();break;
	CASE_W(0x60)												/* PUSHA */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_O); break; /* alias of 0x70, jo. see also [http://www.os2museum.com/wp/undocumented-8086-opcodes/] */
#else
		{
			uint32_t old_esp = reg_esp;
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
			catch (...) { /* the stack limit */
				reg_esp = old_esp;
				throw;
			}
		} break;
#endif
	CASE_W(0x61)												/* POPA */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NO); break; /* alias of 0x71, jno */
#else
		{
			uint32_t old_esp = reg_esp;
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
			catch (...) { /* the stack limit */
				reg_esp = old_esp;
				throw;
			}
		} break;
#endif
	CASE_W(0x62)												/* BOUND */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_B); break; /* alias of 0x72, jb */
#else
		{
			int16_t bound_min, bound_max;
			GetRMrw;
			if (rm < 0xc0) { // r/m = memory
				GetEAa;
				bound_min=(int16_t)LoadMw(eaa);
				bound_max=(int16_t)LoadMw(EASecondWord(eaa));
				if ( (((int16_t)*rmrw) < bound_min) || (((int16_t)*rmrw) > bound_max) ) {
					EXCEPTION(5);
				}
			}
			else { // r/m = register, which is an illegal encoding
				goto illegal_opcode;
			}
		}
		break;
#endif
	CASE_W(0x63)												/* ARPL Ew,Rw */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NB); break; /* alias of 0x73, jnb */
#endif
#if CPU_CORE == CPU_ARCHTYPE_286
        if (CPU_ArchitectureType < CPU_ARCHTYPE_286) goto illegal_opcode;
        else
#endif
#if CPU_CORE >= CPU_ARCHTYPE_286
		{
			if ((reg_flags & FLAG_VM) || (!cpu.pmode)) goto illegal_opcode;
			GetRMrw;
			if (rm >= 0xc0 ) {
				GetEArw;Bitu new_sel=*earw;
				CPU_ARPL(new_sel,*rmrw);
				*earw=(uint16_t)new_sel;
			} else {
				GetEAa;Bitu new_sel=LoadMw(eaa);
				CPU_ARPL(new_sel,*rmrw);
				if (GETFLAG(ZF)) SaveMw(eaa,(uint16_t)new_sel);	/* no write if it does not change */
			}
		}
		break;
#endif
	CASE_B(0x64)												/* SEG FS: */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_Z); break; /* alias of 0x74, jz */
#endif
#if CPU_CORE == CPU_ARCHTYPE_286
        goto illegal_opcode;
#endif
#if CPU_CORE >= CPU_ARCHTYPE_386
		DO_PREFIX_SEG(fs);break;
#endif
	CASE_B(0x65)												/* SEG GS: */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NZ); break; /* alias of 0x75, jnz */
#endif
#if CPU_CORE == CPU_ARCHTYPE_286
        goto illegal_opcode;
#endif
#if CPU_CORE >= CPU_ARCHTYPE_386
		DO_PREFIX_SEG(gs);break;
#endif

	CASE_B(0x66)												/* Operand Size Prefix (386+) */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_BE); break; /* alias of 0x76, jbe */
#endif
#if CPU_CORE == CPU_ARCHTYPE_286
        goto illegal_opcode;
#endif
#if CPU_CORE >= CPU_ARCHTYPE_386
		if (last_prefix != MP_F2 && last_prefix != MP_F3) REMEMBER_PREFIX(MP_66); /* those count more, in any order */
		core.opcode_index=(cpu.code.big^0x1u)*0x200u;
		goto restart_opcode;
#endif
	CASE_B(0x67)												/* Address Size Prefix (386+) */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NBE); break; /* alias of 0x77, jnbe */
#endif
#if CPU_CORE == CPU_ARCHTYPE_286
        goto illegal_opcode;
#endif
#if CPU_CORE >= CPU_ARCHTYPE_386
		DO_PREFIX_ADDR();
#endif
	CASE_W(0x68)												/* PUSH Iw */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_S); break; /* alias of 0x78, js */
#else
		Push_16(Fetchw());break;
#endif
	CASE_W(0x69)												/* IMUL Gw,Ew,Iw */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NS); break; /* alias of 0x79, jns */
#else
		RMGwEwOp3(DIMULW,Fetchws());
		break;
#endif
	CASE_W(0x6a)												/* PUSH Ib */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_P); break; /* alias of 0x7A, jp */
#else
		Push_16((uint16_t)Fetchbs());
		break;
#endif
	CASE_W(0x6b)												/* IMUL Gw,Ew,Ib */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NP); break; /* alias of 0x7B, jnp */
#else
		RMGwEwOp3(DIMULW,Fetchbs());
		break;
#endif
	CASE_B(0x6c)												/* INSB */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_L); break; /* alias of 0x7C, jl */
#else
		if (CPU_IO_Exception(reg_dx,1)) RUNEXCEPTION();
		DoString(R_INSB);break;
#endif
	CASE_W(0x6d)												/* INSW */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NL); break; /* alias of 0x7D, jnl */
#else
		if (CPU_IO_Exception(reg_dx,2)) RUNEXCEPTION();
		DoString(R_INSW);break;
#endif
	CASE_B(0x6e)												/* OUTSB */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_LE); break; /* alias of 0x7E, jle */
#else
		if (CPU_IO_Exception(reg_dx,1)) RUNEXCEPTION();
		DoString(R_OUTSB);break;
#endif
	CASE_W(0x6f)												/* OUTSW */
#if CPU_CORE == CPU_ARCHTYPE_8086
        JumpCond16_b(TFLG_NLE); break; /* alias of 0x7F, jnle */
#else
		if (CPU_IO_Exception(reg_dx,2)) RUNEXCEPTION();
		DoString(R_OUTSW);break;
#endif
	CASE_W(0x70)												/* JO */
		JumpCond16_b(TFLG_O);break;
	CASE_W(0x71)												/* JNO */
		JumpCond16_b(TFLG_NO);break;
	CASE_W(0x72)												/* JB */
		JumpCond16_b(TFLG_B);break;
	CASE_W(0x73)												/* JNB */
		JumpCond16_b(TFLG_NB);break;
	CASE_W(0x74)												/* JZ */
  		JumpCond16_b(TFLG_Z);break;
	CASE_W(0x75)												/* JNZ */
		JumpCond16_b(TFLG_NZ);break;
	CASE_W(0x76)												/* JBE */
		JumpCond16_b(TFLG_BE);break;
	CASE_W(0x77)												/* JNBE */
		JumpCond16_b(TFLG_NBE);break;
	CASE_W(0x78)												/* JS */
		JumpCond16_b(TFLG_S);break;
	CASE_W(0x79)												/* JNS */
		JumpCond16_b(TFLG_NS);break;
	CASE_W(0x7a)												/* JP */
		JumpCond16_b(TFLG_P);break;
	CASE_W(0x7b)												/* JNP */
		JumpCond16_b(TFLG_NP);break;
	CASE_W(0x7c)												/* JL */
		JumpCond16_b(TFLG_L);break;
	CASE_W(0x7d)												/* JNL */
		JumpCond16_b(TFLG_NL);break;
	CASE_W(0x7e)												/* JLE */
		JumpCond16_b(TFLG_LE);break;
	CASE_W(0x7f)												/* JNLE */
		JumpCond16_b(TFLG_NLE);break;
	CASE_B(0x80)												/* Grpl Eb,Ib */
	CASE_B(0x82)												/* Grpl Eb,Ib Mirror instruction*/
		{
			GetRM;Bitu which=(rm>>3)&7;
			if (rm>= 0xc0) {
				GetEArb;uint8_t ib=Fetchb();
				switch (which) {
				case 0x00:ADDB(*earb,ib,LoadRb,SaveRb);break;
				case 0x01: ORB(*earb,ib,LoadRb,SaveRb);break;
				case 0x02:ADCB(*earb,ib,LoadRb,SaveRb);break;
				case 0x03:SBBB(*earb,ib,LoadRb,SaveRb);break;
				case 0x04:ANDB(*earb,ib,LoadRb,SaveRb);break;
				case 0x05:SUBB(*earb,ib,LoadRb,SaveRb);break;
				case 0x06:XORB(*earb,ib,LoadRb,SaveRb);break;
				case 0x07:CMPB(*earb,ib,LoadRb,SaveRb);break;
				}
			} else {
				GetEAa;uint8_t ib=Fetchb();
				switch (which) {
				case 0x00:ADDB(eaa,ib,LoadMb,SaveMb);break;
				case 0x01: ORB(eaa,ib,LoadMb,SaveMb);break;
				case 0x02:ADCB(eaa,ib,LoadMb,SaveMb);break;
				case 0x03:SBBB(eaa,ib,LoadMb,SaveMb);break;
				case 0x04:ANDB(eaa,ib,LoadMb,SaveMb);break;
				case 0x05:SUBB(eaa,ib,LoadMb,SaveMb);break;
				case 0x06:XORB(eaa,ib,LoadMb,SaveMb);break;
				case 0x07:CMPB(eaa,ib,LoadMb,SaveMb);break;
				}
			}
			break;
		}
	CASE_W(0x81)												/* Grpl Ew,Iw */
		{
			GetRM;Bitu which=(rm>>3)&7;
			if (rm>= 0xc0) {
				GetEArw;uint16_t iw=Fetchw();
				switch (which) {
				case 0x00:ADDW(*earw,iw,LoadRw,SaveRw);break;
				case 0x01: ORW(*earw,iw,LoadRw,SaveRw);break;
				case 0x02:ADCW(*earw,iw,LoadRw,SaveRw);break;
				case 0x03:SBBW(*earw,iw,LoadRw,SaveRw);break;
				case 0x04:ANDW(*earw,iw,LoadRw,SaveRw);break;
				case 0x05:SUBW(*earw,iw,LoadRw,SaveRw);break;
				case 0x06:XORW(*earw,iw,LoadRw,SaveRw);break;
				case 0x07:CMPW(*earw,iw,LoadRw,SaveRw);break;
				}
			} else {
				GetEAa;uint16_t iw=Fetchw();
				switch (which) {
				case 0x00:ADDW(eaa,iw,LoadMw,SaveMw);break;
				case 0x01: ORW(eaa,iw,LoadMw,SaveMw);break;
				case 0x02:ADCW(eaa,iw,LoadMw,SaveMw);break;
				case 0x03:SBBW(eaa,iw,LoadMw,SaveMw);break;
				case 0x04:ANDW(eaa,iw,LoadMw,SaveMw);break;
				case 0x05:SUBW(eaa,iw,LoadMw,SaveMw);break;
				case 0x06:XORW(eaa,iw,LoadMw,SaveMw);break;
				case 0x07:CMPW(eaa,iw,LoadMw,SaveMw);break;
				}
			}
			break;
		}
	CASE_W(0x83)												/* Grpl Ew,Ix */
		{
			GetRM;Bitu which=(rm>>3)&7;
			if (rm>= 0xc0) {
				GetEArw;uint16_t iw=(uint16_t)Fetchbs();
				switch (which) {
				case 0x00:ADDW(*earw,iw,LoadRw,SaveRw);break;
				case 0x01: ORW(*earw,iw,LoadRw,SaveRw);break;
				case 0x02:ADCW(*earw,iw,LoadRw,SaveRw);break;
				case 0x03:SBBW(*earw,iw,LoadRw,SaveRw);break;
				case 0x04:ANDW(*earw,iw,LoadRw,SaveRw);break;
				case 0x05:SUBW(*earw,iw,LoadRw,SaveRw);break;
				case 0x06:XORW(*earw,iw,LoadRw,SaveRw);break;
				case 0x07:CMPW(*earw,iw,LoadRw,SaveRw);break;
				}
			} else {
				GetEAa;uint16_t iw=(uint16_t)Fetchbs();
				switch (which) {
				case 0x00:ADDW(eaa,iw,LoadMw,SaveMw);break;
				case 0x01: ORW(eaa,iw,LoadMw,SaveMw);break;
				case 0x02:ADCW(eaa,iw,LoadMw,SaveMw);break;
				case 0x03:SBBW(eaa,iw,LoadMw,SaveMw);break;
				case 0x04:ANDW(eaa,iw,LoadMw,SaveMw);break;
				case 0x05:SUBW(eaa,iw,LoadMw,SaveMw);break;
				case 0x06:XORW(eaa,iw,LoadMw,SaveMw);break;
				case 0x07:CMPW(eaa,iw,LoadMw,SaveMw);break;
				}
			}
			break;
		}
	CASE_B(0x84)												/* TEST Eb,Gb */
		RMEbGb(TESTB);
		break;
	CASE_W(0x85)												/* TEST Ew,Gw */
		RMEwGw(TESTW);
		break;
	CASE_B(0x86)												/* XCHG Eb,Gb */
		{	
			GetRMrb;uint8_t oldrmrb=*rmrb;
			if (rm >= 0xc0 ) {GetEArb;*rmrb=*earb;*earb=oldrmrb;}
			else {
				/* the register only once the write has not faulted: the instruction may run again */
				GetEAa;const uint8_t val=LoadMb(eaa);SaveMb(eaa,oldrmrb);*rmrb=val;
			}
			break;
		}
	CASE_W(0x87)												/* XCHG Ew,Gw */
		{	
			GetRMrw;uint16_t oldrmrw=*rmrw;
			if (rm >= 0xc0 ) {GetEArw;*rmrw=*earw;*earw=oldrmrw;}
			else {
				/* the register only once the write has not faulted: the instruction may run again */
				GetEAa;const uint16_t val=LoadMw(eaa);SaveMw(eaa,oldrmrw);*rmrw=val;
			}
			break;
		}
	CASE_B(0x88)												/* MOV Eb,Gb */
		{	
			GetRMrb;
			if (rm >= 0xc0 ) {GetEArb;*earb=*rmrb;}
			else {
				if (cpu.pmode) {
					if (GCC_UNLIKELY((rm==0x05) && (!cpu.code.big))) {
						Descriptor desc;
						cpu.gdt.GetDescriptor(SegValue(core.base_val_ds),desc);
						if ((desc.Type()==DESC_CODE_R_NC_A) || (desc.Type()==DESC_CODE_R_NC_NA)) {
							CPU_Exception(EXCEPTION_GP,SegValue(core.base_val_ds) & 0xfffc);
							continue;
						}
					}
				}
				GetEAa;SaveMb(eaa,*rmrb);
			}
			break;
		}
	CASE_W(0x89)												/* MOV Ew,Gw */
		{	
			GetRMrw;
			if (rm >= 0xc0 ) {GetEArw;*earw=*rmrw;}
			else {GetEAa;SaveMw(eaa,*rmrw);}
			break;
		}
	CASE_B(0x8a)												/* MOV Gb,Eb */
		{	
			GetRMrb;
			if (rm >= 0xc0 ) {GetEArb;*rmrb=*earb;}
			else {GetEAa;*rmrb=LoadMb(eaa);}
			break;
		}
	CASE_W(0x8b)												/* MOV Gw,Ew */
		{	
			GetRMrw;
			if (rm >= 0xc0 ) {GetEArw;*rmrw=*earw;}
			else {GetEAa;*rmrw=LoadMw(eaa);}
			break;
		}
	CASE_W(0x8c)												/* Mov Ew,Sw */
		{
			GetRM;uint16_t val;Bitu which=(rm>>3)&7;
#if CPU_CORE == CPU_ARCHTYPE_8086
			which&=3;					/* the 8086 ignores the highest bit */
#elif CPU_CORE == CPU_ARCHTYPE_286
			if (which > 3) goto illegal_opcode;
#endif
			switch (which) {
			case 0x00:					/* MOV Ew,ES */
				val=SegValue(es);break;
			case 0x01:					/* MOV Ew,CS */
				val=SegValue(cs);break;
			case 0x02:					/* MOV Ew,SS */
				val=SegValue(ss);break;
			case 0x03:					/* MOV Ew,DS */
				val=SegValue(ds);break;
			case 0x04:					/* MOV Ew,FS */
				val=SegValue(fs);break;
			case 0x05:					/* MOV Ew,GS */
				val=SegValue(gs);break;
			default:
				LOG(LOG_CPU,LOG_ERROR)("CPU:8c:Illegal RM Byte");
				goto illegal_opcode;
			}
			if (rm >= 0xc0 ) {GetEArw;*earw=val;}
			else {GetEAa;SaveMw(eaa,val);}
			break;
		}
	CASE_W(0x8d)												/* LEA Gw */
		{
			GetRMrw;
			if (rm >= 0xc0) goto illegal_opcode;     // Direct register causes #UD exception
			//Little hack to always use segprefixed version
			BaseDS=BaseSS=0;
			if (TEST_PREFIX_ADDR) {
				*rmrw=(uint16_t)(*EATable[256+rm])();
			} else {
				*rmrw=(uint16_t)(*EATable[rm])();
			}
			break;
		}
	CASE_B(0x8e)												/* MOV Sw,Ew */
		{
			GetRM;uint16_t val;Bitu which=(rm>>3)&7;
#if CPU_CORE == CPU_ARCHTYPE_286
			/* before the operand is read, which can raise an exception as well */
			if (CPU_ArchitectureType == CPU_ARCHTYPE_286 && (which == 1 || which > 3)) goto illegal_opcode;
#endif
			if (rm >= 0xc0 ) {GetEArw;val=*earw;}
			else {GetEAa;val=LoadMw(eaa);}
			switch (which) {
            case 0x00:                  /* MOV ES,Ew */
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#if CPU_CORE == CPU_ARCHTYPE_8086
            case 0x01:                  /* MOV CS,Ew (8086) */
                CPU_Cycles++; //Always do another instruction
                SAVEIP; /* goes on at the same IP in the new segment */
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                LOADIP;
                break;
#else
#if CPU_CORE == CPU_ARCHTYPE_286
            case 0x01:                  /* MOV CS,Ew (186) */
                if(CPU_ArchitectureType == CPU_ARCHTYPE_286) goto illegal_opcode;
                CPU_Cycles++; //Always do another instruction
                SAVEIP; /* goes on at the same IP in the new segment */
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                LOADIP;
                break;
#endif
#endif
            case 0x02:                  /* MOV SS,Ew */
                CPU_Cycles++; //Always do another instruction
            case 0x03:                  /* MOV DS,Ew */
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#if CPU_CORE == CPU_ARCHTYPE_8086
            case 0x04:                  /* Alias of MOV ES,Ew (8086) */
                which = 0;
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#else
#if CPU_CORE == CPU_ARCHTYPE_286
            case 0x04:                  /* Alias of MOV ES,Ew (186) */
                if(CPU_ArchitectureType == CPU_ARCHTYPE_286) goto illegal_opcode;
                which = 0;
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#else
            case 0x04:                  /* MOV FS,Ew (386+) */
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#endif
#endif
#if CPU_CORE == CPU_ARCHTYPE_8086
            case 0x05:                  /* Alias of MOV CS,Ew (8086) */
                which = 1;
                CPU_Cycles++; //Always do another instruction
                SAVEIP;
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                LOADIP;
                break;
#else
#if CPU_CORE == CPU_ARCHTYPE_286
            case 0x05:                  /* Alias of MOV CS,Ew (186) */
                if(CPU_ArchitectureType == CPU_ARCHTYPE_286) goto illegal_opcode;
                which = 1;
                CPU_Cycles++; //Always do another instruction
                SAVEIP;
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                LOADIP;
                break;
#else
            case 0x05:                  /* MOV FS,Ew (386+) */
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#endif
#endif
#if CPU_CORE == CPU_ARCHTYPE_8086
            case 0x06:                  /* Alias of MOV SS,Ew (8086) */
                which = 2;
                CPU_Cycles++; //Always do another instruction
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#else
#if CPU_CORE == CPU_ARCHTYPE_286
            case 0x06:                  /* Alias of MOV SS,Ew (186) */
                if(CPU_ArchitectureType == CPU_ARCHTYPE_286) goto illegal_opcode;
                which = 2;
                CPU_Cycles++; //Always do another instruction
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#endif
#endif
#if CPU_CORE == CPU_ARCHTYPE_8086
            case 0x07:                  /* Alias of MOV DS,Ew (8086) */
                which = 3;
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#else
#if CPU_CORE == CPU_ARCHTYPE_286
            case 0x07:                  /* Alias of MOV DS,Ew (186) */
                if(CPU_ArchitectureType == CPU_ARCHTYPE_286) goto illegal_opcode;
                which = 3;
                if(CPU_SetSegGeneral((SegNames)which, val)) RUNEXCEPTION();
                break;
#endif
#endif
			default:
				goto illegal_opcode;
			}
			break;
		}							
	CASE_W(0x8f)												/* POP Ew */
		{
			uint32_t old_esp = reg_esp;

			try {
#if CPU_CORE == CPU_ARCHTYPE_286
				if (CPU_ArchitectureType >= CPU_ARCHTYPE_286 && (FetchPeekb() & 0x38)) goto illegal_opcode;
#endif
				uint16_t val=Pop_16();
				GetRM;
				if (rm >= 0xc0 ) {GetEArw;*earw=val;}
				else {GetEAa;SaveMw(eaa,val);}
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				reg_esp = old_esp;
				throw;
			}
		} break;
	CASE_B(0x90)												/* NOP */
		break;
	CASE_W(0x91)												/* XCHG CX,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_cx;reg_cx=temp; }
		break;
	CASE_W(0x92)												/* XCHG DX,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_dx;reg_dx=temp; }
		break;
	CASE_W(0x93)												/* XCHG BX,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_bx;reg_bx=temp; }
		break;
	CASE_W(0x94)												/* XCHG SP,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_sp;reg_sp=temp; }
		break;
	CASE_W(0x95)												/* XCHG BP,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_bp;reg_bp=temp; }
		break;
	CASE_W(0x96)												/* XCHG SI,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_si;reg_si=temp; }
		break;
	CASE_W(0x97)												/* XCHG DI,AX */
		{ uint16_t temp=reg_ax;reg_ax=reg_di;reg_di=temp; }
		break;
	CASE_W(0x98)												/* CBW */
		reg_ax=(uint16_t)((int8_t)reg_al);break;
	CASE_W(0x99)												/* CWD */
		if (reg_ax & 0x8000) reg_dx=0xffff;else reg_dx=0;
		break;
	CASE_W(0x9a)												/* CALL Ap */
		{ 
			FillFlags();
			uint16_t newip=Fetchw();uint16_t newcs=Fetchw();
			CPU_CALL(false,newcs,newip,GETIP);
#if CPU_TRAP_CHECK
			if (GETFLAG(TF)) {	
				cpudecoder=CPU_TRAP_DECODER;
				return CBRET_NONE;
			}
#endif
			continue;
		}
	CASE_B(0x9b)												/* WAIT */
#if CPU_CORE == CPU_ARCHTYPE_8086
		if (!enable_fpu) {
			/* WAIT waits for the BUSY line of the 8087, and without an 8087 nobody pulls it down: the CPU stays here.
			 * Interrupts are taken and return to the WAIT. A 286 or later sees a line that is not busy. */
			static bool told = false;
			if (!told) {
				told = true;
				LOG_MSG("CPU: WAIT instruction without an FPU (fpu=false): the 8086 waits for ever, as a real one does");
			}
			continue;
		}
#endif
		if (FPU_WaitException()) RUNEXCEPTION();
	#if C_FPU
		if (FPU_NumericException()) RUNEXCEPTION();
	#endif
		break; /* No waiting here */
	CASE_W(0x9c)												/* PUSHF */
		if (CPU_PUSHF(false)) RUNEXCEPTION();
		break;
	CASE_W(0x9d)												/* POPF */
		STACK_POP_CHECK_286(1);
		if (CPU_POPF(false)) RUNEXCEPTION();
#if CPU_TRAP_CHECK
		if (GETFLAG(TF)) {	
			cpudecoder=CPU_TRAP_DECODER;
			goto decode_end;
		}
#endif
#if	CPU_PIC_CHECK
		if (GETFLAG(IF) && PIC_IRQCheck) goto decode_end;
#endif
		break;
	CASE_B(0x9e)												/* SAHF */
		SETFLAGSb(reg_ah);
		break;
	CASE_B(0x9f)												/* LAHF */
		FillFlags();
		reg_ah=reg_flags&0xff;
		break;
	CASE_B(0xa0)												/* MOV AL,Ob */
		{ /* NTS: GetEADirect may jump instead to the GP# trigger code if the offset exceeds the segment limit.
		          For whatever reason, NOT signalling GP# in that condition prevents Windows 95 OSR2 from starting a DOS VM. Weird. */
			GetEADirect(1);
			reg_al=LoadMb(eaa);
		}
		break;
	CASE_W(0xa1)												/* MOV AX,Ow */
		{ /* NTS: GetEADirect may jump instead to the GP# trigger code if the offset exceeds the segment limit.
		          For whatever reason, NOT signalling GP# in that condition prevents Windows 95 OSR2 from starting a DOS VM. Weird. */
			GetEADirect(2);
			reg_ax=LoadMw(eaa);
		}
		break;
	CASE_B(0xa2)												/* MOV Ob,AL */
		{ /* NTS: GetEADirect may jump instead to the GP# trigger code if the offset exceeds the segment limit.
		          For whatever reason, NOT signalling GP# in that condition prevents Windows 95 OSR2 from starting a DOS VM. Weird. */
			GetEADirect(1);
			SaveMb(eaa,reg_al);
		}
		break;
	CASE_W(0xa3)												/* MOV Ow,AX */
		{ /* NTS: GetEADirect may jump instead to the GP# trigger code if the offset exceeds the segment limit.
		          For whatever reason, NOT signalling GP# in that condition prevents Windows 95 OSR2 from starting a DOS VM. Weird. */
			GetEADirect(2);
			SaveMw(eaa,reg_ax);
		}
		break;
	CASE_B(0xa4)												/* MOVSB */
		DoString(R_MOVSB);break;
	CASE_W(0xa5)												/* MOVSW */
		DoString(R_MOVSW);break;
	CASE_B(0xa6)												/* CMPSB */
		DoString(R_CMPSB);break;
	CASE_W(0xa7)												/* CMPSW */
		DoString(R_CMPSW);break;
	CASE_B(0xa8)												/* TEST AL,Ib */
		ALIb(TESTB);break;
	CASE_W(0xa9)												/* TEST AX,Iw */
		AXIw(TESTW);break;
	CASE_B(0xaa)												/* STOSB */
		DoString(R_STOSB);break;
	CASE_W(0xab)												/* STOSW */
		DoString(R_STOSW);break;
	CASE_B(0xac)												/* LODSB */
		DoString(R_LODSB);break;
	CASE_W(0xad)												/* LODSW */
		DoString(R_LODSW);break;
	CASE_B(0xae)												/* SCASB */
		DoString(R_SCASB);break;
	CASE_W(0xaf)												/* SCASW */
		DoString(R_SCASW);break;
	CASE_B(0xb0)												/* MOV AL,Ib */
		reg_al=Fetchb();break;
	CASE_B(0xb1)												/* MOV CL,Ib */
		reg_cl=Fetchb();break;
	CASE_B(0xb2)												/* MOV DL,Ib */
		reg_dl=Fetchb();break;
	CASE_B(0xb3)												/* MOV BL,Ib */
		reg_bl=Fetchb();break;
	CASE_B(0xb4)												/* MOV AH,Ib */
		reg_ah=Fetchb();break;
	CASE_B(0xb5)												/* MOV CH,Ib */
		reg_ch=Fetchb();break;
	CASE_B(0xb6)												/* MOV DH,Ib */
		reg_dh=Fetchb();break;
	CASE_B(0xb7)												/* MOV BH,Ib */
		reg_bh=Fetchb();break;
	CASE_W(0xb8)												/* MOV AX,Iw */
		reg_ax=Fetchw();break;
	CASE_W(0xb9)												/* MOV CX,Iw */
		reg_cx=Fetchw();break;
	CASE_W(0xba)												/* MOV DX,Iw */
		reg_dx=Fetchw();break;
	CASE_W(0xbb)												/* MOV BX,Iw */
		reg_bx=Fetchw();break;
	CASE_W(0xbc)												/* MOV SP,Iw */
		reg_sp=Fetchw();break;
	CASE_W(0xbd)												/* MOV BP.Iw */
		reg_bp=Fetchw();break;
	CASE_W(0xbe)												/* MOV SI,Iw */
		reg_si=Fetchw();break;
	CASE_W(0xbf)												/* MOV DI,Iw */
		reg_di=Fetchw();break;
#if CPU_CORE >= CPU_ARCHTYPE_80186
	CASE_B(0xc0)												/* GRP2 Eb,Ib */
		GRP2B(Fetchb());break;
	CASE_W(0xc1)												/* GRP2 Ew,Ib */
		GRP2W(Fetchb());break;
#else
    CASE_W(0xc0)												/* Alias of RETN Iw (0xC2) on 8086 */
        goto opcode_c2;
    CASE_W(0xc1)												/* Alias of RETN (0xC3) on 8086 */
        reg_eip = Pop_16();
        continue;
#endif
	CASE_W(0xc2)												/* RETN Iw */
		{
#if CPU_CORE < CPU_ARCHTYPE_80186
        opcode_c2:
#endif
			uint32_t old_esp = reg_esp;

			try {
				/* this is structured either to complete RET or leave registers unmodified if interrupted by page fault */
				uint32_t new_eip = Pop_16();
				reg_esp += Fetchw();
				reg_eip = new_eip;
			}
			catch (GuestPageFaultException &pf) {
				(void)pf;
				reg_esp = old_esp; /* restore stack pointer */
				throw;
			}
		} continue;
	CASE_W(0xc3)												/* RETN */
		reg_eip=Pop_16();
		continue;
	CASE_W(0xc4)												/* LES */
		{
			GetEAaNDEF;
			GetRMrw;
			if (rm >= 0xc0) goto illegal_opcode;
#if !defined(CPU_OMIT_8086) && CPU_CORE >= CPU_ARCHTYPE_386	/* EASecondWord does it for the others */
			if (do_lds_wraparound && !TEST_PREFIX_ADDR/*8086 table is missing latter half for 32-bit!*/) {
				/* stack underflow 64KB wraparound? [https://github.com/joncampbell123/dosbox-x/issues/5621] */
				GetEAaN8086; /* 8086 version that also sets last_ea86_offset */
				if (last_ea86_offset > (0x10000u-4u)) {
					if (CPU_SetSegGeneral(es,LoadMw(eaa+2-0x10000))) RUNEXCEPTION();
					*rmrw=LoadMw(eaa);
					break;
				}
			}
			else {
				GetEAaN;
			}
#else
			GetEAaN;
#endif
			/* read both words first: the operand may be addressed through the segment being loaded */
			{ const uint16_t lxs_off=LoadMw(eaa); const uint16_t lxs_sel=LoadMw(EASecondWord(eaa));
			if (CPU_SetSegGeneral(es,lxs_sel)) RUNEXCEPTION();
			*rmrw=lxs_off; }
			break;
		}
	CASE_W(0xc5)												/* LDS */
		{
			GetEAaNDEF;
			GetRMrw;
			if (rm >= 0xc0) goto illegal_opcode;
#if !defined(CPU_OMIT_8086) && CPU_CORE >= CPU_ARCHTYPE_386	/* EASecondWord does it for the others */
			if (do_lds_wraparound && !TEST_PREFIX_ADDR/*8086 table is missing latter half for 32-bit!*/) {
				/* stack underflow 64KB wraparound? [https://github.com/joncampbell123/dosbox-x/issues/5621] */
				GetEAaN8086; /* 8086 version that also sets last_ea86_offset */
				if (last_ea86_offset > (0x10000u-4u)) {
					if (CPU_SetSegGeneral(ds,LoadMw(eaa+2-0x10000))) RUNEXCEPTION();
					*rmrw=LoadMw(eaa);
					break;
				}
			}
			else {
				GetEAaN;
			}
#else
			GetEAaN;
#endif
			/* read both words first: the operand may be addressed through the segment being loaded */
			{ const uint16_t lxs_off=LoadMw(eaa); const uint16_t lxs_sel=LoadMw(EASecondWord(eaa));
			if (CPU_SetSegGeneral(ds,lxs_sel)) RUNEXCEPTION();
			*rmrw=lxs_off; }
			break;
		}
	CASE_B(0xc6)												/* MOV Eb,Ib */
		{
			GetRM;
#if CPU_CORE == CPU_ARCHTYPE_286
			if (CPU_ArchitectureType >= CPU_ARCHTYPE_286 && (rm & 0x38)) goto illegal_opcode;
#endif
			if (rm >= 0xc0) {GetEArb;*earb=Fetchb();}
			else {GetEAa;SaveMb(eaa,Fetchb());}
			break;
		}
	CASE_W(0xc7)												/* MOV EW,Iw */
		{
			GetRM;
#if CPU_CORE == CPU_ARCHTYPE_286
			if (CPU_ArchitectureType >= CPU_ARCHTYPE_286 && (rm & 0x38)) goto illegal_opcode;
#endif
			if (rm >= 0xc0) {GetEArw;*earw=Fetchw();}
			else {GetEAa;SaveMw(eaa,Fetchw());}
			break;
		}
#if CPU_CORE >= CPU_ARCHTYPE_80186
	CASE_W(0xc8)												/* ENTER Iw,Ib */
		{
			Bitu bytes=Fetchw();
			Bitu level=Fetchb();
#if CPU_CORE == CPU_ARCHTYPE_286
			Core_EnterCheck286((unsigned int)level & 0x1fu);
#endif
			CPU_ENTER(false,bytes,level);
		}
		break;
	CASE_W(0xc9)												/* LEAVE */
		{
			uint32_t old_esp = reg_esp;

			reg_esp &= cpu.stack.notmask;
			reg_esp |= reg_ebp&cpu.stack.mask;
			try {
				reg_bp = Pop_16();
			}
			catch (...) { /* page fault or stack limit */
				reg_esp = old_esp;
				throw;
			}
		} break;
#else
    CASE_W(0xc8)												/* Alias of RETF Iw (0xCA) on 8086 */
        goto opcode_ca;
    CASE_W(0xc9)												/* Alias of RETF (0xCB) on 8086 */
        goto opcode_cb;
#endif
	CASE_W(0xca)												/* RETF Iw */
		{
#if CPU_CORE < CPU_ARCHTYPE_80186
        opcode_ca:
#endif
			Bitu words=Fetchw();
			STACK_POP_CHECK_286(2);
			FillFlags();
			CPU_RET(false,words,GETIP);
			continue;
		}
	CASE_W(0xcb)												/* RETF */
#if CPU_CORE < CPU_ARCHTYPE_80186
        opcode_cb:
#endif
		STACK_POP_CHECK_286(2);
		FillFlags();
		CPU_RET(false,0,GETIP);
		continue;
	CASE_B(0xcc)												/* INT3 */
		if (CALLBACK_Int3Prefix && CALLBACK_Int3PrefixFollows((LinearPt)(SegBase(cs)+GETIP))) {
			/* INT3 prefix of a callback instruction (see callback.h) */
#if C_DEBUG && !C_HEAVY_DEBUG	/* heavy debugging checks breakpoints before every instruction */
			FillFlags();
			if (DEBUG_Breakpoint())
				return (Bits)debugCallback;
#endif
			Fetchb();Fetchb();								/* FE 38 */
			Bitu cb=Fetchw();
			FillFlags();SAVEIP;
			return (Bits)cb;
		}
#if C_DEBUG	
		FillFlags();
		if (DEBUG_Breakpoint())
			return (Bits)debugCallback;
		if (DEBUG_IntBreakpoint(3))
			return (Bits)debugCallback;
#endif			
		CPU_SW_Interrupt_NoIOPLCheck(3,GETIP);
#if CPU_TRAP_CHECK
		cpu.trap_skip=true;
#endif
		continue;
	CASE_B(0xcd)												/* INT Ib */	
		{
			uint8_t num=Fetchb();
#if C_DEBUG
			FillFlags();
			if (DEBUG_IntBreakpoint(num)) {
				return (Bits)debugCallback;
			}
#endif
			CPU_SW_Interrupt(num,GETIP);
#if CPU_TRAP_CHECK
			cpu.trap_skip=true;
#endif
			continue;
		}
	CASE_B(0xce)												/* INTO */
		if (get_OF()) {
			/* like INT3, INTO is not IOPL sensitive in virtual 8086 mode */
			CPU_SW_Interrupt_NoIOPLCheck(4,GETIP);
#if CPU_TRAP_CHECK
			cpu.trap_skip=true;
#endif
			continue;
		}
		break;
	CASE_W(0xcf)												/* IRET */
		{
			STACK_POP_CHECK_286(3);
			CPU_IRET(false,GETIP);
#if CPU_TRAP_CHECK
			if (GETFLAG(TF)) {	
				cpudecoder=CPU_TRAP_DECODER;
				return CBRET_NONE;
			}
#endif
#if CPU_PIC_CHECK
			if (GETFLAG(IF) && PIC_IRQCheck) return CBRET_NONE;
#endif
			continue;
		}
	CASE_B(0xd0)												/* GRP2 Eb,1 */
		GRP2B(1);break;
	CASE_W(0xd1)												/* GRP2 Ew,1 */
		GRP2W(1);break;
	CASE_B(0xd2)												/* GRP2 Eb,CL */
		GRP2B(reg_cl);break;
	CASE_W(0xd3)												/* GRP2 Ew,CL */
		GRP2W(reg_cl);break;
	CASE_B(0xd4)												/* AAM Ib */
		AAM(Fetchb());break;
	CASE_B(0xd5)												/* AAD Ib */
		AAD(Fetchb());break;
	CASE_B(0xd6)												/* SALC */
		reg_al = get_CF() ? 0xFF : 0;
		break;
	CASE_B(0xd7)												/* XLAT */
		if (TEST_PREFIX_ADDR) {
			reg_al=LoadMb(BaseDS+(uint32_t)(reg_ebx+reg_al));
		} else {
			reg_al=LoadMb(BaseDS+(uint16_t)(reg_bx+reg_al));
		}
		break;
#ifdef CPU_FPU
	CASE_B(0xd8)												/* FPU ESC 0 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC(0);
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xd9)												/* FPU ESC 1 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC_SIZE(1, !(core.opcode_index&OPCODE_SIZE));
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xda)												/* FPU ESC 2 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC(2);
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xdb)												/* FPU ESC 3 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC(3);
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xdc)												/* FPU ESC 4 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC(4);
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xdd)												/* FPU ESC 5 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC_SIZE(5, !(core.opcode_index&OPCODE_SIZE));
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xde)												/* FPU ESC 6 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC(6);
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
	CASE_B(0xdf)												/* FPU ESC 7 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		if (enable_fpu) {
			FPU_ESC(7);
		}
		else {
			uint8_t rm=Fetchb();
			if (rm<0xc0) { GetEAa; (void)eaa; }
		}
		break;
#else 
	CASE_B(0xd8)												/* FPU ESC 0 */
	CASE_B(0xd9)												/* FPU ESC 1 */
	CASE_B(0xda)												/* FPU ESC 2 */
	CASE_B(0xdb)												/* FPU ESC 3 */
	CASE_B(0xdc)												/* FPU ESC 4 */
	CASE_B(0xdd)												/* FPU ESC 5 */
	CASE_B(0xde)												/* FPU ESC 6 */
	CASE_B(0xdf)												/* FPU ESC 7 */
		if (FPU_CoprocessorException()) RUNEXCEPTION();
		{
			LOG(LOG_CPU,LOG_NORMAL)("FPU used");
			uint8_t rm=Fetchb();
			if (rm<0xc0) GetEAa;
		}
		break;
#endif
	CASE_W(0xe0)												/* LOOPNZ */
		if (TEST_PREFIX_ADDR) {
			JumpCond16_b(--reg_ecx && !get_ZF());
		} else {
			JumpCond16_b(--reg_cx && !get_ZF());
		}
		break;
	CASE_W(0xe1)												/* LOOPZ */
		if (TEST_PREFIX_ADDR) {
			JumpCond16_b(--reg_ecx && get_ZF());
		} else {
			JumpCond16_b(--reg_cx && get_ZF());
		}
		break;
	CASE_W(0xe2)												/* LOOP */
		if (TEST_PREFIX_ADDR) {	
			JumpCond16_b(--reg_ecx);
		} else {
			JumpCond16_b(--reg_cx);
		}
		break;
	CASE_W(0xe3)												/* JCXZ */
		JumpCond16_b(!(reg_ecx & AddrMaskTable[core.prefixes& PREFIX_ADDR]));
		break;
	CASE_B(0xe4)												/* IN AL,Ib */
		{	
			Bitu port=Fetchb();
			if (CPU_IO_Exception(port,1)) RUNEXCEPTION();
			reg_al=IO_ReadB(port);
			break;
		}
	CASE_W(0xe5)												/* IN AX,Ib */
		{	
			Bitu port=Fetchb();
			if (CPU_IO_Exception(port,2)) RUNEXCEPTION();
			reg_ax=IO_ReadW(port);
			break;
		}
	CASE_B(0xe6)												/* OUT Ib,AL */
		{
			Bitu port=Fetchb();
			if (CPU_IO_Exception(port,1)) RUNEXCEPTION();
			IO_WriteB(port,reg_al);
			break;
		}		
	CASE_W(0xe7)												/* OUT Ib,AX */
		{
			Bitu port=Fetchb();
			if (CPU_IO_Exception(port,2)) RUNEXCEPTION();
			IO_WriteW(port,reg_ax);
			break;
		}
	CASE_W(0xe8)												/* CALL Jw */
		{ 
			/* must not adjust (E)IP until we have completed the instruction.
			 * if interrupted by a page fault, EIP must be unmodified. */
			uint16_t addip=(uint16_t)Fetchws();
			uint16_t here=GETIP;
			Push_16(here);
			reg_eip=(uint16_t)(addip+here);
			continue;
		}
	CASE_W(0xe9)												/* JMP Jw */
		{ 
			uint16_t addip=(uint16_t)Fetchws();
			SAVEIP;
			reg_eip=(uint16_t)(reg_eip+addip);
			continue;
		}
	CASE_W(0xea)												/* JMP Ap */
		{ 
			uint16_t newip=Fetchw();
			uint16_t newcs=Fetchw();
			FillFlags();
			CPU_JMP(false,newcs,newip,GETIP);
#if CPU_TRAP_CHECK
			if (GETFLAG(TF)) {	
				cpudecoder=CPU_TRAP_DECODER;
				return CBRET_NONE;
			}
#endif
			continue;
		}
	CASE_W(0xeb)												/* JMP Jb */
		{ 
			int16_t addip=Fetchbs();
			SAVEIP;
			reg_eip=(uint16_t)(reg_eip+(uint32_t)addip);
			continue;
		}
	CASE_B(0xec)												/* IN AL,DX */
		if (CPU_IO_Exception(reg_dx,1)) RUNEXCEPTION();
		reg_al=IO_ReadB(reg_dx);
		break;
	CASE_W(0xed)												/* IN AX,DX */
		if (CPU_IO_Exception(reg_dx,2)) RUNEXCEPTION();
		reg_ax=IO_ReadW(reg_dx);
		break;
	CASE_B(0xee)												/* OUT DX,AL */
		if (CPU_IO_Exception(reg_dx,1)) RUNEXCEPTION();
		IO_WriteB(reg_dx,reg_al);
		break;
	CASE_W(0xef)												/* OUT DX,AX */
		if (CPU_IO_Exception(reg_dx,2)) RUNEXCEPTION();
		IO_WriteW(reg_dx,reg_ax);
		break;
	CASE_B(0xf0)												/* LOCK */
#if CPU_CORE < CPU_ARCHTYPE_80186
        opcode_f0:
#endif
		REMEMBER_PREFIX(MP_NONE);
		if (CPU_CORE >= CPU_ARCHTYPE_80186 &&
			!CPU_LockPrefixValid(core.cseip, LockPrefixRead))
			EXCEPTION(EXCEPTION_UD);
		goto restart_opcode;
#if CPU_CORE >= CPU_ARCHTYPE_80186
	CASE_B(0xf1)												/* ICEBP */
		CPU_SW_Interrupt_NoIOPLCheck(1,GETIP);
#if CPU_TRAP_CHECK
		cpu.trap_skip=true;
#endif
		continue;
#else
     CASE_B(0xf1)                                                /* Believed to be alias of LOCK (0xf0) on 8086 */
        goto opcode_f0;
#endif
	CASE_B(0xf2)												/* REPNZ */
		REMEMBER_PREFIX(MP_F2);
		DO_PREFIX_REP(false);	
		break;		
	CASE_B(0xf3)												/* REPZ */
		REMEMBER_PREFIX(MP_F3);
		DO_PREFIX_REP(true);	
		break;		
	CASE_B(0xf4)												/* HLT */
		if (cpu.pmode && cpu.cpl) EXCEPTION(EXCEPTION_GP);
		FillFlags();
		CPU_HLT(GETIP);
		return CBRET_NONE;		//Needs to return for hlt cpu core
	CASE_B(0xf5)												/* CMC */
		FillFlags();
		SETFLAGBIT(CF,!(reg_flags & FLAG_CF));
		break;
	CASE_B(0xf6)												/* GRP3 Eb(,Ib) */
		{	
			GetRM;Bitu which=(rm>>3)&7;
			switch (which) {
			case 0x00:											/* TEST Eb,Ib */
			case 0x01:											/* TEST Eb,Ib Undocumented*/
				{
					if (rm >= 0xc0 ) {GetEArb;TESTB(*earb,Fetchb(),LoadRb,0)}
					else {GetEAa;TESTB(eaa,Fetchb(),LoadMb,0);}
					break;
				}
			case 0x02:											/* NOT Eb */
				{
					if (rm >= 0xc0 ) {GetEArb;*earb=~*earb;}
					else {GetEAa;SaveMb(eaa,~LoadMb(eaa));}
					break;
				}
			case 0x03:											/* NEG Eb */
				{
					if (rm >= 0xc0 ) {
						GetEArb;lf_var1b=*earb;lf_resb=0-lf_var1b;
						*earb=lf_resb;
					} else {
						GetEAa;lf_var1b=LoadMb(eaa);lf_resb=0-lf_var1b;
 						SaveMb(eaa,lf_resb);
					}
					lflags.type=t_NEGb;	/* after the operand access: a fault leaves the flags as they were */
					break;
				}
			case 0x04:											/* MUL AL,Eb */
				RMEb(MULB);
				break;
			case 0x05:											/* IMUL AL,Eb */
				RMEb(IMULB);
				break;
			case 0x06:											/* DIV Eb */
				RMEb(DIVB);
				break;
			case 0x07:											/* IDIV Eb */
				RMEb(IDIVB);
				break;
			}
			break;
		}
	CASE_W(0xf7)												/* GRP3 Ew(,Iw) */
		{ 
			GetRM;Bitu which=(rm>>3)&7;
			switch (which) {
			case 0x00:											/* TEST Ew,Iw */
			case 0x01:											/* TEST Ew,Iw Undocumented*/
				{
					if (rm >= 0xc0 ) {GetEArw;TESTW(*earw,Fetchw(),LoadRw,SaveRw);}
					else {GetEAa;TESTW(eaa,Fetchw(),LoadMw,SaveMw);}
					break;
				}
			case 0x02:											/* NOT Ew */
				{
					if (rm >= 0xc0 ) {GetEArw;*earw=~*earw;}
					else {GetEAa;SaveMw(eaa,(Bitu)(~LoadMw(eaa)));}
					break;
				}
			case 0x03:											/* NEG Ew */
				{
					if (rm >= 0xc0 ) {
						GetEArw;lf_var1w=*earw;lf_resw=0-lf_var1w;
						*earw=lf_resw;
					} else {
						GetEAa;lf_var1w=LoadMw(eaa);lf_resw=0-lf_var1w;
 						SaveMw(eaa,lf_resw);
					}
					lflags.type=t_NEGw;	/* after the operand access: a fault leaves the flags as they were */
					break;
				}
			case 0x04:											/* MUL AX,Ew */
				RMEw(MULW);
				break;
			case 0x05:											/* IMUL AX,Ew */
				RMEw(IMULW)
				break;
			case 0x06:											/* DIV Ew */
				RMEw(DIVW)
				break;
			case 0x07:											/* IDIV Ew */
				RMEw(IDIVW)
				break;
			}
			break;
		}
	CASE_B(0xf8)												/* CLC */
		FillFlags();
		SETFLAGBIT(CF,false);
		break;
	CASE_B(0xf9)												/* STC */
		FillFlags();
		SETFLAGBIT(CF,true);
		break;
	CASE_B(0xfa)												/* CLI */
		if (CPU_CLI()) RUNEXCEPTION();
		break;
	CASE_B(0xfb)												/* STI */
		//      It turns out on a 486 that STI+CLI (right next to each other) does not
		//      trigger the CPU to process interrupts. Like this:
		//
		//      STI
		//      CLI
		//
		//      The FM music driver for the PC-98 version of Peret em Heru appears to have
		//      STI+CLI sequences for some reason in certain subroutines within the FM
		//      music interrupt handler, which should not be trigger points to process
		//      interrupts because the FM interrupt is non-reentrant and Peret is also
		//      calling another entry point to the FM driver from IRQ 2 (vsync). If
		//      IRQ 2 is processed while the FM interrupt is processing at the STI, the
		//      stack switch will overwrite the first and the FM interrupt will return
		//      by stale data and crash.
		//
		//      [https://github.com/joncampbell123/dosbox-x/issues/1162]
		//
		// NTS: The prior fix that set CPU_Cycles = 4 causes the normal core to get stuck
		//      and never break out (hanging DOSBox-X) when running PC-98 game Night Slave,
		//      so that isn't a long-term option.
		//
		//      Capping CPU_Cycles = 2 seems to break Commander Keen games because of the
		//      way the video vsync and wait loop works. It waits for retrace/vsync with
		//      interrupts disabled, then on vertical retrace, briefly enables interrupts
		//      to allow them to run by jumping to a STI + JMP short $+2 + CLI sequence.
		//      Note the code deliberately uses a JMP short delay to avoid STI + CLI and
		//      make sure interrupts process.
		//
		// NTS: New idea: On STI, force the core to execute another instruction immediately.
		//      If there isn't enough CPU cycles, then break out of the loop. If CLI follows
		//      immediately, then it will undo the effects of STI without a chance to process
		//      interrupts.
		//
		//      The same if the STI is the last instruction of the time slice: an event could
		//      raise an interrupt there (CPU_STI_SliceEnd).
		{
		const bool if_before=GETFLAG(IF)!=0;
		if (CPU_STI()) RUNEXCEPTION();
		if ((GETFLAG(IF) && PIC_IRQCheck) || CPU_STI_SliceEnd(if_before)) {
			// FORCE another instruction decode before allowing interrupt processing
			CPU_CycleLeft += CPU_Cycles - 1;
			CPU_Cycles = 1;
			SAVEIP;
			continue;
		}
		}
		break;
	CASE_B(0xfc)												/* CLD */
		SETFLAGBIT(DF,false);
		cpu.direction=1;
		break;
	CASE_B(0xfd)												/* STD */
		SETFLAGBIT(DF,true);
		cpu.direction=-1;
		break;
	CASE_B(0xfe)												/* GRP4 Eb */
		{
			GetRM;Bitu which=(rm>>3)&7;
			switch (which) {
			case 0x00:										/* INC Eb */
				RMEb(INCB);
				break;		
			case 0x01:										/* DEC Eb */
				RMEb(DECB);
				break;
			case 0x07:										/* CallBack */
				{
					Bitu cb=Fetchw();
					FillFlags();SAVEIP;
					return (Bits)cb;
				}
			default:
				LOG(LOG_CPU,LOG_DEBUG)("Illegal GRP4 Call %d",(rm>>3) & 7);
				goto illegal_opcode;
			}
			break;
		}
	CASE_W(0xff)												/* GRP5 Ew */
		{
			GetRM;Bitu which=(rm>>3)&7;
			switch (which) {
			case 0x00:										/* INC Ew */
				RMEw(INCW);
				break;		
			case 0x01:										/* DEC Ew */
				RMEw(DECW);
				break;		
			case 0x02:										/* CALL Ev */
				{ /* either EIP is set to the call address or EIP does not change if interrupted by PF */
					uint16_t new_eip;
					if (rm >= 0xc0 ) {GetEArw;new_eip=*earw;}
					else {GetEAa;new_eip=LoadMw(eaa);}
					Push_16(GETIP); /* <- PF may happen here */
					reg_eip = new_eip;
				}
				continue;
			case 0x03:										/* CALL Ep */
				{
					if (rm >= 0xc0) goto illegal_opcode;
					GetEAa;
					uint16_t newip=LoadMw(eaa);
					uint16_t newcs=LoadMw(EASecondWord(eaa));
					FillFlags();
					CPU_CALL(false,newcs,newip,GETIP);
#if CPU_TRAP_CHECK
					if (GETFLAG(TF)) {	
						cpudecoder=CPU_TRAP_DECODER;
						return CBRET_NONE;
					}
#endif
					continue;
				}
				break;
			case 0x04:										/* JMP Ev */	
				if (rm >= 0xc0 ) {GetEArw;reg_eip=*earw;}
				else {GetEAa;reg_eip=LoadMw(eaa);}
				continue;
			case 0x05:										/* JMP Ep */	
				{
					if (rm >= 0xc0) goto illegal_opcode;
					GetEAa;
					uint16_t newip=LoadMw(eaa);
					uint16_t newcs=LoadMw(EASecondWord(eaa));
					FillFlags();
					CPU_JMP(false,newcs,newip,GETIP);
#if CPU_TRAP_CHECK
					if (GETFLAG(TF)) {	
						cpudecoder=CPU_TRAP_DECODER;
						return CBRET_NONE;
					}
#endif
					continue;
				}
				break;
#if CPU_CORE == CPU_ARCHTYPE_8086
			case 0x07:										/* Alias of PUSH Ev (8086) */
#endif
			case 0x06:										/* PUSH Ev */
#if CPU_CORE == CPU_ARCHTYPE_8086
				if (rm == 0xf4 || rm == 0xfc) {Push_16(reg_sp-2u);break;}	/* PUSH SP, see 54h */
#endif
				if (rm >= 0xc0 ) {GetEArw;Push_16(*earw);}
				else {GetEAa;Push_16(LoadMw(eaa));}
				break;
			default:
				goto illegal_opcode;
			}
			break;
		}
			
