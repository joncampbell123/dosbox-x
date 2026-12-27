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


#include "dosbox.h"
#if C_FPU

#if C_TARGETCPU != X86_64
static void FPU_FLD_64(PhysPt addr) {
	dyn_dh_fpu.temp.m1 = mem_readd(addr);
	dyn_dh_fpu.temp.m2 = mem_readd(addr+4);
}

static void FPU_FST_64(PhysPt addr) {
	mem_writed(addr,dyn_dh_fpu.temp.m1);
	mem_writed(addr+4,dyn_dh_fpu.temp.m2);
}
#endif

static void FPU_FLD_80(PhysPt addr) {
	dyn_dh_fpu.temp.m1 = mem_readd(addr);
	dyn_dh_fpu.temp.m2 = mem_readd(addr+4);
	dyn_dh_fpu.temp.m3 = mem_readw(addr+8);
}

static void FPU_FST_80(PhysPt addr) {
	mem_writed(addr,dyn_dh_fpu.temp.m1);
	mem_writed(addr+4,dyn_dh_fpu.temp.m2);
	mem_writew(addr+8,dyn_dh_fpu.temp.m3);
}

static void FPU_FLDCW_DH(PhysPt addr){
	dyn_dh_fpu.cw = mem_readw(addr);
	dyn_dh_fpu.temp.m1 = (uint32_t)(dyn_dh_fpu.cw|0x3f);
}

static void FPU_FNSTCW_DH(PhysPt addr){
	mem_writew(addr,(uint16_t)(dyn_dh_fpu.cw&0xffff));
}

/* The pointers to the last instruction and operand (FIP, FCS, FDP, FDS, FOP) are the ones of the
 * common FPU state here too: those of the host FPU are addresses of the translated code. */
static void FPU_FNINIT_DH(void){
	dyn_dh_fpu.cw = 0x37f;
	FPU_ClearPointers();
}

static void FPU_FSTENV_DH(PhysPt addr, bool op16){
	if (op16) {
		mem_writew(addr+0,(uint16_t)dyn_dh_fpu.cw);
		mem_writew(addr+2,(uint16_t)dyn_dh_fpu.temp.m2);
		mem_writew(addr+4,dyn_dh_fpu.temp.m3);
	} else { 
		mem_writed(addr+0,dyn_dh_fpu.temp.m1);
		mem_writew(addr+0,(uint16_t)dyn_dh_fpu.cw);
		mem_writed(addr+4,dyn_dh_fpu.temp.m2);
		mem_writed(addr+8,dyn_dh_fpu.temp.m3);
	}
	FPU_StorePointers(addr,op16);
}

static void FPU_FLDENV_DH(PhysPt addr, bool op16){
	if (op16) {
		dyn_dh_fpu.cw = (uint32_t)mem_readw(addr);
		dyn_dh_fpu.temp.m1 = dyn_dh_fpu.cw|0x3f;
		dyn_dh_fpu.temp.m2 = (uint32_t)mem_readw(addr+2);
		dyn_dh_fpu.temp.m3 = mem_readw(addr+4);
	} else { 
		dyn_dh_fpu.cw = (uint32_t)mem_readw(addr);
		dyn_dh_fpu.temp.m1 = mem_readd(addr)|0x3f;
		dyn_dh_fpu.temp.m2 = mem_readd(addr+4);
		dyn_dh_fpu.temp.m3 = mem_readw(addr+8);
		dyn_dh_fpu.temp.d1 = mem_readw(addr+10);
	}
	FPU_LoadPointers(addr,op16);
}

static void FPU_FSAVE_DH(PhysPt addr, bool op16){
	FPU_StorePointers(addr,op16);
	if (op16) {
		mem_writew(addr,(uint16_t)dyn_dh_fpu.cw);
		addr+=2;
		mem_writeb(addr++,dyn_dh_fpu.temp_state[0x04]);
		mem_writeb(addr++,dyn_dh_fpu.temp_state[0x05]);
		mem_writeb(addr++,dyn_dh_fpu.temp_state[0x08]);
		mem_writeb(addr++,dyn_dh_fpu.temp_state[0x09]);
		addr+=8; // pointers
		for(Bitu i=28;i<108;i++) mem_writeb(addr++,dyn_dh_fpu.temp_state[i]);
	} else {
		mem_writew(addr,(uint16_t)dyn_dh_fpu.cw);
		addr+=2;
		for(Bitu i=2;i<12;i++) mem_writeb(addr++,dyn_dh_fpu.temp_state[i]);
		addr+=16; // pointers
		for(Bitu i=28;i<108;i++) mem_writeb(addr++,dyn_dh_fpu.temp_state[i]);
	}
}

static void FPU_FRSTOR_DH(PhysPt addr, bool op16){
	const PhysPt env = addr;
	if (op16) {
		dyn_dh_fpu.cw = (uint32_t)mem_readw(addr);
		dyn_dh_fpu.temp_state[0x00] = mem_readb(addr++)|0x3f;
		dyn_dh_fpu.temp_state[0x01] = mem_readb(addr++);
		dyn_dh_fpu.temp_state[0x04] = mem_readb(addr++);
		dyn_dh_fpu.temp_state[0x05] = mem_readb(addr++);
		dyn_dh_fpu.temp_state[0x08] = mem_readb(addr++);
		dyn_dh_fpu.temp_state[0x09] = mem_readb(addr++);
		addr+=8; // pointers
		for(Bitu i=28;i<108;i++) dyn_dh_fpu.temp_state[i] = mem_readb(addr++);
	} else {
		dyn_dh_fpu.cw = (uint32_t)mem_readw(addr);
		for(Bitu i=0;i<108;i++) dyn_dh_fpu.temp_state[i] = mem_readb(addr++);
		dyn_dh_fpu.temp_state[0]|=0x3f;
	}
	FPU_LoadPointers(env,op16);
}

/* 16 and 32-bit memory operands: the memory access of the translated code (dyn_read_word and
 * dyn_write_word: TLB fast path inline, segment limit check, page faults as for any other access)
 * moves the value between guest memory and dyn_dh_fpu.temp, where the host FPU instruction reads
 * or wrote it. Releases DREG(EA), as the C helpers (FPU_FLD_32 etc.) called with "%Drd" did. */
static void dh_fpu_read_temp(unsigned int size) {
	dyn_read_word(DREG(EA),DREG(TMPW),size==4,true);
	gen_save_host(&dyn_dh_fpu.temp.m1,DREG(TMPW),size);
	gen_releasereg(DREG(TMPW));
}

/* 64-bit operands (FLD/FST/FSTP qword, FILD/FISTP qword), x86-64 hosts: one 8-byte segment limit
 * check (dyn_fpu_ea_limit_check), two dword accesses (EA, EA+4); a load combines the halves in a
 * 64-bit register and stores them to dyn_dh_fpu.temp at once (two dword stores read back by FLD
 * qword miss store forwarding).
 * 32-bit hosts call FPU_FLD_64/FPU_FST_64. */
static void dh_fpu_read_temp64(void) {
#if C_TARGETCPU == X86_64
	gen_lea(DREG(TMPD),DREG(EA),0,0,4);
	dyn_read_word(DREG(EA),DREG(TMPW),true,true);
	dyn_read_word(DREG(TMPD),DREG(TMPB),true,true);
	const int lo=FindDynReg(DREG(TMPW))->index;
	const int hi=FindDynReg(DREG(TMPB))->index;
	opcode(4).set64().setrm(hi).setimm(32,1).Emit8(0xC1);		// shl hi,32
	opcode(hi).set64().setrm(lo).Emit8(0x09);			// or lo,hi
	opcode(lo).set64().setabsaddr(&dyn_dh_fpu.temp.m1).Emit8(0x89);	// mov [temp],lo
	gen_releasereg(DREG(TMPW));
	gen_releasereg(DREG(TMPB));
#else
	dyn_call_function_pagefault_check((void*)&FPU_FLD_64,"%Drd",DREG(EA));
#endif
}

static void dh_fpu_write_temp64(void) {
#if C_TARGETCPU == X86_64
	gen_lea(DREG(TMPD),DREG(EA),0,0,4);
	gen_load_host(&dyn_dh_fpu.temp.m1,DREG(TMPW),4);
	dyn_write_word(DREG(EA),DREG(TMPW),true,true);
	gen_load_host(&dyn_dh_fpu.temp.m2,DREG(TMPW),4);
	dyn_write_word(DREG(TMPD),DREG(TMPW),true,true);
	gen_releasereg(DREG(TMPW));
#else
	dyn_call_function_pagefault_check((void*)&FPU_FST_64,"%Drd",DREG(EA));
#endif
}

static void dh_fpu_write_temp(unsigned int size) {
	if (size==4) gen_load_host(&dyn_dh_fpu.temp.m1,DREG(TMPW),4);
	else gen_mov_host(&dyn_dh_fpu.temp.m1,DREG(TMPW),2);
	dyn_write_word(DREG(EA),DREG(TMPW),size==4,true);
	gen_releasereg(DREG(TMPW));
}

static void dh_fpu_mem(uint8_t inst, Bitu reg=decode.modrm.reg, void* mem=&dyn_dh_fpu.temp.m1) {
#if C_TARGETCPU == X86
	cache_addb(inst);
	cache_addb(0x05|(reg<<3));
	cache_addd((uint32_t)(mem));
#else // X86_64
	opcode((int)reg).setabsaddr(mem).Emit8(inst);
#endif
}

/* Needed without paging too: a write into the running block makes the normal core run the store again. */
static void dh_fpu_save_mem_revert(uint8_t inst, uint8_t group) {
	decode.pf_restore.data.dh_fpu_inst = inst;
	decode.pf_restore.data.dh_fpu_group = group;
}

static void dh_fpu_mem_revert(uint8_t inst, uint8_t group) {
	// FRSTOR undoes FSAVE, the other ones load the value that the store has popped
	if (inst==0xdd && group==4) dh_fpu_mem(inst, group, &(dyn_dh_fpu.temp_state[0]));
	else dh_fpu_mem(inst, group);
}

static void dh_fpu_esc0(){
	dyn_fpu_get_modrm(0);
	if (decode.modrm.val >= 0xc0) {
		cache_addb(0xd8);
		cache_addb((uint8_t)decode.modrm.val);
	} else { 
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(0);
		dh_fpu_read_temp(4);
		dh_fpu_mem(0xd8);
	}
}

static void dh_fpu_esc1(){
	dyn_fpu_get_modrm(1);
	if (decode.modrm.val >= 0xc0) {
		cache_addb(0xd9);
		cache_addb((uint8_t)decode.modrm.val);
	} else {
		Bitu group=(decode.modrm.val >> 3) & 7;
		Bitu sub=(decode.modrm.val & 7);
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(1);
		switch(group){
		case 0x00: /* FLD float*/
			dh_fpu_read_temp(4);
			dh_fpu_mem(0xd9);
			break;
		case 0x01: /* UNKNOWN */
			FPU_LOG_WARN(1,true,group,sub);
			break;
		case 0x02: /* FST float*/
			dh_fpu_mem(0xd9);
			dh_fpu_write_temp(4);
			break;
		case 0x03: /* FSTP float*/
			dh_fpu_save_mem_revert(0xd9, 0x00);
			dh_fpu_mem(0xd9);
			dh_fpu_write_temp(4);
			break;
		case 0x04: /* FLDENV */
			dyn_call_function_pagefault_check((void*)&FPU_FLDENV_DH,"%Drd%Ib", DREG(EA), !decode.big_op);
			dh_fpu_mem(0xd9);
			dyn_dh_fpu_post_instruction();
			break;
		case 0x05: /* FLDCW */
			dyn_call_function_pagefault_check((void *)&FPU_FLDCW_DH,"%Drd",DREG(EA));
			dh_fpu_mem(0xd9);
			dyn_dh_fpu_post_instruction();
			break;
		case 0x06: /* FSTENV */
			dh_fpu_mem(0xd9);
			dyn_call_function_pagefault_check((void*)&FPU_FSTENV_DH,"%Drd%Ib", DREG(EA), !decode.big_op);
			break;
		case 0x07:  /* FNSTCW*/
			dyn_call_function_pagefault_check((void*)&FPU_FNSTCW_DH,"%Drd",DREG(EA));
			break;
		default:
			FPU_LOG_WARN(1,true,group,sub);
			break;
		}
	}
}

static void dh_fpu_esc2(){
	dyn_fpu_get_modrm(2);
	if (decode.modrm.val >= 0xc0) { 
		const Bitu group = (decode.modrm.val >> 3) & 7;
		if (group <= 3) gen_needflags(); /* FCMOVcc reads EFLAGS */
		cache_addb(0xda);
		cache_addb((uint8_t)decode.modrm.val);
	} else {
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(2);
		dh_fpu_read_temp(4); 
		dh_fpu_mem(0xda);
	}
}

static void dh_fpu_esc3(){
	dyn_fpu_get_modrm(3);
	if (decode.modrm.val >= 0xc0) { 
		Bitu group=(decode.modrm.val >> 3) & 7;
		Bitu sub=(decode.modrm.val & 7);
		switch (group) {
		case 0x00: /* FCMOVNB STi */
		case 0x01: /* FCMOVNE STi */
		case 0x02: /* FCMOVNBE STi */
		case 0x03: /* FCMOVNU STi */
			gen_needflags();
			cache_addb(0xdb);
			cache_addb((uint8_t)decode.modrm.val);
			break;
		case 0x04:
			switch (sub) {
			case 0x00:				//FNENI
			case 0x01:				//FNDIS
				LOG(LOG_FPU,LOG_ERROR)("8087 only fpu code used esc 3: group 4: subfunction :%d",(int)sub);
				break;
			case 0x02:				//FNCLEX FCLEX
				cache_addb(0xdb);
				cache_addb((uint8_t)decode.modrm.val);
				break;
			case 0x03:				//FNINIT FINIT
				gen_call_function((void*)&FPU_FNINIT_DH,""); 
				cache_addb(0xdb);
				cache_addb((uint8_t)decode.modrm.val);
				break;
			case 0x04:				//FNSETPM
			case 0x05:				//FRSTPM
//				LOG(LOG_FPU,LOG_ERROR)("80267 protected mode (un)set. Nothing done");
				break;
			default:
				E_Exit("ESC 3:ILLEGAL OPCODE group %d subfunction %d",(int)group,(int)sub);
			}
			break;
		case 0x05: /* FUCOMI STi */
		case 0x06: /* FCOMI STi */
			gen_discardflags();
			cache_addb(0xdb);
			cache_addb((uint8_t)decode.modrm.val);
			break;
		default:
			FPU_LOG_WARN(3,false,group,sub);
			break;
		}
	} else {
		Bitu group=(decode.modrm.val >> 3) & 7;
		Bitu sub=(decode.modrm.val & 7);
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(3);
		switch(group){
		case 0x00:	/* FILD */
			dh_fpu_read_temp(4);
			dh_fpu_mem(0xdb);
			break;
		case 0x01:	/* FISTTP */
			if (!CPU_HasFISTTP()) { FPU_LOG_WARN(3,true,1,sub); break; }
			dh_fpu_save_mem_revert(0xdb, 0x00);
			dh_fpu_mem(0xdb);
			dh_fpu_write_temp(4);
			break;
		case 0x02:	/* FIST */
			dh_fpu_mem(0xdb);
			dh_fpu_write_temp(4);
			break;
		case 0x03:	/* FISTP */
			dh_fpu_save_mem_revert(0xdb, 0x00);
			dh_fpu_mem(0xdb);
			dh_fpu_write_temp(4);
			break;
		case 0x05:	/* FLD 80 Bits Real */
			dyn_call_function_pagefault_check((void*)&FPU_FLD_80,"%Drd",DREG(EA));
			dh_fpu_mem(0xdb);
			break;
		case 0x07:	/* FSTP 80 Bits Real */
			dh_fpu_save_mem_revert(0xdb, 0x05);
			dh_fpu_mem(0xdb);
			dyn_call_function_pagefault_check((void*)&FPU_FST_80,"%Drd",DREG(EA));
			break;
		default:
			FPU_LOG_WARN(3,true,group,sub);
			break;
		}
	}
}

static void dh_fpu_esc4(){
	dyn_fpu_get_modrm(4);
	if (decode.modrm.val >= 0xc0) { 
		cache_addb(0xdc);
		cache_addb((uint8_t)decode.modrm.val);
	} else { 
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(4);
		dh_fpu_read_temp64(); 
		dh_fpu_mem(0xdc);
	}
}

static void dh_fpu_esc5(){
	dyn_fpu_get_modrm(5);
	if (decode.modrm.val >= 0xc0) { 
		cache_addb(0xdd);
		cache_addb((uint8_t)decode.modrm.val);
	} else {
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(5);
		Bitu group=(decode.modrm.val >> 3) & 7;
		Bitu sub=(decode.modrm.val & 7);
		switch(group){
		case 0x00:  /* FLD double real*/
			dh_fpu_read_temp64();
			dh_fpu_mem(0xdd);
			break;
		case 0x01:  /* FISTTP longint*/
			if (!CPU_HasFISTTP()) { FPU_LOG_WARN(5,true,1,sub); break; }
			dh_fpu_save_mem_revert(0xdf, 0x05);
			dh_fpu_mem(0xdd);
			dh_fpu_write_temp64();
			break;
		case 0x02:   /* FST double real*/
			dh_fpu_mem(0xdd);
			dh_fpu_write_temp64();
			break;
		case 0x03:	/* FSTP double real*/
			dh_fpu_save_mem_revert(0xdd, 0x00);
			dh_fpu_mem(0xdd);
			dh_fpu_write_temp64();
			break;
		case 0x04:	/* FRSTOR */
			dyn_call_function_pagefault_check((void*)&FPU_FRSTOR_DH,"%Drd%Ib",DREG(EA), !decode.big_op);
			dh_fpu_mem(0xdd, decode.modrm.reg, &(dyn_dh_fpu.temp_state[0]));
			dyn_dh_fpu_post_instruction();
			break;
		case 0x06:	/* FSAVE */
			dh_fpu_save_mem_revert(0xdd, 0x04);
			dh_fpu_mem(0xdd, decode.modrm.reg, &(dyn_dh_fpu.temp_state[0]));
			dyn_call_function_pagefault_check((void*)&FPU_FSAVE_DH,"%Drd%Ib",DREG(EA), !decode.big_op);
			cache_addw(0xE3DB);
			gen_call_function((void*)&FPU_FNINIT_DH,"");
			break;
		case 0x07:   /* FNSTSW */
			dh_fpu_mem(0xdd);
			dh_fpu_write_temp(2);
			break;
		default:
			FPU_LOG_WARN(5,true,group,sub);
			break;
		}
	}
}

static void dh_fpu_esc6(){
	dyn_fpu_get_modrm(6);
	if (decode.modrm.val >= 0xc0) { 
		cache_addb(0xde);
		cache_addb((uint8_t)decode.modrm.val);
	} else {
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(6);
		dh_fpu_read_temp(2); 
		dh_fpu_mem(0xde);
	}
}

static void dh_fpu_esc7(){
	dyn_fpu_get_modrm(7);
	Bitu group=(decode.modrm.val >> 3) & 7;
	Bitu sub=(decode.modrm.val & 7);
	if (decode.modrm.val >= 0xc0) { 
		switch (group){
		case 0x00: /* FFREEP STi*/
			cache_addb(0xdf);
			cache_addb((uint8_t)decode.modrm.val);
			break;
		case 0x01: /* FXCH STi*/
			cache_addb(0xdf);
			cache_addb((uint8_t)decode.modrm.val);
			break;
		case 0x02:  /* FSTP STi*/
		case 0x03:  /* FSTP STi*/
			cache_addb(0xdf);
			cache_addb((uint8_t)decode.modrm.val);
			break;
		case 0x04:
			switch(sub){
				case 0x00:     /* FNSTSW AX*/
					dh_fpu_mem(0xdd, 7);
					gen_load_host(&(dyn_dh_fpu.temp.m1),DREG(TMPB),4);
					gen_dop_word(DOP_MOV,false,DREG(EAX),DREG(TMPB));
					gen_releasereg(DREG(TMPB));
					break;
				default:
					FPU_LOG_WARN(7,false,4,sub);
					break;
			}
			break;
		case 0x05: /* FUCOMIP STi */
		case 0x06: /* FCOMIP STi */
			gen_discardflags();
			cache_addb(0xdf);
			cache_addb((uint8_t)decode.modrm.val);
			break;
		default:
			FPU_LOG_WARN(7,false,group,sub);
			break;
		}
	} else {
		dyn_fill_ea();
		dyn_fpu_ea_limit_check(7);
		switch(group){
		case 0x00:  /* FILD int16_t */
			dh_fpu_read_temp(2);
			dh_fpu_mem(0xdf);
			break;
		case 0x01:
			/* FISTTP */
			if (!CPU_HasFISTTP()) { FPU_LOG_WARN(7,true,1,sub); break; }
			dh_fpu_save_mem_revert(0xdf, 0x00);
			dh_fpu_mem(0xdf);
			dh_fpu_write_temp(2);
			break;
		case 0x02:   /* FIST int16_t */
			dh_fpu_mem(0xdf);
			dh_fpu_write_temp(2);
			break;
		case 0x03:	/* FISTP int16_t */
			dh_fpu_save_mem_revert(0xdf, 0x00);
			dh_fpu_mem(0xdf);
			dh_fpu_write_temp(2);
			break;
		case 0x04:   /* FBLD packed BCD */
			dyn_call_function_pagefault_check((void*)&FPU_FLD_80,"%Drd",DREG(EA));
			dh_fpu_mem(0xdf);
			break;
		case 0x05:  /* FILD Bit64s */
			dh_fpu_read_temp64();
			dh_fpu_mem(0xdf);
			break;
		case 0x06:	/* FBSTP packed BCD */
			dh_fpu_save_mem_revert(0xdf, 0x04);
			dh_fpu_mem(0xdf);
			dyn_call_function_pagefault_check((void*)&FPU_FST_80,"%Drd",DREG(EA));
			break;
		case 0x07:  /* FISTP Bit64s */
			dh_fpu_save_mem_revert(0xdf, 0x05);
			dh_fpu_mem(0xdf);
			dh_fpu_write_temp64();
			break;
		default:
			FPU_LOG_WARN(7,true,group,sub);
			break;
		}
	}
}

#endif
