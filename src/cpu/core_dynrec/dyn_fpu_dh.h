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

/* Host FPU path of the x86-64 backend (DRC_DH_FPU), after the one of core=dynamic_x86
 * (core_dyn_x86/dyn_fpu_dh.h).
 *
 * While the guest has every x87 exception masked, the x87 instructions are emitted as
 * themselves and run on the host FPU, which holds the guest x87 state (FRSTOR) from the
 * first such instruction on. Memory operands go through a temporary buffer, read or
 * written by the normal memory access code of the decoder.
 *
 * The FPU state of the common FPU code (fpu.*) is the guest state whenever the host
 * FPU does not hold it (drc_dh.state_used is 0). dh_fpu_flush() saves the host FPU
 * (FNSAVE) back into it; that is done whenever the core returns, before the normal core
 * runs an instruction and before the x87 instructions that are left to the common FPU
 * code. Every host FPU instruction is preceded by a check of state_used that loads the
 * state again, so any C code can flush it, also a recursive run of the core for a guest
 * page fault.
 *
 * I/O port handlers are C code that uses long double (PIC_FullIndex), which must not run
 * on the guest FPU state and its precision control. Before them dh_fpu_save_io() only
 * saves the host FPU into the FNSAVE image (state_used 2): the next host FPU instruction
 * restores the image as it is, and only a flush copies it into the common FPU state.
 *
 * The code cache is translated for one mode or the other (drc_dh.active). When the
 * guest unmasks an exception, the block exits after that instruction, and the next run
 * of the core retranslates for the C FPU (dh_fpu_mode_check). */

static struct dyn_dh_fpu_struct {
	struct {				// FNSAVE image, 32-bit layout
		uint32_t cw,sw,tag,ip,cs,ea,ds;
		uint8_t st_reg[8][10];
	} state;
	uint32_t pad;
	uint8_t temp[16];		// memory operand
	uint16_t host_cw;		// host control word while the guest state is loaded
	uint16_t es_b;			// ES and B of the guest status word, kept out of the host FPU
	uint8_t state_used;		// 1: the host FPU holds the guest state, 2: the FNSAVE image
	bool active;			// the code cache is translated for the host FPU
} drc_dh;

static void (*drc_dh_save_stub)(void)=nullptr;
static void (*drc_dh_load_stub)(void)=nullptr;

/* the two stubs that save and load the host FPU, in the link block page (cache_init and
 * cache_reset, after the dispatch stub) */
static void dh_fpu_init_stubs(void) {
	cache.pos=&cache_code_link_blocks[1024];
	drc_dh_save_stub=(void(*)(void))cache_rwtox(cache.pos);
	gen_im_memop(0xdd,6,&drc_dh.state,0,0);			// fnsave [state]
	gen_im_memop(0xd9,5,&drc_dh.host_cw,0,0);		// fldcw [host_cw]
	gen_im_memop(0xc6,0,&drc_dh.state_used,1,0);	// mov byte [state_used],0
	cache_addb(0xc3);								// ret
	cache.pos=&cache_code_link_blocks[1088];
	drc_dh_load_stub=(void(*)(void))cache_rwtox(cache.pos);
	gen_im_memop(0xd9,7,&drc_dh.host_cw,0,0);		// fnstcw [host_cw]
	gen_im_memop(0xdd,4,&drc_dh.state,0,0);			// frstor [state]
	gen_im_memop(0xc6,0,&drc_dh.state_used,1,1);	// mov byte [state_used],1
	cache_addb(0xc3);								// ret
}

static void dh_fpu_copy_to_common(void) {
	fpu.sw.reg = (uint16_t)(drc_dh.state.sw | drc_dh.es_b);
	fpu.cw = (uint16_t)drc_dh.state.cw;
	FPU_SetTag((uint16_t)drc_dh.state.tag);
	for (unsigned int i=0;i<8;i++) {
		const auto reg=STV(i);
		memcpy(&fpu.p_regs[reg],drc_dh.state.st_reg[i],10);
	}
}

static void dh_fpu_copy_from_common(void) {
	// every exception is masked (dh_fpu_mode_check), but ES and B can be left over from
	// an earlier unmasked exception (IRQ 13 still raised): keep them out of the host FPU,
	// which would raise #MF on the next instruction, and put them back on the flush. The
	// instructions that clear them (FNINIT, FNCLEX, FLDENV, FRSTOR, FNSAVE) are left to
	// the common FPU code, which lowers IRQ 13.
	drc_dh.state.cw = (uint32_t)(fpu.cw.reg | FPUStatusWord::exceptionMask);
	drc_dh.es_b = (uint16_t)(fpu.sw.reg & 0x8080u);
	drc_dh.state.sw = (uint32_t)(fpu.sw.reg & 0x7f7fu);
	drc_dh.state.tag = fpu_detail::GetTag();
	drc_dh.state.ip = drc_dh.state.cs = drc_dh.state.ea = drc_dh.state.ds = 0;
	for (unsigned int i=0;i<8;i++) {
		const auto reg=STV(i);
		memcpy(drc_dh.state.st_reg[i],&fpu.p_regs[reg],10);
	}
}

// called when the host FPU does not hold the state (state_used 0 or 2)
static void dh_fpu_load(void) {
	if (!drc_dh.state_used) dh_fpu_copy_from_common();
	drc_dh_load_stub();
}

static void dh_fpu_flush(void) {
	if (!drc_dh.state_used) return;
	if (drc_dh.state_used==1) drc_dh_save_stub();
	drc_dh.state_used=0;
	dh_fpu_copy_to_common();
}

// before C code that may use the host FPU but not the common FPU state (port handlers)
static void dh_fpu_save_io(void) {
	if (drc_dh.state_used!=1) return;
	drc_dh_save_stub();
	drc_dh.state_used=2;
}

static bool dh_fpu_wanted(void) {
	return enable_fpu && FPU_ArchitectureType >= FPU_ARCHTYPE_387 &&
	       (fpu.cw.reg & FPUStatusWord::exceptionMask) == FPUStatusWord::exceptionMask;
}

/* called with the state in the common FPU code: translate for the mode the control word
 * asks for */
static void dh_fpu_mode_check(void) {
	if (drc_dh.state_used) return;
	const bool want=dh_fpu_wanted();
	if (want != drc_dh.active) {
		drc_dh.active=want;
		cache_reset();
	}
}

// FLDCW that unmasks an exception: the common FPU code takes over
static void dh_fpu_fldcw_unmasked(void) {
	dh_fpu_flush();
	uint16_t cw;
	memcpy(&cw,drc_dh.temp,2);
	fpu.cw = cw;
}

/* load the guest state into the host FPU unless it is there */
static void dh_emit_load(void) {
	gen_im_memop(0x80,7,&drc_dh.state_used,1,1);	// cmp byte [state_used],1
	cache_addw(0x0074);								// jz over the call
	uint8_t* done=cache.pos-1;
	gen_call_function_raw(dh_fpu_load);
	gen_im_fill(done);
}

/* save the host FPU into the common FPU state if it holds it */
static void dh_emit_flush(void) {
	gen_im_memop(0x80,7,&drc_dh.state_used,1,0);	// cmp byte [state_used],0
	cache_addw(0x0074);								// jz over the call
	uint8_t* done=cache.pos-1;
	gen_call_function_raw(dh_fpu_flush);
	gen_im_fill(done);
}

// x87 instruction esc /reg with the temporary buffer as its memory operand
static void dh_emit_temp(uint8_t esc,unsigned int reg) {
	gen_im_memop(esc,reg,drc_dh.temp,0,0);
}

/* slow path of an 8-byte read into the buffer: two dword reads (page faults as usual), then
 * one 64-bit store */
static bool DRC_CALL_CONV dh_read_temp8_drc(PhysPt address) DRC_FC;
static bool DRC_CALL_CONV dh_read_temp8_drc(PhysPt address) {
	if (mem_readd_checked_drc(address)) return true;
	const uint64_t lo=(uint32_t)core_dynrec.readdata;
	if (mem_readd_checked_drc(address+4u)) return true;
	const uint64_t v=lo | ((uint64_t)(uint32_t)core_dynrec.readdata << 32u);
	memcpy(drc_dh.temp,&v,8);
	return false;
}

/* read bytes (2, 4, 8 or 10) from the guest address in FC_ADDR into the buffer. An 8-byte
 * operand (also the first 8 of 10) is stored into the buffer at once: two dword stores read
 * back by the FLD qword would miss store forwarding (a stall of 10+ host cycles). The segment
 * limit was checked for the whole operand (dyn_fpu_ea_limit_check). */
static void dh_read_temp(unsigned int bytes) {
	if (bytes>=8) {
		uint8_t* done=gen_im_read_q(FC_ADDR,drc_dh.temp);
		gen_mov_regs(FC_OP1,FC_ADDR);
		gen_call_function_raw(dh_read_temp8_drc);
		dyn_check_exception(FC_RETOP);
		gen_im_fill(done);
		if (bytes==8) return;
		gen_add_imm(FC_ADDR,8);
		dyn_read_word(FC_ADDR,FC_OP1,false);
		gen_mov_word_from_reg(FC_OP1,drc_dh.temp+8,false);
		return;
	}
	if (bytes==2) {
		dyn_read_word(FC_ADDR,FC_OP1,false);
		gen_mov_word_from_reg(FC_OP1,drc_dh.temp,false);
		return;
	}
	for (unsigned int ofs=0;ofs<bytes;ofs+=4) {
		if (ofs) gen_add_imm(FC_ADDR,4);
		const bool dword=(bytes-ofs)>=4;
		dyn_read_word(FC_ADDR,FC_OP1,dword);
		gen_mov_word_from_reg(FC_OP1,drc_dh.temp+ofs,dword);
	}
}

// write bytes (2, 4 or 8) from the buffer to the guest address in FC_ADDR
static void dh_write_temp(unsigned int bytes) {
	if (bytes==2) {
		gen_mov_word_to_reg(FC_OP1,drc_dh.temp,false);
		dyn_write_word(FC_ADDR,FC_OP1,false);
		return;
	}
	for (unsigned int ofs=0;ofs<bytes;ofs+=4) {
		if (ofs) gen_add_imm(FC_ADDR,4);
		gen_mov_word_to_reg(FC_OP1,drc_dh.temp+ofs,true);
		dyn_write_word(FC_ADDR,FC_OP1,true);
	}
}

// exit after this instruction when the guest has unmasked an exception
static void dh_emit_mode_exit(void) {
	gen_im_memop(0x8a,HOST_EAX,&fpu.cw.reg,0,0);	// mov al,[fpu.cw]
	cache_addw(0xd0f6);								// not al
	cache_addb(0x24);cache_addb(FPUStatusWord::exceptionMask);	// and al,3Fh
	cache_addb(0x0f);cache_addb(0xb6);cache_addb(0xc0);	// movzx eax,al
	dyn_fpu_exit_after(gen_create_branch_long_nonzero(FC_RETOP,true));
}

/* the x87 instructions run on the host FPU; the others are left to the common FPU code */
static bool dh_fpu_native(unsigned int esc,uint8_t modrm) {
	const unsigned int reg=(modrm>>3)&7;
	if (modrm < 0xc0) {
		switch (esc) {
		case 0: case 2: case 4: case 6:		// arithmetic with a memory operand
			return true;
		case 1:		// FLD, FST, FSTP m32, FLDCW, FNSTCW
			return reg==0 || reg==2 || reg==3 || reg==5 || reg==7;
		case 3:		// FILD, FIST, FISTP m32, FLD m80
			return reg==0 || reg==2 || reg==3 || reg==5;
		case 5:		// FLD, FST, FSTP m64, FNSTSW
			return reg==0 || reg==2 || reg==3 || reg==7;
		case 7:		// FILD, FIST, FISTP m16, FBLD, FILD m64
			return reg==0 || reg==2 || reg==3 || reg==4 || reg==5;
		}
		return false;
	}
	switch (esc) {
	case 0:
		return true;
	case 1:		// FLD, FXCH, FNOP, FCHS, FABS, FTST, FXAM, the constants, F2XM1-FCOS
		return modrm<0xd1 || modrm==0xe0 || modrm==0xe1 || modrm==0xe4 || modrm==0xe5 ||
		       (modrm>=0xe8 && modrm<=0xee) || modrm>=0xf0;
	case 2:		// FUCOMPP
		return modrm==0xe9;
	case 3:		// FNCLEX and FNINIT lower IRQ 13 in the common FPU code
		return false;
	case 4:		// not the FCOM/FCOMP aliases DC D0-DF
		return reg!=2 && reg!=3;
	case 5:		// FFREE, FST, FSTP, FUCOM, FUCOMP
		return reg==0 || reg==2 || reg==3 || reg==4 || reg==5;
	case 6:		// not the aliases DE D0-D7 and DE D8-DF other than FCOMPP
		return reg!=2 && (reg!=3 || modrm==0xd9);
	case 7:		// FNSTSW AX
		return modrm==0xe0;
	}
	return false;
}

static void dh_fpu_emit_native(unsigned int esc,uint8_t modrm) {
	const uint8_t op=(uint8_t)(0xd8+esc);
	if (modrm >= 0xc0) {
		dh_emit_load();
		if (esc==7) {								// FNSTSW AX
			dh_emit_temp(0xdd,7);					// fnstsw [temp]
			gen_mov_word_to_reg(FC_OP1,drc_dh.temp,false);
			MOV_REG_WORD16_FROM_HOST_REG(FC_OP1,DRC_REG_EAX);
			return;
		}
		cache_addb(op);
		cache_addb(modrm);
		return;
	}
	const unsigned int reg=decode.modrm.reg;
	dyn_fill_ea(FC_ADDR);
	dyn_fpu_ea_limit_check(esc);
	unsigned int load=0,store=0;
	bool pop=false;
	switch (esc) {
	case 0:	load=4; break;
	case 2:	load=4; break;
	case 4:	load=8; break;
	case 6:	load=2; break;
	case 1:
		switch (reg) {
		case 0: load=4; break;
		case 2: store=4; break;
		case 3: store=4; pop=true; break;
		case 5:	// FLDCW: an unmasked exception switches to the common FPU code
			{
				dh_read_temp(2);
				gen_im_memop(0x8a,HOST_EAX,drc_dh.temp,0,0);	// mov al,[temp]
				cache_addw(0xd0f6);							// not al
				cache_addb(0xa8);cache_addb(FPUStatusWord::exceptionMask);	// test al,3Fh
				cache_addw(0x0075);							// jnz unmasked
				uint8_t* unmasked=cache.pos-1;
				dh_emit_load();
				dh_emit_temp(0xd9,5);						// fldcw [temp]
				cache_addw(0x00eb);							// jmp done
				uint8_t* done=cache.pos-1;
				gen_im_fill(unmasked);
				gen_call_function_raw(dh_fpu_fldcw_unmasked);
				gen_im_fill(done);
			}
			return;
		case 7: store=2; break;	// FNSTCW
		}
		break;
	case 3:
		switch (reg) {
		case 0: load=4; break;
		case 2: store=4; break;
		case 3: store=4; pop=true; break;
		case 5: load=10; break;
		}
		break;
	case 5:
		switch (reg) {
		case 0: load=8; break;
		case 2: store=8; break;
		case 3: store=8; pop=true; break;
		case 7: store=2; break;	// FNSTSW
		}
		break;
	case 7:
		switch (reg) {
		case 0: load=2; break;
		case 2: store=2; break;
		case 3: store=2; pop=true; break;
		case 4: load=10; break;
		case 5: load=8; break;
		}
		break;
	}
	if (load) {
		// read first: a fault leaves the FPU unchanged
		dh_read_temp(load);
		dh_emit_load();
		dh_emit_temp(op,reg);
		return;
	}
	// a store: the non-popping form to the buffer, the write, then the popping form to
	// the buffer again, so a fault on the write leaves the FPU stack unchanged. (FSTP
	// ST(0) would pop too, but clear C1, which the store sets when it rounds up.)
	dh_emit_load();
	dh_emit_temp(op,pop ? 2u : reg);
	dh_write_temp(store);
	if (pop) {
		dh_emit_load();
		dh_emit_temp(op,reg);
	}
}

/* FSTP m80 (DB /7), FBSTP (DF /6), FISTP m64 (DF /7): stores that only exist in the popping form,
 * so the native store order (store, write, pop) does not apply. When the operand is in one page
 * with a direct TLB write pointer the write cannot fault: the host FPU stores and pops into the
 * buffer, which is copied to the page. Otherwise the common FPU code does it as before (a fault
 * leaves the FPU stack as it was). Returns the operand size, 0 for other instructions. */
static unsigned int dh_fpu_store_pop_size(unsigned int esc,uint8_t modrm) {
	if (modrm >= 0xc0) return 0;
	const unsigned int reg=(modrm>>3)&7;
	if (esc==3 && reg==7) return 10;
	if (esc==7 && reg==6) return 10;
	if (esc==7 && reg==7) return 8;
	return 0;
}

static void dh_fpu_store_pop(unsigned int esc,unsigned int bytes) {
	dyn_get_modrm();
	const uint16_t opcode=(uint16_t)((esc << 8) | (decode.modrm.mod << 6) |
	                                 (decode.modrm.reg << 3) | decode.modrm.rm);
	dyn_fill_ea(FC_ADDR);
	dyn_fpu_ea_limit_check(esc);
	dh_emit_load();
	DrcInlineMemFix fix;
	fix.wide=true;
	gen_im_write_direct_check(fix,FC_ADDR,bytes);
	dh_emit_temp((uint8_t)(0xd8+esc),(unsigned int)decode.modrm.reg);
	gen_im_copy_to_direct(drc_dh.temp,bytes);
	dyn_fpu_check_irqrequest();
	cache_addb(0xe9);								// jmp over the slow path
	cache_addd(0);
	uint8_t* done=cache.pos-4;
	gen_im_fill_all(fix);
	dh_emit_flush();
	if (esc==3) gen_call_function_R(dyn_pf(FPU_FST_F80),FC_ADDR);
	else if (decode.modrm.reg==6) gen_call_function_R(dyn_pf(FPU_FBST),FC_ADDR);
	else gen_call_function_R(dyn_pf(FPU_FST_I64),FC_ADDR);
	dyn_check_pagefault();
	gen_call_function_raw(FPU_FPOP);
	dyn_fpu_post_instruction(opcode,true);
	gen_im_fill32(done);
}

/* one x87 instruction (esc = opcode - D8h) in a block translated for the host FPU;
 * c_esc is the translation for the common FPU code */
static void dh_fpu_instruction(unsigned int esc,void (*c_esc)(void)) {
	uint8_t modrm=0;
	const bool native=decode.page.index<4096 &&
	                  dh_fpu_native(esc,modrm=mem_readb(decode.code));
	if (!native && decode.page.index<4096) {
		const unsigned int bytes=dh_fpu_store_pop_size(esc,modrm);
		if (bytes) {
			dh_fpu_store_pop(esc,bytes);
			return;
		}
	}
	if (!native) {
		dh_emit_flush();
		c_esc();
		dyn_fpu_post_instruction((uint16_t)((esc << 8) | (decode.modrm.mod << 6) |
		                         (decode.modrm.reg << 3) | decode.modrm.rm),true);
		return;
	}
	dyn_get_modrm();
	dh_fpu_emit_native(esc,modrm);
	if (esc==1 && modrm<0xc0 && decode.modrm.reg==5)	// FLDCW
		dyn_fpu_post_instruction((uint16_t)((esc << 8) | modrm),true);
	else
		dyn_fpu_check_irqrequest();
}
